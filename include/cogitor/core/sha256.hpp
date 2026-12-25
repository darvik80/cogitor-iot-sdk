#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace cogitor::core {

struct Sha256Digest {
    uint8_t bytes[32] = {};
};

class Sha256 {
public:
    Sha256() noexcept;

    void update(std::span<const uint8_t> data) noexcept;
    void update(std::string_view text) noexcept;
    Sha256Digest finish() noexcept;

    static Sha256Digest hash(std::span<const uint8_t> data) noexcept;
    static Sha256Digest hash(std::string_view text) noexcept;

private:
    void transform(const uint8_t block[64]) noexcept;

    uint32_t state_[8] = {};
    uint64_t bits_ = 0;
    uint8_t buffer_[64] = {};
    size_t buffer_len_ = 0;
    bool finished_ = false;
};

/// HMAC-SHA256 with arbitrary key length (keys > 64 bytes are hashed, shorter
/// keys are zero-padded, matching RFC 2104).
Sha256Digest hmac_sha256(std::span<const uint8_t> key,
                         std::span<const uint8_t> data) noexcept;
Sha256Digest hmac_sha256(std::string_view key, std::string_view data) noexcept;

} // namespace cogitor::core
