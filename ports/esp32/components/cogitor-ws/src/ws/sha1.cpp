#include "ws_internal.hpp"

#include <cstring>

namespace cogitor::ws::detail {

namespace {

uint32_t rotl(uint32_t value, unsigned bits) noexcept
{
    return (value << bits) | (value >> (32u - bits));
}

} // namespace

void Sha1::transform(const uint8_t block[64]) noexcept
{
    uint32_t w[80] = {};
    for (size_t i = 0; i < 16u; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4u]) << 24u) |
               (static_cast<uint32_t>(block[i * 4u + 1u]) << 16u) |
               (static_cast<uint32_t>(block[i * 4u + 2u]) << 8u) |
               static_cast<uint32_t>(block[i * 4u + 3u]);
    }
    for (size_t i = 16u; i < 80u; ++i) {
        w[i] = rotl(w[i - 3u] ^ w[i - 8u] ^ w[i - 14u] ^ w[i - 16u], 1u);
    }
    uint32_t a = state_[0];
    uint32_t b = state_[1];
    uint32_t c = state_[2];
    uint32_t d = state_[3];
    uint32_t e = state_[4];
    for (size_t i = 0; i < 80u; ++i) {
        uint32_t f = 0;
        uint32_t k = 0;
        if (i < 20u) {
            f = (b & c) | (~b & d);
            k = 0x5A827999u;
        } else if (i < 40u) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60u) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        const uint32_t temp = rotl(a, 5u) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl(b, 30u);
        b = a;
        a = temp;
    }
    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
}

void Sha1::update(std::span<const uint8_t> data) noexcept
{
    total_len_ += data.size();
    size_t offset = 0;
    if (block_len_ != 0u) {
        const size_t need = 64u - block_len_;
        const size_t take = data.size() < need ? data.size() : need;
        std::memcpy(block_ + block_len_, data.data(), take);
        block_len_ += take;
        offset += take;
        if (block_len_ == 64u) {
            transform(block_);
            block_len_ = 0;
        }
    }
    while (data.size() - offset >= 64u) {
        transform(data.data() + offset);
        offset += 64u;
    }
    if (offset < data.size()) {
        block_len_ = data.size() - offset;
        std::memcpy(block_, data.data() + offset, block_len_);
    }
}

void Sha1::finish(uint8_t digest[20]) noexcept
{
    const uint64_t bit_len = total_len_ * 8u;
    const uint8_t one = 0x80u;
    update(std::span<const uint8_t>(&one, 1u));
    const uint8_t zero = 0;
    while (block_len_ != 56u) {
        update(std::span<const uint8_t>(&zero, 1u));
    }
    uint8_t length_bytes[8] = {};
    for (size_t i = 0; i < 8u; ++i) {
        length_bytes[7u - i] = static_cast<uint8_t>((bit_len >> (i * 8u)) & 0xFFu);
    }
    update(std::span<const uint8_t>(length_bytes, sizeof(length_bytes)));
    for (size_t i = 0; i < 5u; ++i) {
        digest[i * 4u] = static_cast<uint8_t>((state_[i] >> 24u) & 0xFFu);
        digest[i * 4u + 1u] = static_cast<uint8_t>((state_[i] >> 16u) & 0xFFu);
        digest[i * 4u + 2u] = static_cast<uint8_t>((state_[i] >> 8u) & 0xFFu);
        digest[i * 4u + 3u] = static_cast<uint8_t>(state_[i] & 0xFFu);
    }
}

} // namespace cogitor::ws::detail
