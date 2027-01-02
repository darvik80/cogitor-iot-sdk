/* STM32H743 netbridge example: the node reaches the platform over MQTTS (TLS 1.2,
 * pinned platform CA) and serves its own status page over the same netlink.
 *
 * Two FreeRTOS tasks, no shared mutable protocol state between them:
 *   "app" - Loop, netbridge service, MQTT-over-TLS session, metrics;
 *   "web" - one accept() at a time, handed to cogitor::http::Server.
 * The web task only reads snapshots (service counters, netif address) and drives one
 * LED, so nothing here needs a mutex and the HTTP path cannot stall the session. */

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "FreeRTOS.h"
#include "task.h"

#include "lwip/tcpip.h"

#include "cogitor/app/netbridge_stm32.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/hal/mbedtls_tls.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/hal/stm32.hpp"
#include "cogitor/hal/system.hpp"
#include "cogitor/hal/tls.hpp"
#include "cogitor/http/server.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/mqtt_transport.hpp"
#include "cogitor/proto/mqtt/client.hpp"

#include "board/board.h"
#include "board/platform_ca.hpp"
#include "iot/identity.hpp"
#include "iot/telemetry.hpp"
#include "net/tcp_listener.hpp"
#include "netbridge_example_app.hpp"
#include "web/web_routes.hpp"

#ifndef COGITOR_EXAMPLE_HOST
#define COGITOR_EXAMPLE_HOST ""
#endif
#ifndef COGITOR_EXAMPLE_PORT
#define COGITOR_EXAMPLE_PORT 8883
#endif
#ifndef COGITOR_EXAMPLE_PRODUCT_ID
#define COGITOR_EXAMPLE_PRODUCT_ID ""
#endif
#ifndef COGITOR_EXAMPLE_DEVICE_ID
#define COGITOR_EXAMPLE_DEVICE_ID ""
#endif
#ifndef COGITOR_EXAMPLE_ACCESS_TOKEN
#define COGITOR_EXAMPLE_ACCESS_TOKEN ""
#endif
#ifndef COGITOR_EXAMPLE_FW_VERSION
#define COGITOR_EXAMPLE_FW_VERSION "1.0.0"
#endif
#ifndef COGITOR_EXAMPLE_WIFI_SSID
#define COGITOR_EXAMPLE_WIFI_SSID ""
#endif
#ifndef COGITOR_EXAMPLE_WIFI_PASSWORD
#define COGITOR_EXAMPLE_WIFI_PASSWORD ""
#endif
#ifndef COGITOR_EXAMPLE_HTTP_PORT
#define COGITOR_EXAMPLE_HTTP_PORT 80
#endif

namespace {

using namespace cogitor;

constexpr std::string_view kFwVersion = COGITOR_EXAMPLE_FW_VERSION;
constexpr std::string_view kMcu = "STM32H743VIT6";
constexpr uint16_t kHttpPort = static_cast<uint16_t>(COGITOR_EXAMPLE_HTTP_PORT);

/* 1883 is not a TLS port: accepting it here would mean plaintext credentials with
 * nothing in the build log to say so. */
static_assert(COGITOR_EXAMPLE_PORT != 1883,
              "this example speaks MQTTS only - use COGITOR_EXAMPLE_PORT=8883");

constexpr iot::DeviceConfig kDeviceConfig{
    COGITOR_EXAMPLE_HOST,
    static_cast<uint16_t>(COGITOR_EXAMPLE_PORT),
    COGITOR_EXAMPLE_PRODUCT_ID,
    COGITOR_EXAMPLE_DEVICE_ID,
    COGITOR_EXAMPLE_ACCESS_TOKEN,
};

/* Status JSON is ~450 bytes with every field populated; 1 KiB keeps the "does not
 * fit" branch reachable in the host tests without being reachable here. */
constexpr std::size_t kStatusScratchBytes = 1024u;
alignas(4) char g_status_scratch[kStatusScratchBytes];

class NoStorage final : public hal::Storage {
public:
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override
    {
        return Status::Unsupported;
    }
    Status erase(std::string_view) override { return Status::Unsupported; }
    Status commit() override { return Status::Unsupported; }
};

/// Seconds since scheduler start; IotService turns it into wall time with the
/// platform NTP offset, so no RTC or LWIP SNTP client is required.
int64_t boot_epoch_ms() noexcept
{
    return static_cast<int64_t>(hal::uptime_s()) * 1000;
}

app::NetbridgeStm32* g_netbridge = nullptr;
app::IotService* g_iot = nullptr;
bool g_led_on = false;

/// Copies a NUL-terminated string into storage that outlives fill().
std::string_view keep(char* dst, std::size_t cap, const char* src)
{
    const std::size_t len = std::strlen(src);
    const std::size_t n = len < cap - 1u ? len : cap - 1u;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
    return {dst, n};
}

/// Reports what the services know at this instant. The counters are plain words
/// written by the app task; a torn read would show one stale count on a page that
/// reloads every two seconds, which is why no lock is taken.
class Node final : public cogitor_example::web::StatusSource {
public:
    void fill(cogitor_example::NodeStatus& st) noexcept override
    {
        st.fw_version = kFwVersion;
        st.platform_host = kDeviceConfig.host;
        st.product_id = kDeviceConfig.product_id;
        st.device_id = kDeviceConfig.device_id;
        st.led_on = g_led_on;
        st.uptime_s = static_cast<uint32_t>(hal::uptime_s());
        st.heap_free = board_free_heap();
        st.iot_tls = true;

        if (g_netbridge != nullptr) {
            st.link_ready = g_netbridge->ready();
            st.link_baud = g_netbridge->baud();
            app::NetbridgeWifiStatus wifi;
            if (g_netbridge->wifi_status(wifi)) {
                st.wifi_associated = wifi.associated;
                st.rssi = wifi.rssi;
                st.channel = wifi.channel;
                st.ssid = keep(ssid_buf_, sizeof(ssid_buf_), wifi.ssid);
            }
        }

        st.net_up = hal::net_up();
        const Result<hal::IpAddress> ip = hal::net_ip();
        if (ip) {
            st.ip = keep(ip_buf_, sizeof(ip_buf_), ip.value().c_str());
        }

        if (g_iot != nullptr) {
            const app::IotServiceStats& s = g_iot->stats();
            st.iot_online = g_iot->online();
            st.ntp_synced = g_iot->ntp_synced();
            st.iot_connects = s.connects;
            st.iot_reconnects = s.reconnects;
            st.iot_connect_failures = s.connect_failures;
            st.metrics_sent = s.metrics_sent;
            const Status last = g_iot->last_connect_status();
            st.iot_last_error =
                last == Status::Ok ? "" : cogitor::status_name(last);
        }
    }

    bool set_led(bool on) noexcept override
    {
        board_led_heartbeat(on);
        g_led_on = on;
        return true;
    }

private:
    char ip_buf_[16] = {};
    char ssid_buf_[33] = {};
};

Node g_node;

/* ---- telemetry ------------------------------------------------------------ */

/* The source only sees string_views, so the bytes behind them have to outlive
 * write(); static buffers that the app task alone touches, which is the same
 * no-lock rule the status page uses. */
char g_tlm_ssid[33] = {};
char g_tlm_ip[16] = {};

bool fill_telemetry(cogitor_example::Telemetry& t) noexcept
{
    t.heap_free = board_free_heap();
    t.heap_min_free = board_min_heap();
    t.dram_total = board_total_dram();
    t.dram_free = board_free_dram();
    t.dram_min_free = board_min_free_dram();
    t.ccm_total = board_ccm_total();
    t.ccm_used = board_ccm_used();
    t.flash_total = board_flash_total();
    t.flash_used = board_flash_used();

    if (g_netbridge != nullptr) {
        t.link_ready = g_netbridge->ready();
        t.link_baud = g_netbridge->baud();
        const app::NetbridgeLinkStats ls = g_netbridge->link_stats();
        t.link_rx_frames = ls.rx_frames;
        t.link_tx_frames = ls.tx_frames;
        t.link_crc_errors = ls.crc_errors;
        t.link_oversize = ls.oversize;

        app::NetbridgeWifiStatus wifi;
        if (g_netbridge->wifi_status(wifi)) {
            t.wifi_associated = wifi.associated;
            t.wifi_rssi = wifi.rssi;
            t.wifi_channel = wifi.channel;
            t.wifi_ssid = keep(g_tlm_ssid, sizeof(g_tlm_ssid), wifi.ssid);
        }
    }

    if (hal::net_up()) {
        const Result<hal::IpAddress> ip = hal::net_ip();
        if (ip) {
            t.wifi_ip = keep(g_tlm_ip, sizeof(g_tlm_ip), ip.value().c_str());
        }
    }
    return true;
}

cogitor_example::TelemetrySource g_telemetry{&fill_telemetry};

/* ---- reported attributes -------------------------------------------------- */

/* Nothing here moves while the node runs - silicon, wiring, the clock the board
 * layer configured - so it is rendered once and re-sent on every connect, which
 * also repairs the platform-side record after an attribute wipe. */
alignas(4) char g_identity_json[192] = {};
std::string_view g_identity;
iot::Session* g_session = nullptr;

void publish_identity() noexcept
{
    if (g_session != nullptr && !g_identity.empty()) {
        (void)g_session->attribute_report(g_identity);
    }
}

/* ---- extensions tab ------------------------------------------------------- */

/* Two cards in the platform's Extensions tab: the link the whole firmware rides
 * on and the cloud client above it. Neither offers a stop - the panel is reached
 * through that client, and dropping the link would strand a device that is not
 * in hand. The image carries MQTT, so that is the only transport offered. */
constexpr const char* kIotManifest =
    R"json({"kind":"builtin","title":"Cogitor IoT Client","abi":2,"description":"MQTTS session to the Cogitor IoT platform","properties":[]})json";
constexpr const char* kNetlinkManifest =
    R"json({"kind":"builtin","title":"Netbridge link","abi":2,"description":"STM32 host side of the SPI/UART bridge to the network coprocessor","properties":[]})json";
constexpr const char* const kTransportList[] = {"mqtt", nullptr};
constexpr const char* const kIotSoftDeps[] = {"mqtt", nullptr};

const char* iot_manifest(void*) noexcept
{
    return kIotManifest;
}

const char* netlink_manifest(void*) noexcept
{
    return kNetlinkManifest;
}

bool iot_running(void* ctx) noexcept
{
    return static_cast<app::IotService*>(ctx)->online();
}

bool netlink_running(void* ctx) noexcept
{
    return static_cast<app::NetbridgeStm32*>(ctx)->ready();
}

bool netlink_start(void* ctx) noexcept
{
    return static_cast<app::NetbridgeStm32*>(ctx)->start();
}

/* ---- platform task -------------------------------------------------------- */

void app_task(void* /*arg*/)
{
    if (COGITOR_EXAMPLE_HOST[0] == '\0') {
        hal::log_write(hal::LogLevel::Error, "app", "COGITOR_EXAMPLE_HOST is empty");
        vTaskDelete(nullptr);
        return;
    }
    if (cogitor_example::kPlatformCaPem.empty()) {
        hal::log_write(hal::LogLevel::Error, "tls",
                       "no platform CA: fill board/platform_ca.hpp");
        vTaskDelete(nullptr);
        return;
    }

    /* auth=Ca and trust=Pinned are the defaults; this port has no system bundle. */
    static hal::TlsConfig kTlsConfig;
    kTlsConfig.ca_pem = cogitor_example::kPlatformCaPem;
    kTlsConfig.sni = kDeviceConfig.host;

    static NoStorage storage;
    static Loop loop(hal::loop_hooks());
    static hal::stm32::TcpStream tcp;
    static hal::mbedtls::TlsStream tls(tcp);
    static mqtt::Client client(tls);
    static iot::MqttTransport transport(client, kDeviceConfig);

    if (tls.configure(kTlsConfig) != Status::Ok) {
        hal::log_write(hal::LogLevel::Error, "tls", "stream rejected the CA pin");
    }

    app::IotServiceOptions iot_opts{};
    iot_opts.epoch_clock = &boot_epoch_ms;
    iot_opts.fw_version = kFwVersion;
    iot_opts.reboot = &hal::reboot;

    extensions::ExtensionServiceOptions ext_opts{};
    ext_opts.active_transport = "mqtt";
    ext_opts.available_transports = kTransportList;

    static cogitor_example::NetbridgeExampleApp example(transport, loop, kDeviceConfig,
                                                        storage, iot_opts, ext_opts);
    if (!example.setup()) {
        hal::log_write(hal::LogLevel::Error, "app", "service setup failed");
        vTaskDelete(nullptr);
        return;
    }

    /* Registered before bring-up so the very first frame carries them; a source
     * added later would be missing from the one published on connect. */
    if (example.metrics().add_source(g_telemetry) != Status::Ok) {
        hal::log_write(hal::LogLevel::Error, "app", "metrics source refused");
    }

    static const cogitor_example::Identity kIdentity{
        kMcu, COGITOR_EXAMPLE_NETLINK, board_sysclk_hz(), kHttpPort, true};
    const Result<std::size_t> identity = cogitor_example::render_identity(
        kIdentity, {g_identity_json, sizeof(g_identity_json)});
    if (identity) {
        g_identity = {g_identity_json, identity.value()};
        g_session = &example.session();
        /* app::IotService chains whatever callback it finds here and runs it after
         * its own online work, so the report goes out on a usable session. */
        example.session().on_online = fn<&publish_identity>();
    } else {
        hal::log_write(hal::LogLevel::Error, "iot", "identity does not fit in 192 B");
    }

    static app::NetbridgeStm32 netbridge;
    g_netbridge = &netbridge;
    g_iot = &example.iot();

    /* Before the service start chain: app::IotService chains the callbacks it finds, and a
     * handler installed after start() would displace its own online work. */
    const extensions::ExtensionDef netlink_def{
        .name = "netlink",
        .ops = extensions::ExtensionOps{.ctx = &netbridge,
                                       .manifest_json = &netlink_manifest,
                                       .start = &netlink_start,
                                       .running = &netlink_running},
    };
    const extensions::ExtensionDef iot_def{
        .name = "iot",
        .role = "core",
        .depends_on = "netlink",
        .soft_depends = kIotSoftDeps,
        .ops = extensions::ExtensionOps{.ctx = &example.iot(),
                                       .manifest_json = &iot_manifest,
                                       .start = &iot_running,
                                       .running = &iot_running},
    };
    if (!example.add_extension(netlink_def) || !example.add_extension(iot_def) ||
        !example.start_extensions()) {
        hal::log_write(hal::LogLevel::Error, "app", "extension service refused");
        vTaskDelete(nullptr);
        return;
    }

    hal::log_write(hal::LogLevel::Info, "app", "bring_up");
    const bool up = netbridge.init() && netbridge.start() && example.iot().init() &&
                    example.iot().start() && example.metrics().init() && example.metrics().start();
    hal::log_write(hal::LogLevel::Info, "app",
                   up ? "bring_up ok" : "services did not come up");
    if (up) {
        hal::log_write(hal::LogLevel::Info, "app",
                       netbridge.ready() ? "netlink ready" : "netlink not ready");
    }

    if (COGITOR_EXAMPLE_WIFI_SSID[0] != '\0') {
        const bool pushed = netbridge.set_wifi_credentials(COGITOR_EXAMPLE_WIFI_SSID,
                                                           COGITOR_EXAMPLE_WIFI_PASSWORD, true);
        hal::log_write(hal::LogLevel::Info, "app",
                       pushed ? "wifi credentials pushed" : "wifi credentials refused");
    } else {
        hal::log_write(hal::LogLevel::Info, "app", "no wifi credentials built in");
    }

    loop.run();
}

/* ---- web task ------------------------------------------------------------- */

void web_task(void* /*arg*/)
{
    static cogitor::http::Server server{cogitor::http::ServerOptions{
        .io_timeout_ms = 5000u,
        .max_requests_per_connection = 0u,
        .keep_alive = true,
    }};

    cogitor_example::web::install(g_node, {g_status_scratch, kStatusScratchBytes});
    if (cogitor_example::web::add_routes(server) != Status::Ok) {
        hal::log_write(hal::LogLevel::Error, "web", "routes not registered");
        vTaskDelete(nullptr);
        return;
    }

    static cogitor_example::net::Listener listener;
    if (listener.bind(kHttpPort) != Status::Ok) {
        hal::log_write(hal::LogLevel::Error, "web", "listen socket unavailable");
        vTaskDelete(nullptr);
        return;
    }
    hal::log_write(hal::LogLevel::Info, "web", "listening");

    /* One connection at a time: the page polls every two seconds and a status panel
     * needs no concurrency, which is also what keeps the memory profile fixed. */
    static cogitor_example::net::Accepted conn;
    uint32_t last_beat = 0u;
    for (;;) {
        /* A line every five seconds from the second task: the RAM log ring is the
         * only console here, and "the bridge went silent" is only meaningful if the
         * rest of the firmware kept running through it. */
        const uint32_t now = static_cast<uint32_t>(hal::now_ms());
        if (now - last_beat >= 5000u) {
            last_beat = now;
            char beat[96] = {};
            const Result<hal::IpAddress> addr = hal::net_ip();
            std::snprintf(beat, sizeof(beat), "beat link=%u net=%u ip=%s",
                          g_netbridge != nullptr && g_netbridge->ready(),
                          hal::net_up(), addr ? addr.value().c_str() : "-");
            hal::log_write(hal::LogLevel::Info, "app", std::string_view{beat});

            /* The reason of the last failed attempt, once per change: "the platform
             * shows offline" and "the broker refused the credentials" look the same
             * from outside, and only one of them is a platform problem. */
            static Status prev_fail = Status::Ok;
            if (g_iot != nullptr) {
                const Status f = g_iot->last_connect_status();
                if (f != prev_fail) {
                    prev_fail = f;
                    if (f != Status::Ok) {
                        char why[48] = {};
                        std::snprintf(why, sizeof(why), "connect failed: %s tries=%lu",
                                      cogitor::status_name(f),
                                      static_cast<unsigned long>(
                                          g_iot->stats().connect_failures));
                        hal::log_write(hal::LogLevel::Warn, "iot", std::string_view{why});
                    }
                }
            }
        }

        if (!listener.accept(conn, 500u)) {
            continue;
        }
        board_led_web(true);
        (void)server.handle_connection(conn);
        board_led_web(false);
        conn.close();
    }
}

} // namespace

int main()
{
    board_init();
    if (!mbedtls_port_init()) {
        hal::log_write(hal::LogLevel::Error, "tls", "entropy pool unavailable");
    }
    tcpip_init(nullptr, nullptr);

    /* Stacks are in words. The app task carries the TLS handshake (EC P-256 math on
     * top of 1 KiB records) and the netlink codec; the web task carries one
     * http::Connection plus the renderer's scratch use. */
    if (xTaskCreate(&app_task, "app", 2048u, nullptr, 4u, nullptr) != pdPASS ||
        xTaskCreate(&web_task, "web", 1536u, nullptr, 3u, nullptr) != pdPASS) {
        for (;;) {
        }
    }

    vTaskStartScheduler();
    for (;;) {
    }
}
