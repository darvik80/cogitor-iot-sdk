#include "harness.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>

#include "cogitor/http/http.hpp"

namespace {

using namespace cogitor;
using namespace cogitor::http;

void check_status_impl(const char* file, int line, Status got, Status want)
{
    ++test::g_checks;
    if (got != want) {
        test::fail_eq_int(file, line, "status", static_cast<long long>(got),
                          static_cast<long long>(want));
    }
}

#define CHECK_STATUS(expr, want) check_status_impl(__FILE__, __LINE__, (expr), (want))

std::span<const uint8_t> bytes_of(std::string_view text) noexcept
{
    return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()),
                                    text.size());
}

bool contains(std::string_view hay, std::string_view needle)
{
    return hay.find(needle) != std::string_view::npos;
}

size_t count_occurences(std::string_view hay, std::string_view needle)
{
    size_t count = 0;
    size_t pos = 0;
    while ((pos = hay.find(needle, pos)) != std::string_view::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

class TestStream final : public hal::Stream {
public:
    Status open_status = Status::Ok;
    Status read_error = Status::Ok;
    bool write_ok = true;
    bool eof = false;
    bool is_open_ = false;
    size_t max_read = 0;
    int open_count = 0;
    int close_count = 0;
    int write_count = 0;
    std::string opened_host;
    uint16_t opened_port = 0;
    std::string rx;
    size_t rx_pos = 0;
    std::string tx;

    Status open(std::string_view host, uint16_t port, uint32_t) override
    {
        ++open_count;
        opened_host.assign(host);
        opened_port = port;
        if (open_status != Status::Ok) {
            return open_status;
        }
        is_open_ = true;
        return Status::Ok;
    }

    void close() noexcept override
    {
        if (is_open_) {
            ++close_count;
        }
        is_open_ = false;
    }

    bool is_open() const noexcept override { return is_open_; }

    Result<size_t> read(std::span<uint8_t> dst, uint32_t) override
    {
        if (!is_open_) {
            return Status::Closed;
        }
        if (rx_pos >= rx.size()) {
            if (read_error != Status::Ok) {
                return read_error;
            }
            if (eof) {
                return Status::Closed;
            }
            return size_t{0};
        }
        if (dst.empty()) {
            return size_t{0};
        }
        size_t n = std::min(dst.size(), rx.size() - rx_pos);
        if (max_read != 0u && n > max_read) {
            n = max_read;
        }
        for (size_t i = 0; i < n; ++i) {
            dst[i] = static_cast<uint8_t>(rx[rx_pos + i]);
        }
        rx_pos += n;
        return n;
    }

    bool write(std::span<const uint8_t> head, std::span<const uint8_t> tail = {}) override
    {
        if (!write_ok || !is_open_) {
            return false;
        }
        ++write_count;
        tx.append(reinterpret_cast<const char*>(head.data()), head.size());
        tx.append(reinterpret_cast<const char*>(tail.data()), tail.size());
        return true;
    }

    void ensure_open() { is_open_ = true; }
    void feed(std::string_view text) { rx.append(text); }
    void clear_tx() { tx.clear(); }
    size_t rx_left() const { return rx.size() - rx_pos; }
};

TestStream open_stream()
{
    TestStream s;
    s.ensure_open();
    return s;
}

struct SinkCollector {
    std::string data;
    int calls = 0;
    Status result = Status::Ok;

    Status on_chunk(std::span<const uint8_t> chunk) noexcept
    {
        ++calls;
        data.append(reinterpret_cast<const char*>(chunk.data()), chunk.size());
        return result;
    }

    BodySink sink() noexcept { return cogitor::bind<&SinkCollector::on_chunk>(this); }
};

Request make_request(Method method, std::string_view target,
                     std::string_view host = "example.com")
{
    Request req;
    req.method = method;
    req.target.assign(target);
    if (!host.empty()) {
        (void)req.headers.add("Host", host);
    }
    return req;
}

Status read_all_body(BodyReader& body, std::string& out, size_t chunk_size = 64) noexcept
{
    uint8_t buf[256] = {};
    if (chunk_size == 0u || chunk_size > sizeof(buf)) {
        chunk_size = sizeof(buf);
    }
    for (;;) {
        if (body.complete()) {
            return Status::Ok;
        }
        const Result<size_t> result =
            body.read(std::span<uint8_t>(buf, chunk_size));
        if (!result.ok()) {
            return result.status();
        }
        if (result.value() == 0u) {
            return Status::Ok;
        }
        out.append(reinterpret_cast<const char*>(buf), result.value());
    }
}

void test_headers()
{
    Headers h;
    CHECK_EQ_INT(h.size(), 0);
    CHECK(h.empty());
    CHECK_EQ_INT(h.bytes_used(), 0);

    CHECK_STATUS(h.add("Content-Type", "  text/plain  "), Status::Ok);
    CHECK_STATUS(h.add("X-Test", "one"), Status::Ok);
    CHECK_STATUS(h.add("x-test", "two"), Status::Ok);
    CHECK_EQ_INT(h.size(), 3);
    CHECK_EQ_INT(h.count("X-TEST"), 2);
    CHECK_EQ_INT(h.count("missing"), 0);
    CHECK(h.has("content-type"));
    CHECK(!h.has("missing"));

    std::string_view value;
    CHECK(h.get("CONTENT-TYPE", value));
    CHECK(value == "text/plain");
    CHECK(h.get("x-test", value));
    CHECK(value == "one");
    CHECK(!h.get("missing", value));
    CHECK(value.empty());

    const Header first = h.at(0);
    CHECK(first.name == "Content-Type");
    CHECK(first.value == "text/plain");
    const Header second = h.at(1);
    CHECK(second.name == "X-Test");
    CHECK(second.value == "one");
    const Header third = h.at(2);
    CHECK(third.value == "two");
    const Header missing = h.at(99);
    CHECK(missing.name.empty());
    CHECK(missing.value.empty());

    CHECK_EQ_INT(h.remove("x-test"), 2);
    CHECK_EQ_INT(h.size(), 1);
    CHECK(h.get("content-type", value));
    CHECK(value == "text/plain");
    CHECK_EQ_INT(h.remove("content-type"), 1);
    CHECK(h.empty());
    CHECK_EQ_INT(h.bytes_used(), 0);

    CHECK_STATUS(h.add("A", "1"), Status::Ok);
    CHECK_STATUS(h.add("B", "2"), Status::Ok);
    CHECK_STATUS(h.add("A", "3"), Status::Ok);
    CHECK_STATUS(h.add("C", "4"), Status::Ok);
    CHECK_EQ_INT(h.remove("a"), 2);
    CHECK_EQ_INT(h.size(), 2);
    CHECK(h.get("B", value));
    CHECK(value == "2");
    CHECK(h.get("C", value));
    CHECK(value == "4");
    CHECK_EQ_INT(h.bytes_used(), 4);

    CHECK_STATUS(h.set("b", "9"), Status::Ok);
    CHECK_EQ_INT(h.size(), 2);
    CHECK_EQ_INT(h.count("b"), 1);
    CHECK(h.get("b", value));
    CHECK(value == "9");
    CHECK(h.get("c", value));
    CHECK(value == "4");

    CHECK_STATUS(h.add("D", "5"), Status::Ok);
    CHECK_EQ_INT(h.size(), 3);
    CHECK(h.get("d", value));
    CHECK(value == "5");

    CHECK_STATUS(h.add("", "v"), Status::InvalidArg);
    CHECK_STATUS(h.add("Bad Name", "v"), Status::InvalidArg);
    CHECK_STATUS(h.add("Bad:Name", "v"), Status::InvalidArg);
    CHECK_STATUS(h.add("X", "bad\r\nvalue"), Status::InvalidArg);
    CHECK_STATUS(h.add("X", std::string_view("a\0b", 3)), Status::InvalidArg);
    CHECK_STATUS(h.add("X", "del\x7f"), Status::InvalidArg);
    CHECK_STATUS(h.add("X", "ok\tvalue"), Status::Ok);
    CHECK(h.get("x", value));
    CHECK(value == "ok\tvalue");

    const uint16_t previous_count = h.size();
    CHECK_STATUS(h.set("X", "bad\n"), Status::InvalidArg);
    CHECK_EQ_INT(h.size(), previous_count);
    CHECK(h.get("x", value));
    CHECK(value == "ok\tvalue");

    Headers full;
    for (size_t i = 0; i < Headers::max_headers; ++i) {
        char name[16] = {};
        std::snprintf(name, sizeof(name), "H%u", static_cast<unsigned>(i));
        CHECK_STATUS(full.add(name, "v"), Status::Ok);
    }
    CHECK_EQ_INT(full.size(), Headers::max_headers);
    CHECK_STATUS(full.add("Overflow", "v"), Status::Full);
    CHECK_STATUS(full.set("Overflow", "v"), Status::Full);
    CHECK_STATUS(full.set("H0", "new"), Status::Ok);
    CHECK_EQ_INT(full.size(), Headers::max_headers);

    Headers bytes;
    const std::string max_value(Headers::max_bytes - 1u, 'a');
    CHECK_STATUS(bytes.add("X", max_value), Status::Ok);
    CHECK_EQ_INT(bytes.bytes_used(), Headers::max_bytes);
    CHECK_STATUS(bytes.add("Y", "b"), Status::Full);
    CHECK_STATUS(bytes.set("Y", "b"), Status::Full);
    const std::string huge(Headers::max_bytes + 1u, 'b');
    CHECK_STATUS(bytes.set("X", huge), Status::Full);
    CHECK_EQ_INT(bytes.bytes_used(), Headers::max_bytes);
    std::string_view big_value;
    CHECK(bytes.get("X", big_value));
    CHECK_EQ_INT(big_value.size(), max_value.size());
    CHECK_EQ_INT(bytes.remove("X"), 1);
    CHECK_STATUS(bytes.add("Y", "b"), Status::Ok);

    bytes.clear();
    CHECK(bytes.empty());
    CHECK_EQ_INT(bytes.bytes_used(), 0);
}

void test_message_parsers()
{
    // Request::set_method / set_target / path / query
    Request req;
    CHECK_STATUS(req.set_method("GET"), Status::Ok);
    CHECK(req.method == Method::Get);
    CHECK(req.method_text() == "GET");
    CHECK_STATUS(req.set_method("PROPFIND"), Status::Ok);
    CHECK(req.method == Method::Other);
    CHECK(req.method_text() == "PROPFIND");
    CHECK_STATUS(req.set_method("ABCDEFGHIJKLMNOPQ"), Status::Full);
    CHECK(req.method == Method::Other);
    CHECK(req.method_text() == "PROPFIND");
    CHECK_STATUS(req.set_method("ABSTRACT"), Status::Ok);
    CHECK(req.method == Method::Other);
    CHECK(req.method_text() == "ABSTRACT");
    CHECK_STATUS(req.set_method(""), Status::InvalidArg);
    CHECK_STATUS(req.set_method("BAD METHOD"), Status::InvalidArg);
    CHECK(req.method_text() == "ABSTRACT");
    CHECK_STATUS(req.set_method("DELETE"), Status::Ok);
    CHECK(req.method == Method::Delete);
    CHECK(req.method_text() == "DELETE");

    CHECK_STATUS(req.set_target("/a/b?x=1"), Status::Ok);
    CHECK(req.target.view() == "/a/b?x=1");
    CHECK(req.path() == "/a/b");
    CHECK(req.query() == "x=1");
    CHECK_STATUS(req.set_target("/"), Status::Ok);
    CHECK(req.path() == "/");
    CHECK(req.query().empty());
    CHECK_STATUS(req.set_target("/only?"), Status::Ok);
    CHECK(req.path() == "/only");
    CHECK(req.query().empty());
    CHECK_STATUS(req.set_target("*"), Status::Ok);
    CHECK(req.path() == "*");
    CHECK_STATUS(req.set_target("relative"), Status::InvalidArg);
    CHECK(req.target.view() == "*");
    const std::string long_target = "/" + std::string(COGITOR_HTTP_MAX_TARGET, 'a');
    CHECK_STATUS(req.set_target(long_target), Status::Full);
    CHECK(req.target.view() == "*");

    // Valid request head and leftover bytes.
    {
        TestStream s;
        s.ensure_open();
        s.feed(
            "POST /a/b?x=1 HTTP/1.1\r\n"
            "Host: example.com\r\n"
            "X-Empty:\r\n"
            "X-Trim:   value with spaces  \r\n"
            "Multi: 1\r\n"
            "Multi: 2\r\n"
            "Connection: keep-alive, Close\r\n"
            "\r\n"
            "BODY");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Ok);
        CHECK(parsed.method == Method::Post);
        CHECK(parsed.method_text() == "POST");
        CHECK(parsed.target.view() == "/a/b?x=1");
        CHECK(parsed.version == Version::Http11);
        CHECK_EQ_INT(parsed.headers.size(), 6);
        std::string_view v;
        CHECK(parsed.headers.get("host", v) && v == "example.com");
        CHECK(parsed.headers.get("x-empty", v) && v.empty());
        CHECK(parsed.headers.get("x-trim", v) && v == "value with spaces");
        CHECK_EQ_INT(parsed.headers.count("multi"), 2);
        CHECK(parsed.headers.get("multi", v) && v == "1");
        CHECK(connection_has_token(parsed.headers, "close"));
        CHECK(connection_has_token(parsed.headers, "keep-alive"));
        CHECK(!connection_has_token(parsed.headers, "clos"));
        uint8_t rest[4] = {};
        CHECK_STATUS(conn.read_exact(std::span<uint8_t>(rest, sizeof(rest)), 100), Status::Ok);
        CHECK(std::string_view(reinterpret_cast<const char*>(rest), 4) == "BODY");
    }

    // Minimal HTTP/1.0, OPTIONS *, lowercase method, exact method capacity.
    {
        TestStream s;
        s.ensure_open();
        s.feed("GET / HTTP/1.0\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Ok);
        CHECK(parsed.method == Method::Get);
        CHECK(parsed.version == Version::Http10);
        CHECK(parsed.headers.empty());
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("OPTIONS * HTTP/1.1\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Ok);
        CHECK(parsed.method == Method::Options);
        CHECK(parsed.target.view() == "*");
        CHECK(parsed.path() == "*");
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("get / HTTP/1.1\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Ok);
        CHECK(parsed.method == Method::Other);
        CHECK(parsed.method_text() == "get");
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("ABCDEFGHIJKLMNOP / HTTP/1.1\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Ok);
        CHECK(parsed.method == Method::Other);
        CHECK(parsed.method_text() == "ABCDEFGHIJKLMNOP");
    }

    // Request line errors.
    struct BadLine {
        std::string_view text;
        Status want;
    };
    const BadLine bad_lines[] = {
        {"GET  / HTTP/1.1\r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1 \r\n\r\n", Status::ParseError},
        {" GET / HTTP/1.1\r\n\r\n", Status::ParseError},
        {"GET / \r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1\n\n", Status::ParseError},
        {"GET / HTTP/1.1\rX", Status::ParseError},
        {"GET / HTTP/1.2\r\n\r\n", Status::ParseError},
        {"GET / http/1.1\r\n\r\n", Status::ParseError},
        {"GET relative HTTP/1.1\r\n\r\n", Status::ParseError},
        {"GET /a#b HTTP/1.1\r\n\r\n", Status::ParseError},
        {"GET /a\\b HTTP/1.1\r\n\r\n", Status::ParseError},
        {"ABCDEFGHIJKLMNOPQ / HTTP/1.1\r\n\r\n", Status::Full},
    };
    for (const BadLine& item : bad_lines) {
        TestStream s;
        s.ensure_open();
        s.feed(item.text);
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), item.want);
    }
    {
        TestStream s;
        s.ensure_open();
        const std::string big_line(COGITOR_HTTP_MAX_LINE + 10u, 'A');
        s.feed(big_line);
        s.feed("\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        const std::string max_target = "/" + std::string(COGITOR_HTTP_MAX_TARGET - 1u, 'a');
        s.feed("GET " + max_target + " HTTP/1.1\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Ok);
        CHECK_EQ_INT(parsed.target.size(), COGITOR_HTTP_MAX_TARGET);
    }
    {
        TestStream s;
        s.ensure_open();
        const std::string over_target = "/" + std::string(COGITOR_HTTP_MAX_TARGET, 'a');
        s.feed("GET " + over_target + " HTTP/1.1\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Full);
    }

    // Header syntax errors.
    const BadLine bad_headers[] = {
        {"GET / HTTP/1.1\r\nBadHeader\r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1\r\nHost : x\r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1\r\n: x\r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1\r\nBad@Name: x\r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1\r\nHost: x\r\n folded\r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1\r\nHost: x\r\n\tfolded\r\n\r\n", Status::ParseError},
        {"GET / HTTP/1.1\r\nHost: x\n\n", Status::ParseError},
    };
    for (const BadLine& item : bad_headers) {
        TestStream s;
        s.ensure_open();
        s.feed(item.text);
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), item.want);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("GET / HTTP/1.1\r\nX: a");
        s.feed(std::string_view("\x01", 1));
        s.feed("\r\n\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::ParseError);
    }
    {
        TestStream s;
        s.ensure_open();
        std::string text = "GET / HTTP/1.1\r\nHost: x\r\n";
        for (size_t i = 0; i < Headers::max_headers; ++i) {
            text += "X: y\r\n";
        }
        text += "\r\n";
        s.feed(text);
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        std::string text = "GET / HTTP/1.1\r\nHost: x\r\n";
        const std::string val(90, 'v');
        for (size_t i = 0; i < Headers::max_headers - 1u; ++i) {
            text += "X: " + val + "\r\n";
        }
        text += "\r\n";
        s.feed(text);
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        std::string text = "GET / HTTP/1.1\r\nHost: x\r\nX: ";
        text.append(COGITOR_HTTP_MAX_LINE + 10u, 'v');
        text += "\r\n\r\n";
        s.feed(text);
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("GET / HTTP/1.1\r\nHost: x\r\n");
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Timeout);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("GET / HTTP/1.1\r\nHost: x\r\n");
        s.eof = true;
        Connection conn(s);
        Request parsed;
        CHECK_STATUS(read_request_head(conn, parsed, 100), Status::Closed);
    }

    // Response heads.
    {
        TestStream s;
        s.ensure_open();
        s.feed(
            "HTTP/1.1 200 OK\r\n"
            "Content-Length: 3\r\n"
            "X-Reply: yes\r\n"
            "\r\n"
            "abc");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Ok);
        CHECK(resp.version == Version::Http11);
        CHECK_EQ_INT(resp.status, 200);
        CHECK(resp.reason.view() == "OK");
        std::string_view v;
        CHECK(resp.headers.get("x-reply", v) && v == "yes");
        uint8_t body[3] = {};
        CHECK_STATUS(conn.read_exact(std::span<uint8_t>(body, sizeof(body)), 100),
                     Status::Ok);
        CHECK(std::string_view(reinterpret_cast<const char*>(body), 3) == "abc");
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.0 404 Not Found\r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Ok);
        CHECK(resp.version == Version::Http10);
        CHECK_EQ_INT(resp.status, 404);
        CHECK(resp.reason.view() == "Not Found");
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.1 204\r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Ok);
        CHECK_EQ_INT(resp.status, 204);
        CHECK(resp.reason.empty());
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.1 200 \r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Ok);
        CHECK_EQ_INT(resp.status, 200);
        CHECK(resp.reason.empty());
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.1 418 I'm a Teapot\r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Ok);
        CHECK_EQ_INT(resp.status, 418);
        CHECK(resp.reason.view() == "I'm a Teapot");
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.1 599 Edge\r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Ok);
        CHECK_EQ_INT(resp.status, 599);
    }
    const BadLine bad_resp[] = {
        {"HTTP/1.1 099 Low\r\n\r\n", Status::ParseError},
        {"HTTP/1.1 600 High\r\n\r\n", Status::ParseError},
        {"HTTP/1.1 20 OK\r\n\r\n", Status::ParseError},
        {"HTTP/1.1 2000 OK\r\n\r\n", Status::ParseError},
        {"HTTP/1.1 2x0 OK\r\n\r\n", Status::ParseError},
        {"HTTP/1.1  200 OK\r\n\r\n", Status::ParseError},
        {"HTTP/2.0 200 OK\r\n\r\n", Status::ParseError},
        {"ICMP 200 OK\r\n\r\n", Status::ParseError},
        {"HTTP/1.1 200 OK\n\n", Status::ParseError},
        {"HTTP/1.1 200 OK\r\nBad Header\r\n\r\n", Status::ParseError},
    };
    for (const BadLine& item : bad_resp) {
        TestStream s;
        s.ensure_open();
        s.feed(item.text);
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), item.want);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.1 200 " + std::string(COGITOR_HTTP_MAX_REASON, 'r') + "\r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Ok);
        CHECK_EQ_INT(resp.reason.size(), COGITOR_HTTP_MAX_REASON);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.1 200 " + std::string(COGITOR_HTTP_MAX_REASON + 1u, 'r') +
               "\r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("HTTP/1.1 200 ");
        s.feed(std::string_view("\x01", 1));
        s.feed("Bad\r\n\r\n");
        Connection conn(s);
        Response resp;
        CHECK_STATUS(read_response_head(conn, resp, 100), Status::ParseError);
    }

    // Writers.
    {
        TestStream s;
        s.ensure_open();
        Connection conn(s);
        Request out;
        CHECK_STATUS(out.set_method("PROPFIND"), Status::Ok);
        CHECK_STATUS(out.set_target("/dav/file"), Status::Ok);
        out.headers.add("Host", "example.com");
        out.headers.add("Depth", "1");
        CHECK_STATUS(write_request_head(conn, out), Status::Ok);
        CHECK(s.tx == "PROPFIND /dav/file HTTP/1.1\r\nHost: example.com\r\nDepth: 1\r\n\r\n");
    }
    {
        TestStream s;
        s.ensure_open();
        Connection conn(s);
        Response out;
        out.version = Version::Http10;
        out.status = 201;
        out.reason.assign("Created");
        out.headers.add("X-A", "b");
        CHECK_STATUS(write_response_head(conn, out), Status::Ok);
        CHECK(s.tx == "HTTP/1.0 201 Created\r\nX-A: b\r\n\r\n");
    }
    {
        TestStream s;
        s.ensure_open();
        Connection conn(s);
        Request out;
        out.target.assign("relative");
        CHECK_STATUS(write_request_head(conn, out), Status::InvalidArg);
        CHECK(s.tx.empty());
        Response resp;
        resp.status = 99;
        CHECK_STATUS(write_response_head(conn, resp), Status::InvalidArg);
        resp.status = 600;
        CHECK_STATUS(write_response_head(conn, resp), Status::InvalidArg);
        resp.status = 200;
        resp.reason.assign("bad\nreason");
        CHECK_STATUS(write_response_head(conn, resp), Status::InvalidArg);
        CHECK(s.tx.empty());
    }

    // Framing parser.
    {
        BodyFraming f;
        Headers h;
        CHECK_STATUS(parse_body_framing(h, f), Status::Ok);
        CHECK(f.kind == BodyKind::None);
        CHECK_EQ_INT(f.length, 0);
        h.add("Content-Length", "007");
        CHECK_STATUS(parse_body_framing(h, f), Status::Ok);
        CHECK(f.kind == BodyKind::ContentLength);
        CHECK_EQ_INT(f.length, 7);
    }
    {
        BodyFraming f;
        Headers h;
        h.add("Content-Length", "0");
        CHECK_STATUS(parse_body_framing(h, f), Status::Ok);
        CHECK(f.kind == BodyKind::ContentLength);
        CHECK_EQ_INT(f.length, 0);
        h.add("content-length", "1");
        CHECK_STATUS(parse_body_framing(h, f), Status::ParseError);
    }
    {
        const char* bad_values[] = {"", "-1", "+1", "1 2", "12x", "1,2", "0x10"};
        for (const char* val : bad_values) {
            Headers h;
            h.add("Content-Length", val);
            BodyFraming f;
            CHECK_STATUS(parse_body_framing(h, f), Status::ParseError);
        }
        Headers huge;
        huge.add("Content-Length", "18446744073709551616");
        BodyFraming f;
        CHECK_STATUS(parse_body_framing(huge, f), Status::ParseError);
        Headers max;
        max.add("Content-Length", "18446744073709551615");
        CHECK_STATUS(parse_body_framing(max, f), Status::Ok);
        CHECK(f.length == 18446744073709551615ull);
    }
    {
        BodyFraming f;
        Headers h;
        h.add("Transfer-Encoding", "Chunked");
        CHECK_STATUS(parse_body_framing(h, f), Status::Ok);
        CHECK(f.kind == BodyKind::Chunked);
    }
    {
        BodyFraming f;
        Headers h;
        h.add("Transfer-Encoding", "gzip");
        CHECK_STATUS(parse_body_framing(h, f), Status::Unsupported);
        Headers empty;
        empty.add("Transfer-Encoding", "");
        CHECK_STATUS(parse_body_framing(empty, f), Status::ParseError);
        Headers both;
        both.add("Transfer-Encoding", "chunked");
        both.add("Content-Length", "5");
        CHECK_STATUS(parse_body_framing(both, f), Status::ParseError);
        Headers dup;
        dup.add("Transfer-Encoding", "chunked");
        dup.add("Transfer-Encoding", "chunked");
        CHECK_STATUS(parse_body_framing(dup, f), Status::ParseError);
    }

    // Connection token parsing.
    {
        Headers h;
        h.add("Connection", "keep-alive,  Upgrade");
        h.add("connection", "close");
        CHECK(connection_has_token(h, "keep-alive"));
        CHECK(connection_has_token(h, "upgrade"));
        CHECK(connection_has_token(h, "CLOSE"));
        CHECK(!connection_has_token(h, "closed"));
        CHECK(!connection_has_token(h, ""));
        Headers none;
        CHECK(!connection_has_token(none, "close"));
    }

    // Basic helper tables.
    CHECK(std::string_view(method_name(Method::Get)) == "GET");
    CHECK(std::string_view(method_name(Method::Other)).empty());
    CHECK(std::string_view(version_name(Version::Http10)) == "HTTP/1.0");
    CHECK(std::string_view(version_name(Version::Http11)) == "HTTP/1.1");
    CHECK(std::string_view(reason_phrase(200)) == "OK");
    CHECK(std::string_view(reason_phrase(404)) == "Not Found");
    CHECK(std::string_view(reason_phrase(431)) == "Request Header Fields Too Large");
    CHECK(std::string_view(reason_phrase(299)).empty());
    CHECK(is_bodyless_status(100));
    CHECK(is_bodyless_status(204));
    CHECK(is_bodyless_status(304));
    CHECK(!is_bodyless_status(200));
    CHECK(!is_bodyless_status(404));

    // Connection-level behavior.
    {
        TestStream closed_stream;
        Connection conn(closed_stream);
        uint8_t b = 1;
        CHECK_STATUS(conn.write(std::span<const uint8_t>(&b, 1)), Status::Closed);
        CHECK_STATUS(conn.write_text(""), Status::Ok);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("line\r\nnext");
        Connection conn(s);
        char line[16] = {};
        size_t len = 0;
        CHECK_STATUS(conn.read_line(line, len, 100), Status::Ok);
        CHECK(std::string_view(line, len) == "line");
        CHECK_EQ_INT(conn.bytes_consumed(), 6);
        CHECK(conn.has_buffered());
        char rest[8] = {};
        size_t rlen = 0;
        CHECK_STATUS(conn.read_line(rest, rlen, 100), Status::Timeout);
        CHECK_EQ_INT(rlen, 4);
        CHECK(std::string_view(rest, rlen) == "next");
    }
}

void test_body_reader()
{
    // Content-Length streaming.
    {
        TestStream s;
        s.ensure_open();
        s.feed("hello");
        Connection conn(s);
        Headers h;
        h.add("Content-Length", "5");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        CHECK(body.kind() == BodyKind::ContentLength);
        CHECK_EQ_INT(body.content_length(), 5);
        CHECK(!body.complete());
        CHECK_STATUS(body.failure(), Status::Ok);

        uint8_t buf[8] = {};
        CHECK_STATUS(body.read(std::span<uint8_t>()).status(), Status::InvalidArg);
        Result<size_t> r = body.read(std::span<uint8_t>(buf, 2));
        CHECK(r.ok() && r.value() == 2);
        CHECK(std::string_view(reinterpret_cast<const char*>(buf), 2) == "he");
        r = body.read(std::span<uint8_t>(buf, 2));
        CHECK(r.ok() && r.value() == 2);
        CHECK(std::string_view(reinterpret_cast<const char*>(buf), 2) == "ll");
        r = body.read(std::span<uint8_t>(buf, 8));
        CHECK(r.ok() && r.value() == 1);
        CHECK(buf[0] == 'o');
        CHECK(body.complete());
        r = body.read(std::span<uint8_t>(buf, 8));
        CHECK(r.ok() && r.value() == 0);
        CHECK_STATUS(body.drain(), Status::Ok);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("hello");
        Connection conn(s);
        Headers h;
        h.add("Content-Length", "5");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, false, false, 2), Status::Ok);
        CHECK(body.complete());
        CHECK(body.kind() == BodyKind::ContentLength);
        CHECK_EQ_INT(body.content_length(), 5);
        uint8_t buf[8] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 8));
        CHECK(r.ok() && r.value() == 0);
        CHECK_EQ_INT(s.rx_left(), 5);
    }
    {
        TestStream s;
        s.ensure_open();
        Connection conn(s);
        Headers h;
        h.add("Content-Length", "6");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 5), Status::Full);
        CHECK_STATUS(body.failure(), Status::Full);
        uint8_t buf[4] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 4));
        CHECK_STATUS(r.status(), Status::Full);
        CHECK_STATUS(body.drain(), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        Connection conn(s);
        Headers h;
        h.add("Content-Length", "5");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 5), Status::Ok);
        CHECK(!body.complete());
    }
    {
        TestStream s;
        s.ensure_open();
        Connection conn(s);
        Headers h;
        h.add("Content-Length", "abc");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::ParseError);
        CHECK_STATUS(body.failure(), Status::ParseError);
        Headers dup;
        dup.add("Content-Length", "1");
        dup.add("Content-Length", "1");
        BodyReader body2(conn, 100);
        CHECK_STATUS(body2.init(dup, true, false, 0), Status::ParseError);
        Headers both;
        both.add("Content-Length", "1");
        both.add("Transfer-Encoding", "chunked");
        BodyReader body3(conn, 100);
        CHECK_STATUS(body3.init(both, true, false, 0), Status::ParseError);
        Headers unknown;
        unknown.add("Transfer-Encoding", "gzip");
        BodyReader body4(conn, 100);
        CHECK_STATUS(body4.init(unknown, true, false, 0), Status::Unsupported);
        CHECK_STATUS(body4.failure(), Status::Unsupported);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("ab");
        Connection conn(s);
        Headers h;
        h.add("Content-Length", "5");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        uint8_t buf[5] = {};
        Result<size_t> r = body.read(std::span<uint8_t>(buf, 5));
        CHECK(r.ok() && r.value() == 2);
        r = body.read(std::span<uint8_t>(buf, 5));
        CHECK_STATUS(r.status(), Status::Timeout);
        CHECK_STATUS(body.failure(), Status::Timeout);
        s.feed("cde");
        r = body.read(std::span<uint8_t>(buf, 5));
        CHECK_STATUS(r.status(), Status::Timeout);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("ab");
        s.eof = true;
        Connection conn(s);
        Headers h;
        h.add("Content-Length", "5");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        uint8_t buf[5] = {};
        Result<size_t> r = body.read(std::span<uint8_t>(buf, 5));
        CHECK(r.ok() && r.value() == 2);
        r = body.read(std::span<uint8_t>(buf, 5));
        CHECK_STATUS(r.status(), Status::Closed);
        CHECK_STATUS(body.failure(), Status::Closed);
    }

    // Chunked streaming with extensions, trailers and leftover bytes.
    {
        TestStream s;
        s.ensure_open();
        s.feed(
            "5\r\nhello\r\n"
            "A;foo=bar\r\n0123456789\r\n"
            "0\r\nX-Trailer: yes\r\n\r\n"
            "NEXT");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        CHECK(body.kind() == BodyKind::Chunked);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 3), Status::Ok);
        CHECK(out == "hello0123456789");
        CHECK(body.complete());
        CHECK_STATUS(body.failure(), Status::Ok);
        char rest[4] = {};
        CHECK_STATUS(conn.read_exact(std::span<uint8_t>(
                         reinterpret_cast<uint8_t*>(rest), sizeof(rest)), 100),
                     Status::Ok);
        CHECK(std::string_view(rest, 4) == "NEXT");
    }
    {
        TestStream s;
        s.ensure_open();
        s.max_read = 1;
        s.feed("3\r\nabc\r\n0\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 2), Status::Ok);
        CHECK(out == "abc");
        CHECK(body.complete());
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("5\r\nhello\r\n0\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, false, false, 0), Status::Ok);
        CHECK(body.complete());
        CHECK(body.kind() == BodyKind::Chunked);
        uint8_t buf[4] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 4));
        CHECK(r.ok() && r.value() == 0);
        CHECK_EQ_INT(s.rx_left(), 15);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("3\r\nabc\r\n3\r\ndef\r\n0\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 5), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 8), Status::Full);
        CHECK(out == "abc");
        CHECK_STATUS(body.failure(), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("3\r\nabc\r\n0\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 3), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 8), Status::Ok);
        CHECK(out == "abc");
        CHECK(body.complete());
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("5\r\nhello\r\n0\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 4), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 4), Status::Full);
        CHECK(out.empty());
        CHECK_STATUS(body.failure(), Status::Full);
    }
    const char* bad_chunks[] = {
        "Z\r\n",
        "\r\n",
        "5x\r\n",
        "5 \r\n",
        "fffffffffffffffff\r\n",
        "5;x",
    };
    for (const char* chunk : bad_chunks) {
        TestStream s;
        s.ensure_open();
        s.feed(chunk);
        if (std::string_view(chunk) == "5;x") {
            s.feed(std::string_view("\x01", 1));
            s.feed("\r\n");
        }
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        uint8_t buf[8] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 8));
        CHECK_STATUS(r.status(), Status::ParseError);
        CHECK_STATUS(body.failure(), Status::ParseError);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("5\r\nhelloXX");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 8), Status::ParseError);
        CHECK(out == "hello");
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("5\r\nhello\r\n");
        s.eof = true;
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 8), Status::Closed);
        CHECK(out == "hello");
    }
    {
        TestStream s;
        s.ensure_open();
        std::string text = "0\r\n";
        for (size_t i = 0; i < Headers::max_headers + 1u; ++i) {
            text += "T: x\r\n";
        }
        text += "\r\n";
        s.feed(text);
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        uint8_t buf[8] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 8));
        CHECK_STATUS(r.status(), Status::Full);
        CHECK_STATUS(body.failure(), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("0\r\n Bad: x\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        uint8_t buf[8] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 8));
        CHECK_STATUS(r.status(), Status::ParseError);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("0\r\nX: " + std::string(COGITOR_HTTP_MAX_LINE, 't') + "\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        uint8_t buf[8] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 8));
        CHECK_STATUS(r.status(), Status::Full);
        CHECK_STATUS(body.failure(), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("5\r\nhello\r\n0\r\n\r\n");
        Connection conn(s);
        Headers h;
        h.add("Transfer-Encoding", "chunked");
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        uint8_t buf[3] = {};
        Result<size_t> r = body.read(std::span<uint8_t>(buf, 3));
        CHECK(r.ok() && r.value() == 3);
        CHECK_STATUS(body.drain(), Status::Ok);
        CHECK(body.complete());
    }

    // Close-delimited bodies.
    {
        TestStream s;
        s.ensure_open();
        s.feed("abc");
        s.eof = true;
        Connection conn(s);
        Headers h;
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, true, 0), Status::Ok);
        CHECK(body.kind() == BodyKind::CloseDelimited);
        CHECK(!body.complete());
        uint8_t buf[8] = {};
        Result<size_t> r = body.read(std::span<uint8_t>(buf, 2));
        CHECK(r.ok() && r.value() == 2);
        CHECK(std::string_view(reinterpret_cast<const char*>(buf), 2) == "ab");
        r = body.read(std::span<uint8_t>(buf, 8));
        CHECK(r.ok() && r.value() == 1);
        CHECK(buf[0] == 'c');
        r = body.read(std::span<uint8_t>(buf, 8));
        CHECK(r.ok() && r.value() == 0);
        CHECK(body.complete());
        CHECK_STATUS(body.failure(), Status::Ok);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("abc");
        Connection conn(s);
        Headers h;
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, true, 0), Status::Ok);
        uint8_t buf[8] = {};
        Result<size_t> r = body.read(std::span<uint8_t>(buf, 8));
        CHECK(r.ok() && r.value() == 3);
        r = body.read(std::span<uint8_t>(buf, 8));
        CHECK_STATUS(r.status(), Status::Timeout);
        CHECK_STATUS(body.failure(), Status::Timeout);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("abc");
        s.eof = true;
        Connection conn(s);
        Headers h;
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, true, 3), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 8), Status::Ok);
        CHECK(out == "abc");
        CHECK(body.complete());
        CHECK_STATUS(body.failure(), Status::Ok);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("abc");
        s.eof = true;
        Connection conn(s);
        Headers h;
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, true, 2), Status::Ok);
        std::string out;
        CHECK_STATUS(read_all_body(body, out, 8), Status::Full);
        CHECK(out == "ab");
        CHECK_STATUS(body.failure(), Status::Full);
    }
    {
        TestStream s;
        s.ensure_open();
        s.feed("abc");
        Connection conn(s);
        Headers h;
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, false, true, 0), Status::Ok);
        CHECK(body.kind() == BodyKind::None);
        CHECK(body.complete());
        uint8_t buf[4] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 4));
        CHECK(r.ok() && r.value() == 0);
    }
    {
        TestStream s;
        s.ensure_open();
        Connection conn(s);
        Headers h;
        BodyReader body(conn, 100);
        CHECK_STATUS(body.init(h, true, false, 0), Status::Ok);
        CHECK(body.kind() == BodyKind::None);
        CHECK(body.complete());
        uint8_t buf[4] = {};
        const Result<size_t> r = body.read(std::span<uint8_t>(buf, 4));
        CHECK(r.ok() && r.value() == 0);
    }
}

void feed_ok_empty(TestStream& s)
{
    s.feed("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
}

void test_client_basic()
{
    TestStream s;
    Client client(s);
    s.feed("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nX-A: b\r\n\r\nhello");
    Request req = make_request(Method::Get, "/path?q=1");
    Response resp;
    SinkCollector sink;
    CHECK_STATUS(client.request("example.com", 8080, req, resp, sink.sink()),
                 Status::Ok);
    CHECK(resp.version == Version::Http11);
    CHECK_EQ_INT(resp.status, 200);
    CHECK(resp.reason.view() == "OK");
    std::string_view v;
    CHECK(resp.headers.get("x-a", v) && v == "b");
    CHECK(sink.data == "hello");
    CHECK_EQ_INT(sink.calls, 1);
    CHECK_EQ_INT(s.open_count, 1);
    CHECK(s.opened_host == "example.com");
    CHECK_EQ_INT(s.opened_port, 8080);
    CHECK(s.is_open());
    CHECK(client.reusable());
    CHECK(s.tx == "GET /path?q=1 HTTP/1.1\r\nHost: example.com\r\n\r\n");

    // The serialized request parses back cleanly.
    {
        TestStream ps;
        ps.ensure_open();
        ps.feed(s.tx);
        Connection pc(ps);
        Request parsed;
        CHECK_STATUS(read_request_head(pc, parsed, 100), Status::Ok);
        CHECK(parsed.method == Method::Get);
        CHECK(parsed.target.view() == "/path?q=1");
        CHECK(parsed.headers.get("host", v) && v == "example.com");
    }

    const size_t tx_before = s.tx.size();
    s.feed("HTTP/1.1 204 No Content\r\n\r\n");
    Request req2 = make_request(Method::Get, "/two");
    Response resp2;
    SinkCollector sink2;
    CHECK_STATUS(client.request("example.com", 8080, req2, resp2, sink2.sink()),
                 Status::Ok);
    CHECK_EQ_INT(resp2.status, 204);
    CHECK_EQ_INT(sink2.calls, 0);
    CHECK_EQ_INT(s.open_count, 1);
    CHECK(client.reusable());
    CHECK(s.is_open());
    CHECK(s.tx.size() > tx_before);
    const std::string_view second_tx(s.tx.data() + tx_before, s.tx.size() - tx_before);
    CHECK(second_tx == "GET /two HTTP/1.1\r\nHost: example.com\r\n\r\n");

    s.feed("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
    Request req3 = make_request(Method::Get, "/three");
    Response resp3;
    CHECK_STATUS(client.request("example.com", 8080, req3, resp3), Status::Ok);
    CHECK(!client.reusable());
    CHECK(!s.is_open());
    CHECK_EQ_INT(s.close_count, 1);

    // close() on an already closed connection is harmless.
    client.close();
    CHECK_EQ_INT(s.close_count, 1);
    CHECK(!client.reusable());

    // Validation failures keep a reusable connection untouched.
    TestStream vs;
    Client vc(vs);
    feed_ok_empty(vs);
    Request vr = make_request(Method::Get, "/");
    Response vresp;
    CHECK_STATUS(vc.request("h", 80, vr, vresp), Status::Ok);
    CHECK(vc.reusable());
    CHECK_STATUS(vc.request("", 80, vr, vresp), Status::InvalidArg);
    CHECK(vs.is_open());
    CHECK(vc.reusable());
    feed_ok_empty(vs);
    CHECK_STATUS(vc.request("h", 80, vr, vresp), Status::Ok);
    CHECK_EQ_INT(vs.open_count, 1);

    // Input validation before any connection attempt.
    TestStream bad;
    Client bc(bad);
    Response r;
    Request okreq = make_request(Method::Get, "/");
    CHECK_STATUS(bc.request("", 80, okreq, r), Status::InvalidArg);
    CHECK_STATUS(bc.request("h", 0, okreq, r), Status::InvalidArg);
    const std::string long_host(COGITOR_HTTP_HOST_MAX + 1u, 'h');
    CHECK_STATUS(bc.request(long_host, 80, okreq, r), Status::Full);
    Request bad_target = okreq;
    bad_target.target.assign("relative");
    CHECK_STATUS(bc.request("h", 80, bad_target, r), Status::InvalidArg);
    Request bad_method = okreq;
    bad_method.method = Method::Other;
    bad_method.custom_method.clear();
    CHECK_STATUS(bc.request("h", 80, bad_method, r), Status::InvalidArg);
    bad_method.custom_method.assign("bad method");
    CHECK_STATUS(bc.request("h", 80, bad_method, r), Status::InvalidArg);
    Request no_host = make_request(Method::Get, "/", "");
    CHECK_STATUS(bc.request("h", 80, no_host, r), Status::InvalidArg);
    Request dup_host = okreq;
    dup_host.headers.add("host", "two");
    CHECK_STATUS(bc.request("h", 80, dup_host, r), Status::InvalidArg);
    Request empty_host = make_request(Method::Get, "/", "");
    empty_host.headers.add("Host", "");
    CHECK_STATUS(bc.request("h", 80, empty_host, r), Status::InvalidArg);
    Request cl_req = okreq;
    cl_req.headers.add("Content-Length", "0");
    CHECK_STATUS(bc.request("h", 80, cl_req, r), Status::InvalidArg);
    Request lower_cl = okreq;
    lower_cl.headers.add("content-length", "1");
    CHECK_STATUS(bc.request("h", 80, lower_cl, r), Status::InvalidArg);
    Request te_req = okreq;
    te_req.headers.add("Transfer-Encoding", "chunked");
    CHECK_STATUS(bc.request("h", 80, te_req, r), Status::InvalidArg);
    CHECK_EQ_INT(bad.open_count, 0);
    CHECK_EQ_INT(bad.close_count, 0);
    CHECK(bad.tx.empty());

    // HTTP/1.0 without Host is allowed; synthetic keep-alive header is added.
    {
        TestStream hs;
        Client hc(hs);
        hs.feed("HTTP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n");
        Request hr = make_request(Method::Get, "/", "");
        hr.version = Version::Http10;
        Response hresp;
        CHECK_STATUS(hc.request("legacy", 80, hr, hresp), Status::Ok);
        CHECK(hs.tx == "GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n");
        CHECK(!hc.reusable());
        CHECK(!hs.is_open());
    }

    // Different host or port closes the previous connection and reopens.
    {
        TestStream rs;
        Client rc(rs);
        feed_ok_empty(rs);
        Request ra = make_request(Method::Get, "/a", "a.test");
        Response rr;
        CHECK_STATUS(rc.request("a.test", 80, ra, rr), Status::Ok);
        CHECK(rc.reusable());
        feed_ok_empty(rs);
        Request rb = make_request(Method::Get, "/b", "b.test");
        CHECK_STATUS(rc.request("b.test", 81, rb, rr), Status::Ok);
        CHECK_EQ_INT(rs.open_count, 2);
        CHECK_EQ_INT(rs.close_count, 1);
        CHECK(rs.opened_host == "b.test");
        CHECK_EQ_INT(rs.opened_port, 81);
        CHECK(rc.reusable());
        feed_ok_empty(rs);
        Request rbp = make_request(Method::Get, "/b", "b.test");
        CHECK_STATUS(rc.request("b.test", 82, rbp, rr), Status::Ok);
        CHECK_EQ_INT(rs.open_count, 3);
        CHECK_EQ_INT(rs.close_count, 2);
        CHECK_EQ_INT(rs.opened_port, 82);
        rs.close();
        feed_ok_empty(rs);
        CHECK_STATUS(rc.request("b.test", 82, rbp, rr), Status::Ok);
        CHECK_EQ_INT(rs.open_count, 4);
        CHECK(rc.reusable());
    }

    // Explicit close().
    {
        TestStream cs;
        Client cc(cs);
        feed_ok_empty(cs);
        Request cr = make_request(Method::Get, "/");
        Response cresp;
        CHECK_STATUS(cc.request("example.com", 80, cr, cresp), Status::Ok);
        CHECK(cc.reusable());
        cc.close();
        CHECK(!cc.reusable());
        CHECK(!cs.is_open());
        feed_ok_empty(cs);
        CHECK_STATUS(cc.request("example.com", 80, cr, cresp), Status::Ok);
        CHECK_EQ_INT(cs.open_count, 2);
        CHECK(cc.reusable());
    }

    // Open failure and recovery.
    {
        TestStream os;
        Client oc(os);
        os.open_status = Status::Timeout;
        Request orq = make_request(Method::Get, "/");
        Response oresp;
        CHECK_STATUS(oc.request("h", 80, orq, oresp), Status::Timeout);
        CHECK_EQ_INT(os.open_count, 1);
        CHECK_EQ_INT(os.close_count, 0);
        CHECK(os.tx.empty());
        CHECK(!oc.reusable());
        os.open_status = Status::Ok;
        os.feed("HTTP/1.1 204 No Content\r\n\r\n");
        CHECK_STATUS(oc.request("h", 80, orq, oresp), Status::Ok);
        CHECK_EQ_INT(os.open_count, 2);
        CHECK_EQ_INT(oresp.status, 204);
        CHECK(oc.reusable());
    }
}

void test_client_request_framing()
{
    TestStream s;
    Client client(s);
    Response resp;

    // Auto Content-Length for body methods even with empty body.
    feed_ok_empty(s);
    CHECK_STATUS(client.request("example.com", 80, make_request(Method::Post, "/p"), resp),
                 Status::Ok);
    CHECK(s.tx == "POST /p HTTP/1.1\r\nHost: example.com\r\nContent-Length: 0\r\n\r\n");

    s.clear_tx();
    feed_ok_empty(s);
    CHECK_STATUS(client.request("example.com", 80, make_request(Method::Put, "/p"), resp),
                 Status::Ok);
    CHECK(s.tx == "PUT /p HTTP/1.1\r\nHost: example.com\r\nContent-Length: 0\r\n\r\n");

    s.clear_tx();
    feed_ok_empty(s);
    CHECK_STATUS(client.request("example.com", 80, make_request(Method::Patch, "/p"), resp),
                 Status::Ok);
    CHECK(s.tx == "PATCH /p HTTP/1.1\r\nHost: example.com\r\nContent-Length: 0\r\n\r\n");

    s.clear_tx();
    feed_ok_empty(s);
    CHECK_STATUS(
        client.request("example.com", 80, make_request(Method::Delete, "/p"), resp),
        Status::Ok);
    CHECK(s.tx == "DELETE /p HTTP/1.1\r\nHost: example.com\r\n\r\n");

    s.clear_tx();
    feed_ok_empty(s);
    Request with_body = make_request(Method::Get, "/g");
    with_body.body = bytes_of("abc");
    CHECK_STATUS(client.request("example.com", 80, with_body, resp), Status::Ok);
    CHECK(s.tx ==
          "GET /g HTTP/1.1\r\nHost: example.com\r\nContent-Length: 3\r\n\r\nabc");

    s.clear_tx();
    feed_ok_empty(s);
    Request custom_body = make_request(Method::Get, "/p");
    custom_body.method = Method::Other;
    custom_body.custom_method.assign("PROPFIND");
    custom_body.body = bytes_of("x");
    CHECK_STATUS(client.request("example.com", 80, custom_body, resp), Status::Ok);
    CHECK(s.tx ==
          "PROPFIND /p HTTP/1.1\r\nHost: example.com\r\nContent-Length: 1\r\n\r\nx");

    s.clear_tx();
    feed_ok_empty(s);
    Request custom_empty = make_request(Method::Get, "/p");
    custom_empty.method = Method::Other;
    custom_empty.custom_method.assign("PROPFIND");
    CHECK_STATUS(client.request("example.com", 80, custom_empty, resp), Status::Ok);
    CHECK(s.tx == "PROPFIND /p HTTP/1.1\r\nHost: example.com\r\n\r\n");
    CHECK(client.reusable());
    CHECK_EQ_INT(s.open_count, 1);

    // keep_alive=false adds Connection: close and does not reuse.
    {
        TestStream ks;
        ClientOptions opts;
        opts.keep_alive = false;
        Client kc(ks, opts);
        ks.feed("HTTP/1.1 200 OK\r\nConnection: keep-alive\r\nContent-Length: 0\r\n\r\n");
        Response kr;
        CHECK_STATUS(kc.request("example.com", 80, make_request(Method::Get, "/"), kr),
                     Status::Ok);
        CHECK(ks.tx == "GET / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n");
        CHECK(!kc.reusable());
        CHECK(!ks.is_open());
    }
    {
        TestStream ks;
        ClientOptions opts;
        opts.keep_alive = false;
        Client kc(ks, opts);
        ks.feed("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        Request r = make_request(Method::Post, "/p");
        r.headers.add("X-A", "1");
        Response kr;
        CHECK_STATUS(kc.request("example.com", 80, r, kr), Status::Ok);
        CHECK(ks.tx ==
              "POST /p HTTP/1.1\r\nHost: example.com\r\nX-A: 1\r\nConnection: close\r\n"
              "Content-Length: 0\r\n\r\n");
        CHECK(!kc.reusable());
        CHECK(!ks.is_open());
    }
    {
        TestStream ks;
        ClientOptions opts;
        opts.keep_alive = false;
        Client kc(ks, opts);
        ks.feed("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        Request r = make_request(Method::Get, "/");
        r.headers.add("Connection", "keep-alive");
        Response kr;
        CHECK_STATUS(kc.request("example.com", 80, r, kr), Status::Ok);
        CHECK_EQ_INT(count_occurences(ks.tx, "Connection:"), 1);
        CHECK(contains(ks.tx, "Connection: keep-alive\r\n"));
        CHECK(!kc.reusable());
    }

    // User Connection: close prevents reuse without duplicating the header.
    {
        TestStream us;
        Client uc(us);
        feed_ok_empty(us);
        Request r = make_request(Method::Get, "/");
        r.headers.add("Connection", "close");
        Response ur;
        CHECK_STATUS(uc.request("example.com", 80, r, ur), Status::Ok);
        CHECK(us.tx == "GET / HTTP/1.1\r\nHost: example.com\r\nConnection: close\r\n\r\n");
        CHECK(!uc.reusable());
        CHECK(!us.is_open());
    }

    // HTTP/1.0 keep-alive negotiation.
    {
        TestStream hs;
        Client hc(hs);
        hs.feed("HTTP/1.0 200 OK\r\nConnection: keep-alive\r\nContent-Length: 0\r\n\r\n");
        Request hr = make_request(Method::Get, "/", "");
        hr.version = Version::Http10;
        Response hresp;
        CHECK_STATUS(hc.request("example.com", 80, hr, hresp), Status::Ok);
        CHECK(hs.tx == "GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n");
        CHECK(hc.reusable());
        hs.clear_tx();
        hs.feed("HTTP/1.0 200 OK\r\nConnection: keep-alive\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(hc.request("example.com", 80, hr, hresp), Status::Ok);
        CHECK_EQ_INT(hs.open_count, 1);
        CHECK(hc.reusable());
    }
    {
        TestStream hs;
        Client hc(hs);
        hs.feed("HTTP/1.0 200 OK\r\nContent-Length: 0\r\n\r\n");
        Request hr = make_request(Method::Get, "/", "");
        hr.version = Version::Http10;
        Response hresp;
        CHECK_STATUS(hc.request("example.com", 80, hr, hresp), Status::Ok);
        CHECK(!hc.reusable());
        CHECK(!hs.is_open());
    }
    {
        TestStream hs;
        Client hc(hs);
        hs.feed("HTTP/1.0 204 No Content\r\nConnection: keep-alive\r\n\r\n");
        Request hr = make_request(Method::Get, "/", "");
        hr.version = Version::Http10;
        hr.headers.add("Connection", "keep-alive");
        Response hresp;
        CHECK_STATUS(hc.request("example.com", 80, hr, hresp), Status::Ok);
        CHECK_EQ_INT(count_occurences(hs.tx, "Connection:"), 1);
        CHECK(hc.reusable());
        CHECK(hs.is_open());
    }

    // No sink drains the body so keep-alive framing stays aligned.
    {
        TestStream ds;
        Client dc(ds);
        ds.feed(
            "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello"
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        Request dr = make_request(Method::Get, "/");
        Response dresp;
        CHECK_STATUS(dc.request("example.com", 80, dr, dresp), Status::Ok);
        CHECK_EQ_INT(dresp.status, 200);
        SinkCollector sink;
        CHECK_STATUS(dc.request("example.com", 80, dr, dresp, sink.sink()), Status::Ok);
        CHECK(sink.data == "ok");
        CHECK_EQ_INT(ds.open_count, 1);
        CHECK(dc.reusable());
    }
}

void test_client_responses()
{
    Response resp;

    // Chunked response and a following buffered response on keep-alive.
    {
        TestStream s;
        Client c(s);
        s.feed(
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
            "4\r\nWiki\r\n5\r\npedia\r\n0\r\n\r\n"
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        Request r = make_request(Method::Get, "/");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, r, resp, sink.sink()), Status::Ok);
        CHECK(resp.status == 200);
        std::string_view v;
        CHECK(resp.headers.get("transfer-encoding", v) && v == "chunked");
        CHECK(sink.data == "Wikipedia");
        CHECK(c.reusable());
        SinkCollector sink2;
        CHECK_STATUS(c.request("example.com", 80, r, resp, sink2.sink()), Status::Ok);
        CHECK(sink2.data == "ok");
        CHECK_EQ_INT(s.open_count, 1);
        CHECK(c.reusable());
    }

    // Large body is streamed in bounded chunks.
    {
        TestStream s;
        Client c(s);
        const std::string big(300, 'a');
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 300\r\n\r\n" + big);
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Ok);
        CHECK(sink.data == big);
        CHECK(sink.calls >= 3);
        CHECK(c.reusable());
    }

    // HEAD responses have no body even with Content-Length.
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Head, "/"), resp,
                               sink.sink()),
                     Status::Ok);
        CHECK_EQ_INT(sink.calls, 0);
        std::string_view v;
        CHECK(resp.headers.get("content-length", v) && v == "10");
        CHECK(c.reusable());
        CHECK(s.is_open());
    }
    {
        TestStream s;
        ClientOptions opts;
        opts.max_body_bytes = 5;
        Client c(s, opts);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Head, "/"), resp),
                     Status::Ok);
        CHECK(c.reusable());
    }

    // Bodyless statuses ignore Content-Length.
    {
        TestStream s;
        Client c(s);
        s.feed(
            "HTTP/1.1 204 No Content\r\n\r\n"
            "HTTP/1.1 304 Not Modified\r\nContent-Length: 10\r\n\r\n");
        Request r = make_request(Method::Get, "/");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, r, resp, sink.sink()), Status::Ok);
        CHECK_EQ_INT(resp.status, 204);
        CHECK_EQ_INT(sink.calls, 0);
        CHECK(c.reusable());
        CHECK_STATUS(c.request("example.com", 80, r, resp, sink.sink()), Status::Ok);
        CHECK_EQ_INT(resp.status, 304);
        CHECK_EQ_INT(sink.calls, 0);
        CHECK(c.reusable());
    }

    // Interim responses are skipped; 101 and too many interim are errors.
    {
        TestStream s;
        Client c(s);
        s.feed(
            "HTTP/1.1 100 Continue\r\n\r\n"
            "HTTP/1.1 103 Early Hints\r\nLink: a\r\n\r\n"
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nhi");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Ok);
        CHECK_EQ_INT(resp.status, 200);
        CHECK(!resp.headers.has("link"));
        CHECK(sink.data == "hi");
        CHECK(c.reusable());
    }
    {
        TestStream s;
        Client c(s);
        std::string text;
        for (int i = 0; i < 5; ++i) {
            text += "HTTP/1.1 100 Continue\r\n\r\n";
        }
        text += "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
        s.feed(text);
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::ParseError);
        CHECK(!c.reusable());
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::Unsupported);
        CHECK(!c.reusable());
        CHECK(!s.is_open());
    }

    // Close-delimited response and body limit behavior.
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\n\r\nabc");
        s.eof = true;
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Ok);
        CHECK(sink.data == "abc");
        CHECK(!c.reusable());
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        ClientOptions opts;
        opts.max_body_bytes = 3;
        Client c(s, opts);
        s.feed("HTTP/1.1 200 OK\r\n\r\nabc");
        s.eof = true;
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Ok);
        CHECK(sink.data == "abc");
        CHECK(!c.reusable());
    }
    {
        TestStream s;
        ClientOptions opts;
        opts.max_body_bytes = 2;
        Client c(s, opts);
        s.feed("HTTP/1.1 200 OK\r\n\r\nabc");
        s.eof = true;
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Full);
        CHECK(sink.data == "ab");
        CHECK(!c.reusable());
    }
    {
        TestStream s;
        ClientOptions opts;
        opts.max_body_bytes = 3;
        Client c(s, opts);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nabcd");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Full);
        CHECK_EQ_INT(sink.calls, 0);
        CHECK(!c.reusable());
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        ClientOptions opts;
        opts.max_body_bytes = 3;
        Client c(s, opts);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Ok);
        CHECK(sink.data == "abc");
        CHECK(c.reusable());
    }

    // Framing errors close the connection.
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::ParseError);
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed(
            "HTTP/1.1 200 OK\r\nContent-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::ParseError);
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::Unsupported);
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nZ\r\n");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::ParseError);
        CHECK_EQ_INT(sink.calls, 0);
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/2.0 200 OK\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::ParseError);
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 " + std::string(COGITOR_HTTP_MAX_REASON + 1u, 'r') +
               "\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::Full);
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nBad Header\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::ParseError);
        CHECK(!s.is_open());
    }

    // Truncated bodies.
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nab");
        s.eof = true;
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Closed);
        CHECK(sink.data == "ab");
        CHECK(!c.reusable());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nab");
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Timeout);
        CHECK(sink.data == "ab");
        CHECK(!c.reusable());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nab");
        s.eof = true;
        SinkCollector sink;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Closed);
        CHECK(sink.data == "ab");
        CHECK(!c.reusable());
    }

    // Empty reason phrase is valid.
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::Ok);
        CHECK(resp.reason.empty());
        CHECK(c.reusable());
    }

    // I/O errors and sink errors.
    {
        TestStream s;
        Client c(s);
        s.read_error = Status::IoError;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::IoError);
        CHECK(!s.tx.empty());
        CHECK(!c.reusable());
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.write_ok = false;
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::IoError);
        CHECK(s.tx.empty());
        CHECK(!c.reusable());
        CHECK(!s.is_open());
        CHECK_EQ_INT(s.close_count, 1);
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello");
        SinkCollector sink;
        sink.result = Status::Busy;
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp,
                               sink.sink()),
                     Status::Busy);
        CHECK(sink.data == "hello");
        CHECK(!c.reusable());
        CHECK(!s.is_open());
    }
    {
        TestStream s;
        Client c(s);
        s.feed("HTTP/1.1 200 OK\r\nConnection: foo, Close\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(c.request("example.com", 80, make_request(Method::Get, "/"), resp),
                     Status::Ok);
        CHECK(!c.reusable());
        CHECK(!s.is_open());
    }
}

struct Controller {
    int hello_hits = 0;
    int info_hits = 0;
    int body_hits = 0;
    std::string path;
    std::string query;
    std::string header;
    std::string body;
    Status read_status = Status::Ok;
    size_t read_value = 0;
    Status discard_status = Status::Ok;
    Status s1 = Status::Ok;
    Status s2 = Status::Ok;
    Status s3 = Status::Ok;
    Status s4 = Status::Ok;
    Status s5 = Status::Ok;
    Status s6 = Status::Ok;
    Status s7 = Status::Ok;
    Status s8 = Status::Ok;
    Status s9 = Status::Ok;
    Status s10 = Status::Ok;
    Status s11 = Status::Ok;
    Status s12 = Status::Ok;

    void hello(RequestContext& ctx)
    {
        ++hello_hits;
        (void)ctx.send_text(200, "hello");
    }

    void info(RequestContext& ctx)
    {
        ++info_hits;
        path.assign(ctx.request().path());
        query.assign(ctx.request().query());
        header.clear();
        std::string_view v;
        if (ctx.request().headers.get("x-info", v)) {
            header.assign(v);
        }
        (void)ctx.send_text(200, "info");
    }

    void echo(RequestContext& ctx)
    {
        ++body_hits;
        body.clear();
        uint8_t buf[4] = {};
        for (;;) {
            const Result<size_t> r = ctx.read_body(buf);
            if (!r.ok()) {
                return;
            }
            if (r.value() == 0u) {
                break;
            }
            body.append(reinterpret_cast<const char*>(buf), r.value());
        }
        (void)ctx.send_text(200, body);
    }

    void discard_body(RequestContext& ctx)
    {
        discard_status = ctx.discard_body();
        if (discard_status == Status::Ok) {
            (void)ctx.send_text(200, "discarded");
        }
    }

    void ignore_body(RequestContext& ctx) { (void)ctx.send_text(200, "ignored"); }

    void partial_body(RequestContext& ctx)
    {
        uint8_t b[2] = {};
        const Result<size_t> r = ctx.read_body(b);
        read_status = r.status();
        read_value = r.ok() ? r.value() : 0u;
        (void)ctx.send_text(200, "partial");
    }

    void fixed_stream(RequestContext& ctx)
    {
        Headers h;
        (void)h.add("X-Test", "yes");
        s1 = ctx.begin_fixed(200, "OK", h, 5);
        s2 = ctx.write(bytes_of(""));
        s3 = ctx.write(bytes_of("he"));
        s4 = ctx.write(bytes_of("llo"));
        s5 = ctx.finish();
    }

    void chunked_stream(RequestContext& ctx)
    {
        Headers h;
        (void)h.add("X-Stream", "1");
        s1 = ctx.begin_chunked(200, "OK", h);
        s2 = ctx.write(bytes_of("Wiki"));
        s3 = ctx.write(bytes_of(""));
        s4 = ctx.write(bytes_of("pedia"));
        s5 = ctx.finish();
    }

    void explicit_head(RequestContext& ctx) { (void)ctx.send_text(200, "head body"); }

    void status_204(RequestContext& ctx) { s1 = ctx.send_text(204, ""); }
    void status_304(RequestContext& ctx) { s1 = ctx.send_text(304, ""); }

    void send_custom(RequestContext& ctx)
    {
        Headers h;
        (void)h.add("X-Custom", "v");
        s1 = ctx.send(202, "Accepted Here", h, bytes_of("payload"));
    }

    void send_empty(RequestContext& ctx)
    {
        s1 = ctx.send(200, "OK", Headers{}, std::span<const uint8_t>{});
    }

    void custom_text(RequestContext& ctx)
    {
        s1 = ctx.send_text(200, "", "body", "text/html");
    }

    void close_route(RequestContext& ctx)
    {
        ctx.set_close();
        s1 = ctx.send_text(200, "bye");
    }

    void no_response(RequestContext&) {}

    void after_finish(RequestContext& ctx)
    {
        s1 = ctx.send_text(200, "ok");
        s2 = ctx.write(bytes_of("x"));
        s3 = ctx.finish();
        s4 = ctx.send_text(201, "no");
    }

    void bad_order(RequestContext& ctx)
    {
        s1 = ctx.write(bytes_of("x"));
        s2 = ctx.finish();
        s3 = ctx.send_text(200, "ok");
    }

    void overrun(RequestContext& ctx)
    {
        Headers empty;
        s1 = ctx.begin_fixed(200, "OK", empty, 3);
        s2 = ctx.write(bytes_of("ab"));
        s3 = ctx.write(bytes_of("cd"));
        s4 = ctx.finish();
    }

    void underrun(RequestContext& ctx)
    {
        Headers empty;
        s1 = ctx.begin_fixed(200, "OK", empty, 5);
        s2 = ctx.write(bytes_of("he"));
        s3 = ctx.finish();
    }

    void invalid_starts(RequestContext& ctx)
    {
        Headers h1;
        (void)h1.add("Content-Length", "1");
        Headers h2;
        (void)h2.add("Transfer-Encoding", "chunked");
        Headers h3;
        (void)h3.add("Connection", "close");
        Headers empty;
        s1 = ctx.send_text(100, "x");
        s2 = ctx.send_text(199, "x");
        s3 = ctx.send_text(600, "x");
        s4 = ctx.send_text(200, std::string(COGITOR_HTTP_MAX_REASON + 1u, 'r'), "x");
        s5 = ctx.send_text(200, "bad\nreason", "x");
        s6 = ctx.send_text(200, "", "x", "bad\ntype");
        s7 = ctx.send(200, "OK", h1, bytes_of("x"));
        s8 = ctx.send(200, "OK", h2, bytes_of("x"));
        s9 = ctx.send(200, "OK", h3, bytes_of("x"));
        s10 = ctx.begin_fixed(204, "No Content", empty, 5);
        s11 = ctx.begin_chunked(304, "Not Modified", empty);
        s12 = ctx.send_text(200, "after");
    }

    void write_fail(RequestContext& ctx) { s1 = ctx.send_text(200, "x"); }
};

void test_server_routing()
{
    // Route registration validation, duplicates, capacity and clearing.
    {
        Server reg;
        Controller ctrl;
        const Handler h = cogitor::bind<&Controller::hello>(&ctrl);
        CHECK_STATUS(reg.add_route(Method::Other, "/x", h), Status::InvalidArg);
        CHECK_STATUS(reg.add_route(Method::Get, "x", h), Status::InvalidArg);
        CHECK_STATUS(reg.add_route(Method::Get, "/x?y", h), Status::InvalidArg);
        CHECK_STATUS(reg.add_route(Method::Get, "/x", Handler{}), Status::InvalidArg);
        const std::string long_path(COGITOR_HTTP_MAX_TARGET + 1u, '/');
        CHECK_STATUS(reg.add_route(Method::Get, long_path, h), Status::Full);
        CHECK_EQ_INT(reg.route_count(), 0);
        for (size_t i = 0; i < COGITOR_HTTP_MAX_ROUTES; ++i) {
            const std::string p = "/r" + std::to_string(i);
            CHECK_STATUS(reg.add_route(Method::Get, p, h), Status::Ok);
            CHECK_EQ_INT(reg.route_count(), i + 1);
        }
        CHECK_STATUS(reg.add_route(Method::Get, "/r0", h), Status::AlreadyExists);
        CHECK_STATUS(reg.add_route(Method::Get, "/r8", h), Status::Full);
        reg.clear_routes();
        CHECK_EQ_INT(reg.route_count(), 0);
        CHECK_STATUS(reg.add_route(Method::Get, "/r0", h), Status::Ok);
        CHECK_EQ_INT(reg.route_count(), 1);
    }

    Server srv;
    Controller ctrl;
    CHECK_STATUS(srv.add_route(Method::Get, "/hello", cogitor::bind<&Controller::hello>(&ctrl)),
                 Status::Ok);
    CHECK_STATUS(srv.add_route(Method::Post, "/hello", cogitor::bind<&Controller::hello>(&ctrl)),
                 Status::Ok);
    CHECK_STATUS(srv.add_route(Method::Get, "/info", cogitor::bind<&Controller::info>(&ctrl)),
                 Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Head, "/explicit", cogitor::bind<&Controller::explicit_head>(&ctrl)),
        Status::Ok);
    int hello_expected = 0;

    // Exact wire output for a simple GET with query string ignored by routing.
    {
        TestStream st = open_stream();
        st.feed("GET /hello?x=1 HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nhello");
        CHECK(!st.is_open());
        CHECK_EQ_INT(st.close_count, 1);
    }

    // Request path/query/header exposure.
    {
        TestStream st = open_stream();
        st.feed("GET /info?a=1&b=2 HTTP/1.1\r\nHost: h\r\nX-Info: abc\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.info_hits, 1);
        CHECK(ctrl.path == "/info");
        CHECK(ctrl.query == "a=1&b=2");
        CHECK(ctrl.header == "abc");
        CHECK(contains(st.tx, "Content-Length: 4\r\n"));
        CHECK(contains(st.tx, "\r\n\r\ninfo"));
    }

    // HEAD falls back to the GET route and suppresses the body.
    {
        TestStream st = open_stream();
        st.feed("HEAD /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: keep-alive\r\n\r\n");
    }

    // Explicit HEAD route.
    {
        TestStream st = open_stream();
        st.feed("HEAD /explicit HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 9\r\nConnection: keep-alive\r\n\r\n");
    }

    // 405 with ordered Allow, 404 and 501.
    {
        TestStream st = open_stream();
        st.feed("PUT /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 405 Method Not Allowed\r\n"
              "Content-Type: text/plain; charset=utf-8\r\nAllow: GET, HEAD, POST\r\n"
              "Content-Length: 18\r\nConnection: keep-alive\r\n\r\nMethod Not Allowed");
        CHECK(!st.is_open());
    }
    {
        TestStream st = open_stream();
        st.feed("GET /nope HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 404 Not Found\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 9\r\nConnection: keep-alive\r\n\r\nNot Found");
    }
    {
        TestStream st = open_stream();
        st.feed("PROPFIND /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 501 Not Implemented\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 15\r\nConnection: keep-alive\r\n\r\nNot Implemented");
    }

    // Host validation and HTTP/1.0 keep-alive defaults.
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 11\r\nConnection: close\r\n\r\nBad Request");
    }
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "400 Bad Request"));
    }
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\r\nHost: \r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "400 Bad Request"));
    }
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(st.tx ==
              "HTTP/1.0 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: close\r\n\r\nhello");
        CHECK(!st.is_open());
    }
    {
        TestStream st = open_stream();
        st.feed(
            "GET /hello HTTP/1.0\r\nConnection: keep-alive\r\n\r\n"
            "GET /info?z=1 HTTP/1.0\r\nConnection: keep-alive\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK_EQ_INT(count_occurences(st.tx, "HTTP/1.0 200 OK"), 2);
        CHECK_EQ_INT(count_occurences(st.tx, "Connection: keep-alive"), 2);
        CHECK(ctrl.query == "z=1");
        CHECK(!st.is_open());
    }

    // Pipelining with fragmented reads.
    {
        TestStream st = open_stream();
        st.max_read = 3;
        st.feed(
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        hello_expected += 2;
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK_EQ_INT(count_occurences(st.tx, "HTTP/1.1 200 OK"), 2);
        CHECK_EQ_INT(count_occurences(st.tx, "Connection: keep-alive"), 2);
        CHECK(!st.is_open());
    }

    // Connection: close stops after the current request.
    {
        TestStream st = open_stream();
        st.feed(
            "GET /hello HTTP/1.1\r\nHost: h\r\nConnection: close\r\n\r\n"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK_EQ_INT(count_occurences(st.tx, "HTTP/1.1 200 OK"), 1);
        CHECK(contains(st.tx, "Connection: close\r\n"));
        CHECK(!st.is_open());
    }

    // max_requests_per_connection and keep_alive=false.
    {
        ServerOptions opts;
        opts.max_requests_per_connection = 2;
        Server limited(opts);
        Controller mc;
        CHECK_STATUS(
            limited.add_route(Method::Get, "/hello", cogitor::bind<&Controller::hello>(&mc)),
            Status::Ok);
        TestStream st = open_stream();
        st.feed(
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(limited.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(mc.hello_hits, 2);
        CHECK_EQ_INT(count_occurences(st.tx, "HTTP/1.1 200 OK"), 2);
        CHECK_EQ_INT(count_occurences(st.tx, "Connection: keep-alive"), 1);
        CHECK_EQ_INT(count_occurences(st.tx, "Connection: close"), 1);
        CHECK(!st.is_open());
    }
    {
        ServerOptions opts;
        opts.keep_alive = false;
        Server closed(opts);
        Controller cc;
        CHECK_STATUS(
            closed.add_route(Method::Get, "/hello", cogitor::bind<&Controller::hello>(&cc)),
            Status::Ok);
        TestStream st = open_stream();
        st.feed(
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(closed.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(cc.hello_hits, 1);
        CHECK(contains(st.tx, "Connection: close\r\n"));
        CHECK_EQ_INT(count_occurences(st.tx, "HTTP/1.1 200 OK"), 1);
    }

    // Idle timeout, clean EOF, read error and a closed stream.
    {
        TestStream st = open_stream();
        st.ensure_open();
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx.empty());
        CHECK_EQ_INT(st.close_count, 1);
    }
    {
        TestStream st = open_stream();
        st.ensure_open();
        st.eof = true;
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx.empty());
        CHECK_EQ_INT(st.close_count, 1);
    }
    {
        TestStream st = open_stream();
        st.ensure_open();
        st.read_error = Status::IoError;
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx.empty());
        CHECK_EQ_INT(st.close_count, 1);
    }
    {
        TestStream st;
        CHECK_STATUS(srv.handle_connection(st), Status::Closed);
        CHECK(st.tx.empty());
    }

    // Partial request timeout sends 408; partial EOF just closes.
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\r\nHost: h\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 408 Request Timeout\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 15\r\nConnection: close\r\n\r\nRequest Timeout");
        CHECK(!st.is_open());
    }
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\r\nHost: h");
        st.eof = true;
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx.empty());
        CHECK(!st.is_open());
    }

    // Malformed request lines, headers and CRLF.
    {
        TestStream st = open_stream();
        st.feed("GET  /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 11\r\nConnection: close\r\n\r\nBad Request");
    }
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\r\nHost: h\r\nBad Header\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "HTTP/1.1 400 Bad Request"));
    }
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\nHost: h\n\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "HTTP/1.1 400 Bad Request"));
    }
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/2.0\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "HTTP/1.1 400 Bad Request"));
    }
    {
        TestStream st = open_stream();
        st.feed("GET relative HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "HTTP/1.1 400 Bad Request"));
    }

    // 431 for oversized request line/headers/target/method.
    {
        TestStream st = open_stream();
        st.feed("GET /hello HTTP/1.1\r\nHost: h\r\nX-Big: " + std::string(600, 'a') +
                "\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 431 Request Header Fields Too Large\r\n"
              "Content-Type: text/plain; charset=utf-8\r\nContent-Length: 31\r\n"
              "Connection: close\r\n\r\nRequest Header Fields Too Large");
    }
    {
        TestStream st = open_stream();
        std::string req = "GET /hello HTTP/1.1\r\nHost: h\r\n";
        for (int i = 0; i < 17; ++i) {
            req += "X-N: v\r\n";
        }
        req += "\r\n";
        st.feed(req);
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "431 Request Header Fields Too Large"));
    }
    {
        TestStream st = open_stream();
        std::string req = "GET /hello HTTP/1.1\r\nHost: h\r\n";
        for (int i = 0; i < 3; ++i) {
            req += "X-Big: " + std::string(380, 'a') + "\r\n";
        }
        req += "\r\n";
        st.feed(req);
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "431 Request Header Fields Too Large"));
    }
    {
        TestStream st = open_stream();
        st.feed("GET /" + std::string(300, 'a') + " HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "431 Request Header Fields Too Large"));
    }
    {
        TestStream st = open_stream();
        st.feed("ABCDEFGHIJKLMNOPQ /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "431 Request Header Fields Too Large"));
    }

    // Request framing rejections before dispatch.
    {
        TestStream st = open_stream();
        st.feed(
            "POST /hello HTTP/1.1\r\nHost: h\r\nContent-Length: 1\r\n"
            "Content-Length: 1\r\n\r\nx");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "400 Bad Request"));
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
    }
    {
        TestStream st = open_stream();
        st.feed(
            "POST /hello HTTP/1.1\r\nHost: h\r\nContent-Length: 1\r\n"
            "Transfer-Encoding: chunked\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "400 Bad Request"));
    }
    {
        TestStream st = open_stream();
        st.feed("POST /hello HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: gzip\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "501 Not Implemented"));
    }
    {
        TestStream st = open_stream();
        st.feed(
            "POST /hello HTTP/1.0\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "400 Bad Request"));
    }

    // Expect: 100-continue accepted (case-insensitive) or rejected.
    {
        TestStream st = open_stream();
        st.feed(
            "POST /hello HTTP/1.1\r\nHost: h\r\nExpect: 100-Continue\r\n"
            "Content-Length: 0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(st.tx ==
              "HTTP/1.1 100 Continue\r\n\r\n"
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nhello");
    }
    {
        TestStream st = open_stream();
        st.feed(
            "POST /hello HTTP/1.1\r\nHost: h\r\nExpect: something-else\r\n"
            "Content-Length: 0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 417 Expectation Failed\r\n"
              "Content-Type: text/plain; charset=utf-8\r\nContent-Length: 18\r\n"
              "Connection: close\r\n\r\nExpectation Failed");
    }
    {
        TestStream st = open_stream();
        st.feed(
            "POST /hello HTTP/1.1\r\nHost: h\r\nExpect: 100-continue\r\n"
            "Expect: 100-continue\r\nContent-Length: 0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "417 Expectation Failed"));
    }
    {
        TestStream st = open_stream();
        st.feed(
            "POST /hello HTTP/1.0\r\nExpect: 100-continue\r\n"
            "Content-Length: 0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(contains(st.tx, "HTTP/1.0 417 Expectation Failed"));
    }
}

void test_server_bodies()
{
    Server srv;
    Controller ctrl;
    CHECK_STATUS(srv.add_route(Method::Post, "/echo", cogitor::bind<&Controller::echo>(&ctrl)),
                 Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Post, "/discard", cogitor::bind<&Controller::discard_body>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Post, "/ignore", cogitor::bind<&Controller::ignore_body>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Post, "/partial", cogitor::bind<&Controller::partial_body>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(srv.add_route(Method::Get, "/hello", cogitor::bind<&Controller::hello>(&ctrl)),
                 Status::Ok);
    int hello_expected = 0;

    // Fixed-length echo followed by a pipelined GET on the same connection.
    {
        TestStream st = open_stream();
        st.feed(
            "POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nhello"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.body_hits, 1);
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(ctrl.body == "hello");
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nhello"
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nhello");
        CHECK(!st.is_open());
    }

    // Chunked echo with trailers and fragmentation.
    {
        TestStream st = open_stream();
        st.max_read = 2;
        st.feed(
            "POST /echo HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n"
            "4\r\nWiki\r\n5\r\npedia\r\n0\r\nX-T: 1\r\n\r\n"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK_EQ_INT(ctrl.body_hits, 2);
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(ctrl.body == "Wikipedia");
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 9\r\nConnection: keep-alive\r\n\r\nWikipedia"
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nhello");
    }

    // Empty chunked body.
    {
        TestStream st = open_stream();
        st.feed(
            "POST /echo HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n"
            "0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.body_hits, 3);
        CHECK(ctrl.body.empty());
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 0\r\nConnection: keep-alive\r\n\r\n");
    }

    // Malformed chunk and bad chunk terminator are mapped to 400.
    {
        TestStream st = open_stream();
        st.feed(
            "POST /echo HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\nZ\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.body_hits, 4);
        CHECK(st.tx ==
              "HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 11\r\nConnection: close\r\n\r\nBad Request");
        CHECK(!st.is_open());
    }
    {
        TestStream st = open_stream();
        st.feed(
            "POST /echo HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n"
            "4\r\nWikiX\r\n0\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.body_hits, 5);
        CHECK(ctrl.body == "Wiki");
        CHECK(contains(st.tx, "400 Bad Request"));
        CHECK(!st.is_open());
    }

    // Truncated Content-Length: timeout maps to 408, EOF maps to 500.
    {
        TestStream st = open_stream();
        st.feed("POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nab");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.body_hits, 6);
        CHECK(ctrl.body == "ab");
        CHECK(st.tx ==
              "HTTP/1.1 408 Request Timeout\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 15\r\nConnection: close\r\n\r\nRequest Timeout");
        CHECK(!st.is_open());
    }
    {
        TestStream st = open_stream();
        st.feed("POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nab");
        st.eof = true;
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.body_hits, 7);
        CHECK(ctrl.body == "ab");
        CHECK(st.tx ==
              "HTTP/1.1 500 Internal Server Error\r\n"
              "Content-Type: text/plain; charset=utf-8\r\nContent-Length: 21\r\n"
              "Connection: close\r\n\r\nInternal Server Error");
        CHECK(!st.is_open());
    }

    // Discarded body keeps the connection alive for the next request.
    {
        TestStream st = open_stream();
        st.feed(
            "POST /discard HTTP/1.1\r\nHost: h\r\nContent-Length: 3\r\n\r\nabc"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        ++hello_expected;
        CHECK(ctrl.discard_status == Status::Ok);
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 9\r\nConnection: keep-alive\r\n\r\ndiscarded"
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nhello");
        CHECK(!st.is_open());
    }

    // Unread or partially read bodies force the server to close.
    {
        TestStream st = open_stream();
        st.feed(
            "POST /ignore HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nhello"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 7\r\nConnection: close\r\n\r\nignored");
        CHECK(!st.is_open());
    }
    {
        TestStream st = open_stream();
        st.feed(
            "POST /partial HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nhello"
            "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK_EQ_INT(ctrl.hello_hits, hello_expected);
        CHECK(ctrl.read_status == Status::Ok);
        CHECK_EQ_INT(ctrl.read_value, 2);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 7\r\nConnection: close\r\n\r\npartial");
        CHECK(!st.is_open());
    }

    // max_body_bytes applies to declared and chunked lengths.
    {
        ServerOptions opts;
        opts.max_body_bytes = 3;
        Server limited(opts);
        Controller ac;
        CHECK_STATUS(
            limited.add_route(Method::Post, "/echo", cogitor::bind<&Controller::echo>(&ac)),
            Status::Ok);
        CHECK_STATUS(
            limited.add_route(Method::Get, "/hello", cogitor::bind<&Controller::hello>(&ac)),
            Status::Ok);
        {
            TestStream st = open_stream();
            st.feed(
                "POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 3\r\n\r\nabc"
                "GET /hello HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(limited.handle_connection(st), Status::Ok);
            CHECK_EQ_INT(ac.body_hits, 1);
            CHECK(ac.body == "abc");
            CHECK_EQ_INT(ac.hello_hits, 1);
            CHECK(st.tx ==
                  "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                  "Content-Length: 3\r\nConnection: keep-alive\r\n\r\nabc"
                  "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                  "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nhello");
        }
        {
            TestStream st = open_stream();
            st.feed(
                "POST /echo HTTP/1.1\r\nHost: h\r\nContent-Length: 4\r\n\r\nabcd");
            CHECK_STATUS(limited.handle_connection(st), Status::Ok);
            CHECK_EQ_INT(ac.body_hits, 1);
            CHECK(st.tx ==
                  "HTTP/1.1 413 Payload Too Large\r\n"
                  "Content-Type: text/plain; charset=utf-8\r\nContent-Length: 17\r\n"
                  "Connection: close\r\n\r\nPayload Too Large");
            CHECK(!st.is_open());
        }
        {
            TestStream st = open_stream();
            st.feed(
                "POST /echo HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n"
                "4\r\nabcd\r\n0\r\n\r\n");
            CHECK_STATUS(limited.handle_connection(st), Status::Ok);
            CHECK_EQ_INT(ac.body_hits, 2);
            CHECK(ac.body.empty());
            CHECK(contains(st.tx, "413 Payload Too Large"));
            CHECK(contains(st.tx, "Connection: close\r\n"));
            CHECK(!st.is_open());
        }
    }
}

void test_server_responses()
{
    Server srv;
    Controller ctrl;
    CHECK_STATUS(
        srv.add_route(Method::Get, "/fixed", cogitor::bind<&Controller::fixed_stream>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Get, "/chunked", cogitor::bind<&Controller::chunked_stream>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(srv.add_route(Method::Get, "/204", cogitor::bind<&Controller::status_204>(&ctrl)),
                 Status::Ok);
    CHECK_STATUS(srv.add_route(Method::Get, "/304", cogitor::bind<&Controller::status_304>(&ctrl)),
                 Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Get, "/custom", cogitor::bind<&Controller::send_custom>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(srv.add_route(Method::Get, "/empty", cogitor::bind<&Controller::send_empty>(&ctrl)),
                 Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Get, "/close", cogitor::bind<&Controller::close_route>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Get, "/none", cogitor::bind<&Controller::no_response>(&ctrl)),
        Status::Ok);

    // Fixed streaming response.
    {
        TestStream st = open_stream();
        st.feed("GET /fixed HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok && ctrl.s2 == Status::Ok && ctrl.s3 == Status::Ok &&
              ctrl.s4 == Status::Ok && ctrl.s5 == Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nX-Test: yes\r\nContent-Length: 5\r\n"
              "Connection: keep-alive\r\n\r\nhello");
    }

    // Chunked streaming response.
    {
        TestStream st = open_stream();
        st.feed("GET /chunked HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok && ctrl.s2 == Status::Ok && ctrl.s3 == Status::Ok &&
              ctrl.s4 == Status::Ok && ctrl.s5 == Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nX-Stream: 1\r\nTransfer-Encoding: chunked\r\n"
              "Connection: keep-alive\r\n\r\n4\r\nWiki\r\n5\r\npedia\r\n0\r\n\r\n");
    }

    // HTTP/1.0 chunked fallback is close-delimited raw data.
    {
        TestStream st = open_stream();
        st.feed("GET /chunked HTTP/1.0\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok && ctrl.s5 == Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.0 200 OK\r\nX-Stream: 1\r\nConnection: close\r\n\r\nWikipedia");
        CHECK(!st.is_open());
    }

    // HEAD suppresses chunked output while keeping the framing header.
    {
        TestStream st = open_stream();
        st.feed("HEAD /chunked HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok && ctrl.s2 == Status::Ok && ctrl.s5 == Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nX-Stream: 1\r\nTransfer-Encoding: chunked\r\n"
              "Connection: keep-alive\r\n\r\n");
    }

    // Bodyless statuses omit Content-Length and Content-Type.
    {
        TestStream st = open_stream();
        st.feed("GET /204 HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok);
        CHECK(st.tx == "HTTP/1.1 204 No Content\r\nConnection: keep-alive\r\n\r\n");
    }
    {
        TestStream st = open_stream();
        st.feed("GET /304 HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok);
        CHECK(st.tx == "HTTP/1.1 304 Not Modified\r\nConnection: keep-alive\r\n\r\n");
    }

    // Custom reason, headers and body.
    {
        TestStream st = open_stream();
        st.feed("GET /custom HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 202 Accepted Here\r\nX-Custom: v\r\nContent-Length: 7\r\n"
              "Connection: keep-alive\r\n\r\npayload");
    }

    // Empty fixed body.
    {
        TestStream st = open_stream();
        st.feed("GET /empty HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: keep-alive\r\n\r\n");
    }

    // Handler-requested close.
    {
        TestStream st = open_stream();
        st.feed(
            "GET /close HTTP/1.1\r\nHost: h\r\n\r\n"
            "GET /empty HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(ctrl.s1 == Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
              "Content-Length: 3\r\nConnection: close\r\n\r\nbye");
        CHECK(!st.is_open());
    }

    // A handler without a response yields 500 and the connection stays usable.
    {
        TestStream st = open_stream();
        st.feed(
            "GET /none HTTP/1.1\r\nHost: h\r\n\r\n"
            "GET /empty HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(st), Status::Ok);
        CHECK(st.tx ==
              "HTTP/1.1 500 Internal Server Error\r\n"
              "Content-Type: text/plain; charset=utf-8\r\nContent-Length: 21\r\n"
              "Connection: keep-alive\r\n\r\nInternal Server Error"
              "HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: keep-alive\r\n\r\n");
        CHECK(!st.is_open());
    }

    // Protocol misuse and invalid response parameters.
    {
        Server ps;
        Controller pc;
        CHECK_STATUS(
            ps.add_route(Method::Get, "/after", cogitor::bind<&Controller::after_finish>(&pc)),
            Status::Ok);
        CHECK_STATUS(
            ps.add_route(Method::Get, "/order", cogitor::bind<&Controller::bad_order>(&pc)),
            Status::Ok);
        CHECK_STATUS(
            ps.add_route(Method::Get, "/overrun", cogitor::bind<&Controller::overrun>(&pc)),
            Status::Ok);
        CHECK_STATUS(
            ps.add_route(Method::Get, "/underrun", cogitor::bind<&Controller::underrun>(&pc)),
            Status::Ok);
        CHECK_STATUS(
            ps.add_route(Method::Get, "/invalid", cogitor::bind<&Controller::invalid_starts>(&pc)),
            Status::Ok);
        CHECK_STATUS(
            ps.add_route(Method::Get, "/writefail", cogitor::bind<&Controller::write_fail>(&pc)),
            Status::Ok);
        CHECK_STATUS(
            ps.add_route(Method::Get, "/text", cogitor::bind<&Controller::custom_text>(&pc)),
            Status::Ok);

        {
            TestStream st = open_stream();
            st.feed("GET /after HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(ps.handle_connection(st), Status::Ok);
            CHECK(pc.s1 == Status::Ok && pc.s2 == Status::Busy && pc.s3 == Status::Busy &&
                  pc.s4 == Status::Busy);
            CHECK(st.tx ==
                  "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                  "Content-Length: 2\r\nConnection: keep-alive\r\n\r\nok");
        }
        {
            TestStream st = open_stream();
            st.feed("GET /order HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(ps.handle_connection(st), Status::Ok);
            CHECK(pc.s1 == Status::InvalidArg && pc.s2 == Status::InvalidArg &&
                  pc.s3 == Status::Ok);
            CHECK(st.tx ==
                  "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                  "Content-Length: 2\r\nConnection: keep-alive\r\n\r\nok");
        }
        {
            TestStream st = open_stream();
            st.feed("GET /overrun HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(ps.handle_connection(st), Status::Ok);
            CHECK(pc.s1 == Status::Ok && pc.s2 == Status::Ok && pc.s3 == Status::Full &&
                  pc.s4 == Status::Full);
            CHECK(st.tx ==
                  "HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: keep-alive\r\n\r\nab");
            CHECK(!st.is_open());
        }
        {
            TestStream st = open_stream();
            st.feed("GET /underrun HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(ps.handle_connection(st), Status::Ok);
            CHECK(pc.s1 == Status::Ok && pc.s2 == Status::Ok && pc.s3 == Status::InvalidArg);
            CHECK(st.tx ==
                  "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: keep-alive\r\n\r\nhe");
            CHECK(!st.is_open());
        }
        {
            TestStream st = open_stream();
            st.feed("GET /invalid HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(ps.handle_connection(st), Status::Ok);
            CHECK(pc.s1 == Status::InvalidArg && pc.s2 == Status::InvalidArg &&
                  pc.s3 == Status::InvalidArg && pc.s4 == Status::Full &&
                  pc.s5 == Status::InvalidArg && pc.s6 == Status::InvalidArg &&
                  pc.s7 == Status::InvalidArg && pc.s8 == Status::InvalidArg &&
                  pc.s9 == Status::InvalidArg && pc.s10 == Status::InvalidArg &&
                  pc.s11 == Status::InvalidArg && pc.s12 == Status::Ok);
            CHECK(st.tx ==
                  "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                  "Content-Length: 5\r\nConnection: keep-alive\r\n\r\nafter");
        }
        {
            TestStream st = open_stream();
            st.feed("GET /text HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(ps.handle_connection(st), Status::Ok);
            CHECK(pc.s1 == Status::Ok);
            CHECK(st.tx ==
                  "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 4\r\n"
                  "Connection: keep-alive\r\n\r\nbody");
        }
        {
            TestStream st = open_stream();
            st.write_ok = false;
            st.feed("GET /writefail HTTP/1.1\r\nHost: h\r\n\r\n");
            CHECK_STATUS(ps.handle_connection(st), Status::Ok);
            CHECK(pc.s1 == Status::IoError);
            CHECK(st.tx.empty());
            CHECK(!st.is_open());
            CHECK_EQ_INT(st.close_count, 1);
        }
    }
}

void test_http_roundtrip()
{
    Server srv;
    Controller ctrl;
    CHECK_STATUS(
        srv.add_route(Method::Get, "/fixed", cogitor::bind<&Controller::fixed_stream>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(
        srv.add_route(Method::Get, "/chunked", cogitor::bind<&Controller::chunked_stream>(&ctrl)),
        Status::Ok);
    CHECK_STATUS(srv.add_route(Method::Get, "/nope", cogitor::bind<&Controller::no_response>(&ctrl)),
                 Status::Ok);

    // Client parses fixed server response.
    {
        TestStream out = open_stream();
        out.feed("GET /fixed HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(out), Status::Ok);
        TestStream cs;
        cs.feed(out.tx);
        Client client(cs);
        Request req = make_request(Method::Get, "/fixed", "h");
        Response resp;
        SinkCollector sink;
        CHECK_STATUS(client.request("h", 80, req, resp, sink.sink()), Status::Ok);
        CHECK_EQ_INT(resp.status, 200);
        std::string_view v;
        CHECK(resp.headers.get("x-test", v) && v == "yes");
        CHECK(sink.data == "hello");
        CHECK(client.reusable());
    }

    // Client parses chunked server response.
    {
        TestStream out = open_stream();
        out.feed("GET /chunked HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(out), Status::Ok);
        TestStream cs;
        cs.feed(out.tx);
        Client client(cs);
        Request req = make_request(Method::Get, "/chunked", "h");
        Response resp;
        SinkCollector sink;
        CHECK_STATUS(client.request("h", 80, req, resp, sink.sink()), Status::Ok);
        CHECK_EQ_INT(resp.status, 200);
        std::string_view v;
        CHECK(resp.headers.get("x-stream", v) && v == "1");
        CHECK(sink.data == "Wikipedia");
        CHECK(client.reusable());
    }

    // Client parses close-delimited HTTP/1.0 fallback response.
    {
        TestStream out = open_stream();
        out.feed("GET /chunked HTTP/1.0\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(out), Status::Ok);
        TestStream cs;
        cs.feed(out.tx);
        cs.eof = true;
        Client client(cs);
        Request req = make_request(Method::Get, "/chunked", "h");
        req.version = Version::Http10;
        Response resp;
        SinkCollector sink;
        CHECK_STATUS(client.request("h", 80, req, resp, sink.sink()), Status::Ok);
        CHECK_EQ_INT(resp.status, 200);
        CHECK(sink.data == "Wikipedia");
        CHECK(!client.reusable());
    }

    // Client parses server 500 response.
    {
        TestStream out = open_stream();
        out.feed("GET /nope HTTP/1.1\r\nHost: h\r\n\r\n");
        CHECK_STATUS(srv.handle_connection(out), Status::Ok);
        TestStream cs;
        cs.feed(out.tx);
        Client client(cs);
        Request req = make_request(Method::Get, "/nope", "h");
        Response resp;
        SinkCollector sink;
        CHECK_STATUS(client.request("h", 80, req, resp, sink.sink()), Status::Ok);
        CHECK_EQ_INT(resp.status, 500);
        CHECK(sink.data == "Internal Server Error");
        CHECK(client.reusable());
    }
}

} // namespace

namespace tests {

void http()
{
    test_headers();
    test_message_parsers();
    test_body_reader();
    test_client_basic();
    test_client_request_framing();
    test_client_responses();
    test_server_routing();
    test_server_bodies();
    test_server_responses();
    test_http_roundtrip();
}

} // namespace tests
