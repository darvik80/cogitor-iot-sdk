#pragma once

#include <cstdint>
#include <string_view>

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

    void start() noexcept;
    void stop() noexcept;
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

    Status register_rpc(std::string_view method, RpcHandler handler) noexcept;

    function_ref<void(std::string_view json)> on_attribute_update{};
    function_ref<void(std::string_view request_id, std::string_view json)> on_attribute_response{};
    function_ref<void(const NtpResult&)> on_ntp_response{};
    function_ref<void()> on_online{};
    function_ref<void()> on_offline{};

private:
    Transport& transport_;
    DeviceConfig cfg_;
    hal::Storage& storage_;
};

} // namespace cogitor::iot
