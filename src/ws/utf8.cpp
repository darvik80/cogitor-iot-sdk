#include "ws_internal.hpp"

namespace cogitor::ws::detail {

bool is_valid_utf8(std::span<const uint8_t> data) noexcept
{
    size_t i = 0;
    while (i < data.size()) {
        const uint8_t b0 = data[i];
        if (b0 < 0x80u) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1u >= data.size() || (data[i + 1u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 2u;
            continue;
        }
        if (b0 == 0xE0u) {
            if (i + 2u >= data.size() || data[i + 1u] < 0xA0u ||
                data[i + 1u] > 0xBFu || (data[i + 2u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 3u;
            continue;
        }
        if ((b0 >= 0xE1u && b0 <= 0xECu) || (b0 >= 0xEEu && b0 <= 0xEFu)) {
            if (i + 2u >= data.size() || (data[i + 1u] & 0xC0u) != 0x80u ||
                (data[i + 2u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 3u;
            continue;
        }
        if (b0 == 0xEDu) {
            if (i + 2u >= data.size() || data[i + 1u] < 0x80u ||
                data[i + 1u] > 0x9Fu || (data[i + 2u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 3u;
            continue;
        }
        if (b0 == 0xF0u) {
            if (i + 3u >= data.size() || data[i + 1u] < 0x90u ||
                data[i + 1u] > 0xBFu || (data[i + 2u] & 0xC0u) != 0x80u ||
                (data[i + 3u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 4u;
            continue;
        }
        if (b0 >= 0xF1u && b0 <= 0xF3u) {
            if (i + 3u >= data.size() || (data[i + 1u] & 0xC0u) != 0x80u ||
                (data[i + 2u] & 0xC0u) != 0x80u ||
                (data[i + 3u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 4u;
            continue;
        }
        if (b0 == 0xF4u) {
            if (i + 3u >= data.size() || data[i + 1u] < 0x80u ||
                data[i + 1u] > 0x8Fu || (data[i + 2u] & 0xC0u) != 0x80u ||
                (data[i + 3u] & 0xC0u) != 0x80u) {
                return false;
            }
            i += 4u;
            continue;
        }
        return false;
    }
    return true;
}

bool is_valid_utf8(std::string_view text) noexcept
{
    return is_valid_utf8(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

} // namespace cogitor::ws::detail
