#pragma once

#include <cstdint>
#include <span>

namespace cogitor::ws {

enum class Opcode : uint8_t {
    Continuation = 0x0,
    Text = 0x1,
    Binary = 0x2,
    Close = 0x8,
    Ping = 0x9,
    Pong = 0xA,
};

enum class Role : uint8_t { Client, Server };

namespace close_code {
inline constexpr uint16_t Normal = 1000;
inline constexpr uint16_t GoingAway = 1001;
inline constexpr uint16_t ProtocolError = 1002;
inline constexpr uint16_t UnsupportedData = 1003;
inline constexpr uint16_t NoStatus = 1005;
inline constexpr uint16_t Abnormal = 1006;
inline constexpr uint16_t InvalidPayload = 1007;
inline constexpr uint16_t PolicyViolation = 1008;
inline constexpr uint16_t MessageTooBig = 1009;
inline constexpr uint16_t MandatoryExtension = 1010;
inline constexpr uint16_t InternalError = 1011;
inline constexpr uint16_t TlsHandshake = 1015;
} // namespace close_code

constexpr bool is_control(Opcode opcode) noexcept
{
    return static_cast<uint8_t>(opcode) >= 0x8u;
}

constexpr bool is_known_opcode(uint8_t raw) noexcept
{
    switch (raw) {
    case 0x0: case 0x1: case 0x2: case 0x8: case 0x9: case 0xA:
        return true;
    default:
        return false;
    }
}

/// Codes allowed on the wire by RFC 6455 (1000-1014 except reserved
/// 1004/1005/1006, plus application codes 3000-4999).
constexpr bool is_valid_close_code(uint16_t code) noexcept
{
    if (code >= 3000u && code <= 4999u) {
        return true;
    }
    if (code < 1000u || code > 1014u) {
        return false;
    }
    return code != 1004u && code != 1005u && code != 1006u;
}

struct MessageView {
    Opcode opcode = Opcode::Text;
    /// Valid until the next receive() call on the same connection.
    std::span<const uint8_t> payload{};
};

} // namespace cogitor::ws
