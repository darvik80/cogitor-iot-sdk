#include "harness.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include "cogitor/hal/host.hpp"
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#ifdef COGITOR_TEST_LINUX_PORT
#include "cogitor/hal/linux.hpp"
#else
#include "cogitor/hal/host.hpp"
#endif
#endif

#include "cogitor/core/hex.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/sha256.hpp"
#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/dtls.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/coap_transport.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/proto/coap/client.hpp"
#include "cogitor/proto/coap/codec.hpp"
#include "cogitor/proto/coap/types.hpp"

namespace tests {
namespace {

#ifdef _WIN32
using UdpPort = cogitor::hal::host::UdpDatagram;
using UdpSock = SOCKET;
constexpr UdpSock kBadUdpSock = INVALID_SOCKET;
void udp_sock_close(UdpSock s) noexcept { closesocket(s); }
#else
#ifdef COGITOR_TEST_LINUX_PORT
using UdpPort = cogitor::hal::linux::UdpDatagram;
#else
using UdpPort = cogitor::hal::host::UdpDatagram;
#endif
using UdpSock = int;
constexpr UdpSock kBadUdpSock = -1;
void udp_sock_close(UdpSock s) noexcept { ::close(s); }
#endif

using cogitor::Status;
namespace coap = cogitor::proto::coap;
using cogitor::iot::Channel;
using cogitor::iot::CoapSecurity;
using cogitor::iot::CoapTransport;
using cogitor::iot::CoapTransportOptions;
using cogitor::iot::DeviceConfig;

uint32_t g_now = 0;
uint32_t fake_clock() noexcept { return g_now; }

uint64_t g_epoch = 0;
uint64_t fake_epoch() noexcept { return g_epoch; }

int g_connected_calls = 0;
int g_disconnected_calls = 0;
int g_messages = 0;
Channel g_last_channel = Channel::Status;
std::string g_last_payload;

void test_on_connected() noexcept { ++g_connected_calls; }
void test_on_disconnected() noexcept { ++g_disconnected_calls; }
void test_on_message(Channel ch, std::string_view body) noexcept
{
    ++g_messages;
    g_last_channel = ch;
    g_last_payload.assign(body.data(), body.size());
}

std::vector<uint8_t> encode_msg(const coap::Message& msg)
{
    std::vector<uint8_t> out(COGITOR_COAP_PACKET_MAX);
    size_t written = 0;
    if (coap::encode(msg, out, written) != Status::Ok) {
        return {};
    }
    out.resize(written);
    return out;
}

coap::Message decode_msg(const std::vector<uint8_t>& raw, bool* ok = nullptr)
{
    coap::Message msg;
    const Status st = coap::decode(raw, msg);
    if (ok != nullptr) {
        *ok = st == Status::Ok;
    }
    return msg;
}

std::string payload_string(std::span<const uint8_t> payload)
{
    if (payload.empty() || payload.data() == nullptr) {
        return {};
    }
    return std::string(reinterpret_cast<const char*>(payload.data()), payload.size());
}

coap::Message make_response(const std::vector<uint8_t>& request_raw, uint8_t code,
                            std::string_view payload, coap::Type type = coap::Type::Ack)
{
    coap::Message req;
    coap::decode(request_raw, req);
    coap::Message resp;
    resp.type = type;
    resp.code = code;
    resp.mid = type == coap::Type::Ack ? req.mid : static_cast<uint16_t>(req.mid + 100u);
    resp.token_len = req.token_len;
    if (req.token_len > 0) {
        std::memcpy(resp.token, req.token, req.token_len);
    }
    if (!payload.empty()) {
        resp.payload = reinterpret_cast<const uint8_t*>(payload.data());
        resp.payload_len = static_cast<uint16_t>(payload.size());
    }
    return resp;
}

struct FakeDatagram final : cogitor::hal::Datagram {
    bool open_flag = false;
    bool fail_open = false;
    bool fail_send = false;
    bool fail_recv = false;
    int open_calls = 0;
    std::string last_host;
    uint16_t last_port = 0;
    std::vector<std::vector<uint8_t>> sent;
    std::deque<std::vector<uint8_t>> rx;

    Status open(std::string_view host, uint16_t port, uint32_t /*timeout_ms*/) override
    {
        ++open_calls;
        last_host.assign(host.data(), host.size());
        last_port = port;
        if (fail_open) {
            return Status::IoError;
        }
        open_flag = true;
        return Status::Ok;
    }
    void close() noexcept override { open_flag = false; }
    bool is_open() const noexcept override { return open_flag; }
    bool send(std::span<const uint8_t> payload) override
    {
        if (!open_flag || fail_send) {
            return false;
        }
        sent.emplace_back(payload.begin(), payload.end());
        return true;
    }
    cogitor::Result<size_t> recv(std::span<uint8_t> dst, uint32_t /*timeout_ms*/) override
    {
        if (!open_flag) {
            return Status::Closed;
        }
        if (fail_recv) {
            return Status::IoError;
        }
        if (rx.empty()) {
            return size_t{0};
        }
        const std::vector<uint8_t> data = std::move(rx.front());
        rx.pop_front();
        const size_t n = std::min(data.size(), dst.size());
        if (n > 0) {
            std::memcpy(dst.data(), data.data(), n);
        }
        return n;
    }

    void push_rx(const std::vector<uint8_t>& data) { rx.push_back(data); }
};

struct FakeDtlsDatagram final : cogitor::hal::DtlsDatagram {
    explicit FakeDtlsDatagram(FakeDatagram& udp) noexcept : udp_(udp) {}

    bool configured = false;
    bool fail_configure = false;
    cogitor::hal::TlsConfig::Auth auth = cogitor::hal::TlsConfig::Auth::Ca;
    std::string identity;
    std::vector<uint8_t> psk;

    Status configure(const cogitor::hal::TlsConfig& cfg) noexcept override
    {
        if (fail_configure) {
            return Status::InvalidArg;
        }
        configured = true;
        auth = cfg.auth;
        identity.assign(cfg.psk_identity.data(), cfg.psk_identity.size());
        psk.assign(cfg.psk.begin(), cfg.psk.end());
        return Status::Ok;
    }
    Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) override
    {
        return udp_.open(host, port, timeout_ms);
    }
    void close() noexcept override { udp_.close(); }
    bool is_open() const noexcept override { return udp_.is_open(); }
    bool send(std::span<const uint8_t> payload) override { return udp_.send(payload); }
    cogitor::Result<size_t> recv(std::span<uint8_t> dst, uint32_t timeout_ms) override
    {
        return udp_.recv(dst, timeout_ms);
    }

private:
    FakeDatagram& udp_;
};

struct BasicCap {
    coap::EventKind kind = coap::EventKind::Response;
    uint16_t tag = 0;
    uint8_t code = 0;
    uint16_t path_len = 0;
    char path[COGITOR_COAP_PATH_MAX] = {};
    std::string payload;
    Status status = Status::Ok;
    int count = 0;
};
BasicCap g_basic;
void basic_event(const coap::Event& ev) noexcept
{
    g_basic.kind = ev.kind;
    g_basic.tag = ev.tag;
    g_basic.code = ev.code;
    g_basic.path_len = ev.path_len;
    if (ev.path_len > 0) {
        std::memcpy(g_basic.path, ev.path, ev.path_len);
    }
    g_basic.path[ev.path_len] = '\0';
    g_basic.payload = payload_string(std::span<const uint8_t>(ev.payload, ev.payload_len));
    g_basic.status = ev.status;
    ++g_basic.count;
}

struct ObserveCap {
    int notifications = 0;
    int failed = 0;
    uint8_t fail_code = 0;
    std::string payload;
    uint32_t observe = 0;
};
ObserveCap g_observe;
void observe_event(const coap::Event& ev) noexcept
{
    if (ev.kind == coap::EventKind::ObserveNotification) {
        ++g_observe.notifications;
        g_observe.payload =
            payload_string(std::span<const uint8_t>(ev.payload, ev.payload_len));
        g_observe.observe = ev.observe;
    } else if (ev.kind == coap::EventKind::ObserveFailed) {
        ++g_observe.failed;
        g_observe.fail_code = ev.code;
    }
}

struct BlockCap {
    int responses = 0;
    int failures = 0;
    Status status = Status::Ok;
    std::string payload;
    uint8_t code = 0;
};
BlockCap g_block;
void block_event(const coap::Event& ev) noexcept
{
    if (ev.kind == coap::EventKind::Response) {
        ++g_block.responses;
        g_block.code = ev.code;
        g_block.payload =
            payload_string(std::span<const uint8_t>(ev.payload, ev.payload_len));
    } else if (ev.kind == coap::EventKind::RequestFailed) {
        ++g_block.failures;
        g_block.status = ev.status;
    }
}

void test_sha256_hex()
{
    const std::string_view empty = "";
    const auto empty_digest = cogitor::core::Sha256::hash(empty);
    char hex[65] = {};
    const size_t n = cogitor::core::hex_encode(
        std::span<const uint8_t>(empty_digest.bytes, 32),
        std::span<char>(hex, sizeof(hex)));
    CHECK_EQ_INT(n, 64);
    CHECK(std::string_view(hex, 64) ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    const auto abc = cogitor::core::Sha256::hash(std::string_view("abc"));
    cogitor::core::Sha256 inc;
    inc.update(std::string_view("a"));
    inc.update(std::string_view("bc"));
    const auto incremental = inc.finish();
    CHECK(std::memcmp(abc.bytes, incremental.bytes, 32) == 0);
    const size_t n2 = cogitor::core::hex_encode(
        std::span<const uint8_t>(abc.bytes, 32), std::span<char>(hex, sizeof(hex)));
    CHECK_EQ_INT(n2, 64);
    CHECK(std::string_view(hex, 64) ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    std::array<uint8_t, 8> decoded{};
    auto d1 = cogitor::core::hex_decode("00aBFF10ff", decoded);
    CHECK(d1.ok());
    CHECK_EQ_INT(d1.value(), 5);
    CHECK(decoded[0] == 0x00 && decoded[1] == 0xAB && decoded[2] == 0xFF &&
          decoded[3] == 0x10 && decoded[4] == 0xFF);
    CHECK(cogitor::core::hex_decode("0", decoded).status() == Status::InvalidArg);
    CHECK(cogitor::core::hex_decode("zz", decoded).status() == Status::InvalidArg);
    auto tiny = cogitor::core::hex_decode("aabb", std::span<uint8_t>(decoded).first(1));
    CHECK(tiny.status() == Status::NoMem);
    CHECK_EQ_INT(cogitor::core::hex_decode("", decoded).value(), 0);
    CHECK_EQ_INT(cogitor::core::hex_encode(std::span<const uint8_t>(),
                                           std::span<char>(hex, sizeof(hex))),
                 0);
}

void test_coap_codec()
{
    CHECK_EQ_INT(coap::make_code(0, 1), coap::kGet);
    CHECK_EQ_INT(coap::code_class(coap::kContent), 2);
    CHECK_EQ_INT(coap::code_detail(coap::kContent), 5);
    CHECK(coap::code_is_success(coap::kCreated));
    CHECK(!coap::code_is_success(coap::kBadRequest));
    CHECK(coap::code_is_error(coap::kInternalServerError));
    CHECK(!coap::code_is_error(coap::kContinue));
    CHECK(coap::code_is_empty(coap::kEmpty));
    CHECK_EQ_INT(coap::block_num(coap::make_block(17, true, 4)), 17);
    CHECK(coap::block_more(coap::make_block(17, true, 4)));
    CHECK_EQ_INT(coap::block_szx(coap::make_block(17, true, 4)), 4);
    CHECK_EQ_INT(coap::block_size(0), 16);
    CHECK_EQ_INT(coap::block_size(6), 1024);

    coap::Message path_msg;
    CHECK(coap::set_path(path_msg, "/v1/a/upd/") == Status::Ok);
    CHECK(path_msg.path_view() == "v1/a/upd");
    CHECK(coap::set_path(path_msg, "a/b") == Status::Ok);
    CHECK(path_msg.path_view() == "a/b");
    CHECK(coap::set_query(path_msg, "?token=abc") == Status::Ok);
    CHECK(path_msg.query_view() == "token=abc");
    const std::string bad_path("a\0b", 3);
    CHECK(coap::set_path(path_msg, bad_path) == Status::InvalidArg);
    CHECK(coap::set_query(path_msg, bad_path) == Status::InvalidArg);
    const std::string too_long(COGITOR_COAP_PATH_MAX + 1, 'x');
    CHECK(coap::set_path(path_msg, too_long) == Status::NoMem);
    const std::string long_query(COGITOR_COAP_QUERY_MAX + 1, 'q');
    CHECK(coap::set_query(path_msg, long_query) == Status::NoMem);

    const std::string payload = "{\"v\":1}";
    coap::Message msg;
    msg.type = coap::Type::Con;
    msg.code = coap::kPost;
    msg.mid = 0x1234;
    msg.token[0] = 0xAA;
    msg.token[1] = 0xBB;
    msg.token_len = 2;
    msg.has_observe = true;
    msg.observe = 0;
    CHECK(coap::set_path(msg, "v1/a/upd") == Status::Ok);
    msg.has_content_format = true;
    msg.content_format = coap::kFormatJson;
    CHECK(coap::set_query(msg, "a=1&b=2") == Status::Ok);
    msg.has_accept = true;
    msg.accept = coap::kFormatCbor;
    msg.has_block2 = true;
    msg.block2 = coap::make_block(2, true, 4);
    msg.has_block1 = true;
    msg.block1 = coap::make_block(3, false, 3);
    msg.has_size2 = true;
    msg.size2 = 1024;
    msg.has_size1 = true;
    msg.size1 = 2048;
    msg.payload = reinterpret_cast<const uint8_t*>(payload.data());
    msg.payload_len = static_cast<uint16_t>(payload.size());

    const std::vector<uint8_t> raw = encode_msg(msg);
    CHECK(!raw.empty());
    CHECK_EQ_INT(raw[0], 0x42);
    CHECK_EQ_INT(raw[1], coap::kPost);
    bool ok = false;
    const coap::Message dec = decode_msg(raw, &ok);
    CHECK(ok);
    CHECK(dec.type == coap::Type::Con);
    CHECK_EQ_INT(dec.code, coap::kPost);
    CHECK_EQ_INT(dec.mid, 0x1234);
    CHECK_EQ_INT(dec.token_len, 2);
    CHECK(dec.token[0] == 0xAA && dec.token[1] == 0xBB);
    CHECK(dec.has_observe && dec.observe == 0);
    CHECK(dec.path_view() == "v1/a/upd");
    CHECK(dec.has_content_format && dec.content_format == coap::kFormatJson);
    CHECK(dec.query_view() == "a=1&b=2");
    CHECK(dec.has_accept && dec.accept == coap::kFormatCbor);
    CHECK(dec.has_block2 && dec.block2 == msg.block2);
    CHECK(dec.has_block1 && dec.block1 == msg.block1);
    CHECK(dec.has_size2 && dec.size2 == 1024);
    CHECK(dec.has_size1 && dec.size1 == 2048);
    CHECK(payload_string(dec.payload_view()) == payload);

    // Extended option delta/len: Size1 delta 33 plus long segment/query lengths.
    coap::Message ext;
    ext.code = coap::kGet;
    const std::string long_seg(20, 's');
    const std::string long_q(COGITOR_COAP_QUERY_MAX, 'q');
    CHECK(coap::set_path(ext, long_seg) == Status::Ok);
    CHECK(coap::set_query(ext, long_q) == Status::Ok);
    ext.has_size1 = true;
    ext.size1 = 300;
    ext.payload = reinterpret_cast<const uint8_t*>("p");
    ext.payload_len = 1;
    const std::vector<uint8_t> ext_raw = encode_msg(ext);
    CHECK(!ext_raw.empty());
    bool ext_ok = false;
    const coap::Message ext_dec = decode_msg(ext_raw, &ext_ok);
    CHECK(ext_ok);
    CHECK(ext_dec.path_view() == long_seg);
    CHECK(ext_dec.query_view() == long_q);
    CHECK(ext_dec.has_size1 && ext_dec.size1 == 300);
    CHECK(payload_string(ext_dec.payload_view()) == "p");

    // Unknown elective option with 2-byte length extension is skipped.
    {
        std::vector<uint8_t> custom = {0x40, coap::kGet, 0x00, 0x01,
                                       0xEE, 0x00, 0x1F, 0x00, 0x00};
        custom.resize(custom.size() + 269, 0x5A);
        custom.push_back(0xFF);
        custom.push_back('o');
        custom.push_back('k');
        coap::Message parsed;
        bool critical = false;
        CHECK(coap::decode(custom, parsed, &critical) == Status::Ok);
        CHECK(!critical);
        CHECK(payload_string(parsed.payload_view()) == "ok");
    }
    // Unknown critical option (If-Match = 1) -> Unsupported.
    {
        const std::vector<uint8_t> custom = {0x40, coap::kGet, 0x00, 0x01, 0x10};
        coap::Message parsed;
        bool critical = false;
        CHECK(coap::decode(custom, parsed, &critical) == Status::Unsupported);
        CHECK(critical);
    }

    // Empty CON (ping) roundtrip.
    coap::Message empty;
    empty.type = coap::Type::Con;
    empty.code = coap::kEmpty;
    empty.mid = 7;
    const std::vector<uint8_t> empty_raw = encode_msg(empty);
    CHECK_EQ_INT(empty_raw.size(), 4u);
    bool empty_ok = false;
    const coap::Message empty_dec = decode_msg(empty_raw, &empty_ok);
    CHECK(empty_ok);
    CHECK(empty_dec.code == coap::kEmpty);
    CHECK_EQ_INT(empty_dec.mid, 7);

    // Encoder validation.
    std::array<uint8_t, 32> small{};
    size_t written = 0;
    {
        coap::Message bad = empty;
        bad.token_len = 1;
        CHECK(coap::encode(bad, small, written) == Status::InvalidArg);
    }
    coap::Message bad_payload;
    bad_payload.code = coap::kPost;
    bad_payload.payload_len = 2;
    bad_payload.payload = nullptr;
    CHECK(coap::encode(bad_payload, small, written) == Status::InvalidArg);
    coap::Message bad_szx;
    bad_szx.code = coap::kGet;
    bad_szx.has_block1 = true;
    bad_szx.block1 = coap::make_block(0, false, 7);
    CHECK(coap::encode(bad_szx, small, written) == Status::InvalidArg);
    coap::Message too_big;
    too_big.code = coap::kGet;
    CHECK(coap::set_path(too_big, "v1/a") == Status::Ok);
    std::array<uint8_t, 8> tiny{};
    CHECK(coap::encode(too_big, tiny, written) == Status::NoMem);
    coap::Message bad_token;
    bad_token.code = coap::kGet;
    bad_token.token_len = 9;
    CHECK(coap::encode(bad_token, small, written) == Status::InvalidArg);

    // Decoder validation.
    {
        coap::Message m;
        CHECK(coap::decode(std::array<uint8_t, 3>{0x40, 1, 0}, m) == Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 4>{0x80, 1, 0, 0}, m) == Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 4>{0x49, 1, 0, 0}, m) == Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 4>{0x41, 1, 0, 0}, m) == Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 4>{0x70, coap::kGet, 0, 1}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 5>{0x40, 0, 0, 1, 0xAA}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 5>{0x40, 1, 0, 1, 0xFF}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 6>{0x40, 1, 0, 1, 0xF0, 0x00}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 6>{0x40, 1, 0, 1, 0x0F, 0x00}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 5>{0x40, 1, 0, 1, 0xD0}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 7>{0x40, 1, 0, 1, 0x61, 0x00, 0xFF}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 8>{0x40, 1, 0, 1, 0xC1, 0x00, 0x01, 0x02}, m) ==
              Status::ParseError);
        CHECK(coap::decode(std::array<uint8_t, 7>{0x40, 1, 0, 1, 0xB2, 'a', 0x00}, m) ==
              Status::ParseError);
        std::vector<uint8_t> over = {0x40, coap::kGet, 0, 1, 0xBD,
                                     static_cast<uint8_t>(COGITOR_COAP_PATH_MAX + 1 - 13)};
        over.resize(over.size() + COGITOR_COAP_PATH_MAX + 1, 'x');
        CHECK(coap::decode(over, m) == Status::ParseError);
        const std::vector<uint8_t> dup = {0x40, coap::kGet, 0, 1, 0x61, 0x01, 0x01, 0x02};
        CHECK(coap::decode(dup, m) == Status::ParseError);
    }
}

void test_coap_client_basic()
{
    FakeDatagram link;
    link.open_flag = true;
    coap::Client client;
    client.set_clock(&fake_clock);
    client.set_link(&link);

    auto& cap = g_basic;
    cap = {};
    client.set_event_handler(&basic_event);

    g_now = 100;
    const std::string body = "{\"t\":1}";
    Status st = client.request(
        coap::kPost, "/v1/t", "",
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(body.data()), body.size()),
        77);
    CHECK(st == Status::Ok);
    CHECK_EQ_INT(client.pending_count(), 1);
    CHECK_EQ_INT(link.sent.size(), 1u);
    bool ok = false;
    coap::Message req = decode_msg(link.sent[0], &ok);
    CHECK(ok);
    CHECK(req.type == coap::Type::Con);
    CHECK_EQ_INT(req.code, coap::kPost);
    CHECK(req.path_view() == "v1/t");
    CHECK(req.has_content_format && req.content_format == coap::kFormatJson);
    CHECK(req.token_len > 0);
    CHECK(payload_string(req.payload_view()) == body);

    const std::string resp_body = "{\"ok\":1}";
    coap::Message resp = make_response(link.sent[0], coap::kContent, resp_body);
    resp.has_content_format = true;
    resp.content_format = coap::kFormatJson;
    link.push_rx(encode_msg(resp));
    client.poll(0);
    CHECK_EQ_INT(cap.count, 1);
    CHECK(cap.kind == coap::EventKind::Response);
    CHECK_EQ_INT(cap.tag, 77);
    CHECK_EQ_INT(cap.code, coap::kContent);
    CHECK(std::string_view(cap.path, cap.path_len) == "v1/t");
    CHECK(cap.payload == resp_body);
    CHECK_EQ_INT(client.pending_count(), 0);
    CHECK_EQ_INT(link.sent.size(), 1u);

    // Separate response: empty ACK extends deadline; CON response is ACKed.
    cap = {};
    st = client.request(coap::kGet, "v1/a", "", {}, 88);
    CHECK(st == Status::Ok);
    CHECK_EQ_INT(link.sent.size(), 2u);
    const std::vector<uint8_t> req2_raw = link.sent.back();
    coap::Message req2 = decode_msg(req2_raw);
    coap::Message empty_ack;
    empty_ack.type = coap::Type::Ack;
    empty_ack.code = coap::kEmpty;
    empty_ack.mid = req2.mid;
    link.push_rx(encode_msg(empty_ack));
    client.poll(0);
    CHECK_EQ_INT(client.pending_count(), 1);
    g_now += 4000;
    client.tick();
    CHECK_EQ_INT(client.pending_count(), 1);
    CHECK_EQ_INT(cap.count, 0);
    coap::Message sep = make_response(req2_raw, coap::kContent, "sep", coap::Type::Con);
    sep.mid = 0x7777;
    link.push_rx(encode_msg(sep));
    const size_t sent_before = link.sent.size();
    client.poll(0);
    CHECK_EQ_INT(cap.count, 1);
    CHECK(cap.payload == "sep");
    CHECK_EQ_INT(client.pending_count(), 0);
    CHECK_EQ_INT(link.sent.size(), sent_before + 1);
    coap::Message ack = decode_msg(link.sent.back(), &ok);
    CHECK(ok);
    CHECK(ack.type == coap::Type::Ack);
    CHECK(ack.code == coap::kEmpty);
    CHECK_EQ_INT(ack.mid, 0x7777);

    // Retransmission + timeout.
    cap = {};
    st = client.request(coap::kPost, "v1/e", "", {}, 5);
    CHECK(st == Status::Ok);
    const size_t first_tx = link.sent.size();
    const coap::Message sent_req = decode_msg(link.sent.back());
    g_now += 2000;
    client.tick();
    CHECK_EQ_INT(link.sent.size(), first_tx + 1);
    const coap::Message retrans = decode_msg(link.sent.back());
    CHECK_EQ_INT(retrans.mid, sent_req.mid);
    CHECK_EQ_INT(retrans.token_len, sent_req.token_len);
    CHECK(std::memcmp(retrans.token, sent_req.token, sent_req.token_len) == 0);
    g_now += 5000;
    client.tick();
    CHECK_EQ_INT(link.sent.size(), first_tx + 1);
    CHECK_EQ_INT(cap.count, 1);
    CHECK(cap.kind == coap::EventKind::RequestFailed);
    CHECK(cap.status == Status::Timeout);
    CHECK_EQ_INT(cap.tag, 5);
    CHECK_EQ_INT(client.pending_count(), 0);

    // Separate timeout budget.
    cap = {};
    st = client.request(coap::kPost, "v1/e", "", {}, 6);
    const coap::Message req3 = decode_msg(link.sent.back());
    coap::Message ack3;
    ack3.type = coap::Type::Ack;
    ack3.code = coap::kEmpty;
    ack3.mid = req3.mid;
    link.push_rx(encode_msg(ack3));
    client.poll(0);
    g_now += 5000;
    client.tick();
    CHECK_EQ_INT(cap.count, 0);
    g_now += 10000;
    client.tick();
    CHECK_EQ_INT(cap.count, 1);
    CHECK(cap.kind == coap::EventKind::RequestFailed);
    CHECK(cap.status == Status::Timeout);

    // RST fails pending request.
    cap = {};
    st = client.request(coap::kGet, "v1/a", "", {}, 9);
    const coap::Message rst_req = decode_msg(link.sent.back());
    coap::Message rst;
    rst.type = coap::Type::Rst;
    rst.code = coap::kEmpty;
    rst.mid = rst_req.mid;
    link.push_rx(encode_msg(rst));
    client.poll(0);
    CHECK_EQ_INT(cap.count, 1);
    CHECK(cap.kind == coap::EventKind::RequestFailed);
    CHECK(cap.status == Status::IoError);

    // Error response passes through.
    cap = {};
    st = client.request(coap::kGet, "v1/a", "", {}, 10);
    coap::Message err = make_response(link.sent.back(), coap::kNotFound, "");
    link.push_rx(encode_msg(err));
    client.poll(0);
    CHECK_EQ_INT(cap.count, 1);
    CHECK(cap.kind == coap::EventKind::Response);
    CHECK_EQ_INT(cap.code, coap::kNotFound);

    // Malformed datagram ignored; CON malformed gets RST.
    const size_t sent_before_bad = link.sent.size();
    link.push_rx({0x40, coap::kGet, 0x12, 0x34, 0xFF});
    client.poll(0);
    CHECK_EQ_INT(cap.count, 1);
    CHECK_EQ_INT(link.sent.size(), sent_before_bad + 1);
    const coap::Message bad_rst = decode_msg(link.sent.back());
    CHECK(bad_rst.type == coap::Type::Rst);
    CHECK_EQ_INT(bad_rst.mid, 0x1234);

    // Queue full + urgent preemption of oldest non-urgent slot.
    for (int i = 0; i < COGITOR_COAP_MAX_PENDING; ++i) {
        CHECK(client.request(coap::kPost, "v1/t", "", {}, static_cast<uint16_t>(100 + i)) ==
              Status::Ok);
    }
    CHECK_EQ_INT(client.pending_count(), COGITOR_COAP_MAX_PENDING);
    CHECK(client.request(coap::kPost, "v1/t", "", {}, 999) == Status::Busy);
    CHECK(client.request(coap::kPost, "v1/t", "", {}, 998, true) == Status::Ok);
    CHECK_EQ_INT(client.pending_count(), COGITOR_COAP_MAX_PENDING);
    CHECK_EQ_INT(cap.kind, coap::EventKind::RequestFailed);
    CHECK_EQ_INT(cap.tag, 100);
    CHECK(cap.status == Status::Busy);
    client.reset();
    CHECK_EQ_INT(client.pending_count(), 0);
}

void test_coap_client_observe()
{
    FakeDatagram link;
    link.open_flag = true;
    coap::Client client;
    client.set_clock(&fake_clock);
    client.set_link(&link);
    g_now = 0;

    auto& cap = g_observe;
    cap = {};
    client.set_event_handler(&observe_event);

    uint16_t handle = 0;
    CHECK(client.observe("v1/r/cmd", "", 3, &handle) == Status::Ok);
    CHECK(handle != 0);
    CHECK_EQ_INT(client.observe_count(), 1);
    CHECK(client.has_observe("/v1/r/cmd"));
    CHECK(client.observe("v1/r/cmd", "", 3, nullptr) == Status::Busy);
    CHECK_EQ_INT(link.sent.size(), 1u);
    bool ok = false;
    coap::Message obs_req = decode_msg(link.sent[0], &ok);
    CHECK(ok);
    CHECK_EQ_INT(obs_req.code, coap::kGet);
    CHECK(obs_req.path_view() == "v1/r/cmd");
    CHECK(obs_req.has_observe && obs_req.observe == 0);

    coap::Message ack = make_response(link.sent[0], coap::kContent, "{}");
    ack.has_observe = true;
    ack.observe = 7;
    link.push_rx(encode_msg(ack));
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 1);
    CHECK(cap.payload == "{}");
    CHECK_EQ_INT(cap.failed, 0);
    CHECK_EQ_INT(client.observe_count(), 1);

    // CON notification -> ACKed; sequence advances.
    coap::Message note = make_response(link.sent[0], coap::kContent, "{\"r\":1}",
                                       coap::Type::Con);
    note.mid = 0x4444;
    note.has_observe = true;
    note.observe = 8;
    link.push_rx(encode_msg(note));
    const size_t sent_before = link.sent.size();
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 2);
    CHECK(cap.payload == "{\"r\":1}");
    CHECK_EQ_INT(cap.observe, 8);
    CHECK_EQ_INT(link.sent.size(), sent_before + 1);
    const coap::Message nack = decode_msg(link.sent.back());
    CHECK(nack.type == coap::Type::Ack && nack.code == coap::kEmpty && nack.mid == 0x4444);

    // Stale sequences ignored.
    coap::Message stale = note;
    stale.type = coap::Type::Non;
    stale.observe = 8;
    link.push_rx(encode_msg(stale));
    stale.observe = 7;
    link.push_rx(encode_msg(stale));
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 2);

    // Serial number wrap across 24-bit boundary.
    uint16_t wrap_handle = 0;
    CHECK(client.observe("v1/o/upd", "", 6, &wrap_handle) == Status::Ok);
    const std::vector<uint8_t> wrap_raw = link.sent.back();
    coap::Message wrap_ack = make_response(wrap_raw, coap::kContent, "{}");
    wrap_ack.has_observe = true;
    wrap_ack.observe = 0x00FFFFFDu;
    link.push_rx(encode_msg(wrap_ack));
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 3);
    coap::Message wrap = make_response(wrap_raw, coap::kContent, "wrap", coap::Type::Non);
    wrap.has_observe = true;
    wrap.observe = 0x00FFFFFEu;
    link.push_rx(encode_msg(wrap));
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 4);
    wrap.observe = 0x00FFFFFFu;
    link.push_rx(encode_msg(wrap));
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 5);
    wrap.observe = 0x00000000u;
    link.push_rx(encode_msg(wrap));
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 6);
    wrap.observe = 0x00FFFFFEu;
    link.push_rx(encode_msg(wrap));
    client.poll(0);
    CHECK_EQ_INT(cap.notifications, 6);
    client.unobserve(wrap_handle);
    CHECK_EQ_INT(client.observe_count(), 1);

    // Error notification terminates observe.
    coap::Message gone = make_response(link.sent[0], coap::kNotFound, "not found");
    link.push_rx(encode_msg(gone));
    client.poll(0);
    CHECK_EQ_INT(cap.failed, 1);
    CHECK_EQ_INT(cap.fail_code, coap::kNotFound);
    CHECK_EQ_INT(client.observe_count(), 0);
    CHECK(!client.has_observe("v1/r/cmd"));

    // Unobserve sends NON GET Observe=1 with the same token.
    uint16_t handle2 = 0;
    CHECK(client.observe("v1/a/upd", "", 4, &handle2) == Status::Ok);
    const std::vector<uint8_t> obs_raw = link.sent.back();
    coap::Message obs2 = decode_msg(obs_raw);
    coap::Message ack2 = make_response(obs_raw, coap::kContent, "{}");
    ack2.has_observe = true;
    ack2.observe = 1;
    link.push_rx(encode_msg(ack2));
    client.poll(0);
    CHECK(client.has_observe("v1/a/upd"));
    const size_t before_unobs = link.sent.size();
    client.unobserve(handle2);
    CHECK_EQ_INT(client.observe_count(), 0);
    CHECK_EQ_INT(link.sent.size(), before_unobs + 1);
    const coap::Message un = decode_msg(link.sent.back());
    CHECK(un.type == coap::Type::Non);
    CHECK_EQ_INT(un.code, coap::kGet);
    CHECK(un.has_observe && un.observe == 1);
    CHECK_EQ_INT(un.token_len, obs2.token_len);
    CHECK(std::memcmp(un.token, obs2.token, obs2.token_len) == 0);

    // Registration failure emits ObserveFailed.
    CHECK(client.observe("v1/o/upd", "", 5, &handle) == Status::Ok);
    coap::Message deny = make_response(link.sent.back(), coap::kForbidden, "");
    link.push_rx(encode_msg(deny));
    client.poll(0);
    CHECK_EQ_INT(cap.failed, 2);
    CHECK_EQ_INT(cap.fail_code, coap::kForbidden);
    CHECK_EQ_INT(client.observe_count(), 0);

    // Observe retransmission before ack.
    CHECK(client.observe("v1/o/upd", "", 5, &handle) == Status::Ok);
    const size_t tx = link.sent.size();
    const coap::Message last_req = decode_msg(link.sent.back());
    g_now += 2000;
    client.tick();
    CHECK_EQ_INT(link.sent.size(), tx + 1);
    const coap::Message retx = decode_msg(link.sent.back());
    CHECK_EQ_INT(retx.mid, last_req.mid);
    CHECK_EQ_INT(retx.token_len, last_req.token_len);
    CHECK(std::memcmp(retx.token, last_req.token, last_req.token_len) == 0);
    client.reset();
    CHECK_EQ_INT(client.observe_count(), 0);
}

void test_coap_client_blockwise()
{
    FakeDatagram link;
    link.open_flag = true;
    coap::Client client;
    client.set_clock(&fake_clock);
    client.set_link(&link);
    g_now = 0;

    auto& cap = g_block;
    cap = {};
    client.set_event_handler(&block_event);

    // Block1 upload: 300 bytes -> 256 + 44 (szx=4).
    std::string upload(300, 'u');
    for (size_t i = 0; i < upload.size(); ++i) {
        upload[i] = static_cast<char>('a' + (i % 26));
    }
    Status st = client.request(
        coap::kPost, "v1/t", "",
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(upload.data()), upload.size()),
        11);
    CHECK(st == Status::Ok);
    CHECK_EQ_INT(link.sent.size(), 1u);
    bool ok = false;
    coap::Message b1 = decode_msg(link.sent.back(), &ok);
    CHECK(ok);
    CHECK(b1.has_block1 && coap::block_num(b1.block1) == 0 && coap::block_more(b1.block1) &&
          coap::block_szx(b1.block1) == 4);
    CHECK(b1.has_size1 && b1.size1 == 300);
    CHECK(payload_string(b1.payload_view()) == upload.substr(0, 256));

    coap::Message cont = make_response(link.sent.back(), coap::kContinue, "");
    cont.has_block1 = true;
    cont.block1 = coap::make_block(0, true, 4);
    link.push_rx(encode_msg(cont));
    client.poll(0);
    CHECK_EQ_INT(cap.failures, 0);
    CHECK_EQ_INT(cap.responses, 0);
    CHECK_EQ_INT(link.sent.size(), 2u);
    b1 = decode_msg(link.sent.back());
    CHECK(b1.has_block1 && coap::block_num(b1.block1) == 1 && !coap::block_more(b1.block1) &&
          coap::block_szx(b1.block1) == 4);
    CHECK(!b1.has_size1);
    CHECK(payload_string(b1.payload_view()) == upload.substr(256, 44));

    coap::Message changed = make_response(link.sent.back(), coap::kChanged, "");
    link.push_rx(encode_msg(changed));
    client.poll(0);
    CHECK_EQ_INT(cap.responses, 1);
    CHECK_EQ_INT(cap.code, coap::kChanged);
    CHECK_EQ_INT(client.pending_count(), 0);

    // Mismatched Continue block -> ParseError.
    cap = {};
    st = client.request(
        coap::kPost, "v1/t", "",
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(upload.data()), upload.size()),
        12);
    CHECK(st == Status::Ok);
    coap::Message wrong_cont = make_response(link.sent.back(), coap::kContinue, "");
    wrong_cont.has_block1 = true;
    wrong_cont.block1 = coap::make_block(5, true, 4);
    link.push_rx(encode_msg(wrong_cont));
    client.poll(0);
    CHECK_EQ_INT(cap.failures, 1);
    CHECK(cap.status == Status::ParseError);

    // 4.13 downshifts szx (64-byte blocks) and restarts from block 0.
    cap = {};
    st = client.request(
        coap::kPost, "v1/t", "",
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(upload.data()), upload.size()),
        13);
    CHECK(st == Status::Ok);
    const std::vector<uint8_t> first_raw = link.sent.back();
    coap::Message too_large = make_response(first_raw, coap::kRequestEntityTooLarge, "");
    too_large.has_block1 = true;
    too_large.block1 = coap::make_block(0, false, 2);
    link.push_rx(encode_msg(too_large));
    client.poll(0);
    CHECK_EQ_INT(cap.failures, 0);
    const size_t down_szx = 2;
    const size_t down_block = coap::block_size(static_cast<uint8_t>(down_szx));
    const size_t total_blocks = (upload.size() + down_block - 1) / down_block;
    for (size_t num = 0; num < total_blocks; ++num) {
        b1 = decode_msg(link.sent.back());
        const size_t chunk = num + 1 < total_blocks ? down_block : upload.size() - num * down_block;
        const bool more = num + 1 < total_blocks;
        CHECK(coap::block_szx(b1.block1) == down_szx);
        CHECK(coap::block_num(b1.block1) == num);
        CHECK(coap::block_more(b1.block1) == more);
        CHECK(payload_string(b1.payload_view()) == upload.substr(num * down_block, chunk));
        if (num == 0) {
            CHECK(b1.has_size1 && b1.size1 == 300);
            CHECK(std::memcmp(b1.token, decode_msg(first_raw).token, b1.token_len) == 0);
        } else {
            CHECK(!b1.has_size1);
        }
        if (more) {
            cont = make_response(link.sent.back(), coap::kContinue, "");
            cont.has_block1 = true;
            cont.block1 = coap::make_block(static_cast<uint32_t>(num), true,
                                           static_cast<uint8_t>(down_szx));
            link.push_rx(encode_msg(cont));
            client.poll(0);
        }
    }
    changed = make_response(link.sent.back(), coap::kChanged, "");
    link.push_rx(encode_msg(changed));
    client.poll(0);
    CHECK_EQ_INT(cap.responses, 1);

    // Block2 download: 150 bytes in szx=2 (64-byte) blocks.
    cap = {};
    st = client.request(coap::kGet, "v1/a", "token=x", {}, 21);
    CHECK(st == Status::Ok);
    const std::vector<uint8_t> get_raw = link.sent.back();
    link.sent.clear();
    const std::string block0(64, 'A');
    const std::string block1(64, 'B');
    const std::string block2(22, 'C');
    coap::Message r0 = make_response(get_raw, coap::kContent, block0);
    r0.has_block2 = true;
    r0.block2 = coap::make_block(0, true, 2);
    link.push_rx(encode_msg(r0));
    client.poll(0);
    CHECK_EQ_INT(cap.responses, 0);
    CHECK_EQ_INT(link.sent.size(), 1u);
    coap::Message next = decode_msg(link.sent.back());
    CHECK(next.has_block2 && coap::block_num(next.block2) == 1 &&
          !coap::block_more(next.block2) && coap::block_szx(next.block2) == 2);
    CHECK(next.payload_view().empty());
    CHECK_EQ_INT(next.token_len, decode_msg(get_raw).token_len);
    CHECK(next.path_view() == "v1/a");
    CHECK(next.query_view() == "token=x");

    coap::Message r1 = make_response(link.sent.back(), coap::kContent, block1);
    r1.has_block2 = true;
    r1.block2 = coap::make_block(1, true, 2);
    link.push_rx(encode_msg(r1));
    client.poll(0);
    CHECK_EQ_INT(cap.responses, 0);
    CHECK_EQ_INT(link.sent.size(), 2u);
    const coap::Message next2 = decode_msg(link.sent.back());
    CHECK(coap::block_num(next2.block2) == 2 && !coap::block_more(next2.block2));

    coap::Message r2 = make_response(link.sent.back(), coap::kContent, block2);
    r2.has_block2 = true;
    r2.block2 = coap::make_block(2, false, 2);
    link.push_rx(encode_msg(r2));
    client.poll(0);
    CHECK_EQ_INT(cap.responses, 1);
    CHECK(cap.payload == block0 + block1 + block2);
    CHECK_EQ_INT(client.pending_count(), 0);

    // First Block2 block with non-zero number is rejected.
    cap = {};
    st = client.request(coap::kGet, "v1/a", "", {}, 22);
    CHECK(st == Status::Ok);
    coap::Message bad_block = make_response(link.sent.back(), coap::kContent, block0);
    bad_block.has_block2 = true;
    bad_block.block2 = coap::make_block(1, true, 2);
    link.push_rx(encode_msg(bad_block));
    client.poll(0);
    CHECK_EQ_INT(cap.failures, 1);
    CHECK(cap.status == Status::ParseError);

    // Block2 overflow beyond COGITOR_COAP_BLOCKWISE_MAX.
    cap = {};
    st = client.request(coap::kGet, "v1/a", "", {}, 23);
    CHECK(st == Status::Ok);
    bool overflow = false;
    const uint8_t szx = 2;
    const size_t bsz = coap::block_size(szx);
    for (size_t i = 0; i < COGITOR_COAP_BLOCKWISE_MAX / bsz + 2; ++i) {
        const std::string chunk(bsz, 'x');
        coap::Message r = make_response(link.sent.back(), coap::kContent, chunk);
        r.has_block2 = true;
        r.block2 = coap::make_block(static_cast<uint32_t>(i), true, szx);
        link.push_rx(encode_msg(r));
        client.poll(0);
        if (cap.failures > 0) {
            overflow = true;
            break;
        }
    }
    CHECK(overflow);
    CHECK(cap.status == Status::NoMem);

    // Concurrent Block2 assembly rejects the second stream.
    cap = {};
    CHECK(client.request(coap::kGet, "v1/a", "", {}, 30) == Status::Ok);
    const std::vector<uint8_t> req_a = link.sent.back();
    CHECK(client.request(coap::kGet, "v1/a", "", {}, 31) == Status::Ok);
    const std::vector<uint8_t> req_b = link.sent.back();
    coap::Message ra = make_response(req_a, coap::kContent, block0);
    ra.has_block2 = true;
    ra.block2 = coap::make_block(0, true, 2);
    link.push_rx(encode_msg(ra));
    client.poll(0);
    coap::Message rb = make_response(req_b, coap::kContent, block0);
    rb.has_block2 = true;
    rb.block2 = coap::make_block(0, true, 2);
    link.push_rx(encode_msg(rb));
    client.poll(0);
    CHECK_EQ_INT(cap.failures, 1);
    CHECK(cap.status == Status::NoMem);

    // Oversized local payload rejected before sending.
    const std::string too_big(COGITOR_COAP_PAYLOAD_MAX + 1, 'z');
    CHECK(client.request(
              coap::kPost, "v1/t", "",
              std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(too_big.data()),
                                       too_big.size())) == Status::NoMem);
}

void test_coap_transport_plain()
{
    FakeDatagram link;
    DeviceConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.product_id = "prod";
    cfg.device_id = "dev1";
    cfg.access_token = "a b/c+=";
    CoapTransportOptions opts;
    opts.security = CoapSecurity::PlainUdp;
    opts.clock = &fake_clock;
    opts.epoch_clock = &fake_epoch;
    opts.heartbeat_s = 60;
    opts.keepalive_s = 0;
    opts.reconnect_min_ms = 1000;
    opts.reconnect_max_ms = 4000;
    g_now = 0;
    g_epoch = 1000;

    CoapTransport transport(link, cfg, opts);
    g_connected_calls = 0;
    g_disconnected_calls = 0;
    g_messages = 0;
    g_last_channel = Channel::Status;
    g_last_payload.clear();
    transport.on_connected = &test_on_connected;
    transport.on_disconnected = &test_on_disconnected;
    transport.on_message = &test_on_message;

    CHECK(!transport.connected());
    CHECK(transport.send(Channel::Telemetry, "{}") == Status::Closed);
    CHECK(transport.start() == Status::Ok);
    CHECK(transport.connected());
    CHECK_EQ_INT(g_connected_calls, 1);
    CHECK_EQ_INT(link.open_calls, 1);
    CHECK(link.last_host == "127.0.0.1");
    CHECK_EQ_INT(link.last_port, 5683);
    CHECK_EQ_INT(link.sent.size(), 4u);

    bool ok = false;
    const char* obs_paths[] = {"v1/r/cmd", "v1/a/upd", "v1/o/upd"};
    for (int i = 0; i < 3; ++i) {
        const coap::Message m = decode_msg(link.sent[static_cast<size_t>(i)], &ok);
        CHECK(ok);
        CHECK(m.type == coap::Type::Con);
        CHECK_EQ_INT(m.code, coap::kGet);
        CHECK(m.has_observe && m.observe == 0);
        CHECK(m.query_view() == "token=a%20b%2Fc%2B%3D");
        CHECK(m.path_view() == obs_paths[i]);
    }
    coap::Message hb = decode_msg(link.sent[3], &ok);
    CHECK(ok);
    CHECK_EQ_INT(hb.code, coap::kPost);
    CHECK(hb.path_view() == "v1/s");
    CHECK(hb.query_view() == "token=a%20b%2Fc%2B%3D");
    CHECK(payload_string(hb.payload_view()) == "{\"id\":\"1\",\"online\":true}");

    // Acknowledge initial observes and heartbeat so timers stay quiet.
    const std::vector<uint8_t> obs_r_raw = link.sent[0];
    const std::vector<uint8_t> hb1_raw = link.sent[3];
    for (int i = 0; i < 3; ++i) {
        coap::Message a = make_response(link.sent[static_cast<size_t>(i)], coap::kContent, "{}");
        a.has_observe = true;
        a.observe = 1;
        link.push_rx(encode_msg(a));
    }
    link.push_rx(encode_msg(make_response(hb1_raw, coap::kChanged, "")));
    transport.poll(0);
    CHECK_EQ_INT(g_messages, 0);
    CHECK_EQ_INT(g_disconnected_calls, 0);

    // Heartbeat with synced epoch includes ts.
    g_epoch = 1704067200123ULL;
    g_now = 60000;
    link.sent.clear();
    transport.poll(0);
    CHECK_EQ_INT(link.sent.size(), 1u);
    hb = decode_msg(link.sent.back());
    CHECK(hb.path_view() == "v1/s");
    CHECK(payload_string(hb.payload_view()) ==
          "{\"id\":\"2\",\"online\":true,\"ts\":1704067200123}");
    link.push_rx(encode_msg(make_response(link.sent.back(), coap::kChanged, "")));
    transport.poll(0);

    // Uplink mapping and authentication query.
    link.sent.clear();
    CHECK(transport.send(Channel::Telemetry, "{\"t\":1}") == Status::Ok);
    CHECK(transport.send(Channel::AttrReport, "{\"a\":1}") == Status::Ok);
    CHECK(transport.send(Channel::Events, "{\"e\":1}") == Status::Ok);
    CHECK(transport.send(Channel::Logs, "{\"l\":1}") == Status::Ok);
    CHECK(transport.send(Channel::RpcResponse, "{\"r\":1}") == Status::Ok);
    CHECK(transport.send(Channel::NtpRequest, "{\"ntp\":1}") == Status::Ok);
    CHECK(transport.send(Channel::OtaProgress, "{\"o\":1}") == Status::Ok);
    CHECK(transport.send(Channel::AttrRequest, "{\"ignored\":1}") == Status::Ok);
    CHECK(transport.send(Channel::OtaVersion, "{\"v\":1}") == Status::Ok);
    CHECK_EQ_INT(link.sent.size(), 9u);

    coap::Message m = decode_msg(link.sent[0], &ok);
    CHECK(ok && m.code == coap::kPost && m.path_view() == "v1/t" && m.has_content_format &&
          m.content_format == coap::kFormatJson);
    CHECK(decode_msg(link.sent[1]).path_view() == "v1/a");
    CHECK(decode_msg(link.sent[1]).query_view() == "token=a%20b%2Fc%2B%3D");
    CHECK(decode_msg(link.sent[2]).path_view() == "v1/e");
    CHECK(decode_msg(link.sent[3]).path_view() == "v1/l");
    CHECK(decode_msg(link.sent[4]).path_view() == "v1/r/res");
    CHECK(decode_msg(link.sent[5]).path_view() == "v1/ntp");
    CHECK(decode_msg(link.sent[6]).path_view() == "v1/o/prog");
    m = decode_msg(link.sent[7]);
    CHECK(m.code == coap::kGet && m.path_view() == "v1/a" && !m.has_content_format &&
          m.payload_view().empty());
    CHECK(decode_msg(link.sent[8]).path_view() == "v1/o/ver");

    // Invalid send arguments.
    CHECK(transport.send(Channel::Telemetry, "") == Status::InvalidArg);
    CHECK(transport.send(Channel::RpcRequest, "{}") == Status::InvalidArg);
    CHECK(transport.send(Channel::OtaUpdate, "{}") == Status::InvalidArg);

    // Responses routed by pending tag.
    const std::vector<uint8_t> ntp_req = link.sent[5];
    const std::string ntp_body =
        "{\"deviceSendTime\":1,\"serverRecvTime\":2,\"serverSendTime\":3}";
    link.push_rx(encode_msg(make_response(ntp_req, coap::kContent, ntp_body)));
    transport.poll(0);
    CHECK_EQ_INT(g_messages, 1);
    CHECK(g_last_channel == Channel::NtpResponse);
    CHECK(g_last_payload == ntp_body);

    const std::vector<uint8_t> attr_req = link.sent[7];
    link.push_rx(encode_msg(make_response(attr_req, coap::kContent, "{\"desired\":1}")));
    transport.poll(0);
    CHECK_EQ_INT(g_messages, 2);
    CHECK(g_last_channel == Channel::AttrResponse);
    CHECK(g_last_payload == "{\"desired\":1}");

    // Observe notifications: "{}", null, empty and not-found payloads are filtered.
    const coap::Message obs_req = decode_msg(obs_r_raw);
    auto push_note = [&](std::string_view body, uint32_t seq, uint8_t code = coap::kContent) {
        coap::Message n = make_response(obs_r_raw, code, body, coap::Type::Non);
        n.token_len = obs_req.token_len;
        std::memcpy(n.token, obs_req.token, obs_req.token_len);
        n.has_observe = true;
        n.observe = seq;
        link.push_rx(encode_msg(n));
        transport.poll(0);
    };
    push_note("null", 2);
    push_note("not found", 3);
    push_note("Not Found", 4);
    push_note("", 5);
    CHECK_EQ_INT(g_messages, 2);
    push_note("{\"cmd\":1}", 6);
    CHECK_EQ_INT(g_messages, 3);
    CHECK(g_last_channel == Channel::RpcRequest);
    CHECK(g_last_payload == "{\"cmd\":1}");

    // Observe error triggers re-registration after backoff.
    coap::Message obs_gone = make_response(obs_r_raw, coap::kNotFound, "not found");
    obs_gone.has_observe = true;
    obs_gone.observe = 7;
    link.push_rx(encode_msg(obs_gone));
    transport.poll(0);
    CHECK_EQ_INT(g_messages, 3);
    link.sent.clear();
    g_now += 1000;
    transport.poll(0);
    CHECK_EQ_INT(link.sent.size(), 1u);
    const coap::Message rereg = decode_msg(link.sent.back());
    CHECK(rereg.code == coap::kGet && rereg.has_observe && rereg.observe == 0 &&
          rereg.path_view() == "v1/r/cmd");
    CHECK(rereg.query_view() == "token=a%20b%2Fc%2B%3D");

    // Stop unsubscribes remaining three observes and closes the link.
    link.sent.clear();
    transport.stop();
    CHECK(!transport.connected());
    CHECK_EQ_INT(g_disconnected_calls, 1);
    CHECK(!link.open_flag);
    CHECK_EQ_INT(link.sent.size(), 3u);
    for (const auto& raw : link.sent) {
        const coap::Message un = decode_msg(raw);
        CHECK(un.type == coap::Type::Non && un.code == coap::kGet && un.has_observe &&
              un.observe == 1);
    }
    transport.stop();
    CHECK_EQ_INT(g_disconnected_calls, 1);
    CHECK(transport.send(Channel::Telemetry, "{}") == Status::Closed);
}

// NAT bindings expire well before the MQTT-style heartbeat, so the transport must
// keep the association warm on its own: an empty CON every keepalive_s seconds.
void test_coap_transport_keepalive()
{
    FakeDatagram link;
    DeviceConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.product_id = "prod";
    cfg.device_id = "dev1";
    cfg.access_token = "tok";
    CoapTransportOptions opts;
    opts.security = CoapSecurity::PlainUdp;
    opts.clock = &fake_clock;
    opts.epoch_clock = &fake_epoch;
    opts.heartbeat_s = 0;
    opts.keepalive_s = 5;
    g_now = 0;
    g_epoch = 0;

    CoapTransport transport(link, cfg, opts);
    CHECK(transport.start() == Status::Ok);
    CHECK_EQ_INT(link.sent.size(), 4u);  // three observes plus the connect status

    auto ping_count = [&]() {
        size_t pings = 0;
        for (const auto& raw : link.sent) {
            const coap::Message m = decode_msg(raw);
            if (m.code == coap::kEmpty && m.type == coap::Type::Con &&
                m.payload_view().empty()) {
                ++pings;
            }
        }
        return pings;
    };

    link.sent.clear();
    g_now = 4999;
    transport.poll(0);
    transport.poll(0);
    CHECK_EQ_INT(ping_count(), 0u);

    link.sent.clear();
    g_now = 5000;
    transport.poll(0);
    CHECK_EQ_INT(ping_count(), 1u);

    // A stall costs one period, not a burst of catch-up pings.
    link.sent.clear();
    g_now = 15000;
    transport.poll(0);
    CHECK_EQ_INT(ping_count(), 1u);

    link.sent.clear();
    g_now = 20000;
    transport.poll(0);
    CHECK_EQ_INT(ping_count(), 1u);

    opts.keepalive_s = 0;
    CoapTransport quiet(link, cfg, opts);
    CHECK(quiet.start() == Status::Ok);
    link.sent.clear();
    g_now = 60000;
    quiet.poll(0);
    g_now = 120000;
    quiet.poll(0);
    CHECK_EQ_INT(ping_count(), 0u);
}

int g_sess_rpc_calls = 0;
std::string g_sess_rpc_params;

int sess_rpc_echo(std::string_view params, cogitor::JsonWriter& w)
{
    ++g_sess_rpc_calls;
    g_sess_rpc_params.assign(params.data(), params.size());
    w.raw(R"json({"echo":1})json");
    return 0;
}

int g_ntp_calls = 0;
cogitor::iot::NtpResult g_ntp_last{};

void obs_session_ntp(const cogitor::iot::NtpResult& result)
{
    ++g_ntp_calls;
    g_ntp_last = result;
}

struct CoapFakeStorage final : cogitor::hal::Storage {
    cogitor::Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override { return Status::Ok; }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

// Full downlink round trip over the wire: an Observe notification on v1/r/cmd in
// the exact platform shape must reach Session and be answered by a POST to
// v1/r/res carrying the same request id, which is what closes the pending RPC.
void test_coap_session_rpc_roundtrip()
{
    FakeDatagram link;
    DeviceConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.product_id = "prod";
    cfg.device_id = "dev1";
    cfg.access_token = "tok";
    CoapTransportOptions opts;
    opts.security = CoapSecurity::PlainUdp;
    opts.clock = &fake_clock;
    opts.epoch_clock = &fake_epoch;
    opts.heartbeat_s = 3600;
    opts.reconnect_min_ms = 1000;
    opts.reconnect_max_ms = 4000;
    g_now = 0;
    g_epoch = 1704067200000ULL;

    CoapTransport transport(link, cfg, opts);
    CoapFakeStorage storage;
    cogitor::iot::Session session(transport, cfg, storage);
    CHECK(session.register_rpc("set_led", cogitor::fn<&sess_rpc_echo>()) == Status::Ok);
    CHECK(session.start() == Status::Ok);
    CHECK(session.online());
    CHECK_EQ_INT(link.sent.size(), 4u);

    const std::vector<uint8_t> rpc_obs = link.sent[0];
    const coap::Message obs_req = decode_msg(rpc_obs);
    CHECK(obs_req.path_view() == "v1/r/cmd");
    for (int i = 0; i < 3; ++i) {
        coap::Message a = make_response(link.sent[static_cast<size_t>(i)], coap::kContent, "{}");
        a.has_observe = true;
        a.observe = 1;
        link.push_rx(encode_msg(a));
    }
    link.push_rx(encode_msg(make_response(link.sent[3], coap::kChanged, "")));
    transport.poll(0);

    uint32_t seq = 1;
    auto push_note = [&](std::string_view body, coap::Type type) {
        coap::Message n = make_response(rpc_obs, coap::kContent, body, type);
        n.token_len = obs_req.token_len;
        std::memcpy(n.token, obs_req.token, obs_req.token_len);
        n.has_observe = true;
        n.observe = ++seq;
        n.has_content_format = true;
        n.content_format = coap::kFormatJson;
        link.push_rx(encode_msg(n));
        transport.poll(0);
    };

    auto last_reply = [&]() {
        std::string out;
        for (const auto& raw : link.sent) {
            const coap::Message m = decode_msg(raw);
            if (m.code == coap::kPost && m.path_view() == "v1/r/res") {
                out = payload_string(m.payload_view());
            }
        }
        return out;
    };

    // Numeric id, as services.InvokeRPC publishes it.
    g_sess_rpc_calls = 0;
    g_sess_rpc_params.clear();
    link.sent.clear();
    push_note(R"json({"id":42,"method":"set_led","params":{"gpio":16,"length":8}})json",
              coap::Type::Con);
    CHECK_EQ_INT(g_sess_rpc_calls, 1);
    CHECK(g_sess_rpc_params == R"json({"gpio":16,"length":8})json");
    CHECK(last_reply() ==
          R"json({"id":"42","code":0,"message":"ok","data":{"echo":1}})json");

    // Quoted ids are accepted too.
    link.sent.clear();
    push_note(R"json({"id":"req-7","method":"set_led","params":{}})json", coap::Type::Non);
    CHECK_EQ_INT(g_sess_rpc_calls, 2);
    CHECK(last_reply() == R"json({"id":"req-7","code":0,"message":"ok","data":{"echo":1}})json");

    // Unknown methods still answer, so the platform does not time out.
    link.sent.clear();
    push_note(R"json({"id":43,"method":"nope","params":{"a":1}})json", coap::Type::Non);
    CHECK_EQ_INT(g_sess_rpc_calls, 2);
    CHECK(last_reply() == R"json({"id":"43","code":404,"message":"unknown method"})json");

    // A request without a usable id cannot be correlated: nothing is sent back.
    link.sent.clear();
    push_note(R"json({"method":"set_led","params":{}})json", coap::Type::Non);
    CHECK_EQ_INT(g_sess_rpc_calls, 2);
    CHECK(last_reply().empty());

    // The reply is a confirmable POST: it must survive the loss of a datagram.
    link.sent.clear();
    push_note(R"json({"id":44,"method":"set_led","params":{}})json", coap::Type::Con);
    bool saw_confirmable = false;
    for (const auto& raw : link.sent) {
        const coap::Message m = decode_msg(raw);
        if (m.code == coap::kPost && m.path_view() == "v1/r/res") {
            saw_confirmable = m.type == coap::Type::Con;
        }
    }
    CHECK(saw_confirmable);
}

// NTP over the real transport: the POST carries the device send time and the
// platform reply is parsed back into NtpResult for IotService to correct its clock.
void test_coap_session_ntp_sync()
{
    FakeDatagram link;
    DeviceConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.product_id = "prod";
    cfg.device_id = "dev1";
    cfg.access_token = "tok";
    CoapTransportOptions opts;
    opts.security = CoapSecurity::PlainUdp;
    opts.clock = &fake_clock;
    opts.epoch_clock = &fake_epoch;
    opts.heartbeat_s = 3600;
    opts.keepalive_s = 0;
    opts.reconnect_min_ms = 1000;
    opts.reconnect_max_ms = 4000;
    g_now = 0;
    g_epoch = 1704067200000ULL;

    CoapTransport transport(link, cfg, opts);
    CoapFakeStorage storage;
    cogitor::iot::Session session(transport, cfg, storage);
    g_ntp_calls = 0;
    g_ntp_last = cogitor::iot::NtpResult{};
    session.on_ntp_response = cogitor::fn<&obs_session_ntp>();
    CHECK(session.start() == Status::Ok);
    CHECK(session.online());
    CHECK_EQ_INT(link.sent.size(), 4u);
    for (int i = 0; i < 3; ++i) {
        coap::Message a = make_response(link.sent[static_cast<size_t>(i)], coap::kContent, "{}");
        a.has_observe = true;
        a.observe = 1;
        link.push_rx(encode_msg(a));
    }
    link.push_rx(encode_msg(make_response(link.sent[3], coap::kChanged, "")));
    transport.poll(0);

    link.sent.clear();
    CHECK(session.request_ntp(1704067200123LL) == Status::Ok);
    CHECK_EQ_INT(link.sent.size(), 1u);
    const coap::Message req = decode_msg(link.sent[0]);
    CHECK(req.code == coap::kPost);
    CHECK(req.path_view() == "v1/ntp");
    CHECK(payload_string(req.payload_view()).find("\"deviceSendTime\":1704067200123") !=
          std::string::npos);
    CHECK_EQ_INT(g_ntp_calls, 0);

    link.push_rx(encode_msg(make_response(
        link.sent[0], coap::kContent,
        R"json({"deviceSendTime":1704067200123,"serverRecvTime":1704067200550,"serverSendTime":1704067200560})json")));
    transport.poll(0);
    CHECK_EQ_INT(g_ntp_calls, 1);
    CHECK_EQ_INT(g_ntp_last.device_send_ms, 1704067200123LL);
    CHECK_EQ_INT(g_ntp_last.server_recv_ms, 1704067200550LL);
    CHECK_EQ_INT(g_ntp_last.server_send_ms, 1704067200560LL);

    // Some replies carry only serverTime; it fills both server stamps.
    link.sent.clear();
    CHECK(session.request_ntp(1704067210000LL) == Status::Ok);
    link.push_rx(encode_msg(make_response(
        link.sent[0], coap::kContent, R"json({"serverTime":1704067210900})json")));
    transport.poll(0);
    CHECK_EQ_INT(g_ntp_calls, 2);
    CHECK_EQ_INT(g_ntp_last.device_send_ms, 0);
    CHECK_EQ_INT(g_ntp_last.server_send_ms, 1704067210900LL);
    CHECK_EQ_INT(g_ntp_last.server_recv_ms, 1704067210900LL);

    session.stop();
}

void test_coap_transport_security_and_queue()
{
    // Plain link with default DTLS security is rejected (no silent downgrade).
    {
        FakeDatagram link;
        DeviceConfig cfg;
        cfg.host = "127.0.0.1";
        cfg.access_token = "tok";
        CoapTransportOptions opts;
        opts.clock = &fake_clock;
        CoapTransport transport(link, cfg, opts);
        CHECK(transport.start() == Status::InvalidArg);
        CHECK(!link.open_flag);
    }
    // DTLS link with PlainUdp option is rejected.
    {
        FakeDatagram udp;
        FakeDtlsDatagram dtls(udp);
        DeviceConfig cfg;
        cfg.host = "127.0.0.1";
        cfg.product_id = "p";
        cfg.device_id = "d";
        cfg.access_token = "tok";
        CoapTransportOptions opts;
        opts.security = CoapSecurity::PlainUdp;
        opts.clock = &fake_clock;
        CoapTransport transport(dtls, cfg, opts);
        CHECK(transport.start() == Status::InvalidArg);
        CHECK(!dtls.configured);
    }
    // Missing config fields and oversized token query.
    {
        FakeDatagram link;
        DeviceConfig cfg;
        CoapTransportOptions opts;
        opts.security = CoapSecurity::PlainUdp;
        CoapTransport no_host(link, cfg, opts);
        CHECK(no_host.start() == Status::InvalidArg);
        cfg.host = "127.0.0.1";
        CoapTransport no_token(link, cfg, opts);
        CHECK(no_token.start() == Status::InvalidArg);
        const std::string huge(COGITOR_COAP_QUERY_MAX, 'x');
        cfg.access_token = huge;
        CoapTransport huge_token(link, cfg, opts);
        CHECK(huge_token.start() == Status::NoMem);
    }
    // DTLS defaults: identity product.device, PSK = SHA-256(token) ASCII hex, port 5684.
    {
        FakeDatagram udp;
        FakeDtlsDatagram dtls(udp);
        DeviceConfig cfg;
        cfg.host = "broker.local";
        cfg.product_id = "prod";
        cfg.device_id = "dev";
        cfg.access_token = "secret-token";
        CoapTransportOptions opts;
        opts.clock = &fake_clock;
        opts.epoch_clock = &fake_epoch;
        CoapTransport transport(dtls, cfg, opts);
        g_now = 0;
        g_epoch = 0;
        CHECK(transport.start() == Status::Ok);
        CHECK(dtls.configured);
        CHECK(dtls.auth == cogitor::hal::TlsConfig::Auth::Psk);
        CHECK(dtls.identity == "prod.dev");
        CHECK_EQ_INT(dtls.psk.size(), 64u);
        const auto digest = cogitor::core::Sha256::hash(std::string_view("secret-token"));
        char expected_hex[65] = {};
        cogitor::core::hex_encode(std::span<const uint8_t>(digest.bytes, 32),
                                  std::span<char>(expected_hex, sizeof(expected_hex)));
        CHECK(std::string(dtls.psk.begin(), dtls.psk.end()) ==
              std::string(expected_hex, 64));
        CHECK(udp.last_host == "broker.local");
        CHECK_EQ_INT(udp.last_port, 5684);
        bool ok = false;
        const coap::Message obs = decode_msg(udp.sent[0], &ok);
        CHECK(ok);
        CHECK(obs.path_view() == "v1/r/cmd");
        CHECK(obs.query_view().empty());
        const coap::Message hb = decode_msg(udp.sent[3]);
        CHECK(hb.query_view().empty());
        CHECK(payload_string(hb.payload_view()).find("\"ts\"") == std::string::npos);

        transport.stop();
        CHECK(!transport.connected());
        CHECK_EQ_INT(udp.sent.size(), 7u);
        for (size_t i = 4; i < udp.sent.size(); ++i) {
            const coap::Message un = decode_msg(udp.sent[i]);
            CHECK(un.type == coap::Type::Non && un.code == coap::kGet && un.has_observe &&
                  un.observe == 1);
        }
    }
    // Explicit identity/psk accepted; invalid lengths rejected.
    {
        FakeDatagram udp;
        FakeDtlsDatagram dtls(udp);
        DeviceConfig cfg;
        cfg.host = "h";
        cfg.access_token = "tok";
        CoapTransportOptions opts;
        opts.clock = &fake_clock;
        opts.psk_identity = "custom.id";
        const uint8_t key[] = {1, 2, 3, 4};
        opts.psk = key;
        opts.port = 9999;
        CoapTransport transport(dtls, cfg, opts);
        CHECK(transport.start() == Status::Ok);
        CHECK(dtls.identity == "custom.id");
        CHECK_EQ_INT(dtls.psk.size(), 4u);
        CHECK(dtls.psk[0] == 1 && dtls.psk[3] == 4);
        CHECK_EQ_INT(udp.last_port, 9999);
        transport.stop();

        const std::vector<uint8_t> too_big_psk(65, 1);
        CoapTransportOptions bad = opts;
        bad.psk = too_big_psk;
        CoapTransport t2(dtls, cfg, bad);
        CHECK(t2.start() == Status::InvalidArg);
        const std::string long_id(129, 'i');
        bad = opts;
        bad.psk_identity = long_id;
        CoapTransport t3(dtls, cfg, bad);
        CHECK(t3.start() == Status::InvalidArg);
        DeviceConfig nocfg = cfg;
        nocfg.access_token = "";
        CoapTransportOptions no_psk = opts;
        no_psk.psk = {};
        CoapTransport t4(dtls, nocfg, no_psk);
        CHECK(t4.start() == Status::InvalidArg);
        FakeDtlsDatagram fail_cfg(udp);
        fail_cfg.fail_configure = true;
        CoapTransport t5(fail_cfg, cfg, opts);
        CHECK(t5.start() == Status::InvalidArg);
    }

    // classify aliases.
    {
        Channel ch{};
        CHECK(CoapTransport::classify("/v1/r/cmd", ch) && ch == Channel::RpcRequest);
        CHECK(CoapTransport::classify("v1/a/upd/", ch) && ch == Channel::AttrUpdate);
        CHECK(CoapTransport::classify("/v1/o/upd", ch) && ch == Channel::OtaUpdate);
        CHECK(CoapTransport::classify("v1/ntp", ch) && ch == Channel::NtpResponse);
        CHECK(CoapTransport::classify("/ntp", ch) && ch == Channel::NtpResponse);
        CHECK(CoapTransport::classify("v1/n/res", ch) && ch == Channel::NtpResponse);
        CHECK(CoapTransport::classify("n/res", ch) && ch == Channel::NtpResponse);
        CHECK(CoapTransport::classify("v1/a/req", ch) && ch == Channel::AttrResponse);
        CHECK(CoapTransport::classify("/a/req", ch) && ch == Channel::AttrResponse);
        CHECK(CoapTransport::classify("v1/a", ch) && ch == Channel::AttrResponse);
        CHECK(!CoapTransport::classify("v1/unknown", ch));
        CHECK(!CoapTransport::classify("", ch));
    }

    // Queue limit 24, urgent preemption and link failure/reconnect.
    {
        FakeDatagram link;
        DeviceConfig cfg;
        cfg.host = "127.0.0.1";
        cfg.access_token = "tok";
        CoapTransportOptions opts;
        opts.security = CoapSecurity::PlainUdp;
        opts.clock = &fake_clock;
        opts.heartbeat_s = 0;
        opts.reconnect_min_ms = 1000;
        opts.reconnect_max_ms = 3000;
        g_now = 0;
        CoapTransport transport(link, cfg, opts);
        g_connected_calls = 0;
        g_disconnected_calls = 0;
        transport.on_connected = &test_on_connected;
        transport.on_disconnected = &test_on_disconnected;
        CHECK(transport.start() == Status::Ok);
        CHECK_EQ_INT(link.sent.size(), 4u);
        link.push_rx(encode_msg(make_response(link.sent[3], coap::kChanged, "")));
        transport.poll(0);
        CHECK_EQ_INT(g_connected_calls, 1);
        link.sent.clear();

        for (int i = 0; i < 24; ++i) {
            CHECK(transport.send(Channel::Telemetry, "{}") == Status::Ok);
        }
        CHECK(transport.send(Channel::Telemetry, "{}") == Status::Busy);
        CHECK(transport.send(Channel::RpcResponse, "{\"id\":\"x\"}") == Status::Ok);
        CHECK_EQ_INT(link.sent.size(), 25u);

        for (size_t i = 0; i < link.sent.size(); ++i) {
            link.push_rx(encode_msg(make_response(link.sent[i], coap::kChanged, "")));
        }
        transport.poll(0);
        transport.poll(0);

        link.sent.clear();
        link.fail_recv = true;
        transport.poll(0);
        CHECK(!transport.connected());
        CHECK_EQ_INT(g_disconnected_calls, 1);
        const int open_calls_before = link.open_calls;
        g_now += 999;
        transport.poll(0);
        CHECK_EQ_INT(link.open_calls, open_calls_before);
        g_now += 1;
        link.fail_recv = false;
        transport.poll(0);
        CHECK(transport.connected());
        CHECK_EQ_INT(link.open_calls, open_calls_before + 1);
        CHECK_EQ_INT(g_connected_calls, 2);
        CHECK_EQ_INT(link.sent.size(), 4u);

        transport.stop();
        CHECK(!transport.connected());
        CHECK_EQ_INT(g_disconnected_calls, 2);
    }
}

void test_coap_transport_reconnect_backoff()
{
    FakeDatagram link;
    DeviceConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.access_token = "tok";
    CoapTransportOptions opts;
    opts.security = CoapSecurity::PlainUdp;
    opts.clock = &fake_clock;
    opts.heartbeat_s = 0;
    opts.reconnect_min_ms = 1000;
    opts.reconnect_max_ms = 3000;
    g_now = 0;
    CoapTransport transport(link, cfg, opts);
    CHECK(transport.start() == Status::Ok);
    CHECK_EQ_INT(link.open_calls, 1);

    link.fail_recv = true;
    transport.poll(0);
    CHECK(!transport.connected());
    link.fail_recv = false;
    link.fail_open = true;

    g_now = 1000;
    transport.poll(0);
    CHECK_EQ_INT(link.open_calls, 2);
    g_now = 2999;
    transport.poll(0);
    CHECK_EQ_INT(link.open_calls, 2);
    g_now = 3000;
    transport.poll(0);
    CHECK_EQ_INT(link.open_calls, 3);
    g_now = 5999;
    transport.poll(0);
    CHECK_EQ_INT(link.open_calls, 3);
    g_now = 6000;
    link.fail_open = false;
    transport.poll(0);
    CHECK_EQ_INT(link.open_calls, 4);
    CHECK(transport.connected());

    // Reconnect success resets backoff to min.
    link.fail_recv = true;
    transport.poll(0);
    const int opens = link.open_calls;
    g_now = 6999;
    transport.poll(0);
    CHECK_EQ_INT(link.open_calls, opens);
    g_now = 7000;
    link.fail_recv = false;
    transport.poll(0);
    CHECK_EQ_INT(link.open_calls, opens + 1);
    CHECK(transport.connected());
    transport.stop();
}

void test_coap_udp_loopback()
{
#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    const UdpSock server_sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(server_sock != kBadUdpSock);
    if (server_sock == kBadUdpSock) {
        return;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(server_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    sockaddr_in bound{};
#ifdef _WIN32
    int blen = sizeof(bound);
#else
    socklen_t blen = sizeof(bound);
#endif
    CHECK(::getsockname(server_sock, reinterpret_cast<sockaddr*>(&bound), &blen) == 0);
    const uint16_t port = ntohs(bound.sin_port);
    CHECK(port != 0);

    std::atomic<bool> done{false};
    std::atomic<bool> telemetry_ok{false};
    std::atomic<bool> auth_ok{true};
    std::atomic<bool> observe_ok{true};
    std::thread server([&] {
        uint8_t buf[COGITOR_COAP_PACKET_MAX];
        while (!done.load()) {
            fd_set set;
            FD_ZERO(&set);
            FD_SET(server_sock, &set);
            timeval tv{0, 100000};
#ifdef _WIN32
            const int ready = ::select(0, &set, nullptr, nullptr, &tv);
#else
            const int ready = ::select(server_sock + 1, &set, nullptr, nullptr, &tv);
#endif
            if (ready <= 0) {
                continue;
            }
            sockaddr_in peer{};
#ifdef _WIN32
            int peer_len = sizeof(peer);
            const int n = ::recvfrom(server_sock, reinterpret_cast<char*>(buf),
                                     sizeof(buf), 0, reinterpret_cast<sockaddr*>(&peer),
                                     &peer_len);
#else
            socklen_t peer_len = sizeof(peer);
            const ssize_t n = ::recvfrom(server_sock, buf, sizeof(buf), 0,
                                         reinterpret_cast<sockaddr*>(&peer), &peer_len);
#endif
            if (n <= 0) {
                continue;
            }
            std::vector<uint8_t> raw(buf, buf + n);
            coap::Message req;
            if (coap::decode(raw, req) != Status::Ok) {
                continue;
            }
            if (req.query_view() != "token=abc") {
                auth_ok.store(false);
            }
            const std::string body = payload_string(req.payload_view());
            if (req.path_view() == "v1/t" && req.code == coap::kPost &&
                body == "{\"t\":1}") {
                telemetry_ok.store(true);
            }
            coap::Message resp;
            std::string resp_body;
            if (req.code == coap::kGet && req.has_observe && req.observe == 0) {
                resp = make_response(raw, coap::kContent, "{}");
                resp.has_observe = true;
                resp.observe = 1;
                if (req.path_view() != "v1/r/cmd" && req.path_view() != "v1/a/upd" &&
                    req.path_view() != "v1/o/upd") {
                    observe_ok.store(false);
                }
            } else if (req.code == coap::kPost &&
                       (req.path_view() == "v1/s" || req.path_view() == "v1/t")) {
                resp = make_response(raw, coap::kChanged, "");
            } else {
                continue;
            }
            const std::vector<uint8_t> encoded = encode_msg(resp);
            if (!encoded.empty()) {
                (void)::sendto(server_sock, reinterpret_cast<const char*>(encoded.data()),
                               static_cast<int>(encoded.size()), 0,
                               reinterpret_cast<sockaddr*>(&peer), peer_len);
            }
        }
    });

    DeviceConfig cfg;
    cfg.host = "127.0.0.1";
    cfg.access_token = "abc";
    CoapTransportOptions opts;
    opts.security = CoapSecurity::PlainUdp;
    opts.port = port;
    opts.heartbeat_s = 0;
    opts.response_timeout_ms = 1000;
    opts.connect_timeout_ms = 1000;
    g_connected_calls = 0;
    g_disconnected_calls = 0;
    g_messages = 0;
    UdpPort udp;
    CoapTransport transport(udp, cfg, opts);
    transport.on_connected = &test_on_connected;
    transport.on_disconnected = &test_on_disconnected;
    transport.on_message = &test_on_message;
    CHECK(transport.start() == Status::Ok);
    CHECK_EQ_INT(g_connected_calls, 1);
    CHECK(transport.send(Channel::Telemetry, "{\"t\":1}") == Status::Ok);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!telemetry_ok.load() && std::chrono::steady_clock::now() < deadline) {
        transport.poll(10);
    }
    CHECK(telemetry_ok.load());
    for (int i = 0; i < 5; ++i) {
        transport.poll(10);
    }
    CHECK(transport.connected());
    transport.stop();
    CHECK_EQ_INT(g_disconnected_calls, 1);
    done.store(true);
    server.join();
    CHECK(auth_ok.load());
    CHECK(observe_ok.load());
    udp_sock_close(server_sock);

    UdpPort direct;
    const uint8_t byte = 1;
    CHECK(direct.open("", port, 100) == Status::InvalidArg);
    CHECK(direct.open("127.0.0.1", 0, 100) == Status::InvalidArg);
    CHECK(direct.open("127.0.0.1", port, 100) == Status::Ok);
    CHECK(direct.is_open());
    CHECK(!direct.send(std::span<const uint8_t>()));
    auto empty_dst = direct.recv(std::span<uint8_t>(), 10);
    CHECK(empty_dst.ok() && empty_dst.value() == 0);
    uint8_t buf[4] = {};
    auto timed = direct.recv(buf, 30);
    CHECK(timed.ok() && timed.value() == 0);
    direct.close();
    CHECK(!direct.is_open());
    CHECK(!direct.send(std::span<const uint8_t>(&byte, 1)));
    CHECK(direct.recv(buf, 0).status() == Status::Closed);
}

} // namespace

void coap()
{
    test_sha256_hex();
    test_coap_codec();
    test_coap_client_basic();
    test_coap_client_observe();
    test_coap_client_blockwise();
    test_coap_transport_plain();
    test_coap_transport_keepalive();
    test_coap_session_rpc_roundtrip();
    test_coap_session_ntp_sync();
    test_coap_transport_security_and_queue();
    test_coap_transport_reconnect_backoff();
    test_coap_udp_loopback();
}

} // namespace tests
