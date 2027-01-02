#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/app/service.hpp"
#include "cogitor/core/config.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/garland/config.hpp"
#include "cogitor/garland/effects.hpp"
#include "cogitor/garland/garland_service.hpp"
#include "cogitor/garland/led_strip_service.hpp"
#include "cogitor/hal/esp32.hpp"
#include "cogitor/hal/host.hpp"
#include "cogitor/iot/session.hpp"
#include "fake_stream.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;
using namespace cogitor::garland;
using namespace cogitor::hal::host;

uint32_t loop_now(void*) noexcept
{
    return test::g_fake_now;
}

Loop::Hooks loop_hooks()
{
    Loop::Hooks h{};
    h.now_ms = &loop_now;
    return h;
}

int g_minute = 0;
int minute_clock() noexcept
{
    return g_minute;
}

void push_delay_rec(uint32_t, void*) {}
void noop_timer() noexcept {}

// ---- Test transports / storage -------------------------------------------

struct FakeTransport final : iot::Transport {
    const char* name() const noexcept override { return "fake"; }

    struct Sent {
        iot::Channel ch = iot::Channel::Telemetry;
        std::string json;
        iot::QoS qos = iot::QoS::AtMostOnce;
        bool retain = false;
    };
    bool connected_ = false;
    std::vector<Sent> sent;

    Status start() override
    {
        if (!connected_) {
            connected_ = true;
            if (on_connected) {
                on_connected();
            }
        }
        return Status::Ok;
    }

    void stop() noexcept override
    {
        if (connected_) {
            connected_ = false;
            if (on_disconnected) {
                on_disconnected();
            }
        }
    }

    bool connected() const noexcept override { return connected_; }

    Status send(iot::Channel ch, std::string_view json, iot::QoS qos,
                bool retain) override
    {
        if (!connected_) {
            return Status::Closed;
        }
        sent.push_back(Sent{ch, std::string(json), qos, retain});
        return Status::Ok;
    }

    void emit_rpc(std::string_view json)
    {
        if (on_message) {
            on_message(iot::Channel::RpcRequest, json);
        }
    }
};

struct TestStorage final : hal::Storage {
    std::vector<std::pair<std::string, std::vector<uint8_t>>> entries;
    Status get_status = Status::Ok;
    Status set_status = Status::Ok;
    Status commit_status = Status::Ok;
    uint32_t set_calls = 0;
    uint32_t commit_calls = 0;

    Result<size_t> get(std::string_view key, std::span<uint8_t> dst) override
    {
        if (get_status != Status::Ok) {
            return get_status;
        }
        for (const auto& e : entries) {
            if (e.first == key) {
                const size_t n = e.second.size() < dst.size() ? e.second.size()
                                                              : dst.size();
                if (n > 0) {
                    std::memcpy(dst.data(), e.second.data(), n);
                }
                return n;
            }
        }
        return Status::NotFound;
    }

    Status set(std::string_view key, std::span<const uint8_t> value) override
    {
        ++set_calls;
        if (set_status != Status::Ok) {
            return set_status;
        }
        for (auto& e : entries) {
            if (e.first == key) {
                e.second.assign(value.begin(), value.end());
                return Status::Ok;
            }
        }
        entries.emplace_back(std::string(key),
                             std::vector<uint8_t>(value.begin(), value.end()));
        return Status::Ok;
    }

    Status erase(std::string_view key) override
    {
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].first == key) {
                entries.erase(entries.begin() + static_cast<long>(i));
                return Status::Ok;
            }
        }
        return Status::NotFound;
    }

    Status commit() override
    {
        ++commit_calls;
        return commit_status;
    }

    const std::vector<uint8_t>* find(std::string_view key) const
    {
        for (const auto& e : entries) {
            if (e.first == key) {
                return &e.second;
            }
        }
        return nullptr;
    }
};

iot::DeviceConfig device_cfg()
{
    iot::DeviceConfig c{};
    c.host = "broker.test";
    c.port = 1883;
    c.product_id = "prod";
    c.device_id = "dev";
    c.access_token = "token";
    return c;
}

struct RpcResult {
    std::string raw;
    int code = -7777;
    std::string data;
};

int response_code(std::string_view json)
{
    JsonReader rd(json);
    std::string_view raw;
    int64_t value = 0;
    if (!rd.find("code", raw) || !JsonReader::as_i64(raw, value)) {
        return -7777;
    }
    return static_cast<int>(value);
}

std::string response_data(std::string_view json)
{
    JsonReader rd(json);
    std::string_view raw;
    if (!rd.find("data", raw)) {
        return {};
    }
    return std::string(raw);
}

RpcResult rpc_call(FakeTransport& tr, std::string_view id,
                   std::string_view method, std::string_view params = "{}")
{
    std::string req = "{\"id\":\"";
    req.append(id);
    req += "\",\"method\":\"";
    req.append(method);
    req += "\",\"params\":";
    req.append(params);
    req += "}";
    const size_t before = tr.sent.size();
    tr.emit_rpc(req);
    RpcResult r{};
    if (tr.sent.size() != before + 1u) {
        ++test::g_checks;
        test::fail(__FILE__, __LINE__, "rpc response count");
        return r;
    }
    const FakeTransport::Sent& s = tr.sent.back();
    ++test::g_checks;
    if (s.ch != iot::Channel::RpcResponse) {
        test::fail(__FILE__, __LINE__, "rpc response channel");
    }
    r.raw = s.json;
    r.code = response_code(r.raw);
    r.data = response_data(r.raw);
    return r;
}

// ---- Effects --------------------------------------------------------------

void test_effect_names()
{
    const char* all[] = {
        "off",     "white",  "warm",   "red",     "green",   "blue",    "blink",
        "strobe",  "breathe", "chase", "comet",   "scanner", "fill",    "theater",
        "sparkle", "fire",   "rainbow", "police", "christmas"};
    for (const char* name : all) {
        CHECK(std::string_view(normalize_effect(name)) == name);
    }
    CHECK(std::string_view(normalize_effect("")) == "off");
    CHECK(std::string_view(normalize_effect("RAINBOW")) == "off");
    CHECK(std::string_view(normalize_effect("rainbow ")) == "off");
    CHECK(std::string_view(normalize_effect("unknown")) == "off");
    CHECK(std::string_view(normalize_effect(std::string_view("red\0x", 5))) == "off");

    for (const char* name : all) {
        const bool is_static = std::string_view(name) == "off" ||
                               std::string_view(name) == "white" ||
                               std::string_view(name) == "warm" ||
                               std::string_view(name) == "red" ||
                               std::string_view(name) == "green" ||
                               std::string_view(name) == "blue";
        CHECK_EQ_INT(effect_needs_tick(name), is_static ? 0 : 1);
    }
    CHECK(!effect_needs_tick("nonsense"));
    CHECK(!effect_needs_tick(""));
}

void test_effect_frames()
{
    Strip s1{5, 4};
    Cmd out[16]{};

    // Null/empty/invalid cap handling.
    CHECK_EQ_INT(paint_frame(nullptr, 1, "white", 0, out, 16), 0);
    CHECK_EQ_INT(paint_frame(&s1, 1, "white", 0, nullptr, 16), 0);
    CHECK_EQ_INT(paint_frame(&s1, 1, "white", 0, out, 0), 0);
    CHECK_EQ_INT(paint_frame(&s1, 0, "white", 0, out, 16), 0);

    // Zero-length strips are skipped.
    Strip bad{-1, 0};
    CHECK_EQ_INT(paint_frame(&bad, 1, "white", 0, out, 16), 0);

    // Static colors.
    struct Static {
        const char* name;
        uint8_t r, g, b;
        bool on;
    };
    const Static statics[] = {
        {"off", 0, 0, 0, false},       {"white", 255, 255, 255, true},
        {"warm", 255, 170, 60, true},  {"red", 255, 0, 0, true},
        {"green", 0, 220, 0, true},    {"blue", 0, 0, 255, true}};
    for (const Static& c : statics) {
        const int n = paint_frame(&s1, 1, c.name, 7, out, 16);
        CHECK_EQ_INT(n, 1);
        CHECK_EQ_INT(out[0].gpio, 5);
        CHECK_EQ_INT(out[0].offset, 0);
        CHECK_EQ_INT(out[0].length, 4);
        CHECK_EQ_INT(out[0].r, c.r);
        CHECK_EQ_INT(out[0].g, c.g);
        CHECK_EQ_INT(out[0].b, c.b);
        CHECK_EQ_INT(out[0].on, c.on ? 1 : 0);
    }

    // Unknown effect paints off.
    CHECK_EQ_INT(paint_frame(&s1, 1, "bogus", 0, out, 16), 1);
    CHECK(!out[0].on);
    CHECK_EQ_INT(out[0].r, 0);

    // Blink: orange, toggles every 4 frames.
    CHECK_EQ_INT(paint_frame(&s1, 1, "blink", 0, out, 16), 1);
    CHECK(out[0].on);
    CHECK_EQ_INT(out[0].r, 255);
    CHECK_EQ_INT(out[0].g, 80);
    CHECK_EQ_INT(out[0].b, 20);
    CHECK_EQ_INT(paint_frame(&s1, 1, "blink", 3, out, 16), 1);
    CHECK(out[0].on);
    CHECK_EQ_INT(paint_frame(&s1, 1, "blink", 4, out, 16), 1);
    CHECK(!out[0].on);
    CHECK_EQ_INT(out[0].r, 255);
    CHECK_EQ_INT(paint_frame(&s1, 1, "blink", 8, out, 16), 1);
    CHECK(out[0].on);

    // Strobe: white alternating every frame.
    CHECK_EQ_INT(paint_frame(&s1, 1, "strobe", 0, out, 16), 1);
    CHECK(out[0].on);
    CHECK_EQ_INT(out[0].r, 255);
    CHECK_EQ_INT(paint_frame(&s1, 1, "strobe", 1, out, 16), 1);
    CHECK(!out[0].on);

    // Breathe: sinusoidal brightness at hue 30.
    CHECK(paint_frame(&s1, 1, "breathe", 0, out, 16) == 1);
    CHECK(out[0].on);
    CHECK(out[0].r >= out[0].g);
    CHECK(out[0].g >= out[0].b);
    const uint8_t breathe_r0 = out[0].r;
    CHECK_EQ_INT(paint_frame(&s1, 1, "breathe", 9, out, 16), 1);
    CHECK(out[0].r > breathe_r0);

    // Chase: black fill + moving cyan pixel.
    CHECK_EQ_INT(paint_frame(&s1, 1, "chase", 5, out, 16), 2);
    CHECK(!out[0].on);
    CHECK_EQ_INT(out[0].length, 4);
    CHECK_EQ_INT(out[1].offset, 1);
    CHECK_EQ_INT(out[1].length, 1);
    CHECK_EQ_INT(out[1].r, 0);
    CHECK_EQ_INT(out[1].g, 220);
    CHECK_EQ_INT(out[1].b, 255);

    // Comet: head + three trailing pixels (with wrap on a 6 pixel strip).
    Strip s6{5, 6};
    CHECK_EQ_INT(paint_frame(&s6, 1, "comet", 1, out, 16), 4);
    CHECK(!out[0].on);
    CHECK_EQ_INT(out[1].offset, 1);
    CHECK_EQ_INT(out[2].offset, 0);
    CHECK_EQ_INT(out[3].offset, 5);
    CHECK(out[1].g > out[2].g);
    CHECK(out[2].g > out[3].g);
    CHECK_EQ_INT(out[1].r, 38);
    CHECK(out[1].b >= out[1].g);
    CHECK(out[1].b > out[1].r);

    // Scanner bounces between ends; single pixel strip stays at 0.
    CHECK_EQ_INT(paint_frame(&s1, 1, "scanner", 0, out, 16), 2);
    CHECK_EQ_INT(out[1].offset, 0);
    CHECK_EQ_INT(paint_frame(&s1, 1, "scanner", 3, out, 16), 2);
    CHECK_EQ_INT(out[1].offset, 3);
    CHECK_EQ_INT(paint_frame(&s1, 1, "scanner", 4, out, 16), 2);
    CHECK_EQ_INT(out[1].offset, 2);
    CHECK_EQ_INT(out[1].r, 255);
    CHECK_EQ_INT(out[1].g, 30);
    CHECK_EQ_INT(out[1].b, 30);
    Strip s1px{5, 1};
    CHECK_EQ_INT(paint_frame(&s1px, 1, "scanner", 7, out, 16), 2);
    CHECK_EQ_INT(out[1].offset, 0);

    // Fill: grows each frame and resets on len+1.
    CHECK_EQ_INT(paint_frame(&s1, 1, "fill", 0, out, 16), 1);
    CHECK(!out[0].on);
    CHECK_EQ_INT(paint_frame(&s1, 1, "fill", 2, out, 16), 2);
    CHECK_EQ_INT(out[1].length, 2);
    CHECK(out[1].on);
    CHECK_EQ_INT(paint_frame(&s1, 1, "fill", 4, out, 16), 2);
    CHECK_EQ_INT(out[1].length, 4);
    CHECK_EQ_INT(paint_frame(&s1, 1, "fill", 5, out, 16), 1);

    // Theater: every third pixel, phase offset by frame % 3.
    CHECK_EQ_INT(paint_frame(&s1, 1, "theater", 0, out, 16), 3);
    CHECK_EQ_INT(out[1].offset, 0);
    CHECK_EQ_INT(out[2].offset, 3);
    CHECK_EQ_INT(out[1].r, 255);
    CHECK_EQ_INT(out[1].g, 200);
    CHECK_EQ_INT(out[1].b, 40);
    CHECK_EQ_INT(paint_frame(&s1, 1, "theater", 1, out, 16), 2);
    CHECK_EQ_INT(out[1].offset, 1);

    // Sparkle: black fill + two moving pixels.
    Strip s5{7, 5};
    CHECK_EQ_INT(paint_frame(&s5, 1, "sparkle", 0, out, 16), 3);
    CHECK(!out[0].on);
    CHECK_EQ_INT(out[1].offset, 0);
    CHECK_EQ_INT(out[2].offset, 4);
    CHECK_EQ_INT(paint_frame(&s5, 1, "sparkle", 1, out, 16), 3);
    CHECK_EQ_INT(out[1].offset, 3);
    CHECK_EQ_INT(out[2].offset, 1);
    // On length 4 both sparkle positions coincide, yielding one extra command.
    CHECK_EQ_INT(paint_frame(&s1, 1, "sparkle", 0, out, 16), 2);
    CHECK_EQ_INT(out[1].offset, 0);
    CHECK_EQ_INT(paint_frame(&s1, 1, "sparkle", 1, out, 16), 2);
    CHECK_EQ_INT(out[1].offset, 3);

    // Fire: deterministic per frame/gpio, full strip on.
    CHECK_EQ_INT(paint_frame(&s1, 1, "fire", 0, out, 16), 1);
    CHECK(out[0].on);
    CHECK_EQ_INT(out[0].length, 4);
    CHECK(out[0].r >= out[0].g);
    CHECK(out[0].g >= out[0].b);
    Cmd fire2{};
    Strip other{9, 4};
    CHECK_EQ_INT(paint_frame(&other, 1, "fire", 0, &fire2, 1), 1);
    CHECK(fire2.r != out[0].r || fire2.g != out[0].g || fire2.b != out[0].b);

    // Rainbow: hue advances 8 deg/frame.
    CHECK_EQ_INT(paint_frame(&s1, 1, "rainbow", 0, out, 16), 1);
    CHECK_EQ_INT(out[0].r, 255);
    CHECK_EQ_INT(out[0].g, 0);
    CHECK_EQ_INT(out[0].b, 0);
    CHECK_EQ_INT(paint_frame(&s1, 1, "rainbow", 1, out, 16), 1);
    CHECK(out[0].r == 255 || out[0].g > 0 || out[0].b > 0);
    CHECK(out[0].r != 255 || out[0].g != 0 || out[0].b != 0);

    // Police alternates red/blue.
    CHECK_EQ_INT(paint_frame(&s1, 1, "police", 0, out, 16), 1);
    CHECK_EQ_INT(out[0].r, 255);
    CHECK_EQ_INT(out[0].g, 0);
    CHECK_EQ_INT(out[0].b, 0);
    CHECK_EQ_INT(paint_frame(&s1, 1, "police", 1, out, 16), 1);
    CHECK_EQ_INT(out[0].r, 0);
    CHECK_EQ_INT(out[0].g, 0);
    CHECK_EQ_INT(out[0].b, 255);
    CHECK_EQ_INT(paint_frame(&s1, 1, "police", 2, out, 16), 1);
    CHECK_EQ_INT(out[0].r, 255);

    // Christmas alternates red/green per pixel and phase.
    CHECK_EQ_INT(paint_frame(&s1, 1, "christmas", 0, out, 16), 5);
    CHECK(!out[0].on);
    CHECK_EQ_INT(out[1].offset, 0);
    CHECK_EQ_INT(out[1].r, 220);
    CHECK_EQ_INT(out[1].g, 0);
    CHECK_EQ_INT(out[1].b, 0);
    CHECK_EQ_INT(out[2].offset, 1);
    CHECK_EQ_INT(out[2].r, 0);
    CHECK_EQ_INT(out[2].g, 180);
    CHECK_EQ_INT(out[2].b, 40);
    CHECK_EQ_INT(paint_frame(&s1, 1, "christmas", 1, out, 16), 5);
    CHECK_EQ_INT(out[1].r, 0);
    CHECK_EQ_INT(out[1].g, 180);
    CHECK_EQ_INT(out[2].r, 220);

    // Multiple strips and command cap: each strip gets a command when cap allows.
    Strip two[2] = {{5, 2}, {6, 3}};
    CHECK_EQ_INT(paint_frame(two, 2, "white", 0, out, 16), 2);
    CHECK_EQ_INT(out[0].gpio, 5);
    CHECK_EQ_INT(out[0].length, 2);
    CHECK_EQ_INT(out[1].gpio, 6);
    CHECK_EQ_INT(out[1].length, 3);
    CHECK_EQ_INT(paint_frame(two, 2, "white", 0, out, 1), 1);
    CHECK_EQ_INT(out[0].gpio, 5);

    // Fill respects cap and stops adding without overflowing.
    Cmd cap2[2]{};
    CHECK_EQ_INT(paint_frame(&s1, 1, "christmas", 0, cap2, 2), 2);
    CHECK(!cap2[0].on);
    CHECK_EQ_INT(cap2[1].offset, 0);
    (void)push_delay_rec;
}

// ---- Config parser / serializer ------------------------------------------

void test_config_default_and_json()
{
    const Config cfg = default_config();
    CHECK_EQ_INT(cfg.strip_count, kMaxConfigStrips >= 2 ? 2 : 1);
    CHECK_EQ_INT(cfg.strips[0].gpio, 16);
    CHECK_EQ_INT(cfg.strips[0].length, 8);
    if (kMaxConfigStrips >= 2) {
        CHECK_EQ_INT(cfg.strips[1].gpio, 17);
        CHECK_EQ_INT(cfg.strips[1].length, 8);
    }
    CHECK(std::string_view(cfg.mode) == "effect");
    CHECK(std::string_view(cfg.effect) == "off");
    CHECK_EQ_INT(cfg.interval_ms, 200);
    CHECK_EQ_INT(cfg.auto_ms, 8000);
    CHECK_EQ_INT(cfg.brightness, 32);
    CHECK(std::string_view(cfg.tz).empty());
    CHECK(!cfg.quiet.enabled);
    CHECK(std::string_view(cfg.quiet.from) == "23:00");
    CHECK(std::string_view(cfg.quiet.to) == "07:00");
    CHECK(std::string_view(cfg.quiet.effect) == "off");
    CHECK(!cfg.active.enabled);
    CHECK(std::string_view(cfg.active.from) == "18:00");
    CHECK(std::string_view(cfg.active.to) == "23:00");
    CHECK(std::string_view(cfg.active.effect).empty());

    char buf[COGITOR_GARLAND_CONFIG_MAX]{};
    const Result<size_t> written =
        write_config(cfg, std::span<char>(buf, sizeof(buf)));
    CHECK(written.ok());
    const std::string expected =
        kMaxConfigStrips >= 2
            ? "{\"strips\":[{\"gpio\":16,\"length\":8},{\"gpio\":17,\"length\":8}],"
              "\"mode\":\"effect\",\"effect\":\"off\",\"interval_ms\":200,"
              "\"auto_ms\":8000,\"brightness\":32,\"tz\":\"\","
              "\"quiet\":{\"enabled\":false,\"from\":\"23:00\",\"to\":\"07:00\","
              "\"effect\":\"off\"},"
              "\"active\":{\"enabled\":false,\"from\":\"18:00\",\"to\":\"23:00\"}}"
            : "{\"strips\":[{\"gpio\":16,\"length\":8}],"
              "\"mode\":\"effect\",\"effect\":\"off\",\"interval_ms\":200,"
              "\"auto_ms\":8000,\"brightness\":32,\"tz\":\"\","
              "\"quiet\":{\"enabled\":false,\"from\":\"23:00\",\"to\":\"07:00\","
              "\"effect\":\"off\"},"
              "\"active\":{\"enabled\":false,\"from\":\"18:00\",\"to\":\"23:00\"}}";
    CHECK(std::string_view(buf, written.value()) == expected);

    // Roundtrip through parser preserves all fields.
    Config loaded = default_config();
    CHECK(parse_config(std::string_view(buf, written.value()), loaded) == Status::Ok);
    CHECK_EQ_INT(loaded.strip_count, cfg.strip_count);
    for (uint8_t i = 0; i < cfg.strip_count; ++i) {
        CHECK_EQ_INT(loaded.strips[i].gpio, cfg.strips[i].gpio);
        CHECK_EQ_INT(loaded.strips[i].length, cfg.strips[i].length);
    }
    CHECK(std::string_view(loaded.mode) == "effect");
    CHECK(std::string_view(loaded.effect) == "off");
    CHECK(std::string_view(loaded.tz).empty());
    CHECK(std::string_view(loaded.quiet.effect) == "off");
    CHECK(std::string_view(loaded.active.effect).empty());

    // Too-small output buffer fails without writing past its end.
    char tiny[8];
    std::memset(tiny, 'x', sizeof(tiny));
    const Result<size_t> small =
        write_config(cfg, std::span<char>(tiny, sizeof(tiny)));
    CHECK(!small.ok());
    CHECK(small.status() == Status::NoMem || small.status() == Status::Full);

    // Window effect field is omitted when empty.
    Config win = cfg;
    win.active.enabled = true;
    CHECK(std::string_view(win.active.effect).empty());
    const char* active_from = "06:00";
    for (size_t i = 0; i < 6; ++i) {
        win.active.from[i] = active_from[i];
    }
    win.quiet.effect[0] = '\0';
    char buf2[COGITOR_GARLAND_CONFIG_MAX]{};
    const Result<size_t> w2 = write_config(win, std::span<char>(buf2, sizeof(buf2)));
    CHECK(w2.ok());
    const std::string_view s2(buf2, w2.value());
    CHECK(s2.find("\"active\":{\"enabled\":true,\"from\":\"06:00\",\"to\":\"23:00\"}") !=
          std::string_view::npos);
    CHECK(s2.find("\"quiet\":{\"enabled\":false,\"from\":\"23:00\",\"to\":\"07:00\"}") !=
          std::string_view::npos);
}

void test_time_helpers()
{
    int m = -1;
    CHECK(parse_hhmm("00:00", m));
    CHECK_EQ_INT(m, 0);
    CHECK(parse_hhmm("23:59", m));
    CHECK_EQ_INT(m, 1439);
    CHECK(parse_hhmm("07:05", m));
    CHECK_EQ_INT(m, 425);
    CHECK(parse_hhmm(" 9:00", m));
    CHECK_EQ_INT(m, 540);
    CHECK(parse_hhmm("+9:00", m));
    CHECK_EQ_INT(m, 540);
    CHECK(!parse_hhmm("", m));
    CHECK(!parse_hhmm("1:2", m));
    CHECK(!parse_hhmm("12", m));
    CHECK(!parse_hhmm("24:00", m));
    CHECK(!parse_hhmm("12:60", m));
    CHECK(!parse_hhmm("-1:00", m));
    CHECK(!parse_hhmm("12:-1", m));
    CHECK(!parse_hhmm("ab:cd", m));
    CHECK(!parse_hhmm("12 :00", m));

    char out[6] = "xxxxx";
    format_hhmm(0, out);
    CHECK(std::string_view(out) == "00:00");
    format_hhmm(1439, out);
    CHECK(std::string_view(out) == "23:59");
    format_hhmm(-5, out);
    CHECK(std::string_view(out) == "00:00");
    format_hhmm(1500, out);
    CHECK(std::string_view(out) == "01:00");

    CHECK(in_time_window(100, 100, 100));
    CHECK(in_time_window(0, 100, 100));
    CHECK(!in_time_window(99, 100, 200));
    CHECK(in_time_window(100, 100, 200));
    CHECK(in_time_window(199, 100, 200));
    CHECK(!in_time_window(200, 100, 200));
    // Wrapping window [22:00, 06:00).
    CHECK(in_time_window(22 * 60, 22 * 60, 6 * 60));
    CHECK(in_time_window(23 * 60 + 59, 22 * 60, 6 * 60));
    CHECK(in_time_window(0, 22 * 60, 6 * 60));
    CHECK(in_time_window(5 * 60 + 59, 22 * 60, 6 * 60));
    CHECK(!in_time_window(6 * 60, 22 * 60, 6 * 60));
    CHECK(!in_time_window(12 * 60, 22 * 60, 6 * 60));
}

void test_config_parse()
{
    Config cfg = default_config();
    Config snapshot = cfg;

    // Invalid inputs leave the config untouched.
    const char* invalid[] = {
        "", "   ", "null", "[]", "\"str\"", "123", "{", "{\"a\":}", "{\"a\":1,}",
        "{\"strips\":[1,]}", "{\"a\":tru}", "{\"a\":01}", "{\"a\":1.}", "{\"a\":\"\\x\"}",
        "{\"a\":\"\\u12\"}", "{\"a\":1} trailing", "{\"a\":\"unterminated}", "{1:2}"};
    for (const char* json : invalid) {
        cfg = snapshot;
        CHECK(parse_config(json, cfg) == Status::InvalidArg);
        CHECK_EQ_INT(cfg.strip_count, snapshot.strip_count);
        CHECK(std::string_view(cfg.effect) == snapshot.effect);
        CHECK_EQ_INT(cfg.interval_ms, snapshot.interval_ms);
    }

    // Deep nesting is rejected past depth 64.
    std::string deep(70, '[');
    deep += "1";
    deep += std::string(70, ']');
    const std::string deep_obj = "{\"x\":" + deep + "}";
    CHECK(parse_config(deep_obj, cfg) == Status::InvalidArg);

    // Unknown fields and wrong types are ignored.
    cfg = snapshot;
    CHECK(parse_config(
              "{\"unknown\":{\"a\":[1,2,3]},\"effect\":7,\"interval_ms\":\"fast\","
              "\"brightness\":true,\"tz\":null,\"quiet\":5,\"active\":[]}",
              cfg) == Status::Ok);
    CHECK(std::string_view(cfg.effect) == "off");
    CHECK_EQ_INT(cfg.interval_ms, 200);
    CHECK_EQ_INT(cfg.brightness, 32);
    CHECK(std::string_view(cfg.tz).empty());

    // Strips: replaces previous list, keeps valid objects, clamps lengths.
    cfg = snapshot;
    CHECK(parse_config(
              "{\"strips\":[{\"gpio\":3,\"length\":0},{\"gpio\":4,\"length\":9999},"
              "{\"gpio\":\"bad\",\"length\":2},{\"gpio\":5},7,null,"
              "{\"gpio\":-1,\"length\":2.9},{\"gpio\":6,\"length\":3}]}",
              cfg) == Status::Ok);
    CHECK_EQ_INT(cfg.strip_count, kMaxConfigStrips >= 4 ? 4 : kMaxConfigStrips);
    CHECK_EQ_INT(cfg.strips[0].gpio, 3);
    CHECK_EQ_INT(cfg.strips[0].length, 1);
    if (kMaxConfigStrips >= 2) {
        CHECK_EQ_INT(cfg.strips[1].gpio, 4);
        CHECK_EQ_INT(cfg.strips[1].length, 256);
    }
    if (kMaxConfigStrips >= 3) {
        CHECK_EQ_INT(cfg.strips[2].gpio, -1);
        CHECK_EQ_INT(cfg.strips[2].length, 2);
    }
    if (kMaxConfigStrips >= 4) {
        CHECK_EQ_INT(cfg.strips[3].gpio, 6);
        CHECK_EQ_INT(cfg.strips[3].length, 3);
    }

    // Empty array clears strips.
    cfg = snapshot;
    CHECK(parse_config("{\"strips\":[]}", cfg) == Status::Ok);
    CHECK_EQ_INT(cfg.strip_count, 0);

    // Non-array strips ignored.
    cfg = snapshot;
    CHECK(parse_config("{\"strips\":42}", cfg) == Status::Ok);
    CHECK_EQ_INT(cfg.strip_count, snapshot.strip_count);

    // Mode only accepts "auto", everything else becomes "effect".
    cfg = snapshot;
    CHECK(parse_config("{\"mode\":\"auto\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.mode) == "auto");
    CHECK(parse_config("{\"mode\":\"AUTO\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.mode) == "effect");
    CHECK(parse_config("{\"mode\":\"effect\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.mode) == "effect");

    // Effect normalization and escapes.
    cfg = snapshot;
    CHECK(parse_config("{\"effect\":\"rainbow\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.effect) == "rainbow");
    CHECK(parse_config("{\"effect\":\"\\u0066ire\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.effect) == "fire");
    CHECK(parse_config("{\"effect\":\"nope\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.effect) == "off");
    CHECK(parse_config("{\"effect\":\"\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.effect) == "off");

    // Numeric clamping and saturation.
    cfg = snapshot;
    CHECK(parse_config(
              "{\"interval_ms\":1,\"auto_ms\":999,\"brightness\":0}", cfg) ==
          Status::Ok);
    CHECK_EQ_INT(cfg.interval_ms, 80);
    CHECK_EQ_INT(cfg.auto_ms, 8000);
    CHECK_EQ_INT(cfg.brightness, 32);
    CHECK(parse_config(
              "{\"interval_ms\":99999,\"auto_ms\":1000,\"brightness\":999}", cfg) ==
          Status::Ok);
    CHECK_EQ_INT(cfg.interval_ms, 5000);
    CHECK_EQ_INT(cfg.auto_ms, 1000);
    CHECK_EQ_INT(cfg.brightness, 255);
    CHECK(parse_config(
              "{\"interval_ms\":-5,\"auto_ms\":1e9,\"brightness\":-1}", cfg) ==
          Status::Ok);
    CHECK_EQ_INT(cfg.interval_ms, 80);
    CHECK_EQ_INT(cfg.auto_ms, 1000000000);
    CHECK_EQ_INT(cfg.brightness, 32);
    CHECK(parse_config("{\"interval_ms\":200.9,\"auto_ms\":1500.7,\"brightness\":64.2}",
                       cfg) == Status::Ok);
    CHECK_EQ_INT(cfg.interval_ms, 200);
    CHECK_EQ_INT(cfg.auto_ms, 1500);
    CHECK_EQ_INT(cfg.brightness, 64);
    CHECK(parse_config("{\"interval_ms\":1e30,\"auto_ms\":-1e30,\"brightness\":1e30}",
                       cfg) == Status::Ok);
    CHECK_EQ_INT(cfg.interval_ms, 5000);
    CHECK_EQ_INT(cfg.auto_ms, 8000);
    CHECK_EQ_INT(cfg.brightness, 255);

    // tz is truncated to its fixed buffer.
    cfg = snapshot;
    const std::string long_tz = std::string(80, 'z');
    CHECK(parse_config("{\"tz\":\"" + long_tz + "\"}", cfg) == Status::Ok);
    CHECK(std::string_view(cfg.tz).size()== 39);
    std::string_view all_z(cfg.tz);
    bool all = true;
    for (char c : all_z) {
        all = all && c == 'z';
    }
    CHECK(all);

    // Windows: canonicalization, invalid time disables, defaults, normalization.
    cfg = snapshot;
    CHECK(parse_config(
              "{\"quiet\":{\"enabled\":true,\"from\":\" 7:5\",\"to\":\"23:59:59\","
              "\"effect\":\"Blue\"},"
              "\"active\":{\"enabled\":true,\"from\":\"22:00\",\"to\":\"6:00\"}}",
              cfg) == Status::Ok);
    CHECK(cfg.quiet.enabled);
    CHECK(std::string_view(cfg.quiet.from) == "07:05");
    CHECK(std::string_view(cfg.quiet.to) == "23:59");
    CHECK(std::string_view(cfg.quiet.effect) == "off");
    CHECK(cfg.active.enabled);
    CHECK(std::string_view(cfg.active.from) == "22:00");
    CHECK(std::string_view(cfg.active.to) == "06:00");
    CHECK(std::string_view(cfg.active.effect).empty());

    // Invalid from/to disables window and keeps previous canonical value.
    CHECK(parse_config("{\"quiet\":{\"effect\":\"red\"}}", cfg) == Status::Ok);
    CHECK(parse_config(
              "{\"quiet\":{\"enabled\":true,\"from\":\"25:00\",\"to\":\"07:00\"}}",
              cfg) == Status::Ok);
    CHECK(!cfg.quiet.enabled);
    CHECK(std::string_view(cfg.quiet.from) == "07:05");
    CHECK(std::string_view(cfg.quiet.to) == "07:00");
    // Existing effect stays when the field is absent (def_effect only fills empty).
    CHECK(std::string_view(cfg.quiet.effect) == "red");
    CHECK(parse_config(
              "{\"quiet\":{\"enabled\":true,\"from\":\"23:00\",\"to\":\"07:99\"}}",
              cfg) == Status::Ok);
    CHECK(!cfg.quiet.enabled);

    // Enabled true with missing effect on a fresh config leaves the default "off".
    Config fresh = default_config();
    CHECK(parse_config(
              "{\"quiet\":{\"enabled\":true,\"from\":\"23:00\",\"to\":\"07:00\"},"
              "\"active\":{\"enabled\":true,\"from\":\"18:00\",\"to\":\"23:00\"}}",
              fresh) == Status::Ok);
    CHECK(fresh.quiet.enabled);
    CHECK(std::string_view(fresh.quiet.effect) == "off");
    CHECK(fresh.active.enabled);
    CHECK(std::string_view(fresh.active.effect).empty());

    // Wrong typed enabled does not change it; non-object window ignored.
    cfg = snapshot;
    CHECK(parse_config("{\"quiet\":{\"enabled\":\"yes\"}}", cfg) == Status::Ok);
    CHECK(!cfg.quiet.enabled);
    CHECK(parse_config("{\"active\":99}", cfg) == Status::Ok);

    // Unicode/escapes and duplicate keys (first occurrence wins).
    cfg = snapshot;
    CHECK(parse_config(
              "{\"effect\":\"red\",\"effect\":\"blue\",\"tz\":\"a\\tb\\u00e9\"}",
              cfg) == Status::Ok);
    CHECK(std::string_view(cfg.effect) == "red");
    CHECK(std::string_view(cfg.tz) == std::string("a\tb\xC3\xA9"));
}

// ---- ESP32 reserved-pin table ---------------------------------------------

// The port is included for its pure predicates only: the tables are chip maps,
// so every layout is asserted here while kTargetFlashGpios picks one per build.
void test_esp32_flash_pin_guard()
{
    using cogitor::hal::esp32::FlashGpios;
    using cogitor::hal::esp32::gpio_is_flash_bound;

    // ESP32-S3: 26..32 are the SPI0/1 lines, 33..37 belong to octal PSRAM.
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32S3, 25));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32S3, 26));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32S3, 32));
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32S3, 33));
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32S3Psram, 25));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32S3Psram, 26));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32S3Psram, 32));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32S3Psram, 37));
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32S3Psram, 38));
    // Classic ESP32: flash on 6..11 plus 28..31 on flash-sized modules.
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32, 5));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32, 6));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32, 11));
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32, 12));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32, 28));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32, 31));
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32, 32));
    // ESP32-C3: the bus sits on 11..17.
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32C3, 10));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32C3, 11));
    CHECK(gpio_is_flash_bound(FlashGpios::Esp32C3, 17));
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32C3, 18));
    // Pins outside the package are rejected by attach()'s own range check.
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32S3, -1));
    CHECK(!gpio_is_flash_bound(FlashGpios::Esp32S3, 48));
}

// ---- LedStripService ------------------------------------------------------

void test_led_strip_service()
{
    FakeLedStrip hw;
    FakeTransport tr;
    TestStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    CHECK(session.start() == Status::Ok);
    Loop loop(loop_hooks());

    LedStripService svc(hw, session);
    CHECK(std::string_view(svc.name()) == "led");
    CHECK(!svc.started());
    CHECK(!svc.healthy());

    // Before start RPC methods are not registered yet.
    LedStripServiceOptions o{};
    CHECK_EQ_INT(o.default_brightness, COGITOR_LED_DEFAULT_BRIGHTNESS);
    (void)o;
    CHECK(rpc_call(tr, "l0", "led_attach", "{\"gpio\":5,\"count\":2}").code == 404);
    CHECK(rpc_call(tr, "l0", "led_list").code == 404);
    CHECK(rpc_call(tr, "l0", "set_led", "{\"gpio\":5,\"offset\":0,\"length\":1}").code == 404);

    // Direct attach validation.
    CHECK(svc.attach(-1, 1) == Status::InvalidArg);
    CHECK(svc.attach(5, 0) == Status::InvalidArg);
    CHECK(svc.attach(5, static_cast<uint16_t>(LedStripService::kMaxPixels + 1)) ==
          Status::InvalidArg);
    CHECK_EQ_INT(svc.strip_count(), 0);
    CHECK_EQ_INT(hw.attach_calls(), 0);

    // Attach failure propagates without consuming a slot.
    hw.set_attach_error(Status::IoError);
    CHECK(svc.attach(5, 4) == Status::IoError);
    CHECK_EQ_INT(svc.strip_count(), 0);
    CHECK(!svc.attached(5));
    hw.set_attach_error(Status::Ok);

    // attach with default brightness (0 -> default) and black show.
    CHECK(svc.attach(5, 4, 0) == Status::Ok);
    CHECK(svc.attached(5));
    CHECK_EQ_INT(svc.led_count(5), 4);
    CHECK_EQ_INT(svc.brightness(5), COGITOR_LED_DEFAULT_BRIGHTNESS);
    CHECK_EQ_INT(svc.detach(5) ? 1 : 0, 1);
    CHECK(!svc.attached(5));
    CHECK(!svc.detach(5));

    CHECK(svc.init());
    CHECK(svc.init());
    CHECK(!svc.started());
    CHECK(svc.start());
    CHECK(svc.start());
    CHECK(svc.started());
    CHECK(svc.healthy());

    // Capacity is bounded.
    for (int gpio = 0; gpio < static_cast<int>(LedStripService::kMaxStrips); ++gpio) {
        CHECK(svc.attach(gpio, 2, 100) == Status::Ok);
    }
    CHECK_EQ_INT(svc.strip_count(), LedStripService::kMaxStrips);
    CHECK(svc.attach(99, 1, 10) == Status::NoMem);
    CHECK_EQ_INT(svc.strip_count(), LedStripService::kMaxStrips);

    // Rebinding an existing gpio destroys and reattaches it.
    const uint32_t detach_before = hw.detach_calls();
    CHECK(svc.attach(0, 3, 0) == Status::Ok);
    CHECK(hw.detach_calls() > detach_before);
    CHECK_EQ_INT(svc.led_count(0), 3);
    CHECK_EQ_INT(svc.brightness(0), COGITOR_LED_DEFAULT_BRIGHTNESS);
    CHECK_EQ_INT(svc.strip_count(), LedStripService::kMaxStrips);

    // List preserves slot order and respects max.
    LedStripInfo infos[8]{};
    CHECK_EQ_INT(svc.list(infos, 8), LedStripService::kMaxStrips);
    CHECK_EQ_INT(infos[0].gpio, 0);
    CHECK_EQ_INT(infos[0].count, 3);
    CHECK_EQ_INT(svc.list(infos, 1), 1);
    CHECK_EQ_INT(infos[0].gpio, 0);
    CHECK_EQ_INT(svc.list(nullptr, 8), 0);
    CHECK_EQ_INT(svc.list(infos, 0), 0);

    // Pixel operations with brightness scaling.
    CHECK(svc.set_brightness(1, 255));
    CHECK(svc.fill(1, 100, 150, 200));
    const std::vector<LedPixel>* f1 = hw.frame(1);
    CHECK(f1 != nullptr);
    if (f1 != nullptr) {
        CHECK_EQ_INT((*f1)[0].r, 100);
        CHECK_EQ_INT((*f1)[0].g, 150);
        CHECK_EQ_INT((*f1)[0].b, 200);
    }
    CHECK(svc.set_brightness(1, 51));  // 1/5 scale
    f1 = hw.frame(1);
    if (f1 != nullptr) {
        CHECK_EQ_INT((*f1)[0].r, 20);
        CHECK_EQ_INT((*f1)[0].g, 30);
        CHECK_EQ_INT((*f1)[0].b, 40);
    }

    CHECK(svc.clear(1));
    f1 = hw.frame(1);
    if (f1 != nullptr) {
        CHECK_EQ_INT((*f1)[0].r, 0);
        CHECK_EQ_INT((*f1)[0].g, 0);
        CHECK_EQ_INT((*f1)[1].b, 0);
    }

    CHECK(svc.set_pixel(1, 1, 255, 128, 1));
    CHECK(!svc.set_pixel(1, 2, 1, 1, 1));
    CHECK(!svc.set_pixel(99, 0, 1, 1, 1));
    CHECK(svc.set_range(1, 0, 1, 10, 20, 30));
    CHECK(!svc.set_range(1, 0, 0, 1, 1, 1));
    CHECK(!svc.set_range(1, 1, 2, 1, 1, 1));
    CHECK(!svc.set_range(1, 65535, 2, 1, 1, 1));
    CHECK(!svc.set_range(99, 0, 1, 1, 1, 1));
    CHECK(!svc.fill(99, 1, 2, 3));
    CHECK(!svc.clear(99));
    CHECK(!svc.refresh(99));
    CHECK(!svc.set_brightness(99, 10));
    CHECK(svc.refresh(1));

    // Hardware show errors surface as false.
    hw.set_error(Status::IoError);
    CHECK(!svc.fill(1, 1, 2, 3));
    CHECK(!svc.set_range(1, 0, 1, 1, 2, 3));
    CHECK(!svc.set_brightness(1, 10));
    CHECK(!svc.refresh(1));
    hw.set_error(Status::Ok);
    CHECK(svc.refresh(1));

    // RPC attach validation, response, clamping and failure.
    CHECK(rpc_call(tr, "l1", "led_attach", "{}").code == 400);
    CHECK(rpc_call(tr, "l1", "led_attach", "{\"gpio\":7}").code == 400);
    CHECK(rpc_call(tr, "l1", "led_attach", "{\"gpio\":\"7\",\"count\":2}").code == 400);
    CHECK(rpc_call(tr, "l1", "led_attach", "{\"gpio\":7,\"count\":0}").code == 400);
    CHECK(rpc_call(tr, "l1", "led_attach", "{\"gpio\":7,\"count\":257}").code == 400);
    CHECK(rpc_call(tr, "l1", "led_attach", "{\"gpio\":-1,\"count\":2}").code == 400);
    CHECK(svc.detach(3));
    CHECK(rpc_call(tr, "l1", "led_attach", "{\"gpio\":7,\"count\":2,\"brightness\":0}").code == 0);

    // Detach 404/400 and response.
    CHECK(rpc_call(tr, "l2", "led_detach", "{}").code == 400);
    CHECK(rpc_call(tr, "l2", "led_detach", "{\"gpio\":7}").code == 0);
    CHECK(rpc_call(tr, "l2", "led_detach", "{\"gpio\":7}").code == 404);
    hw.set_attach_error(Status::IoError);
    CHECK(rpc_call(tr, "l3", "led_attach", "{\"gpio\":7,\"count\":2}").code == 500);
    hw.set_attach_error(Status::Ok);
    // A pin the port refuses (SPI flash/PSRAM GPIO) is a client error, not a fault.
    hw.set_attach_error(Status::InvalidArg);
    CHECK(rpc_call(tr, "l3b", "led_attach", "{\"gpio\":32,\"count\":2}").code == 400);
    CHECK(!svc.attached(32));
    hw.set_attach_error(Status::Ok);

    // Full detach_all and stop.
    svc.detach_all();
    CHECK_EQ_INT(svc.strip_count(), 0);
    CHECK(svc.attach(3, 3, 200) == Status::Ok);
    svc.stop();
    CHECK(!svc.started());
    CHECK(!svc.healthy());
    CHECK_EQ_INT(svc.strip_count(), 0);
    CHECK(!hw.attached(3));
    CHECK(rpc_call(tr, "l4", "led_list").code == 503);

    // Restart and exercise list/set_led.
    CHECK(svc.start());
    CHECK(rpc_call(tr, "l5", "led_attach",
                   "{\"gpio\":11,\"count\":4,\"brightness\":300}").code == 0);
    CHECK_EQ_INT(svc.brightness(11), 255);
    const RpcResult list = rpc_call(tr, "l5", "led_list");
    CHECK(list.code == 0);
    CHECK(list.data.find("{\"gpio\":11,\"count\":4,\"brightness\":255}") !=
          std::string::npos);

    CHECK(rpc_call(tr, "l6", "set_led",
                   "{\"gpio\":11,\"offset\":1,\"length\":2,\"r\":10,"
                   "\"g\":20,\"b\":30}").code == 0);
    const std::vector<LedPixel>* f11 = hw.frame(11);
    CHECK(f11 != nullptr);
    if (f11 != nullptr) {
        CHECK_EQ_INT((*f11)[0].r, 0);
        CHECK_EQ_INT((*f11)[1].r, 10);
        CHECK_EQ_INT((*f11)[1].g, 20);
        CHECK_EQ_INT((*f11)[1].b, 30);
        CHECK_EQ_INT((*f11)[2].r, 10);
        CHECK_EQ_INT((*f11)[3].r, 0);
    }

    // Defaults: r/g/b 255, on false zeros, clamp values, invalid bounds.
    CHECK(rpc_call(tr, "l7", "set_led",
                   "{\"gpio\":11,\"offset\":0,\"length\":1}").code == 0);
    f11 = hw.frame(11);
    if (f11 != nullptr) {
        CHECK_EQ_INT((*f11)[0].r, 255);
        CHECK_EQ_INT((*f11)[0].g, 255);
        CHECK_EQ_INT((*f11)[0].b, 255);
    }
    CHECK(rpc_call(tr, "l7", "set_led",
                   "{\"gpio\":11,\"offset\":0,\"length\":1,\"on\":false,"
                   "\"r\":9,\"g\":9,\"b\":9}").code == 0);
    f11 = hw.frame(11);
    if (f11 != nullptr) {
        CHECK_EQ_INT((*f11)[0].r, 0);
        CHECK_EQ_INT((*f11)[0].g, 0);
        CHECK_EQ_INT((*f11)[0].b, 0);
    }
    CHECK(rpc_call(tr, "l7", "set_led",
                   "{\"gpio\":11,\"offset\":3,\"length\":1,\"r\":-5,\"g\":999,"
                   "\"on\":\"bad\"}").code == 0);
    f11 = hw.frame(11);
    if (f11 != nullptr) {
        CHECK_EQ_INT((*f11)[3].r, 0);
        CHECK_EQ_INT((*f11)[3].g, 255);
        CHECK_EQ_INT((*f11)[3].b, 255);
    }
    CHECK(rpc_call(tr, "l8", "set_led", "{\"gpio\":99,\"offset\":0,\"length\":1}").code == 404);
    CHECK(rpc_call(tr, "l8", "set_led", "{\"gpio\":11,\"offset\":0}").code == 400);
    CHECK(rpc_call(tr, "l8", "set_led", "{\"gpio\":11,\"offset\":-1,\"length\":1}").code == 400);
    CHECK(rpc_call(tr, "l8", "set_led", "{\"gpio\":11,\"offset\":0,\"length\":0}").code == 400);
    CHECK(rpc_call(tr, "l8", "set_led", "{\"gpio\":11,\"offset\":3,\"length\":2}").code == 400);
    CHECK(rpc_call(tr, "l8", "set_led", "{\"gpio\":11,\"offset\":0,\"length\":4,\"b\":300}").code == 0);
    f11 = hw.frame(11);
    if (f11 != nullptr) {
        CHECK_EQ_INT((*f11)[0].b, 255);
    }

    // Duplicate RPC registration is avoided on restart.
    svc.stop();
    CHECK(svc.start());
    CHECK_EQ_INT(rpc_call(tr, "l9", "led_list").code, 0);
}

// ---- Extension cards ------------------------------------------------------

/// Renders a card's config the way `extension config-get` does, so the echo can be read as text.
std::string card_config(const extensions::ExtensionOps& ops)
{
    char buf[2048];
    JsonWriter w(std::span<char>(buf, sizeof(buf)));
    if (!ops.write_config(ops.ctx, w)) {
        return {};
    }
    const Result<size_t> written = w.finish();
    return written ? std::string(buf, written.value()) : std::string();
}

void test_led_extension_card()
{
    FakeLedStrip hw;
    FakeTransport tr;
    TestStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    CHECK(session.start() == Status::Ok);

    LedStripService svc(hw, session);
    const extensions::ExtensionDef ext = svc.extension_def();
    const extensions::ExtensionOps ops = ext.ops;
    CHECK(std::string_view(ext.name) == "led");
    CHECK(std::string_view(ext.kind) == "builtin");
    CHECK(std::string_view(ext.role) == "normal");
    CHECK(ops.manifest_json != nullptr && ops.write_config != nullptr &&
          ops.set_config != nullptr && ops.start != nullptr && ops.stop != nullptr &&
          ops.running != nullptr);

    const std::string_view manifest = ops.manifest_json(ops.ctx);
    CHECK(manifest.find("\"title\":\"LED strips\"") != std::string_view::npos);
    CHECK(manifest.find("\"abi\":2") != std::string_view::npos);
    // Controls, not a method list: what the console renders is what the card acts on.
    CHECK(manifest.find("\"key\":\"gpio\"") != std::string_view::npos);
    CHECK(manifest.find("\"key\":\"attached\"") != std::string_view::npos);
    CHECK(manifest.find("\"key\":\"count\"") != std::string_view::npos);
    CHECK(manifest.find("\"key\":\"brightness\"") != std::string_view::npos);
    CHECK(manifest.find("\"key\":\"color\"") != std::string_view::npos);
    CHECK(manifest.find("\"values\":[\"none\",\"attach\",\"detach\",\"fill\",\"clear\"]") !=
          std::string_view::npos);
    CHECK(manifest.find("exports") == std::string_view::npos);

    // Nothing attached yet: the panel shows the values it will start from.
    CHECK(card_config(ops) == std::string("{\"gpio\":8,\"attached\":false,\"count\":8,\"brightness\":") +
                                   std::to_string(COGITOR_LED_DEFAULT_BRIGHTNESS) +
                                   ",\"color\":\"ff8800\",\"action\":\"none\"}");

    // The verb runs: a strip appears on the wire in the color the panel is holding.
    CHECK(ops.set_config(ops.ctx,
                         R"({"gpio":16,"count":4,"brightness":200,"color":"00ff00","action":"attach"})") ==
          Status::Ok);
    CHECK(svc.attached(16));
    CHECK_EQ_INT(svc.led_count(16), 4);
    CHECK_EQ_INT(svc.brightness(16), 200);
    const std::vector<LedPixel>* f = hw.frame(16);
    CHECK(f != nullptr);
    if (f != nullptr) {
        CHECK_EQ_INT((*f)[0].r, 0);
        CHECK_EQ_INT((*f)[0].g, 200);  // full green, scaled by the strip's brightness
        CHECK_EQ_INT((*f)[0].b, 0);
    }
    // The echo is ground truth, and the momentary verb is spent.
    CHECK(card_config(ops) ==
          R"({"gpio":16,"attached":true,"count":4,"brightness":200,"color":"00ff00","action":"none"})");

    // A color with no verb repaints an attached strip; the dimmer rides along.
    CHECK(ops.set_config(ops.ctx, R"({"brightness":255,"color":"1234ab"})") == Status::Ok);
    CHECK_EQ_INT(svc.brightness(16), 255);
    f = hw.frame(16);
    if (f != nullptr) {
        CHECK_EQ_INT((*f)[0].r, 0x12);
        CHECK_EQ_INT((*f)[0].g, 0x34);
        CHECK_EQ_INT((*f)[0].b, 0xab);
    }

    CHECK(ops.set_config(ops.ctx, R"({"action":"clear"})") == Status::Ok);
    f = hw.frame(16);
    if (f != nullptr) {
        CHECK_EQ_INT((*f)[0].r, 0);
        CHECK_EQ_INT((*f)[0].g, 0);
        CHECK_EQ_INT((*f)[0].b, 0);
    }
    CHECK_EQ_INT(svc.brightness(16), 255);  // clearing paints, it does not dim

    // The console submits the whole form, so saving the same panel runs the same verb again.
    const uint32_t shows_before = hw.shows_for(16);
    CHECK(ops.set_config(ops.ctx,
                         R"({"gpio":16,"count":4,"brightness":255,"color":"ff0000","action":"fill"})") ==
          Status::Ok);
    CHECK(hw.shows_for(16) > shows_before);
    f = hw.frame(16);
    if (f != nullptr) {
        CHECK_EQ_INT((*f)[2].r, 255);
        CHECK_EQ_INT((*f)[2].g, 0);
    }

    // Malformed input is a client error, and it moves nothing at all.
    CHECK(ops.set_config(ops.ctx, "{}") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"action":"spin"})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"action":1})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"gpio":-1})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"gpio":49})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"gpio":"16"})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"count":0})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"count":257})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"brightness":256})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"color":"ff00"})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"color":"zzzzzz"})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"color":11942400})") == Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"gpio":33,"color":"nope"})") == Status::InvalidArg);
    CHECK(card_config(ops) ==
          R"({"gpio":16,"attached":true,"count":4,"brightness":255,"color":"ff0000","action":"none"})");
    CHECK(svc.attached(33) == false);

    // The status field is read, not driven: saving it back asks for nothing.
    CHECK(ops.set_config(ops.ctx, R"({"attached":false})") == Status::Ok);
    CHECK(card_config(ops).find("\"attached\":true") != std::string::npos);
    CHECK(ops.set_config(ops.ctx, R"({"attached":"yes"})") == Status::InvalidArg);

    // Verbs the hardware cannot answer are refused, not pretended to.
    CHECK(ops.set_config(ops.ctx, R"({"gpio":33,"action":"fill"})") == Status::Unsupported);
    CHECK(ops.set_config(ops.ctx, R"({"gpio":33,"brightness":10})") == Status::Unsupported);
    CHECK(ops.set_config(ops.ctx, R"({"gpio":33,"action":"detach"})") == Status::Unsupported);
    CHECK_EQ_INT(svc.brightness(16), 255);

    // A pin the port refuses is the caller's mistake, and the card says so.
    hw.set_attach_error(Status::InvalidArg);
    CHECK(ops.set_config(ops.ctx, R"({"gpio":32,"count":4,"action":"attach"})") ==
          Status::InvalidArg);
    hw.set_attach_error(Status::Ok);

    // Lifecycle is the service's own: Stop takes every strip down with it.
    CHECK(!ops.running(ops.ctx));
    CHECK(ops.start(ops.ctx));
    CHECK(ops.start(ops.ctx));
    CHECK(ops.running(ops.ctx));
    CHECK(svc.attached(16));
    CHECK(ops.stop(ops.ctx));
    CHECK(!ops.running(ops.ctx));
    CHECK(!svc.attached(16));
    CHECK_EQ_INT(svc.strip_count(), 0);
}

void test_garland_extension_card()
{
    FakeLedStrip hw;
    FakeTransport tr;
    TestStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    CHECK(session.start() == Status::Ok);
    Loop loop(loop_hooks());
    test::g_fake_now = 0;
    g_minute = 600;

    GarlandServiceOptions opts{};
    opts.minute_of_day = &minute_clock;
    LedStripService leds(hw, session);
    GarlandService svc(leds, session, stg, loop, opts);
    CHECK(svc.init());

    const extensions::ExtensionDef ext = svc.extension_def();
    const extensions::ExtensionOps ops = ext.ops;
    CHECK(std::string_view(ext.name) == "garland");
    const std::string_view manifest = ops.manifest_json(ops.ctx);
    CHECK(manifest.find("\"title\":\"LED garland\"") != std::string_view::npos);
    CHECK(manifest.find("\"dependsOn\":\"led\"") != std::string_view::npos);
    CHECK(manifest.find("\"key\":\"strips\"") != std::string_view::npos);

    // The card's config is the engine's own JSON, so it starts from the stored defaults.
    const std::string loaded = card_config(ops);
    CHECK(loaded.find("\"mode\":\"effect\"") != std::string::npos);
    CHECK(loaded.find("\"effect\":\"off\"") != std::string::npos);

    CHECK(ops.set_config(ops.ctx, R"({"effect":"red","brightness":64})") == Status::Ok);
    CHECK(std::string_view(svc.config().effect) == "red");
    CHECK_EQ_INT(svc.config().brightness, 64);
    // The whitelist answers an unknown effect with "off", not with an error: the strip is safe.
    CHECK(ops.set_config(ops.ctx, R"({"effect":"nope"})") == Status::Ok);
    CHECK(std::string_view(svc.config().effect) == "off");
    CHECK(card_config(ops).find("\"effect\":\"off\"") != std::string::npos);

    CHECK(ops.start(ops.ctx));
    CHECK(ops.running(ops.ctx));
    CHECK(ops.stop(ops.ctx));
    CHECK(!ops.running(ops.ctx));
    CHECK_EQ_INT(loop.active_timers(), 0);
}

// ---- GarlandService -------------------------------------------------------

void test_garland_service_basic()
{
    FakeLedStrip hw;
    FakeTransport tr;
    TestStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    CHECK(session.start() == Status::Ok);
    Loop loop(loop_hooks());
    test::g_fake_now = 0;
    g_minute = 600;

    GarlandServiceOptions opts{};
    opts.minute_of_day = &minute_clock;
    LedStripService leds(hw, session);
    CHECK(leds.start());
    GarlandService svc(leds, session, stg, loop, opts);
    CHECK(std::string_view(svc.name()) == "garland");
    CHECK(!svc.started());
    CHECK(!svc.healthy());
    CHECK_EQ_INT(svc.frame(), 0);
    CHECK_EQ_INT(svc.timer_id(), 0);

    // RPCs before start (handlers not registered yet).
    CHECK(rpc_call(tr, "g0", "garland.get").code == 404);
    CHECK(rpc_call(tr, "g0", "garland.set", "{\"effect\":\"red\"}").code == 404);

    CHECK(svc.init());
    CHECK(svc.init());
    CHECK(std::string_view(svc.config().effect) == "off");
    CHECK_EQ_INT(svc.config().strip_count, kMaxConfigStrips >= 2 ? 2 : 1);

    CHECK(svc.start());
    CHECK(svc.start());
    CHECK(svc.started());
    CHECK(svc.healthy());
    CHECK_EQ_INT(svc.frame(), 1);
    CHECK(svc.timer_id() != 0);
    CHECK_EQ_INT(loop.active_timers(), 1);
    CHECK_EQ_INT(hw.attached(16) ? 1 : 0, 1);
    if (kMaxConfigStrips >= 2) {
        CHECK(hw.attached(17));
    }
    CHECK_EQ_INT(hw.attach_calls(), static_cast<uint32_t>(svc.config().strip_count));

    // Static off with no windows schedules the slow 15s refresh.
    test::g_fake_now = 14999;
    (void)loop.step(14999);
    CHECK_EQ_INT(svc.frame(), 1);
    test::g_fake_now = 15000;
    (void)loop.step(15000);
    CHECK_EQ_INT(svc.frame(), 2);

    // Timers keep repeating.
    test::g_fake_now = 30000;
    (void)loop.step(30000);
    CHECK_EQ_INT(svc.frame(), 3);

    // Config updates repaint immediately, reset frame, persist and reschedule.
    CHECK(svc.set_config(
              "{\"strips\":[{\"gpio\":5,\"length\":4}],\"effect\":\"red\","
              "\"brightness\":255,\"interval_ms\":250}") == Status::Ok);
    CHECK_EQ_INT(svc.config().strip_count, 1);
    CHECK(std::string_view(svc.config().effect) == "red");
    CHECK_EQ_INT(svc.frame(), 1);
    CHECK_EQ_INT(stg.set_calls, 1);
    CHECK_EQ_INT(stg.commit_calls, 1);
    CHECK(stg.find("garland_cfg") != nullptr);
    CHECK(hw.attached(5));
    const std::vector<LedPixel>* f = hw.frame(5);
    CHECK(f != nullptr);
    if (f != nullptr) {
        CHECK_EQ_INT(f->size(), 4);
        CHECK_EQ_INT((*f)[0].r, 255);
        CHECK_EQ_INT((*f)[0].g, 0);
        CHECK_EQ_INT((*f)[0].b, 0);
        CHECK_EQ_INT((*f)[3].r, 255);
    }

    // Static effect reschedules the slow 15s refresh, ignoring interval_ms.
    test::g_fake_now = 30000 + 14999;
    (void)loop.step(30000 + 14999);
    CHECK_EQ_INT(svc.frame(), 1);
    test::g_fake_now = 45000;
    (void)loop.step(45000);
    CHECK_EQ_INT(svc.frame(), 2);

    // Animation effect at interval 80ms drives the frame counter.
    CHECK(svc.set_config("{\"effect\":\"blink\",\"interval_ms\":80}") == Status::Ok);
    CHECK_EQ_INT(svc.frame(), 1);
    test::g_fake_now += 80;
    (void)loop.step(test::g_fake_now);
    CHECK_EQ_INT(svc.frame(), 2);

    // Invalid set_config leaves config unchanged and does not save.
    const Config before = svc.config();
    const uint32_t sets_before = stg.set_calls;
    CHECK(svc.set_config("") == Status::InvalidArg);
    CHECK(svc.set_config("{bad") == Status::InvalidArg);
    CHECK(svc.set_config("[]") == Status::InvalidArg);
    CHECK(std::string_view(svc.config().effect) == std::string_view(before.effect));
    CHECK_EQ_INT(stg.set_calls, sets_before);

    // Storage failures surface from set_config.
    stg.set_status = Status::IoError;
    CHECK(svc.set_config("{\"effect\":\"blue\"}") == Status::IoError);
    stg.set_status = Status::Ok;
    stg.commit_status = Status::IoError;
    CHECK(svc.set_config("{\"effect\":\"blue\"}") == Status::IoError);
    stg.commit_status = Status::Ok;
    CHECK(svc.set_config("{\"effect\":\"blue\"}") == Status::Ok);
    CHECK(std::string_view(svc.config().effect) == "blue");

    // config_json matches persisted bytes.
    char cbuf[COGITOR_GARLAND_CONFIG_MAX]{};
    const Result<size_t> cw = svc.config_json(std::span<char>(cbuf, sizeof(cbuf)));
    CHECK(cw.ok());
    const std::vector<uint8_t>* stored = stg.find("garland_cfg");
    CHECK(stored != nullptr);
    if (stored != nullptr && cw.ok()) {
        CHECK_EQ_INT(stored->size(), cw.value());
        CHECK(std::memcmp(stored->data(), cbuf, cw.value()) == 0);
    }

    // RPC get/set roundtrip through the session.
    const RpcResult got = rpc_call(tr, "g1", "garland.get");
    CHECK(got.code == 0);
    CHECK(got.data.find("\"effect\":\"blue\"") != std::string::npos);
    const RpcResult set = rpc_call(tr, "g2", "garland.set",
                                   "{\"effect\":\"green\",\"brightness\":200}");
    CHECK(set.code == 0);
    CHECK(set.data.find("\"effect\":\"green\"") != std::string::npos);
    CHECK(set.data.find("\"brightness\":200") != std::string::npos);
    CHECK(std::string_view(svc.config().effect) == "green");
    // Invalid RPC params return 400.
    CHECK(rpc_call(tr, "g3", "garland.set", "[]").code == 400);
    CHECK(rpc_call(tr, "g3", "garland.set", "{bad").code == 400);
    // Oversized params are rejected by the session before reaching the handler.
    std::string big = "{\"effect\":\"red\",\"pad\":\"";
    big += std::string(COGITOR_IOT_RPC_PARAMS_MAX, 'x');
    big += "\"}";
    CHECK(rpc_call(tr, "g4", "garland.set", big).code == 400);

    // Stop cancels timer, clears strips and clears started state.
    const uint32_t clear_show_before = hw.shows_for(5);
    svc.stop();
    CHECK(!svc.started());
    CHECK(!svc.healthy());
    CHECK_EQ_INT(svc.timer_id(), 0);
    CHECK_EQ_INT(loop.active_timers(), 0);
    CHECK(hw.attached(5));
    const std::vector<LedPixel>* cleared = hw.frame(5);
    CHECK(cleared != nullptr);
    if (cleared != nullptr) {
        CHECK_EQ_INT((*cleared)[0].r, 0);
        CHECK_EQ_INT((*cleared)[0].g, 0);
        CHECK_EQ_INT((*cleared)[0].b, 0);
    }
    CHECK(hw.shows_for(5) >= clear_show_before);
    svc.stop();

    // Stopped timer no longer paints.
    const int frames_stopped = svc.frame();
    test::g_fake_now += 1000;
    (void)loop.step(test::g_fake_now);
    CHECK_EQ_INT(svc.frame(), frames_stopped);

    // Restart attaches and paints again.
    CHECK(svc.start());
    CHECK(svc.started());
    const std::vector<LedPixel>* f5 = hw.frame(5);
    CHECK(f5 != nullptr);
    CHECK_EQ_INT(f5 != nullptr ? f5->size() : 0, 4);
    CHECK_EQ_INT(svc.frame(), frames_stopped + 1);
    CHECK_EQ_INT(loop.active_timers(), 1);
    CHECK_EQ_INT(rpc_call(tr, "g5", "garland.get").code, 0);
    svc.stop();
    CHECK_EQ_INT(loop.active_timers(), 0);
}

void test_garland_windows_and_auto()
{
    FakeLedStrip hw;
    FakeTransport tr;
    TestStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    CHECK(session.start() == Status::Ok);
    Loop loop(loop_hooks());
    test::g_fake_now = 0;
    g_minute = 0;

    GarlandServiceOptions opts{};
    opts.minute_of_day = &minute_clock;
    LedStripService leds(hw, session);
    CHECK(leds.start());
    GarlandService svc(leds, session, stg, loop, opts);
    CHECK(svc.init());
    CHECK(svc.start());

    auto color = [&](int gpio) -> LedPixel {
        const std::vector<LedPixel>* f = hw.frame(gpio);
        return f != nullptr && !f->empty() ? (*f)[0] : LedPixel{9, 9, 9};
    };

    // Base blue.
    CHECK(svc.set_config(
              "{\"strips\":[{\"gpio\":5,\"length\":2}],\"effect\":\"blue\","
              "\"brightness\":255,\"mode\":\"effect\"}") == Status::Ok);
    CHECK_EQ_INT(color(5).b, 255);

    // Active window: outside turns off, inside keeps effect.
    CHECK(svc.set_config(
              "{\"active\":{\"enabled\":true,\"from\":\"18:00\",\"to\":\"23:00\"}}") ==
          Status::Ok);
    g_minute = 17 * 60 + 59;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 0);
    g_minute = 18 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 255);
    g_minute = 22 * 60 + 59;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 255);
    g_minute = 23 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 0);

    // Quiet window overrides base effect (disable active window first).
    CHECK(svc.set_config(
              "{\"active\":{\"enabled\":false},"
              "\"quiet\":{\"enabled\":true,\"from\":\"23:00\",\"to\":\"07:00\","
              "\"effect\":\"red\"}}") == Status::Ok);
    g_minute = 23 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).r, 255);
    CHECK_EQ_INT(color(5).b, 0);
    g_minute = 2 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).r, 255);
    g_minute = 6 * 60 + 59;
    svc.paint();
    CHECK_EQ_INT(color(5).r, 255);
    g_minute = 7 * 60;
    svc.paint();
    // Quiet window ended and active window is disabled: base blue resumes.
    CHECK_EQ_INT(color(5).r, 0);
    CHECK_EQ_INT(color(5).b, 255);
    g_minute = 19 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 255);

    // Active window wraps midnight and can be inside.
    CHECK(svc.set_config(
              "{\"quiet\":{\"enabled\":false},"
              "\"active\":{\"enabled\":true,\"from\":\"22:00\",\"to\":\"06:00\"}}") ==
          Status::Ok);
    g_minute = 23 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 255);
    g_minute = 5 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 255);
    g_minute = 12 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 0);

    // Active outside wins over quiet inside.
    g_minute = 2 * 60;
    CHECK(svc.set_config(
              "{\"active\":{\"enabled\":true,\"from\":\"18:00\",\"to\":\"23:00\"},"
              "\"quiet\":{\"enabled\":true,\"from\":\"23:00\",\"to\":\"07:00\","
              "\"effect\":\"red\"}}") == Status::Ok);
    svc.paint();
    CHECK_EQ_INT(color(5).r, 0);
    CHECK_EQ_INT(color(5).b, 0);

    // Quiet without explicit effect defaults to off (fresh service default).
    CHECK(svc.set_config(
              "{\"active\":{\"enabled\":false},"
              "\"quiet\":{\"enabled\":true,\"from\":\"22:00\",\"to\":\"06:00\","
              "\"effect\":\"off\"}}") == Status::Ok);
    g_minute = 23 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).r, 0);
    CHECK_EQ_INT(color(5).b, 0);
    g_minute = 12 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 255);

    // Invalid window time disables that window (does not force off).
    CHECK(svc.set_config(
              "{\"quiet\":{\"enabled\":true,\"from\":\"99:99\",\"to\":\"06:00\","
              "\"effect\":\"red\"}}") == Status::Ok);
    CHECK(!svc.config().quiet.enabled);
    g_minute = 23 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).b, 255);

    // Auto mode cycles effects; min cycle 1 when interval >= auto_ms.
    g_minute = 12 * 60;
    CHECK(svc.set_config(
              "{\"effect\":\"off\",\"mode\":\"auto\",\"interval_ms\":5000,"
              "\"auto_ms\":8000,\"active\":{\"enabled\":false},"
              "\"quiet\":{\"enabled\":false}}") == Status::Ok);
    // set_config painted frame 0: auto[0] = blink on (orange).
    CHECK_EQ_INT(color(5).r, 255);
    CHECK_EQ_INT(color(5).g, 80);
    CHECK_EQ_INT(color(5).b, 20);
    svc.paint();  // frame 1: auto[1] = strobe, odd -> off
    CHECK_EQ_INT(color(5).r, 0);
    CHECK_EQ_INT(color(5).g, 0);
    CHECK_EQ_INT(color(5).b, 0);
    svc.paint();  // frame 2: auto[2] = breathe (warm)
    CHECK(color(5).r > 0);
    CHECK(color(5).r > color(5).g);
    CHECK(color(5).g > color(5).b);
    CHECK(color(5).r >= 180);
    CHECK(color(5).b > 0);
    CHECK(color(5).b < 64);

    // Auto with larger cycle keeps the same effect across frames.
    CHECK(svc.set_config(
              "{\"mode\":\"auto\",\"interval_ms\":200,\"auto_ms\":8000}") ==
          Status::Ok);
    // cycle = 40; frame 0..39 blink.
    svc.paint();
    CHECK_EQ_INT(color(5).r, 255);
    CHECK_EQ_INT(color(5).g, 80);
    for (int i = 0; i < 38; ++i) {
        svc.paint();
    }
    // frame 39 still blink (on since 39/4=9 odd? 39/4=9 -> off)
    CHECK_EQ_INT(color(5).r, 0);
    // frame 40 -> strobe frame 40 even -> on white
    svc.paint();
    CHECK_EQ_INT(color(5).r, 255);
    CHECK_EQ_INT(color(5).g, 255);
    CHECK_EQ_INT(color(5).b, 255);

    // Auto wraps through all 13 effects without diverging.
    for (int i = 0; i < 200; ++i) {
        svc.paint();
    }
    CHECK(svc.frame() > 200);

    // Quiet disables auto cycle while still applying quiet effect.
    CHECK(svc.set_config(
              "{\"mode\":\"auto\",\"effect\":\"white\","
              "\"quiet\":{\"enabled\":true,\"from\":\"22:00\",\"to\":\"06:00\","
              "\"effect\":\"red\"}}") == Status::Ok);
    g_minute = 23 * 60;
    svc.paint();
    CHECK_EQ_INT(color(5).r, 255);
    CHECK_EQ_INT(color(5).g, 0);
    CHECK_EQ_INT(color(5).b, 0);
}

void test_garland_persistence_and_limits()
{
    // Loaded config is applied on init; malformed storage falls back to defaults.
    {
        TestStorage stg;
        const std::string saved =
            "{\"strips\":[{\"gpio\":21,\"length\":12}],\"mode\":\"auto\","
            "\"effect\":\"rainbow\",\"interval_ms\":120,\"auto_ms\":4000,"
            "\"brightness\":77,\"tz\":\"UTC+3\",\"quiet\":{\"enabled\":true,"
            "\"from\":\"01:00\",\"to\":\"05:00\",\"effect\":\"blue\"}}";
        stg.entries.emplace_back("garland_cfg",
                                 std::vector<uint8_t>(saved.begin(), saved.end()));
        FakeLedStrip hw;
        FakeTransport tr;
        iot::Session session(tr, device_cfg(), stg);
        CHECK(session.start() == Status::Ok);
        Loop loop(loop_hooks());
        test::g_fake_now = 0;
        LedStripService leds(hw, session);
        CHECK(leds.start());
        GarlandService svc(leds, session, stg, loop);
        CHECK(svc.init());
        CHECK_EQ_INT(svc.config().strip_count, 1);
        CHECK_EQ_INT(svc.config().strips[0].gpio, 21);
        CHECK_EQ_INT(svc.config().strips[0].length, 12);
        CHECK(std::string_view(svc.config().mode) == "auto");
        CHECK(std::string_view(svc.config().effect) == "rainbow");
        CHECK_EQ_INT(svc.config().interval_ms, 120);
        CHECK_EQ_INT(svc.config().auto_ms, 4000);
        CHECK_EQ_INT(svc.config().brightness, 77);
        CHECK(std::string_view(svc.config().tz) == "UTC+3");
        CHECK(svc.config().quiet.enabled);
        CHECK(std::string_view(svc.config().quiet.from) == "01:00");
        CHECK(std::string_view(svc.config().quiet.effect) == "blue");
        CHECK(svc.start());
        CHECK(hw.attached(21));
        const std::vector<LedPixel>* f21 = hw.frame(21);
        CHECK(f21 != nullptr);
        CHECK_EQ_INT(f21 != nullptr ? f21->size() : 0, 12);
        svc.stop();
    }
    {
        TestStorage stg;
        const std::string bad = "{not valid";
        stg.entries.emplace_back("garland_cfg",
                                 std::vector<uint8_t>(bad.begin(), bad.end()));
        FakeLedStrip hw;
        FakeTransport tr;
        iot::Session session(tr, device_cfg(), stg);
        CHECK(session.start() == Status::Ok);
        Loop loop(loop_hooks());
        LedStripService leds(hw, session);
        CHECK(leds.start());
        GarlandService svc(leds, session, stg, loop);
        CHECK(svc.init());
        CHECK(std::string_view(svc.config().effect) == "off");
        CHECK_EQ_INT(svc.config().strip_count, kMaxConfigStrips >= 2 ? 2 : 1);
    }
    {
        TestStorage stg;
        stg.get_status = Status::IoError;
        FakeLedStrip hw;
        FakeTransport tr;
        iot::Session session(tr, device_cfg(), stg);
        CHECK(session.start() == Status::Ok);
        Loop loop(loop_hooks());
        LedStripService leds(hw, session);
        CHECK(leds.start());
        GarlandService svc(leds, session, stg, loop);
        CHECK(svc.init());
        CHECK(std::string_view(svc.config().effect) == "off");
    }

    // Empty storage key disables persistence.
    {
        TestStorage stg;
        FakeLedStrip hw;
        FakeTransport tr;
        iot::Session session(tr, device_cfg(), stg);
        CHECK(session.start() == Status::Ok);
        Loop loop(loop_hooks());
        GarlandServiceOptions opts{};
        opts.storage_key = "";
        LedStripService leds(hw, session);
        CHECK(leds.start());
        GarlandService svc(leds, session, stg, loop, opts);
        CHECK(svc.init());
        CHECK(svc.set_config("{\"effect\":\"red\"}") == Status::InvalidArg);
        CHECK_EQ_INT(stg.set_calls, 0);
    }

    // Timer allocation failure makes start() fail cleanly.
    {
        TestStorage stg;
        FakeLedStrip hw;
        FakeTransport tr;
        iot::Session session(tr, device_cfg(), stg);
        CHECK(session.start() == Status::Ok);
        Loop loop(loop_hooks());
        test::g_fake_now = 0;
        for (int i = 0; i < COGITOR_LOOP_MAX_TIMERS; ++i) {
            CHECK(loop.add_timer(1000, true, &noop_timer) != 0);
        }
        CHECK_EQ_INT(loop.add_timer(1000, true, &noop_timer), 0);
        LedStripService leds(hw, session);
        CHECK(leds.start());
        GarlandService svc(leds, session, stg, loop);
        CHECK(svc.init());
        CHECK(!svc.start());
        CHECK(!svc.started());
        CHECK_EQ_INT(svc.timer_id(), 0);
    }

    // Default minute clock falls back to hal::now_ms()/60000.
    {
        TestStorage stg;
        FakeLedStrip hw;
        FakeTransport tr;
        iot::Session session(tr, device_cfg(), stg);
        CHECK(session.start() == Status::Ok);
        Loop loop(loop_hooks());
        test::g_fake_now = 0;
        GarlandServiceOptions opts{};
        opts.minute_of_day = nullptr;
        LedStripService leds(hw, session);
        CHECK(leds.start());
        GarlandService svc(leds, session, stg, loop, opts);
        CHECK(svc.init());
        CHECK(svc.start());
        CHECK(svc.set_config(
                  "{\"strips\":[{\"gpio\":5,\"length\":2}],\"effect\":\"red\","
                  "\"brightness\":255,\"quiet\":{\"enabled\":true,"
                  "\"from\":\"10:00\",\"to\":\"11:00\",\"effect\":\"blue\"}}") ==
              Status::Ok);
        const std::vector<LedPixel>* f = hw.frame(5);
        CHECK(f != nullptr);
        if (f != nullptr) {
            CHECK_EQ_INT((*f)[0].r, 255);
            CHECK_EQ_INT((*f)[0].b, 0);
        }
        svc.stop();
    }
}

void test_garland_paint_strips_and_caps()
{
    FakeLedStrip hw;
    FakeTransport tr;
    TestStorage stg;
    iot::Session session(tr, device_cfg(), stg);
    CHECK(session.start() == Status::Ok);
    Loop loop(loop_hooks());
    test::g_fake_now = 0;
    g_minute = 600;

    GarlandServiceOptions opts{};
    opts.minute_of_day = &minute_clock;
    LedStripService leds(hw, session);
    CHECK(leds.start());
    GarlandService svc(leds, session, stg, loop, opts);
    CHECK(svc.init());

    // Configure two strips; hardware attach fails so painting skips them.
    CHECK(svc.set_config(
              "{\"strips\":[{\"gpio\":5,\"length\":2},{\"gpio\":6,\"length\":3}],"
              "\"effect\":\"white\",\"brightness\":255}") == Status::Ok);
    hw.set_attach_error(Status::IoError);
    CHECK(svc.start());
    CHECK(svc.started());
    CHECK(!hw.attached(5));
    CHECK(!hw.attached(6));
    CHECK_EQ_INT(svc.frame(), 1);
    CHECK_EQ_INT(hw.show_calls(), 0);
    svc.stop();
    hw.set_attach_error(Status::Ok);
    CHECK_EQ_INT(loop.active_timers(), 0);

    // Successful start attaches both strips and paints white.
    CHECK(svc.start());
    CHECK(svc.started());
    CHECK(hw.attached(5));
    CHECK(hw.attached(6));
    const std::vector<LedPixel>* f5 = hw.frame(5);
    const std::vector<LedPixel>* f6 = hw.frame(6);
    CHECK(f5 != nullptr);
    CHECK(f6 != nullptr);
    if (f5 != nullptr) {
        CHECK_EQ_INT(f5->size(), 2);
        CHECK_EQ_INT((*f5)[0].r, 255);
        CHECK_EQ_INT((*f5)[0].g, 255);
        CHECK_EQ_INT((*f5)[0].b, 255);
    }
    if (f6 != nullptr) {
        CHECK_EQ_INT(f6->size(), 3);
        CHECK_EQ_INT((*f6)[2].b, 255);
    }

    // Detaching one strip makes paint skip it while the other still updates.
    CHECK(leds.detach(5));
    CHECK(!hw.attached(5));
    const uint32_t shows6 = hw.shows_for(6);
    svc.paint();
    CHECK(hw.frame(5) == nullptr);
    CHECK(hw.frame(6) != nullptr);
    CHECK(hw.shows_for(6) > shows6);

    // Hardware show errors do not stop the service.
    hw.set_error(Status::IoError);
    svc.paint();
    CHECK(svc.started());
    hw.set_error(Status::Ok);
    svc.stop();
    CHECK_EQ_INT(loop.active_timers(), 0);
}

} // namespace

void garland()
{
    test_effect_names();
    test_effect_frames();
    test_config_default_and_json();
    test_time_helpers();
    test_config_parse();
    test_esp32_flash_pin_guard();
    test_led_strip_service();
    test_led_extension_card();
    test_garland_extension_card();
    test_garland_service_basic();
    test_garland_windows_and_auto();
    test_garland_persistence_and_limits();
    test_garland_paint_strips_and_caps();
}

} // namespace tests
