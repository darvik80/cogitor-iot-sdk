#pragma once

#include <cerrno>

#include "cogitor/hal/stream.hpp"

namespace cogitor::hal::detail {

/// Class of a failed connect() from the errno value it left behind (the same code
/// a non-blocking connect reports through SO_ERROR). lwIP sockets use these
/// numbers too; winsock has its own spelling and maps them in its own port file.
constexpr OpenFailure from_connect_errno(int err) noexcept
{
    switch (err) {
    case ECONNREFUSED:
    case ECONNRESET:
    case ECONNABORTED: return OpenFailure::Refused;
    case ETIMEDOUT:    return OpenFailure::Timeout;
    case ENETUNREACH:
    case EHOSTUNREACH: return OpenFailure::Unreachable;
    case ENOBUFS:
    case ENOMEM:       return OpenFailure::Socket;
    default:           return OpenFailure::Unknown;
    }
}

/// Class of a failed getaddrinfo() from its EAI_* code. Available only where the
/// socket header was included first, as this file cannot pull it in portably
/// (<netdb.h> on POSIX, <ws2tcpip.h> on winsock); a port that includes this header
/// earlier simply fails to compile the call it makes here.
#if defined(EAI_NONAME) && defined(EAI_AGAIN) && defined(EAI_FAIL)
constexpr OpenFailure from_name_lookup(int gai) noexcept
{
    return (gai == EAI_NONAME || gai == EAI_AGAIN || gai == EAI_FAIL) ? OpenFailure::Name
                                                                      : OpenFailure::Unknown;
}
#endif

} // namespace cogitor::hal::detail
