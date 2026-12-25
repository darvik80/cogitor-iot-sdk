#pragma once

#include "cogitor/hal/datagram.hpp"
#include "cogitor/hal/tls.hpp"

namespace cogitor::hal {

/// Secure datagram link (DTLS) for CoAP. open() brings up the transport and
/// completes the handshake. Non-owning: views in cfg must outlive open sessions
/// unless the implementation documents otherwise.
class DtlsDatagram : public Datagram {
public:
    ~DtlsDatagram() override = default;

    virtual Status configure(const TlsConfig& cfg) noexcept = 0;
};

} // namespace cogitor::hal
