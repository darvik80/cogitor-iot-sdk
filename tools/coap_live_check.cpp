// Manual live check of the Cogitor IoT CoAP transport against a real platform.
// Not a ctest case: it needs network access and device credentials, which are
// read from the environment only so that no secret ever lands in the repository.
//
//   COGITOR_LIVE_HOST      platform host (default iot-mqtt.cogitor.dev)
//   COGITOR_LIVE_PORT      5683 plain / 5684 DTLS (default follows security)
//   COGITOR_LIVE_PRODUCT   product id (default Main)
//   COGITOR_LIVE_DEVICE    device id (required in every mode)
//   COGITOR_LIVE_TOKEN     device access token (required)
//   COGITOR_LIVE_PSK       PSK text for DTLS (default: SHA-256(token) as hex)
//   COGITOR_LIVE_SECURITY  plain | dtls (default plain)
//   COGITOR_LIVE_MODE      session | raw (default session)
//   COGITOR_LIVE_SECONDS   dwell time waiting for downlinks (default 20)
//   COGITOR_LIVE_RPC       RPC method registered for the downlink test (default ping)
//
// raw    drives proto::coap::Client directly and prints the CoAP response codes,
//        which answers "does the gateway accept our framing" without a session.
// session runs iot::Session over iot::CoapTransport exactly like firmware does:
// connect, uplinks, attribute fetch and the Observe downlinks.
//
// Exit code: 0 = the platform accepted the traffic, 2 = it answered but rejected
// the credentials (the wire path works), 1 = unreachable or a step failed.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

#include "cogitor/core/json.hpp"
#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/host.hpp"
#include "cogitor/iot/channel.hpp"
#include "cogitor/iot/coap_transport.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/iot/transport.hpp"
#include "cogitor/proto/coap/client.hpp"
#include "cogitor/proto/coap/types.hpp"

#ifdef COGITOR_LIVE_HAVE_DTLS
#include "cogitor/hal/mbedtls_dtls.hpp"
#endif

namespace {

using namespace cogitor;

std::string env_str(const char* name, std::string_view fallback = {})
{
    const char* raw = std::getenv(name);
    return (raw != nullptr && *raw != '\0') ? std::string(raw) : std::string(fallback);
}

int env_int(const char* name, int fallback)
{
    const char* raw = std::getenv(name);
    return (raw != nullptr && *raw != '\0') ? std::atoi(raw) : fallback;
}

uint64_t epoch_now_ms() noexcept
{
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count());
}

uint32_t deadline_from(int seconds) noexcept
{
    return hal::host::clock_now_ms() + static_cast<uint32_t>(seconds) * 1000u;
}

void print_json(const char* label, std::string_view json) noexcept
{
    constexpr std::size_t kKeep = 220;
    std::printf("      %s: %.*s%s\n", label,
                static_cast<int>(json.size() < kKeep ? json.size() : kKeep), json.data(),
                json.size() > kKeep ? "..." : "");
}

void print_code(unsigned code) noexcept
{
    std::printf("%u.%02u", code >> 5u, code & 0x1Fu);
}

// ---------------------------------------------------------------- raw mode --

struct RawProbe {
    std::string label;
    int accepted = 0;
    int rejected = 0;
    int failed = 0;
    int notifications = 0;

    void on_event(const proto::coap::Event& ev) noexcept
    {
        const bool notify = ev.kind == proto::coap::EventKind::ObserveNotification ||
                            ev.kind == proto::coap::EventKind::ObserveFailed;
        std::printf("[raw] %s %s -> ", notify ? "notify" : "resp", label.c_str());
        switch (ev.kind) {
        case proto::coap::EventKind::Response:
        case proto::coap::EventKind::ObserveNotification:
            print_code(ev.code);
            std::printf(" payload=%u", ev.payload_len);
            if (ev.has_observe) {
                std::printf(" observe=%u", ev.observe);
            }
            std::printf("\n");
            if (ev.payload != nullptr && ev.payload_len > 0) {
                print_json("body", std::string_view(
                    reinterpret_cast<const char*>(ev.payload), ev.payload_len));
            }
            if (ev.kind == proto::coap::EventKind::ObserveNotification) {
                ++notifications;
            }
            ((ev.code >> 5u) == 2u ? accepted : rejected)++;
            break;
        case proto::coap::EventKind::RequestFailed:
        case proto::coap::EventKind::ObserveFailed:
            std::printf("failed status=%d\n", static_cast<int>(ev.status));
            ++failed;
            break;
        case proto::coap::EventKind::LinkClosed:
            std::printf("link closed\n");
            break;
        }
        std::fflush(stdout);
    }
};

void drain(proto::coap::Client& client, int seconds) noexcept
{
    const uint32_t until = deadline_from(seconds);
    while (static_cast<int32_t>(until - hal::host::clock_now_ms()) > 0) {
        client.poll(100);
    }
}

int run_raw(const std::string& host, uint16_t port, const std::string& token, int dwell_s)
{
    hal::host::UdpDatagram udp;
    if (udp.open(host, port, 2000) != Status::Ok) {
        std::printf("[raw] udp open to %s:%u failed\n", host.c_str(), port);
        return 1;
    }
    proto::coap::Client client;
    RawProbe probe;
    client.set_link(&udp);
    client.set_clock(&hal::host::clock_now_ms);
    client.set_event_handler(bind<&RawProbe::on_event>(&probe));

    const std::string query = "token=" + token;
    static constexpr std::string_view kTelemetry = R"({"live":1,"probe":"coap_raw"})";

    probe.label = "GET v1/a";
    client.request(proto::coap::kGet, "v1/a", query, {},
                   static_cast<uint16_t>(iot::Channel::AttrResponse), false, -1);
    drain(client, 5);

    probe.label = "POST v1/t";
    client.request(proto::coap::kPost, "v1/t", query,
                   std::span<const uint8_t>(
                       reinterpret_cast<const uint8_t*>(kTelemetry.data()), kTelemetry.size()),
                   static_cast<uint16_t>(iot::Channel::Telemetry));
    drain(client, 5);

    probe.label = "OBSERVE v1/a/upd";
    client.observe("v1/a/upd", query, static_cast<uint16_t>(iot::Channel::AttrUpdate));
    drain(client, dwell_s);

    std::printf("[raw] accepted=%d rejected=%d notifications=%d failed=%d\n", probe.accepted,
                probe.rejected, probe.notifications, probe.failed);
    if (probe.accepted > 0) {
        return 0;
    }
    return (probe.rejected + probe.notifications) > 0 ? 2 : 1;
}

// ------------------------------------------------------------ session mode --

struct Sink {
    std::string rpc_method;
    int attr_updates = 0;
    int attr_responses = 0;
    int rpc_calls = 0;
    int ntp = 0;

    void on_attribute_update(std::string_view json) noexcept
    {
        ++attr_updates;
        std::printf("[down] desired attribute update\n");
        print_json("payload", json);
        std::fflush(stdout);
    }

    void on_attribute_response(std::string_view, std::string_view json) noexcept
    {
        ++attr_responses;
        std::printf("[down] attribute response\n");
        print_json("payload", json);
        std::fflush(stdout);
    }

    void on_ntp(const iot::NtpResult& r) noexcept
    {
        ++ntp;
        std::printf("[down] ntp server_recv=%lld server_send=%lld\n",
                    static_cast<long long>(r.server_recv_ms),
                    static_cast<long long>(r.server_send_ms));
        std::fflush(stdout);
    }

    int on_rpc(std::string_view params, JsonWriter& resp) noexcept
    {
        ++rpc_calls;
        std::printf("[down] rpc %s\n", rpc_method.c_str());
        print_json("params", params);
        std::fflush(stdout);
        const bool ok = resp.begin_object() && resp.key("pong") && resp.boolean(true) &&
                        resp.end_object();
        return ok ? 0 : 1;
    }
};

int run_session(iot::Transport& transport, const iot::DeviceConfig& cfg,
                hal::Storage& storage, const std::string& rpc_method, int dwell_s)
{
    Sink sink;
    sink.rpc_method = rpc_method;
    iot::Session session(transport, cfg, storage);
    session.on_attribute_update = bind<&Sink::on_attribute_update>(&sink);
    session.on_attribute_response = bind<&Sink::on_attribute_response>(&sink);
    session.on_ntp_response = bind<&Sink::on_ntp>(&sink);
    if (session.register_rpc(rpc_method, bind<&Sink::on_rpc>(&sink)) != Status::Ok) {
        std::printf("[session] rpc handler registration failed\n");
        return 1;
    }

    if (session.start() != Status::Ok) {
        std::printf("[session] start failed\n");
        return 1;
    }
    const uint32_t until = deadline_from(20);
    while (!session.online() && static_cast<int32_t>(until - hal::host::clock_now_ms()) > 0) {
        session.poll(100);
    }
    std::printf("[session] online=%d\n", session.online() ? 1 : 0);
    std::fflush(stdout);
    if (!session.online()) {
        session.stop();
        return 1;
    }

    std::printf("[session] uplinks: telemetry, attributes, ntp\n");
    (void)session.telemetry(R"({"live":1,"src":"coap_live_check"})");
    (void)session.attribute_report(R"({"fw":"coap-live-check"})");
    (void)session.request_attributes(true, true);
    (void)session.request_ntp(static_cast<int64_t>(epoch_now_ms()));

    const uint32_t dwell_until = deadline_from(dwell_s);
    uint32_t next_report = 0;
    while (static_cast<int32_t>(dwell_until - hal::host::clock_now_ms()) > 0) {
        session.poll(100);
        if (static_cast<int32_t>(next_report - hal::host::clock_now_ms()) <= 0) {
            next_report = hal::host::clock_now_ms() + 5000u;
            const bool ok = session.online();
            std::printf("[session] alive online=%d\n", ok ? 1 : 0);
            std::fflush(stdout);
            (void)session.telemetry(R"({"live":1,"beat":1})");
        }
    }

    std::printf("[session] attribute responses=%d desired updates=%d rpc=%d ntp=%d\n",
                sink.attr_responses, sink.attr_updates, sink.rpc_calls, sink.ntp);
    const int rc = sink.attr_responses > 0 ? 0 : 2;
    session.stop();
    return rc;
}

} // namespace

int main()
{
    const std::string host = env_str("COGITOR_LIVE_HOST", "iot-mqtt.cogitor.dev");
    const std::string product = env_str("COGITOR_LIVE_PRODUCT", "Main");
    const std::string device = env_str("COGITOR_LIVE_DEVICE");
    const std::string token = env_str("COGITOR_LIVE_TOKEN");
    const std::string psk = env_str("COGITOR_LIVE_PSK");
    const std::string security = env_str("COGITOR_LIVE_SECURITY", "plain");
    const std::string mode = env_str("COGITOR_LIVE_MODE", "session");
    const std::string rpc_method = env_str("COGITOR_LIVE_RPC", "ping");
    const bool dtls = security == "dtls";
#ifdef COGITOR_LIVE_HAVE_DTLS
    const bool have_dtls = dtls;
#else
    const bool have_dtls = false;
#endif
    const int port = env_int("COGITOR_LIVE_PORT", dtls ? 5684 : 5683);
    const int dwell_s = env_int("COGITOR_LIVE_SECONDS", 20);

    if (device.empty() || token.empty()) {
        std::fprintf(stderr,
                     "COGITOR_LIVE_DEVICE and COGITOR_LIVE_TOKEN are required\n");
        return 1;
    }
    if (dtls && !have_dtls) {
        std::fprintf(stderr,
                     "DTLS requested but this build has COGITOR_ENABLE_DTLS=OFF\n");
        return 1;
    }
    std::printf("cogitor coap live check: %s://%s:%d device=%s.%s mode=%s dwell=%ds\n",
                dtls ? "coaps" : "coap", host.c_str(), port, product.c_str(), device.c_str(),
                mode.c_str(), dwell_s);
    std::fflush(stdout);

    if (mode == "raw") {
        return run_raw(host, static_cast<uint16_t>(port), token, dwell_s);
    }

    iot::DeviceConfig cfg{};
    cfg.host = host;
    cfg.port = static_cast<uint16_t>(port);
    cfg.product_id = product;
    cfg.device_id = device;
    cfg.access_token = token;

    iot::CoapTransportOptions opts{};
    opts.security = dtls ? iot::CoapSecurity::DtlsPsk : iot::CoapSecurity::PlainUdp;
    opts.port = static_cast<uint16_t>(port);
    opts.epoch_clock = &epoch_now_ms;
    if (!psk.empty()) {
        opts.psk = std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(psk.data()),
                                            psk.size());
    }

    hal::host::UdpDatagram udp;
    hal::host::MemoryStorage storage;
#ifdef COGITOR_LIVE_HAVE_DTLS
    if (dtls) {
        hal::mbedtls::DtlsDatagram link(udp);
        iot::CoapTransport transport(link, cfg, opts);
        return run_session(transport, cfg, storage, rpc_method, dwell_s);
    }
#endif
    iot::CoapTransport transport(udp, cfg, opts);
    return run_session(transport, cfg, storage, rpc_method, dwell_s);
}
