#include "cogitor/ws/handshake.hpp"

#include <cstring>

#include "cogitor/hal/system.hpp"
#include "ws_internal.hpp"

namespace cogitor::ws {

namespace {

constexpr std::string_view kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

} // namespace

bool is_valid_client_key(std::string_view key) noexcept
{
    if (key.size() != kClientKeyChars) {
        return false;
    }
    uint8_t decoded[24] = {};
    size_t decoded_len = 0;
    if (!detail::base64_decode(key, std::span<uint8_t>(decoded, sizeof(decoded)),
                               decoded_len)) {
        return false;
    }
    return decoded_len == 16u;
}

Status generate_client_key(std::span<char> out) noexcept
{
    if (out.size() < kClientKeyChars + 1u) {
        return Status::InvalidArg;
    }
    uint8_t raw[16] = {};
    if (!hal::random(std::span<uint8_t>(raw, sizeof(raw)))) {
        return Status::IoError;
    }
    size_t written = 0;
    if (!detail::base64_encode(std::span<const uint8_t>(raw, sizeof(raw)),
                               out.first(kClientKeyChars), written) ||
        written != kClientKeyChars) {
        return Status::IoError;
    }
    out[kClientKeyChars] = '\0';
    return Status::Ok;
}

Status compute_accept_key(std::string_view client_key, std::span<char> out) noexcept
{
    if (out.size() < kAcceptKeyChars + 1u) {
        return Status::InvalidArg;
    }
    if (!is_valid_client_key(client_key)) {
        return Status::InvalidArg;
    }
    char source[kClientKeyChars + kGuid.size()] = {};
    std::memcpy(source, client_key.data(), client_key.size());
    std::memcpy(source + client_key.size(), kGuid.data(), kGuid.size());
    detail::Sha1 sha;
    sha.update(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(source), sizeof(source)));
    uint8_t digest[20] = {};
    sha.finish(digest);
    size_t written = 0;
    if (!detail::base64_encode(std::span<const uint8_t>(digest, sizeof(digest)),
                               out.first(kAcceptKeyChars), written) ||
        written != kAcceptKeyChars) {
        return Status::IoError;
    }
    out[kAcceptKeyChars] = '\0';
    return Status::Ok;
}

} // namespace cogitor::ws
