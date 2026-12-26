#include "cogitor/iot/coap_transport.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cogitor/core/hex.hpp"
#include "cogitor/core/sha256.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/proto/coap/types.hpp"

namespace cogitor::iot {

namespace {

constexpr uint64_t kMinSyncedEpochMs = 1704067200000ULL; // 2024-01-01T00:00:00Z
constexpr uint32_t kOutboundQueueLimit = 24;

struct ObserveDef {
    Channel channel;
    std::string_view path;
};

constexpr ObserveDef kObserves[] = {
    {Channel::RpcRequest, "v1/r/cmd"},
    {Channel::AttrUpdate, "v1/a/upd"},
    {Channel::OtaUpdate, "v1/o/upd"},
};

bool time_reached(uint32_t now_ms, uint32_t when_ms) noexcept
{
    return static_cast<int32_t>(now_ms - when_ms) >= 0;
}

uint32_t time_until(uint32_t now_ms, uint32_t when_ms) noexcept
{
    const int32_t diff = static_cast<int32_t>(when_ms - now_ms);
    return diff > 0 ? static_cast<uint32_t>(diff) : 0u;
}

proto::coap::Client::Config make_client_config(const CoapTransportOptions& opts) noexcept
{
    proto::coap::Client::Config cfg{};
    cfg.response_timeout_ms = opts.response_timeout_ms;
    cfg.separate_response_timeout_ms = opts.separate_response_timeout_ms;
    cfg.retransmit_ms = opts.retransmit_ms;
    cfg.max_retransmit = opts.max_retransmit;
    cfg.initial_block_szx = opts.initial_block_szx;
    return cfg;
}

bool is_unreserved(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
}

bool build_query(char* dst, size_t cap, std::string_view token, uint16_t& out_len) noexcept
{
    static constexpr char kUpperHex[] = "0123456789ABCDEF";
    constexpr std::string_view prefix = "token=";
    if (token.empty() || cap < prefix.size()) {
        return false;
    }
    size_t pos = 0;
    for (const char c : prefix) {
        dst[pos++] = c;
    }
    for (const char c : token) {
        if (c == '\0') {
            return false;
        }
        if (is_unreserved(c)) {
            if (pos + 1u > cap) return false;
            dst[pos++] = c;
        } else {
            if (pos + 3u > cap) return false;
            const uint8_t byte = static_cast<uint8_t>(c);
            dst[pos++] = '%';
            dst[pos++] = kUpperHex[(byte >> 4u) & 0x0Fu];
            dst[pos++] = kUpperHex[byte & 0x0Fu];
        }
    }
    out_len = static_cast<uint16_t>(pos);
    return true;
}

void append_bytes(char* buf, size_t cap, size_t& len, std::string_view text) noexcept
{
    if (text.size() > cap - len) return;
    for (const char c : text) {
        buf[len++] = c;
    }
}

void append_uint(char* buf, size_t cap, size_t& len, uint64_t value) noexcept
{
    char tmp[24];
    size_t n = 0;
    if (value == 0u) {
        tmp[n++] = '0';
    } else {
        while (value > 0u && n < sizeof(tmp)) {
            tmp[n++] = static_cast<char>('0' + (value % 10u));
            value /= 10u;
        }
    }
    while (n > 0u) {
        if (len >= cap) return;
        buf[len++] = tmp[--n];
    }
}

} // namespace

CoapTransport::CoapTransport(hal::DtlsDatagram& link, const DeviceConfig& cfg,
                             const CoapTransportOptions& opts) noexcept
    : dtls_(&link), plain_(nullptr), link_(&link), cfg_(cfg), opts_(opts),
      coap_(make_client_config(opts))
{
}

CoapTransport::CoapTransport(hal::Datagram& plain_link, const DeviceConfig& cfg,
                             CoapTransportOptions opts) noexcept
    : dtls_(nullptr), plain_(&plain_link), link_(&plain_link), cfg_(cfg), opts_(opts),
      coap_(make_client_config(opts))
{
}

CoapTransport::~CoapTransport()
{
    stop();
}

std::string_view CoapTransport::host() const noexcept
{
    return opts_.host.empty() ? cfg_.host : opts_.host;
}

uint16_t CoapTransport::port() const noexcept
{
    if (opts_.port != 0u) {
        return opts_.port;
    }
    return opts_.security == CoapSecurity::DtlsPsk ? uint16_t{5684} : uint16_t{5683};
}

std::string_view CoapTransport::query() const noexcept
{
    if (opts_.security != CoapSecurity::PlainUdp || query_len_ == 0u) {
        return {};
    }
    return std::string_view(query_buf_, query_len_);
}

Status CoapTransport::prepare() noexcept
{
    if (dtls_ != nullptr && opts_.security != CoapSecurity::DtlsPsk) {
        return Status::InvalidArg;
    }
    if (dtls_ == nullptr && opts_.security != CoapSecurity::PlainUdp) {
        return Status::InvalidArg;
    }
    if (host().empty()) {
        return Status::InvalidArg;
    }

    if (dtls_ != nullptr) {
        identity_len_ = 0;
        if (!opts_.psk_identity.empty()) {
            if (opts_.psk_identity.size() > sizeof(identity_buf_)) {
                return Status::InvalidArg;
            }
            std::memcpy(identity_buf_, opts_.psk_identity.data(), opts_.psk_identity.size());
            identity_len_ = static_cast<uint16_t>(opts_.psk_identity.size());
        } else {
            if (cfg_.product_id.empty() || cfg_.device_id.empty()) {
                return Status::InvalidArg;
            }
            const size_t need = cfg_.product_id.size() + 1u + cfg_.device_id.size();
            if (need > sizeof(identity_buf_)) {
                return Status::InvalidArg;
            }
            size_t pos = 0;
            std::memcpy(identity_buf_ + pos, cfg_.product_id.data(), cfg_.product_id.size());
            pos += cfg_.product_id.size();
            identity_buf_[pos++] = '.';
            std::memcpy(identity_buf_ + pos, cfg_.device_id.data(), cfg_.device_id.size());
            pos += cfg_.device_id.size();
            identity_len_ = static_cast<uint16_t>(pos);
        }

        psk_len_ = 0;
        if (!opts_.psk.empty()) {
            if (opts_.psk.size() > sizeof(psk_buf_)) {
                return Status::InvalidArg;
            }
            std::memcpy(psk_buf_, opts_.psk.data(), opts_.psk.size());
            psk_len_ = static_cast<uint16_t>(opts_.psk.size());
        } else {
            if (cfg_.access_token.empty()) {
                return Status::InvalidArg;
            }
            const core::Sha256Digest digest = core::Sha256::hash(cfg_.access_token);
            const size_t n = core::hex_encode(
                std::span<const uint8_t>(digest.bytes, sizeof(digest.bytes)),
                std::span<char>(reinterpret_cast<char*>(psk_buf_), sizeof(psk_buf_)));
            if (n != sizeof(psk_buf_)) {
                return Status::NoMem;
            }
            psk_len_ = static_cast<uint16_t>(n);
        }

        hal::TlsConfig tls{};
        tls.auth = hal::TlsConfig::Auth::Psk;
        tls.psk_identity = std::string_view(identity_buf_, identity_len_);
        tls.psk = std::span<const uint8_t>(psk_buf_, psk_len_);
        const Status configured = dtls_->configure(tls);
        if (configured != Status::Ok) {
            return configured;
        }
    } else {
        if (cfg_.access_token.empty()) {
            return Status::InvalidArg;
        }
        if (!build_query(query_buf_, sizeof(query_buf_), cfg_.access_token, query_len_)) {
            return Status::NoMem;
        }
    }
    return Status::Ok;
}

void CoapTransport::clear_observes() noexcept
{
    for (uint16_t& handle : observe_handles_) {
        handle = 0;
    }
}

void CoapTransport::close_link() noexcept
{
    if (dtls_ != nullptr) {
        dtls_->close();
    } else if (plain_ != nullptr) {
        plain_->close();
    }
}

void CoapTransport::register_observes() noexcept
{
    if (!connected_ || link_ == nullptr || !link_->is_open()) {
        return;
    }
    const std::string_view q = query();
    for (size_t i = 0; i < sizeof(kObserves) / sizeof(kObserves[0]); ++i) {
        const ObserveDef& def = kObserves[i];
        if (coap_.has_observe(def.path)) {
            continue;
        }
        uint16_t handle = 0;
        if (coap_.observe(def.path, q, 0, &handle) == Status::Ok) {
            observe_handles_[i] = handle;
        }
    }
}

Status CoapTransport::connect_once() noexcept
{
    if (link_ == nullptr) {
        return Status::InvalidArg;
    }
    Status opened = Status::IoError;
    if (dtls_ != nullptr) {
        opened = dtls_->open(host(), port(), opts_.connect_timeout_ms);
    } else if (plain_ != nullptr) {
        opened = plain_->open(host(), port(), opts_.connect_timeout_ms);
    }
    if (opened != Status::Ok) {
        return opened;
    }

    coap_.reset();
    coap_.set_clock(clock_);
    coap_.set_event_handler(cogitor::bind<&CoapTransport::on_event>(this));
    coap_.set_link(link_);

    connected_ = true;
    reconnect_delay_armed_ = false;
    observe_retry_pending_ = false;
    keepalive_at_ms_ = clock_() + static_cast<uint32_t>(opts_.keepalive_s) * 1000u;
    clear_observes();
    register_observes();

    if (on_connected) {
        on_connected();
    }
    if (started_ && connected_) {
        send_heartbeat();
    }
    return Status::Ok;
}

void CoapTransport::schedule_reconnect(uint32_t now) noexcept
{
    uint32_t min_ms = opts_.reconnect_min_ms;
    const uint32_t max_ms = opts_.reconnect_max_ms < min_ms ? min_ms : opts_.reconnect_max_ms;
    if (!reconnect_delay_armed_) {
        reconnect_delay_ms_ = min_ms;
        reconnect_delay_armed_ = true;
    }
    next_reconnect_at_ms_ = now + reconnect_delay_ms_;
    const uint64_t doubled = static_cast<uint64_t>(reconnect_delay_ms_) * 2u;
    reconnect_delay_ms_ = doubled > max_ms ? max_ms : static_cast<uint32_t>(doubled);
}

Status CoapTransport::start()
{
    if (started_) {
        return Status::Ok;
    }
    const Status prepared = prepare();
    if (prepared != Status::Ok) {
        return prepared;
    }
    clock_ = opts_.clock != nullptr ? opts_.clock : &hal::now_ms;
    coap_.set_clock(clock_);
    coap_.set_event_handler(cogitor::bind<&CoapTransport::on_event>(this));

    started_ = true;
    const Status st = connect_once();
    if (st != Status::Ok) {
        started_ = false;
        connected_ = false;
        coap_.set_link(nullptr);
        coap_.reset();
        close_link();
        clear_observes();
        return st;
    }
    return Status::Ok;
}

void CoapTransport::stop() noexcept
{
    const bool was_connected = connected_;
    started_ = false;
    if (link_ != nullptr && link_->is_open()) {
        for (const uint16_t handle : observe_handles_) {
            if (handle != 0) {
                coap_.unobserve(handle);
            }
        }
    }
    coap_.reset();
    coap_.set_link(nullptr);
    close_link();
    clear_observes();
    observe_retry_pending_ = false;
    reconnect_delay_armed_ = false;
    connected_ = false;
    if (was_connected && on_disconnected) {
        on_disconnected();
    }
}

bool CoapTransport::connected() const noexcept
{
    return started_ && connected_ && link_ != nullptr && link_->is_open();
}

void CoapTransport::send_heartbeat() noexcept
{
    if (!connected_) {
        return;
    }
    last_heartbeat_ms_ = clock_();
    char buf[128];
    size_t len = 0;
    append_bytes(buf, sizeof(buf), len, "{\"id\":\"");
    append_uint(buf, sizeof(buf), len, ++heartbeat_seq_);
    append_bytes(buf, sizeof(buf), len, "\",\"online\":true");
    if (opts_.epoch_clock != nullptr) {
        const uint64_t epoch_ms = opts_.epoch_clock();
        if (epoch_ms >= kMinSyncedEpochMs) {
            append_bytes(buf, sizeof(buf), len, ",\"ts\":");
            append_uint(buf, sizeof(buf), len, epoch_ms);
        }
    }
    append_bytes(buf, sizeof(buf), len, "}");
    if (len > 0u) {
        (void)send(Channel::Status, std::string_view(buf, len));
    }
}

void CoapTransport::tick_transport(uint32_t now) noexcept
{
    if (!connected_) {
        return;
    }
    const uint32_t period_ms = static_cast<uint32_t>(opts_.heartbeat_s) * 1000u;
    if (period_ms > 0u && time_reached(now, last_heartbeat_ms_ + period_ms)) {
        send_heartbeat();
    }
    const uint32_t ka_ms = static_cast<uint32_t>(opts_.keepalive_s) * 1000u;
    if (ka_ms > 0u && time_reached(now, keepalive_at_ms_)) {
        (void)coap_.ping();
        keepalive_at_ms_ = now + ka_ms;
    }
    if (observe_retry_pending_ && time_reached(now, observe_retry_at_ms_)) {
        observe_retry_pending_ = false;
        register_observes();
    }
}

void CoapTransport::poll(uint32_t timeout_ms) noexcept
{
    if (!started_) {
        return;
    }
    uint32_t now = clock_();
    if (!connected_) {
        if (!time_reached(now, next_reconnect_at_ms_)) {
            return;
        }
        const Status st = connect_once();
        if (st != Status::Ok) {
            schedule_reconnect(now);
            return;
        }
        now = clock_();
        if (!connected_) {
            return;
        }
    }

    tick_transport(now);
    if (!connected_ || !started_) {
        return;
    }

    uint32_t wait = timeout_ms;
    const uint32_t period_ms = static_cast<uint32_t>(opts_.heartbeat_s) * 1000u;
    if (period_ms > 0u) {
        const uint32_t left = time_until(now, last_heartbeat_ms_ + period_ms);
        if (left < wait) {
            wait = left;
        }
    }
    if (observe_retry_pending_) {
        const uint32_t left = time_until(now, observe_retry_at_ms_);
        if (left < wait) {
            wait = left;
        }
    }
    const uint32_t ka_ms = static_cast<uint32_t>(opts_.keepalive_s) * 1000u;
    if (ka_ms > 0u) {
        const uint32_t left = time_until(now, keepalive_at_ms_);
        if (left < wait) {
            wait = left;
        }
    }
    coap_.poll(wait);
    if (started_ && connected_) {
        tick_transport(clock_());
    }
}

Status CoapTransport::send(Channel ch, std::string_view json, QoS qos, bool retain)
{
    (void)qos;
    (void)retain;
    if (is_downlink(ch) || json.empty()) {
        return Status::InvalidArg;
    }
    if (!connected()) {
        return Status::Closed;
    }
    const bool urgent = (ch == Channel::RpcResponse);
    if (!urgent && coap_.pending_count() >= kOutboundQueueLimit) {
        return Status::Busy;
    }

    uint8_t method = proto::coap::kPost;
    std::string_view path;
    uint16_t tag = 0;
    int content_format = static_cast<int>(proto::coap::kFormatJson);
    char path_buf[COGITOR_COAP_PATH_MAX + 1];

    switch (ch) {
    case Channel::NtpRequest:
        path = "v1/ntp";
        tag = static_cast<uint16_t>(Channel::NtpResponse);
        break;
    case Channel::OtaProgress:
        path = "v1/o/prog";
        break;
    case Channel::AttrRequest:
        method = proto::coap::kGet;
        path = "v1/a";
        content_format = -1;
        tag = static_cast<uint16_t>(Channel::AttrResponse);
        break;
    default: {
        const std::string_view tail = channelPath(ch);
        if (tail.empty() || 3u + tail.size() > COGITOR_COAP_PATH_MAX) {
            return Status::InvalidArg;
        }
        path_buf[0] = 'v';
        path_buf[1] = '1';
        path_buf[2] = '/';
        std::memcpy(path_buf + 3, tail.data(), tail.size());
        path = std::string_view(path_buf, 3u + tail.size());
        break;
    }
    }

    const std::span<const uint8_t> payload =
        ch == Channel::AttrRequest
            ? std::span<const uint8_t>{}
            : std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(json.data()),
                                       json.size());
    return coap_.request(method, path, query(), payload, tag, urgent, content_format, -1);
}

bool CoapTransport::classify(std::string_view resource_path, Channel& out) noexcept
{
    std::string_view path = resource_path;
    if (!path.empty() && path.front() == '/') {
        path.remove_prefix(1);
    }
    while (!path.empty() && path.back() == '/') {
        path.remove_suffix(1);
    }
    for (const ObserveDef& def : kObserves) {
        if (path == def.path) {
            out = def.channel;
            return true;
        }
    }
    if (path == "v1/ntp" || path == "ntp" || path == "v1/n/res" || path == "n/res") {
        out = Channel::NtpResponse;
        return true;
    }
    if (path == "v1/a/req" || path == "a/req" || path == "v1/a" ||
        path == "v1/a/res" || path == "a/res") {
        out = Channel::AttrResponse;
        return true;
    }
    return false;
}

void CoapTransport::handle_response_event(const proto::coap::Event& ev) noexcept
{
    if (!proto::coap::code_is_success(ev.code) || ev.payload == nullptr ||
        ev.payload_len == 0u) {
        return;
    }
    Channel ch = Channel::AttrResponse;
    bool found = false;
    if (ev.tag == static_cast<uint16_t>(Channel::AttrResponse)) {
        ch = Channel::AttrResponse;
        found = true;
    } else if (ev.tag == static_cast<uint16_t>(Channel::NtpResponse)) {
        ch = Channel::NtpResponse;
        found = true;
    } else {
        found = classify(std::string_view(ev.path, ev.path_len), ch);
    }
    if (!found || !on_message) {
        return;
    }
    on_message(ch, std::string_view(reinterpret_cast<const char*>(ev.payload), ev.payload_len));
}

void CoapTransport::handle_notification(const proto::coap::Event& ev) noexcept
{
    if (proto::coap::code_is_error(ev.code) || ev.payload == nullptr || ev.payload_len == 0u) {
        return;
    }
    Channel ch{};
    if (!classify(std::string_view(ev.path, ev.path_len), ch)) {
        return;
    }
    const std::string_view body(reinterpret_cast<const char*>(ev.payload), ev.payload_len);
    if (body == "{}" || body == "null" || body == "not found" || body == "Not Found") {
        return;
    }
    if (on_message) {
        on_message(ch, body);
    }
}

void CoapTransport::handle_link_closed() noexcept
{
    const bool was_connected = connected_;
    connected_ = false;
    coap_.set_link(nullptr);
    coap_.reset();
    close_link();
    clear_observes();
    observe_retry_pending_ = false;
    if (was_connected && on_disconnected) {
        on_disconnected();
    }
    if (started_) {
        schedule_reconnect(clock_());
    }
}

void CoapTransport::on_event(const proto::coap::Event& ev) noexcept
{
    switch (ev.kind) {
    case proto::coap::EventKind::Response:
        handle_response_event(ev);
        break;
    case proto::coap::EventKind::ObserveNotification:
        handle_notification(ev);
        break;
    case proto::coap::EventKind::ObserveFailed: {
        for (uint16_t& handle : observe_handles_) {
            if (handle == ev.handle) {
                handle = 0;
            }
        }
        observe_retry_pending_ = true;
        const uint32_t delay = opts_.reconnect_min_ms > 0u ? opts_.reconnect_min_ms : 1u;
        observe_retry_at_ms_ = clock_() + delay;
        break;
    }
    case proto::coap::EventKind::LinkClosed:
        handle_link_closed();
        break;
    case proto::coap::EventKind::RequestFailed:
        break;
    }
}

} // namespace cogitor::iot
