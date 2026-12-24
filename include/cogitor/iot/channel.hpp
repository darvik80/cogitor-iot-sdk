#pragma once

#include <cstdint>
#include <string_view>

namespace cogitor::iot {

/// Transport-neutral protocol channels (Cogitor IoT protocol v1).
enum class Channel : uint8_t {
    // Uplink
    Status = 0,
    Telemetry,
    Events,
    AttrReport,
    AttrRequest,
    RpcResponse,
    RpcClientRequest,
    NtpRequest,
    OtaVersion,
    OtaQuery,
    OtaProgress,
    Logs,
    // Downlink
    AttrResponse,
    AttrUpdate,
    RpcRequest,
    RpcClientResponse,
    NtpResponse,
    OtaUpdate,
    OtaCancel,
};

/// Single mapping table from channel to transport path (MQTT topic suffix / CoAP resource).
constexpr std::string_view channelPath(Channel ch) noexcept
{
    switch (ch) {
    case Channel::Status:            return "s";
    case Channel::Telemetry:         return "t";
    case Channel::Events:            return "e";
    case Channel::AttrReport:        return "a";
    case Channel::AttrRequest:       return "a/req";
    case Channel::RpcResponse:       return "r/res";
    case Channel::RpcClientRequest:  return "r/creq";
    case Channel::NtpRequest:        return "n/req";
    case Channel::OtaVersion:        return "o/ver";
    case Channel::OtaQuery:          return "o/q";
    case Channel::OtaProgress:       return "o/p";
    case Channel::Logs:              return "l";
    case Channel::AttrResponse:      return "a/res";
    case Channel::AttrUpdate:        return "a/upd";
    case Channel::RpcRequest:        return "r/req";
    case Channel::RpcClientResponse: return "r/cres";
    case Channel::NtpResponse:       return "n/res";
    case Channel::OtaUpdate:         return "o/upd";
    case Channel::OtaCancel:         return "o/can";
    }
    return "";
}

constexpr bool is_downlink(Channel ch) noexcept
{
    return static_cast<uint8_t>(ch) >= static_cast<uint8_t>(Channel::AttrResponse);
}

} // namespace cogitor::iot
