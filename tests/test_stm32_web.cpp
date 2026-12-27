/* Host tests for the STM32 example's status page.
 *
 * The page is the one part of an embedded example that a user sees first and that
 * no board is needed to verify: the renderer takes a plain struct and the routes
 * talk to cogitor::http::Server over hal::Stream, so every response branch -
 * including the ones a healthy board almost never shows (status that does not fit
 * the scratch buffer, a node without an LED) - is reachable here deterministically.
 */

#include "harness.hpp"

#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

#include "cogitor/core/json.hpp"
#include "cogitor/http/http.hpp"

#include "fake_stream.hpp"
#include "web/status_page.hpp"
#include "web/web_routes.hpp"

namespace {

using namespace cogitor;
using namespace cogitor_example;

bool contains(std::string_view hay, std::string_view needle)
{
    return hay.find(needle) != std::string_view::npos;
}

NodeStatus full_status()
{
    NodeStatus st;
    st.fw_version = "1.4.5";
    st.platform_host = "iot.example.test";
    st.product_id = "Main";
    st.device_id = "stm32h743";
    st.ssid = "lab-2.4";
    st.ip = "192.168.1.61";
    st.link_baud = 921600u;
    st.uptime_s = 3728u;
    st.heap_free = 41943u;
    st.rssi = -57;
    st.channel = 6u;
    st.iot_connects = 3u;
    st.iot_reconnects = 2u;
    st.iot_connect_failures = 1u;
    st.metrics_sent = 184u;
    st.link_ready = true;
    st.wifi_associated = true;
    st.net_up = true;
    st.iot_online = true;
    st.iot_tls = true;
    st.ntp_synced = true;
    st.led_on = true;
    return st;
}

std::string render(const NodeStatus& st, std::span<char> out, Status& status_out)
{
    const Result<size_t> r = render_status(st, out);
    status_out = r ? Status::Ok : r.status();
    return r ? std::string(out.data(), r.value()) : std::string{};
}

void check_json_string(const char* file, int line, std::string_view json,
                       std::string_view key, std::string_view want)
{
    char msg[64] = {0};
    std::snprintf(msg, sizeof(msg), "json \"%.*s\"", static_cast<int>(key.size()),
                  key.data());

    std::string_view raw;
    ++test::g_checks;
    if (!JsonReader(json).find(key, raw)) {
        test::fail(file, line, msg);
        return;
    }
    char scratch[128] = {0};
    std::string_view got;
    ++test::g_checks;
    if (!JsonReader::as_string(raw, scratch, got)) {
        test::fail(file, line, msg);
        return;
    }
    ++test::g_checks;
    if (got != want) {
        test::fail(file, line, msg);
    }
}

bool json_flag(std::string_view json, std::string_view key, bool want)
{
    std::string_view raw;
    if (!JsonReader(json).find(key, raw)) {
        return false;
    }
    bool got = !want;
    return JsonReader::as_bool(raw, got) && got == want;
}

bool json_number(std::string_view json, std::string_view key, int64_t want)
{
    std::string_view raw;
    if (!JsonReader(json).find(key, raw)) {
        return false;
    }
    int64_t got = 0;
    return JsonReader::as_i64(raw, got) && got == want;
}

void test_render_full()
{
    alignas(4) char buf[2048] = {0};
    const NodeStatus st = full_status();

    Status status = Status::Ok;
    const std::string json = render(st, buf, status);
    CHECK(status == Status::Ok);
    CHECK(!json.empty());
    CHECK(json.front() == '{');
    CHECK(json.back() == '}');

    check_json_string(__FILE__, __LINE__, json, "fw", "1.4.5");
    check_json_string(__FILE__, __LINE__, json, "host", "iot.example.test");
    check_json_string(__FILE__, __LINE__, json, "product", "Main");
    check_json_string(__FILE__, __LINE__, json, "device", "stm32h743");
    CHECK(json_flag(json, "online", true));
    CHECK(json_flag(json, "tls", true));
    CHECK(json_flag(json, "ntp", true));
    CHECK(json_flag(json, "led", true));

    std::string_view net;
    std::string_view iot;
    CHECK(JsonReader(json).find("net", net));
    CHECK(JsonReader(json).find("iot", iot));
    CHECK(contains(net, "\"up\":true"));
    CHECK(contains(net, "\"link\":true"));
    CHECK(contains(net, "\"wifi\":true"));
    CHECK(contains(net, "\"ip\":\"192.168.1.61\""));
    CHECK(contains(net, "\"ssid\":\"lab-2.4\""));
    CHECK(contains(net, "\"rssi\":-57"));
    CHECK(contains(net, "\"channel\":6"));
    CHECK(contains(net, "\"baud\":921600"));
    CHECK(contains(iot, "\"connects\":3"));
    CHECK(contains(iot, "\"reconnects\":2"));
    CHECK(contains(iot, "\"failures\":1"));
    CHECK(contains(iot, "\"metrics\":184"));

    CHECK(json_number(json, "uptime_s", 3728));
    CHECK(json_number(json, "heap_free", 41943));

    // Nothing beyond the reported length may be touched: the caller hands a
    // fixed scratch buffer to a browser-facing response.
    CHECK_EQ_INT(buf[json.size()], 0);
}

void test_render_minimal()
{
    alignas(4) char buf[1024] = {0};
    const NodeStatus st;

    Status status = Status::Ok;
    const std::string json = render(st, buf, status);
    CHECK(status == Status::Ok);
    CHECK(json.size() > 2u);
    check_json_string(__FILE__, __LINE__, json, "fw", "");
    CHECK(json_flag(json, "online", false));
    CHECK(json_flag(json, "tls", false));

    // A cold node must still answer with the keys the page reads unguarded:
    // s.net.baud and s.iot.connects are dereferenced without a check, and
    // JsonReader::find only sees top-level keys, so nested ones come from the token.
    std::string_view net;
    std::string_view iot;
    CHECK(JsonReader(json).find("net", net));
    CHECK(JsonReader(json).find("iot", iot));
    CHECK(contains(net, "\"baud\":0"));
    CHECK(contains(net, "\"ip\":\"\""));
    CHECK(contains(net, "\"rssi\":0"));
    CHECK(contains(iot, "\"connects\":0"));
}

void test_render_escaping()
{
    alignas(4) char buf[1024] = {0};
    NodeStatus st;
    st.device_id = "dev\"1\\2\n";
    st.ssid = std::string_view{"a\rb\tc\x01""z"};
    st.fw_version = "\xC3\xA9"; /* UTF-8 "é", must pass through byte-for-byte */

    Status status = Status::Ok;
    const std::string json = render(st, buf, status);
    CHECK(status == Status::Ok);
    CHECK(contains(json, "\"dev\\\"1\\\\2\\n\""));
    CHECK(contains(json, "\"a\\rb\\tc\\u0001z\""));
    CHECK(contains(json, "\"\xC3\xA9\""));

    // Escaping is only correct if the document still parses and decodes back.
    check_json_string(__FILE__, __LINE__, json, "device", "dev\"1\\2\n");

    // "ssid" is nested, and JsonReader::as_string documents \uXXXX as unsupported,
    // so assert the wire form the browser's JSON.parse does understand.
    std::string_view net;
    CHECK(JsonReader(json).find("net", net));
    std::string_view raw_ssid;
    CHECK(JsonReader(net).find("ssid", raw_ssid));
    CHECK(raw_ssid == std::string_view{"\"a\\rb\\tc\\u0001z\""});
}

void test_render_capacity()
{
    alignas(4) char wide[2048] = {0};
    Status status = Status::Ok;
    const std::string full = render(full_status(), wide, status);
    CHECK(status == Status::Ok);
    const size_t needed = full.size();

    // Exact fit still succeeds - the boundary the page's 1 KiB scratch is sized for.
    {
        alignas(4) char exact[2048] = {0};
        status = Status::Ok;
        const std::string json = render(full_status(), {exact, needed}, status);
        CHECK(status == Status::Ok);
        CHECK(json == full);
    }
    // One byte short must fail as NoMem, never as a truncated success.
    {
        alignas(4) char short_buf[2048] = {0};
        status = Status::Ok;
        const std::string json = render(full_status(), {short_buf, needed - 1u}, status);
        CHECK(status == Status::NoMem);
        CHECK(json.empty());
    }
    {
        alignas(4) char one[1] = {0};
        status = Status::Ok;
        CHECK(render(full_status(), one, status).empty());
        CHECK(status == Status::NoMem);
    }
    CHECK(render(full_status(), std::span<char>{}, status).empty());
    CHECK(status == Status::NoMem);
}

/* Reports whatever the test wants and remembers the LED commands it was asked
   to apply, which is what lets the route test assert the toggle order. */
class StubNode final : public web::StatusSource
{
public:
    NodeStatus snapshot;
    std::string led_log;
    bool accepts_led = true;

    void fill(NodeStatus& st) noexcept override { st = snapshot; }

    bool set_led(bool on) noexcept override
    {
        if (!accepts_led) {
            return false;
        }
        snapshot.led_on = on;
        led_log += on ? '1' : '0';
        return true;
    }
};

struct Response
{
    int status = 0;
    std::string headers;
    std::string body;
};

Response serve(http::Server& srv, std::string_view request)
{
    test::FakeStream st;
    st.open("node", 80, 0u);
    st.feed(request);
    const Status done = srv.handle_connection(st);
    CHECK(done == Status::Ok);

    const std::string tx = st.tx_text();
    Response r;
    const size_t head_end = tx.find("\r\n\r\n");
    if (head_end == std::string::npos) {
        r.status = -1;
        return r;
    }
    r.headers = tx.substr(0, head_end);
    r.body = tx.substr(head_end + 4u);
    if (r.headers.rfind("HTTP/1.1 200", 0) == 0u) {
        r.status = 200;
    } else if (const size_t sp = r.headers.find(' '); sp != std::string::npos) {
        const size_t code = r.headers.find_first_of("0123456789", sp);
        if (code != std::string::npos) {
            r.status = std::stoi(r.headers.substr(code, 3u));
        }
    }
    return r;
}

void test_routes_without_source()
{
    /* install() has not run yet in this process, so g_source is null. Both
     * degraded answers exist for a reason: a page that renders "unknown" is
     * still useful, a 503 on the control is honest. */
    http::Server srv;
    CHECK(web::add_routes(srv) == Status::Ok);

    const size_t served_before = web::request_count();

    const Response led = serve(srv, "POST /api/led HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(led.status, 503);
    CHECK(led.body == "{\"error\":\"no status source\"}");
    CHECK(contains(led.headers, "Content-Type: application/json"));

    const Response status = serve(srv, "GET /api/status HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(status.status, 503);
    CHECK(status.body == "{\"error\":\"no status source\"}");
    // Serving with no telemetry is not a renderer failure.
    CHECK_EQ_INT(web::rejected_count(), 0);

    // The router is thin on purpose: 404 and 405 belong to http::Server, and an
    // unrouted request must not look like served traffic in the counters.
    CHECK_EQ_INT(serve(srv, "GET /nope HTTP/1.1\r\nHost: n\r\n\r\n").status, 404);
    const Response not_allowed = serve(srv, "DELETE /api/status HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(not_allowed.status, 405);
    CHECK(contains(not_allowed.headers, "Allow:"));
    CHECK_EQ_INT(web::request_count(), served_before + 2u);
}

void test_routes()
{
    StubNode node;
    node.snapshot = full_status();
    alignas(4) char scratch[1024] = {0};
    web::install(node, {scratch, sizeof(scratch)});

    http::Server srv;
    CHECK(web::add_routes(srv) == Status::Ok);
    const size_t base = web::request_count();
    CHECK_EQ_INT(web::rejected_count(), 0);

    // GET / is the document the browser polls from; caching it would hide a new build.
    const Response index = serve(srv, "GET / HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(index.status, 200);
    CHECK(index.body == index_html());
    CHECK(contains(index.headers, "Content-Type: text/html; charset=utf-8"));
    CHECK(contains(index.headers, "Cache-Control: no-store"));

    // GET /api/status must agree with the renderer byte for byte.
    Status st_ok = Status::Ok;
    const std::string expected = render(node.snapshot, scratch, st_ok);
    const Response status = serve(srv, "GET /api/status HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(status.status, 200);
    CHECK(status.body == expected);
    CHECK(contains(status.headers, "Content-Length:"));
    CHECK(contains(status.headers, "Content-Type: application/json"));

    // POST /api/led flips the reported state and reports the new one.
    const Response first = serve(srv, "POST /api/led HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(first.status, 200);
    CHECK(first.body == "{\"led\":false}");
    const Response again = serve(srv, "POST /api/led HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(again.status, 200);
    CHECK(again.body == "{\"led\":true}");
    CHECK(node.led_log == "01");

    const Response after = serve(srv, "GET /api/status HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK(json_flag(after.body, "led", true));

    // HEAD is answered from the GET route without a body.
    const Response head = serve(srv, "HEAD / HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(head.status, 200);
    CHECK(head.body.empty());
    CHECK(contains(head.headers, "Content-Length:"));

    // A source that knows nothing yet: the page must still receive every key.
    CHECK_EQ_INT(web::rejected_count(), 0);
    CHECK_EQ_INT(web::request_count(), base + 6u);

    StubNode cold;
    web::install(cold, {scratch, sizeof(scratch)});
    // install() zeroes the counters: they describe one boot of one node.
    CHECK_EQ_INT(web::request_count(), 0u);
    const Response empty = serve(srv, "GET /api/status HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(empty.status, 200);
    CHECK(json_flag(empty.body, "online", false));
    CHECK(json_flag(empty.body, "tls", false));
    std::string_view cold_net;
    CHECK(JsonReader(empty.body).find("net", cold_net));
    CHECK(contains(cold_net, "\"ip\":\"\""));
    CHECK(contains(cold_net, "\"baud\":0"));
    CHECK_EQ_INT(web::request_count(), 1u);
}

void test_routes_degraded()
{
    StubNode node;
    node.snapshot = full_status();
    alignas(4) char tiny[16] = {0};
    web::install(node, {tiny, sizeof(tiny)});

    http::Server srv;
    CHECK(web::add_routes(srv) == Status::Ok);
    const size_t base = web::request_count();

    /* The scratch cannot hold the object. A partial body would be indistinguishable
     * from a legitimately short one, so this is a 500 and a counted rejection. */
    const Response status = serve(srv, "GET /api/status HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(status.status, 500);
    CHECK(status.body == "{\"error\":\"status does not fit\"}");
    CHECK_EQ_INT(web::rejected_count(), 1);
    CHECK_EQ_INT(web::request_count(), base + 1u);

    // A node built without an LED must not pretend the command worked.
    node.accepts_led = false;
    const Response led = serve(srv, "POST /api/led HTTP/1.1\r\nHost: n\r\n\r\n");
    CHECK_EQ_INT(led.status, 409);
    CHECK(led.body == "{\"error\":\"this node has no LED\"}");
    CHECK(node.led_log.empty());

    // The index does not depend on the scratch, so it still serves.
    CHECK_EQ_INT(serve(srv, "GET / HTTP/1.1\r\nHost: n\r\n\r\n").status, 200);
    CHECK_EQ_INT(web::rejected_count(), 1);
}

void test_index_page_is_self_contained()
{
    const std::string_view page = index_html();
    CHECK(page.size() > 512u);
    CHECK(contains(page, "fetch('/api/status'"));
    CHECK(contains(page, "method:'POST'"));
    // One asset only: no CDN, no font, no framework - the node has no internet
    // route of its own until the platform session is up.
    CHECK(!contains(page, "http://"));
    CHECK(!contains(page, "https://"));
    CHECK(!contains(page, "<link"));
    CHECK(!contains(page, "src="));
    // The fields the renderer guarantees must all be read.
    CHECK(contains(page, "s.net.rssi"));
    CHECK(contains(page, "s.iot.connects"));
    CHECK(contains(page, "s.iot.last_error"));
    CHECK(contains(page, "s.tls"));
}

/* "offline" is a symptom, the failed status is the diagnosis, and a node that has
 * never failed must not invent the key - the page renders '-' from its absence. */
void test_render_last_error()
{
    alignas(4) char buf[1024] = {0};
    Status status = Status::Ok;

    const std::string clean = render(full_status(), buf, status);
    CHECK(status == Status::Ok);
    CHECK(!contains(clean, "\"last_error\""));

    NodeStatus st = full_status();
    st.iot_last_error = "Timeout";
    status = Status::Ok;
    const std::string json = render(st, buf, status);
    CHECK(status == Status::Ok);
    std::string_view iot;
    CHECK(JsonReader(json).find("iot", iot));
    CHECK(contains(iot, "\"last_error\":\"Timeout\""));
    // The key is appended inside "iot", so exactly one comma more than the clean body.
    CHECK(json.size() == clean.size() + std::string_view{",\"last_error\":\"Timeout\""}.size());
}

} // namespace

namespace tests {

void stm32_web()
{
    test_render_full();
    test_render_minimal();
    test_render_escaping();
    test_render_capacity();
    test_render_last_error();
    test_routes_without_source();
    test_routes();
    test_routes_degraded();
    test_index_page_is_self_contained();
}

} // namespace tests
