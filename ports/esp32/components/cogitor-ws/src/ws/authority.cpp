#include "ws_internal.hpp"

namespace cogitor::ws::detail {

Status format_authority(std::string_view host, uint16_t port,
                        std::span<char> output, size_t& written) noexcept
{
    written = 0;
    if (host.empty() || port == 0u) {
        return Status::InvalidArg;
    }
    for (char raw : host) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c <= 0x20u || c >= 0x7Fu || c == '/' || c == '\\' || c == '?' ||
            c == '#' || c == '@') {
            return Status::InvalidArg;
        }
    }
    const bool bracketed = host.front() == '[' || host.back() == ']';
    if (bracketed && !(host.front() == '[' && host.back() == ']')) {
        return Status::InvalidArg;
    }
    const bool needs_brackets = !bracketed && host.find(':') != std::string_view::npos;
    const size_t required = host.size() + (needs_brackets ? 2u : 0u) + 1u + 5u;
    if (required > output.size()) {
        return Status::Full;
    }
    if (needs_brackets) {
        output[written++] = '[';
    }
    for (char c : host) {
        output[written++] = c;
    }
    if (needs_brackets) {
        output[written++] = ']';
    }
    output[written++] = ':';
    char digits[5] = {};
    size_t count = 0;
    uint16_t value = port;
    do {
        digits[count++] = static_cast<char>('0' + (value % 10u));
        value = static_cast<uint16_t>(value / 10u);
    } while (value != 0u);
    while (count > 0u) {
        output[written++] = digits[--count];
    }
    return Status::Ok;
}

} // namespace cogitor::ws::detail
