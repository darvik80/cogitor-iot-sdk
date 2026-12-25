#pragma once

#include <cstdint>
#include <string_view>
#include <type_traits>

#include "cogitor/core/config.hpp"
#include "cogitor/core/fixed_string.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/core/sha256.hpp"

namespace cogitor::ota {

static_assert(COGITOR_OTA_SHA256_MAX == 64, "OTA SHA-256 hex digest is 64 chars");

/// Parsed Cogitor IoT OTA update manifest (`o/upd` payload).
struct Manifest {
    FixedString<COGITOR_OTA_VERSION_MAX> version{};
    FixedString<COGITOR_OTA_MODULE_MAX> module{};
    FixedString<COGITOR_OTA_URL_MAX> url{};
    FixedString<COGITOR_OTA_SHA256_MAX> sha256{};
    uint64_t size = 0; ///< 0 means unknown; otherwise the expected image length.
    bool force = false;
};

static_assert(std::is_trivially_copyable_v<Manifest>);

/// Parsed HTTP/HTTPS firmware URL. Host is stored without IPv6 brackets.
struct Url {
    bool https = false;
    bool ipv6 = false;
    FixedString<COGITOR_HTTP_HOST_MAX> host{};
    uint16_t port = 0;
    FixedString<COGITOR_HTTP_MAX_TARGET> target{};

    constexpr uint16_t default_port() const noexcept { return https ? 443u : 80u; }
};

static_assert(std::is_trivially_copyable_v<Url>);

/// Parses a manifest object. version, url and a 64-hex sha256 are required;
/// module defaults to "main"; size is optional (0 = unknown); force defaults
/// to false. Non-URL stream modes (for example "mqtt") are Unsupported.
Result<Manifest> parse_manifest(std::string_view json) noexcept;

/// Parses an http:// or https:// URL with optional port and path/query.
/// Fragments, userinfo and unsupported schemes are rejected.
Result<Url> parse_url(std::string_view text) noexcept;

bool is_valid_sha256_hex(std::string_view hex) noexcept;
bool sha256_matches(const core::Sha256Digest& digest, std::string_view hex) noexcept;

} // namespace cogitor::ota
