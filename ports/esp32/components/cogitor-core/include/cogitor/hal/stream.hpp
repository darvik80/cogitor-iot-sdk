#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

/// Why open() failed, one level finer than Status. The value always describes the
/// most recent open() attempt, so it reads Unknown after a successful one; ports
/// that cannot classify a failure leave it Unknown.
enum class OpenFailure : uint8_t {
    Unknown = 0,      ///< nothing beyond the returned Status is known
    Name,             ///< host could not be resolved
    Socket,           ///< socket could not be created (resource limit)
    Refused,          ///< peer refused or reset the connection
    Unreachable,      ///< no route to the peer (link down)
    Timeout,          ///< connect deadline expired
    TlsUntrusted,     ///< peer chain failed certificate verification
    TlsAlert,         ///< handshake aborted for another TLS reason
};

/// Lower-case wording for `o/p`-style reports; empty for Unknown.
constexpr const char* open_failure_name(OpenFailure failure) noexcept
{
    switch (failure) {
    case OpenFailure::Name:         return "host not found";
    case OpenFailure::Socket:       return "socket unavailable";
    case OpenFailure::Refused:      return "connection refused";
    case OpenFailure::Unreachable:  return "network unreachable";
    case OpenFailure::Timeout:      return "connect timeout";
    case OpenFailure::TlsUntrusted: return "TLS certificate not trusted";
    case OpenFailure::TlsAlert:     return "TLS handshake failed";
    case OpenFailure::Unknown:      break;
    }
    return "";
}

/// Byte-oriented TCP-like link. Blocking calls take a bounded timeout and may be
/// implemented by the port on a worker task; only the Loop thread calls them.
class Stream {
public:
    virtual ~Stream() = default;

    virtual Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) = 0;
    virtual void close() noexcept = 0;
    virtual bool is_open() const noexcept = 0;

    /// Value >0: bytes stored; 0: timeout with no data; Closed/IoError: link lost.
    virtual Result<size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) = 0;

    /// Writes head then tail as one unit; scatter lets a PUBLISH avoid a copy.
    virtual bool write(std::span<const uint8_t> head,
                       std::span<const uint8_t> tail = {}) = 0;

    /// Class of the most recent open() failure; Unknown on success and for ports
    /// that report only Status.
    virtual OpenFailure open_failure() const noexcept { return OpenFailure::Unknown; }
};

} // namespace cogitor::hal
