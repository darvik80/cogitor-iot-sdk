#pragma once

#include <string_view>

namespace cogitor_example {

/* PEM of the CA that signed the platform's MQTT TLS certificate.
 *
 * TLS is not optional in this example: with an empty CA the node refuses to connect
 * rather than falling back to plaintext, because a silent downgrade is the failure
 * mode nobody notices until the credentials are replayed.
 *
 * Two ways to supply it:
 *
 *  1. Configure-time (what CI and the README use) - point the build at a file:
 *
 *       cmake -DCOGITOR_EXAMPLE_CA_FILE=/path/to/ca.pem ...
 *
 *     CMake writes platform_ca_pem.h next to the build tree and the include below
 *     picks it up. The CA is public: fetch it from the platform itself, no
 *     credentials needed (allow an unverified TLS peer for this one request only,
 *     on a network you control):
 *
 *       curl -fsS -k https://iot.example.test/api/v1/mqtt/ca.pem -o ca.pem
 *
 *  2. By hand - replace the empty raw string with the certificate text. Keep the
 *     file out of git if the CA belongs to one installation; the repository default
 *     is deliberately empty.
 *
 * Cloud platforms signed by a commercial CA need the same treatment: this port pins
 * one CA instead of carrying a system bundle (see cogitor::hal::TlsConfig::Trust). */

#if __has_include("platform_ca_pem.h")
#include "platform_ca_pem.h" /* defines COGITOR_EXAMPLE_CA_PEM */
#else
#define COGITOR_EXAMPLE_CA_PEM ""
#endif

inline constexpr std::string_view kPlatformCaPem = COGITOR_EXAMPLE_CA_PEM;

} // namespace cogitor_example
