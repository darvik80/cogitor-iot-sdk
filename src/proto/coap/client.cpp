#include "cogitor/proto/coap/client.hpp"

#include <cstring>

#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/proto/coap/codec.hpp"

namespace cogitor::proto::coap {

namespace {

bool time_reached(uint32_t now_ms, uint32_t when_ms) noexcept
{
    return static_cast<int32_t>(now_ms - when_ms) >= 0;
}

uint32_t time_until(uint32_t now_ms, uint32_t when_ms) noexcept
{
    const int32_t diff = static_cast<int32_t>(when_ms - now_ms);
    return diff > 0 ? static_cast<uint32_t>(diff) : 0u;
}

bool serial_newer(uint32_t candidate, uint32_t current) noexcept
{
    const uint32_t diff = (candidate - current) & 0xFFFFFFu;
    return diff != 0u && diff < 0x00800000u;
}

uint32_t next_interval(uint32_t base_ms, uint8_t attempts) noexcept
{
    uint32_t value = base_ms;
    for (uint8_t i = 0; i < attempts && i < 6u; ++i) {
        value = value > 30000u ? 60000u : value * 2u;
    }
    return value > 60000u ? 60000u : value;
}

} // namespace

Client::Client() noexcept : Client(Config{}) {}

Client::Client(Config cfg) noexcept : cfg_(cfg)
{
    if (cfg_.initial_block_szx > 6u) {
        cfg_.initial_block_szx = 4u;
    }
}

void Client::set_link(hal::Datagram* link) noexcept
{
    link_ = link;
    link_failed_ = false;
}

void Client::set_clock(ClockFn clock) noexcept { clock_ = clock; }

void Client::set_event_handler(function_ref<void(const Event&)> handler) noexcept
{
    handler_ = handler;
}

uint32_t Client::now() const noexcept
{
    return clock_ != nullptr ? clock_() : hal::now_ms();
}

uint16_t Client::next_mid() noexcept
{
    return mid_++;
}

void Client::make_token(uint8_t out[8], uint8_t& len) noexcept
{
    if (!token_seeded_) {
        token_seeded_ = true;
        uint8_t seed[4] = {};
        if (hal::random(seed)) {
            token_seed_ = (static_cast<uint32_t>(seed[0]) << 24u) |
                          (static_cast<uint32_t>(seed[1]) << 16u) |
                          (static_cast<uint32_t>(seed[2]) << 8u) |
                          static_cast<uint32_t>(seed[3]);
        } else {
            token_seed_ = now();
        }
    }
    len = 0;
    constexpr uint8_t kTokenLen = 4;
    for (int tries = 0; tries < 256; ++tries) {
        const uint32_t v = token_seed_ + (++token_seq_) * 2654435761u;
        out[0] = static_cast<uint8_t>(v >> 24u);
        out[1] = static_cast<uint8_t>(v >> 16u);
        out[2] = static_cast<uint8_t>(v >> 8u);
        out[3] = static_cast<uint8_t>(v);
        if (!token_in_use(std::span<const uint8_t>(out, kTokenLen))) {
            len = kTokenLen;
            return;
        }
    }
}

bool Client::token_in_use(std::span<const uint8_t> token) const noexcept
{
    if (token.empty()) {
        return false;
    }
    for (const PendingSlot& slot : pending_) {
        if (slot.used && slot.token_len == token.size() &&
            std::memcmp(slot.token, token.data(), token.size()) == 0) {
            return true;
        }
    }
    for (const ObserveSlot& slot : observes_) {
        if (slot.used && slot.token_len == token.size() &&
            std::memcmp(slot.token, token.data(), token.size()) == 0) {
            return true;
        }
    }
    return false;
}

Client::PendingSlot* Client::find_free_pending(bool urgent) noexcept
{
    for (PendingSlot& slot : pending_) {
        if (!slot.used) {
            return &slot;
        }
    }
    if (!urgent) {
        return nullptr;
    }
    const uint32_t t = now();
    int victim = -1;
    uint32_t best_age = 0;
    for (size_t i = 0; i < COGITOR_COAP_MAX_PENDING; ++i) {
        const PendingSlot& slot = pending_[i];
        if (!slot.used || slot.urgent) {
            continue;
        }
        const uint32_t age = t - slot.start_ms;
        if (victim < 0 || age > best_age) {
            victim = static_cast<int>(i);
            best_age = age;
        }
    }
    if (victim < 0) {
        return nullptr;
    }
    fail_pending(pending_[victim], Status::Busy);
    return &pending_[victim];
}

Client::PendingSlot* Client::slot_by_token(std::span<const uint8_t> token) noexcept
{
    if (token.empty()) {
        return nullptr;
    }
    for (PendingSlot& slot : pending_) {
        if (slot.used && slot.token_len == token.size() &&
            std::memcmp(slot.token, token.data(), token.size()) == 0) {
            return &slot;
        }
    }
    return nullptr;
}

Client::PendingSlot* Client::slot_by_mid(uint16_t mid) noexcept
{
    for (PendingSlot& slot : pending_) {
        if (slot.used && slot.mid == mid) {
            return &slot;
        }
    }
    return nullptr;
}

Client::ObserveSlot* Client::observe_by_token(std::span<const uint8_t> token) noexcept
{
    if (token.empty()) {
        return nullptr;
    }
    for (ObserveSlot& slot : observes_) {
        if (slot.used && slot.token_len == token.size() &&
            std::memcmp(slot.token, token.data(), token.size()) == 0) {
            return &slot;
        }
    }
    return nullptr;
}

Client::ObserveSlot* Client::observe_by_handle(uint16_t handle) noexcept
{
    for (ObserveSlot& slot : observes_) {
        if (slot.used && slot.handle == handle) {
            return &slot;
        }
    }
    return nullptr;
}

Client::ObserveSlot* Client::observe_by_mid(uint16_t mid) noexcept
{
    for (ObserveSlot& slot : observes_) {
        if (slot.used && slot.mid == mid) {
            return &slot;
        }
    }
    return nullptr;
}

void Client::clear_assembly(uint16_t owner) noexcept
{
    if (assemble_active_ && assemble_owner_ == owner) {
        assemble_active_ = false;
        assemble_len_ = 0;
        assemble_owner_ = 0;
    }
}

void Client::release_pending(PendingSlot& slot) noexcept
{
    const uint16_t handle = slot.handle;
    clear_assembly(handle);
    slot = PendingSlot{};
}

void Client::release_observe(ObserveSlot& slot) noexcept
{
    slot = ObserveSlot{};
}

void Client::emit(const Event& event) noexcept
{
    if (handler_) {
        handler_(event);
    }
}

void Client::emit_link_closed() noexcept
{
    if (link_failed_) {
        return;
    }
    link_failed_ = true;
    Event ev;
    ev.kind = EventKind::LinkClosed;
    ev.status = Status::Closed;
    emit(ev);
}

void Client::fail_pending(PendingSlot& slot, Status status) noexcept
{
    Event ev;
    ev.kind = EventKind::RequestFailed;
    ev.handle = slot.handle;
    ev.tag = slot.tag;
    ev.path_len = slot.path_len;
    if (slot.path_len > 0) {
        std::memcpy(ev.path, slot.path, slot.path_len);
    }
    ev.token_len = slot.token_len;
    if (slot.token_len > 0) {
        std::memcpy(ev.token, slot.token, slot.token_len);
    }
    ev.status = status;
    release_pending(slot);
    emit(ev);
}

void Client::fail_observe(ObserveSlot& slot, Status status, uint8_t code) noexcept
{
    Event ev;
    ev.kind = EventKind::ObserveFailed;
    ev.handle = slot.handle;
    ev.tag = slot.tag;
    ev.code = code;
    ev.path_len = slot.path_len;
    if (slot.path_len > 0) {
        std::memcpy(ev.path, slot.path, slot.path_len);
    }
    ev.token_len = slot.token_len;
    if (slot.token_len > 0) {
        std::memcpy(ev.token, slot.token, slot.token_len);
    }
    ev.status = status;
    release_observe(slot);
    emit(ev);
}

Status Client::send_pending_message(PendingSlot& slot, bool reset_timing) noexcept
{
    if (link_ == nullptr || !link_->is_open()) {
        return Status::Closed;
    }
    Message msg;
    msg.type = Type::Con;
    msg.code = slot.method;
    msg.mid = slot.mid;
    msg.token_len = slot.token_len;
    if (slot.token_len > 0) {
        std::memcpy(msg.token, slot.token, slot.token_len);
    }
    msg.path_len = slot.path_len;
    if (slot.path_len > 0) {
        std::memcpy(msg.path, slot.path, slot.path_len);
    }
    msg.query_len = slot.query_len;
    if (slot.query_len > 0) {
        std::memcpy(msg.query, slot.query, slot.query_len);
    }
    if (slot.has_content_format && !slot.block2_req_active) {
        msg.has_content_format = true;
        msg.content_format = slot.content_format;
    }
    if (slot.has_accept) {
        msg.has_accept = true;
        msg.accept = slot.accept;
    }

    std::span<const uint8_t> payload;
    if (slot.block2_req_active) {
        msg.has_block2 = true;
        msg.block2 = make_block(slot.block2_req_num, false, slot.block2_req_szx);
    } else if (slot.blockwise_out) {
        if (slot.block_szx > 6u || slot.block_num > 0xFFFFFu) {
            return Status::InvalidArg;
        }
        const size_t block = block_size(slot.block_szx);
        const size_t offset = static_cast<size_t>(slot.block_num) * block;
        if (offset >= slot.payload_len) {
            return Status::InvalidArg;
        }
        const size_t remaining = slot.payload_len - offset;
        const size_t chunk = remaining > block ? block : remaining;
        const bool more = offset + chunk < slot.payload_len;
        msg.has_block1 = true;
        msg.block1 = make_block(slot.block_num, more, slot.block_szx);
        if (slot.block_num == 0) {
            msg.has_size1 = true;
            msg.size1 = slot.payload_len;
        }
        payload = std::span<const uint8_t>(slot.payload + offset, chunk);
    } else if (slot.payload_len > 0) {
        payload = std::span<const uint8_t>(slot.payload, slot.payload_len);
    }
    if (!payload.empty()) {
        msg.payload = payload.data();
        msg.payload_len = static_cast<uint16_t>(payload.size());
    }

    size_t written = 0;
    const Status enc = encode(msg, std::span<uint8_t>(tx_buf_, sizeof(tx_buf_)), written);
    if (enc != Status::Ok) {
        return enc;
    }
    if (!link_->send(std::span<const uint8_t>(tx_buf_, written))) {
        return Status::IoError;
    }
    if (reset_timing) {
        const uint32_t t = now();
        slot.start_ms = t;
        slot.attempts = 0;
        slot.awaiting_ack = false;
        slot.deadline_ms = t + cfg_.response_timeout_ms;
        slot.next_retransmit_ms = t + cfg_.retransmit_ms;
    }
    return Status::Ok;
}

Status Client::send_observe_request(ObserveSlot& slot, uint32_t observe_value,
                                    Type type, bool new_mid, bool reset_timing) noexcept
{
    if (link_ == nullptr || !link_->is_open()) {
        return Status::Closed;
    }
    if (new_mid) {
        slot.mid = next_mid();
    }
    Message msg;
    msg.type = type;
    msg.code = kGet;
    msg.mid = slot.mid;
    msg.token_len = slot.token_len;
    if (slot.token_len > 0) {
        std::memcpy(msg.token, slot.token, slot.token_len);
    }
    msg.path_len = slot.path_len;
    if (slot.path_len > 0) {
        std::memcpy(msg.path, slot.path, slot.path_len);
    }
    msg.query_len = slot.query_len;
    if (slot.query_len > 0) {
        std::memcpy(msg.query, slot.query, slot.query_len);
    }
    msg.has_observe = true;
    msg.observe = observe_value;

    size_t written = 0;
    const Status enc = encode(msg, std::span<uint8_t>(tx_buf_, sizeof(tx_buf_)), written);
    if (enc != Status::Ok) {
        return enc;
    }
    if (!link_->send(std::span<const uint8_t>(tx_buf_, written))) {
        return Status::IoError;
    }
    if (reset_timing) {
        const uint32_t t = now();
        slot.start_ms = t;
        slot.attempts = 0;
        slot.awaiting_ack = false;
        slot.deadline_ms = t + cfg_.response_timeout_ms;
        slot.next_retransmit_ms = t + cfg_.retransmit_ms;
    }
    return Status::Ok;
}

void Client::send_empty(Type type, uint16_t mid) noexcept
{
    if (link_ == nullptr || !link_->is_open()) {
        return;
    }
    Message msg;
    msg.type = type;
    msg.code = kEmpty;
    msg.mid = mid;
    size_t written = 0;
    if (encode(msg, std::span<uint8_t>(tx_buf_, sizeof(tx_buf_)), written) == Status::Ok) {
        (void)link_->send(std::span<const uint8_t>(tx_buf_, written));
    }
}

void Client::send_ack(uint16_t mid) noexcept { send_empty(Type::Ack, mid); }
void Client::send_rst(uint16_t mid) noexcept { send_empty(Type::Rst, mid); }

Status Client::ping() noexcept
{
    if (link_ == nullptr || !link_->is_open()) {
        return Status::Closed;
    }
    send_empty(Type::Con, next_mid());
    return Status::Ok;
}

Status Client::request(uint8_t method, std::string_view path, std::string_view query,
                       std::span<const uint8_t> payload, uint16_t tag, bool urgent,
                       int content_format, int accept) noexcept
{
    if (link_ == nullptr || !link_->is_open()) {
        return Status::Closed;
    }
    if (method == kEmpty || code_class(method) != 0u) {
        return Status::InvalidArg;
    }
    if (payload.size() > COGITOR_COAP_PAYLOAD_MAX) {
        return Status::NoMem;
    }
    if (content_format < -1 || content_format > 0xFFFF ||
        accept < -1 || accept > 0xFFFF) {
        return Status::InvalidArg;
    }
    Message tmp;
    Status st = set_path(tmp, path);
    if (st != Status::Ok) {
        return st;
    }
    st = set_query(tmp, query);
    if (st != Status::Ok) {
        return st;
    }

    PendingSlot* slot = nullptr;
    for (int attempt = 0; attempt < 4 && slot == nullptr; ++attempt) {
        PendingSlot* cand = find_free_pending(urgent);
        if (cand == nullptr) {
            return Status::Busy;
        }
        if (!cand->used) {
            slot = cand;
        }
    }
    if (slot == nullptr) {
        return Status::Busy;
    }

    *slot = PendingSlot{};
    slot->used = true;
    slot->urgent = urgent;
    ++next_handle_;
    if (next_handle_ == 0) {
        ++next_handle_;
    }
    slot->handle = next_handle_;
    slot->tag = tag;
    slot->method = method;
    slot->has_content_format = content_format >= 0;
    slot->content_format = content_format >= 0 ? static_cast<uint16_t>(content_format) : 0;
    slot->has_accept = accept >= 0;
    slot->accept = accept >= 0 ? static_cast<uint16_t>(accept) : 0;
    slot->path_len = tmp.path_len;
    if (tmp.path_len > 0) {
        std::memcpy(slot->path, tmp.path, tmp.path_len);
    }
    slot->query_len = tmp.query_len;
    if (tmp.query_len > 0) {
        std::memcpy(slot->query, tmp.query, tmp.query_len);
    }
    slot->payload_len = static_cast<uint16_t>(payload.size());
    if (!payload.empty()) {
        std::memcpy(slot->payload, payload.data(), payload.size());
    }
    slot->block_szx = cfg_.initial_block_szx;
    slot->blockwise_out = slot->payload_len > block_size(slot->block_szx);
    slot->mid = next_mid();
    make_token(slot->token, slot->token_len);
    if (slot->token_len == 0) {
        release_pending(*slot);
        return Status::Busy;
    }

    st = send_pending_message(*slot, true);
    if (st != Status::Ok) {
        release_pending(*slot);
        return st;
    }
    return Status::Ok;
}

Status Client::observe(std::string_view path, std::string_view query, uint16_t tag,
                       uint16_t* out_handle) noexcept
{
    if (link_ == nullptr || !link_->is_open()) {
        return Status::Closed;
    }
    Message tmp;
    Status st = set_path(tmp, path);
    if (st != Status::Ok) {
        return st;
    }
    st = set_query(tmp, query);
    if (st != Status::Ok) {
        return st;
    }
    for (const ObserveSlot& existing : observes_) {
        if (existing.used && existing.path_len == tmp.path_len &&
            (tmp.path_len == 0 ||
             std::memcmp(existing.path, tmp.path, tmp.path_len) == 0)) {
            return Status::Busy;
        }
    }
    ObserveSlot* slot = nullptr;
    for (ObserveSlot& candidate : observes_) {
        if (!candidate.used) {
            slot = &candidate;
            break;
        }
    }
    if (slot == nullptr) {
        return Status::NoMem;
    }
    *slot = ObserveSlot{};
    slot->used = true;
    slot->active = false;
    ++next_handle_;
    if (next_handle_ == 0) {
        ++next_handle_;
    }
    slot->handle = next_handle_;
    slot->tag = tag;
    slot->path_len = tmp.path_len;
    if (tmp.path_len > 0) {
        std::memcpy(slot->path, tmp.path, tmp.path_len);
    }
    slot->query_len = tmp.query_len;
    if (tmp.query_len > 0) {
        std::memcpy(slot->query, tmp.query, tmp.query_len);
    }
    slot->mid = next_mid();
    make_token(slot->token, slot->token_len);
    if (slot->token_len == 0) {
        release_observe(*slot);
        return Status::Busy;
    }
    st = send_observe_request(*slot, 0u, Type::Con, false, true);
    if (st != Status::Ok) {
        release_observe(*slot);
        return st;
    }
    if (out_handle != nullptr) {
        *out_handle = slot->handle;
    }
    return Status::Ok;
}

void Client::unobserve(uint16_t handle) noexcept
{
    ObserveSlot* slot = observe_by_handle(handle);
    if (slot == nullptr) {
        return;
    }
    if (link_ != nullptr && link_->is_open()) {
        (void)send_observe_request(*slot, 1u, Type::Non, true, false);
    }
    release_observe(*slot);
}

bool Client::has_observe(std::string_view path) const noexcept
{
    Message tmp;
    if (set_path(tmp, path) != Status::Ok) {
        return false;
    }
    for (const ObserveSlot& slot : observes_) {
        if (slot.used && slot.path_len == tmp.path_len &&
            (tmp.path_len == 0 || std::memcmp(slot.path, tmp.path, tmp.path_len) == 0)) {
            return true;
        }
    }
    return false;
}

uint32_t Client::next_timer_delay(uint32_t now_ms) const noexcept
{
    uint32_t best = 0xFFFFFFFFu;
    auto consider = [&](uint32_t due) {
        const uint32_t d = time_until(now_ms, due);
        if (d < best) {
            best = d;
        }
    };
    for (const PendingSlot& slot : pending_) {
        if (!slot.used) continue;
        consider(slot.deadline_ms);
        if (!slot.awaiting_ack && slot.attempts < cfg_.max_retransmit) {
            consider(slot.next_retransmit_ms);
        }
    }
    for (const ObserveSlot& slot : observes_) {
        if (!slot.used || slot.active) continue;
        consider(slot.deadline_ms);
        if (!slot.awaiting_ack && slot.attempts < cfg_.max_retransmit) {
            consider(slot.next_retransmit_ms);
        }
    }
    return best;
}

void Client::tick() noexcept
{
    const uint32_t t = now();
    for (PendingSlot& slot : pending_) {
        if (!slot.used) continue;
        if (slot.awaiting_ack) {
            if (time_reached(t, slot.deadline_ms)) {
                fail_pending(slot, Status::Timeout);
            }
            continue;
        }
        if (time_reached(t, slot.deadline_ms)) {
            fail_pending(slot, Status::Timeout);
            continue;
        }
        if (slot.attempts < cfg_.max_retransmit && time_reached(t, slot.next_retransmit_ms)) {
            const Status st = send_pending_message(slot, false);
            if (st != Status::Ok) {
                fail_pending(slot, st);
                continue;
            }
            ++slot.attempts;
            slot.next_retransmit_ms = t + next_interval(cfg_.retransmit_ms, slot.attempts);
        }
    }
    for (ObserveSlot& slot : observes_) {
        if (!slot.used || slot.active) continue;
        if (slot.awaiting_ack) {
            if (time_reached(t, slot.deadline_ms)) {
                fail_observe(slot, Status::Timeout);
            }
            continue;
        }
        if (time_reached(t, slot.deadline_ms)) {
            fail_observe(slot, Status::Timeout);
            continue;
        }
        if (slot.attempts < cfg_.max_retransmit && time_reached(t, slot.next_retransmit_ms)) {
            const Status st = send_observe_request(slot, 0u, Type::Con, false, false);
            if (st != Status::Ok) {
                fail_observe(slot, st);
                continue;
            }
            ++slot.attempts;
            slot.next_retransmit_ms = t + next_interval(cfg_.retransmit_ms, slot.attempts);
        }
    }
}

void Client::poll(uint32_t timeout_ms) noexcept
{
    tick();
    if (link_ == nullptr || link_failed_) {
        return;
    }
    if (!link_->is_open()) {
        emit_link_closed();
        return;
    }
    if (timeout_ms == 0u) {
        for (int i = 0; i < 64; ++i) {
            Result<size_t> r = link_->recv(std::span<uint8_t>(rx_buf_, sizeof(rx_buf_)), 0u);
            if (!r) {
                if (r.status() != Status::Timeout) {
                    emit_link_closed();
                }
                break;
            }
            if (r.value() == 0) {
                break;
            }
            handle_datagram(std::span<const uint8_t>(rx_buf_, r.value()));
            if (link_failed_ || link_ == nullptr) {
                break;
            }
        }
        tick();
        return;
    }
    uint32_t wait = timeout_ms;
    const uint32_t timer_wait = next_timer_delay(now());
    if (timer_wait < wait) {
        wait = timer_wait;
    }
    if (wait == 0u) {
        return;
    }
    Result<size_t> r = link_->recv(std::span<uint8_t>(rx_buf_, sizeof(rx_buf_)), wait);
    if (!r) {
        if (r.status() != Status::Timeout) {
            emit_link_closed();
            return;
        }
    } else if (r.value() > 0) {
        handle_datagram(std::span<const uint8_t>(rx_buf_, r.value()));
    }
    tick();
}

void Client::reset() noexcept
{
    for (PendingSlot& slot : pending_) {
        slot = PendingSlot{};
    }
    for (ObserveSlot& slot : observes_) {
        slot = ObserveSlot{};
    }
    assemble_len_ = 0;
    assemble_active_ = false;
    assemble_owner_ = 0;
    link_failed_ = false;
}

uint16_t Client::pending_count() const noexcept
{
    uint16_t count = 0;
    for (const PendingSlot& slot : pending_) {
        if (slot.used) ++count;
    }
    return count;
}

uint16_t Client::observe_count() const noexcept
{
    uint16_t count = 0;
    for (const ObserveSlot& slot : observes_) {
        if (slot.used) ++count;
    }
    return count;
}

void Client::handle_empty_ack(uint16_t mid) noexcept
{
    const uint32_t t = now();
    if (PendingSlot* slot = slot_by_mid(mid)) {
        if (!slot->awaiting_ack) {
            slot->awaiting_ack = true;
            slot->deadline_ms = t + cfg_.separate_response_timeout_ms;
        }
        return;
    }
    if (ObserveSlot* slot = observe_by_mid(mid)) {
        if (!slot->active && !slot->awaiting_ack) {
            slot->awaiting_ack = true;
            slot->deadline_ms = t + cfg_.separate_response_timeout_ms;
        }
    }
}

void Client::handle_reset(uint16_t mid) noexcept
{
    if (PendingSlot* slot = slot_by_mid(mid)) {
        fail_pending(*slot, Status::IoError);
        return;
    }
    if (ObserveSlot* slot = observe_by_mid(mid)) {
        fail_observe(*slot, Status::IoError);
    }
}

void Client::handle_response(PendingSlot& slot, const Message& msg) noexcept
{
    const std::span<const uint8_t> payload = msg.payload_view();

    if (msg.code == kContinue && slot.blockwise_out) {
        if (msg.has_block1) {
            if (block_num(msg.block1) != slot.block_num ||
                block_szx(msg.block1) != slot.block_szx) {
                fail_pending(slot, Status::ParseError);
                return;
            }
        }
        if (slot.block_num >= 0xFFFFFu) {
            fail_pending(slot, Status::ParseError);
            return;
        }
        const size_t next_offset = (static_cast<size_t>(slot.block_num) + 1u) *
                                   block_size(slot.block_szx);
        if (next_offset >= slot.payload_len) {
            fail_pending(slot, Status::ParseError);
            return;
        }
        ++slot.block_num;
        slot.mid = next_mid();
        const Status st = send_pending_message(slot, true);
        if (st != Status::Ok) {
            fail_pending(slot, st);
        }
        return;
    }

    if (msg.code == kRequestEntityTooLarge && slot.blockwise_out && msg.has_block1) {
        const uint8_t new_szx = block_szx(msg.block1);
        if (new_szx < slot.block_szx && new_szx <= 6u) {
            slot.block_szx = new_szx;
            slot.block_num = 0;
            slot.mid = next_mid();
            const Status st = send_pending_message(slot, true);
            if (st != Status::Ok) {
                fail_pending(slot, st);
            }
            return;
        }
    }

    if (code_is_success(msg.code)) {
        if (msg.has_block2 && block_more(msg.block2)) {
            const uint32_t num = block_num(msg.block2);
            const uint8_t szx = block_szx(msg.block2);
            if (szx > 6u || msg.payload == nullptr || payload.empty()) {
                fail_pending(slot, Status::ParseError);
                return;
            }
            const size_t bsz = block_size(szx);
            const size_t offset = static_cast<size_t>(num) * bsz;
            if (!slot.collecting_block2) {
                if (num != 0u || offset != 0u || payload.size() > bsz) {
                    fail_pending(slot, Status::ParseError);
                    return;
                }
                if (assemble_active_) {
                    fail_pending(slot, Status::NoMem);
                    return;
                }
                if (payload.size() > COGITOR_COAP_BLOCKWISE_MAX) {
                    fail_pending(slot, Status::NoMem);
                    return;
                }
                std::memcpy(assemble_, payload.data(), payload.size());
                assemble_len_ = static_cast<uint16_t>(payload.size());
                assemble_active_ = true;
                assemble_owner_ = slot.handle;
                slot.collecting_block2 = true;
                slot.block2_resp_szx = szx;
                slot.next_block2_num = 1u;
            } else {
                if (num != slot.next_block2_num || szx != slot.block2_resp_szx) {
                    fail_pending(slot, Status::ParseError);
                    return;
                }
                if (offset != assemble_len_ || offset > COGITOR_COAP_BLOCKWISE_MAX) {
                    fail_pending(slot, Status::ParseError);
                    return;
                }
                if (payload.size() > COGITOR_COAP_BLOCKWISE_MAX - offset) {
                    fail_pending(slot, Status::NoMem);
                    return;
                }
                std::memcpy(assemble_ + offset, payload.data(), payload.size());
                assemble_len_ = static_cast<uint16_t>(offset + payload.size());
                ++slot.next_block2_num;
            }
            slot.block2_req_active = true;
            slot.block2_req_num = slot.next_block2_num;
            slot.block2_req_szx = slot.block2_resp_szx;
            slot.mid = next_mid();
            const Status st = send_pending_message(slot, true);
            if (st != Status::Ok) {
                fail_pending(slot, st);
            }
            return;
        }

        if (slot.collecting_block2) {
            if (!msg.has_block2) {
                fail_pending(slot, Status::ParseError);
                return;
            }
            const uint32_t num = block_num(msg.block2);
            const uint8_t szx = block_szx(msg.block2);
            if (szx > 6u || num != slot.next_block2_num || szx != slot.block2_resp_szx) {
                fail_pending(slot, Status::ParseError);
                return;
            }
            const size_t offset = static_cast<size_t>(num) * block_size(szx);
            if (offset != assemble_len_ || offset > COGITOR_COAP_BLOCKWISE_MAX ||
                payload.size() > COGITOR_COAP_BLOCKWISE_MAX - offset) {
                fail_pending(slot, Status::NoMem);
                return;
            }
            if (!payload.empty()) {
                std::memcpy(assemble_ + offset, payload.data(), payload.size());
            }
            const uint16_t total = static_cast<uint16_t>(offset + payload.size());
            Event ev;
            ev.kind = EventKind::Response;
            ev.handle = slot.handle;
            ev.tag = slot.tag;
            ev.code = msg.code;
            ev.has_content_format = msg.has_content_format;
            ev.content_format = msg.content_format;
            ev.has_observe = msg.has_observe;
            ev.observe = msg.observe;
            ev.path_len = slot.path_len;
            if (slot.path_len > 0) {
                std::memcpy(ev.path, slot.path, slot.path_len);
            }
            ev.token_len = slot.token_len;
            if (slot.token_len > 0) {
                std::memcpy(ev.token, slot.token, slot.token_len);
            }
            ev.payload = assemble_;
            ev.payload_len = total;
            clear_assembly(slot.handle);
            release_pending(slot);
            emit(ev);
            return;
        }

        Event ev;
        ev.kind = EventKind::Response;
        ev.handle = slot.handle;
        ev.tag = slot.tag;
        ev.code = msg.code;
        ev.has_content_format = msg.has_content_format;
        ev.content_format = msg.content_format;
        ev.has_observe = msg.has_observe;
        ev.observe = msg.observe;
        ev.path_len = slot.path_len;
        if (slot.path_len > 0) {
            std::memcpy(ev.path, slot.path, slot.path_len);
        }
        ev.token_len = slot.token_len;
        if (slot.token_len > 0) {
            std::memcpy(ev.token, slot.token, slot.token_len);
        }
        ev.payload = payload.empty() ? nullptr : payload.data();
        ev.payload_len = static_cast<uint16_t>(payload.size());
        release_pending(slot);
        emit(ev);
        return;
    }

    Event ev;
    ev.kind = EventKind::Response;
    ev.handle = slot.handle;
    ev.tag = slot.tag;
    ev.code = msg.code;
    ev.has_content_format = msg.has_content_format;
    ev.content_format = msg.content_format;
    ev.has_observe = msg.has_observe;
    ev.observe = msg.observe;
    ev.path_len = slot.path_len;
    if (slot.path_len > 0) {
        std::memcpy(ev.path, slot.path, slot.path_len);
    }
    ev.token_len = slot.token_len;
    if (slot.token_len > 0) {
        std::memcpy(ev.token, slot.token, slot.token_len);
    }
    ev.payload = payload.empty() ? nullptr : payload.data();
    ev.payload_len = static_cast<uint16_t>(payload.size());
    release_pending(slot);
    emit(ev);
}

void Client::handle_observe_message(ObserveSlot& slot, const Message& msg) noexcept
{
    const std::span<const uint8_t> payload = msg.payload_view();

    if (!slot.active) {
        if (!code_is_success(msg.code)) {
            fail_observe(slot, Status::IoError, msg.code);
            return;
        }
        slot.active = true;
        slot.awaiting_ack = false;
        slot.attempts = 0;
        if (msg.has_observe) {
            slot.has_seq = true;
            slot.seq = msg.observe & 0xFFFFFFu;
        }
        if (payload.empty() || msg.payload == nullptr) {
            return;
        }
        if (msg.has_block2 && block_more(msg.block2)) {
            return;
        }
        Event ev;
        ev.kind = EventKind::ObserveNotification;
        ev.handle = slot.handle;
        ev.tag = slot.tag;
        ev.code = msg.code;
        ev.has_content_format = msg.has_content_format;
        ev.content_format = msg.content_format;
        ev.has_observe = msg.has_observe;
        ev.observe = msg.observe;
        ev.path_len = slot.path_len;
        if (slot.path_len > 0) {
            std::memcpy(ev.path, slot.path, slot.path_len);
        }
        ev.token_len = slot.token_len;
        if (slot.token_len > 0) {
            std::memcpy(ev.token, slot.token, slot.token_len);
        }
        ev.payload = payload.data();
        ev.payload_len = static_cast<uint16_t>(payload.size());
        emit(ev);
        return;
    }

    if (!code_is_success(msg.code)) {
        fail_observe(slot, Status::IoError, msg.code);
        return;
    }
    if (msg.has_block2 && block_more(msg.block2)) {
        return;
    }
    if (msg.has_observe) {
        const uint32_t seq = msg.observe & 0xFFFFFFu;
        if (slot.has_seq && !serial_newer(seq, slot.seq)) {
            return;
        }
        slot.has_seq = true;
        slot.seq = seq;
    }
    Event ev;
    ev.kind = EventKind::ObserveNotification;
    ev.handle = slot.handle;
    ev.tag = slot.tag;
    ev.code = msg.code;
    ev.has_content_format = msg.has_content_format;
    ev.content_format = msg.content_format;
    ev.has_observe = msg.has_observe;
    ev.observe = msg.observe;
    ev.path_len = slot.path_len;
    if (slot.path_len > 0) {
        std::memcpy(ev.path, slot.path, slot.path_len);
    }
    ev.token_len = slot.token_len;
    if (slot.token_len > 0) {
        std::memcpy(ev.token, slot.token, slot.token_len);
    }
    ev.payload = payload.empty() ? nullptr : payload.data();
    ev.payload_len = static_cast<uint16_t>(payload.size());
    emit(ev);
}

void Client::handle_datagram(std::span<const uint8_t> datagram) noexcept
{
    Message msg;
    bool unknown_critical = false;
    const Status decoded = decode(datagram, msg, &unknown_critical);
    if (decoded != Status::Ok) {
        if (datagram.size() >= 4u && (datagram[0] >> 6u) == 1u) {
            const Type t = static_cast<Type>((datagram[0] >> 4u) & 0x03u);
            if (t == Type::Con) {
                const uint16_t mid = static_cast<uint16_t>(
                    (static_cast<uint16_t>(datagram[2]) << 8u) | datagram[3]);
                send_rst(mid);
            }
        }
        return;
    }

    if (msg.code == kEmpty) {
        if (msg.type == Type::Ack) {
            handle_empty_ack(msg.mid);
        } else if (msg.type == Type::Con) {
            send_rst(msg.mid);
        } else if (msg.type == Type::Rst) {
            handle_reset(msg.mid);
        }
        return;
    }

    const std::span<const uint8_t> token(msg.token, msg.token_len);
    if (PendingSlot* slot = slot_by_token(token)) {
        if (msg.type == Type::Ack && msg.mid != slot->mid) {
            return;
        }
        if (msg.type == Type::Con) {
            send_ack(msg.mid);
        }
        handle_response(*slot, msg);
        return;
    }
    if (ObserveSlot* slot = observe_by_token(token)) {
        if (msg.type == Type::Ack && msg.mid != slot->mid) {
            return;
        }
        if (msg.type == Type::Con) {
            send_ack(msg.mid);
        }
        handle_observe_message(*slot, msg);
        return;
    }
    if (msg.type == Type::Con) {
        send_rst(msg.mid);
    }
}

} // namespace cogitor::proto::coap
