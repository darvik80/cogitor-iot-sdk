#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/iot/mqtt_transport.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/proto/mqtt/client.hpp"
#include "fake_stream.hpp"
#include "harness.hpp"

namespace tests {

namespace {

using namespace cogitor;

struct PubObs {
    int count = 0;
    std::string topic;
    std::string payload;
    bool retain = false;
    mqtt::QoS qos = mqtt::QoS::AtMostOnce;
    bool reentrant = false;
    mqtt::Client* client = nullptr;
    mqtt::Status pub_status = mqtt::Status::Ok;
    mqtt::Status sub_status = mqtt::Status::Ok;
    mqtt::Status unsub_status = mqtt::Status::Ok;
    mqtt::Status poll_status = mqtt::Status::Ok;
    mqtt::Status disc_status = mqtt::Status::Ok;
};

PubObs* g_pub = nullptr;

void pub_cb(const mqtt::PublishView& msg)
{
    if (g_pub == nullptr) {
        return;
    }
    ++g_pub->count;
    g_pub->topic.assign(msg.topic);
    g_pub->payload.assign(reinterpret_cast<const char*>(msg.payload.data()), msg.payload.size());
    g_pub->retain = msg.retain;
    g_pub->qos = msg.qos;
    if (g_pub->reentrant && g_pub->client != nullptr) {
        mqtt::Publish p{};
        p.topic = "re/t";
        const uint8_t bytes[] = {'x'};
        p.payload = std::span<const uint8_t>(bytes, 1);
        p.qos = mqtt::QoS::AtLeastOnce;
        g_pub->pub_status = g_pub->client->publish(p);
        mqtt::Subscription sub{};
        sub.filter = "re/#";
        g_pub->sub_status = g_pub->client->subscribe(
            std::span<const mqtt::Subscription>(&sub, 1));
        const std::string_view filter = "re/#";
        g_pub->unsub_status = g_pub->client->unsubscribe(
            std::span<const std::string_view>(&filter, 1));
        g_pub->poll_status = g_pub->client->poll(0);
        g_pub->disc_status = g_pub->client->disconnect();
    }
}

struct TransportObs {
    int connected = 0;
    int disconnected = 0;
    int msg_count = 0;
    iot::Channel last_ch = iot::Channel::Telemetry;
    std::string last_msg;
};

TransportObs* g_tobs = nullptr;

void transport_connected()
{
    if (g_tobs != nullptr) {
        ++g_tobs->connected;
    }
}

void transport_disconnected()
{
    if (g_tobs != nullptr) {
        ++g_tobs->disconnected;
    }
}

void transport_message(iot::Channel ch, std::string_view json)
{
    if (g_tobs != nullptr) {
        ++g_tobs->msg_count;
        g_tobs->last_ch = ch;
        g_tobs->last_msg.assign(json);
    }
}

mqtt::ConnectConfig basic_cfg()
{
    mqtt::ConnectConfig cc{};
    cc.client_id = "cid";
    cc.username = "user";
    cc.password = "pass";
    cc.keep_alive_s = 30;
    cc.clean_start = true;
    return cc;
}

void test_client_basics()
{
    test::FakeStream s;
    mqtt::Client c(s);
    c.set_clock(&test::fake_now);
    test::g_fake_now = 0;

    const mqtt::ConnectConfig cc = basic_cfg();
    CHECK(c.publish(mqtt::Publish{"t/1", {}, mqtt::QoS::AtMostOnce, false}) ==
          mqtt::Status::ConnectionLost);
    const mqtt::Subscription sub{"a/#", mqtt::QoS::AtLeastOnce};
    CHECK(c.subscribe(std::span<const mqtt::Subscription>(&sub, 1)) ==
          mqtt::Status::ConnectionLost);
    const std::string_view filter = "a/#";
    CHECK(c.unsubscribe(std::span<const std::string_view>(&filter, 1)) ==
          mqtt::Status::ConnectionLost);
    CHECK(c.poll(0) == mqtt::Status::ConnectionLost);
    CHECK(c.disconnect() == mqtt::Status::Ok);
    CHECK(!c.connected());

    // Stream open failure paths.
    s.open_status = Status::IoError;
    CHECK(c.connect("broker.test", 1883, cc, 100) == mqtt::Status::IoError);
    CHECK_EQ_INT(s.open_count, 1);
    s.open_status = Status::Timeout;
    CHECK(c.connect("broker.test", 1883, cc, 100) == mqtt::Status::Timeout);
    s.open_status = Status::InvalidArg;
    CHECK(c.connect("broker.test", 1883, cc, 100) == mqtt::Status::InvalidArg);
    s.open_status = Status::Ok;
    CHECK(c.connect("", 1883, cc, 100) == mqtt::Status::InvalidArg);

    // Host connect opens the stream, sends CONNECT and waits for CONNACK.
    test::feed_connack(s, 0);
    CHECK(c.connect("broker.test", 1883, cc, 100) == mqtt::Status::Ok);
    CHECK(c.connected());
    CHECK(s.opened_host == "broker.test");
    CHECK_EQ_INT(s.opened_port, 1883);
    CHECK(s.tx.size() > 10u);
    CHECK_EQ_INT(s.tx[0], 0x10);
    CHECK(std::string_view(reinterpret_cast<const char*>(s.tx.data()), s.tx.size())
              .find("MQTT") != std::string_view::npos);
    CHECK(test::tx_contains(s, "cid"));
    CHECK(test::tx_contains(s, "user"));
    CHECK(test::tx_contains(s, "pass"));

    // Connecting while connected is Busy.
    CHECK(c.connect(cc, 100) == mqtt::Status::Busy);

    // Invalid publish arguments.
    mqtt::Publish bad{};
    bad.topic = "";
    bad.qos = mqtt::QoS::AtMostOnce;
    CHECK(c.publish(bad) == mqtt::Status::InvalidArg);
    bad.topic = "bad/+";
    CHECK(c.publish(bad) == mqtt::Status::InvalidArg);
    bad.topic = "bad/#";
    CHECK(c.publish(bad) == mqtt::Status::InvalidArg);
    bad.topic = "ok/t";
    bad.qos = static_cast<mqtt::QoS>(2);
    CHECK(c.publish(bad) == mqtt::Status::InvalidArg);

    // QoS 0 publish: no waiting, retain flag.
    s.clear_tx();
    const uint8_t hello[] = {'h', 'e', 'l', 'l', 'o'};
    mqtt::Publish q0{};
    q0.topic = "up/t";
    q0.payload = std::span<const uint8_t>(hello, sizeof(hello));
    q0.qos = mqtt::QoS::AtMostOnce;
    q0.retain = true;
    CHECK(c.publish(q0) == mqtt::Status::Ok);
    CHECK(!s.tx.empty());
    CHECK_EQ_INT(s.tx[0] & 0xF0u, 0x30u);
    CHECK_EQ_INT(s.tx[0] & 0x0Fu, 0x01u);
    CHECK(test::tx_contains(s, "up/t"));
    CHECK(test::tx_contains(s, "hello"));

    // QoS 1 publish with PUBACK.
    test::feed_puback(s, 1);
    q0.qos = mqtt::QoS::AtLeastOnce;
    q0.retain = false;
    CHECK(c.publish(q0) == mqtt::Status::Ok);
    CHECK_EQ_INT(test::count_tx_type(s, 3), 2);
    // Rejected PUBACK.
    test::feed_puback(s, 2, true);
    CHECK(c.publish(q0) == mqtt::Status::Rejected);
    // Missing PUBACK times out without losing the connection immediately.
    c.set_ack_timeout(1);
    CHECK(c.publish(q0) == mqtt::Status::Timeout);
    CHECK(c.connected());
    c.set_ack_timeout(5000);

    // QoS 0 inbound publish -> callback.
    PubObs obs;
    g_pub = &obs;
    c.on_publish(&pub_cb);
    test::feed_publish(s, "down/t", "hi", 0, 0, true);
    CHECK(c.poll(0) == mqtt::Status::Ok);
    CHECK_EQ_INT(obs.count, 1);
    CHECK(obs.topic == "down/t");
    CHECK(obs.payload == "hi");
    CHECK(obs.retain);
    CHECK(obs.qos == mqtt::QoS::AtMostOnce);

    // Partial frame reassembly across polls.
    obs = PubObs{};
    s.feed({0x30u, 0x0Cu, 0x00u});
    CHECK(c.poll(0) == mqtt::Status::Ok);
    CHECK_EQ_INT(obs.count, 0);
    s.feed({0x06u, 'd', 'o', 'w', 'n', '/', 'p', 0x00u, 'a', 'b', 'c'});
    CHECK(c.poll(0) == mqtt::Status::Ok);
    CHECK_EQ_INT(obs.count, 1);
    CHECK(obs.topic == "down/p");
    CHECK(obs.payload == "abc");

    // QoS 1 inbound publish sends PUBACK and fires callback.
    obs = PubObs{};
    s.clear_tx();
    test::feed_publish(s, "down/q", "yo", 1, 77);
    CHECK(c.poll(0) == mqtt::Status::Ok);
    CHECK_EQ_INT(obs.count, 1);
    CHECK(obs.qos == mqtt::QoS::AtLeastOnce);
    CHECK(test::tx_contains(s, std::string_view("\x40\x02\x00\x4D", 4)));

    // Reentrant calls inside the callback are guarded.
    obs = PubObs{};
    obs.reentrant = true;
    obs.client = &c;
    g_pub = &obs;
    s.clear_tx();
    test::feed_publish(s, "down/re", "x", 0);
    CHECK(c.poll(0) == mqtt::Status::Ok);
    CHECK_EQ_INT(obs.count, 1);
    CHECK(obs.pub_status == mqtt::Status::Ok);
    CHECK(obs.sub_status == mqtt::Status::Busy);
    CHECK(obs.unsub_status == mqtt::Status::Busy);
    CHECK(obs.poll_status == mqtt::Status::Busy);
    CHECK(obs.disc_status == mqtt::Status::Busy);
    CHECK(c.connected());
    CHECK_EQ_INT(test::count_tx_type(s, 3), 1);

    // Disconnect sends DISCONNECT and closes.
    s.clear_tx();
    CHECK(c.disconnect() == mqtt::Status::Ok);
    CHECK(!c.connected());
    CHECK(test::tx_contains(s, std::string_view("\xE0\x00", 2)));
    CHECK(s.close_count >= 1);
    CHECK(c.disconnect() == mqtt::Status::Ok);
    g_pub = nullptr;
}

void test_client_will_and_reject()
{
    test::FakeStream s;
    mqtt::Client c(s);
    c.set_clock(&test::fake_now);
    mqtt::ConnectConfig cc = basic_cfg();
    cc.will_topic = "w/t";
    cc.will_payload = "bye";
    cc.will_qos = mqtt::QoS::AtLeastOnce;
    cc.will_retain = true;

    test::feed_connack(s, 0);
    CHECK(c.connect("h", 1883, cc, 100) == mqtt::Status::Ok);
    CHECK(s.tx.size() > 10u);
    CHECK_EQ_INT(s.tx[9], 0xEE);

    // Clear will, connect directly on open stream after opening via host.
    test::FakeStream s2;
    mqtt::Client c2(s2);
    c2.set_clock(&test::fake_now);
    mqtt::ConnectConfig no_will = basic_cfg();
    no_will.username = "";
    no_will.password = "";
    no_will.clean_start = false;
    test::feed_connack(s2, 5);
    CHECK(c2.connect("h", 1883, no_will, 100) == mqtt::Status::Rejected);
    CHECK(!c2.connected());
    CHECK(!s2.is_open());
    CHECK_EQ_INT(s2.close_count, 1);

    // Malformed CONNACK.
    test::FakeStream s3;
    mqtt::Client c3(s3);
    c3.set_clock(&test::fake_now);
    s3.feed({0x20u, 0x02u, 0x00u, 0x00u});
    CHECK(c3.connect("h", 1883, no_will, 100) == mqtt::Status::ProtocolError);
    CHECK(!c3.connected());

    // Invalid cfg with will payload but no topic; host path closes the stream.
    test::FakeStream s4;
    mqtt::Client c4(s4);
    mqtt::ConnectConfig bad = basic_cfg();
    bad.will_topic = "";
    bad.will_payload = "x";
    CHECK(c4.connect("h", 1883, bad, 100) == mqtt::Status::InvalidArg);
    CHECK_EQ_INT(s4.open_count, 1);
    CHECK(!s4.is_open());

    // Connect on a non-open stream fails.
    test::FakeStream s5;
    mqtt::Client c5(s5);
    CHECK(c5.connect(no_will, 100) == mqtt::Status::IoError);
    // Missing CONNACK times out.
    s5.is_open_ = true;
    CHECK(c5.connect(no_will, 100) == mqtt::Status::Timeout);
    CHECK(!c5.connected());
}

void test_client_subscribe_unsubscribe()
{
    test::FakeStream s;
    mqtt::Client c(s);
    c.set_clock(&test::fake_now);
    const mqtt::ConnectConfig cc = basic_cfg();
    test::feed_connack(s, 0);
    CHECK(c.connect("h", 1883, cc, 100) == mqtt::Status::Ok);

    // Invalid argument cases.
    CHECK(c.subscribe({}) == mqtt::Status::InvalidArg);
    mqtt::Subscription many[COGITOR_MQTT_MAX_SUBS + 1] = {};
    for (auto& m : many) {
        m.filter = "f/#";
        m.qos = mqtt::QoS::AtMostOnce;
    }
    CHECK(c.subscribe(std::span<const mqtt::Subscription>(many, COGITOR_MQTT_MAX_SUBS + 1)) ==
          mqtt::Status::InvalidArg);
    mqtt::Subscription bad_sub{};
    bad_sub.filter = "";
    CHECK(c.subscribe(std::span<const mqtt::Subscription>(&bad_sub, 1)) ==
          mqtt::Status::InvalidArg);

    mqtt::Subscription subs[2] = {};
    subs[0].filter = "a/#";
    subs[0].qos = mqtt::QoS::AtLeastOnce;
    subs[1].filter = "b/+";
    subs[1].qos = mqtt::QoS::AtMostOnce;
    test::feed_suback(s, 1, 2);
    s.clear_tx();
    CHECK(c.subscribe(std::span<const mqtt::Subscription>(subs, 2)) == mqtt::Status::Ok);
    CHECK_EQ_INT(s.tx[0], 0x82);
    CHECK(test::tx_contains(s, "a/#"));
    CHECK(test::tx_contains(s, "b/+"));

    // Rejected SUBACK.
    test::feed_suback(s, 2, 1, 0x80);
    CHECK(c.subscribe(std::span<const mqtt::Subscription>(subs, 1)) == mqtt::Status::Rejected);

    // Unsubscribe success and invalid arguments.
    CHECK(c.unsubscribe({}) == mqtt::Status::InvalidArg);
    std::string_view many_filters[COGITOR_MQTT_MAX_SUBS + 1] = {};
    for (auto& f : many_filters) {
        f = "f";
    }
    CHECK(c.unsubscribe(std::span<const std::string_view>(many_filters,
                                                         COGITOR_MQTT_MAX_SUBS + 1)) ==
          mqtt::Status::InvalidArg);
    const std::string_view empty_filter = "";
    CHECK(c.unsubscribe(std::span<const std::string_view>(&empty_filter, 1)) ==
          mqtt::Status::InvalidArg);

    const std::string_view filters[2] = {"a/#", "b/+"};
    test::feed_unsuback(s, 3, 2);
    s.clear_tx();
    CHECK(c.unsubscribe(std::span<const std::string_view>(filters, 2)) == mqtt::Status::Ok);
    CHECK_EQ_INT(s.tx[0], 0xA2);
    CHECK(test::tx_contains(s, "a/#"));
    CHECK(test::tx_contains(s, "b/+"));

    // Wrong SUBACK count is a protocol error and drops the link.
    test::feed_suback(s, 4, 2);
    CHECK(c.subscribe(std::span<const mqtt::Subscription>(subs, 1)) ==
          mqtt::Status::ProtocolError);
    CHECK(!c.connected());
    CHECK(!s.is_open());
}

void test_client_keepalive_and_protocol_errors()
{
    // Keepalive PINGREQ and PINGRESP.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        mqtt::ConnectConfig cc = basic_cfg();
        cc.keep_alive_s = 1;
        c.set_ack_timeout(50);
        test::feed_connack(s, 0);
        CHECK(c.connect("h", 1883, cc, 100) == mqtt::Status::Ok);
        s.clear_tx();
        test::g_fake_now = 1000;
        CHECK(c.poll(0) == mqtt::Status::Ok);
        CHECK(test::tx_contains(s, std::string_view("\xC0\x00", 2)));
        test::feed_pingresp(s);
        CHECK(c.poll(0) == mqtt::Status::Ok);
        CHECK(c.connected());
    }
    // Keepalive ping timeout drops the link.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        mqtt::ConnectConfig cc = basic_cfg();
        cc.keep_alive_s = 1;
        c.set_ack_timeout(50);
        test::feed_connack(s, 0);
        CHECK(c.connect("h", 1883, cc, 100) == mqtt::Status::Ok);
        test::g_fake_now = 1000;
        CHECK(c.poll(0) == mqtt::Status::Ok);
        test::g_fake_now = 1051;
        CHECK(c.poll(0) == mqtt::Status::ConnectionLost);
        CHECK(!c.connected());
    }
    // Oversized remaining length is a protocol error.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        const mqtt::ConnectConfig cc = basic_cfg();
        test::feed_connack(s, 0);
        CHECK(c.connect("h", 1883, cc, 100) == mqtt::Status::Ok);
        s.feed({0x30u, 0xFFu, 0xFFu, 0xFFu, 0x7Fu});
        CHECK(c.poll(0) == mqtt::Status::ProtocolError);
        CHECK(!c.connected());
        CHECK(!s.is_open());
    }
    // Wildcard in server topic is a protocol error.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        const mqtt::ConnectConfig cc = basic_cfg();
        test::feed_connack(s, 0);
        CHECK(c.connect("h", 1883, cc, 100) == mqtt::Status::Ok);
        test::feed_publish(s, "bad/+", "x", 0);
        CHECK(c.poll(0) == mqtt::Status::ProtocolError);
        CHECK(!c.connected());
    }
    // Stream read failure reports connection loss.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        const mqtt::ConnectConfig cc = basic_cfg();
        test::feed_connack(s, 0);
        CHECK(c.connect("h", 1883, cc, 100) == mqtt::Status::Ok);
        s.read_error = Status::Closed;
        CHECK(c.poll(0) == mqtt::Status::ConnectionLost);
        CHECK(!c.connected());
    }
}

uint32_t mqtt_int_now(void*) noexcept { return test::g_fake_now; }

int64_t mqtt_int_epoch() noexcept
{
    return 1700000000000LL + static_cast<int64_t>(test::g_fake_now);
}

bool mqtt_int_net_up() noexcept { return true; }

struct MqttIntObs {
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

MqttIntObs* g_mqtt_int = nullptr;

void mqtt_int_online()
{
    if (g_mqtt_int != nullptr) {
        ++g_mqtt_int->online;
    }
}

void mqtt_int_offline()
{
    if (g_mqtt_int != nullptr) {
        ++g_mqtt_int->offline;
    }
}

void mqtt_int_attr_update(std::string_view json)
{
    if (g_mqtt_int != nullptr) {
        ++g_mqtt_int->attr_updates;
        g_mqtt_int->last_attr.assign(json);
    }
}

void mqtt_int_attr_response(std::string_view id, std::string_view json)
{
    if (g_mqtt_int != nullptr) {
        ++g_mqtt_int->attr_responses;
        g_mqtt_int->last_attr_id.assign(id);
        g_mqtt_int->last_attr.assign(json);
    }
}

void mqtt_int_ntp(const iot::NtpResult& result)
{
    if (g_mqtt_int != nullptr) {
        ++g_mqtt_int->ntp_responses;
        g_mqtt_int->last_ntp = result;
    }
}

int mqtt_int_rpc_echo(std::string_view params, JsonWriter& w)
{
    if (g_mqtt_int != nullptr) {
        ++g_mqtt_int->rpc_calls;
        g_mqtt_int->last_params.assign(params);
    }
    w.raw("{\"echo\":1}");
    return 0;
}

struct MqttFakeStorage final : hal::Storage {
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override { return Status::Ok; }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

void mqtt_int_advance(Loop& loop, uint32_t now)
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

    iot::DeviceConfig cfg{};
    cfg.host = "broker.test";
    cfg.port = 1883;
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "tok";
    cfg.style = iot::TopicStyle::Short;
    cfg.keep_alive_s = 30;
    iot::MqttTransportOptions topts{};
    topts.clock = &test::fake_now;
    topts.reconnect_min_ms = 1000;
    topts.reconnect_max_ms = 4000;
    iot::MqttTransport transport(client, cfg, topts);
    MqttFakeStorage storage;
    iot::Session session(transport, cfg, storage);

    MqttIntObs obs;
    g_mqtt_int = &obs;
    session.on_online = fn<&mqtt_int_online>();
    session.on_offline = fn<&mqtt_int_offline>();
    session.on_attribute_update = fn<&mqtt_int_attr_update>();
    session.on_attribute_response = fn<&mqtt_int_attr_response>();
    session.on_ntp_response = fn<&mqtt_int_ntp>();
    CHECK(session.register_rpc("echo", fn<&mqtt_int_rpc_echo>()) == Status::Ok);

    Loop::Hooks hooks{};
    hooks.now_ms = &mqtt_int_now;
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
    opts.epoch_clock = &mqtt_int_epoch;
    opts.net_up = &mqtt_int_net_up;
    app::IotService svc(session, loop, opts);
    CHECK(svc.init());

    // Handshake plus PUBACK for the NTP request sent from on_online.
    test::feed_connack(s, 0);
    test::feed_suback(s, 1, 8);
    test::feed_puback(s, 2);
    CHECK(svc.start());
    CHECK(svc.healthy());
    CHECK(svc.online());
    CHECK(session.online());
    CHECK_EQ_INT(svc.stats().connects, 1);
    CHECK_EQ_INT(svc.stats().logs_sent, 1);
    CHECK_EQ_INT(obs.online, 1);
    CHECK(s.opened_host == "broker.test");
    CHECK_EQ_INT(s.opened_port, 1883);
    CHECK(test::tx_contains(s, "prod.dev"));
    CHECK(test::tx_contains(s, "tok"));

    auto pubs = test::parse_tx_publishes(s);
    const test::TxPublish* log_pub = test::find_last_tx_publish(pubs, "v1/me/l");
    CHECK(log_pub != nullptr);
    CHECK(test::tx_payload_or_empty(log_pub).find("\"level\":\"INFO\"") !=
          std::string_view::npos);
    CHECK(test::tx_payload_or_empty(log_pub).find("\"message\":\"online\"") !=
          std::string_view::npos);
    const test::TxPublish* ntp_pub = test::find_last_tx_publish(pubs, "v1/me/n/req");
    CHECK(ntp_pub != nullptr);
    CHECK(test::tx_payload_or_empty(ntp_pub).find("\"deviceSendTime\":1700000000000") !=
          std::string_view::npos);
    CHECK_EQ_INT(ntp_pub != nullptr ? ntp_pub->qos : 0, 1);

    // NTP response is consumed on the loop tick and adjusts the wall clock.
    test::feed_publish(
        s, "v1/me/n/res",
        "{\"id\":\"2\",\"deviceSendTime\":\"1700000000000\","
        "\"serverRecvTime\":\"1700000005000\",\"serverSendTime\":\"1700000005000\"}");
    mqtt_int_advance(loop, 10);
    CHECK(svc.ntp_synced());
    CHECK_EQ_INT(svc.ntp_offset_ms(), 4995);
    CHECK_EQ_INT(svc.stats().ntp_syncs, 1);
    CHECK_EQ_INT(obs.ntp_responses, 1);
    CHECK_EQ_INT(obs.last_ntp.device_send_ms, 1700000000000LL);

    // Session uplinks reach the wire with the expected topics and QoS.
    s.clear_tx();
    test::feed_puback(s, 3);
    CHECK(session.telemetry("{\"temp\":21}") == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* tpub = test::find_last_tx_publish(pubs, "v1/me/t");
    CHECK(tpub != nullptr);
    CHECK(test::tx_payload_or_empty(tpub) == "{\"temp\":21}");
    CHECK_EQ_INT(tpub != nullptr ? tpub->qos : 0, 1);
    CHECK(tpub != nullptr && !tpub->retain);

    s.clear_tx();
    CHECK(session.attribute_report("{\"fw\":\"1\"}", iot::QoS::AtMostOnce) == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* apub = test::find_last_tx_publish(pubs, "v1/me/a");
    CHECK(apub != nullptr);
    CHECK(test::tx_payload_or_empty(apub) == "{\"fw\":\"1\"}");
    CHECK_EQ_INT(apub != nullptr ? apub->qos : 0, 0);

    // Attribute update downlink reaches Session callbacks.
    test::feed_publish(s, "v1/me/a/upd", "{\"led\":true}");
    mqtt_int_advance(loop, 20);
    CHECK_EQ_INT(obs.attr_updates, 1);
    CHECK(obs.last_attr == "{\"led\":true}");

    // RPC request invokes the registered handler and publishes the response.
    s.clear_tx();
    test::feed_publish(
        s, "v1/me/r/req",
        "{\"id\":\"7\",\"method\":\"echo\",\"params\":{\"v\":2}}");
    mqtt_int_advance(loop, 30);
    CHECK_EQ_INT(obs.rpc_calls, 1);
    CHECK(obs.last_params == "{\"v\":2}");
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* rpub = test::find_last_tx_publish(pubs, "v1/me/r/res");
    CHECK(rpub != nullptr);
    const std::string_view rbody = test::tx_payload_or_empty(rpub);
    CHECK(rbody.find("\"id\":\"7\"") != std::string_view::npos);
    CHECK(rbody.find("\"code\":0") != std::string_view::npos);
    CHECK(rbody.find("\"message\":\"ok\"") != std::string_view::npos);
    CHECK(rbody.find("\"data\":{\"echo\":1}") != std::string_view::npos);

    // Unknown method gets an automatic 404 response.
    s.clear_tx();
    test::feed_publish(
        s, "v1/me/r/req",
        "{\"id\":\"8\",\"method\":\"missing\",\"params\":{}}");
    mqtt_int_advance(loop, 40);
    CHECK_EQ_INT(obs.rpc_calls, 1);
    pubs = test::parse_tx_publishes(s);
    rpub = test::find_last_tx_publish(pubs, "v1/me/r/res");
    CHECK(rpub != nullptr);
    CHECK(test::tx_payload_or_empty(rpub).find("\"code\":404") !=
          std::string_view::npos);
    CHECK(test::tx_payload_or_empty(rpub).find("unknown method") !=
          std::string_view::npos);

    // Attribute request reply and periodic metrics on the same tick.
    s.clear_tx();
    test::feed_puback(s, 6);
    CHECK(session.request_attributes(true, true) == Status::Ok);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* areq = test::find_last_tx_publish(pubs, "v1/me/a/req");
    CHECK(areq != nullptr);
    // Id 2 was spent on the desired-attribute read IotService sends when the session comes up.
    CHECK(test::tx_payload_or_empty(areq).find("\"id\":\"3\"") !=
          std::string_view::npos);
    CHECK(test::tx_payload_or_empty(areq).find("\"reported\":[\"*\"]") !=
          std::string_view::npos);
    CHECK(test::tx_payload_or_empty(areq).find("\"desired\":[\"*\"]") !=
          std::string_view::npos);
    test::feed_publish(
        s, "v1/me/a/res",
        "{\"id\":\"2\",\"reported\":{\"c\":1},\"desired\":{\"s\":2}}");
    mqtt_int_advance(loop, 50);
    CHECK_EQ_INT(obs.attr_responses, 1);
    CHECK(obs.last_attr_id == "2");
    CHECK(obs.last_attr == "{\"id\":\"2\",\"reported\":{\"c\":1},\"desired\":{\"s\":2}}");
    CHECK_EQ_INT(svc.stats().metrics_sent, 1);
    pubs = test::parse_tx_publishes(s);
    const test::TxPublish* metric_pub = test::find_last_tx_publish(pubs, "v1/me/t");
    CHECK(metric_pub != nullptr);
    const std::string_view mbody = test::tx_payload_or_empty(metric_pub);
    CHECK(mbody.find("\"uptimeMs\":50") != std::string_view::npos);
    CHECK(mbody.find("\"connects\":1") != std::string_view::npos);
    CHECK(mbody.find("\"ntpSynced\":true") != std::string_view::npos);
    CHECK(mbody.find("\"ntpOffsetMs\":4995") != std::string_view::npos);

    // Link loss is reflected by Session/IotService; tick reconnects with backoff.
    s.read_error = Status::Closed;
    mqtt_int_advance(loop, 60);
    CHECK(!svc.online());
    CHECK(svc.healthy());
    CHECK_EQ_INT(svc.stats().disconnects, 1);
    CHECK_EQ_INT(obs.offline, 1);

    s.read_error = Status::Ok;
    test::feed_connack(s, 0);
    test::feed_suback(s, 7, 8);
    test::feed_puback(s, 8);
    mqtt_int_advance(loop, 1060);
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
    CHECK(static_cast<bool>(session.on_online));
    CHECK(static_cast<bool>(session.on_offline));
    g_mqtt_int = nullptr;
}

void test_transport()
{
    const iot::DeviceConfig short_cfg{
        .host = "broker.test",
        .port = 1883,
        .product_id = "prod",
        .device_id = "dev",
        .access_token = "tok",
        .style = iot::TopicStyle::Short,
        .keep_alive_s = 30,
    };

    // classify: short, legacy, full and invalid.
    {
        iot::Channel ch{};
        CHECK(iot::MqttTransport::classify("v1/me/a/res", ch) &&
              ch == iot::Channel::AttrResponse);
        CHECK(iot::MqttTransport::classify("v1/me/a/upd", ch) &&
              ch == iot::Channel::AttrUpdate);
        CHECK(iot::MqttTransport::classify("v1/me/r/req", ch) &&
              ch == iot::Channel::RpcRequest);
        CHECK(iot::MqttTransport::classify("v1/me/r/cres", ch) &&
              ch == iot::Channel::RpcClientResponse);
        CHECK(iot::MqttTransport::classify("v1/me/n/res", ch) &&
              ch == iot::Channel::NtpResponse);
        CHECK(iot::MqttTransport::classify("v1/me/o/upd", ch) &&
              ch == iot::Channel::OtaUpdate);
        CHECK(iot::MqttTransport::classify("v1/me/o/can", ch) &&
              ch == iot::Channel::OtaCancel);
        CHECK(iot::MqttTransport::classify("v1/a/upd", ch) &&
              ch == iot::Channel::AttrUpdate);
        CHECK(iot::MqttTransport::classify("iot/v1/p/d/down/attributes/response", ch) &&
              ch == iot::Channel::AttrResponse);
        CHECK(iot::MqttTransport::classify("iot/v1/p/d/down/attributes/update", ch) &&
              ch == iot::Channel::AttrUpdate);
        CHECK(iot::MqttTransport::classify("iot/v1/p/d/down/rpc/request", ch) &&
              ch == iot::Channel::RpcRequest);
        CHECK(iot::MqttTransport::classify("iot/v1/p/d/down/rpc/response", ch) &&
              ch == iot::Channel::RpcClientResponse);
        CHECK(iot::MqttTransport::classify("iot/v1/p/d/down/ntp/response", ch) &&
              ch == iot::Channel::NtpResponse);
        CHECK(iot::MqttTransport::classify("iot/v1/p/d/down/ota/update", ch) &&
              ch == iot::Channel::OtaUpdate);
        CHECK(iot::MqttTransport::classify("iot/v1/p/d/down/ota/cancel", ch) &&
              ch == iot::Channel::OtaCancel);
        CHECK(!iot::MqttTransport::classify("", ch));
        CHECK(!iot::MqttTransport::classify("v1/me/unknown", ch));
        CHECK(!iot::MqttTransport::classify("iot/v1/p/d/up/t", ch));
        CHECK(!iot::MqttTransport::classify("iot/v1//d/down/a/res", ch));
        CHECK(!iot::MqttTransport::classify("other", ch));
    }

    // Short style start, subscriptions, send and stop.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        iot::MqttTransport t(c, short_cfg);
        TransportObs obs;
        g_tobs = &obs;
        t.on_connected = cogitor::fn<&transport_connected>();
        t.on_disconnected = cogitor::fn<&transport_disconnected>();
        t.on_message = cogitor::fn<&transport_message>();
        CHECK(std::string_view(t.name()) == "mqtt");

        // Prepare-error paths.
        iot::DeviceConfig bad = short_cfg;
        bad.host = "";
        mqtt::Client cbad(s);
        iot::MqttTransport tbad(cbad, bad);
        CHECK(tbad.start() == Status::InvalidArg);
        CHECK(!tbad.connected());
        CHECK_EQ_INT(s.open_count, 0);

        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 8);
        CHECK(t.start() == Status::Ok);
        CHECK(t.connected());
        CHECK_EQ_INT(obs.connected, 1);
        CHECK(s.tx_text().find("prod.dev") != std::string::npos);
        CHECK(test::tx_contains(s, "tok"));
        CHECK(test::tx_contains(s, "v1/me/s"));
        CHECK(test::tx_contains(s, "v1/me/a/res"));
        CHECK(test::tx_contains(s, "v1/me/a/upd"));
        CHECK(test::tx_contains(s, "v1/me/r/req"));
        CHECK(test::tx_contains(s, "v1/me/r/cres"));
        CHECK(test::tx_contains(s, "v1/me/n/res"));
        CHECK(test::tx_contains(s, "v1/me/o/upd"));
        CHECK(test::tx_contains(s, "v1/me/o/can"));
        CHECK(test::tx_contains(s, "iot/v1/prod/dev/down/#"));
        CHECK_EQ_INT(test::count_tx_type(s, 8), 1);

        // Sending short uplinks.
        s.clear_tx();
        test::feed_puback(s, 2);
        CHECK(t.send(iot::Channel::Telemetry, "{\"t\":1}", iot::QoS::AtLeastOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "v1/me/t"));
        CHECK(test::tx_contains(s, "{\"t\":1}"));
        CHECK_EQ_INT(test::count_tx_type(s, 3), 1);

        // Arg errors and downlink send.
        CHECK(t.send(iot::Channel::Telemetry, "", iot::QoS::AtMostOnce) == Status::InvalidArg);
        CHECK(t.send(iot::Channel::AttrUpdate, "{}", iot::QoS::AtLeastOnce) ==
              Status::InvalidArg);

        // Incoming short and full topics.
        test::feed_publish(s, "v1/me/a/upd", "{\"a\":1}", 0);
        CHECK(c.poll(0) == mqtt::Status::Ok);
        CHECK_EQ_INT(obs.msg_count, 1);
        CHECK(obs.last_ch == iot::Channel::AttrUpdate);
        CHECK(obs.last_msg == "{\"a\":1}");

        test::feed_publish(s, "iot/v1/prod/dev/down/rpc/request", "{\"id\":\"1\"}", 0);
        CHECK(c.poll(0) == mqtt::Status::Ok);
        CHECK_EQ_INT(obs.msg_count, 2);
        CHECK(obs.last_ch == iot::Channel::RpcRequest);
        CHECK(obs.last_msg == "{\"id\":\"1\"}");

        test::feed_publish(s, "iot/v1/other/dev/down/rpc/request", "{\"id\":\"1\"}", 0);
        CHECK(c.poll(0) == mqtt::Status::Ok);
        CHECK_EQ_INT(obs.msg_count, 2);

        test::feed_publish(s, "unknown/topic", "x", 0);
        CHECK(c.poll(0) == mqtt::Status::Ok);
        CHECK_EQ_INT(obs.msg_count, 2);

        // Stop disconnects and notifies once.
        t.stop();
        CHECK(!t.connected());
        CHECK_EQ_INT(obs.disconnected, 1);
        CHECK(t.send(iot::Channel::Telemetry, "{}", iot::QoS::AtMostOnce) == Status::Closed);
        t.stop();
        CHECK_EQ_INT(obs.disconnected, 1);
        g_tobs = nullptr;
    }

    // Full style topics.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        iot::DeviceConfig cfg = short_cfg;
        cfg.style = iot::TopicStyle::Full;
        iot::MqttTransport t(c, cfg);
        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 8);
        CHECK(t.start() == Status::Ok);
        CHECK(test::tx_contains(s, "iot/v1/prod/dev/up/status"));
        CHECK(test::tx_contains(s, "iot/v1/prod/dev/down/#"));

        s.clear_tx();
        test::feed_puback(s, 2);
        CHECK(t.send(iot::Channel::Telemetry, "{\"x\":2}", iot::QoS::AtLeastOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "iot/v1/prod/dev/up/telemetry/data"));

        s.clear_tx();
        test::feed_puback(s, 3);
        CHECK(t.send(iot::Channel::AttrReport, "{\"y\":3}", iot::QoS::AtLeastOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "iot/v1/prod/dev/up/attributes/report"));

        s.clear_tx();
        test::feed_puback(s, 4);
        CHECK(t.send(iot::Channel::OtaProgress, "{\"p\":4}", iot::QoS::AtLeastOnce) ==
              Status::Ok);
        CHECK(test::tx_contains(s, "iot/v1/prod/dev/up/ota/progress"));
    }

    // Connect times out when CONNACK never arrives.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        iot::MqttTransport t(c, short_cfg);
        CHECK(t.start() == Status::Timeout);
        CHECK(!t.connected());
        CHECK(!s.is_open());
    }

    // Reconnect with exponential backoff.
    {
        test::FakeStream s;
        mqtt::Client c(s);
        c.set_clock(&test::fake_now);
        test::g_fake_now = 0;
        iot::MqttTransportOptions opts{};
        opts.clock = &test::fake_now;
        opts.reconnect_min_ms = 1000;
        opts.reconnect_max_ms = 4000;
        iot::MqttTransport t(c, short_cfg, opts);
        TransportObs obs;
        g_tobs = &obs;
        t.on_connected = cogitor::fn<&transport_connected>();
        t.on_disconnected = cogitor::fn<&transport_disconnected>();

        test::feed_connack(s, 0);
        test::feed_suback(s, 1, 8);
        CHECK(t.start() == Status::Ok);
        CHECK_EQ_INT(obs.connected, 1);
        CHECK_EQ_INT(s.open_count, 1);

        // Link loss schedules reconnect at now + 1000.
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

        // At the deadline it reconnects; packet id continues at 2.
        test::g_fake_now = 1000;
        test::feed_connack(s, 0);
        test::feed_suback(s, 2, 8);
        t.poll(0);
        CHECK(t.connected());
        CHECK_EQ_INT(obs.connected, 2);
        CHECK_EQ_INT(s.open_count, 2);

        // Backoff resets after a successful reconnect; second loss waits 1000 again.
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
        test::feed_suback(s, 3, 8);
        t.poll(0);
        CHECK(t.connected());
        CHECK_EQ_INT(obs.connected, 3);
        CHECK_EQ_INT(s.open_count, 3);
        g_tobs = nullptr;
    }
}

} // namespace

void mqtt()
{
    test_client_basics();
    test_client_will_and_reject();
    test_client_subscribe_unsubscribe();
    test_client_keepalive_and_protocol_errors();
    test_iot_integration();
    test_transport();
}

} // namespace tests
