#pragma once

#include <cstddef>
#include <cstdint>

#include "cogitor/core/result.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/hal/tls.hpp"

namespace cogitor::hal::mbedtls {

/// mbedTLS TLS 1.2 client stream over an injected TCP Stream, verified against a
/// pinned CA. open() brings up the inner TCP link and then performs the handshake,
/// so MQTT and HTTP clients see one Stream regardless of plain or TLS transport.
///
/// Only Auth::Ca with Trust::Pinned is offered: an MCU has no system trust store,
/// and PSK server authentication belongs to the DTLS datagram class.
///
/// The implementation stores mbedTLS contexts in fixed storage (no mbedTLS headers
/// in this public header); mbedTLS itself allocates its record buffers through
/// mbedtls_calloc, so the build must provide MBEDTLS_MEMORY_BUFFER_ALLOC_C with a
/// pool sized for one session, or a heap.
class TlsStream final : public cogitor::hal::TlsStream {
public:
    static constexpr std::size_t kStorageSize = 20480;
    /// Pinned CA PEM is copied here so a view without a NUL terminator still parses.
    static constexpr std::size_t kMaxCaBytes = 4096;
    static constexpr std::size_t kMaxSniBytes = 128;

    explicit TlsStream(cogitor::hal::Stream& tcp) noexcept;
    ~TlsStream() override;
    TlsStream(const TlsStream&) = delete;
    TlsStream& operator=(const TlsStream&) = delete;

    /// Only Auth::Ca with Trust::Pinned is supported; anything else returns
    /// Unsupported and leaves the previous configuration untouched.
    Status configure(const cogitor::hal::TlsConfig& cfg) noexcept override;

    Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) override;
    void close() noexcept override;
    bool is_open() const noexcept override;
    Result<std::size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;
    bool write(std::span<const uint8_t> head,
               std::span<const uint8_t> tail = {}) override;

    /// Certificate verification failures report TlsUntrusted; every other TLS
    /// abort reports TlsAlert, and a TCP failure forwards the inner stream's class.
    OpenFailure open_failure() const noexcept override { return failure_; }

private:
    alignas(16) unsigned char storage_[kStorageSize] = {};
    cogitor::hal::Stream* tcp_ = nullptr;
    bool configured_ = false;
    bool open_ = false;
    OpenFailure failure_ = OpenFailure::Unknown;
};

} // namespace cogitor::hal::mbedtls
