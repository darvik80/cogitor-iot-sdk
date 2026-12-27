#pragma once

#include <span>

#include "cogitor/hal/stream.hpp"
#include "cogitor/http/client.hpp"
#include "cogitor/ota/downloader.hpp"

namespace cogitor::ota {

/// HTTP GET downloader built on the optional native HTTP/1.1 client.
/// HTTPS requires a configured hal::TlsStream supplied by the caller.
/// Only 200 OK responses are accepted; redirects and non-200 statuses fail.
class HttpDownloader final : public Downloader {
public:
    explicit HttpDownloader(hal::Stream& stream,
                            const http::ClientOptions& opts = {}) noexcept;

    Status fetch(const Url& url, ChunkSink sink,
                 uint64_t& content_length) override;

    DownloadError last_error() const noexcept override { return error_; }

private:
    Status on_chunk(std::span<const uint8_t> data) noexcept;

    hal::Stream& stream_;
    http::Client client_;
    ChunkSink sink_{};
    const http::Response* response_ = nullptr;
    DownloadError error_{};
};

} // namespace cogitor::ota
