#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/transport.hpp"

namespace cogitor::iot {

struct NtpResult {
    int64_t device_send_ms = 0;
    int64_t server_recv_ms = 0;
    int64_t server_send_ms = 0;
};

/// Transport-independent Cogitor IoT session. Services talk to the platform only here.
class Session {
public:
    /// Returns the platform result code; writes response data through resp.
    using RpcHandler = function_ref<int(std::string_view params_json, JsonWriter& resp)>;

    Session(Transport& transport, const DeviceConfig& cfg, hal::Storage& storage) noexcept;
    ~Session() noexcept;

    Status start() noexcept;
    void stop() noexcept;
    void poll(uint32_t timeout_ms = 0) noexcept;
    bool online() const noexcept;

    // Uplink
    Status telemetry(std::string_view json, QoS qos = QoS::AtLeastOnce);
    Status attribute_report(std::string_view json, QoS qos = QoS::AtLeastOnce);
    Status event(std::string_view json, QoS qos = QoS::AtLeastOnce);
    Status log(std::string_view json, QoS qos = QoS::AtMostOnce);
    Status respond_rpc(std::string_view request_id, int code,
                       std::string_view message, std::string_view data_json = {},
                       QoS qos = QoS::AtLeastOnce);
    Status request_attributes(bool reported_all, bool desired_all,
                              QoS qos = QoS::AtLeastOnce);
    Status request_ntp(int64_t device_send_ms, QoS qos = QoS::AtLeastOnce);
    Status ota_version(std::string_view version, std::string_view module = "main",
                       QoS qos = QoS::AtLeastOnce);
    Status ota_query(std::string_view module = "main", std::string_view version = {},
                     QoS qos = QoS::AtLeastOnce);
    Status ota_progress(std::string_view module, int step, std::string_view desc = {},
                        QoS qos = QoS::AtLeastOnce);

    /// Registers a method handler; "rpc-list"/"rpc_list" are served internally
    /// until an application takes the name over.
    Status register_rpc(std::string_view method, RpcHandler handler) noexcept;

    function_ref<void(std::string_view json)> on_attribute_update{};
    function_ref<void(std::string_view request_id, std::string_view json)> on_attribute_response{};
    function_ref<void(const NtpResult&)> on_ntp_response{};
    function_ref<void(std::string_view json)> on_ota_update{};
    function_ref<void(std::string_view json)> on_ota_cancel{};
    function_ref<void()> on_online{};
    function_ref<void()> on_offline{};

private:
    struct RpcEntry {
        char method[COGITOR_IOT_RPC_METHOD_MAX] = {};
        uint16_t method_len = 0;
        RpcHandler handler{};
    };

    void on_transport_connected() noexcept;
    void on_transport_disconnected() noexcept;
    void on_transport_message(Channel ch, std::string_view json) noexcept;
    void handle_rpc_request(std::string_view json) noexcept;
    bool write_rpc_catalog(JsonWriter& w) noexcept;
    void handle_attr_response(std::string_view json) noexcept;
    void handle_ntp_response(std::string_view json) noexcept;
    uint32_t next_request_id() noexcept;
    Status send_json(Channel ch, std::string_view json, QoS qos);

    Transport& transport_;
    DeviceConfig cfg_;
    hal::Storage& storage_;

    RpcEntry rpc_[COGITOR_IOT_MAX_RPC] = {};
    uint8_t rpc_count_ = 0;
    uint32_t request_seq_ = 0;
    char uplink_json_[COGITOR_IOT_JSON_BUF] = {};
    char rpc_resp_buf_[COGITOR_IOT_RESP_BUF] = {};
    bool online_ = false;
};

} // namespace cogitor::iot
