#include "harness.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/http/http.hpp"
#include "cogitor/sse/sse.hpp"
#include "cogitor/ws/ws.hpp"

namespace {

using namespace cogitor;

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
    return std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(text.data()), text.size());
}

std::string text_of(std::span<const uint8_t> data)
{
    return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

bool starts_with(std::string_view hay, std::string_view prefix)
{
    return hay.size() >= prefix.size() && hay.substr(0, prefix.size()) == prefix;
}

bool contains(std::string_view hay, std::string_view needle)
{
    return hay.find(needle) != std::string_view::npos;
}

bool ascii_iequals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') {
            ca = static_cast<unsigned char>(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = static_cast<unsigned char>(cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return false;
        }
    }
    return true;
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
    int idle_timeouts = 0;
    std::string opened_host;
    uint16_t opened_port = 0;
    std::string rx;
    size_t rx_pos = 0;
    std::string tx;

    bool auto_upgrade_response = false;
    bool upgrade_responded = false;
    std::string response_version = "HTTP/1.1";
    uint16_t response_status = 101;
    std::string response_reason = "Switching Protocols";
    bool include_upgrade = true;
    std::string upgrade_value = "websocket";
    bool include_connection = true;
    std::string connection_value = "Upgrade";
    int accept_mode = 0; // 0 correct, 1 wrong, 2 missing, 3 duplicate
    std::string response_extra;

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
            if (idle_timeouts > 0) {
                --idle_timeouts;
                return size_t{0};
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

    bool write(std::span<const uint8_t> head,
               std::span<const uint8_t> tail = {}) override
    {
        if (!write_ok || !is_open_) {
            return false;
        }
        ++write_count;
        tx.append(reinterpret_cast<const char*>(head.data()), head.size());
        tx.append(reinterpret_cast<const char*>(tail.data()), tail.size());
        if (auto_upgrade_response && !upgrade_responded) {
            const size_t end = tx.find("\r\n\r\n");
            if (end != std::string::npos) {
                std::string key;
                const std::string_view head_block(tx.data(), end + 4u);
                size_t pos = 0;
                while (pos < head_block.size()) {
                    const size_t line_end = head_block.find("\r\n", pos);
                    if (line_end == std::string_view::npos) {
                        break;
                    }
                    const std::string_view line =
                        head_block.substr(pos, line_end - pos);
                    const size_t colon = line.find(':');
                    if (colon != std::string_view::npos &&
                        ascii_iequals(line.substr(0, colon),
                                      "sec-websocket-key")) {
                        std::string_view value = line.substr(colon + 1u);
                        while (!value.empty() && value.front() == ' ') {
                            value.remove_prefix(1u);
                        }
                        key.assign(value);
                        break;
                    }
                    pos = line_end + 2u;
                }
                std::string response;
                response.append(response_version);
                response.push_back(' ');
                response.append(std::to_string(response_status));
                response.push_back(' ');
                response.append(response_reason);
                response.append("\r\n");
                if (include_upgrade) {
                    response.append("Upgrade: ");
                    response.append(upgrade_value);
                    response.append("\r\n");
                }
                if (include_connection) {
                    response.append("Connection: ");
                    response.append(connection_value);
                    response.append("\r\n");
                }
                if (accept_mode != 2) {
                    std::string accept;
                    if (accept_mode == 1) {
                        accept = "AAAAAAAAAAAAAAAAAAAAAAAAAAAA";
                    } else {
                        char buffer[ws::kAcceptKeyChars + 1u] = {};
                        if (ws::compute_accept_key(
                                key, std::span<char>(buffer, sizeof(buffer))) ==
                            Status::Ok) {
                            accept.assign(buffer, ws::kAcceptKeyChars);
                        }
                    }
                    response.append("Sec-WebSocket-Accept: ");
                    response.append(accept);
                    response.append("\r\n");
                    if (accept_mode == 3) {
                        response.append("Sec-WebSocket-Accept: ");
                        response.append(accept);
                        response.append("\r\n");
                    }
                }
                response.append(response_extra);
                response.append("\r\n");
                rx.append(response);
                upgrade_responded = true;
            }
        }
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

std::string header_value(std::string_view head, std::string_view name)
{
    size_t pos = 0;
    while (pos < head.size()) {
        const size_t line_end = head.find("\r\n", pos);
        if (line_end == std::string_view::npos) {
            break;
        }
        const std::string_view line = head.substr(pos, line_end - pos);
        if (line.empty()) {
            break;
        }
        const size_t colon = line.find(':');
        if (colon != std::string_view::npos &&
            ascii_iequals(line.substr(0, colon), name)) {
            std::string_view value = line.substr(colon + 1u);
            while (!value.empty() && value.front() == ' ') {
                value.remove_prefix(1u);
            }
            return std::string(value);
        }
        pos = line_end + 2u;
    }
    return {};
}

std::string accept_for(std::string_view key)
{
    char buffer[ws::kAcceptKeyChars + 1u] = {};
    if (ws::compute_accept_key(key, std::span<char>(buffer, sizeof(buffer))) !=
        Status::Ok) {
        return {};
    }
    return std::string(buffer, ws::kAcceptKeyChars);
}

// ---- WebSocket raw frame helpers -------------------------------------------

struct ParsedFrame {
    bool fin = true;
    uint8_t opcode = 0;
    uint8_t len_code = 0;
    bool masked = false;
    std::string payload;
};

std::string encode_frame(bool fin, uint8_t opcode, bool masked,
                         std::string_view payload,
                         const std::array<uint8_t, 4>& mask = {0x37, 0xFA, 0x21, 0x3D})
{
    std::string out;
    out.push_back(static_cast<char>((fin ? 0x80u : 0x00u) | opcode));
    const uint8_t mask_bit = masked ? 0x80u : 0x00u;
    const uint64_t len = payload.size();
    if (len <= 125u) {
        out.push_back(static_cast<char>(mask_bit | len));
    } else if (len <= 65535u) {
        out.push_back(static_cast<char>(mask_bit | 126u));
        out.push_back(static_cast<char>((len >> 8u) & 0xFFu));
        out.push_back(static_cast<char>(len & 0xFFu));
    } else {
        out.push_back(static_cast<char>(mask_bit | 127u));
        for (size_t i = 0; i < 8u; ++i) {
            out.push_back(static_cast<char>((len >> ((7u - i) * 8u)) & 0xFFu));
        }
    }
    if (masked) {
        for (uint8_t b : mask) {
            out.push_back(static_cast<char>(b));
        }
    }
    for (size_t i = 0; i < payload.size(); ++i) {
        out.push_back(masked
                          ? static_cast<char>(static_cast<uint8_t>(payload[i]) ^
                                              mask[i & 3u])
                          : payload[i]);
    }
    return out;
}

bool parse_frame(std::string_view buf, size_t& offset, ParsedFrame& out)
{
    if (offset + 2u > buf.size()) {
        return false;
    }
    const uint8_t b0 = static_cast<uint8_t>(buf[offset]);
    const uint8_t b1 = static_cast<uint8_t>(buf[offset + 1u]);
    offset += 2u;
    out = ParsedFrame{};
    out.fin = (b0 & 0x80u) != 0u;
    out.opcode = b0 & 0x0Fu;
    out.masked = (b1 & 0x80u) != 0u;
    out.len_code = b1 & 0x7Fu;
    uint64_t len = out.len_code;
    if (len == 126u) {
        if (offset + 2u > buf.size()) {
            return false;
        }
        len = (static_cast<uint64_t>(static_cast<uint8_t>(buf[offset])) << 8u) |
              static_cast<uint8_t>(buf[offset + 1u]);
        offset += 2u;
    } else if (len == 127u) {
        if (offset + 8u > buf.size()) {
            return false;
        }
        len = 0;
        for (size_t i = 0; i < 8u; ++i) {
            len = (len << 8u) | static_cast<uint8_t>(buf[offset + i]);
        }
        offset += 8u;
    }
    std::array<uint8_t, 4> mask = {};
    if (out.masked) {
        if (offset + 4u > buf.size()) {
            return false;
        }
        for (size_t i = 0; i < 4u; ++i) {
            mask[i] = static_cast<uint8_t>(buf[offset + i]);
        }
        offset += 4u;
    }
    if (len > buf.size() - offset) {
        return false;
    }
    out.payload.resize(static_cast<size_t>(len));
    for (size_t i = 0; i < static_cast<size_t>(len); ++i) {
        const uint8_t raw = static_cast<uint8_t>(buf[offset + i]);
        out.payload[i] = static_cast<char>(
            out.masked ? static_cast<uint8_t>(raw ^ mask[i & 3u]) : raw);
    }
    offset += static_cast<size_t>(len);
    return true;
}

std::vector<ParsedFrame> parse_frames(std::string_view data, size_t offset = 0)
{
    std::vector<ParsedFrame> frames;
    ParsedFrame frame;
    while (parse_frame(data, offset, frame)) {
        frames.push_back(frame);
    }
    return frames;
}

uint16_t frame_close_code(const ParsedFrame& frame)
{
    if (frame.payload.size() < 2u) {
        return ws::close_code::NoStatus;
    }
    return static_cast<uint16_t>(
        (static_cast<uint16_t>(static_cast<uint8_t>(frame.payload[0])) << 8u) |
        static_cast<uint8_t>(frame.payload[1]));
}

std::string close_payload(uint16_t code, std::string_view reason = {})
{
    std::string out;
    out.push_back(static_cast<char>((code >> 8u) & 0xFFu));
    out.push_back(static_cast<char>(code & 0xFFu));
    out.append(reason);
    return out;
}

// ---- SSE helpers ------------------------------------------------------------

struct SseEvents {
    struct Item {
        std::string type;
        std::string data;
        std::string id;
    };
    Item items[16];
    int count = 0;

    void on_event(const sse::EventView& event) noexcept
    {
        if (count < 16) {
            items[count].type.assign(event.type);
            items[count].data.assign(event.data);
            items[count].id.assign(event.id);
        }
        ++count;
    }

    sse::EventHandler handler() noexcept
    {
        return cogitor::bind<&SseEvents::on_event>(this);
    }

    void clear()
    {
        count = 0;
        for (Item& item : items) {
            item.type.clear();
            item.data.clear();
            item.id.clear();
        }
    }
};

void check_event(const SseEvents& events, int index, std::string_view type,
                 std::string_view data, std::string_view id = {})
{
    CHECK(index < events.count);
    if (index >= events.count) {
        return;
    }
    CHECK(events.items[index].type == type);
    CHECK(events.items[index].data == data);
    CHECK(events.items[index].id == id);
}

} // namespace

// ---- WebSocket tests --------------------------------------------------------

namespace {

void test_ws_helpers()
{
    const std::string_view rfc_key = "dGhlIHNhbXBsZSBub25jZQ==";
    CHECK(ws::is_valid_client_key(rfc_key));
    CHECK(!ws::is_valid_client_key(""));
    CHECK(!ws::is_valid_client_key("short"));
    CHECK(!ws::is_valid_client_key("dGhlIHNhbXBsZSBub25jZQ="));
    CHECK(!ws::is_valid_client_key("dGhlIHNhbXBsZSBub25jZQ==="));
    CHECK(!ws::is_valid_client_key("dGhlIHNhbXBsZSBub25jZR==")); // non-zero pad bits
    CHECK(!ws::is_valid_client_key("dGhlIHNhbXBsZSBub25j!Q=="));
    CHECK(!ws::is_valid_client_key("AAAAAAAAAAAAAAAAAAAAAAAB")); // trailing pad bits
    CHECK(!ws::is_valid_client_key("________________________"));
    CHECK(ws::is_valid_client_key("AAAAAAAAAAAAAAAAAAAAAA=="));

    char accept[ws::kAcceptKeyChars + 1u] = {};
    CHECK_STATUS(ws::compute_accept_key(rfc_key,
                                        std::span<char>(accept, sizeof(accept))),
                 Status::Ok);
    CHECK(std::string_view(accept) == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    CHECK_EQ_INT(accept[ws::kAcceptKeyChars], '\0');
    CHECK_STATUS(ws::compute_accept_key("bad", std::span<char>(accept, sizeof(accept))),
                 Status::InvalidArg);
    char small[ws::kAcceptKeyChars] = {};
    CHECK_STATUS(ws::compute_accept_key(rfc_key, std::span<char>(small, sizeof(small))),
                 Status::InvalidArg);

    char key[ws::kClientKeyChars + 1u] = {};
    CHECK_STATUS(ws::generate_client_key(
                     std::span<char>(key, ws::kClientKeyChars)),
                 Status::InvalidArg);
    CHECK_STATUS(ws::generate_client_key(std::span<char>(key, sizeof(key))),
                 Status::Ok);
    CHECK_EQ_INT(key[ws::kClientKeyChars], '\0');
    const std::string_view key_view(key);
    CHECK_EQ_INT(key_view.size(), ws::kClientKeyChars);
    CHECK(ws::is_valid_client_key(key_view));
    char accept2[ws::kAcceptKeyChars + 1u] = {};
    CHECK_STATUS(ws::compute_accept_key(
                     key_view, std::span<char>(accept2, sizeof(accept2))),
                 Status::Ok);
    CHECK_EQ_INT(std::string_view(accept2).size(), ws::kAcceptKeyChars);

    CHECK(ws::is_control(ws::Opcode::Close));
    CHECK(ws::is_control(ws::Opcode::Ping));
    CHECK(ws::is_control(ws::Opcode::Pong));
    CHECK(!ws::is_control(ws::Opcode::Text));
    CHECK(!ws::is_control(ws::Opcode::Binary));
    CHECK(!ws::is_control(ws::Opcode::Continuation));
    CHECK(ws::is_known_opcode(0x0));
    CHECK(ws::is_known_opcode(0x2));
    CHECK(ws::is_known_opcode(0xA));
    CHECK(!ws::is_known_opcode(0x3));
    CHECK(!ws::is_known_opcode(0xB));

    CHECK(!ws::is_valid_close_code(999));
    CHECK(ws::is_valid_close_code(1000));
    CHECK(ws::is_valid_close_code(1014));
    CHECK(!ws::is_valid_close_code(1004));
    CHECK(!ws::is_valid_close_code(1005));
    CHECK(!ws::is_valid_close_code(1006));
    CHECK(!ws::is_valid_close_code(1015));
    CHECK(!ws::is_valid_close_code(2999));
    CHECK(ws::is_valid_close_code(3000));
    CHECK(ws::is_valid_close_code(4999));
    CHECK(!ws::is_valid_close_code(5000));
}

http::Request make_upgrade_request(bool with_upgrade = true,
                                   bool with_connection = true)
{
    http::Request req;
    req.method = http::Method::Get;
    req.target.assign("/ws");
    (void)req.headers.add("Host", "example.com");
    if (with_upgrade) {
        (void)req.headers.add("Upgrade", "websocket");
    }
    if (with_connection) {
        (void)req.headers.add("Connection", "Upgrade");
    }
    return req;
}

void test_http_upgrade()
{
    TestStream s = open_stream();
    s.feed("HTTP/1.1 101 Switching Protocols\r\n"
           "Upgrade: websocket\r\n"
           "Connection: Upgrade\r\n"
           "\r\n"
           "RAWBYTES");
    http::Client client(s, http::ClientOptions{1000, 1000, 0, true});
    const http::Request req = make_upgrade_request();
    http::Response resp;
    CHECK_STATUS(client.upgrade("example.com", 8080, req, resp), Status::Ok);
    CHECK_EQ_INT(resp.status, 101);
    CHECK(client.upgraded());
    CHECK(!client.reusable());
    CHECK(client.connection().has_buffered());
    char raw[16] = {};
    const Result<size_t> read = client.connection().read_some(
        std::span<uint8_t>(reinterpret_cast<uint8_t*>(raw), sizeof(raw)), 100);
    CHECK(read.ok());
    CHECK_EQ_INT(read.value(), 8);
    CHECK(std::string_view(raw, 8) == "RAWBYTES");

    http::Response resp2;
    CHECK_STATUS(client.request("example.com", 8080, req, resp2), Status::Busy);
    CHECK_STATUS(client.upgrade("example.com", 8080, req, resp2), Status::Busy);

    client.close();
    CHECK(!client.upgraded());
    CHECK(!s.is_open());
    CHECK(!client.upgraded());
}

void test_http_upgrade_validation()
{
    TestStream s = open_stream();
    http::Client client(s, http::ClientOptions{1000, 1000, 0, true});
    http::Response resp;

    http::Request bad = make_upgrade_request();
    bad.version = http::Version::Http10;
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    bad.body = bytes_of("x");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    bad.headers = http::Headers{};
    (void)bad.headers.add("Host", "example.com");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    (void)bad.headers.add("Host", "other.com");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    bad.headers.remove("host");
    (void)bad.headers.add("Host", "");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    (void)bad.headers.add("Content-Length", "0");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    (void)bad.headers.add("Transfer-Encoding", "chunked");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request(false, true);
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request(true, false);
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    (void)bad.headers.add("Upgrade", "websocket");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    bad.headers.remove("connection");
    (void)bad.headers.add("Connection", "keep-alive");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    bad.headers.set("Upgrade", "");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    bad = make_upgrade_request();
    bad.target.assign("ws");
    CHECK_STATUS(client.upgrade("example.com", 80, bad, resp), Status::InvalidArg);
    CHECK_EQ_INT(s.open_count, 0);

    const http::Request good = make_upgrade_request();
    CHECK_STATUS(client.upgrade("", 80, good, resp), Status::InvalidArg);
    CHECK_STATUS(client.upgrade("example.com", 0, good, resp), Status::InvalidArg);
    std::string long_host(COGITOR_HTTP_HOST_MAX + 1u, 'a');
    CHECK_STATUS(client.upgrade(long_host, 80, good, resp), Status::Full);
    CHECK_EQ_INT(s.open_count, 0);
}

void test_http_upgrade_responses()
{
    const http::Request req = make_upgrade_request();
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp), Status::Ok);
        CHECK_EQ_INT(resp.status, 200);
        CHECK(!client.upgraded());
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.1 101 Switching Protocols\r\n"
               "Upgrade: websocket\r\nConnection: Upgrade\r\n"
               "Content-Length: 0\r\n\r\n");
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp),
                     Status::ParseError);
        CHECK(!client.upgraded());
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.1 101 Switching Protocols\r\n"
               "Upgrade: websocket\r\nConnection: Upgrade\r\n"
               "Transfer-Encoding: chunked\r\n\r\n");
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp),
                     Status::ParseError);
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.0 101 Switching Protocols\r\n"
               "Upgrade: websocket\r\nConnection: Upgrade\r\n\r\n");
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp),
                     Status::ParseError);
        CHECK(!client.upgraded());
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 101 Switching Protocols\r\n"
               "Upgrade: websocket\r\nConnection: Upgrade\r\n\r\n");
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp), Status::Ok);
        CHECK_EQ_INT(resp.status, 101);
        CHECK(client.upgraded());
    }
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 101 Switching Protocols\r\n"
               "Upgrade: websocket\r\nConnection: Upgrade\r\n\r\n");
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp),
                     Status::ParseError);
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.feed("garbage\r\n\r\n");
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp),
                     Status::ParseError);
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.open_status = Status::IoError;
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp),
                     Status::IoError);
        CHECK(!client.upgraded());
    }
    {
        TestStream s = open_stream();
        s.write_ok = false;
        http::Client client(s);
        http::Response resp;
        CHECK_STATUS(client.upgrade("example.com", 80, req, resp),
                     Status::IoError);
        CHECK(!client.upgraded());
        CHECK(!s.is_open());
    }
}

void test_ws_frames()
{
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "hello"));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(msg.opcode == ws::Opcode::Text);
        CHECK(text_of(msg.payload) == "hello");
        CHECK(conn.is_open());
        CHECK(!conn.failed());
        CHECK(conn.failure() == Status::Ok);
        CHECK_EQ_INT(conn.close_code(), ws::close_code::NoStatus);
        CHECK(conn.close_reason().empty());
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Client);
        std::string binary("a\0b\xFF", 4u);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Binary), false,
                            binary));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(msg.opcode == ws::Opcode::Binary);
        CHECK(text_of(msg.payload) == binary);
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        CHECK_STATUS(conn.send_text("server"), Status::Ok);
        CHECK_STATUS(conn.send_binary(bytes_of("bin")), Status::Ok);
        CHECK_STATUS(conn.send_ping(bytes_of("p")), Status::Ok);
        CHECK_STATUS(conn.send_pong({}), Status::Ok);
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 4);
        if (frames.size() == 4u) {
            CHECK(!frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Text));
            CHECK(frames[0].payload == "server");
            CHECK(frames[1].opcode == static_cast<uint8_t>(ws::Opcode::Binary));
            CHECK(frames[1].payload == "bin");
            CHECK(frames[2].opcode == static_cast<uint8_t>(ws::Opcode::Ping));
            CHECK(frames[2].len_code == 1u);
            CHECK(frames[2].payload == "p");
            CHECK(frames[3].opcode == static_cast<uint8_t>(ws::Opcode::Pong));
            CHECK(frames[3].len_code == 0u);
            CHECK(frames[3].payload.empty());
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Client);
        CHECK_STATUS(conn.send_text("client"), Status::Ok);
        CHECK_STATUS(conn.send_ping(bytes_of("pp")), Status::Ok);
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 2);
        if (frames.size() == 2u) {
            CHECK(frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Text));
            CHECK(frames[0].payload == "client");
            CHECK(frames[1].masked);
            CHECK(frames[1].opcode == static_cast<uint8_t>(ws::Opcode::Ping));
            CHECK(frames[1].payload == "pp");
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        const std::array<size_t, 4> sizes = {0, 125, 126, 300};
        for (size_t i = 0; i < sizes.size(); ++i) {
            const std::string payload(sizes[i], static_cast<char>('A' + i));
            CHECK_STATUS(server.send_binary(bytes_of(payload)), Status::Ok);
        }
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), sizes.size());
        if (frames.size() == sizes.size()) {
            for (size_t i = 0; i < sizes.size(); ++i) {
                CHECK(!frames[i].masked);
                CHECK_EQ_INT(frames[i].payload.size(), sizes[i]);
                CHECK(frames[i].payload ==
                      std::string(sizes[i], static_cast<char>('A' + i)));
            }
            CHECK(frames[0].len_code == 0u);
            CHECK(frames[1].len_code == 125u);
            CHECK(frames[2].len_code == 126u);
            CHECK(frames[3].len_code == 126u);
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        const std::array<size_t, 4> sizes = {0, 125, 126, 300};
        std::string rx;
        std::vector<std::string> payloads;
        for (size_t i = 0; i < sizes.size(); ++i) {
            payloads.emplace_back(sizes[i], static_cast<char>('a' + i));
            rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Binary),
                                   true, payloads.back()));
        }
        s.feed(rx);
        for (size_t i = 0; i < sizes.size(); ++i) {
            ws::MessageView msg;
            CHECK_STATUS(server.receive(msg, 100), Status::Ok);
            CHECK(msg.opcode == ws::Opcode::Binary);
            CHECK(text_of(msg.payload) == payloads[i]);
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection client(hc, ws::Role::Client);
        std::string big(65536u, '\0');
        for (size_t i = 0; i < big.size(); ++i) {
            big[i] = static_cast<char>(i & 0xFFu);
        }
        CHECK_STATUS(client.send_binary(bytes_of(big)), Status::Ok);
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (frames.size() == 1u) {
            CHECK(frames[0].masked);
            CHECK(frames[0].len_code == 127u);
            CHECK_EQ_INT(frames[0].payload.size(), big.size());
            CHECK(frames[0].payload == big);
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        std::string max_payload(COGITOR_WS_MAX_MESSAGE, 'm');
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            max_payload));
        ws::MessageView msg;
        CHECK_STATUS(server.receive(msg, 100), Status::Ok);
        CHECK(text_of(msg.payload) == max_payload);
    }
}

void test_ws_fragmentation_and_events()
{
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        std::string rx;
        rx.append(encode_frame(false, static_cast<uint8_t>(ws::Opcode::Text), true,
                               "he"));
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Ping), true,
                               "p1"));
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Pong), true,
                               "ignored"));
        rx.append(encode_frame(false, static_cast<uint8_t>(ws::Opcode::Continuation),
                               true, "ll"));
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Continuation),
                               true, "o"));
        s.feed(rx);
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(msg.opcode == ws::Opcode::Text);
        CHECK(text_of(msg.payload) == "hello");
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(!frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Pong));
            CHECK(frames[0].payload == "p1");
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Client);
        std::string rx;
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Ping), false,
                               "px"));
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), false,
                               "after"));
        s.feed(rx);
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(msg.opcode == ws::Opcode::Text);
        CHECK(text_of(msg.payload) == "after");
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Pong));
            CHECK(frames[0].payload == "px");
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        const std::string first("\xC3", 1u);
        const std::string second("\xA9", 1u);
        s.feed(encode_frame(false, static_cast<uint8_t>(ws::Opcode::Text), true,
                            first) +
               encode_frame(true, static_cast<uint8_t>(ws::Opcode::Continuation),
                            true, second));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(msg.opcode == ws::Opcode::Text);
        CHECK(text_of(msg.payload) == "\xC3\xA9");
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        s.feed(encode_frame(false, static_cast<uint8_t>(ws::Opcode::Binary), true,
                            "") +
               encode_frame(true, static_cast<uint8_t>(ws::Opcode::Continuation),
                            true, ""));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(msg.opcode == ws::Opcode::Binary);
        CHECK(msg.payload.empty());
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "one") +
               encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "two"));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(text_of(msg.payload) == "one");
        CHECK_STATUS(conn.receive(msg, 100), Status::Ok);
        CHECK(text_of(msg.payload) == "two");
    }
}

void expect_ws_protocol_error(const std::string& rx, uint16_t close_code,
                              Status expected)
{
    TestStream s = open_stream();
    http::Connection hc(s);
    ws::Connection conn(hc, ws::Role::Server);
    s.feed(rx);
    ws::MessageView msg;
    const Status got = conn.receive(msg, 100);
    CHECK_STATUS(got, expected);
    CHECK(conn.failed());
    CHECK(conn.failure() == expected);
    CHECK(!conn.is_open());
    CHECK(!s.is_open());
    const std::vector<ParsedFrame> frames = parse_frames(s.tx);
    CHECK_EQ_INT(frames.size(), 1);
    if (!frames.empty()) {
        CHECK(!frames[0].masked);
        CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Close));
        CHECK_EQ_INT(frame_close_code(frames[0]), close_code);
        CHECK_EQ_INT(frames[0].payload.size(), 2);
    }
}

void test_ws_protocol_errors()
{
    const uint8_t mask[4] = {0x11, 0x22, 0x33, 0x44};
    auto raw_masked = [&](uint8_t b0, uint8_t b1, std::string_view body = {}) {
        std::string out;
        out.push_back(static_cast<char>(b0));
        out.push_back(static_cast<char>(b1));
        for (uint8_t b : mask) {
            out.push_back(static_cast<char>(b));
        }
        out.append(body);
        return out;
    };

    // RSV1/RSV2/RSV3 set.
    expect_ws_protocol_error(raw_masked(0xC1, 0x80), ws::close_code::ProtocolError,
                             Status::ParseError);
    expect_ws_protocol_error(raw_masked(0xA1, 0x80), ws::close_code::ProtocolError,
                             Status::ParseError);
    expect_ws_protocol_error(raw_masked(0x91, 0x80), ws::close_code::ProtocolError,
                             Status::ParseError);
    // Unknown opcodes.
    expect_ws_protocol_error(raw_masked(0x83, 0x80), ws::close_code::ProtocolError,
                             Status::ParseError);
    expect_ws_protocol_error(raw_masked(0x8B, 0x80), ws::close_code::ProtocolError,
                             Status::ParseError);
    // Mask mismatch for server role.
    expect_ws_protocol_error(
        encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), false, "x"),
        ws::close_code::ProtocolError, Status::ParseError);
    // Non-canonical 16-bit length encoding for 125.
    {
        std::string frame;
        frame.push_back(static_cast<char>(0x81));
        frame.push_back(static_cast<char>(0xFE));
        frame.push_back(0x00);
        frame.push_back(0x7D);
        expect_ws_protocol_error(frame, ws::close_code::ProtocolError,
                                 Status::ParseError);
    }
    // Non-canonical 64-bit length encoding for 65535.
    {
        std::string frame;
        frame.push_back(static_cast<char>(0x81));
        frame.push_back(static_cast<char>(0xFF));
        frame.append("\x00\x00\x00\x00\x00\x00\xFF\xFF", 8u);
        frame.append(4u, '\0');
        expect_ws_protocol_error(frame, ws::close_code::ProtocolError,
                                 Status::ParseError);
    }
    // 64-bit length with MSB set.
    {
        std::string frame;
        frame.push_back(static_cast<char>(0x82));
        frame.push_back(static_cast<char>(0xFF));
        frame.append("\x80\x00\x00\x00\x00\x01\x00\x00", 8u);
        frame.append(4u, '\0');
        expect_ws_protocol_error(frame, ws::close_code::ProtocolError,
                                 Status::ParseError);
    }
    // Fragmented control frame and oversized control frame.
    expect_ws_protocol_error(
        raw_masked(0x09, 0x80), ws::close_code::ProtocolError,
        Status::ParseError);
    expect_ws_protocol_error(raw_masked(0x89, 0xFE), ws::close_code::ProtocolError,
                             Status::ParseError);
    // Continuation without a fragmented message.
    expect_ws_protocol_error(
        encode_frame(true, static_cast<uint8_t>(ws::Opcode::Continuation), true,
                     "x"),
        ws::close_code::ProtocolError, Status::ParseError);
    // New data frame while a fragmented message is active.
    {
        std::string rx = encode_frame(false, static_cast<uint8_t>(ws::Opcode::Text),
                                      true, "a");
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                               "b"));
        expect_ws_protocol_error(rx, ws::close_code::ProtocolError,
                                 Status::ParseError);
    }
    // Single frame over COGITOR_WS_MAX_MESSAGE.
    {
        const std::string big(COGITOR_WS_MAX_MESSAGE + 1u, 'b');
        expect_ws_protocol_error(
            encode_frame(true, static_cast<uint8_t>(ws::Opcode::Binary), true, big),
            ws::close_code::MessageTooBig, Status::Full);
    }
    // Fragmented cumulative overflow.
    {
        const std::string first(COGITOR_WS_MAX_MESSAGE - 424u, 'a');
        const std::string second(425u, 'b');
        std::string rx = encode_frame(false, static_cast<uint8_t>(ws::Opcode::Binary),
                                      true, first);
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Continuation),
                               true, second));
        expect_ws_protocol_error(rx, ws::close_code::MessageTooBig, Status::Full);
    }
    // Invalid UTF-8 payloads.
    expect_ws_protocol_error(
        encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                     std::string("\xC3\x28", 2u)),
        ws::close_code::InvalidPayload, Status::ParseError);
    expect_ws_protocol_error(
        encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                     std::string("\xC0\xAF", 2u)),
        ws::close_code::InvalidPayload, Status::ParseError);
    expect_ws_protocol_error(
        encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                     std::string("\xED\xA0\x80", 3u)),
        ws::close_code::InvalidPayload, Status::ParseError);
    expect_ws_protocol_error(
        encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                     std::string("\xF4\x90\x80\x80", 4u)),
        ws::close_code::InvalidPayload, Status::ParseError);
    expect_ws_protocol_error(
        encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                     std::string("\xE2\x82", 2u)),
        ws::close_code::InvalidPayload, Status::ParseError);
    // Invalid UTF-8 assembled across fragments.
    {
        std::string rx = encode_frame(false, static_cast<uint8_t>(ws::Opcode::Text),
                                      true, std::string("\xC3", 1u));
        rx.append(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Continuation),
                               true, std::string("\x28", 1u)));
        expect_ws_protocol_error(rx, ws::close_code::InvalidPayload,
                                 Status::ParseError);
    }
    // Mask mismatch for client role.
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Client);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "x"));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::ParseError);
        CHECK(conn.failed());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Close));
            CHECK_EQ_INT(frame_close_code(frames[0]), ws::close_code::ProtocolError);
        }
    }
}

void test_ws_close_handshake()
{
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), true,
                            close_payload(ws::close_code::Normal, "bye")));
        ws::MessageView msg;
        CHECK_STATUS(server.receive(msg, 100), Status::Closed);
        CHECK(server.close_received());
        CHECK(server.close_sent());
        CHECK_EQ_INT(server.close_code(), 1000);
        CHECK(server.close_reason() == "bye");
        CHECK(!server.is_open());
        CHECK(!server.failed());
        CHECK(server.failure() == Status::Ok);
        CHECK(!s.is_open());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(!frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Close));
            CHECK(frames[0].payload == close_payload(1000, "bye"));
        }
        ws::MessageView again;
        CHECK_STATUS(server.receive(again, 100), Status::Closed);
        CHECK_STATUS(server.send_text("x"), Status::Closed);
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection client(hc, ws::Role::Client);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), false,
                            ""));
        ws::MessageView msg;
        CHECK_STATUS(client.receive(msg, 100), Status::Closed);
        CHECK_EQ_INT(client.close_code(), ws::close_code::NoStatus);
        CHECK(client.close_reason().empty());
        CHECK(client.close_received());
        CHECK(client.close_sent());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Close));
            CHECK(frames[0].payload.empty());
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        CHECK_STATUS(server.send_close(ws::close_code::GoingAway, "out"),
                     Status::Ok);
        CHECK(server.close_sent());
        CHECK(!server.close_received());
        CHECK_EQ_INT(server.close_code(), ws::close_code::GoingAway);
        CHECK(server.close_reason() == "out");
        CHECK_STATUS(server.send_text("x"), Status::Closed);
        CHECK_STATUS(server.send_close(), Status::Closed);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), true,
                            close_payload(ws::close_code::GoingAway, "out")));
        ws::MessageView msg;
        CHECK_STATUS(server.receive(msg, 100), Status::Closed);
        CHECK(server.close_received());
        CHECK(server.close_sent());
        CHECK(!s.is_open());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(frames[0].payload == close_payload(1001, "out"));
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        const std::string reason(123u, 'r');
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), true,
                            close_payload(3000, reason)));
        ws::MessageView msg;
        CHECK_STATUS(server.receive(msg, 100), Status::Closed);
        CHECK_EQ_INT(server.close_code(), 3000);
        CHECK(server.close_reason() == reason);
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        CHECK_STATUS(server.send_close(4999, std::string(COGITOR_WS_CLOSE_REASON_MAX, 'z')),
                     Status::Ok);
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK_EQ_INT(frame_close_code(frames[0]), 4999);
            CHECK_EQ_INT(frames[0].payload.size(), 2u + COGITOR_WS_CLOSE_REASON_MAX);
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection server(hc, ws::Role::Server);
        CHECK_STATUS(server.send_close_empty(), Status::Ok);
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Close));
            CHECK(frames[0].payload.empty());
        }
        CHECK_EQ_INT(server.close_code(), ws::close_code::NoStatus);
    }

    // Invalid incoming close frames.
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), true,
                            "x"));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::ParseError);
        CHECK(conn.failed());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK_EQ_INT(frame_close_code(frames[0]), ws::close_code::ProtocolError);
        }
    }
    const std::array<uint16_t, 6> bad_codes = {999, 1004, 1005, 1006, 1015, 5000};
    for (uint16_t code : bad_codes) {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), true,
                            close_payload(code)));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::ParseError);
        CHECK(conn.failed());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK_EQ_INT(frame_close_code(frames[0]), ws::close_code::ProtocolError);
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), true,
                            close_payload(1000, "\xE2\x28\xA1")));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::ParseError);
        CHECK(conn.failed());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK_EQ_INT(frame_close_code(frames[0]), ws::close_code::InvalidPayload);
        }
    }

    // Outgoing validation and failed-state behavior.
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        const std::array<uint16_t, 6> invalid = {999, 1004, 1005, 1006, 1015, 5000};
        for (uint16_t code : invalid) {
            CHECK_STATUS(conn.send_close(code), Status::InvalidArg);
        }
        CHECK_STATUS(conn.send_close(1000, std::string(124u, 'r')), Status::InvalidArg);
        CHECK_STATUS(conn.send_close(1000, std::string("\xE2\x28\xA1", 3u)),
                     Status::InvalidArg);
        CHECK_STATUS(conn.send_text(std::string("\xFF", 1u)), Status::InvalidArg);
        CHECK_STATUS(conn.send_ping(bytes_of(std::string(126u, 'p'))),
                     Status::InvalidArg);
        CHECK_STATUS(conn.send_pong(bytes_of(std::string(126u, 'p'))),
                     Status::InvalidArg);
        CHECK(s.tx.empty());
        CHECK(conn.is_open());
    }
    {
        TestStream s = open_stream();
        s.write_ok = false;
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server);
        CHECK_STATUS(conn.send_text("x"), Status::IoError);
        CHECK(conn.failed());
        CHECK(conn.failure() == Status::IoError);
        CHECK(!conn.is_open());
        CHECK(!s.is_open());
        CHECK_STATUS(conn.send_text("y"), Status::Closed);
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 100), Status::IoError);
    }
}

void test_ws_timeouts_and_transport()
{
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server, 50);
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 50), Status::Timeout);
        CHECK(conn.is_open());
        CHECK(!conn.failed());
        CHECK(s.tx.empty());
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "later"));
        CHECK_STATUS(conn.receive(msg, 50), Status::Ok);
        CHECK(text_of(msg.payload) == "later");
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server, 50);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Ping), true,
                            "hb"));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 50), Status::Timeout);
        CHECK(conn.is_open());
        const std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 1);
        if (!frames.empty()) {
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Pong));
            CHECK(frames[0].payload == "hb");
        }
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server, 50);
        s.feed(std::string("\x81", 1u));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 50), Status::Timeout);
        CHECK(conn.failed());
        CHECK(conn.failure() == Status::Timeout);
        CHECK(!conn.is_open());
        CHECK(!s.is_open());
        CHECK(s.tx.empty());
        CHECK_STATUS(conn.send_text("x"), Status::Closed);
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server, 50);
        std::string partial = encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text),
                                           true, "hello");
        s.feed(std::string_view(partial).substr(0, partial.size() - 3u));
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 50), Status::Timeout);
        CHECK(conn.failed());
        CHECK(conn.failure() == Status::Timeout);
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.eof = true;
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server, 50);
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 50), Status::Closed);
        CHECK(conn.failed());
        CHECK(conn.failure() == Status::Closed);
        CHECK(!conn.is_open());
        CHECK(!s.is_open());
        CHECK(s.tx.empty());
    }
    {
        TestStream s = open_stream();
        http::Connection hc(s);
        ws::Connection conn(hc, ws::Role::Server, 50);
        ws::MessageView msg;
        CHECK_STATUS(conn.receive(msg, 50), Status::Timeout);
        conn.reset();
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "ok"));
        CHECK_STATUS(conn.receive(msg, 50), Status::Ok);
        CHECK(text_of(msg.payload) == "ok");
    }
}

struct ClientBadCase {
    std::string version = "HTTP/1.1";
    uint16_t status = 101;
    std::string reason = "Switching Protocols";
    bool include_upgrade = true;
    std::string upgrade_value = "websocket";
    bool include_connection = true;
    std::string connection_value = "Upgrade";
    int accept_mode = 0;
    std::string extra;
};

void expect_ws_connect_error(const ClientBadCase& bad, Status expected,
                             std::string_view subprotocol = {})
{
    TestStream s = open_stream();
    s.auto_upgrade_response = true;
    s.response_version = bad.version;
    s.response_status = bad.status;
    s.response_reason = bad.reason;
    s.include_upgrade = bad.include_upgrade;
    s.upgrade_value = bad.upgrade_value;
    s.include_connection = bad.include_connection;
    s.connection_value = bad.connection_value;
    s.accept_mode = bad.accept_mode;
    s.response_extra = bad.extra;
    ws::WebSocketClient client(s);
    CHECK_STATUS(client.connect("example.com", 80, "/ws", nullptr, subprotocol),
                 expected);
    CHECK(!client.connected());
    CHECK(!client.is_open());
    CHECK(!s.is_open());
}

void test_ws_client_handshake()
{
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        ws::WebSocketClient client(s);
        CHECK(!client.connected());
        ws::MessageView msg;
        CHECK_STATUS(client.receive(msg, 10), Status::Closed);
        CHECK_STATUS(client.send_text("x"), Status::Closed);

        http::Headers extra;
        CHECK_STATUS(extra.add("Authorization", "Bearer t"), Status::Ok);
        CHECK_STATUS(extra.add("X-Test", "1"), Status::Ok);
        CHECK_STATUS(client.connect("example.com", 8080, "/chat?x=1", &extra, "chat"),
                     Status::Ok);
        CHECK(client.connected());
        CHECK(client.is_open());
        CHECK(client.failure() == Status::Ok);
        CHECK_EQ_INT(s.open_count, 1);
        CHECK(s.opened_host == "example.com");
        CHECK_EQ_INT(s.opened_port, 8080);
        CHECK(starts_with(s.tx, "GET /chat?x=1 HTTP/1.1\r\n"));
        const size_t head_end = s.tx.find("\r\n\r\n");
        CHECK(head_end != std::string::npos);
        const std::string_view head(s.tx.data(), head_end + 4u);
        CHECK(header_value(head, "Host") == "example.com:8080");
        CHECK(header_value(head, "Upgrade") == "websocket");
        CHECK(header_value(head, "Connection") == "Upgrade");
        CHECK(header_value(head, "Sec-WebSocket-Version") == "13");
        CHECK(header_value(head, "Sec-WebSocket-Protocol") == "chat");
        CHECK(header_value(head, "Authorization") == "Bearer t");
        CHECK(header_value(head, "X-Test") == "1");
        const std::string key = header_value(head, "Sec-WebSocket-Key");
        CHECK_EQ_INT(key.size(), ws::kClientKeyChars);
        CHECK(ws::is_valid_client_key(key));
        CHECK_EQ_INT(header_value(head, "Upgrade").size(), 9);

        s.clear_tx();
        CHECK_STATUS(client.send_text("hi"), Status::Ok);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Ping), false,
                            "p") +
               encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), false,
                            "server"));
        CHECK_STATUS(client.receive(msg, 100), Status::Ok);
        CHECK(msg.opcode == ws::Opcode::Text);
        CHECK(text_of(msg.payload) == "server");
        std::vector<ParsedFrame> frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 2);
        if (frames.size() == 2u) {
            CHECK(frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Text));
            CHECK(frames[0].payload == "hi");
            CHECK(frames[1].masked);
            CHECK(frames[1].opcode == static_cast<uint8_t>(ws::Opcode::Pong));
            CHECK(frames[1].payload == "p");
        }

        s.clear_tx();
        CHECK_STATUS(client.send_binary(bytes_of("bin")), Status::Ok);
        CHECK_STATUS(client.send_ping(bytes_of("pi")), Status::Ok);
        CHECK_STATUS(client.send_pong(bytes_of("po")), Status::Ok);
        CHECK_STATUS(client.send_close(1000, "bye"), Status::Ok);
        CHECK(client.close_sent());
        CHECK(!client.close_received());
        CHECK_STATUS(client.send_text("nope"), Status::Closed);
        frames = parse_frames(s.tx);
        CHECK_EQ_INT(frames.size(), 4);
        if (frames.size() == 4u) {
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Binary));
            CHECK(frames[0].payload == "bin");
            CHECK(frames[1].opcode == static_cast<uint8_t>(ws::Opcode::Ping));
            CHECK(frames[2].opcode == static_cast<uint8_t>(ws::Opcode::Pong));
            CHECK(frames[3].opcode == static_cast<uint8_t>(ws::Opcode::Close));
            CHECK_EQ_INT(frame_close_code(frames[3]), 1000);
            CHECK(frames[3].payload == close_payload(1000, "bye"));
        }
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), false,
                            close_payload(1000, "bye")));
        CHECK_STATUS(client.receive(msg, 100), Status::Closed);
        CHECK(client.close_received());
        CHECK(client.close_code() == 1000);
        CHECK(client.close_reason() == "bye");
        CHECK(!client.connected());
        CHECK(!client.is_open());
        CHECK(!client.failed());
        CHECK(client.failure() == Status::Ok);
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 80, "/ws"), Status::Ok);
        s.clear_tx();
        CHECK_STATUS(client.send_close(), Status::Ok);
        s.feed(encode_frame(true, static_cast<uint8_t>(ws::Opcode::Close), false,
                            close_payload(1000)));
        ws::MessageView msg;
        CHECK_STATUS(client.receive(msg, 100), Status::Closed);
        CHECK(!client.connected());
        client.close();
        CHECK(!client.is_open());
        CHECK_STATUS(client.receive(msg, 100), Status::Closed);
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("::1", 9000, "/v6"), Status::Ok);
        CHECK(starts_with(s.tx, "GET /v6 HTTP/1.1\r\n"));
        CHECK(header_value(s.tx, "Host") == "[::1]:9000");
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("[::1]", 9000, "/v6"), Status::Ok);
        CHECK(header_value(s.tx, "Host") == "[::1]:9000");
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        s.response_extra = "Sec-WebSocket-Protocol: chat\r\n";
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 80, "/ws", nullptr, "chat"),
                     Status::Ok);
        CHECK(client.connected());
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        http::Headers later;
        CHECK_STATUS(later.add("X-Later", "1"), Status::Ok);
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 443, "/s", &later), Status::Ok);
        CHECK(header_value(s.tx, "X-Later") == "1");
    }
}

void test_ws_client_handshake_errors()
{
    {
        TestStream s = open_stream();
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("", 80, "/ws"), Status::InvalidArg);
        CHECK_STATUS(client.connect("bad host", 80, "/ws"), Status::InvalidArg);
        CHECK_STATUS(client.connect("a/b", 80, "/ws"), Status::InvalidArg);
        CHECK_STATUS(client.connect("a@b", 80, "/ws"), Status::InvalidArg);
        CHECK_STATUS(client.connect("[::1", 80, "/ws"), Status::InvalidArg);
        CHECK_STATUS(client.connect("example.com", 0, "/ws"), Status::InvalidArg);
        CHECK_STATUS(client.connect("example.com", 80, ""), Status::InvalidArg);
        CHECK_STATUS(client.connect("example.com", 80, "ws"), Status::InvalidArg);
        CHECK_STATUS(client.connect("example.com", 80, "/bad space"), Status::InvalidArg);
        CHECK_STATUS(client.connect("example.com", 80,
                                    std::string(COGITOR_HTTP_MAX_TARGET + 1u, '/')),
                     Status::Full);
        CHECK_STATUS(client.connect("example.com", 80, "/ws", nullptr, "bad token"),
                     Status::InvalidArg);
        std::string long_host(COGITOR_HTTP_HOST_MAX + 1u, 'a');
        CHECK_STATUS(client.connect(long_host, 65535, "/ws"), Status::Full);
        CHECK_EQ_INT(s.open_count, 0);

        const std::array<std::string_view, 10> reserved = {
            "Host", "upgrade", "Connection", "Sec-WebSocket-Key",
            "SEC-WEBSOCKET-VERSION", "Sec-WebSocket-Protocol",
            "sec-websocket-extensions", "Content-Length", "Transfer-Encoding",
            "host",
        };
        for (std::string_view name : reserved) {
            http::Headers extra;
            const Status st = extra.add(name, "x");
            if (st != Status::Ok) {
                continue;
            }
            CHECK_STATUS(client.connect("example.com", 80, "/ws", &extra),
                         Status::InvalidArg);
        }
        http::Headers invalid;
        CHECK_STATUS(invalid.add("X-Test", "ok"), Status::Ok);
        CHECK_EQ_INT(s.open_count, 0);
    }
    {
        TestStream s = open_stream();
        s.open_status = Status::IoError;
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 80, "/ws"), Status::IoError);
        CHECK(!client.connected());
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        s.write_ok = false;
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 80, "/ws"), Status::IoError);
        CHECK(!client.connected());
    }
    {
        TestStream s = open_stream();
        s.read_error = Status::IoError;
        s.feed("HTTP/1.1 101");
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 80, "/ws"), Status::IoError);
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.feed("not http\r\n\r\n");
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 80, "/ws"), Status::ParseError);
        CHECK(!s.is_open());
    }

    {
        ClientBadCase bad;
        bad.status = 200;
        bad.reason = "OK";
        expect_ws_connect_error(bad, Status::Unsupported);
    }
    {
        ClientBadCase bad;
        bad.version = "HTTP/1.0";
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.include_upgrade = false;
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.upgrade_value = "h2c";
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.include_connection = false;
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.connection_value = "keep-alive";
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.accept_mode = 1;
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.accept_mode = 2;
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.accept_mode = 3;
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.extra = "Sec-WebSocket-Extensions: permessage-deflate\r\n";
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.extra = "Sec-WebSocket-Protocol: chat\r\n";
        expect_ws_connect_error(bad, Status::ParseError);
    }
    {
        ClientBadCase bad;
        bad.extra = "Sec-WebSocket-Protocol: other\r\n";
        expect_ws_connect_error(bad, Status::ParseError, "chat");
    }
    {
        ClientBadCase bad;
        bad.extra = "Sec-WebSocket-Protocol: chat\r\nSec-WebSocket-Protocol: chat\r\n";
        expect_ws_connect_error(bad, Status::ParseError, "chat");
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = true;
        s.response_extra = "Content-Length: 0\r\n";
        ws::WebSocketClient client(s);
        CHECK_STATUS(client.connect("example.com", 80, "/ws"), Status::ParseError);
        CHECK(!client.connected());
        CHECK(!s.is_open());
    }
}

struct WsEchoHandler {
    int calls = 0;
    int frame_ok = 0;
    bool close_explicit = false;
    std::string path;

    void on_socket(ws::Connection& conn, const http::Request& req) noexcept
    {
        ++calls;
        path.assign(req.path());
        ws::MessageView msg;
        if (conn.receive(msg, 100) == Status::Ok) {
            ++frame_ok;
            std::string reply = "echo:";
            reply.append(reinterpret_cast<const char*>(msg.payload.data()),
                         msg.payload.size());
            (void)conn.send_text(reply);
        }
        if (close_explicit) {
            (void)conn.send_close(ws::close_code::GoingAway, "bye");
        }
    }
};

std::string ws_request(std::string_view method = "GET",
                       std::string_view target = "/ws",
                       std::string_view version = "HTTP/1.1",
                       std::string_view extra = {},
                       bool with_host = true,
                       std::string_view upgrade = "Upgrade: websocket\r\n",
                       std::string_view connection = "Connection: Upgrade\r\n",
                       std::string_view key = "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n",
                       std::string_view ws_version = "Sec-WebSocket-Version: 13\r\n")
{
    std::string out;
    out.append(method);
    out.push_back(' ');
    out.append(target);
    out.push_back(' ');
    out.append(version);
    out.append("\r\n");
    if (with_host) {
        out.append("Host: example.com\r\n");
    }
    out.append(upgrade);
    out.append(connection);
    out.append(key);
    out.append(ws_version);
    out.append(extra);
    out.append("\r\n");
    return out;
}

struct WsServerFixture {
    WsEchoHandler echo;
    ws::WebSocketServer ws;
    http::Server server;

    WsServerFixture()
        : ws(cogitor::bind<&WsEchoHandler::on_socket>(&echo))
    {
        (void)server.add_route(http::Method::Get, "/ws",
                               cogitor::bind<&ws::WebSocketServer::on_request>(&ws));
    }
};

void expect_ws_rejected(WsServerFixture& fx, const std::string& request,
                        std::string_view status_line, std::string_view extra = {})
{
    TestStream s = open_stream();
    s.feed(request);
    CHECK_STATUS(fx.server.handle_connection(s), Status::Ok);
    CHECK(starts_with(s.tx, "HTTP/1."));
    CHECK(contains(s.tx, status_line));
    if (!extra.empty()) {
        CHECK(contains(s.tx, extra));
    }
    CHECK_EQ_INT(fx.echo.calls, 0);
    CHECK(!contains(s.tx, "101 Switching Protocols"));
    CHECK(!s.is_open());
}

void test_ws_server_handshake()
{
    {
        WsServerFixture fx;
        TestStream s = open_stream();
        s.feed(ws_request() +
               encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "hi"));
        CHECK_STATUS(fx.server.handle_connection(s), Status::Ok);
        CHECK_EQ_INT(fx.echo.calls, 1);
        CHECK_EQ_INT(fx.echo.frame_ok, 1);
        CHECK(fx.echo.path == "/ws");
        CHECK(starts_with(s.tx, "HTTP/1.1 101 Switching Protocols\r\n"));
        const size_t head_end = s.tx.find("\r\n\r\n");
        CHECK(head_end != std::string::npos);
        const std::string_view head(s.tx.data(), head_end + 4u);
        CHECK(header_value(head, "Upgrade") == "websocket");
        CHECK(header_value(head, "Connection") == "Upgrade");
        CHECK(header_value(head, "Sec-WebSocket-Accept") ==
              accept_for("dGhlIHNhbXBsZSBub25jZQ=="));
        CHECK(header_value(head, "Sec-WebSocket-Accept") ==
              "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
        const std::vector<ParsedFrame> frames =
            parse_frames(s.tx, head_end + 4u);
        CHECK_EQ_INT(frames.size(), 2);
        if (frames.size() == 2u) {
            CHECK(!frames[0].masked);
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Text));
            CHECK(frames[0].payload == "echo:hi");
            CHECK(!frames[1].masked);
            CHECK(frames[1].opcode == static_cast<uint8_t>(ws::Opcode::Close));
            CHECK_EQ_INT(frame_close_code(frames[1]), ws::close_code::Normal);
        }
        CHECK(!s.is_open());
        CHECK(s.close_count >= 1);
    }
    {
        WsServerFixture fx;
        fx.echo.close_explicit = true;
        TestStream s = open_stream();
        s.feed(ws_request("GET", "/ws?x=1") +
               encode_frame(true, static_cast<uint8_t>(ws::Opcode::Text), true,
                            "x") +
               "GET /ws HTTP/1.1\r\nHost: example.com\r\n\r\n");
        CHECK_STATUS(fx.server.handle_connection(s), Status::Ok);
        CHECK_EQ_INT(fx.echo.calls, 1);
        CHECK(fx.echo.path == "/ws");
        CHECK(starts_with(s.tx, "HTTP/1.1 101 Switching Protocols\r\n"));
        const size_t head_end = s.tx.find("\r\n\r\n");
        CHECK(head_end != std::string::npos);
        const std::vector<ParsedFrame> frames =
            parse_frames(s.tx, head_end + 4u);
        CHECK_EQ_INT(frames.size(), 2);
        if (frames.size() == 2u) {
            CHECK(frames[0].opcode == static_cast<uint8_t>(ws::Opcode::Text));
            CHECK(frames[0].payload == "echo:x");
            CHECK(frames[1].opcode == static_cast<uint8_t>(ws::Opcode::Close));
            CHECK_EQ_INT(frame_close_code(frames[1]), ws::close_code::GoingAway);
            CHECK(frames[1].payload == close_payload(1001, "bye"));
        }
    }
    {
        WsServerFixture fx;
        TestStream s = open_stream();
        s.feed(ws_request("GET", "/ws", "HTTP/1.1",
                          "Sec-WebSocket-Protocol: chat\r\n"));
        CHECK_STATUS(fx.server.handle_connection(s), Status::Ok);
        CHECK_EQ_INT(fx.echo.calls, 1);
        CHECK(starts_with(s.tx, "HTTP/1.1 101 Switching Protocols\r\n"));
        CHECK(!contains(s.tx, "Sec-WebSocket-Protocol"));
    }

    {
        WsServerFixture fx;
        expect_ws_rejected(fx, ws_request("POST"), "405 Method Not Allowed",
                           "Allow: GET, HEAD\r\n");
    }
    {
        WsServerFixture fx;
        (void)fx.server.add_route(http::Method::Post, "/ws",
                                  cogitor::bind<&ws::WebSocketServer::on_request>(
                                      &fx.ws));
        expect_ws_rejected(fx, ws_request("POST"), "405 Method Not Allowed",
                           "Allow: GET\r\n");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx, ws_request("HEAD"), "405 Method Not Allowed",
                           "Allow: GET\r\n");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx, ws_request("GET", "/ws", "HTTP/1.0"),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, false, {},
                                      {}, {}, {}),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        std::string req = ws_request();
        req = "GET /ws HTTP/1.1\r\nHost: a\r\nHost: b\r\n" + req.substr(req.find("Upgrade:"));
        expect_ws_rejected(fx, req, "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1",
                                      "Content-Length: 1\r\n") + "x",
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx, ws_request("GET", "/ws", "HTTP/1.1", {}, true, {}),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true,
                                      "Upgrade: h2c\r\n"),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {},
                                      true, "Upgrade: websocket\r\nUpgrade: websocket\r\n"),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, {},
                                      "Connection: keep-alive\r\n"),
                           "400 Bad Request");
    }
    const std::string_view kUpgrade = "Upgrade: websocket\r\n";
    const std::string_view kConn = "Connection: Upgrade\r\n";
    const std::string_view kKey = "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n";
    const std::string_view kVer = "Sec-WebSocket-Version: 13\r\n";
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, kUpgrade,
                                      kConn, kKey, "Sec-WebSocket-Version: 8\r\n"),
                           "426 Upgrade Required", "Sec-WebSocket-Version: 13\r\n");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, kUpgrade,
                                      kConn, kKey, {}),
                           "426 Upgrade Required", "Sec-WebSocket-Version: 13\r\n");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, kUpgrade,
                                      kConn, kKey,
                                      "Sec-WebSocket-Version: 13\r\n"
                                      "Sec-WebSocket-Version: 13\r\n"),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, kUpgrade,
                                      kConn, {}, kVer),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, kUpgrade,
                                      kConn, "Sec-WebSocket-Key: abc\r\n", kVer),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, kUpgrade,
                                      kConn,
                                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZR==\r\n",
                                      kVer),
                           "400 Bad Request");
    }
    {
        WsServerFixture fx;
        expect_ws_rejected(fx,
                           ws_request("GET", "/ws", "HTTP/1.1", {}, true, kUpgrade,
                                      kConn,
                                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                                      "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n",
                                      kVer),
                           "400 Bad Request");
    }
    {
        TestStream s = open_stream();
        s.feed(ws_request());
        ws::WebSocketServer nobody{ws::WebSocketHandler{}};
        http::Server server;
        CHECK_STATUS(server.add_route(http::Method::Get, "/ws",
                                      cogitor::bind<&ws::WebSocketServer::on_request>(
                                          &nobody)),
                     Status::Ok);
        CHECK_STATUS(server.handle_connection(s), Status::Ok);
        CHECK(contains(s.tx, "500 Internal Server Error"));
        CHECK(!contains(s.tx, "101 Switching Protocols"));
    }
}

} // namespace

// ---- SSE tests --------------------------------------------------------------

namespace {

void test_sse_parser()
{
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed("data: hello\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "hello");
        CHECK(!parser.has_last_event_id());
        CHECK(!parser.retry_received());
    }
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed(
                         "event: tick\nid: 42\nretry: 1500\ndata: a\ndata: b\n\n",
                         events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "tick", "a\nb", "42");
        CHECK(parser.has_last_event_id());
        CHECK(parser.last_event_id() == "42");
        CHECK(parser.retry_received());
        CHECK_EQ_INT(parser.retry_ms(), 1500);
        CHECK_STATUS(parser.feed("data: next\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 2);
        check_event(events, 1, "message", "next", "42");
    }
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed("event: ignored\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 0);
        CHECK_STATUS(parser.feed("data: x\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "x");
        CHECK_STATUS(parser.feed("id: abc\nevent: custom\n\ndata: y\n\n",
                                 events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 2);
        check_event(events, 1, "message", "y", "abc");
    }
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed(": comment\n:data: no\ndata: yes\n\n",
                                 events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "yes");
    }
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed(
                         "data:no-space\ndata:  two\ndata:\ndata\ndata: end\n\n",
                         events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "no-space\n two\n\n\nend");
    }
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed("data:\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "");
        CHECK_STATUS(parser.feed("data:\ndata:\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 2);
        check_event(events, 1, "message", "\n");
        CHECK_STATUS(parser.feed("data\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 3);
        check_event(events, 2, "message", "");
    }
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed("foo: bar\nother\ndata: x\n\n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "x");
    }
    {
        sse::Parser parser;
        SseEvents events;
        // CRLF and bare CR/LF line endings.
        const std::string stream =
            "data: one\r\ndata: two\r\rdata: three\n\n";
        CHECK_STATUS(parser.feed(stream, events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 2);
        check_event(events, 0, "message", "one\ntwo");
        check_event(events, 1, "message", "three");
    }
    {
        sse::Parser parser;
        SseEvents events;
        // CRLF split across chunk boundaries, including a CR at chunk end.
        CHECK_STATUS(parser.feed("data: one\r", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 0);
        CHECK_STATUS(parser.feed("\ndata: two\r", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 0);
        CHECK_STATUS(parser.feed("\n\r", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "one\ntwo");
        CHECK_STATUS(parser.feed("\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
    }
    {
        sse::Parser parser;
        SseEvents events;
        // Every byte delivered separately.
        const std::string stream =
            "\xEF\xBB\xBF" "event: e\nid: 9\ndata: line1\ndata: line2\n\ndata: tail\n\n";
        for (char c : stream) {
            CHECK_STATUS(parser.feed(std::string_view(&c, 1u), events.handler()),
                         Status::Ok);
        }
        CHECK_EQ_INT(events.count, 2);
        check_event(events, 0, "e", "line1\nline2", "9");
        check_event(events, 1, "message", "tail", "9");
    }
    {
        sse::Parser parser;
        SseEvents events;
        // Split BOM.
        CHECK_STATUS(parser.feed("\xEF", events.handler()), Status::Ok);
        CHECK_STATUS(parser.feed("\xBB", events.handler()), Status::Ok);
        CHECK_STATUS(parser.feed("\xBF" "data: bom\n\n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "bom");
        // BOM-like bytes later in the data are preserved.
        CHECK_STATUS(parser.feed("data: \xEF\xBB\xBFx\n\n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 2);
        check_event(events, 1, "message", "\xEF\xBB\xBFx");
    }
    {
        sse::Parser parser;
        SseEvents events;
        // Partial BOM that turns out not to be a BOM.
        CHECK_STATUS(parser.feed("\xEF", events.handler()), Status::Ok);
        CHECK_STATUS(parser.feed("\x28" "data: nope\n\n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 0);
    }
    {
        sse::Parser parser;
        SseEvents events;
        // NUL in id is ignored; empty id clears the last event id.
        const std::string nul_id("id: bad\0id\ndata: a\n\n", 20u);
        CHECK_STATUS(parser.feed(nul_id, events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "a", "");
        CHECK_STATUS(parser.feed("id: abc\ndata: b\n\nid:\ndata: c\n\n",
                                 events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 3);
        check_event(events, 1, "message", "b", "abc");
        check_event(events, 2, "message", "c", "");
        CHECK(!parser.has_last_event_id());
    }
    {
        sse::Parser parser;
        SseEvents events;
        // Incomplete line/event at end of chunk is not dispatched.
        CHECK_STATUS(parser.feed("event: e\ndata: x\n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 0);
        CHECK_STATUS(parser.feed("\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "e", "x");
    }
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed("data: x\n\n", sse::EventHandler{}), Status::Ok);
        CHECK_EQ_INT(events.count, 0);
    }
    {
        sse::Parser parser;
        SseEvents events;
        parser.reset();
        CHECK_STATUS(parser.feed("data: x\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 1);
    }
}

void test_sse_parser_limits_and_retry()
{
    {
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed("retry: 00042\n", events.handler()), Status::Ok);
        CHECK(parser.retry_received());
        CHECK_EQ_INT(parser.retry_ms(), 42);
        CHECK_STATUS(parser.feed("retry: 999999999999999999999999\n",
                                 events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(parser.retry_ms(), std::numeric_limits<uint32_t>::max());
        CHECK_STATUS(parser.feed("retry: -1\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(parser.retry_ms(), std::numeric_limits<uint32_t>::max());
        CHECK_STATUS(parser.feed("retry: 12a\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(parser.retry_ms(), std::numeric_limits<uint32_t>::max());
        CHECK_STATUS(parser.feed("retry:\nretry: 1 \n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(parser.retry_ms(), std::numeric_limits<uint32_t>::max());
        CHECK_STATUS(parser.feed("retry: 0\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(parser.retry_ms(), 0);
        CHECK_EQ_INT(events.count, 0);
    }
    {
        sse::Parser parser;
        SseEvents events;
        const std::string id(COGITOR_SSE_ID_MAX, 'i');
        CHECK_STATUS(parser.feed("id: " + id + "\ndata: x\n\n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", "x", id);
        const std::string too_long(COGITOR_SSE_ID_MAX + 1u, 'i');
        CHECK_STATUS(parser.feed("id: " + too_long + "\n\n", events.handler()),
                     Status::Full);
        CHECK(parser.failure() == Status::Full);
        CHECK_STATUS(parser.feed("data: y\n\n", events.handler()), Status::Full);
        CHECK_EQ_INT(events.count, 1);
        parser.reset();
        CHECK(parser.failure() == Status::Ok);
        CHECK(!parser.has_last_event_id());
        CHECK(!parser.retry_received());
        CHECK_STATUS(parser.feed("data: y\n\n", events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 2);
        check_event(events, 1, "message", "y");
    }
    {
        sse::Parser parser;
        const std::string event_name(COGITOR_SSE_EVENT_MAX, 'e');
        CHECK_STATUS(parser.feed("event: " + event_name + "\ndata: x\n\n"), Status::Ok);
        const std::string too_long(COGITOR_SSE_EVENT_MAX + 1u, 'e');
        CHECK_STATUS(parser.feed("event: " + too_long + "\n"), Status::Full);
        CHECK(parser.failure() == Status::Full);
    }
    {
        sse::Parser parser;
        SseEvents events;
        const std::string data(COGITOR_SSE_DATA_MAX, 'd');
        CHECK_STATUS(parser.feed("data: " + data + "\n\n", events.handler()),
                     Status::Ok);
        CHECK_EQ_INT(events.count, 1);
        check_event(events, 0, "message", data);
        const std::string too_long(COGITOR_SSE_DATA_MAX + 1u, 'd');
        CHECK_STATUS(parser.feed("data: " + too_long + "\n\n", events.handler()),
                     Status::Full);
        CHECK(parser.failure() == Status::Full);
    }
    {
        sse::Parser parser;
        const std::string first(COGITOR_SSE_DATA_MAX - 1u, 'a');
        CHECK_STATUS(parser.feed("data: " + first + "\n"), Status::Ok);
        CHECK_STATUS(parser.feed("data: b\n"), Status::Full); // newline + b overflows
        CHECK(parser.failure() == Status::Full);
    }
    {
        sse::Parser parser;
        SseEvents events;
        const std::string comment(COGITOR_SSE_LINE_MAX - 1u, 'c');
        CHECK_STATUS(parser.feed(":" + comment + "\n", events.handler()),
                     Status::Ok);
        CHECK_STATUS(parser.feed(":" + comment + "x\n", events.handler()),
                     Status::Full);
        CHECK(parser.failure() == Status::Full);
        CHECK_EQ_INT(events.count, 0);
    }
    {
        sse::Parser parser;
        SseEvents events;
        const std::string data(COGITOR_SSE_DATA_MAX, 'd');
        CHECK_STATUS(parser.feed("data: " + data + "\ndata: x\n", events.handler()),
                     Status::Full);
        parser.reset();
        SseEvents again;
        CHECK_STATUS(parser.feed("\xEF\xBB\xBF" "data: ok\n\n", again.handler()),
                     Status::Ok);
        CHECK_EQ_INT(again.count, 1);
        check_event(again, 0, "message", "ok");
    }
}

void test_sse_writer()
{
    {
        TestStream s = open_stream();
        http::Connection conn(s);
        sse::Writer writer(conn);
        CHECK_STATUS(writer.write_comment("hello"), Status::Ok);
        CHECK_STATUS(writer.write_comment(""), Status::Ok);
        CHECK_STATUS(writer.write_retry(0), Status::Ok);
        CHECK_STATUS(writer.write_retry(4294967295u), Status::Ok);
        CHECK_STATUS(writer.write_id("abc"), Status::Ok);
        CHECK_STATUS(writer.write_id(""), Status::Ok);
        CHECK(s.tx == ": hello\n:\nretry: 0\nretry: 4294967295\nid: abc\nid: \n");
    }
    {
        TestStream s = open_stream();
        http::Connection conn(s);
        sse::Writer writer(conn);
        CHECK_STATUS(writer.write_event("hello"), Status::Ok);
        CHECK_STATUS(writer.write_event("a\nb", "tick", "7", true, 1500),
                     Status::Ok);
        CHECK_STATUS(writer.write_event(""), Status::Ok);
        CHECK_STATUS(writer.write_event("a\n"), Status::Ok);
        CHECK_STATUS(writer.write_event("\n"), Status::Ok);
        CHECK_STATUS(writer.write_event("x", "custom"), Status::Ok);
        CHECK_STATUS(writer.write_event("y", {}, {}, true, 10), Status::Ok);
        CHECK(s.tx ==
              "data: hello\n\n"
              "id: 7\n"
              "event: tick\n"
              "retry: 1500\n"
              "data: a\n"
              "data: b\n\n"
              "data: \n\n"
              "data: a\n"
              "data: \n\n"
              "data: \n"
              "data: \n\n"
              "event: custom\n"
              "data: x\n\n"
              "retry: 10\n"
              "data: y\n\n");
    }
    {
        TestStream s = open_stream();
        http::Connection conn(s);
        sse::Writer writer(conn);
        CHECK_STATUS(writer.write_comment("bad\nline"), Status::InvalidArg);
        CHECK_STATUS(writer.write_comment(std::string("x\0y", 3u)), Status::InvalidArg);
        CHECK_STATUS(writer.write_id("bad\nid"), Status::InvalidArg);
        CHECK_STATUS(writer.write_id("bad\rid"), Status::InvalidArg);
        CHECK_STATUS(writer.write_id(std::string("x\0y", 3u)), Status::InvalidArg);
        CHECK_STATUS(writer.write_event("bad\rdata"), Status::InvalidArg);
        CHECK_STATUS(writer.write_event(std::string("x\0y", 3u)), Status::InvalidArg);
        CHECK_STATUS(writer.write_event("ok", "bad\nevent"), Status::InvalidArg);
        CHECK_STATUS(writer.write_event("ok", "ok", "bad\rid"), Status::InvalidArg);
        CHECK(s.tx.empty());
    }
    {
        struct Sink {
            std::string data;
            Status result = Status::Ok;
            Status write(std::span<const uint8_t> bytes) noexcept
            {
                if (result != Status::Ok) {
                    return result;
                }
                data.append(reinterpret_cast<const char*>(bytes.data()),
                            bytes.size());
                return Status::Ok;
            }
        };
        Sink sink;
        sse::Writer writer(cogitor::bind<&Sink::write>(&sink));
        CHECK_STATUS(writer.write_event("via sink", "e"), Status::Ok);
        CHECK(sink.data == "event: e\ndata: via sink\n\n");
        sink.result = Status::IoError;
        CHECK_STATUS(writer.write_event("fail"), Status::IoError);
    }
    {
        // Writer-to-parser round trip.
        TestStream s = open_stream();
        http::Connection conn(s);
        sse::Writer writer(conn);
        CHECK_STATUS(writer.write_comment("stream header"), Status::Ok);
        CHECK_STATUS(writer.write_event("line1\nline2", "multi", "5", true, 250),
                     Status::Ok);
        CHECK_STATUS(writer.write_event("", "empty"), Status::Ok);
        CHECK_STATUS(writer.write_event("trail\n", "ends"), Status::Ok);
        sse::Parser parser;
        SseEvents events;
        CHECK_STATUS(parser.feed(s.tx, events.handler()), Status::Ok);
        CHECK_EQ_INT(events.count, 3);
        check_event(events, 0, "multi", "line1\nline2", "5");
        check_event(events, 1, "empty", "", "5");
        check_event(events, 2, "ends", "trail\n", "5");
        CHECK_EQ_INT(parser.retry_ms(), 250);
    }
}

std::string chunk_data(std::string_view data)
{
    char prefix[24] = {};
    size_t len = 0;
    uint64_t value = data.size();
    char reversed[16] = {};
    do {
        reversed[len++] = "0123456789abcdef"[value & 0xFu];
        value >>= 4u;
    } while (value != 0u);
    for (size_t i = 0; i < len; ++i) {
        prefix[i] = reversed[len - 1u - i];
    }
    prefix[len++] = '\r';
    prefix[len++] = '\n';
    std::string out(prefix, len);
    out.append(data);
    out.append("\r\n");
    return out;
}

std::string sse_ok_head(std::string_view content_type = "text/event-stream",
                        std::string_view extra_headers = "Transfer-Encoding: chunked\r\n")
{
    std::string out = "HTTP/1.1 200 OK\r\nContent-Type: ";
    out.append(content_type);
    out.append("\r\n");
    out.append(extra_headers);
    out.append("\r\n");
    return out;
}

void test_sse_client_chunked()
{
    {
        TestStream s = open_stream();
        const std::string body =
            chunk_data("event: tick\nid: 1\ndata: first\n\n"
                       "data: second\n\n") +
            chunk_data("data: split") + chunk_data(" across\n\n") +
            chunk_data("retry: 900\n") + "0\r\n\r\n";
        s.feed(sse_ok_head() + body);

        http::Headers extra;
        CHECK_STATUS(extra.add("Authorization", "Bearer t"), Status::Ok);
        sse::Client client(s, sse::ClientOptions{1000, 1000});
        CHECK_STATUS(client.open("example.com", 8080, "/events?x=1", &extra, "77"),
                     Status::Ok);
        CHECK(client.connected());
        CHECK(!client.finished());
        CHECK(!client.failed());
        CHECK(starts_with(s.tx, "GET /events?x=1 HTTP/1.1\r\n"));
        const size_t head_end = s.tx.find("\r\n\r\n");
        CHECK(head_end != std::string::npos);
        const std::string_view head(s.tx.data(), head_end + 4u);
        CHECK(header_value(head, "Host") == "example.com:8080");
        CHECK(header_value(head, "Accept") == "text/event-stream");
        CHECK(header_value(head, "Cache-Control") == "no-cache");
        CHECK(header_value(head, "Last-Event-ID") == "77");
        CHECK(header_value(head, "Authorization") == "Bearer t");

        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.type == "tick");
        CHECK(event.data == "first");
        CHECK(event.id == "1");
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.type == "message");
        CHECK(event.data == "second");
        CHECK(event.id == "1");
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.type == "message");
        CHECK(event.data == "split across");
        CHECK(event.id == "1");
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.last_event_id() == "1");
        CHECK(client.has_last_event_id());
        CHECK(client.retry_received());
        CHECK_EQ_INT(client.retry_ms(), 900);
        CHECK(client.finished());
        CHECK(!client.connected());
        CHECK(!client.failed());
        CHECK(client.failure() == Status::Ok);
        CHECK(!s.is_open());
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + chunk_data("data: one\n\ndata: two\n\n") +
               "0\r\nX-Trailer: yes\r\n\r\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "one");
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "two");
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.finished());
        CHECK(!client.failed());
    }
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.1 200 OK\r\nContent-Type: TEXT/EVENT-STREAM ; charset=utf-8\r\n"
               "Transfer-Encoding: chunked\r\n\r\n" +
               chunk_data("data: ok\n\n") + "0\r\n\r\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "ok");
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
    }
}

void test_sse_client_framing()
{
    {
        const std::string payload = "data: one\n\ndata: two\n\n";
        TestStream s = open_stream();
        s.feed(sse_ok_head("text/event-stream",
                           "Content-Length: " + std::to_string(payload.size()) +
                               "\r\n") +
               payload + "IGNORED TAIL");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "one");
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "two");
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.finished());
        CHECK(!client.failed());
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head("text/event-stream", "Content-Length: 0\r\n"));
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.finished());
        CHECK(!client.failed());
    }
    {
        TestStream s = open_stream();
        s.eof = true;
        s.feed("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n"
               "data: eof\n\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "eof");
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.finished());
        CHECK(!client.failed());
    }
    {
        TestStream s = open_stream();
        s.eof = true;
        s.feed("HTTP/1.0 200 OK\r\nContent-Type: text/event-stream\r\n\r\n"
               "data: old\n\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "old");
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.finished());
        CHECK(!client.failed());
    }
    {
        TestStream s = open_stream();
        s.feed("HTTP/1.1 100 Continue\r\n\r\n"
               "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
               "Content-Length: 9\r\n\r\ndata: x\n\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "x");
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
    }
}

void test_sse_client_errors_and_timeouts()
{
    auto expect_open_error = [](std::string response, Status expected,
                                sse::ClientOptions opts = {}) {
        TestStream s = open_stream();
        s.feed(response);
        sse::Client client(s, opts);
        CHECK_STATUS(client.open("example.com", 80, "/e"), expected);
        CHECK(!client.connected());
        CHECK(client.failed());
        CHECK(client.failure() == expected);
        CHECK(!s.is_open());
    };
    expect_open_error("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n"
                      "Content-Length: 0\r\n\r\n",
                      Status::ParseError);
    expect_open_error("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n",
                      Status::ParseError);
    expect_open_error("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                      "Content-Type: text/event-stream\r\nContent-Length: 0\r\n\r\n",
                      Status::ParseError);
    expect_open_error("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                      "Content-Length: 2\r\n\r\n{}",
                      Status::ParseError);
    expect_open_error("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n",
                      Status::Unsupported);
    expect_open_error("HTTP/1.1 204 No Content\r\n\r\n", Status::Unsupported);
    expect_open_error("garbage\r\n\r\n", Status::ParseError);
    expect_open_error("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                      "Content-Length: 1\r\nTransfer-Encoding: chunked\r\n\r\n",
                      Status::ParseError);
    expect_open_error("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                      "Transfer-Encoding: gzip\r\n\r\n",
                      Status::Unsupported);
    expect_open_error("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                      "Content-Length: x\r\n\r\n",
                      Status::ParseError);
    expect_open_error("HTTP/1.1 100 Continue\r\n\r\n"
                      "HTTP/1.1 100 Continue\r\n\r\n"
                      "HTTP/1.1 100 Continue\r\n\r\n"
                      "HTTP/1.1 100 Continue\r\n\r\n"
                      "HTTP/1.1 100 Continue\r\n\r\n"
                      "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n\r\n",
                      Status::ParseError);
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head("text/event-stream",
                           "Content-Length: 10\r\n") + "data: x\n\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "x");
        // Chunkless close with missing bytes is still fatal at EOF.
        s.eof = true;
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.failed());
        CHECK(client.failure() == Status::Closed);
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + chunk_data("data: x\n\n"));
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        s.eof = true;
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.failed());
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + "zz\r\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::ParseError);
        CHECK(client.failed());
        CHECK(client.failure() == Status::ParseError);
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + "1\r\naX\r\n0\r\n\r\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::ParseError);
        CHECK(client.failed());
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + "1\r\na\r\nX-Trailer: yes\r\n\r\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::ParseError);
        CHECK(client.failed());
    }
    {
        TestStream s = open_stream();
        std::string trailers;
        for (size_t i = 0; i < COGITOR_HTTP_MAX_HEADERS + 1u; ++i) {
            trailers.append("X-T: 1\r\n");
        }
        s.feed(sse_ok_head() + "0\r\n" + trailers + "\r\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Full);
        CHECK(client.failed());
    }
    {
        TestStream s = open_stream();
        s.open_status = Status::IoError;
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::IoError);
        CHECK(client.failed());
    }
    {
        TestStream s = open_stream();
        s.write_ok = false;
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::IoError);
        CHECK(client.failed());
        CHECK(!s.is_open());
    }
    {
        TestStream s = open_stream();
        s.read_error = Status::IoError;
        s.feed("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n");
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::IoError);
        CHECK(client.failed());
        CHECK(!s.is_open());
    }

    // Request validation.
    {
        TestStream s = open_stream();
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 80, ""), Status::InvalidArg);
        CHECK_STATUS(client.open("example.com", 80, "events"), Status::InvalidArg);
        CHECK_STATUS(client.open("example.com", 80, "/bad space"), Status::InvalidArg);
        CHECK_STATUS(client.open("example.com", 80,
                                 std::string(COGITOR_HTTP_MAX_TARGET + 1u, '/')),
                     Status::Full);
        CHECK_STATUS(client.open("", 80, "/e"), Status::InvalidArg);
        CHECK_STATUS(client.open("bad host", 80, "/e"), Status::InvalidArg);
        CHECK_STATUS(client.open("example.com", 0, "/e"), Status::InvalidArg);
        CHECK_STATUS(client.open("example.com", 80, "/e", nullptr, "bad\r\nid"),
                     Status::InvalidArg);
        const std::array<std::string_view, 7> reserved = {
            "Host", "Accept", "Cache-Control", "Last-Event-ID",
            "content-length", "Transfer-Encoding", "Connection",
        };
        for (std::string_view name : reserved) {
            http::Headers extra;
            if (extra.add(name, "x") != Status::Ok) {
                continue;
            }
            CHECK_STATUS(client.open("example.com", 80, "/e", &extra),
                         Status::InvalidArg);
        }
        http::Headers full;
        for (size_t i = 0; i < COGITOR_HTTP_MAX_HEADERS - 2u; ++i) {
            CHECK_STATUS(full.add("X-A", std::to_string(i)), Status::Ok);
        }
        CHECK_STATUS(client.open("example.com", 80, "/e", &full), Status::Full);
        CHECK_EQ_INT(s.open_count, 0);
    }
    {
        TestStream s = open_stream();
        s.auto_upgrade_response = false;
        sse::Client client(s);
        CHECK_STATUS(client.open("example.com", 443, "/e"), Status::Timeout);
        s.rx.clear();
        s.rx_pos = 0;
        s.eof = false;
        s.feed(sse_ok_head("text/event-stream", "Content-Length: 0\r\n"));
        CHECK_STATUS(client.open("example.com", 443, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Closed);
        CHECK(client.finished());
    }

    // Idle timeout is nonfatal and preserves parser/body framing state.
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + "b\r\n");
        sse::Client client(s, sse::ClientOptions{1000, 1000});
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        // Response head and chunk-size line "b\r\n" may be read together; use
        // a partial chunk-size line split by a subsequent timeout.
        s.idle_timeouts = 1;
        Status first = client.receive(event, 50);
        // Either Timeout (chunk data missing) or Ok/Closed depending on bytes.
        CHECK(first == Status::Timeout || first == Status::Ok);
        if (first == Status::Timeout) {
            CHECK(client.connected());
            CHECK(!client.failed());
            s.feed("data: one\n\n\r\n0\r\n\r\n");
            CHECK_STATUS(client.receive(event, 50), Status::Ok);
            CHECK(event.data == "one");
            CHECK_STATUS(client.receive(event, 50), Status::Closed);
        }
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + "a");
        sse::Client client(s, sse::ClientOptions{1000, 1000});
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        s.idle_timeouts = 1;
        CHECK_STATUS(client.receive(event, 50), Status::Timeout);
        CHECK(client.connected());
        CHECK(!client.failed());
        // Resume the split chunk-size line.
        s.feed("\r\ndata: hi\n\n\r\n0\r\n\r\n");
        CHECK_STATUS(client.receive(event, 50), Status::Ok);
        CHECK(event.data == "hi");
        CHECK_STATUS(client.receive(event, 50), Status::Closed);
        CHECK(client.finished());
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + "a\r\ndata: h");
        sse::Client client(s, sse::ClientOptions{1000, 1000});
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        s.idle_timeouts = 1;
        CHECK_STATUS(client.receive(event, 50), Status::Timeout);
        CHECK(client.connected());
        CHECK(!client.failed());
        s.feed("i\n\n\r\n0\r\n\r\n");
        CHECK_STATUS(client.receive(event, 50), Status::Ok);
        CHECK(event.data == "hi");
        CHECK_STATUS(client.receive(event, 50), Status::Closed);
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + "a\r\ndata: hi\n\n");
        sse::Client client(s, sse::ClientOptions{1000, 1000});
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 50), Status::Ok);
        CHECK(event.data == "hi");
        s.idle_timeouts = 1;
        CHECK_STATUS(client.receive(event, 50), Status::Timeout); // waiting for CRLF
        CHECK(client.connected());
        s.feed("\r\n0\r\n\r\n");
        CHECK_STATUS(client.receive(event, 50), Status::Closed);
        CHECK(client.finished());
        CHECK(!client.failed());
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + chunk_data("data: a\n\n"));
        sse::Client client(s, sse::ClientOptions{1000, 1000});
        CHECK_STATUS(client.open("example.com", 80, "/e"), Status::Ok);
        client.close();
        CHECK(!client.connected());
        CHECK(!s.is_open());
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 50), Status::Closed);
    }
    {
        TestStream s = open_stream();
        s.feed(sse_ok_head() + chunk_data("data: a\n\n") + "0\r\n\r\n");
        sse::Client client(s, sse::ClientOptions{1000, 1000});
        CHECK_STATUS(client.open("::1", 8080, "/e"), Status::Ok);
        CHECK(header_value(s.tx, "Host") == "[::1]:8080");
        sse::EventView event;
        CHECK_STATUS(client.receive(event, 100), Status::Ok);
        CHECK(event.data == "a");
    }
}

} // namespace

namespace tests {

void ws()
{
    test_ws_helpers();
    test_http_upgrade();
    test_http_upgrade_validation();
    test_http_upgrade_responses();
    test_ws_frames();
    test_ws_fragmentation_and_events();
    test_ws_protocol_errors();
    test_ws_close_handshake();
    test_ws_timeouts_and_transport();
    test_ws_client_handshake();
    test_ws_client_handshake_errors();
    test_ws_server_handshake();
    test_sse_parser();
    test_sse_parser_limits_and_retry();
    test_sse_writer();
    test_sse_client_chunked();
    test_sse_client_framing();
    test_sse_client_errors_and_timeouts();
}

} // namespace tests
