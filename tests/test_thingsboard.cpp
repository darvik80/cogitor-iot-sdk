#include <string>
#include <string_view>
#include <vector>

#include "cogitor/adapters/thingsboard.hpp"
#include "cogitor/app/iot_service.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/iot/transport.hpp"
#include "fake_stream.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;
using namespace cogitor::adapter;
using cogitor::iot::Channel;
namespace tb = cogitor::adapter::thingsboard;

struct Encoded {
    Status status = Status::Ok;
    std::string topic;
    std::string body;
};

Encoded encode(Channel ch, std::string_view json, std::string_view message_id = "",
               tb::TopicStyle style = tb::TopicStyle::Standard)
{
    tb::TopicString topic;
    char body[tb::kBodyMax];
    size_t len = 0;
    Encoded out;
    out.status = tb::encode_uplink(ch, json, message_id, style, topic,
                                   std::span<char>(body, sizeof(body)), len);
    if (out.status == Status::Ok) {
        out.topic.assign(topic.view());
        out.body.assign(body, len);
    }
    return out;
}

struct Decoded {
    Status status = Status::Ok;
    Channel channel = Channel::Telemetry;
    std::string json;
};

Decoded decode(std::string_view topic, std::string_view payload,
               tb::TopicStyle style = tb::TopicStyle::Standard)
{
    Decoded out;
    char body[tb::kBodyMax];
    size_t len = 0;
    out.status = tb::decode_downlink(topic, payload, style, out.channel,
                                     std::span<char>(body, sizeof(body)), len);
    if (out.status == Status::Ok) {
        out.json.assign(body, len);
    }
    return out;
}

struct TbObs {
    int connected = 0;
    int disconnected = 0;
    int messages = 0;
    iot::Channel last_ch = iot::Channel::Telemetry;
    std::string last_json;
};

TbObs* g_tb = nullptr;

void tb_connected()
{
    if (g_tb != nullptr) {
        ++g_tb->connected;
    }
}

void tb_disconnected()
{
    if (g_tb != nullptr) {
        ++g_tb->disconnected;
    }
}

void tb_message(iot::Channel ch, std::string_view json)
{
    if (g_tb != nullptr) {
        ++g_tb->messages;
        g_tb->last_ch = ch;
        g_tb->last_json.assign(json);
    }
}

void test_credentials()
{
    using namespace tb;

    CHECK(default_client_id() == "cogitor-tb");

    FixedString<64> cid;
    CHECK(build_client_id("dev1", cid) == Status::Ok);
    CHECK(cid.view() == "tb-dev1");
    CHECK(build_client_id("", cid) == Status::InvalidArg);
    const std::string d60(60, 'd');
    const std::string d61(61, 'd');
    CHECK(build_client_id(d60, cid) == Status::Ok);
    CHECK_EQ_INT(cid.size(), 63);
    CHECK(build_client_id(d61, cid) == Status::InvalidArg);
    CHECK(build_client_id(std::string(200, 'd'), cid) == Status::InvalidArg);

    Credentials creds;
    CHECK(build_access_token_credentials("tok1", "", creds) == Status::Ok);
    CHECK(creds.username.view() == "tok1");
    CHECK(creds.password.view().empty());
    CHECK(creds.client_id.view() == "cogitor-tb");
    CHECK(build_access_token_credentials("tok1", "cid1", creds) == Status::Ok);
    CHECK(creds.username.view() == "tok1");
    CHECK(creds.password.view().empty());
    CHECK(creds.client_id.view() == "cid1");
    CHECK(build_access_token_credentials("", "cid1", creds) == Status::InvalidArg);
    CHECK(build_access_token_credentials("tok1", std::string(64, 'c'), creds) ==
          Status::InvalidArg);
    CHECK(build_access_token_credentials(std::string(127, 't'), "", creds) ==
          Status::Ok);
    CHECK_EQ_INT(creds.username.size(), 127);
    CHECK(build_access_token_credentials(std::string(128, 't'), "", creds) ==
          Status::InvalidArg);
    CHECK(build_access_token_credentials("tok1", "", creds) == Status::Ok);
    CHECK(creds.password.view().empty());

    CHECK(build_basic_credentials("user", "pass", "", creds) == Status::Ok);
    CHECK(creds.username.view() == "user");
    CHECK(creds.password.view() == "pass");
    CHECK(creds.client_id.view() == "cogitor-tb");
    CHECK(build_basic_credentials("user", "", "cid1", creds) == Status::Ok);
    CHECK(creds.password.view().empty());
    CHECK(creds.client_id.view() == "cid1");
    CHECK(build_basic_credentials("", "pass", "cid1", creds) == Status::InvalidArg);
    CHECK(build_basic_credentials("user", "pass", std::string(64, 'c'), creds) ==
          Status::InvalidArg);
    CHECK(build_basic_credentials(std::string(128, 'u'), "pass", "", creds) ==
          Status::InvalidArg);
    CHECK(build_basic_credentials("user", std::string(128, 'p'), "", creds) ==
          Status::InvalidArg);
    CHECK(build_basic_credentials(std::string(127, 'u'), std::string(127, 'p'), "",
                                  creds) == Status::Ok);
    CHECK_EQ_INT(creds.username.size(), 127);
    CHECK_EQ_INT(creds.password.size(), 127);

    FixedString<256> uri;
    CHECK(build_uri("tb.example.com", 0, false, uri) == Status::Ok);
    CHECK(uri.view() == "mqtt://tb.example.com:1883");
    CHECK(build_uri("tb.example.com", 0, true, uri) == Status::Ok);
    CHECK(uri.view() == "mqtts://tb.example.com:8883");
    CHECK(build_uri("tb.example.com", 1884, false, uri) == Status::Ok);
    CHECK(uri.view() == "mqtt://tb.example.com:1884");
    CHECK(build_uri("", 1883, false, uri) == Status::InvalidArg);
    CHECK(build_uri(std::string(128, 'h'), 1883, false, uri) == Status::InvalidArg);
    CHECK(build_uri(std::string(127, 'h'), 1883, false, uri) == Status::Ok);
    CHECK(build_uri("http://tb", 1883, false, uri) == Status::InvalidArg);
    CHECK(build_uri("tb/host", 1883, false, uri) == Status::InvalidArg);
    CHECK(build_uri("tb host", 1883, false, uri) == Status::InvalidArg);
    CHECK(build_uri("tb\thost", 1883, false, uri) == Status::InvalidArg);
}

void test_topics()
{
    using namespace tb;
    TopicString t;
    CHECK(build_topic(TopicKind::Telemetry, "", TopicStyle::Standard, t) == Status::Ok);
    CHECK(t.view() == "v1/devices/me/telemetry");
    CHECK(build_topic(TopicKind::Attributes, "", TopicStyle::Standard, t) == Status::Ok);
    CHECK(t.view() == "v1/devices/me/attributes");
    CHECK(build_topic(TopicKind::AttrRequest, "7", TopicStyle::Standard, t) == Status::Ok);
    CHECK(t.view() == "v1/devices/me/attributes/request/7");
    CHECK(build_topic(TopicKind::AttrResponse, "7", TopicStyle::Standard, t) == Status::Ok);
    CHECK(t.view() == "v1/devices/me/attributes/response/7");
    CHECK(build_topic(TopicKind::RpcRequest, "7", TopicStyle::Standard, t) == Status::Ok);
    CHECK(t.view() == "v1/devices/me/rpc/request/7");
    CHECK(build_topic(TopicKind::RpcResponse, "7", TopicStyle::Standard, t) == Status::Ok);
    CHECK(t.view() == "v1/devices/me/rpc/response/7");

    CHECK(build_topic(TopicKind::Telemetry, "", TopicStyle::Short, t) == Status::Ok);
    CHECK(t.view() == "v2/t");
    CHECK(build_topic(TopicKind::Attributes, "", TopicStyle::Short, t) == Status::Ok);
    CHECK(t.view() == "v2/a");
    CHECK(build_topic(TopicKind::AttrRequest, "7", TopicStyle::Short, t) == Status::Ok);
    CHECK(t.view() == "v2/a/req/7");
    CHECK(build_topic(TopicKind::AttrResponse, "7", TopicStyle::Short, t) == Status::Ok);
    CHECK(t.view() == "v2/a/res/7");
    CHECK(build_topic(TopicKind::RpcRequest, "7", TopicStyle::Short, t) == Status::Ok);
    CHECK(t.view() == "v2/r/req/7");
    CHECK(build_topic(TopicKind::RpcResponse, "7", TopicStyle::Short, t) == Status::Ok);
    CHECK(t.view() == "v2/r/res/7");

    CHECK(build_topic(TopicKind::AttrRequest, "", TopicStyle::Standard, t) ==
          Status::InvalidArg);
    CHECK(build_topic(TopicKind::AttrResponse, "", TopicStyle::Standard, t) ==
          Status::InvalidArg);
    CHECK(build_topic(TopicKind::RpcRequest, "", TopicStyle::Short, t) ==
          Status::InvalidArg);
    CHECK(build_topic(TopicKind::RpcResponse, "", TopicStyle::Short, t) ==
          Status::InvalidArg);
    CHECK(build_topic(TopicKind::RpcResponse, std::string(300, 'x'), TopicStyle::Standard,
                      t) == Status::NoMem);

    CHECK(topic_id_valid("abc"));
    CHECK(topic_id_valid("42"));
    CHECK(!topic_id_valid(""));
    CHECK(!topic_id_valid("a/b"));
    CHECK(!topic_id_valid("a+"));
    CHECK(!topic_id_valid("a#"));

    UplinkTopic up;
    CHECK(parse_uplink_topic("v1/devices/me/telemetry", TopicStyle::Standard, up));
    CHECK(up.kind == UplinkKind::Telemetry);
    CHECK(parse_uplink_topic(" v1/devices/me/attributes ", TopicStyle::Standard, up));
    CHECK(up.kind == UplinkKind::AttrReport);
    CHECK(parse_uplink_topic("v1/devices/me/attributes/request/7", TopicStyle::Standard, up));
    CHECK(up.kind == UplinkKind::AttrRequest && up.id == "7");
    CHECK(parse_uplink_topic("v1/devices/me/rpc/response/8", TopicStyle::Standard, up));
    CHECK(up.kind == UplinkKind::RpcResponse && up.id == "8");
    CHECK(parse_uplink_topic("v2/devices/me/rpc/response/9", TopicStyle::Standard, up));
    CHECK(up.kind == UplinkKind::RpcResponse && up.id == "9");
    CHECK(parse_uplink_topic("v2/t", TopicStyle::Short, up));
    CHECK(up.kind == UplinkKind::Telemetry);
    CHECK(parse_uplink_topic("v2/a", TopicStyle::Short, up));
    CHECK(up.kind == UplinkKind::AttrReport);
    CHECK(parse_uplink_topic("v2/a/req/7", TopicStyle::Short, up));
    CHECK(up.kind == UplinkKind::AttrRequest && up.id == "7");
    CHECK(parse_uplink_topic("v2/r/res/8", TopicStyle::Short, up));
    CHECK(up.kind == UplinkKind::RpcResponse && up.id == "8");

    const char* bad_std_up[] = {
        "",
        "v1/devices/me/rpc/request/1",
        "v1/devices/me/attributes/request/",
        "v1/devices/me/attributes/request/a/b",
        "v1/devices/me/rpc/response/a+b",
        "v2/devices/me/rpc/response/",
        "v2/t",
        "unknown",
    };
    for (const char* topic : bad_std_up) {
        CHECK(!parse_uplink_topic(topic, TopicStyle::Standard, up));
    }
    const char* bad_short_up[] = {
        "",
        "v2/t/x",
        "v2/a/req/",
        "v2/a/req/a/b",
        "v2/r/res/a#",
        "v2/r/req/1",
        "v1/devices/me/telemetry",
    };
    for (const char* topic : bad_short_up) {
        CHECK(!parse_uplink_topic(topic, TopicStyle::Short, up));
    }

    DownlinkTopic dn;
    CHECK(parse_downlink_topic("v1/devices/me/attributes", TopicStyle::Standard, dn));
    CHECK(dn.kind == DownlinkKind::AttrUpdate);
    CHECK(parse_downlink_topic(" v1/devices/me/attributes/response/5 ",
                               TopicStyle::Standard, dn));
    CHECK(dn.kind == DownlinkKind::AttrResponse && dn.id == "5");
    CHECK(parse_downlink_topic("v1/devices/me/rpc/request/6", TopicStyle::Standard, dn));
    CHECK(dn.kind == DownlinkKind::RpcRequest && dn.id == "6");
    CHECK(parse_downlink_topic("v2/a", TopicStyle::Short, dn));
    CHECK(dn.kind == DownlinkKind::AttrUpdate);
    CHECK(parse_downlink_topic("v2/a/res/5", TopicStyle::Short, dn));
    CHECK(dn.kind == DownlinkKind::AttrResponse && dn.id == "5");
    CHECK(parse_downlink_topic("v2/r/req/6", TopicStyle::Short, dn));
    CHECK(dn.kind == DownlinkKind::RpcRequest && dn.id == "6");

    const char* bad_std_dn[] = {
        "",
        "v1/devices/me/telemetry",
        "v1/devices/me/attributes/response/",
        "v1/devices/me/attributes/response/a/b",
        "v1/devices/me/rpc/request/a+",
        "v2/a",
        "unknown",
    };
    for (const char* topic : bad_std_dn) {
        CHECK(!parse_downlink_topic(topic, TopicStyle::Standard, dn));
    }
    const char* bad_short_dn[] = {
        "",
        "v2/t",
        "v2/a/req/1",
        "v2/a/res/",
        "v2/a/res/a/b",
        "v2/r/req/a#",
        "v2/r/res/1",
        "v1/devices/me/attributes",
    };
    for (const char* topic : bad_short_dn) {
        CHECK(!parse_downlink_topic(topic, TopicStyle::Short, dn));
    }
}

void test_encode()
{
    using namespace tb;

    // Telemetry and attributes pass the payload through trimmed.
    Encoded e = encode(Channel::Telemetry, " {\"t\":1} ");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "v1/devices/me/telemetry");
    CHECK(e.body == "{\"t\":1}");
    e = encode(Channel::Telemetry, "{\"t\":1}", "", TopicStyle::Short);
    CHECK(e.status == Status::Ok && e.topic == "v2/t" && e.body == "{\"t\":1}");
    e = encode(Channel::AttrReport, "{\"a\":2}", "", TopicStyle::Standard);
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "v1/devices/me/attributes");
    CHECK(e.body == "{\"a\":2}");
    e = encode(Channel::AttrReport, "[1,2]", "", TopicStyle::Short);
    CHECK(e.status == Status::Ok && e.topic == "v2/a" && e.body == "[1,2]");
    e = encode(Channel::Telemetry, "42");
    CHECK(e.status == Status::Ok && e.body == "42");
    e = encode(Channel::Telemetry, "");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::Telemetry, "   ");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Telemetry, "{bad");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::AttrUpdate, "{}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::RpcRequest, "{}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::Logs, "{}");
    CHECK(e.status == Status::Unsupported);
    e = encode(Channel::NtpRequest, "{}");
    CHECK(e.status == Status::Unsupported);
    e = encode(Channel::OtaUpdate, "{}");
    CHECK(e.status == Status::InvalidArg);

    // Attribute requests map reported/desired to clientKeys/sharedKeys.
    e = encode(Channel::AttrRequest,
               "{\"id\":\"r1\",\"reported\":[\"a\"],\"desired\":[\"b\"]}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "v1/devices/me/attributes/request/r1");
    CHECK(e.body == "{\"clientKeys\":[\"a\"],\"sharedKeys\":[\"b\"]}");
    e = encode(Channel::AttrRequest, "{\"id\":\"r2\",\"reported\":[\"a\"]}");
    CHECK(e.status == Status::Ok && e.body == "{\"clientKeys\":[\"a\"]}");
    e = encode(Channel::AttrRequest, "{\"id\":\"r3\",\"desired\":[\"b\"]}");
    CHECK(e.status == Status::Ok && e.body == "{\"sharedKeys\":[\"b\"]}");
    e = encode(Channel::AttrRequest, "{\"id\":\"p1\",\"clientKeys\":[\"x\"],\"sharedKeys\":[\"y\"]}");
    CHECK(e.status == Status::Ok);
    CHECK(e.body == "{\"clientKeys\":[\"x\"],\"sharedKeys\":[\"y\"]}");
    e = encode(Channel::AttrRequest, "{\"id\":\"p2\",\"clientKeys\":[\"x\"]}");
    CHECK(e.status == Status::Ok && e.body == "{\"clientKeys\":[\"x\"]}");
    e = encode(Channel::AttrRequest, "{\"id\":\"p3\",\"sharedKeys\":[\"y\"]}");
    CHECK(e.status == Status::Ok && e.body == "{\"sharedKeys\":[\"y\"]}");
    e = encode(Channel::AttrRequest, "{\"id\":\"r4\"}");
    CHECK(e.status == Status::Ok && e.body == "{}");
    e = encode(Channel::AttrRequest, "{\"reported\":[\"a\"]}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "v1/devices/me/attributes/request/9");
    e = encode(Channel::AttrRequest, "{\"reported\":[\"a\"]}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::AttrRequest, "{\"id\":\"\",\"reported\":[\"a\"]}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::AttrRequest, "{\"id\":\"a/b\",\"reported\":[\"a\"]}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::AttrRequest, "{\"id\":5,\"reported\":[\"a\"]}");
    CHECK(e.status == Status::Ok && e.topic == "v1/devices/me/attributes/request/5");
    e = encode(Channel::AttrRequest, "{\"id\":\"r5\",\"desired\":\"a\"}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::AttrRequest, "{\"id\":\"r5\",\"reported\":{}}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::AttrRequest, "[]");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::AttrRequest, "{\"id\":\"r6\",\"desired\":[\"b\"]}", "",
               TopicStyle::Short);
    CHECK(e.status == Status::Ok && e.topic == "v2/a/req/r6" &&
          e.body == "{\"sharedKeys\":[\"b\"]}");

    // RPC responses: success data passthrough vs internal-shaped envelope.
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r1\",\"code\":0,\"message\":\"ok\",\"data\":{\"v\":1}}");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "v1/devices/me/rpc/response/r1");
    CHECK(e.body == "{\"v\":1}");
    e = encode(Channel::RpcResponse, "{\"id\":\"r1\",\"code\":0}");
    CHECK(e.status == Status::Ok && e.body.empty());
    e = encode(Channel::RpcResponse, "{\"id\":\"r1\",\"data\":[1,2]}");
    CHECK(e.status == Status::Ok && e.body == "[1,2]");
    e = encode(Channel::RpcResponse, "{\"id\":\"r1\",\"data\":\"ok\"}");
    CHECK(e.status == Status::Ok && e.body == "\"ok\"");
    e = encode(Channel::RpcResponse, "{\"id\":\"r1\",\"data\":null}");
    CHECK(e.status == Status::Ok && e.body.empty());

    // Collision with internal-shaped envelope forces the envelope form.
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r1\",\"code\":0,\"data\":{\"id\":\"x\",\"code\":5}}");
    CHECK(e.status == Status::Ok);
    CHECK(e.body ==
          "{\"id\":\"r1\",\"code\":0,\"message\":\"\","
          "\"data\":{\"id\":\"x\",\"code\":5}}");
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r1\",\"code\":0,\"data\":{\"id\":\"x\",\"code\":\"5\"}}");
    CHECK(e.status == Status::Ok && e.body == "{\"id\":\"x\",\"code\":\"5\"}");
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r1\",\"code\":0,\"data\":{\"id\":\"\",\"code\":5}}");
    CHECK(e.status == Status::Ok && e.body == "{\"id\":\"\",\"code\":5}");
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r1\",\"code\":0,\"data\":{\"code\":5}}");
    CHECK(e.status == Status::Ok && e.body == "{\"code\":5}");

    e = encode(Channel::RpcResponse,
               "{\"id\":\"r1\",\"code\":5,\"message\":\"bad\",\"data\":{\"x\":1}}");
    CHECK(e.status == Status::Ok);
    CHECK(e.body == "{\"id\":\"r1\",\"code\":5,\"message\":\"bad\",\"data\":{\"x\":1}}");
    e = encode(Channel::RpcResponse, "{\"id\":\"r1\",\"code\":500,\"message\":\"fail\"}");
    CHECK(e.status == Status::Ok);
    CHECK(e.body == "{\"id\":\"r1\",\"code\":500,\"message\":\"fail\"}");
    e = encode(Channel::RpcResponse, "{\"id\":\"r1\",\"code\":\"-1\",\"message\":\"m\"}");
    CHECK(e.status == Status::Ok && e.body == "{\"id\":\"r1\",\"code\":-1,\"message\":\"m\"}");
    e = encode(Channel::RpcResponse, "{\"code\":3,\"message\":\"fallback\"}", "8");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "v1/devices/me/rpc/response/8");
    CHECK(e.body == "{\"id\":\"8\",\"code\":3,\"message\":\"fallback\"}");
    e = encode(Channel::RpcResponse, "{\"id\":7,\"code\":1,\"message\":\"m\"}");
    CHECK(e.status == Status::Ok && e.topic == "v1/devices/me/rpc/response/7");
    e = encode(Channel::RpcResponse, "{\"id\":\"r9\",\"code\":0,\"data\":{\"v\":9}}", "",
               TopicStyle::Short);
    CHECK(e.status == Status::Ok && e.topic == "v2/r/res/r9" && e.body == "{\"v\":9}");
    e = encode(Channel::RpcResponse, "{\"code\":0,\"message\":\"m\"}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::RpcResponse, "{\"id\":\"\",\"code\":0}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::RpcResponse, "{\"id\":\"a/b\",\"code\":0}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::RpcResponse, "{\"id\":\"r\",\"code\":\"bad\"}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::RpcResponse, "{\"id\":\"r\",\"code\":{}}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::RpcResponse, "{\"id\":\"r\",\"message\":{}}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::RpcResponse, "[]");
    CHECK(e.status == Status::ParseError);

    // Buffer overflow paths.
    TopicString overflow_topic;
    char tiny[4];
    size_t tiny_len = 0;
    CHECK(tb::encode_uplink(Channel::Telemetry, "{\"a\":1}", "1",
                            TopicStyle::Standard, overflow_topic,
                            std::span<char>(tiny, sizeof(tiny)), tiny_len) ==
          Status::NoMem);
    CHECK(tb::encode_uplink(Channel::RpcResponse,
                            "{\"id\":\"r1\",\"code\":5,\"message\":\"m\"}", "1",
                            TopicStyle::Standard, overflow_topic,
                            std::span<char>(tiny, sizeof(tiny)), tiny_len) ==
          Status::NoMem);
}

void test_decode()
{
    using namespace tb;

    Decoded d = decode("unknown/topic", "{}");
    CHECK(d.status == Status::NotFound);
    d = decode("v2/a", "{}", TopicStyle::Short);
    CHECK(d.status == Status::Ok && d.channel == Channel::AttrUpdate && d.json == "{}");
    d = decode("v1/devices/me/attributes", " {\"a\":1} ");
    CHECK(d.status == Status::Ok && d.channel == Channel::AttrUpdate &&
          d.json == "{\"a\":1}");
    d = decode("v1/devices/me/attributes", "[1,2]");
    CHECK(d.status == Status::Ok && d.json == "[1,2]");
    d = decode("v1/devices/me/attributes", "{bad");
    CHECK(d.status == Status::ParseError);
    d = decode("v2/a", "{}", TopicStyle::Standard);
    CHECK(d.status == Status::NotFound);

    // Attribute responses map wire client/shared back to reported/desired.
    d = decode("v1/devices/me/attributes/response/42",
               "{\"client\":{\"a\":1},\"shared\":{\"b\":2}}");
    CHECK(d.status == Status::Ok);
    CHECK(d.channel == Channel::AttrResponse);
    CHECK(d.json == "{\"id\":\"42\",\"reported\":{\"a\":1},\"desired\":{\"b\":2}}");
    d = decode("v1/devices/me/attributes/response/42",
               "{\"reported\":{\"r\":1},\"desired\":{\"d\":2}}");
    CHECK(d.status == Status::Ok && d.channel == Channel::AttrResponse &&
          d.json == "{\"id\":\"42\",\"reported\":{\"r\":1},\"desired\":{\"d\":2}}");
    d = decode("v1/devices/me/attributes/response/42",
               "{\"client\":{\"c\":1},\"reported\":{\"r\":1},"
               "\"shared\":{\"s\":1},\"desired\":{\"d\":1}}");
    CHECK(d.status == Status::Ok &&
          d.json == "{\"id\":\"42\",\"reported\":{\"c\":1},\"desired\":{\"s\":1}}");
    d = decode("v1/devices/me/attributes/response/7", "{\"client\":{\"c\":1}}");
    CHECK(d.status == Status::Ok && d.json == "{\"id\":\"7\",\"reported\":{\"c\":1}}");
    d = decode("v1/devices/me/attributes/response/7", "{\"shared\":{\"s\":1}}");
    CHECK(d.status == Status::Ok && d.json == "{\"id\":\"7\",\"desired\":{\"s\":1}}");
    d = decode("v1/devices/me/attributes/response/7",
               "{\"client\":null,\"shared\":null}");
    CHECK(d.status == Status::Ok && d.json == "{\"id\":\"7\"}");
    d = decode("v1/devices/me/attributes/response/7", "{}");
    CHECK(d.status == Status::Ok && d.json == "{\"id\":\"7\"}");
    d = decode("v1/devices/me/attributes/response/7", "[]");
    CHECK(d.status == Status::ParseError);
    d = decode("v1/devices/me/attributes/response/7", "{bad");
    CHECK(d.status == Status::ParseError);
    d = decode("v2/a/res/9", "{\"client\":{\"x\":1}}", TopicStyle::Short);
    CHECK(d.status == Status::Ok && d.channel == Channel::AttrResponse &&
          d.json == "{\"id\":\"9\",\"reported\":{\"x\":1}}");
    d = decode("v2/a/res/9", "{\"client\":{\"x\":1}}", TopicStyle::Standard);
    CHECK(d.status == Status::NotFound);
    d = decode("v1/devices/me/attributes/response/9",
               "{\"client\":{\"x\":1}}", TopicStyle::Short);
    CHECK(d.status == Status::NotFound);

    // RPC requests inject the topic id and normalize params.
    d = decode("v1/devices/me/rpc/request/7",
               "{\"method\":\"setGpio\",\"params\":{\"pin\":1}}");
    CHECK(d.status == Status::Ok);
    CHECK(d.channel == Channel::RpcRequest);
    CHECK(d.json == "{\"id\":\"7\",\"method\":\"setGpio\",\"params\":{\"pin\":1}}");
    d = decode("v1/devices/me/rpc/request/7", "{\"method\":\"setGpio\"}");
    CHECK(d.status == Status::Ok &&
          d.json == "{\"id\":\"7\",\"method\":\"setGpio\",\"params\":{}}");
    d = decode("v1/devices/me/rpc/request/7",
               "{\"method\":\"setGpio\",\"params\":null}");
    CHECK(d.status == Status::Ok &&
          d.json == "{\"id\":\"7\",\"method\":\"setGpio\",\"params\":{}}");
    d = decode("v1/devices/me/rpc/request/7",
               "{\"method\":\"setGpio\",\"params\":[1,2]}");
    CHECK(d.status == Status::Ok &&
          d.json == "{\"id\":\"7\",\"method\":\"setGpio\",\"params\":[1,2]}");
    d = decode("v1/devices/me/rpc/request/7", "{\"params\":{}}");
    CHECK(d.status == Status::ParseError);
    d = decode("v1/devices/me/rpc/request/7", "{\"method\":\"\"}");
    CHECK(d.status == Status::ParseError);
    d = decode("v1/devices/me/rpc/request/7", "{\"method\":42}");
    CHECK(d.status == Status::ParseError);
    d = decode("v1/devices/me/rpc/request/7", "[]");
    CHECK(d.status == Status::ParseError);
    const std::string m32(32, 'm');
    const std::string m33(33, 'm');
    d = decode("v1/devices/me/rpc/request/7",
               "{\"method\":\"" + m32 + "\",\"params\":{}}");
    CHECK(d.status == Status::Ok);
    d = decode("v1/devices/me/rpc/request/7",
               "{\"method\":\"" + m33 + "\",\"params\":{}}");
    CHECK(d.status == Status::ParseError);
    d = decode("v2/r/req/8", "{\"method\":\"ping\",\"params\":{}}", TopicStyle::Short);
    CHECK(d.status == Status::Ok && d.channel == Channel::RpcRequest &&
          d.json == "{\"id\":\"8\",\"method\":\"ping\",\"params\":{}}");

    // Output overflow.
    char tiny[4];
    size_t len = 0;
    Channel ch{};
    CHECK(tb::decode_downlink("v1/devices/me/attributes/response/42",
                              "{\"client\":{\"a\":1}}", TopicStyle::Standard, ch,
                              std::span<char>(tiny, sizeof(tiny)), len) == Status::NoMem);
    CHECK(tb::decode_downlink("v1/devices/me/rpc/request/42",
                              "{\"method\":\"ping\",\"params\":{}}",
                              TopicStyle::Standard, ch,
                              std::span<char>(tiny, sizeof(tiny)), len) == Status::NoMem);
}

uint32_t tb_int_now(void*) noexcept { return test::g_fake_now; }

bool tb_int_net_up() noexcept { return true; }

struct TbIntObs {
    int online = 0;
    int offline = 0;
    int attr_updates = 0;
    int attr_responses = 0;
    int rpc_calls = 0;
    std::string last_attr;
    std::string last_attr_id;
    std::string last_params;
};

TbIntObs* g_tb_int = nullptr;

void tb_int_online()
{
    if (g_tb_int != nullptr) {
        ++g_tb_int->online;
    }
}

void tb_int_offline()
{
    if (g_tb_int != nullptr) {
        ++g_tb_int->offline;
    }
}

void tb_int_attr_update(std::string_view json)
{
    if (g_tb_int != nullptr) {
        ++g_tb_int->attr_updates;
        g_tb_int->last_attr.assign(json);
    }
}

void tb_int_attr_response(std::string_view id, std::string_view json)
{
    if (g_tb_int != nullptr) {
        ++g_tb_int->attr_responses;
        g_tb_int->last_attr_id.assign(id);
        g_tb_int->last_attr.assign(json);
    }
}

int tb_int_rpc_echo(std::string_view params, JsonWriter& w)
{
    if (g_tb_int != nullptr) {
        ++g_tb_int->rpc_calls;
        g_tb_int->last_params.assign(params);
    }
    w.raw("{\"echo\":1}");
    return 0;
}

struct TbFakeStorage final : hal::Storage {
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override { return Status::Ok; }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

void tb_int_advance(Loop& loop, uint32_t now)
{
    test::g_fake_now = now;
    (void)loop.step(now);
}

void test_iot_integration()
{
    test::g_fake_now = 0;
    test::FakeStream s;
    mqtt::Client client(s);
    client.set_clock(&test::fake_now);

    tb::Config cfg;
    cfg.host = "tb.test";
    cfg.port = 1883;
    cfg.device_id = "dev1";
    cfg.access_token = "tok1";
    cfg.keep_alive_s = 30;
    tb::ThingsBoardOptions topts{};
    topts.clock = &test::fake_now;
    topts.reconnect_min_ms = 1000;
    topts.reconnect_max_ms = 4000;
    tb::ThingsBoardTransport transport(client, cfg, topts);

    iot::DeviceConfig dcfg{};
    dcfg.host = "tb.test";
    dcfg.port = 1883;
    dcfg.device_id = "dev1";
    dcfg.access_token = "tok1";
    TbFakeStorage storage;
    iot::Session session(transport, dcfg, storage);

    TbIntObs obs;
    g_tb_int = &obs;
    session.on_online = fn<&tb_int_online>();
    session.on_offline = fn<&tb_int_offline>();
    session.on_attribute_update = fn<&tb_int_attr_update>();
    session.on_attribute_response = fn<&tb_int_attr_response>();
    CHECK(session.register_rpc("echo", fn<&tb_int_rpc_echo>()) == Status::Ok);

    Loop::Hooks hooks{};
    hooks.now_ms = &tb_int_now;
    Loop loop(hooks);
    app::IotServiceOptions opts{};
    opts.poll_interval_ms = 10;
    opts.retry_min_ms = 1000;
    opts.retry_max_ms = 4000;
    opts.ntp_enabled = false;
    opts.ntp_resync_ms = 0;
    opts.logs_enabled = false;
    opts.metrics_interval_ms = 50;
    opts.clock = &test::fake_now;
    opts.epoch_clock = nullptr;
    opts.net_up = &tb_int_net_up;
    app::IotService svc(session, loop, opts);
    CHECK(svc.init());

    test::feed_connack(s, 0);
    test::feed_suback(s, 1, 3);
    CHECK(svc.start());
    CHECK(svc.online());
    CHECK(session.online());
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(svc.stats().logs_sent, 0);
    CHECK_EQ_INT(obs.online, 1);
    CHECK(s.opened_host == "tb.test");
    CHECK_EQ_INT(s.opened_port, 1883);
    CHECK_EQ_INT(test::count_tx_type(s, 8), 1);
    CHECK(test::tx_contains(s, "tok1"));
    CHECK(test::tx_contains(s, "tb-dev1"));
    CHECK(test::tx_contains(s, "v1/devices/me/attributes"));
    CHECK(test::tx_contains(s, "v1/devices/me/attributes/response/+"));
    CHECK(test::tx_contains(s, "v1/devices/me/rpc/request/+"));
    CHECK(test::parse_tx_publishes(s).empty());

    s.clear_tx();
    test::feed_puback(s, 2);
    CHECK(session.telemetry("{\"temp\":24}", iot::QoS::AtLeastOnce) == Status::Ok);
    auto pubs = test::parse_tx_publishes(s);
    const test::TxPublish* tpub =
        test::find_last_tx_publish(pubs, "v1/devices/me/telemetry");
    CHECK(tpub != nullptr);
    CHECK(test::tx_payload_or_empty(tpub) == "{\"temp\":24}");
    CHECK_EQ_INT(tpub != nullptr ? tpub->qos : 0, 1);
    CHECK(tpub != nullptr && !tpub->retain);

    s.clear_tx();
    CHECK(session.attribute_report("{\"fw\":\"1\"}", iot::QoS::AtMostOnce) == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* apub =
        test::find_last_tx_publish(pubs, "v1/devices/me/attributes");
    CHECK(apub != nullptr);
    CHECK(test::tx_payload_or_empty(apub) == "{\"fw\":\"1\"}");
    CHECK_EQ_INT(apub != nullptr ? apub->qos : 0, 0);

    test::feed_publish(s, "v1/devices/me/attributes", "{\"led\":true}");
    tb_int_advance(loop, 20);
    CHECK_EQ_INT(obs.attr_updates, 1);
    CHECK(obs.last_attr == "{\"led\":true}");

    s.clear_tx();
    test::feed_publish(s, "v1/devices/me/rpc/request/9",
                       "{\"method\":\"echo\",\"params\":{\"a\":1}}");
    tb_int_advance(loop, 30);
    CHECK_EQ_INT(obs.rpc_calls, 1);
    CHECK(obs.last_params == "{\"a\":1}");
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* rpub =
        test::find_last_tx_publish(pubs, "v1/devices/me/rpc/response/9");
    CHECK(rpub != nullptr);
    CHECK(test::tx_payload_or_empty(rpub) == "{\"echo\":1}");

    s.clear_tx();
    test::feed_puback(s, 4);
    CHECK(session.request_attributes(true, true) == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* areq =
        test::find_last_tx_publish(pubs, "v1/devices/me/attributes/request/1");
    CHECK(areq != nullptr);
    const std::string_view abody = test::tx_payload_or_empty(areq);
    CHECK(abody.find("\"clientKeys\":[\"*\"]") != std::string_view::npos);
    CHECK(abody.find("\"sharedKeys\":[\"*\"]") != std::string_view::npos);
    CHECK_EQ_INT(areq != nullptr ? areq->qos : 0, 1);
    test::feed_publish(s, "v1/devices/me/attributes/response/1",
                       "{\"client\":{\"c\":1},\"shared\":{\"s\":2}}");
    tb_int_advance(loop, 50);
    CHECK_EQ_INT(obs.attr_responses, 1);
    CHECK(obs.last_attr_id == "1");
    CHECK(obs.last_attr == "{\"id\":\"1\",\"reported\":{\"c\":1},\"desired\":{\"s\":2}}");
    CHECK_EQ_INT(svc.stats().metrics_sent, 1);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* metric_pub =
        test::find_last_tx_publish(pubs, "v1/devices/me/telemetry");
    CHECK(metric_pub != nullptr);
    const std::string_view mbody = test::tx_payload_or_empty(metric_pub);
    CHECK(mbody.find("\"uptimeMs\":50") != std::string_view::npos);
    CHECK(mbody.find("\"connects\":1") != std::string_view::npos);
    CHECK(mbody.find("\"ntpSynced\":false") != std::string_view::npos);
    CHECK(mbody.find("\"ts\"") == std::string_view::npos);

    s.read_error = Status::Closed;
    tb_int_advance(loop, 60);
    CHECK(!svc.online());
    CHECK_EQ_INT(svc.stats().disconnects, 1);
    CHECK_EQ_INT(obs.offline, 1);

    s.read_error = Status::Ok;
    test::feed_connack(s, 0);
    test::feed_suback(s, 5, 3);
    tb_int_advance(loop, 1060);
    CHECK(svc.online());
    CHECK_EQ_INT(svc.stats().connects, 2);
    CHECK_EQ_INT(svc.stats().reconnects, 1);
    CHECK_EQ_INT(svc.stats().logs_sent, 0);
    CHECK_EQ_INT(obs.online, 2);
    CHECK_EQ_INT(s.open_count, 2);

    svc.stop();
    CHECK(!svc.healthy());
    CHECK(!svc.online());
    CHECK(!session.online());
    CHECK_EQ_INT(svc.stats().disconnects, 1);
    CHECK_EQ_INT(obs.offline, 2);
    CHECK_EQ_INT(loop.active_timers(), 0);
    CHECK(session.telemetry("{\"x\":1}") == Status::Closed);
    CHECK_EQ_INT(test::count_tx_type(s, 14), 1);
    g_tb_int = nullptr;
}

void test_transport()
{
    using namespace tb;
    using iot::Channel;
    using iot::QoS;

    const std::string h128(128, 'h');
    const std::string tok128(128, 't');
    const std::string cid64(64, 'c');
    const std::string dev61(61, 'd');

    // Prepare errors happen before opening the stream.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        Config bad;
        bad.host = "tb.test";
        bad.port = 1883;
        bad.device_id = "dev1";
        bad.access_token = "tok1";

        {
            Config cfg = bad;
            cfg.host = "";
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
            CHECK(!t.connected());
        }
        {
            Config cfg = bad;
            cfg.port = 0;
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.host = h128;
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.host = "mqtt://tb";
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.access_token = "";
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.access_token = tok128;
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.client_id = cid64;
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.device_id = dev61;
            ThingsBoardTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.host = "127.0.0.1";
            cfg.port = 1883;
            cfg.device_id = "";
            cfg.access_token = "";
            Credentials empty_creds{};
            ThingsBoardTransport t(c, cfg, empty_creds);
            CHECK(t.start() == Status::InvalidArg);
        }
        CHECK_EQ_INT(s.open_count, 0);
    }

    // Main Standard flow.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "tb.test";
        cfg.port = 1883;
        cfg.device_id = "dev1";
        cfg.access_token = "tok1";
        cfg.keep_alive_s = 30;
        ThingsBoardTransport t(c, cfg);
        TbObs obs;
        g_tb = &obs;
        t.on_connected = cogitor::fn<&tb_connected>();
        t.on_disconnected = cogitor::fn<&tb_disconnected>();
        t.on_message = cogitor::fn<&tb_message>();
        CHECK(std::string_view(t.name()) == "thingsboard");
        CHECK(!t.connected());
        CHECK(t.send(Channel::Telemetry, "{\"a\":1}") == Status::Closed);

        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 3);
        CHECK(t.start() == Status::Ok);
        CHECK(t.connected());
        CHECK(t.start() == Status::Ok);
        CHECK_EQ_INT(obs.connected, 1);
        CHECK_EQ_INT(s.open_count, 1);
        CHECK(s.opened_host == "tb.test");
        CHECK_EQ_INT(s.opened_port, 1883);
        CHECK_EQ_INT(test::count_tx_type(s, 8), 1);
        CHECK(test::tx_contains(s, "tok1"));
        CHECK(test::tx_contains(s, "tb-dev1"));
        CHECK(test::tx_contains(s, "v1/devices/me/attributes"));
        CHECK(test::tx_contains(s, "v1/devices/me/attributes/response/+"));
        CHECK(test::tx_contains(s, "v1/devices/me/rpc/request/+"));

        s.clear_tx();
        test::feed_puback(s, 2);
        CHECK(t.send(Channel::Telemetry, " {\"temp\":25} ", QoS::AtLeastOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "v1/devices/me/telemetry"));
        CHECK(test::tx_contains(s, "{\"temp\":25}"));
        CHECK_EQ_INT(test::count_tx_type(s, 3), 1);

        s.clear_tx();
        CHECK(t.send(Channel::AttrReport, "{\"a\":1}", QoS::AtMostOnce) == Status::Ok);
        CHECK(test::tx_contains(s, "v1/devices/me/attributes"));
        CHECK(test::tx_contains(s, "{\"a\":1}"));

        s.clear_tx();
        CHECK(t.send(Channel::AttrRequest, "{\"reported\":[\"a\"]}", QoS::AtMostOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "v1/devices/me/attributes/request/3"));
        CHECK(test::tx_contains(s, "{\"clientKeys\":[\"a\"]}"));

        s.clear_tx();
        CHECK(t.send(Channel::RpcResponse,
                     "{\"id\":\"r1\",\"code\":0,\"message\":\"ok\","
                     "\"data\":{\"ok\":true}}",
                     QoS::AtMostOnce) == Status::Ok);
        CHECK(test::tx_contains(s, "v1/devices/me/rpc/response/r1"));
        CHECK(test::tx_contains(s, "{\"ok\":true}"));

        CHECK(t.send(Channel::AttrUpdate, "{}", QoS::AtMostOnce) == Status::InvalidArg);
        CHECK(t.send(Channel::Telemetry, "") == Status::InvalidArg);
        CHECK(t.send(Channel::Telemetry, "{bad") == Status::ParseError);
        CHECK(t.send(Channel::Logs, "{}") == Status::Unsupported);

        // Incoming Standard topics.
        test::feed_publish(s, "v1/devices/me/attributes", " {\"a\":1} ");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 1);
        CHECK(obs.last_ch == Channel::AttrUpdate);
        CHECK(obs.last_json == "{\"a\":1}");

        test::feed_publish(s, "v1/devices/me/attributes/response/5",
                           "{\"client\":{\"c\":1},\"shared\":{\"s\":2}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 2);
        CHECK(obs.last_ch == Channel::AttrResponse);
        CHECK(obs.last_json == "{\"id\":\"5\",\"reported\":{\"c\":1},\"desired\":{\"s\":2}}");

        test::feed_publish(s, "v1/devices/me/rpc/request/9",
                           "{\"method\":\"ping\",\"params\":[1]}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 3);
        CHECK(obs.last_ch == Channel::RpcRequest);
        CHECK(obs.last_json == "{\"id\":\"9\",\"method\":\"ping\",\"params\":[1]}");

        // Dropped downlinks.
        test::feed_publish(s, "unknown/topic", "{}");
        test::feed_publish(s, "v1/devices/me/attributes", "{bad");
        test::feed_publish(s, "v1/devices/me/rpc/request/9", "{}");
        test::feed_publish(s, "v1/devices/me/attributes/response/5", "[]");
        test::feed_publish(s, "v2/t", "{}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 3);

        t.stop();
        CHECK(!t.connected());
        CHECK_EQ_INT(obs.disconnected, 1);
        CHECK(t.send(Channel::Telemetry, "{\"a\":1}") == Status::Closed);
        t.stop();
        CHECK_EQ_INT(obs.disconnected, 1);
        g_tb = nullptr;
    }

    // Custom basic credentials override.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Credentials creds;
        CHECK(build_basic_credentials("user", "pass", "cid1", creds) == Status::Ok);
        Config cfg;
        cfg.host = "tb.auth";
        cfg.port = 1883;
        cfg.device_id = "ignored";
        ThingsBoardTransport t(c, cfg, creds);
        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 3);
        CHECK(t.start() == Status::Ok);
        CHECK(test::tx_contains(s, "user"));
        CHECK(test::tx_contains(s, "pass"));
        CHECK(test::tx_contains(s, "cid1"));
        CHECK(!test::tx_contains(s, "tb-ignored"));
        t.stop();
    }

    // Explicit client_id override wins over credentials.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Credentials creds;
        CHECK(build_basic_credentials("user", "pass", "cid1", creds) == Status::Ok);
        Config cfg;
        cfg.host = "tb.auth";
        cfg.port = 1883;
        cfg.client_id = "override-cid";
        ThingsBoardTransport t(c, cfg, creds);
        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 3);
        CHECK(t.start() == Status::Ok);
        CHECK(test::tx_contains(s, "override-cid"));
        CHECK(!test::tx_contains(s, "cid1"));
        t.stop();
    }

    // Token-only configuration without device_id uses the default client id.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "tb.token";
        cfg.port = 1883;
        cfg.access_token = "tok2";
        ThingsBoardTransport t(c, cfg);
        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 3);
        CHECK(t.start() == Status::Ok);
        CHECK(test::tx_contains(s, "tok2"));
        CHECK(test::tx_contains(s, "cogitor-tb"));
        t.stop();
    }

    // Short v2 style transport.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "tb.short";
        cfg.port = 1883;
        cfg.device_id = "dev1";
        cfg.access_token = "tok1";
        cfg.style = TopicStyle::Short;
        ThingsBoardTransport t(c, cfg);
        TbObs obs;
        g_tb = &obs;
        t.on_connected = cogitor::fn<&tb_connected>();
        t.on_disconnected = cogitor::fn<&tb_disconnected>();
        t.on_message = cogitor::fn<&tb_message>();
        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 3);
        CHECK(t.start() == Status::Ok);
        CHECK(test::tx_contains(s, "v2/a"));
        CHECK(test::tx_contains(s, "v2/a/res/+"));
        CHECK(test::tx_contains(s, "v2/r/req/+"));

        s.clear_tx();
        CHECK(t.send(Channel::Telemetry, "{\"x\":1}", QoS::AtMostOnce) == Status::Ok);
        CHECK(test::tx_contains(s, "v2/t"));
        CHECK(test::tx_contains(s, "{\"x\":1}"));

        s.clear_tx();
        CHECK(t.send(Channel::AttrRequest, "{\"reported\":[\"x\"]}", QoS::AtMostOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "v2/a/req/2"));
        CHECK(test::tx_contains(s, "{\"clientKeys\":[\"x\"]}"));

        test::feed_publish(s, "v2/a", "{\"a\":1}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 1);
        CHECK(obs.last_ch == Channel::AttrUpdate && obs.last_json == "{\"a\":1}");

        test::feed_publish(s, "v2/a/res/3", "{\"client\":{\"c\":1}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 2);
        CHECK(obs.last_ch == Channel::AttrResponse &&
              obs.last_json == "{\"id\":\"3\",\"reported\":{\"c\":1}}");

        test::feed_publish(s, "v2/r/req/4", "{\"method\":\"ping\",\"params\":{}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 3);
        CHECK(obs.last_ch == Channel::RpcRequest &&
              obs.last_json == "{\"id\":\"4\",\"method\":\"ping\",\"params\":{}}");

        // Standard topics are ignored under the Short style.
        test::feed_publish(s, "v1/devices/me/rpc/request/4",
                           "{\"method\":\"ping\",\"params\":{}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 3);
        t.stop();
        g_tb = nullptr;
    }

    // Connect timeout.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "tb.test";
        cfg.port = 1883;
        cfg.device_id = "dev1";
        cfg.access_token = "tok1";
        ThingsBoardTransport t(c, cfg);
        CHECK(t.start() == Status::Timeout);
        CHECK(!t.connected());
        CHECK_EQ_INT(s.open_count, 1);
        t.poll(0);
        t.stop();
    }

    // Reconnect with exponential backoff, resetting after success.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "tb.test";
        cfg.port = 1883;
        cfg.device_id = "dev1";
        cfg.access_token = "tok1";
        ThingsBoardOptions opts;
        opts.clock = &test::fake_now;
        opts.reconnect_min_ms = 1000;
        opts.reconnect_max_ms = 4000;
        ThingsBoardTransport t(c, cfg, opts);
        TbObs obs;
        g_tb = &obs;
        t.on_connected = cogitor::fn<&tb_connected>();
        t.on_disconnected = cogitor::fn<&tb_disconnected>();
        t.on_message = cogitor::fn<&tb_message>();

        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 3);
        CHECK(t.start() == Status::Ok);
        CHECK_EQ_INT(obs.connected, 1);
        CHECK_EQ_INT(s.open_count, 1);

        s.read_error = Status::Closed;
        t.poll(0);
        CHECK(!t.connected());
        CHECK_EQ_INT(obs.disconnected, 1);
        CHECK_EQ_INT(s.open_count, 1);

        test::g_fake_now = 999;
        s.read_error = Status::Ok;
        t.poll(0);
        CHECK(!t.connected());
        CHECK_EQ_INT(s.open_count, 1);

        test::g_fake_now = 1000;
        test::feed_connack(s, 0);
        test::feed_suback(s, 2, 3);
        t.poll(0);
        CHECK(t.connected());
        CHECK_EQ_INT(obs.connected, 2);
        CHECK_EQ_INT(s.open_count, 2);

        s.read_error = Status::Closed;
        t.poll(0);
        CHECK(!t.connected());
        CHECK_EQ_INT(obs.disconnected, 2);
        test::g_fake_now = 1999;
        s.read_error = Status::Ok;
        t.poll(0);
        CHECK(!t.connected());
        CHECK_EQ_INT(s.open_count, 2);

        test::g_fake_now = 2000;
        test::feed_connack(s, 0);
        test::feed_suback(s, 3, 3);
        t.poll(0);
        CHECK(t.connected());
        CHECK_EQ_INT(obs.connected, 3);
        CHECK_EQ_INT(s.open_count, 3);
        g_tb = nullptr;
    }
}

} // namespace

void thingsboard()
{
    test_credentials();
    test_topics();
    test_encode();
    test_decode();
    test_iot_integration();
    test_transport();
}

} // namespace tests
