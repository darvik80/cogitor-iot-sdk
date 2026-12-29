#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor::ws {

inline constexpr size_t kClientKeyChars = 24;
inline constexpr size_t kAcceptKeyChars = 28;

/// Validates a Sec-WebSocket-Key value: canonical base64 of exactly 16 bytes.
bool is_valid_client_key(std::string_view key) noexcept;

/// Generates 16 random bytes and base64-encodes them. out must be at least
/// kClientKeyChars + 1 bytes; the result is NUL-terminated.
Status generate_client_key(std::span<char> out) noexcept;

/// Computes Sec-WebSocket-Accept for a valid client key. out must be at least
/// kAcceptKeyChars + 1 bytes; the result is NUL-terminated.
Status compute_accept_key(std::string_view client_key, std::span<char> out) noexcept;

} // namespace cogitor::ws
