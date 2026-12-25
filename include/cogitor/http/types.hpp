#pragma once

#include <cstdint>

#include "cogitor/core/config.hpp"

namespace cogitor::http {

enum class Method : uint8_t { Get, Head, Post, Put, Patch, Delete, Options, Other };
enum class Version : uint8_t { Http10, Http11 };
enum class BodyKind : uint8_t { None, ContentLength, Chunked, CloseDelimited };

struct BodyFraming {
    BodyKind kind = BodyKind::None;
    uint64_t length = 0;
};

namespace status {
inline constexpr uint16_t Continue = 100;
inline constexpr uint16_t Ok = 200;
inline constexpr uint16_t Created = 201;
inline constexpr uint16_t Accepted = 202;
inline constexpr uint16_t NoContent = 204;
inline constexpr uint16_t MovedPermanently = 301;
inline constexpr uint16_t Found = 302;
inline constexpr uint16_t NotModified = 304;
inline constexpr uint16_t BadRequest = 400;
inline constexpr uint16_t Unauthorized = 401;
inline constexpr uint16_t Forbidden = 403;
inline constexpr uint16_t NotFound = 404;
inline constexpr uint16_t MethodNotAllowed = 405;
inline constexpr uint16_t RequestTimeout = 408;
inline constexpr uint16_t Conflict = 409;
inline constexpr uint16_t PayloadTooLarge = 413;
inline constexpr uint16_t UnsupportedMediaType = 415;
inline constexpr uint16_t ExpectationFailed = 417;
inline constexpr uint16_t TooManyRequests = 429;
inline constexpr uint16_t RequestHeaderFieldsTooLarge = 431;
inline constexpr uint16_t InternalServerError = 500;
inline constexpr uint16_t NotImplemented = 501;
inline constexpr uint16_t BadGateway = 502;
inline constexpr uint16_t ServiceUnavailable = 503;
inline constexpr uint16_t GatewayTimeout = 504;
inline constexpr uint16_t VersionNotSupported = 505;
} // namespace status

constexpr const char* method_name(Method method) noexcept
{
    switch (method) {
    case Method::Get:     return "GET";
    case Method::Head:    return "HEAD";
    case Method::Post:    return "POST";
    case Method::Put:     return "PUT";
    case Method::Patch:   return "PATCH";
    case Method::Delete:  return "DELETE";
    case Method::Options: return "OPTIONS";
    case Method::Other:   return "";
    }
    return "";
}

constexpr const char* version_name(Version version) noexcept
{
    return version == Version::Http10 ? "HTTP/1.0" : "HTTP/1.1";
}

constexpr bool is_bodyless_status(uint16_t code) noexcept
{
    return (code >= 100u && code < 200u) || code == 204u || code == 304u;
}

const char* reason_phrase(uint16_t code) noexcept;

} // namespace cogitor::http
