#include "ws_internal.hpp"

namespace cogitor::ws::detail {

namespace {

constexpr char kAlphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int decode_digit(char c) noexcept
{
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

} // namespace

bool base64_encode(std::span<const uint8_t> input, std::span<char> output,
                   size_t& written) noexcept
{
    written = 0;
    const size_t groups = (input.size() + 2u) / 3u;
    if (groups > (SIZE_MAX / 4u) || output.size() < groups * 4u) {
        return false;
    }
    size_t in = 0;
    size_t out = 0;
    while (in < input.size()) {
        const size_t remain = input.size() - in;
        const uint32_t a = input[in];
        const uint32_t b = remain > 1u ? input[in + 1u] : 0u;
        const uint32_t c = remain > 2u ? input[in + 2u] : 0u;
        const uint32_t triple = (a << 16u) | (b << 8u) | c;
        output[out++] = kAlphabet[(triple >> 18u) & 0x3Fu];
        output[out++] = kAlphabet[(triple >> 12u) & 0x3Fu];
        output[out++] = remain > 1u ? kAlphabet[(triple >> 6u) & 0x3Fu] : '=';
        output[out++] = remain > 2u ? kAlphabet[triple & 0x3Fu] : '=';
        in += 3u;
    }
    written = out;
    return true;
}

bool base64_decode(std::string_view input, std::span<uint8_t> output,
                   size_t& written) noexcept
{
    written = 0;
    if (input.size() % 4u != 0u) {
        return false;
    }
    size_t in = 0;
    size_t out = 0;
    bool saw_padding = false;
    while (in < input.size()) {
        const bool last = in + 4u == input.size();
        int v[4] = {};
        size_t pad = 0;
        for (size_t i = 0; i < 4u; ++i) {
            const char c = input[in + i];
            if (c == '=' && last && i >= 2u) {
                v[i] = 0;
                ++pad;
                saw_padding = true;
                continue;
            }
            if (saw_padding || c == '=') {
                return false;
            }
            v[i] = decode_digit(c);
            if (v[i] < 0) {
                return false;
            }
        }
        if (pad == 2u) {
            if ((v[1] & 0x0Fu) != 0u) {
                return false;
            }
        } else if (pad == 1u) {
            if ((v[2] & 0x03u) != 0u) {
                return false;
            }
        }
        const uint32_t triple = (static_cast<uint32_t>(v[0]) << 18u) |
                                (static_cast<uint32_t>(v[1]) << 12u) |
                                (static_cast<uint32_t>(v[2]) << 6u) |
                                static_cast<uint32_t>(v[3]);
        const size_t bytes = pad == 2u ? 1u : (pad == 1u ? 2u : 3u);
        if (out + bytes > output.size()) {
            return false;
        }
        output[out++] = static_cast<uint8_t>((triple >> 16u) & 0xFFu);
        if (bytes >= 2u) {
            output[out++] = static_cast<uint8_t>((triple >> 8u) & 0xFFu);
        }
        if (bytes == 3u) {
            output[out++] = static_cast<uint8_t>(triple & 0xFFu);
        }
        in += 4u;
    }
    written = out;
    return true;
}

} // namespace cogitor::ws::detail
