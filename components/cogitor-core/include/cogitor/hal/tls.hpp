#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/hal/stream.hpp"

namespace cogitor::hal {

struct TlsConfig {
    enum class Auth : uint8_t { Ca, Psk };

    /// Which store the peer chain is verified against. Ports that cannot offer
    /// a system store report Unsupported for Bundle.
    enum class Trust : uint8_t {
        Pinned = 0,  ///< ca_pem only
        Bundle = 1,  ///< built-in CA bundle; ca_pem must be empty
    };

    Auth auth = Auth::Ca;
    Trust trust = Trust::Pinned;
    std::string_view ca_pem;            ///< ServerAuth: trusted CA PEM (Pinned)
    std::string_view psk_identity;      ///< Psk
    std::span<const uint8_t> psk;       ///< Psk
    std::string_view sni;
};

/// TLS-capable stream. open(host, port, ...) brings up TCP and performs the
/// handshake, so MQTT sees a uniform Stream regardless of plain/TLS/PSK.
class TlsStream : public Stream {
public:
    ~TlsStream() override = default;

    /// Non-owning: views in cfg must outlive the open session.
    virtual Status configure(const TlsConfig& cfg) noexcept = 0;
};

} // namespace cogitor::hal
