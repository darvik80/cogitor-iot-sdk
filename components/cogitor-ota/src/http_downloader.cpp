#include "cogitor/ota/http_downloader.hpp"

#include <cstring>

namespace cogitor::ota {

namespace {

bool parse_decimal_u64(std::string_view text, uint64_t& out) noexcept
{
    if (text.empty()) {
        return false;
    }
    uint64_t value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (value > (UINT64_MAX - digit) / 10u) {
            return false;
        }
        value = value * 10u + digit;
    }
    out = value;
    return true;
}

} // namespace

HttpDownloader::HttpDownloader(hal::Stream& stream,
                               const http::ClientOptions& opts) noexcept
    : stream_(stream), client_(stream, opts)
{
}

Status HttpDownloader::on_chunk(std::span<const uint8_t> data) noexcept
{
    if (response_ == nullptr) {
        return Status::InvalidArg;
    }
    if (response_->status != http::status::Ok) {
        // A body the server should not have sent is refused here, so the status is
        // recorded on the way out rather than after request() returns.
        error_.http_status = response_->status;
        return Status::IoError;
    }
    if (!sink_) {
        return Status::InvalidArg;
    }
    return sink_(data);
}

Status HttpDownloader::fetch(const Url& url, ChunkSink sink,
                             uint64_t& content_length)
{
    content_length = 0;
    error_ = {};
    if (!sink) {
        return Status::InvalidArg;
    }
    if (url.host.empty() || url.port == 0u || url.target.empty()) {
        return Status::InvalidArg;
    }

    http::Request request;
    request.method = http::Method::Get;
    Status st = request.set_target(url.target.view());
    if (st != Status::Ok) {
        return st;
    }

    char host_buf[COGITOR_HTTP_HOST_MAX + 16];
    size_t host_len = 0;
    if (url.ipv6) {
        host_buf[host_len++] = '[';
    }
    std::memcpy(host_buf + host_len, url.host.c_str(), url.host.size());
    host_len += url.host.size();
    if (url.ipv6) {
        host_buf[host_len++] = ']';
    }
    if (url.port != url.default_port()) {
        host_buf[host_len++] = ':';
        char digits[5];
        size_t n = 0;
        uint16_t value = url.port;
        do {
            digits[n++] = static_cast<char>('0' + (value % 10u));
            value = static_cast<uint16_t>(value / 10u);
        } while (value != 0u);
        while (n > 0u) {
            host_buf[host_len++] = digits[--n];
        }
    }
    st = request.headers.set("Host", std::string_view(host_buf, host_len));
    if (st != Status::Ok) {
        return st;
    }

    http::Response response;
    sink_ = sink;
    response_ = &response;
    st = client_.request(url.host.view(), url.port, request, response,
                         cogitor::bind<&HttpDownloader::on_chunk>(this));
    sink_ = {};
    response_ = nullptr;
    if (st != Status::Ok) {
        // Unknown after a successful connect: the break happened mid-transfer.
        error_.link = stream_.open_failure();
        return st;
    }
    if (response.status != http::status::Ok) {
        error_.http_status = response.status;
        return Status::IoError;
    }

    std::string_view declared;
    if (response.headers.get("content-length", declared)) {
        uint64_t value = 0;
        if (!parse_decimal_u64(declared, value)) {
            return Status::ParseError;
        }
        content_length = value;
    }
    return Status::Ok;
}

} // namespace cogitor::ota
