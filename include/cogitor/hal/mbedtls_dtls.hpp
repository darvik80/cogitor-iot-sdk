#pragma once

#include <cstddef>
#include <cstdint>

#include "cogitor/core/result.hpp"
#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/dtls.hpp"
#include "cogitor/hal/tls.hpp"

namespace cogitor::hal::mbedtls {

/// mbedTLS PSK DTLS 1.2 client datagram over an injected UDP Datagram.
/// The implementation stores mbedTLS contexts in fixed storage (no heap, no
/// mbedTLS headers in this public header); configure() copies identity and PSK.
class DtlsDatagram final : public cogitor::hal::DtlsDatagram {
public:
    static constexpr std::size_t kStorageSize = 8192;

    explicit DtlsDatagram(cogitor::hal::Datagram& udp) noexcept;
    ~DtlsDatagram() override;
    DtlsDatagram(const DtlsDatagram&) = delete;
    DtlsDatagram& operator=(const DtlsDatagram&) = delete;

    /// Only Auth::Psk is supported. PSK length 1..64 bytes, identity 1..128 bytes.
    Status configure(const cogitor::hal::TlsConfig& cfg) noexcept override;

    Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) override;
    void close() noexcept override;
    bool is_open() const noexcept override;
    bool send(std::span<const uint8_t> payload) override;
    Result<std::size_t> recv(std::span<uint8_t> dst, uint32_t timeout_ms) override;

private:
    alignas(16) unsigned char storage_[kStorageSize] = {};
    cogitor::hal::Datagram* udp_ = nullptr;
    bool configured_ = false;
    bool open_ = false;
};

} // namespace cogitor::hal::mbedtls
