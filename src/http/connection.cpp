#include "cogitor/http/connection.hpp"

#include <algorithm>
#include <cstring>

namespace cogitor::http {

Connection::Connection(hal::Stream& stream) noexcept : stream_(stream) {}

void Connection::reset() noexcept
{
    pos_ = 0;
    len_ = 0;
    consumed_ = 0;
}

Status Connection::fill(uint32_t timeout_ms) noexcept
{
    if (pos_ < len_) {
        return Status::Ok;
    }
    const Result<size_t> result =
        stream_.read(std::span<uint8_t>(rx_, sizeof(rx_)), timeout_ms);
    if (!result.ok()) {
        return result.status();
    }
    if (result.value() == 0) {
        return Status::Timeout;
    }
    pos_ = 0;
    len_ = result.value();
    return Status::Ok;
}

Status Connection::read_byte(uint8_t& out, uint32_t timeout_ms) noexcept
{
    if (pos_ == len_) {
        const Status st = fill(timeout_ms);
        if (st != Status::Ok) {
            return st;
        }
    }
    out = rx_[pos_++];
    ++consumed_;
    return Status::Ok;
}

Result<size_t> Connection::read_some(std::span<uint8_t> dst, uint32_t timeout_ms) noexcept
{
    if (dst.empty()) {
        return size_t{0};
    }
    if (pos_ < len_) {
        const size_t n = std::min(dst.size(), len_ - pos_);
        std::memcpy(dst.data(), rx_ + pos_, n);
        pos_ += n;
        consumed_ += n;
        return n;
    }
    const Result<size_t> result = stream_.read(dst, timeout_ms);
    if (!result.ok()) {
        return result.status();
    }
    if (result.value() == 0) {
        return Status::Timeout;
    }
    consumed_ += result.value();
    return result.value();
}

Status Connection::read_exact(std::span<uint8_t> dst, uint32_t timeout_ms) noexcept
{
    while (!dst.empty()) {
        const Result<size_t> result = read_some(dst, timeout_ms);
        if (!result.ok()) {
            return result.status();
        }
        dst = dst.subspan(result.value());
    }
    return Status::Ok;
}

Status Connection::read_line(std::span<char> dst, size_t& len,
                             uint32_t timeout_ms) noexcept
{
    len = 0;
    bool saw_cr = false;
    for (;;) {
        uint8_t byte = 0;
        const Status st = read_byte(byte, timeout_ms);
        if (st != Status::Ok) {
            return st;
        }
        if (saw_cr) {
            if (byte != '\n') {
                return Status::ParseError;
            }
            return Status::Ok;
        }
        if (byte == '\r') {
            saw_cr = true;
            continue;
        }
        if (byte == '\n') {
            return Status::ParseError;
        }
        if (len == dst.size()) {
            return Status::Full;
        }
        dst[len++] = static_cast<char>(byte);
    }
}

Status Connection::write(std::span<const uint8_t> data) noexcept
{
    if (data.empty()) {
        return Status::Ok;
    }
    if (!stream_.is_open()) {
        return Status::Closed;
    }
    return stream_.write(data) ? Status::Ok : Status::IoError;
}

Status Connection::write_text(std::string_view text) noexcept
{
    if (text.empty()) {
        return Status::Ok;
    }
    return write(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(text.data()), text.size()));
}

} // namespace cogitor::http
