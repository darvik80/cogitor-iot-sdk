#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor::core {

inline constexpr char kHexLower[] = "0123456789abcdef";
inline constexpr char kHexUpper[] = "0123456789ABCDEF";

/// Encodes lowercase hex. Returns the number of chars written, or 0 if dst is too small.
inline size_t hex_encode(std::span<const uint8_t> data, std::span<char> dst) noexcept
{
    if (dst.size() < data.size() * 2u) {
        return 0;
    }
    size_t out = 0;
    for (const uint8_t b : data) {
        dst[out++] = kHexLower[(b >> 4u) & 0x0Fu];
        dst[out++] = kHexLower[b & 0x0Fu];
    }
    return out;
}

/// Encodes uppercase hex. Returns the number of chars written, or 0 if dst is too small.
inline size_t hex_encode_upper(std::span<const uint8_t> data, std::span<char> dst) noexcept
{
    if (dst.size() < data.size() * 2u) {
        return 0;
    }
    size_t out = 0;
    for (const uint8_t b : data) {
        dst[out++] = kHexUpper[(b >> 4u) & 0x0Fu];
        dst[out++] = kHexUpper[b & 0x0Fu];
    }
    return out;
}

/// Decodes hex (upper or lower case). Returns decoded length, InvalidArg on bad input,
/// NoMem when dst cannot hold the decoded bytes.
inline Result<size_t> hex_decode(std::string_view hex, std::span<uint8_t> dst) noexcept
{
    if ((hex.size() & 1u) != 0u) {
        return Status::InvalidArg;
    }
    const size_t need = hex.size() / 2u;
    if (dst.size() < need) {
        return Status::NoMem;
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < need; ++i) {
        const int hi = nibble(hex[i * 2u]);
        const int lo = nibble(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            return Status::InvalidArg;
        }
        dst[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return need;
}

} // namespace cogitor::core
