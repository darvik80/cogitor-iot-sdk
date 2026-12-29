#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"
#include "cogitor/proto/coap/types.hpp"

namespace cogitor::proto::coap {

/// Copies a resource path into msg.path. A leading '/' and a trailing '?' are tolerated;
/// path bytes are stored without the leading slash.
Status set_path(Message& msg, std::string_view path) noexcept;

/// Copies a raw query string (without '?') into msg.query.
Status set_query(Message& msg, std::string_view query) noexcept;

/// RFC 7252 encoder. msg.payload/msg.payload_len supply the payload bytes.
/// Writes into out; Status::NoMem if the packet does not fit.
Status encode(const Message& msg, std::span<uint8_t> out, size_t& written) noexcept;

/// RFC 7252 decoder. Payload points into datagram and stays valid while it does.
/// Rejects malformed frames; unknown critical options yield Status::Unsupported
/// (and set *unknown_critical when provided).
Status decode(std::span<const uint8_t> datagram, Message& msg,
              bool* unknown_critical = nullptr) noexcept;

} // namespace cogitor::proto::coap
