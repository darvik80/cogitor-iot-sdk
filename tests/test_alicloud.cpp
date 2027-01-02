#include <string>
#include <string_view>
#include <vector>

#include "cogitor/adapters/alicloud.hpp"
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

namespace al = cogitor::adapter::alicloud;

struct Encoded {
    Status status = Status::Ok;
    std::string topic;
    std::string body;
};

Encoded encode(Channel ch, std::string_view json, std::string_view message_id = "",
               std::string_view reply_method = "")
{
    al::TopicString topic;
    char body[al::kBodyMax];
    size_t len = 0;
    Encoded out;
    out.status = al::encode_uplink(ch, "pk1", "dev1", json, message_id, topic,
                                   std::span<char>(body, sizeof(body)), len, reply_method);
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

Decoded decode(std::string_view topic, std::string_view payload)
{
    Decoded out;
    char body[al::kBodyMax];
    size_t len = 0;
    out.status = al::decode_downlink(topic, payload, out.channel,
                                     std::span<char>(body, sizeof(body)), len);
    if (out.status == Status::Ok) {
        out.json.assign(body, len);
    }
    return out;
}

struct AlinkObs {
    int connected = 0;
    int disconnected = 0;
    int messages = 0;
    iot::Channel last_ch = iot::Channel::Telemetry;
    std::string last_json;
};

AlinkObs* g_alink = nullptr;

void alink_connected()
{
    if (g_alink != nullptr) {
        ++g_alink->connected;
    }
}

void alink_disconnected()
{
    if (g_alink != nullptr) {
        ++g_alink->disconnected;
    }
}

void alink_message(iot::Channel ch, std::string_view json)
{
    if (g_alink != nullptr) {
        ++g_alink->messages;
        g_alink->last_ch = ch;
        g_alink->last_json.assign(json);
    }
}

void test_credentials()
{
    using namespace al;
    CHECK(default_timestamp() == "2524608000000");
    CHECK(timestamp_from_client_id("dev&pk|timestamp=12345,ext=3") == "12345");
    CHECK(timestamp_from_client_id("timestamp=77") == "77");
    CHECK(timestamp_from_client_id("timestamp=abc") == default_timestamp());
    CHECK(timestamp_from_client_id("timestamp=123abc") == "123");
    CHECK(timestamp_from_client_id("none") == default_timestamp());
    CHECK(timestamp_from_client_id("") == default_timestamp());

    FixedString<128> user;
    CHECK(build_username("pk1", "dev1", user) == Status::Ok);
    CHECK(user.view() == "dev1&pk1");
    CHECK(build_username("", "dev1", user) == Status::InvalidArg);
    CHECK(build_username("pk1", "", user) == Status::InvalidArg);
    const std::string p64(64, 'p');
    const std::string d64(64, 'd');
    CHECK(build_username(p64, "dev", user) == Status::InvalidArg);
    CHECK(build_username("pk", d64, user) == Status::InvalidArg);
    const std::string p63(63, 'p');
    const std::string d63(63, 'd');
    CHECK(build_username(p63, d63, user) == Status::Ok);
    CHECK_EQ_INT(user.size(), 127);

    // Known HMAC vector.
    FixedString<64> sign;
    CHECK(build_sign("secret1", "pk1", "dev1", "2524608000000", sign) == Status::Ok);
    CHECK(sign.view() ==
          "0CEDFEAFB214592BCF68907FDC9B998158CB78C421CF5E2363DD457149D44233");
    FixedString<64> sign_default;
    CHECK(build_sign("secret1", "pk1", "dev1", "", sign_default) == Status::Ok);
    CHECK(sign_default.view() == sign.view());
    FixedString<64> sign2;
    CHECK(build_sign("secret1", "pk1", "dev1", "2524608000001", sign2) == Status::Ok);
    CHECK(sign2.view() != sign.view());
    CHECK(build_sign("", "pk1", "dev1", "", sign2) == Status::InvalidArg);
    CHECK(build_sign("secret", "", "dev1", "", sign2) == Status::InvalidArg);
    // Long secrets and non-ASCII bytes are accepted.
    const std::string long_secret(200, 's');
    CHECK(build_sign(long_secret, "pk1", "dev1", "", sign2) == Status::Ok);
    CHECK_EQ_INT(sign2.size(), 64);
    CHECK(build_sign("s", "pk1", "dev1", "", sign2) == Status::Ok);
    CHECK_EQ_INT(sign2.size(), 64);
    CHECK(build_sign(std::string_view("\x01\x02", 2), "pk1", "dev1", "", sign2) ==
          Status::Ok);

    // verify_auth accepts canonical, lowercase and padded passwords.
    CHECK(verify_auth(sign.view(), "secret1", "pk1", "dev1",
                      "dev1&pk1|timestamp=2524608000000,ext=3"));
    std::string lower(sign.view());
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    CHECK(verify_auth(lower, "secret1", "pk1", "dev1",
                      "dev1&pk1|timestamp=2524608000000"));
    CHECK(verify_auth(" \t" + std::string(sign.view()) + "\r\n", "secret1", "pk1", "dev1",
                      "dev1&pk1|timestamp=2524608000000"));
    CHECK(!verify_auth(sign.view(), "secret1", "pk1", "dev1",
                       "dev1&pk1|timestamp=2524608000001"));
    CHECK(!verify_auth("", "secret1", "pk1", "dev1", "timestamp=2524608000000"));
    CHECK(!verify_auth(sign.view(), "", "pk1", "dev1", "timestamp=2524608000000"));
    CHECK(!verify_auth("ABC", "secret1", "pk1", "dev1", "timestamp=2524608000000"));
    std::string bad(sign.view());
    bad[10] = bad[10] == '0' ? '1' : '0';
    CHECK(!verify_auth(bad, "secret1", "pk1", "dev1", "timestamp=2524608000000"));
    CHECK(!verify_auth(std::string(64, 'Z'), "secret1", "pk1", "dev1",
                       "timestamp=2524608000000"));

    FixedString<256> cid;
    CHECK(build_client_id("pk1", "dev1", "", cid) == Status::Ok);
    CHECK(cid.view() ==
          "dev1&pk1|timestamp=2524608000000,ext=3,_ss=2,_v=1.0.0,_m=ESP32-S3,"
          "securemode=3,signmethod=hmacsha256,lan=cpp|");
    CHECK(build_client_id("pk1", "dev1", "99", cid, "sdk-model") == Status::Ok);
    CHECK(cid.view() ==
          "dev1&pk1|timestamp=99,ext=3,_ss=2,_v=1.0.0,_m=sdk-model,"
          "securemode=3,signmethod=hmacsha256,lan=cpp|");
    CHECK(build_client_id("pk1", "dev1", "", cid, "") == Status::Ok);
    CHECK(cid.view().find("_m=ESP32-S3") != std::string_view::npos);
    CHECK(build_client_id("pk1", "dev1", std::string(200, '9'), cid) == Status::InvalidArg);
    CHECK(build_client_id("pk1", "dev1", "", cid, std::string(200, 'm')) ==
          Status::InvalidArg);
    CHECK(build_client_id("", "dev1", "", cid) == Status::InvalidArg);

    AlinkCredentials creds;
    CHECK(build_credentials("pk1", "dev1", "secret1", "2524608000000", creds) == Status::Ok);
    CHECK(creds.username.view() == "dev1&pk1");
    CHECK(creds.password.view() == sign.view());
    CHECK(creds.client_id.view().find("timestamp=2524608000000") !=
          std::string_view::npos);
    CHECK(build_credentials("", "dev1", "s", "", creds) == Status::InvalidArg);
    CHECK(build_credentials("pk1", "dev1", "", "", creds) == Status::InvalidArg);
    CHECK(build_credentials(p63, d63, "s", "", creds) == Status::Ok);
    CHECK(build_credentials(p64, "dev1", "s", "", creds) == Status::InvalidArg);
}

void test_topics_and_signatures()
{
    using namespace al;
    TopicString topic;
    CHECK(build_sys_topic("pk", "dev", "thing/event/property/post", topic) == Status::Ok);
    CHECK(topic.view() == "/sys/pk/dev/thing/event/property/post");
    CHECK(build_sys_topic("pk", "dev", "", topic) == Status::InvalidArg);
    CHECK(build_sys_topic("", "dev", "x", topic) == Status::InvalidArg);
    CHECK(build_sys_topic("p+", "dev", "x", topic) == Status::InvalidArg);
    CHECK(build_sys_topic("pk", "d#", "x", topic) == Status::InvalidArg);
    CHECK(build_sys_topic(std::string(300, 'p'), "dev", "x", topic) == Status::NoMem);

    CHECK(build_ntp_topic("pk", "dev", "request", topic) == Status::Ok);
    CHECK(topic.view() == "/ext/ntp/pk/dev/request");
    CHECK(build_ntp_topic("pk", "dev", "", topic) == Status::InvalidArg);
    CHECK(build_ntp_topic("pk", "d/ev", "request", topic) == Status::Ok);
    CHECK(build_ntp_topic("pk", "dev", "a+b", topic) == Status::InvalidArg);
    CHECK(build_ntp_topic(std::string(300, 'p'), "dev", "x", topic) == Status::NoMem);

    CHECK(build_ota_topic("inform", "pk", "dev", topic) == Status::Ok);
    CHECK(topic.view() == "/ota/device/inform/pk/dev");
    CHECK(build_ota_topic("", "pk", "dev", topic) == Status::InvalidArg);
    CHECK(build_ota_topic("up#", "pk", "dev", topic) == Status::InvalidArg);
    CHECK(build_ota_topic("inform", "pk", std::string(300, 'd'), topic) == Status::NoMem);

    FixedString<128> host;
    CHECK(build_broker_host("pk1", "cn-shanghai", host) == Status::Ok);
    CHECK(host.view() == "pk1.iot-as-mqtt.cn-shanghai.aliyuncs.com");
    CHECK(build_broker_host("pk1", "", host) == Status::InvalidArg);
    CHECK(build_broker_host("", "region", host) == Status::InvalidArg);
    CHECK(build_broker_host(std::string(64, 'p'), "r", host) == Status::InvalidArg);
    CHECK(build_broker_host("pk1", std::string(200, 'r'), host) == Status::NoMem);

    FixedString<256> uri;
    CHECK(build_uri("pk1", "ap-southeast-1", false, 0, uri) == Status::Ok);
    CHECK(uri.view() == "ws://pk1.iot-as-mqtt.ap-southeast-1.aliyuncs.com:1883");
    CHECK(build_uri("pk1", "ap-southeast-1", true, 0, uri) == Status::Ok);
    CHECK(uri.view() == "wss://pk1.iot-as-mqtt.ap-southeast-1.aliyuncs.com:8883");
    CHECK(build_uri("pk1", "r", true, 443, uri) == Status::Ok);
    CHECK(uri.view() == "wss://pk1.iot-as-mqtt.r.aliyuncs.com:443");
    CHECK(build_uri("", "r", false, 0, uri) == Status::InvalidArg);

    CHECK(topic_id_valid("abc"));
    CHECK(topic_id_valid("a/b"));
    CHECK(!topic_id_valid(""));
    CHECK(!topic_id_valid("a+"));
    CHECK(!topic_id_valid("a#"));

    // Uplink topic parsing.
    UplinkTopic up;
    CHECK(parse_uplink_topic("/sys/pk/dev/thing/event/property/post", up));
    CHECK(up.kind == UplinkKind::Telemetry);
    CHECK(up.product == "pk");
    CHECK(up.device == "dev");
    CHECK(parse_uplink_topic("sys/pk/dev/thing/property/desired/get", up));
    CHECK(up.kind == UplinkKind::AttrGet);
    CHECK(parse_uplink_topic(" /sys/pk/dev/thing/property/desired/delete ", up));
    CHECK(up.kind == UplinkKind::AttrDelete);
    CHECK(parse_uplink_topic("/sys/pk/dev/thing/ota/firmware/get", up));
    CHECK(up.kind == UplinkKind::OtaQuery);
    CHECK(parse_uplink_topic("/sys/pk/dev/thing/log/post", up));
    CHECK(up.kind == UplinkKind::Logs);
    CHECK(parse_uplink_topic("/sys/pk/dev/thing/event/alarm/post", up));
    CHECK(up.kind == UplinkKind::Event && up.aux == "alarm");
    CHECK(parse_uplink_topic("/sys/pk/dev/thing/service/echo/_reply", up));
    CHECK(up.kind == UplinkKind::RpcResponse && up.aux == "echo");
    CHECK(parse_uplink_topic("/sys/pk/dev/thing/service/property/set_reply", up));
    CHECK(up.kind == UplinkKind::RpcResponse && up.aux == "property/set");
    CHECK(parse_uplink_topic("/ext/ntp/pk/dev/request", up));
    CHECK(up.kind == UplinkKind::NtpRequest && up.product == "pk" && up.device == "dev");
    CHECK(parse_uplink_topic("/ota/device/inform/pk/dev", up));
    CHECK(up.kind == UplinkKind::OtaVersion && up.product == "pk" && up.device == "dev");
    CHECK(parse_uplink_topic("/ota/device/progress/pk/dev", up));
    CHECK(up.kind == UplinkKind::OtaProgress);

    const char* bad_up[] = {
        "",
        "sys/pk/dev",
        "sys//dev/x",
        "sys/pk//x",
        "sys/pk/dev/",
        "sys/pk+/dev/thing/log/post",
        "sys/pk/dev/thing/event//post",
        "sys/pk/dev/thing/service//_reply",
        "sys/pk/dev/unknown",
        "/ext/ntp/pk/dev/get",
        "/ext/ntp/pk/dev/a/b",
        "/ota/device/unknown/pk/dev",
        "/ota/device/inform/pk/dev/extra",
        "/ota/device/inform/pk/",
        "/other/pk/dev/x",
    };
    UplinkTopic before = up;
    for (const char* t : bad_up) {
        CHECK(!parse_uplink_topic(t, up));
    }
    CHECK(up.kind == before.kind);

    // Downlink topic parsing.
    DownlinkTopic dn;
    CHECK(parse_downlink_topic("/sys/pk/dev/thing/service/echo", dn));
    CHECK(dn.kind == DownlinkTopicKind::RpcRequest && dn.method == "echo" &&
          dn.product == "pk" && dn.device == "dev");
    CHECK(parse_downlink_topic("/sys/pk/dev/thing/service/property/set", dn));
    CHECK(dn.kind == DownlinkTopicKind::RpcRequest && dn.method == "property/set");
    CHECK(parse_downlink_topic("/sys/pk/dev/thing/property/desired/get_reply", dn));
    CHECK(dn.kind == DownlinkTopicKind::DesiredGetReply);
    CHECK(parse_downlink_topic("/sys/pk/dev/thing/property/desired/delete_reply", dn));
    CHECK(dn.kind == DownlinkTopicKind::DesiredDeleteReply);
    CHECK(parse_downlink_topic("/ext/ntp/pk/dev/response", dn));
    CHECK(dn.kind == DownlinkTopicKind::NtpResponse);
    CHECK(parse_downlink_topic("/ota/device/upgrade/pk/dev", dn));
    CHECK(dn.kind == DownlinkTopicKind::OtaUpgrade);

    const char* bad_dn[] = {
        "",
        "/sys/pk/dev/thing/service/",
        "/sys/pk/dev/thing/service/a+b",
        "/sys/pk/dev/thing/property/desired/get",
        "/ext/ntp/pk/dev/request",
        "/ota/device/inform/pk/dev",
        "/ota/device/upgrade/pk/dev/extra",
        "/other/x",
    };
    for (const char* t : bad_dn) {
        CHECK(!parse_downlink_topic(t, dn));
    }
}

void test_encode()
{
    using namespace al;
    using iot::Channel;

    // Telemetry flat, wrapper with ts, values wrapper with ts=0, sample array.
    Encoded e = encode(Channel::Telemetry, "{\"temp\":25}", "7");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/event/property/post");
    CHECK(e.body ==
          "{\"id\":\"7\",\"version\":\"1.0\","
          "\"method\":\"thing.event.property.post\",\"params\":{\"temp\":25}}");

    e = encode(Channel::AttrReport, "{\"values\":{\"a\":1},\"ts\":123}");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/event/property/post");
    CHECK(e.body ==
          "{\"id\":\"\",\"version\":\"1.0\","
          "\"method\":\"thing.event.property.post\","
          "\"params\":{\"a\":{\"value\":1,\"time\":123}}}");

    e = encode(Channel::Telemetry, "{\"values\":{\"a\":1},\"ts\":0}");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find("\"params\":{\"a\":1}") != std::string::npos);

    e = encode(Channel::Telemetry,
               "[{\"ts\":10,\"values\":{\"a\":1}},{\"values\":{\"b\":2}}]", "8");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find("\"id\":\"8\"") != std::string::npos);
    CHECK(e.body.find(
              "\"params\":{\"a\":{\"value\":1,\"time\":10},\"b\":2}}") !=
          std::string::npos);

    // Telemetry id from body wins over message_id.
    e = encode(Channel::Telemetry, "{\"id\":\"custom\",\"x\":1}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find("\"id\":\"custom\"") != std::string::npos);

    e = encode(Channel::Telemetry, "", "1");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::Telemetry, "{bad", "1");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Telemetry, "42", "1");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Telemetry, "{\"values\":42}", "1");
    CHECK(e.status == Status::Ok &&
          e.body.find("\"params\":{\"values\":42}") != std::string::npos);
    e = encode(Channel::Telemetry, "[{\"a\":1}]", "1");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Telemetry, "{\"a\":1}", "");
    CHECK(e.status == Status::Ok && e.body.find("\"id\":\"\"") != std::string::npos);
    e = encode(Channel::Telemetry, "{\"id\":null,\"a\":1}", "5");
    CHECK(e.status == Status::Ok && e.body.find("\"id\":\"5\"") != std::string::npos);
    e = encode(Channel::Telemetry, "{\"a\":1}");
    CHECK(e.status == Status::Ok);

    TopicString overflow_topic;
    char tiny[4];
    size_t tiny_len = 0;
    CHECK(al::encode_uplink(Channel::Telemetry, "pk1", "dev1", "{\"a\":1}", "1",
                            overflow_topic, std::span<char>(tiny, sizeof(tiny)),
                            tiny_len) == Status::NoMem);
    CHECK(al::encode_uplink(Channel::AttrUpdate, "pk1", "dev1", "{\"a\":1}", "1",
                            overflow_topic, std::span<char>(tiny, sizeof(tiny)),
                            tiny_len) == Status::InvalidArg);

    // Events.
    e = encode(Channel::Events,
               "{\"type\":\"alarm\",\"data\":{\"x\":1},\"ts\":99,\"id\":\"e1\"}", "5");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/event/alarm/post");
    CHECK(e.body ==
          "{\"id\":\"e1\",\"version\":\"1.0\",\"method\":\"thing.event.alarm.post\","
          "\"params\":{\"value\":{\"x\":1},\"time\":99}}");
    e = encode(Channel::Events, "{\"type\":\"alarm\"}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.body ==
          "{\"id\":\"9\",\"version\":\"1.0\",\"method\":\"thing.event.alarm.post\","
          "\"params\":{}}");
    e = encode(Channel::Events, "{\"type\":\"alarm\",\"data\":null,\"ts\":\"bad\"}", "9");
    CHECK(e.status == Status::Ok && e.body.find("\"params\":{}") != std::string::npos);
    e = encode(Channel::Events, "{\"type\":\"\",\"data\":1}", "9");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Events, "{\"type\":\"a+b\"}", "9");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Events, "{\"data\":1}", "9");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Events, "[1]", "9");
    CHECK(e.status == Status::ParseError);

    // Attr request.
    e = encode(Channel::AttrRequest, "{\"id\":\"req1\",\"desired\":[\"a\",\"b\"]}");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/property/desired/get");
    CHECK(e.body ==
          "{\"id\":\"req1\",\"version\":\"1.0\","
          "\"method\":\"thing.property.desired.get\",\"params\":[\"a\",\"b\"]}");
    e = encode(Channel::AttrRequest, "{\"id\":5,\"reported\":[\"r\"]}");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find("\"id\":\"5\"") != std::string::npos);
    CHECK(e.body.find("\"params\":[\"r\"]") != std::string::npos);
    e = encode(Channel::AttrRequest, "{\"id\":\"x\",\"desired\":[\"d\"],\"reported\":[\"r\"]}");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find("\"params\":[\"d\"]") != std::string::npos);
    e = encode(Channel::AttrRequest, "{\"id\":\"x\"}");
    CHECK(e.status == Status::Ok && e.body.find("\"params\":[]") != std::string::npos);
    e = encode(Channel::AttrRequest, "{\"desired\":[\"a\"]}", "mid");
    CHECK(e.status == Status::Ok && e.body.find("\"id\":\"mid\"") != std::string::npos);
    e = encode(Channel::AttrRequest, "{\"desired\":[\"a\"]}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::AttrRequest, "{\"id\":\"x\",\"desired\":\"a\"}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::AttrRequest, "{\"id\":\"x\",\"desired\":[}");
    CHECK(e.status == Status::ParseError);

    // RPC response.
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r1\",\"code\":0,\"message\":\"ok\",\"data\":{\"v\":1}}");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/service/property/set_reply");
    CHECK(e.body == "{\"id\":\"r1\",\"code\":200,\"message\":\"ok\",\"data\":{\"v\":1}}");
    e = encode(Channel::RpcResponse, "{\"id\":\"r1\",\"code\":5,\"message\":\"bad\"}",
               "", "echo");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/service/echo/_reply");
    CHECK(e.body == "{\"id\":\"r1\",\"code\":5,\"message\":\"bad\"}");
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r2\",\"code\":\"-1\",\"message\":\"x\",\"method\":\"echo\"}");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/service/echo/_reply");
    CHECK(e.body.find("\"code\":-1") != std::string::npos);
    e = encode(Channel::RpcResponse,
               "{\"id\":\"r3\",\"code\":7,\"message\":\"x\",\"method\":\"property/set\"}");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/service/property/set_reply");
    e = encode(Channel::RpcResponse, "{\"id\":\"r4\",\"data\":null}", "", "echo");
    CHECK(e.status == Status::Ok);
    CHECK(e.body == "{\"id\":\"r4\",\"code\":200,\"message\":\"\",\"data\":null}");
    e = encode(Channel::RpcResponse, "{\"code\":0,\"message\":\"x\"}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::RpcResponse, "{\"id\":\"\",\"code\":0}");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::RpcResponse, "{\"id\":\"r\",\"code\":\"bad\"}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::RpcResponse, "{\"id\":\"r\",\"message\":{}}");
    CHECK(e.status == Status::ParseError);

    // NTP.
    e = encode(Channel::NtpRequest, "{\"id\":\"n1\",\"deviceSendTime\":1700}");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/ext/ntp/pk1/dev1/request");
    CHECK(e.body ==
          "{\"id\":\"n1\",\"version\":\"1.0\",\"deviceSendTime\":\"1700\"}");
    e = encode(Channel::NtpRequest, "{\"deviceSendTime\":\"-12\"}", "m1");
    CHECK(e.status == Status::Ok && e.body.find("\"id\":\"m1\"") != std::string::npos &&
          e.body.find("\"deviceSendTime\":\"-12\"") != std::string::npos);
    e = encode(Channel::NtpRequest, "{\"id\":\"n1\"}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::NtpRequest, "{\"id\":\"n1\",\"deviceSendTime\":\"x\"}");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::NtpRequest, "{\"id\":\"n1\",\"deviceSendTime\":true}");
    CHECK(e.status == Status::ParseError);

    // OTA version/query/progress.
    e = encode(Channel::OtaVersion, "{\"id\":\"o1\",\"version\":\"1.2.3\",\"module\":\"mcu\"}",
               "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/ota/device/inform/pk1/dev1");
    CHECK(e.body == "{\"id\":\"o1\",\"params\":{\"version\":\"1.2.3\",\"module\":\"mcu\"}}");
    e = encode(Channel::OtaVersion, "{\"version\":\"1.0\"}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.body == "{\"id\":\"9\",\"params\":{\"version\":\"1.0\",\"module\":\"\"}}");
    e = encode(Channel::OtaVersion, "{\"version\":\"\"}", "9");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::OtaVersion, "{\"id\":\"o\"}", "9");
    CHECK(e.status == Status::InvalidArg);
    e = encode(Channel::OtaVersion, "{\"version\":7}", "9");
    CHECK(e.status == Status::Ok && e.body.find("\"version\":\"7\"") != std::string::npos);

    e = encode(Channel::OtaQuery, "{\"id\":\"q1\",\"module\":\"mcu\"}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/ota/firmware/get");
    CHECK(e.body ==
          "{\"id\":\"q1\",\"version\":\"1.0\",\"method\":\"thing.ota.firmware.get\","
          "\"params\":{\"module\":\"mcu\"}}");
    e = encode(Channel::OtaQuery, "{}", "9");
    CHECK(e.status == Status::Ok &&
          e.body.find("\"params\":{\"module\":\"\"}") != std::string::npos);
    e = encode(Channel::OtaQuery, "[]", "9");
    CHECK(e.status == Status::ParseError);

    e = encode(Channel::OtaProgress,
               "{\"id\":\"p1\",\"module\":\"mcu\",\"step\":50,\"desc\":\"half\"}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/ota/device/progress/pk1/dev1");
    CHECK(e.body ==
          "{\"id\":\"p1\",\"params\":{\"module\":\"mcu\",\"step\":\"50\","
          "\"desc\":\"half\"}}");
    e = encode(Channel::OtaProgress, "{\"module\":\"mcu\",\"step\":\"75\",\"desc\":7}",
               "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.body ==
          "{\"id\":\"9\",\"params\":{\"module\":\"mcu\",\"step\":\"75\","
          "\"desc\":\"7\"}}");
    e = encode(Channel::OtaProgress, "{}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.body ==
          "{\"id\":\"9\",\"params\":{\"module\":\"\",\"step\":\"0\",\"desc\":\"\"}}");
    e = encode(Channel::OtaProgress, "{\"step\":\"x\"}", "9");
    CHECK(e.status == Status::ParseError);

    // Logs.
    e = encode(Channel::Logs,
               "{\"id\":\"l1\",\"utcTime\":\"1700\",\"logLevel\":\"INFO\","
               "\"module\":\"net\",\"code\":\"200\",\"logContent\":\"started\","
               "\"traceContext\":\"tr1\"}",
               "5");
    CHECK(e.status == Status::Ok);
    CHECK(e.topic == "/sys/pk1/dev1/thing/log/post");
    CHECK(e.body ==
          "{\"id\":\"l1\",\"version\":\"1.0\",\"method\":\"thing.log.post\","
          "\"params\":[{\"utcTime\":\"1700\",\"logLevel\":\"INFO\",\"module\":\"net\","
          "\"code\":\"200\",\"logContent\":\"started\",\"traceContext\":\"tr1\"}]}");

    e = encode(Channel::Logs,
               "{\"ts\":123,\"level\":2,\"message\":\"m\",\"code\":404,"
               "\"context\":{\"traceContext\":\"ctx\"}}",
               "8");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find("\"id\":\"8\"") != std::string::npos);
    CHECK(e.body.find(
              "{\"utcTime\":123,\"logLevel\":\"2\",\"module\":\"\",\"code\":\"404\","
              "\"logContent\":\"m\",\"traceContext\":\"ctx\"}") != std::string::npos);

    e = encode(Channel::Logs,
               "[{\"utcTime\":1,\"logLevel\":\"A\",\"logContent\":\"one\"},"
               "{\"ts\":2,\"level\":\"B\",\"message\":\"two\"}]",
               "m9");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find("\"id\":\"m9\"") != std::string::npos);
    CHECK(e.body.find(
              "{\"utcTime\":1,\"logLevel\":\"A\",\"module\":\"\",\"code\":\"\","
              "\"logContent\":\"one\"}") != std::string::npos);
    CHECK(e.body.find(
              "{\"utcTime\":2,\"logLevel\":\"B\",\"module\":\"\",\"code\":\"\","
              "\"logContent\":\"two\"}") != std::string::npos);

    e = encode(Channel::Logs, "{\"utcTime\":1}", "9");
    CHECK(e.status == Status::Ok);
    CHECK(e.body.find(
              "{\"utcTime\":1,\"logLevel\":\"\",\"module\":\"\",\"code\":\"\","
              "\"logContent\":\"\"}") != std::string::npos);
    e = encode(Channel::Logs, "[{\"x\":1},42]", "9");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Logs, "\"text\"", "9");
    CHECK(e.status == Status::ParseError);
    e = encode(Channel::Logs, "{\"level\":null}", "9");
    CHECK(e.status == Status::Ok &&
          e.body.find("\"logLevel\":\"\"") != std::string::npos);
    e = encode(Channel::Logs, "{\"context\":{\"traceContext\":\"\"}}", "9");
    CHECK(e.status == Status::Ok && e.body.find("\"traceContext\"") == std::string::npos);
}

void test_decode()
{
    using namespace al;
    using iot::Channel;

    Decoded d = decode("/other/topic", "{}");
    CHECK(d.status == Status::NotFound);

    // RPC request.
    d = decode("/sys/pk1/dev1/thing/service/echo",
               "{\"id\":\"r1\",\"method\":\"thing.service.echo\","
               "\"params\":{\"x\":1}}");
    CHECK(d.status == Status::Ok);
    CHECK(d.channel == Channel::RpcRequest);
    CHECK(d.json == "{\"id\":\"r1\",\"method\":\"echo\",\"params\":{\"x\":1}}");
    d = decode("/sys/pk1/dev1/thing/service/echo", "{\"id\":5}");
    CHECK(d.status == Status::Ok);
    CHECK(d.json == "{\"id\":\"5\",\"method\":\"echo\",\"params\":{}}");
    d = decode("/sys/pk1/dev1/thing/service/echo", "{\"id\":\"r\",\"params\":null}");
    CHECK(d.status == Status::Ok && d.json.find("\"params\":{}") != std::string::npos);
    d = decode("/sys/pk1/dev1/thing/service/echo", "{}");
    CHECK(d.status == Status::ParseError);
    d = decode("/sys/pk1/dev1/thing/service/echo", "{\"id\":\"\"}");
    CHECK(d.status == Status::ParseError);
    d = decode("/sys/pk1/dev1/thing/service/echo", "[]");
    CHECK(d.status == Status::ParseError);

    // Property set converts stringified scalars and containers.
    d = decode("/sys/pk1/dev1/thing/service/property/set",
               "{\"id\":\"s1\",\"method\":\"thing.service.property.set\","
               "\"params\":{\"a\":\"1\",\"b\":\"true\",\"c\":\"null\","
               "\"d\":\"{\\\"x\\\":1}\",\"e\":\"[1,2]\",\"f\":\"text\","
               "\"g\":\" 1 \",\"h\":\"1.5\"}}");
    CHECK(d.status == Status::Ok);
    CHECK(d.channel == Channel::AttrUpdate);
    CHECK(d.json ==
          "{\"a\":1,\"b\":true,\"c\":null,\"d\":{\"x\":1},\"e\":[1,2],"
          "\"f\":\"text\",\"g\":\" 1 \",\"h\":1.5}");
    d = decode("/sys/pk1/dev1/thing/service/property/set",
               "{\"id\":\"s1\",\"params\":{\"a\":\"1\"}}");
    CHECK(d.status == Status::Ok && d.channel == Channel::AttrUpdate &&
          d.json == "{\"a\":1}");
    d = decode("/sys/pk1/dev1/thing/service/property/set",
               "{\"id\":\"s1\",\"params\":null}");
    CHECK(d.status == Status::Ok && d.json == "{}");
    d = decode("/sys/pk1/dev1/thing/service/property/set",
               "{\"id\":\"s1\",\"params\":42}");
    CHECK(d.status == Status::ParseError);
    d = decode("/sys/pk1/dev1/thing/service/property/set",
               "{\"id\":\"s1\",\"method\":\"thing.service.other\",\"params\":{}}");
    CHECK(d.status == Status::Ok && d.channel == Channel::RpcRequest &&
          d.json == "{\"id\":\"s1\",\"method\":\"property/set\",\"params\":{}}");
    d = decode("/sys/pk1/dev1/thing/service/property/set", "{\"id\":\"s\"}");
    CHECK(d.status == Status::Ok && d.channel == Channel::AttrUpdate && d.json == "{}");

    // Desired replies.
    d = decode("/sys/pk1/dev1/thing/property/desired/get_reply",
               " {\"id\":\"d1\",\"code\":200,\"data\":{\"k\":1}} ");
    CHECK(d.status == Status::Ok);
    CHECK(d.channel == Channel::AttrResponse);
    CHECK(d.json == "{\"id\":\"d1\",\"desired\":{\"k\":1}}");
    d = decode("/sys/pk1/dev1/thing/property/desired/get_reply",
               "{\"id\":\"d1\",\"data\":null}");
    CHECK(d.status == Status::Ok && d.json == "{\"id\":\"d1\"}");
    d = decode("/sys/pk1/dev1/thing/property/desired/get_reply", "{\"id\":7}");
    CHECK(d.status == Status::Ok && d.json == "{\"id\":\"7\"}");
    d = decode("/sys/pk1/dev1/thing/property/desired/get_reply", "{}");
    CHECK(d.status == Status::ParseError);
    d = decode("/sys/pk1/dev1/thing/property/desired/get_reply", "{\"id\":\"\"}");
    CHECK(d.status == Status::ParseError);
    d = decode("/sys/pk1/dev1/thing/property/desired/get_reply", "[]");
    CHECK(d.status == Status::ParseError);
    d = decode("/sys/pk1/dev1/thing/property/desired/delete_reply",
               "{\"id\":\"d2\",\"data\":{\"ignored\":1}}");
    CHECK(d.status == Status::Ok && d.channel == Channel::AttrResponse &&
          d.json == "{\"id\":\"d2\"}");
    d = decode("/sys/pk1/dev1/thing/property/desired/delete_reply", "{\"code\":1}");
    CHECK(d.status == Status::ParseError);

    // NTP response.
    d = decode("/ext/ntp/pk1/dev1/response", " { \"deviceSendTime\":\"1\" } ");
    CHECK(d.status == Status::Ok);
    CHECK(d.channel == Channel::NtpResponse);
    CHECK(d.json == "{ \"deviceSendTime\":\"1\" }");
    d = decode("/ext/ntp/pk1/dev1/response", "[]");
    CHECK(d.status == Status::ParseError);
    {
        char tiny[4];
        size_t len = 0;
        Channel ch{};
        CHECK(al::decode_downlink("/ext/ntp/pk1/dev1/response",
                                  "{\"deviceSendTime\":\"1\"}", ch,
                                  std::span<char>(tiny, sizeof(tiny)), len) ==
              Status::NoMem);
    }

    // OTA upgrade codes.
    d = decode("/ota/device/upgrade/pk1/dev1",
               "{\"code\":\"1000\",\"data\":{\"version\":\"2\"}}");
    CHECK(d.status == Status::Ok);
    CHECK(d.channel == Channel::OtaUpdate);
    CHECK(d.json == "{\"version\":\"2\"}");
    d = decode("/ota/device/upgrade/pk1/dev1", "{\"code\":1000}");
    CHECK(d.status == Status::Ok && d.channel == Channel::OtaUpdate &&
          d.json == "{}");
    d = decode("/ota/device/upgrade/pk1/dev1", "{\"code\":\"-1\",\"data\":null}");
    CHECK(d.status == Status::Ok && d.channel == Channel::OtaCancel &&
          d.json == "{}");
    d = decode("/ota/device/upgrade/pk1/dev1", "{\"code\":\"2000\"}");
    CHECK(d.status == Status::NotFound);
    d = decode("/ota/device/upgrade/pk1/dev1", "{}");
    CHECK(d.status == Status::ParseError);
    d = decode("/ota/device/upgrade/pk1/dev1", "[]");
    CHECK(d.status == Status::ParseError);
    {
        char tiny[4];
        size_t len = 0;
        Channel ch{};
        CHECK(al::decode_downlink("/ota/device/upgrade/pk1/dev1",
                                  "{\"code\":\"1000\",\"data\":{\"v\":1}}", ch,
                                  std::span<char>(tiny, sizeof(tiny)), len) ==
              Status::NoMem);
    }
}

uint32_t ali_int_now(void*) noexcept { return test::g_fake_now; }

int64_t ali_int_epoch() noexcept
{
    return 1700000000000LL + static_cast<int64_t>(test::g_fake_now);
}

bool ali_int_net_up() noexcept { return true; }

struct AliIntObs {
    int online = 0;
    int offline = 0;
    int attr_updates = 0;
    int attr_responses = 0;
    int ntp_responses = 0;
    int rpc_calls = 0;
    std::string last_attr;
    std::string last_attr_id;
    std::string last_params;
    iot::NtpResult last_ntp{};
};

AliIntObs* g_ali_int = nullptr;

void ali_int_online()
{
    if (g_ali_int != nullptr) {
        ++g_ali_int->online;
    }
}

void ali_int_offline()
{
    if (g_ali_int != nullptr) {
        ++g_ali_int->offline;
    }
}

void ali_int_attr_update(std::string_view json)
{
    if (g_ali_int != nullptr) {
        ++g_ali_int->attr_updates;
        g_ali_int->last_attr.assign(json);
    }
}

void ali_int_attr_response(std::string_view id, std::string_view json)
{
    if (g_ali_int != nullptr) {
        ++g_ali_int->attr_responses;
        g_ali_int->last_attr_id.assign(id);
        g_ali_int->last_attr.assign(json);
    }
}

void ali_int_ntp(const iot::NtpResult& result)
{
    if (g_ali_int != nullptr) {
        ++g_ali_int->ntp_responses;
        g_ali_int->last_ntp = result;
    }
}

int ali_int_rpc_echo(std::string_view params, JsonWriter& w)
{
    if (g_ali_int != nullptr) {
        ++g_ali_int->rpc_calls;
        g_ali_int->last_params.assign(params);
    }
    w.raw("{\"echo\":1}");
    return 0;
}

struct AliFakeStorage final : hal::Storage {
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override { return Status::Ok; }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

void ali_int_advance(Loop& loop, uint32_t now)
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

    al::Config cfg;
    cfg.host = "broker.alink";
    cfg.port = 1883;
    cfg.product = "pk1";
    cfg.device = "dev1";
    cfg.secret = "secret1";
    cfg.keep_alive_s = 30;
    al::AlinkOptions aopts{};
    aopts.clock = &test::fake_now;
    aopts.reconnect_min_ms = 1000;
    aopts.reconnect_max_ms = 4000;
    al::AlinkTransport transport(client, cfg, aopts);

    iot::DeviceConfig dcfg{};
    dcfg.host = "broker.alink";
    dcfg.port = 1883;
    dcfg.product_id = "pk1";
    dcfg.device_id = "dev1";
    dcfg.access_token = "secret1";
    AliFakeStorage storage;
    iot::Session session(transport, dcfg, storage);

    AliIntObs obs;
    g_ali_int = &obs;
    session.on_online = fn<&ali_int_online>();
    session.on_offline = fn<&ali_int_offline>();
    session.on_attribute_update = fn<&ali_int_attr_update>();
    session.on_attribute_response = fn<&ali_int_attr_response>();
    session.on_ntp_response = fn<&ali_int_ntp>();
    CHECK(session.register_rpc("echo", fn<&ali_int_rpc_echo>()) == Status::Ok);

    Loop::Hooks hooks{};
    hooks.now_ms = &ali_int_now;
    Loop loop(hooks);
    app::IotServiceOptions opts{};
    opts.poll_interval_ms = 10;
    opts.retry_min_ms = 1000;
    opts.retry_max_ms = 4000;
    opts.ntp_enabled = true;
    opts.ntp_resync_ms = 0;
    opts.logs_enabled = true;
    opts.metrics_interval_ms = 50;
    opts.clock = &test::fake_now;
    opts.epoch_clock = &ali_int_epoch;
    opts.net_up = &ali_int_net_up;
    app::IotService svc(session, loop, opts);
    CHECK(svc.init());

    test::feed_connack(s, 0);
    test::feed_suback(s, 1, 5);
    test::feed_puback(s, 2);
    CHECK(svc.start());
    CHECK(svc.online());
    CHECK(session.online());
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(svc.stats().logs_sent, 1);
    CHECK_EQ_INT(obs.online, 1);
    CHECK(s.opened_host == "broker.alink");
    CHECK_EQ_INT(s.opened_port, 1883);
    CHECK_EQ_INT(test::count_tx_type(s, 8), 1);
    CHECK(test::tx_contains(s, "dev1&pk1"));
    CHECK(test::tx_contains(s, "/sys/pk1/dev1/thing/service/#"));
    CHECK(test::tx_contains(s, "/sys/pk1/dev1/thing/property/desired/get_reply"));
    CHECK(test::tx_contains(s, "/ext/ntp/pk1/dev1/response"));
    CHECK(test::tx_contains(s, "/ota/device/upgrade/pk1/dev1"));

    auto pubs = test::parse_tx_publishes(s);
    const test::TxPublish* log_pub =
        test::find_last_tx_publish(pubs, "/sys/pk1/dev1/thing/log/post");
    CHECK(log_pub != nullptr);
    const std::string_view lbody = test::tx_payload_or_empty(log_pub);
    CHECK(lbody.find("\"utcTime\":1700000000000") != std::string_view::npos);
    CHECK(lbody.find("\"logLevel\":\"INFO\"") != std::string_view::npos);
    CHECK(lbody.find("\"module\":\"iot\"") != std::string_view::npos);
    CHECK(lbody.find("\"logContent\":\"online\"") != std::string_view::npos);
    const test::TxPublish* ntp_pub =
        test::find_last_tx_publish(pubs, "/ext/ntp/pk1/dev1/request");
    CHECK(ntp_pub != nullptr);
    CHECK(test::tx_payload_or_empty(ntp_pub).find("\"deviceSendTime\":\"1700000000000\"") !=
          std::string_view::npos);
    CHECK_EQ_INT(ntp_pub != nullptr ? ntp_pub->qos : 0, 1);

    test::feed_publish(
        s, "/ext/ntp/pk1/dev1/response",
        "{\"id\":\"1\",\"deviceSendTime\":\"1700000000000\","
        "\"serverRecvTime\":\"1700000005000\",\"serverSendTime\":\"1700000005000\"}");
    ali_int_advance(loop, 10);
    CHECK(svc.ntp_synced());
    CHECK_EQ_INT(svc.ntp_offset_ms(), 4995);
    CHECK_EQ_INT(svc.stats().ntp_syncs, 1);
    CHECK_EQ_INT(obs.ntp_responses, 1);
    CHECK_EQ_INT(obs.last_ntp.device_send_ms, 1700000000000LL);

    s.clear_tx();
    test::feed_puback(s, 3);
    CHECK(session.telemetry("{\"temp\":22}") == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* tpub =
        test::find_last_tx_publish(pubs, "/sys/pk1/dev1/thing/event/property/post");
    CHECK(tpub != nullptr);
    const std::string_view tbody = test::tx_payload_or_empty(tpub);
    // One request id went to the connect-time desired-attribute read.
    CHECK(tbody.find("\"id\":\"4\"") != std::string_view::npos);
    CHECK(tbody.find("\"method\":\"thing.event.property.post\"") !=
          std::string_view::npos);
    CHECK(tbody.find("\"params\":{\"temp\":22}") != std::string_view::npos);
    CHECK_EQ_INT(tpub != nullptr ? tpub->qos : 0, 1);

    s.clear_tx();
    CHECK(session.attribute_report("{\"fw\":\"1\"}", iot::QoS::AtMostOnce) == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* apub =
        test::find_last_tx_publish(pubs, "/sys/pk1/dev1/thing/event/property/post");
    CHECK(apub != nullptr);
    CHECK(test::tx_payload_or_empty(apub).find("\"fw\":\"1\"") !=
          std::string_view::npos);
    CHECK_EQ_INT(apub != nullptr ? apub->qos : 0, 0);

    test::feed_publish(
        s, "/sys/pk1/dev1/thing/service/property/set",
        "{\"id\":\"s1\",\"method\":\"thing.service.property.set\","
        "\"params\":{\"led\":true}}");
    ali_int_advance(loop, 20);
    CHECK_EQ_INT(obs.attr_updates, 1);
    CHECK(obs.last_attr == "{\"led\":true}");

    s.clear_tx();
    test::feed_publish(
        s, "/sys/pk1/dev1/thing/service/echo",
        "{\"id\":\"r1\",\"method\":\"thing.service.echo\","
        "\"params\":{\"a\":1}}");
    ali_int_advance(loop, 30);
    CHECK_EQ_INT(obs.rpc_calls, 1);
    CHECK(obs.last_params == "{\"a\":1}");
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* rpub =
        test::find_last_tx_publish(pubs, "/sys/pk1/dev1/thing/service/echo/_reply");
    CHECK(rpub != nullptr);
    const std::string_view rbody = test::tx_payload_or_empty(rpub);
    CHECK(rbody.find("\"id\":\"r1\"") != std::string_view::npos);
    CHECK(rbody.find("\"code\":200") != std::string_view::npos);
    CHECK(rbody.find("\"message\":\"ok\"") != std::string_view::npos);
    CHECK(rbody.find("\"data\":{\"echo\":1}") != std::string_view::npos);

    s.clear_tx();
    test::feed_puback(s, 5);
    CHECK(session.request_attributes(true, true) == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* areq =
        test::find_last_tx_publish(pubs, "/sys/pk1/dev1/thing/property/desired/get");
    CHECK(areq != nullptr);
    const std::string_view abody = test::tx_payload_or_empty(areq);
    // Id 2 went to the connect-time desired-attribute read.
    CHECK(abody.find("\"id\":\"3\"") != std::string_view::npos);
    CHECK(abody.find("\"method\":\"thing.property.desired.get\"") !=
          std::string_view::npos);
    CHECK(abody.find("\"params\":[\"*\"]") != std::string_view::npos);
    test::feed_publish(
        s, "/sys/pk1/dev1/thing/property/desired/get_reply",
        "{\"id\":\"2\",\"code\":200,\"data\":{\"k\":1}}");
    ali_int_advance(loop, 50);
    CHECK_EQ_INT(obs.attr_responses, 1);
    CHECK(obs.last_attr_id == "2");
    CHECK(obs.last_attr == "{\"id\":\"2\",\"desired\":{\"k\":1}}");
    CHECK_EQ_INT(svc.stats().metrics_sent, 1);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* metric_pub =
        test::find_last_tx_publish(pubs, "/sys/pk1/dev1/thing/event/property/post");
    CHECK(metric_pub != nullptr);
    const std::string_view mbody = test::tx_payload_or_empty(metric_pub);
    CHECK(mbody.find("\"uptimeMs\":50") != std::string_view::npos);
    CHECK(mbody.find("\"connects\":1") != std::string_view::npos);
    CHECK(mbody.find("\"ntpSynced\":true") != std::string_view::npos);
    CHECK(mbody.find("\"ntpOffsetMs\":4995") != std::string_view::npos);

    s.read_error = Status::Closed;
    ali_int_advance(loop, 60);
    CHECK(!svc.online());
    CHECK_EQ_INT(svc.stats().disconnects, 1);
    CHECK_EQ_INT(obs.offline, 1);

    s.read_error = Status::Ok;
    test::feed_connack(s, 0);
    test::feed_suback(s, 6, 5);
    test::feed_puback(s, 7);
    ali_int_advance(loop, 1060);
    CHECK(svc.online());
    CHECK_EQ_INT(svc.stats().connects, 2);
    CHECK_EQ_INT(svc.stats().reconnects, 1);
    CHECK_EQ_INT(svc.stats().logs_sent, 2);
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
    g_ali_int = nullptr;
}

void test_transport()
{
    using namespace al;
    using iot::Channel;
    using iot::QoS;

    const std::string p64(64, 'p');
    const std::string d64(64, 'd');
    const std::string c256(256, 'c');

    // Prepare errors happen before opening the stream.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        Config bad;
        bad.host = "h";
        bad.port = 1883;
        bad.product = "pk1";
        bad.device = "dev1";
        bad.secret = "secret1";

        {
            Config cfg = bad;
            cfg.port = 0;
            AlinkTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
            CHECK(!t.connected());
        }
        {
            Config cfg = bad;
            cfg.product = "";
            AlinkTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.device = "";
            AlinkTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.secret = "";
            AlinkTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.product = p64;
            AlinkTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.device = d64;
            AlinkTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        {
            Config cfg = bad;
            cfg.client_id = c256;
            AlinkTransport t(c, cfg);
            CHECK(t.start() == Status::InvalidArg);
        }
        CHECK_EQ_INT(s.open_count, 0);
    }

    // Main transport flow.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "broker.alink";
        cfg.port = 1883;
        cfg.product = "pk1";
        cfg.device = "dev1";
        cfg.secret = "secret1";
        cfg.keep_alive_s = 30;
        AlinkTransport t(c, cfg);
        AlinkObs obs;
        g_alink = &obs;
        t.on_connected = cogitor::fn<&alink_connected>();
        t.on_disconnected = cogitor::fn<&alink_disconnected>();
        t.on_message = cogitor::fn<&alink_message>();
        CHECK(std::string_view(t.name()) == "alink");
        CHECK(!t.connected());
        CHECK(t.send(Channel::Telemetry, "{\"a\":1}") == Status::Closed);

        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 5);
        CHECK(t.start() == Status::Ok);
        CHECK(t.connected());
        CHECK(t.start() == Status::Ok);
        CHECK_EQ_INT(obs.connected, 1);
        CHECK_EQ_INT(s.open_count, 1);
        CHECK(s.opened_host == "broker.alink");
        CHECK_EQ_INT(s.opened_port, 1883);
        CHECK_EQ_INT(test::count_tx_type(s, 8), 1);
        CHECK(test::tx_contains(s, "dev1&pk1"));
        CHECK(test::tx_contains(
            s, "0CEDFEAFB214592BCF68907FDC9B998158CB78C421CF5E2363DD457149D44233"));
        CHECK(test::tx_contains(
            s, "dev1&pk1|timestamp=2524608000000,ext=3,_ss=2,_v=1.0.0,"
               "_m=ESP32-S3,securemode=3,signmethod=hmacsha256,lan=cpp|"));
        CHECK(test::tx_contains(s, "/sys/pk1/dev1/thing/service/#"));
        CHECK(test::tx_contains(
            s, "/sys/pk1/dev1/thing/property/desired/get_reply"));
        CHECK(test::tx_contains(
            s, "/sys/pk1/dev1/thing/property/desired/delete_reply"));
        CHECK(test::tx_contains(s, "/ext/ntp/pk1/dev1/response"));
        CHECK(test::tx_contains(s, "/ota/device/upgrade/pk1/dev1"));

        s.clear_tx();
        test::feed_puback(s, 2);
        CHECK(t.send(Channel::Telemetry, "{\"temp\":25}", QoS::AtLeastOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "/sys/pk1/dev1/thing/event/property/post"));
        CHECK(test::tx_contains(
            s, "{\"id\":\"1\",\"version\":\"1.0\","
               "\"method\":\"thing.event.property.post\","
               "\"params\":{\"temp\":25}}"));
        CHECK_EQ_INT(test::count_tx_type(s, 3), 1);

        CHECK(t.send(Channel::AttrUpdate, "{}", QoS::AtMostOnce) ==
              Status::InvalidArg);
        CHECK(t.send(Channel::Telemetry, "") == Status::InvalidArg);
        CHECK(t.send(Channel::Telemetry, "{bad") == Status::ParseError);

        // Incoming RPC request is converted and its method remembered.
        test::feed_publish(
            s, "/sys/pk1/dev1/thing/service/echo",
            "{\"id\":\"r1\",\"method\":\"thing.service.echo\","
            "\"params\":{\"a\":1}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 1);
        CHECK(obs.last_ch == Channel::RpcRequest);
        CHECK(obs.last_json ==
              "{\"id\":\"r1\",\"method\":\"echo\",\"params\":{\"a\":1}}");

        s.clear_tx();
        CHECK(t.send(Channel::RpcResponse,
                     "{\"id\":\"r1\",\"code\":0,\"message\":\"ok\",\"data\":1}",
                     QoS::AtMostOnce) == Status::Ok);
        CHECK(test::tx_contains(s, "/sys/pk1/dev1/thing/service/echo/_reply"));
        CHECK(test::tx_contains(
            s, "{\"id\":\"r1\",\"code\":200,\"message\":\"ok\",\"data\":1}"));
        // The pending entry is forgotten; a repeated id falls back.
        s.clear_tx();
        CHECK(t.send(Channel::RpcResponse,
                     "{\"id\":\"r1\",\"code\":0,\"message\":\"ok\",\"data\":1}",
                     QoS::AtMostOnce) == Status::Ok);
        CHECK(test::tx_contains(
            s, "/sys/pk1/dev1/thing/service/property/set_reply"));

        test::feed_publish(
            s, "/sys/pk1/dev1/thing/service/property/set",
            "{\"id\":\"s1\",\"method\":\"thing.service.property.set\","
            "\"params\":{\"a\":\"1\",\"b\":\"true\",\"c\":\"null\","
            "\"d\":\"{\\\"x\\\":1}\",\"e\":\"[1,2]\",\"f\":\"text\","
            "\"g\":\" 1 \",\"h\":\"1.5\"}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 2);
        CHECK(obs.last_ch == Channel::AttrUpdate);
        CHECK(obs.last_json ==
              "{\"a\":1,\"b\":true,\"c\":null,\"d\":{\"x\":1},\"e\":[1,2],"
              "\"f\":\"text\",\"g\":\" 1 \",\"h\":1.5}");

        test::feed_publish(s,
                           "/sys/pk1/dev1/thing/property/desired/get_reply",
                           "{\"id\":\"d1\",\"code\":200,\"data\":{\"k\":1}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 3);
        CHECK(obs.last_ch == Channel::AttrResponse);
        CHECK(obs.last_json == "{\"id\":\"d1\",\"desired\":{\"k\":1}}");

        test::feed_publish(s,
                           "/sys/pk1/dev1/thing/property/desired/delete_reply",
                           "{\"id\":\"d2\",\"data\":{\"ignored\":1}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 4);
        CHECK(obs.last_ch == Channel::AttrResponse);
        CHECK(obs.last_json == "{\"id\":\"d2\"}");

        test::feed_publish(s, "/ext/ntp/pk1/dev1/response",
                           " { \"deviceSendTime\":\"1\" } ");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 5);
        CHECK(obs.last_ch == Channel::NtpResponse);
        CHECK(obs.last_json == "{ \"deviceSendTime\":\"1\" }");

        test::feed_publish(s, "/ota/device/upgrade/pk1/dev1",
                           "{\"code\":\"1000\",\"data\":{\"version\":\"2\"}}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 6);
        CHECK(obs.last_ch == Channel::OtaUpdate);
        CHECK(obs.last_json == "{\"version\":\"2\"}");

        test::feed_publish(s, "/ota/device/upgrade/pk1/dev1", "{\"code\":\"-1\"}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 7);
        CHECK(obs.last_ch == Channel::OtaCancel);
        CHECK(obs.last_json == "{}");

        // Dropped downlinks.
        test::feed_publish(s, "/sys/pk2/dev1/thing/service/echo",
                           "{\"id\":\"r2\",\"params\":{}}");
        test::feed_publish(s, "/sys/pk1/dev1/thing/service/echo", "{}");
        test::feed_publish(s, "unknown/topic", "{}");
        test::feed_publish(s, "/ota/device/upgrade/pk1/dev1", "{\"code\":\"2000\"}");
        test::feed_publish(s, "/ext/ntp/pk1/dev1/response", "[]");
        test::feed_publish(s, "/sys/pk1/dev1/thing/service/property/set",
                           "{\"params\":1}");
        t.poll(0);
        CHECK_EQ_INT(obs.messages, 7);

        // Stop disconnects once.
        t.stop();
        CHECK(!t.connected());
        CHECK_EQ_INT(obs.disconnected, 1);
        CHECK(t.send(Channel::Telemetry, "{\"a\":1}") == Status::Closed);
        t.stop();
        CHECK_EQ_INT(obs.disconnected, 1);
        g_alink = nullptr;
    }

    // Derived host, custom timestamp and default clock fallback.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.port = 1883;
        cfg.product = "pk1";
        cfg.device = "dev1";
        cfg.secret = "secret1";
        cfg.region = "cn-test";
        cfg.timestamp = "123";
        AlinkTransport t(c, cfg);
        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 5);
        CHECK(t.start() == Status::Ok);
        CHECK(s.opened_host == "pk1.iot-as-mqtt.cn-test.aliyuncs.com");
        CHECK(test::tx_contains(s, "timestamp=123"));
        FixedString<64> expected;
        CHECK(al::build_sign("secret1", "pk1", "dev1", "123", expected) ==
              Status::Ok);
        CHECK(test::tx_contains(s, expected.view()));
        t.stop();
    }

    // Explicit client_id and port override.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "custom.host";
        cfg.port = 8883;
        cfg.product = "pk1";
        cfg.device = "dev1";
        cfg.secret = "secret1";
        cfg.client_id = "my-client";
        AlinkTransport t(c, cfg);
        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 5);
        CHECK(t.start() == Status::Ok);
        CHECK(s.opened_host == "custom.host");
        CHECK_EQ_INT(s.opened_port, 8883);
        CHECK(test::tx_contains(s, "my-client"));
        CHECK(!test::tx_contains(s, "lan=cpp|"));
        t.stop();
    }

    // Connect timeout.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        Config cfg;
        cfg.host = "h";
        cfg.port = 1883;
        cfg.product = "pk1";
        cfg.device = "dev1";
        cfg.secret = "secret1";
        AlinkTransport t(c, cfg);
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
        cfg.host = "broker.alink";
        cfg.port = 1883;
        cfg.product = "pk1";
        cfg.device = "dev1";
        cfg.secret = "secret1";
        AlinkOptions opts;
        opts.clock = &test::fake_now;
        opts.reconnect_min_ms = 1000;
        opts.reconnect_max_ms = 4000;
        AlinkTransport t(c, cfg, opts);
        AlinkObs obs;
        g_alink = &obs;
        t.on_connected = cogitor::fn<&alink_connected>();
        t.on_disconnected = cogitor::fn<&alink_disconnected>();
        t.on_message = cogitor::fn<&alink_message>();

        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 5);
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
        test::feed_suback(s, 2, 5);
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
        test::feed_suback(s, 3, 5);
        t.poll(0);
        CHECK(t.connected());
        CHECK_EQ_INT(obs.connected, 3);
        CHECK_EQ_INT(s.open_count, 3);
        g_alink = nullptr;
    }
}

} // namespace

void alicloud()
{
    test_credentials();
    test_topics_and_signatures();
    test_encode();
    test_decode();
    test_iot_integration();
    test_transport();
}

} // namespace tests
