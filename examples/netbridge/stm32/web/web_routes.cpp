#include "web/web_routes.hpp"

#include <cstdint>

#include "cogitor/http/headers.hpp"

namespace cogitor_example::web {

namespace {

/* One instance, file-static, because cogitor::http::Server stores the Handler and
   a bound member would dangle. Handlers are plain functions over this state, which
   is also what lets the host tests install a stub source and nothing else. */
StatusSource* g_source = nullptr;
std::span<char> g_scratch{};
std::size_t g_requests = 0;
std::size_t g_rejected = 0;

void send_json(cogitor::http::RequestContext& ctx, uint16_t code, std::string_view reason,
               std::string_view body) noexcept
{
    cogitor::http::Headers headers;
    (void)headers.add("Content-Type", "application/json");
    (void)headers.add("Cache-Control", "no-store");
    (void)ctx.send(code, reason, headers,
                   {reinterpret_cast<const uint8_t*>(body.data()), body.size()});
}

void handle_index(cogitor::http::RequestContext& ctx)
{
    ++g_requests;
    const std::string_view page = index_html();
    cogitor::http::Headers headers;
    (void)headers.add("Content-Type", "text/html; charset=utf-8");
    /* The page re-reads /api/status on a timer; caching the document itself would
     * only hide the fact that a new firmware build is running. */
    (void)headers.add("Cache-Control", "no-store");
    (void)ctx.send(200, "OK", headers,
                   {reinterpret_cast<const uint8_t*>(page.data()), page.size()});
}

void handle_status(cogitor::http::RequestContext& ctx)
{
    ++g_requests;
    if (g_source == nullptr) {
        /* The same answer /api/led gives: the node is serving, its telemetry is not.
         * Falling through would report a renderer failure instead, because an
         * uninstalled source also means an empty scratch buffer. */
        send_json(ctx, 503, "Service Unavailable", "{\"error\":\"no status source\"}");
        return;
    }
    NodeStatus st;
    g_source->fill(st);
    const cogitor::Result<std::size_t> rendered = render_status(st, g_scratch);
    if (!rendered) {
        /* Never a half-written object: the page cannot tell truncated JSON from a
         * legitimately short one, but it can show an error. */
        ++g_rejected;
        send_json(ctx, 500, "Internal Server Error", "{\"error\":\"status does not fit\"}");
        return;
    }
    const std::size_t len = rendered.value();
    cogitor::http::Headers headers;
    (void)headers.add("Content-Type", "application/json");
    (void)headers.add("Cache-Control", "no-store");
    (void)ctx.send(200, "OK", headers,
                   {reinterpret_cast<const uint8_t*>(g_scratch.data()), len});
}

void handle_led(cogitor::http::RequestContext& ctx)
{
    ++g_requests;
    if (g_source == nullptr) {
        send_json(ctx, 503, "Service Unavailable", "{\"error\":\"no status source\"}");
        return;
    }
    NodeStatus st;
    g_source->fill(st);
    const bool want = !st.led_on;
    if (!g_source->set_led(want)) {
        send_json(ctx, 409, "Conflict", "{\"error\":\"this node has no LED\"}");
        return;
    }
    static constexpr char kOn[] = "{\"led\":true}";
    static constexpr char kOff[] = "{\"led\":false}";
    const std::string_view body = want ? std::string_view{kOn} : std::string_view{kOff};
    send_json(ctx, 200, "OK", body);
}

} // namespace

void install(StatusSource& source, std::span<char> scratch) noexcept
{
    g_source = &source;
    g_scratch = scratch;
    g_requests = 0;
    g_rejected = 0;
}

cogitor::Status add_routes(cogitor::http::Server& server) noexcept
{
    /* Method mismatches and unknown paths already have answers in the server
     * (405 with Allow, 404), so nothing here duplicates them. */
    cogitor::Status st = server.add_route(cogitor::http::Method::Get, "/", &handle_index);
    if (st != cogitor::Status::Ok) {
        return st;
    }
    st = server.add_route(cogitor::http::Method::Get, "/api/status", &handle_status);
    if (st != cogitor::Status::Ok) {
        return st;
    }
    return server.add_route(cogitor::http::Method::Post, "/api/led", &handle_led);
}

std::size_t request_count() noexcept
{
    return g_requests;
}

std::size_t rejected_count() noexcept
{
    return g_rejected;
}

} // namespace cogitor_example::web
