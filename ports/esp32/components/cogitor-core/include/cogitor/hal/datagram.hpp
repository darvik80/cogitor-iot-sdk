#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

/// Datagram link (UDP/DTLS) for CoAP.
class Datagram {
public:
    virtual ~Datagram() = default;

    virtual Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) = 0;
    virtual void close() noexcept = 0;
    virtual bool is_open() const noexcept = 0;

    virtual bool send(std::span<const uint8_t> payload) = 0;

    /// Value >0: datagram bytes; 0: timeout; Closed/IoError: failure.
    virtual Result<size_t> recv(std::span<uint8_t> dst, uint32_t timeout_ms) = 0;
};

} // namespace cogitor::hal
