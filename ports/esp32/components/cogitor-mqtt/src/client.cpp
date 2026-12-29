#include "cogitor/proto/mqtt/client.hpp"

#include <cstring>

#include "cogitor/hal/system.hpp"

namespace cogitor::mqtt {

namespace {

constexpr uint32_t kMaxRemaining = 268435455u;

constexpr bool time_reached(uint32_t now, uint32_t deadline) noexcept
{
    return static_cast<int32_t>(now - deadline) >= 0;
}

size_t encode_varint(uint32_t value, uint8_t out[4]) noexcept
{
    size_t n = 0;
    do {
        uint8_t byte = static_cast<uint8_t>(value % 128u);
        value /= 128u;
        if (value > 0u) {
            byte = static_cast<uint8_t>(byte | 0x80u);
        }
        out[n++] = byte;
    } while (value > 0u);
    return n;
}

bool read_varint(const uint8_t* buf, size_t total, size_t& pos, uint32_t& out) noexcept
{
    uint32_t value = 0;
    uint32_t mult = 1;
    for (int i = 0; i < 4; ++i) {
        if (pos >= total) {
            return false;
        }
        const uint8_t byte = buf[pos++];
        value += static_cast<uint32_t>(byte & 0x7Fu) * mult;
        if ((byte & 0x80u) == 0u) {
            out = value;
            return true;
        }
        if (i == 3) {
            return false;
        }
        mult *= 128u;
    }
    return false;
}

bool read_string(const uint8_t* buf, size_t total, size_t& pos,
                 std::string_view& out) noexcept
{
    if (pos > total || total - pos < 2u) {
        return false;
    }
    const size_t n = (static_cast<size_t>(buf[pos]) << 8u) |
                     static_cast<size_t>(buf[pos + 1u]);
    pos += 2u;
    if (n > total - pos) {
        return false;
    }
    out = std::string_view(reinterpret_cast<const char*>(buf + pos), n);
    pos += n;
    return true;
}

bool fits_u16(std::string_view s) noexcept
{
    return s.size() <= 0xFFFFu;
}

bool put_bytes(uint8_t* buf, size_t cap, size_t& pos,
               const void* data, size_t len) noexcept
{
    if (len > cap - pos) {
        return false;
    }
    if (len > 0u) {
        std::memcpy(buf + pos, data, len);
    }
    pos += len;
    return true;
}

bool put_byte(uint8_t* buf, size_t cap, size_t& pos, uint8_t value) noexcept
{
    if (pos >= cap) {
        return false;
    }
    buf[pos++] = value;
    return true;
}

bool put_length_prefixed(uint8_t* buf, size_t cap, size_t& pos,
                         std::string_view s) noexcept
{
    if (!fits_u16(s) || !put_byte(buf, cap, pos, static_cast<uint8_t>(s.size() >> 8u)) ||
        !put_byte(buf, cap, pos, static_cast<uint8_t>(s.size() & 0xFFu))) {
        return false;
    }
    return put_bytes(buf, cap, pos, s.data(), s.size());
}

bool valid_publish_topic(std::string_view topic) noexcept
{
    if (topic.empty() || !fits_u16(topic)) {
        return false;
    }
    return topic.find('+') == std::string_view::npos &&
           topic.find('#') == std::string_view::npos;
}

} // namespace

Client::Client(hal::Stream& stream) noexcept : stream_(stream) {}

void Client::on_publish(function_ref<void(const PublishView&)> cb) noexcept
{
    on_publish_ = cb;
}

uint32_t Client::now_ms() const noexcept
{
    return clock_ != nullptr ? clock_() : hal::now_ms();
}

uint16_t Client::next_packet_id() noexcept
{
    ++packet_id_;
    if (packet_id_ == 0u) {
        packet_id_ = 1u;
    }
    return packet_id_;
}

void Client::mark_lost() noexcept
{
    connected_ = false;
    ping_outstanding_ = false;
    keep_alive_s_ = 0;
    rx_len_ = 0;
    stream_.close();
}

Status Client::fail_protocol() noexcept
{
    mark_lost();
    return Status::ProtocolError;
}

void Client::consume(size_t count) noexcept
{
    if (count >= rx_len_) {
        rx_len_ = 0;
        return;
    }
    std::memmove(rx_buf_, rx_buf_ + count, rx_len_ - count);
    rx_len_ -= count;
}

bool Client::write_packet(std::span<const uint8_t> head,
                          std::span<const uint8_t> tail) noexcept
{
    if (!stream_.is_open()) {
        connected_ = false;
        return false;
    }
    if (!stream_.write(head, tail)) {
        mark_lost();
        return false;
    }
    last_tx_ms_ = now_ms();
    return true;
}

Client::FrameState Client::inspect_frame(const uint8_t* buf, size_t len,
                                         FrameInfo& out) const noexcept
{
    if (len < 2u) {
        return FrameState::NeedMore;
    }
    uint32_t value = 0;
    uint32_t mult = 1;
    size_t pos = 1;
    for (int i = 0; i < 4; ++i) {
        if (pos >= len) {
            return FrameState::NeedMore;
        }
        const uint8_t byte = buf[pos++];
        value += static_cast<uint32_t>(byte & 0x7Fu) * mult;
        if ((byte & 0x80u) == 0u) {
            const size_t total = pos + static_cast<size_t>(value);
            if (total > COGITOR_MQTT_RX_BUF) {
                return FrameState::Bad;
            }
            out.header_len = pos;
            out.total = total;
            return len >= total ? FrameState::Complete : FrameState::NeedMore;
        }
        if (i == 3) {
            return FrameState::Bad;
        }
        mult *= 128u;
    }
    return FrameState::Bad;
}

Status Client::next_frame(uint32_t deadline, FrameInfo& out) noexcept
{
    for (;;) {
        FrameInfo info;
        const FrameState state = inspect_frame(rx_buf_, rx_len_, info);
        if (state == FrameState::Complete) {
            out = info;
            return Status::Ok;
        }
        if (state == FrameState::Bad) {
            return fail_protocol();
        }
        const uint32_t now = now_ms();
        if (time_reached(now, deadline)) {
            return Status::Timeout;
        }
        if (rx_len_ >= sizeof(rx_buf_)) {
            return fail_protocol();
        }
        const uint32_t wait = deadline - now;
        Result<size_t> r = stream_.read(
            std::span<uint8_t>(rx_buf_ + rx_len_, sizeof(rx_buf_) - rx_len_), wait);
        if (!r) {
            if (r.status() == cogitor::Status::Timeout) {
                return Status::Timeout;
            }
            mark_lost();
            return Status::ConnectionLost;
        }
        if (r.value() == 0u) {
            return Status::Timeout;
        }
        rx_len_ += r.value();
    }
}

Status Client::handle_publish(const uint8_t* buf, size_t total,
                              size_t header_len) noexcept
{
    const uint8_t flags = static_cast<uint8_t>(buf[0] & 0x0Fu);
    const uint8_t qos = static_cast<uint8_t>((flags >> 1u) & 0x03u);
    if (qos > 1u) {
        return fail_protocol();
    }
    size_t pos = header_len;
    std::string_view topic;
    if (!read_string(buf, total, pos, topic) || !valid_publish_topic(topic)) {
        return fail_protocol();
    }
    uint16_t pid = 0;
    if (qos == 1u) {
        if (total - pos < 2u) {
            return fail_protocol();
        }
        pid = static_cast<uint16_t>((static_cast<uint16_t>(buf[pos]) << 8u) |
                                    static_cast<uint16_t>(buf[pos + 1u]));
        pos += 2u;
        if (pid == 0u) {
            return fail_protocol();
        }
    }
    uint32_t props = 0;
    if (!read_varint(buf, total, pos, props) || props > total - pos) {
        return fail_protocol();
    }
    pos += props;

    if (qos == 1u) {
        const uint8_t ack[4] = {
            0x40u, 0x02u,
            static_cast<uint8_t>(pid >> 8u),
            static_cast<uint8_t>(pid & 0xFFu),
        };
        if (!write_packet(std::span<const uint8_t>(ack, sizeof(ack)))) {
            return Status::ConnectionLost;
        }
    }

    PublishView view;
    view.topic = topic;
    view.payload = std::span<const uint8_t>(buf + pos, total - pos);
    view.qos = qos == 1u ? QoS::AtLeastOnce : QoS::AtMostOnce;
    view.retain = (flags & 0x01u) != 0u;
    if (on_publish_) {
        in_callback_ = true;
        on_publish_(view);
        in_callback_ = false;
    }
    return connected_ ? Status::Ok : Status::ConnectionLost;
}

Status Client::process_inbound(const uint8_t* buf, size_t total,
                               size_t header_len) noexcept
{
    const uint8_t type = static_cast<uint8_t>(buf[0] >> 4u);
    const uint8_t flags = static_cast<uint8_t>(buf[0] & 0x0Fu);
    switch (type) {
    case 3:
        return handle_publish(buf, total, header_len);
    case 13:
        if (flags != 0u || total != header_len) {
            return fail_protocol();
        }
        ping_outstanding_ = false;
        return Status::Ok;
    case 14:
        mark_lost();
        return Status::ConnectionLost;
    case 4:
    case 9:
    case 11: {
        // Late/unsolicited ACK: validate the fixed header and packet id, then ignore.
        if (flags != 0u || total - header_len < 2u) {
            return fail_protocol();
        }
        const uint16_t pid = static_cast<uint16_t>(
            (static_cast<uint16_t>(buf[header_len]) << 8u) |
            static_cast<uint16_t>(buf[header_len + 1u]));
        if (pid == 0u) {
            return fail_protocol();
        }
        return Status::Ok;
    }
    default:
        return fail_protocol();
    }
}

Status Client::wait_connack(uint32_t timeout_ms) noexcept
{
    const uint32_t deadline = now_ms() + timeout_ms;
    FrameInfo fi;
    Status st = next_frame(deadline, fi);
    if (st != Status::Ok) {
        return st;
    }
    const uint8_t* p = rx_buf_;
    const size_t total = fi.total;
    if (static_cast<uint8_t>(p[0] >> 4u) != 2u || (p[0] & 0x0Fu) != 0u) {
        return fail_protocol();
    }
    size_t pos = fi.header_len;
    if (total - pos < 3u) {
        return fail_protocol();
    }
    const uint8_t ack_flags = p[pos++];
    if ((ack_flags & 0xFEu) != 0u) {
        return fail_protocol();
    }
    const uint8_t reason = p[pos++];
    uint32_t props = 0;
    if (!read_varint(p, total, pos, props) || props != total - pos) {
        return fail_protocol();
    }
    consume(total);
    if (reason != 0u) {
        return Status::Rejected;
    }
    return Status::Ok;
}

Status Client::wait_for_ack(uint16_t packet_id, uint8_t expected_type,
                            size_t expected_count) noexcept
{
    const uint32_t deadline = now_ms() + ack_timeout_ms_;
    for (;;) {
        FrameInfo fi;
        Status st = next_frame(deadline, fi);
        if (st != Status::Ok) {
            return st;
        }
        const uint8_t* p = rx_buf_;
        const size_t total = fi.total;
        const uint8_t type = static_cast<uint8_t>(p[0] >> 4u);
        const uint8_t flags = static_cast<uint8_t>(p[0] & 0x0Fu);

        if (type == 3u) {
            st = handle_publish(p, total, fi.header_len);
            consume(total);
            if (st != Status::Ok) {
                return st;
            }
            continue;
        }
        if (type == 13u) {
            if (flags != 0u || total != fi.header_len) {
                return fail_protocol();
            }
            ping_outstanding_ = false;
            consume(total);
            continue;
        }
        if (type == 14u) {
            mark_lost();
            return Status::ConnectionLost;
        }
        if (type != expected_type) {
            return fail_protocol();
        }
        if (flags != 0u) {
            return fail_protocol();
        }
        size_t pos = fi.header_len;
        if (total - pos < 2u) {
            return fail_protocol();
        }
        const uint16_t pid = static_cast<uint16_t>(
            (static_cast<uint16_t>(p[pos]) << 8u) |
            static_cast<uint16_t>(p[pos + 1u]));
        pos += 2u;
        if (pid != packet_id) {
            consume(total);
            continue;
        }

        if (expected_type == 4u) {
            bool rejected = false;
            if (pos < total) {
                const uint8_t reason = p[pos++];
                if (reason >= 0x80u) {
                    rejected = true;
                }
                if (pos < total) {
                    uint32_t props = 0;
                    if (!read_varint(p, total, pos, props) || props > total - pos) {
                        return fail_protocol();
                    }
                    pos += props;
                }
                if (pos != total) {
                    return fail_protocol();
                }
            }
            consume(total);
            return rejected ? Status::Rejected : Status::Ok;
        }

        uint32_t props = 0;
        if (!read_varint(p, total, pos, props) || props > total - pos) {
            return fail_protocol();
        }
        pos += props;
        if (total - pos != expected_count) {
            return fail_protocol();
        }
        bool rejected = false;
        for (size_t i = pos; i < total; ++i) {
            if (p[i] >= 0x80u) {
                rejected = true;
            }
        }
        consume(total);
        return rejected ? Status::Rejected : Status::Ok;
    }
}

Status Client::connect(std::string_view host, uint16_t port,
                       const ConnectConfig& cfg, uint32_t timeout_ms)
{
    if (host.empty()) {
        return Status::InvalidArg;
    }
    if (connected_ || in_callback_) {
        return Status::Busy;
    }
    const cogitor::Status opened = stream_.open(host, port, timeout_ms);
    if (opened != cogitor::Status::Ok) {
        if (opened == cogitor::Status::Timeout) {
            return Status::Timeout;
        }
        if (opened == cogitor::Status::InvalidArg) {
            return Status::InvalidArg;
        }
        return Status::IoError;
    }
    const Status hs = connect(cfg, timeout_ms);
    if (hs != Status::Ok) {
        (void)disconnect();
    }
    return hs;
}

Status Client::connect(const ConnectConfig& cfg, uint32_t timeout_ms)
{
    if (connected_ || in_callback_) {
        return Status::Busy;
    }
    if (!stream_.is_open()) {
        return Status::IoError;
    }
    const uint8_t will_qos = static_cast<uint8_t>(cfg.will_qos);
    if (will_qos > 1u) {
        return Status::InvalidArg;
    }
    const bool has_will = !cfg.will_topic.empty() || !cfg.will_payload.empty();
    if (has_will && cfg.will_topic.empty()) {
        return Status::InvalidArg;
    }
    if (!fits_u16(cfg.client_id) || !fits_u16(cfg.username) ||
        !fits_u16(cfg.password) || !fits_u16(cfg.will_topic) ||
        !fits_u16(cfg.will_payload)) {
        return Status::InvalidArg;
    }

    uint8_t flags = 0;
    if (cfg.clean_start) {
        flags = static_cast<uint8_t>(flags | 0x02u);
    }
    if (has_will) {
        flags = static_cast<uint8_t>(flags | 0x04u);
        flags = static_cast<uint8_t>(flags | static_cast<uint8_t>(will_qos << 3u));
        if (cfg.will_retain) {
            flags = static_cast<uint8_t>(flags | 0x20u);
        }
    }
    if (!cfg.username.empty()) {
        flags = static_cast<uint8_t>(flags | 0x80u);
    }
    if (!cfg.password.empty()) {
        flags = static_cast<uint8_t>(flags | 0x40u);
    }

    // Variable header: "MQTT" (6) + level (1) + flags (1) + keepalive (2) + props (1).
    size_t remaining = 11u + 2u + cfg.client_id.size();
    if (has_will) {
        remaining += 1u + 2u + cfg.will_topic.size() + 2u + cfg.will_payload.size();
    }
    if (!cfg.username.empty()) {
        remaining += 2u + cfg.username.size();
    }
    if (!cfg.password.empty()) {
        remaining += 2u + cfg.password.size();
    }
    if (remaining > kMaxRemaining) {
        return Status::NoMem;
    }

    uint8_t rem[4] = {};
    const size_t rem_len = encode_varint(static_cast<uint32_t>(remaining), rem);
    if (1u + rem_len + remaining > sizeof(tx_buf_)) {
        return Status::NoMem;
    }

    size_t pos = 0;
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x10u);
    (void)put_bytes(tx_buf_, sizeof(tx_buf_), pos, rem, rem_len);
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x00u);
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x04u);
    (void)put_bytes(tx_buf_, sizeof(tx_buf_), pos, "MQTT", 4u);
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x05u);
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, flags);
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(cfg.keep_alive_s >> 8u));
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(cfg.keep_alive_s & 0xFFu));
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x00u);
    (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, cfg.client_id);
    if (has_will) {
        (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x00u);
        (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, cfg.will_topic);
        (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, cfg.will_payload);
    }
    if (!cfg.username.empty()) {
        (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, cfg.username);
    }
    if (!cfg.password.empty()) {
        (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, cfg.password);
    }

    rx_len_ = 0;
    ping_outstanding_ = false;
    if (!write_packet(std::span<const uint8_t>(tx_buf_, pos))) {
        return Status::ConnectionLost;
    }

    const Status ack = wait_connack(timeout_ms);
    if (ack != Status::Ok) {
        mark_lost();
        return ack;
    }
    connected_ = true;
    keep_alive_s_ = cfg.keep_alive_s;
    last_tx_ms_ = now_ms();
    ping_outstanding_ = false;
    return Status::Ok;
}

Status Client::publish(const Publish& msg)
{
    if (!connected()) {
        return Status::ConnectionLost;
    }
    if (!valid_publish_topic(msg.topic)) {
        return Status::InvalidArg;
    }
    const uint8_t qos = static_cast<uint8_t>(msg.qos);
    if (qos > 1u) {
        return Status::InvalidArg;
    }
    const size_t overhead = 2u + msg.topic.size() + (qos == 1u ? 2u : 0u) + 1u;
    if (msg.payload.size() > kMaxRemaining ||
        msg.payload.size() > static_cast<size_t>(kMaxRemaining) - overhead) {
        return Status::InvalidArg;
    }
    const uint32_t remaining = static_cast<uint32_t>(overhead + msg.payload.size());
    uint16_t pid = 0;
    if (qos == 1u) {
        pid = next_packet_id();
    }

    uint8_t rem[4] = {};
    const size_t rem_len = encode_varint(remaining, rem);
    const size_t head_len = 1u + rem_len + overhead;
    if (head_len > sizeof(tx_buf_)) {
        return Status::NoMem;
    }

    size_t pos = 0;
    const uint8_t header = static_cast<uint8_t>(0x30u |
                                                (qos == 1u ? 0x02u : 0x00u) |
                                                (msg.retain ? 0x01u : 0x00u));
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, header);
    (void)put_bytes(tx_buf_, sizeof(tx_buf_), pos, rem, rem_len);
    (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, msg.topic);
    if (qos == 1u) {
        (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(pid >> 8u));
        (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(pid & 0xFFu));
    }
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x00u);

    if (!write_packet(std::span<const uint8_t>(tx_buf_, pos), msg.payload)) {
        return Status::ConnectionLost;
    }
    if (qos == 1u && !in_callback_) {
        return wait_for_ack(pid, 4u, 0u);
    }
    return Status::Ok;
}

Status Client::subscribe(std::span<const Subscription> subs)
{
    if (!connected()) {
        return Status::ConnectionLost;
    }
    if (in_callback_) {
        return Status::Busy;
    }
    if (subs.empty() || subs.size() > COGITOR_MQTT_MAX_SUBS) {
        return Status::InvalidArg;
    }
    size_t remaining = 3u; // packet id + properties length
    for (const Subscription& sub : subs) {
        if (sub.filter.empty() || !fits_u16(sub.filter) ||
            static_cast<uint8_t>(sub.qos) > 1u) {
            return Status::InvalidArg;
        }
        remaining += 2u + sub.filter.size() + 1u;
    }
    if (remaining > kMaxRemaining) {
        return Status::NoMem;
    }
    uint8_t rem[4] = {};
    const size_t rem_len = encode_varint(static_cast<uint32_t>(remaining), rem);
    if (1u + rem_len + remaining > sizeof(tx_buf_)) {
        return Status::NoMem;
    }

    const uint16_t pid = next_packet_id();
    size_t pos = 0;
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x82u);
    (void)put_bytes(tx_buf_, sizeof(tx_buf_), pos, rem, rem_len);
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(pid >> 8u));
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(pid & 0xFFu));
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x00u);
    for (const Subscription& sub : subs) {
        (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, sub.filter);
        (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(sub.qos));
    }

    if (!write_packet(std::span<const uint8_t>(tx_buf_, pos))) {
        return Status::ConnectionLost;
    }
    return wait_for_ack(pid, 9u, subs.size());
}

Status Client::unsubscribe(std::span<const std::string_view> filters)
{
    if (!connected()) {
        return Status::ConnectionLost;
    }
    if (in_callback_) {
        return Status::Busy;
    }
    if (filters.empty() || filters.size() > COGITOR_MQTT_MAX_SUBS) {
        return Status::InvalidArg;
    }
    size_t remaining = 3u;
    for (const std::string_view filter : filters) {
        if (filter.empty() || !fits_u16(filter)) {
            return Status::InvalidArg;
        }
        remaining += 2u + filter.size();
    }
    if (remaining > kMaxRemaining) {
        return Status::NoMem;
    }
    uint8_t rem[4] = {};
    const size_t rem_len = encode_varint(static_cast<uint32_t>(remaining), rem);
    if (1u + rem_len + remaining > sizeof(tx_buf_)) {
        return Status::NoMem;
    }

    const uint16_t pid = next_packet_id();
    size_t pos = 0;
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0xA2u);
    (void)put_bytes(tx_buf_, sizeof(tx_buf_), pos, rem, rem_len);
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(pid >> 8u));
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, static_cast<uint8_t>(pid & 0xFFu));
    (void)put_byte(tx_buf_, sizeof(tx_buf_), pos, 0x00u);
    for (const std::string_view filter : filters) {
        (void)put_length_prefixed(tx_buf_, sizeof(tx_buf_), pos, filter);
    }

    if (!write_packet(std::span<const uint8_t>(tx_buf_, pos))) {
        return Status::ConnectionLost;
    }
    return wait_for_ack(pid, 11u, filters.size());
}

Status Client::tick_keepalive(uint32_t now) noexcept
{
    if (!connected_ || keep_alive_s_ == 0u) {
        return Status::Ok;
    }
    if (ping_outstanding_) {
        if (time_reached(now, ping_sent_ms_ + ack_timeout_ms_)) {
            mark_lost();
            return Status::ConnectionLost;
        }
        return Status::Ok;
    }
    const uint32_t interval = static_cast<uint32_t>(keep_alive_s_) * 1000u;
    if (!time_reached(now, last_tx_ms_ + interval)) {
        return Status::Ok;
    }
    const uint8_t ping[2] = {0xC0u, 0x00u};
    if (!write_packet(std::span<const uint8_t>(ping, sizeof(ping)))) {
        return Status::ConnectionLost;
    }
    ping_outstanding_ = true;
    ping_sent_ms_ = now;
    return Status::Ok;
}

Status Client::poll(uint32_t timeout_ms)
{
    if (in_callback_) {
        return Status::Busy;
    }
    if (!connected()) {
        return Status::ConnectionLost;
    }
    const uint32_t start = now_ms();
    bool nonblocking_read_done = false;

    for (;;) {
        const uint32_t now = now_ms();
        Status st = tick_keepalive(now);
        if (st != Status::Ok) {
            return st;
        }

        bool processed = false;
        for (;;) {
            FrameInfo fi;
            const FrameState state = inspect_frame(rx_buf_, rx_len_, fi);
            if (state == FrameState::NeedMore) {
                break;
            }
            if (state == FrameState::Bad) {
                return fail_protocol();
            }
            st = process_inbound(rx_buf_, fi.total, fi.header_len);
            if (st != Status::Ok) {
                return st;
            }
            consume(fi.total);
            processed = true;
            if (!connected_) {
                return Status::ConnectionLost;
            }
        }
        if (processed) {
            return Status::Ok;
        }

        if (rx_len_ >= sizeof(rx_buf_)) {
            return fail_protocol();
        }

        if (timeout_ms == 0u) {
            if (nonblocking_read_done) {
                return Status::Ok;
            }
            nonblocking_read_done = true;
            Result<size_t> r = stream_.read(
                std::span<uint8_t>(rx_buf_ + rx_len_, sizeof(rx_buf_) - rx_len_), 0u);
            if (!r) {
                if (r.status() == cogitor::Status::Timeout) {
                    return Status::Ok;
                }
                mark_lost();
                return Status::ConnectionLost;
            }
            if (r.value() == 0u) {
                return Status::Ok;
            }
            rx_len_ += r.value();
            continue;
        }

        const uint32_t now2 = now_ms();
        const uint32_t deadline = start + timeout_ms;
        if (time_reached(now2, deadline)) {
            return Status::Ok;
        }
        uint32_t wait = deadline - now2;
        if (keep_alive_s_ > 0u) {
            if (ping_outstanding_) {
                const uint32_t ping_deadline = ping_sent_ms_ + ack_timeout_ms_;
                if (time_reached(now2, ping_deadline)) {
                    return tick_keepalive(now2);
                }
                const uint32_t left = ping_deadline - now2;
                if (left < wait) {
                    wait = left;
                }
            } else {
                const uint32_t due = last_tx_ms_ +
                                     static_cast<uint32_t>(keep_alive_s_) * 1000u;
                if (time_reached(now2, due)) {
                    wait = 0u;
                } else {
                    const uint32_t left = due - now2;
                    if (left < wait) {
                        wait = left;
                    }
                }
            }
        }

        Result<size_t> r = stream_.read(
            std::span<uint8_t>(rx_buf_ + rx_len_, sizeof(rx_buf_) - rx_len_), wait);
        if (!r) {
            if (r.status() == cogitor::Status::Timeout) {
                st = tick_keepalive(now_ms());
                return st == Status::Ok ? Status::Ok : st;
            }
            mark_lost();
            return Status::ConnectionLost;
        }
        if (r.value() == 0u) {
            // The port's wait expired (or returned early); let the next poll
            // tick keepalive deadlines instead of spinning here.
            st = tick_keepalive(now_ms());
            return st == Status::Ok ? Status::Ok : st;
        }
        rx_len_ += r.value();
    }
}

Status Client::disconnect() noexcept
{
    if (in_callback_) {
        return Status::Busy;
    }
    if (connected_ && stream_.is_open()) {
        const uint8_t pkt[2] = {0xE0u, 0x00u};
        (void)write_packet(std::span<const uint8_t>(pkt, sizeof(pkt)));
    }
    connected_ = false;
    ping_outstanding_ = false;
    keep_alive_s_ = 0;
    rx_len_ = 0;
    stream_.close();
    return Status::Ok;
}

bool Client::connected() const noexcept
{
    return connected_ && stream_.is_open();
}

} // namespace cogitor::mqtt
