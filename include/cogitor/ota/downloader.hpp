#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/ota/manifest.hpp"

namespace cogitor::ota {

/// Streaming firmware body callback. Returning non-Ok aborts the transfer.
using ChunkSink = function_ref<Status(std::span<const uint8_t>)>;

/// Transport abstraction for fetching a firmware URL.
class Downloader {
public:
    virtual ~Downloader() = default;

    /// Streams the URL body through sink. On success content_length is the
    /// declared length or 0 when the response does not provide one. On failure
    /// content_length is 0.
    virtual Status fetch(const Url& url, ChunkSink sink,
                         uint64_t& content_length) = 0;
};

} // namespace cogitor::ota
