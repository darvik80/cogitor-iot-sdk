/* Host tests for the STM32 example's telemetry source.
 *
 * The source is the only part of the firmware whose output the platform keeps, and
 * on a board there is no way to see a frame before it is published. Every branch is
 * driven from a plain snapshot here: memory and link keys always, the Wi-Fi block only
 * after an association, the optional strings only when known, and a provider that
 * declines the frame. */

#include "harness.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "cogitor/app/metrics_service.hpp"
#include "cogitor/core/json.hpp"
#include "iot/telemetry.hpp"

namespace {

using namespace cogitor;
using namespace cogitor_example;

/// The longest SSID the netlink codec can carry: 32 characters, no room for a NUL.
constexpr char g_ssid_32[] = "0123456789abcdef0123456789abcdef";

Telemetry g_snapshot;

bool provide(Telemetry& out) noexcept
{
    out = g_snapshot;
    return true;
}

bool refuse(Telemetry&) noexcept
{
    return false;
}

bool contains(std::string_view hay, std::string_view needle)
{
    return hay.find(needle) != std::string_view::npos;
}

struct Frame {
    bool wrote = false;
    bool overflowed = false;
    std::string json;
};

/* Builds one frame the way app::MetricsService does: the object and its uptime key
 * are already open, the source appends, and an overflow drops the frame. */
Frame build(TelemetrySource& src, std::span<char> buf)
{
    JsonWriter w(buf);
    (void)(w.begin_object() && w.key("uptimeSeconds") && w.u64(42u));
    Frame f;
    f.wrote = src.write(w);
    f.overflowed = w.overflowed();
    if (!f.overflowed && w.end_object()) {
        const Result<size_t> r = w.finish();
        if (r) {
            f.json.assign(buf.data(), r.value());
        }
    }
    return f;
}

Telemetry connected()
{
    Telemetry t;
    t.heap_free = 41943u;
    t.heap_min_free = 18124u;
    t.dram_total = 884736u;
    t.dram_free = 621440u;
    t.dram_min_free = 604160u;
    t.ccm_total = 131072u;
    t.ccm_used = 43008u;
    t.flash_total = 2097152u;
    t.flash_used = 346772u;
    t.link_baud = 5000000u;
    t.link_rx_frames = 12874u;
    t.link_tx_frames = 9231u;
    t.link_crc_errors = 3u;
    t.link_oversize = 1u;
    t.link_ready = true;
    t.wifi_associated = true;
    t.wifi_rssi = -57;
    t.wifi_channel = 6u;
    t.wifi_ssid = "lab-2.4";
    t.wifi_ip = "192.168.1.61";
    return t;
}

void test_heap_and_link_always()
{
    g_snapshot = connected();
    g_snapshot.wifi_associated = false;
    alignas(4) char buf[512] = {};
    TelemetrySource src{&provide};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(f.wrote);
    CHECK(!f.overflowed);

    JsonReader r{f.json};
    std::string_view raw;
    int64_t n = 0;
    bool flag = false;
    CHECK(r.find("freeHeap", raw) && JsonReader::as_i64(raw, n) && n == 41943);
    CHECK(r.find("minFreeHeap", raw) && JsonReader::as_i64(raw, n) && n == 18124);
    CHECK(r.find("totalDram", raw) && JsonReader::as_i64(raw, n) && n == 884736);
    CHECK(r.find("freeDram", raw) && JsonReader::as_i64(raw, n) && n == 621440);
    CHECK(r.find("minFreeDram", raw) && JsonReader::as_i64(raw, n) && n == 604160);
    CHECK(r.find("ccmTotalBytes", raw) && JsonReader::as_i64(raw, n) && n == 131072);
    CHECK(r.find("ccmUsedBytes", raw) && JsonReader::as_i64(raw, n) && n == 43008);
    /* Flash is not RAM and the card must not blur them: the storage pair carries the
     * array, the dram family carries the SRAM. */
    CHECK(r.find("storageTotalBytes", raw) && JsonReader::as_i64(raw, n) && n == 2097152);
    CHECK(r.find("storageUsedBytes", raw) && JsonReader::as_i64(raw, n) && n == 346772);
    CHECK(r.find("linkBaud", raw) && JsonReader::as_i64(raw, n) && n == 5000000);
    CHECK(r.find("linkRxFrames", raw) && JsonReader::as_i64(raw, n) && n == 12874);
    CHECK(r.find("linkTxFrames", raw) && JsonReader::as_i64(raw, n) && n == 9231);
    CHECK(r.find("linkReady", raw) && JsonReader::as_bool(raw, flag) && flag);
    /* A pool size is not a memory specification for the part: `totalHeap` was read
     * as one on the device card, so the frame must not grow it back. */
    CHECK(!contains(f.json, "totalHeap"));
    CHECK(!r.find("wifiConnected", raw));
    CHECK(!r.find("wifiRssi", raw));
    CHECK(!r.find("wifiSsid", raw));
    CHECK(!r.find("wifiIp", raw));
}

/* A line that never handshakes is exactly when the counters carry the diagnosis, so
 * they stay in the frame with linkReady false. */
void test_counters_while_link_down()
{
    g_snapshot = connected();
    g_snapshot.link_ready = false;
    g_snapshot.wifi_associated = false;
    g_snapshot.heap_free = 0u;
    alignas(4) char buf[512] = {};
    TelemetrySource src{&provide};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(f.wrote);

    JsonReader r{f.json};
    std::string_view raw;
    int64_t n = 0;
    bool flag = true;
    CHECK(r.find("linkReady", raw) && JsonReader::as_bool(raw, flag) && !flag);
    CHECK(r.find("linkCrcErrors", raw) && JsonReader::as_i64(raw, n) && n == 3);
    CHECK(r.find("linkOversize", raw) && JsonReader::as_i64(raw, n) && n == 1);
    CHECK(r.find("freeHeap", raw) && JsonReader::as_i64(raw, n) && n == 0);
}

void test_wifi_block()
{
    g_snapshot = connected();
    alignas(4) char buf[512] = {};
    TelemetrySource src{&provide};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(f.wrote);

    JsonReader r{f.json};
    std::string_view raw;
    std::string_view out;
    int64_t n = 0;
    bool flag = false;
    CHECK(r.find("wifiConnected", raw) && JsonReader::as_bool(raw, flag) && flag);
    CHECK(r.find("wifiRssi", raw) && JsonReader::as_i64(raw, n) && n == -57);
    CHECK(r.find("wifiChannel", raw) && JsonReader::as_i64(raw, n) && n == 6);
    CHECK(r.find("wifiSsid", raw) &&
          JsonReader::as_string(raw, {buf, sizeof(buf)}, out) && out == "lab-2.4");
    CHECK(r.find("wifiIp", raw) &&
          JsonReader::as_string(raw, {buf, sizeof(buf)}, out) && out == "192.168.1.61");
}

/* Associated but nothing known yet: the bridge reported the link before it filled
 * in the SSID, and DHCP has not answered. An empty string would overwrite a value
 * the dashboard already has. */
void test_wifi_optional_fields()
{
    g_snapshot = connected();
    g_snapshot.wifi_ssid = {};
    g_snapshot.wifi_ip = {};
    alignas(4) char buf[512] = {};
    TelemetrySource src{&provide};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(f.wrote);

    JsonReader r{f.json};
    std::string_view raw;
    int64_t n = 0;
    CHECK(r.find("wifiConnected", raw));
    CHECK(r.find("wifiRssi", raw) && JsonReader::as_i64(raw, n) && n == -57);
    CHECK(!r.find("wifiSsid", raw));
    CHECK(!r.find("wifiIp", raw));
}

void test_string_escaping()
{
    g_snapshot = connected();
    g_snapshot.wifi_ssid = "lab\"2.4\\";
    alignas(4) char buf[512] = {};
    TelemetrySource src{&provide};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(f.wrote);
    CHECK(contains(f.json, R"("wifiSsid":"lab\"2.4\\")"));

    JsonReader r{f.json};
    std::string_view raw;
    std::string_view out;
    CHECK(r.find("wifiSsid", raw) &&
          JsonReader::as_string(raw, {buf, sizeof(buf)}, out) && out == g_snapshot.wifi_ssid);
}

void test_provider_refused()
{
    TelemetrySource src{&refuse};
    alignas(4) char buf[512] = {};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(!f.wrote);
    CHECK(f.json == R"({"uptimeSeconds":42})");
}

/* A source with nothing to ask the node for must not fabricate a frame of zeros:
 * every key would read as "heap exhausted, link dead". */
void test_no_provider()
{
    TelemetrySource src{nullptr};
    alignas(4) char buf[512] = {};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(!f.wrote);
    CHECK(!f.overflowed);
}

/* The frame ends up at MetricsService::kJsonBytes; a snapshot whose strings push it
 * past that must report overflow so the frame is dropped rather than published cut
 * in the middle. */
void test_overflow()
{
    g_snapshot = connected();
    alignas(4) char big[512] = {};
    TelemetrySource src{&provide};
    const Frame reference = build(src, {big, sizeof(big)});
    CHECK(reference.wrote);
    CHECK(!reference.json.empty());

    /* One byte less than the document is the whole off-by-one risk of a fixed
     * buffer, and nothing below it may produce a publishable frame either. */
    for (std::size_t n = 1u; n <= reference.json.size(); ++n) {
        alignas(4) char tight[512] = {};
        TelemetrySource probe{&provide};
        const Frame f = build(probe, {tight, n});
        const bool complete = f.wrote && !f.overflowed && f.json == reference.json;
        CHECK(complete == (n >= reference.json.size()));
    }

    alignas(4) char none[8] = {};
    TelemetrySource tiny{&provide};
    const Frame f = build(tiny, {none, sizeof(none)});
    CHECK(!f.wrote);
    CHECK(f.overflowed);
    CHECK(f.json.empty());
}

/* Worst case the service can be handed: 32-byte SSID, full IPv4 text, every counter
 * at the widest value it can hold. Past this the frame is dropped, not truncated. */
void test_frame_budget()
{
    g_snapshot = connected();
    g_snapshot.heap_free = 4294967295u;
    g_snapshot.heap_min_free = 4294967295u;
    g_snapshot.dram_total = 4294967295u;
    g_snapshot.dram_free = 4294967295u;
    g_snapshot.dram_min_free = 4294967295u;
    g_snapshot.ccm_total = 4294967295u;
    g_snapshot.ccm_used = 4294967295u;
    g_snapshot.flash_total = 4294967295u;
    g_snapshot.flash_used = 4294967295u;
    g_snapshot.link_baud = 4294967295u;
    g_snapshot.link_rx_frames = 4294967295u;
    g_snapshot.link_tx_frames = 4294967295u;
    g_snapshot.link_crc_errors = 4294967295u;
    g_snapshot.link_oversize = 4294967295u;
    g_snapshot.wifi_channel = 4294967295u;
    g_snapshot.wifi_ssid = std::string_view(g_ssid_32, 32u);
    g_snapshot.wifi_ip = "255.255.255.255";

    /* Wider than the service's own frame, so the assertion measures the frame against
     * kJsonBytes rather than against this buffer. */
    alignas(4) char buf[1024] = {};
    TelemetrySource src{&provide};
    const Frame f = build(src, {buf, sizeof(buf)});
    CHECK(f.wrote);
    CHECK(!f.overflowed);
    CHECK(f.json.size() < app::MetricsService::kJsonBytes);
}

} // namespace

namespace tests {

void stm32_telemetry()
{
    test_heap_and_link_always();
    test_counters_while_link_down();
    test_wifi_block();
    test_wifi_optional_fields();
    test_string_escaping();
    test_provider_refused();
    test_no_provider();
    test_overflow();
    test_frame_budget();
}

} // namespace tests
