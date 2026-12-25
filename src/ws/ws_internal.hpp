#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor::ws::detail {

bool is_valid_utf8(std::span<const uint8_t> data) noexcept;
bool is_valid_utf8(std::string_view text) noexcept;

/// Formats host[:port] as an HTTP authority value, bracketing raw IPv6 hosts.
Status format_authority(std::string_view host, uint16_t port, std::span<char> output,
                        size_t& written) noexcept;

bool base64_encode(std::span<const uint8_t> input, std::span<char> output,
                   size_t& written) noexcept;
bool base64_decode(std::string_view input, std::span<uint8_t> output,
                   size_t& written) noexcept;

struct Sha1 {
    void update(std::span<const uint8_t> data) noexcept;
    void finish(uint8_t digest[20]) noexcept;

private:
    void transform(const uint8_t block[64]) noexcept;

    uint32_t state_[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u,
                          0xC3D2E1F0u};
    uint8_t block_[64] = {};
    size_t block_len_ = 0;
    uint64_t total_len_ = 0;
};

} // namespace cogitor::ws::detail
