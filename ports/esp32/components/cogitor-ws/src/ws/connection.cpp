#include "cogitor/ws/connection.hpp"

#include <algorithm>
#include <cstring>

#include "cogitor/hal/system.hpp"
#include "ws_internal.hpp"

namespace cogitor::ws {

namespace {

std::span<const uint8_t> bytes_of(std::string_view text) noexcept
{
    return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()),
                                    text.size());
}

} // namespace

Connection::Connection(http::Connection& connection, Role role,
                       uint32_t io_timeout_ms) noexcept
    : conn_(connection), role_(role), io_timeout_ms_(io_timeout_ms)
{
}

void Connection::reset() noexcept
{
    message_size_ = 0;
    fragment_active_ = false;
    fragment_opcode_ = Opcode::Text;
    close_sent_ = false;
    close_received_ = false;
    failed_ = false;
    close_code_ = close_code::NoStatus;
    close_reason_.clear();
    failure_ = Status::Ok;
}

Status Connection::transport_fail(Status status) noexcept
{
    if (!failed_) {
        failed_ = true;
        failure_ = status;
        conn_.stream().close();
    }
    return status;
}

Status Connection::protocol_error(uint16_t code, Status result) noexcept
{
    if (!failed_) {
        if (!close_sent_ && !close_received_) {
            (void)write_close_raw(true, code, {});
        }
        failed_ = true;
        failure_ = result;
        conn_.stream().close();
    }
    return result;
}

Status Connection::write_frame(Opcode opcode, bool fin,
                               std::span<const uint8_t> payload) noexcept
{
    if (is_control(opcode) && (!fin || payload.size() > 125u)) {
        return Status::InvalidArg;
    }
    if (!conn_.stream().is_open()) {
        return Status::Closed;
    }
    const bool masked = role_ == Role::Client;
    uint8_t key[4] = {};
    if (masked && !hal::random(std::span<uint8_t>(key, sizeof(key)))) {
        return Status::IoError;
    }

    uint8_t header[14] = {};
    size_t header_len = 0;
    header[header_len++] =
        static_cast<uint8_t>((fin ? 0x80u : 0x00u) | static_cast<uint8_t>(opcode));
    const uint8_t mask_bit = masked ? 0x80u : 0x00u;
    const uint64_t length = payload.size();
    if (length <= 125u) {
        header[header_len++] = static_cast<uint8_t>(mask_bit | length);
    } else if (length <= 65535u) {
        header[header_len++] = static_cast<uint8_t>(mask_bit | 126u);
        header[header_len++] = static_cast<uint8_t>((length >> 8u) & 0xFFu);
        header[header_len++] = static_cast<uint8_t>(length & 0xFFu);
    } else {
        header[header_len++] = static_cast<uint8_t>(mask_bit | 127u);
        for (size_t i = 0; i < 8u; ++i) {
            header[header_len++] =
                static_cast<uint8_t>((length >> ((7u - i) * 8u)) & 0xFFu);
        }
    }
    if (masked) {
        std::memcpy(header + header_len, key, sizeof(key));
        header_len += sizeof(key);
    }
    Status st = conn_.write(std::span<const uint8_t>(header, header_len));
    if (st != Status::Ok) {
        return st;
    }
    if (payload.empty()) {
        return Status::Ok;
    }
    if (!masked) {
        return conn_.write(payload);
    }
    uint8_t buffer[256] = {};
    size_t offset = 0;
    while (offset < payload.size()) {
        const size_t chunk = std::min(payload.size() - offset, sizeof(buffer));
        for (size_t i = 0; i < chunk; ++i) {
            buffer[i] = static_cast<uint8_t>(payload[offset + i] ^
                                             key[(offset + i) & 3u]);
        }
        st = conn_.write(std::span<const uint8_t>(buffer, chunk));
        if (st != Status::Ok) {
            return st;
        }
        offset += chunk;
    }
    return Status::Ok;
}

Status Connection::write_close_raw(bool include_code, uint16_t code,
                                   std::string_view reason) noexcept
{
    uint8_t payload[kMaxCloseReason + 2u] = {};
    size_t len = 0;
    if (include_code) {
        payload[len++] = static_cast<uint8_t>((code >> 8u) & 0xFFu);
        payload[len++] = static_cast<uint8_t>(code & 0xFFu);
        if (!reason.empty()) {
            std::memcpy(payload + len, reason.data(), reason.size());
            len += reason.size();
        }
    }
    return write_frame(Opcode::Close, true,
                       std::span<const uint8_t>(payload, len));
}

Status Connection::send_text(std::string_view text) noexcept
{
    if (failed_ || close_sent_ || close_received_) {
        return Status::Closed;
    }
    if (!detail::is_valid_utf8(text)) {
        return Status::InvalidArg;
    }
    const Status st = write_frame(Opcode::Text, true, bytes_of(text));
    return st == Status::Ok ? Status::Ok : transport_fail(st);
}

Status Connection::send_binary(std::span<const uint8_t> payload) noexcept
{
    if (failed_ || close_sent_ || close_received_) {
        return Status::Closed;
    }
    const Status st = write_frame(Opcode::Binary, true, payload);
    return st == Status::Ok ? Status::Ok : transport_fail(st);
}

Status Connection::send_ping(std::span<const uint8_t> payload) noexcept
{
    if (failed_ || close_sent_ || close_received_) {
        return Status::Closed;
    }
    if (payload.size() > 125u) {
        return Status::InvalidArg;
    }
    const Status st = write_frame(Opcode::Ping, true, payload);
    return st == Status::Ok ? Status::Ok : transport_fail(st);
}

Status Connection::send_pong(std::span<const uint8_t> payload) noexcept
{
    if (failed_ || close_sent_ || close_received_) {
        return Status::Closed;
    }
    if (payload.size() > 125u) {
        return Status::InvalidArg;
    }
    const Status st = write_frame(Opcode::Pong, true, payload);
    return st == Status::Ok ? Status::Ok : transport_fail(st);
}

Status Connection::send_close(uint16_t code, std::string_view reason) noexcept
{
    if (failed_ || close_sent_ || close_received_) {
        return Status::Closed;
    }
    if (!is_valid_close_code(code)) {
        return Status::InvalidArg;
    }
    if (reason.size() > kMaxCloseReason) {
        return Status::InvalidArg;
    }
    if (reason.size() > close_reason_.capacity) {
        return Status::Full;
    }
    if (!detail::is_valid_utf8(reason)) {
        return Status::InvalidArg;
    }
    const Status st = write_close_raw(true, code, reason);
    if (st != Status::Ok) {
        return transport_fail(st);
    }
    close_sent_ = true;
    close_code_ = code;
    (void)close_reason_.assign(reason);
    return Status::Ok;
}

Status Connection::send_close_empty() noexcept
{
    if (failed_ || close_sent_ || close_received_) {
        return Status::Closed;
    }
    const Status st = write_close_raw(false, 0, {});
    if (st != Status::Ok) {
        return transport_fail(st);
    }
    close_sent_ = true;
    close_code_ = close_code::NoStatus;
    close_reason_.clear();
    return Status::Ok;
}

Status Connection::read_header(Header& header, uint32_t timeout_ms) noexcept
{
    uint8_t b0 = 0;
    Result<size_t> first = conn_.read_some(std::span<uint8_t>(&b0, 1u), timeout_ms);
    if (!first.ok()) {
        if (first.status() == Status::Timeout) {
            return Status::Timeout;
        }
        return transport_fail(first.status());
    }
    uint8_t head_rest[1] = {};
    Status st = conn_.read_exact(std::span<uint8_t>(head_rest, 1u), timeout_ms);
    if (st != Status::Ok) {
        return transport_fail(st == Status::Ok ? Status::IoError : st);
    }
    const uint8_t b1 = head_rest[0];
    if ((b0 & 0x70u) != 0u) {
        return protocol_error(close_code::ProtocolError, Status::ParseError);
    }
    const uint8_t raw_opcode = b0 & 0x0Fu;
    if (!is_known_opcode(raw_opcode)) {
        return protocol_error(close_code::ProtocolError, Status::ParseError);
    }
    header.opcode = static_cast<Opcode>(raw_opcode);
    header.fin = (b0 & 0x80u) != 0u;
    header.masked = (b1 & 0x80u) != 0u;
    if (header.masked != (role_ == Role::Server)) {
        return protocol_error(close_code::ProtocolError, Status::ParseError);
    }
    const uint8_t len7 = b1 & 0x7Fu;
    if (is_control(header.opcode)) {
        if (!header.fin || len7 > 125u) {
            return protocol_error(close_code::ProtocolError, Status::ParseError);
        }
    }
    if (len7 <= 125u) {
        header.length = len7;
    } else if (len7 == 126u) {
        uint8_t ext[2] = {};
        st = conn_.read_exact(std::span<uint8_t>(ext, sizeof(ext)), timeout_ms);
        if (st != Status::Ok) {
            return transport_fail(st);
        }
        header.length = (static_cast<uint64_t>(ext[0]) << 8u) | ext[1];
        if (header.length < 126u) {
            return protocol_error(close_code::ProtocolError, Status::ParseError);
        }
    } else {
        uint8_t ext[8] = {};
        st = conn_.read_exact(std::span<uint8_t>(ext, sizeof(ext)), timeout_ms);
        if (st != Status::Ok) {
            return transport_fail(st);
        }
        if ((ext[0] & 0x80u) != 0u) {
            return protocol_error(close_code::ProtocolError, Status::ParseError);
        }
        uint64_t length = 0;
        for (uint8_t byte : ext) {
            length = (length << 8u) | byte;
        }
        if (length < 65536u) {
            return protocol_error(close_code::ProtocolError, Status::ParseError);
        }
        header.length = length;
    }
    if (header.masked) {
        st = conn_.read_exact(std::span<uint8_t>(header.mask, sizeof(header.mask)),
                              timeout_ms);
        if (st != Status::Ok) {
            return transport_fail(st);
        }
    }
    return Status::Ok;
}

Status Connection::read_payload(Header& header, std::span<uint8_t> dst,
                                uint32_t timeout_ms) noexcept
{
    if (header.length == 0u) {
        return Status::Ok;
    }
    const Status st = conn_.read_exact(dst.first(static_cast<size_t>(header.length)),
                                       timeout_ms);
    if (st != Status::Ok) {
        return transport_fail(st);
    }
    if (header.masked) {
        for (size_t i = 0; i < dst.size(); ++i) {
            dst[i] = static_cast<uint8_t>(dst[i] ^ header.mask[i & 3u]);
        }
    }
    return Status::Ok;
}

Status Connection::finish_message(Opcode opcode, MessageView& out) noexcept
{
    if (opcode == Opcode::Text &&
        !detail::is_valid_utf8(std::span<const uint8_t>(message_, message_size_))) {
        return protocol_error(close_code::InvalidPayload, Status::ParseError);
    }
    out.opcode = opcode;
    out.payload = std::span<const uint8_t>(message_, message_size_);
    message_size_ = 0;
    fragment_active_ = false;
    fragment_opcode_ = Opcode::Text;
    return Status::Ok;
}

Status Connection::handle_close_control(std::span<const uint8_t> payload) noexcept
{
    if (payload.size() == 1u) {
        return protocol_error(close_code::ProtocolError, Status::ParseError);
    }
    uint16_t code = close_code::NoStatus;
    std::string_view reason;
    if (payload.size() >= 2u) {
        code = static_cast<uint16_t>((static_cast<uint16_t>(payload[0]) << 8u) |
                                     payload[1]);
        if (!is_valid_close_code(code)) {
            return protocol_error(close_code::ProtocolError, Status::ParseError);
        }
        reason = std::string_view(reinterpret_cast<const char*>(payload.data() + 2u),
                                  payload.size() - 2u);
        if (!detail::is_valid_utf8(reason)) {
            return protocol_error(close_code::InvalidPayload, Status::ParseError);
        }
    }
    close_received_ = true;
    close_code_ = code;
    (void)close_reason_.assign(
        reason.substr(0, std::min(reason.size(), close_reason_.capacity)));
    if (!close_sent_) {
        const Status st =
            payload.size() >= 2u
                ? write_close_raw(true, code,
                                  reason.substr(0, std::min(reason.size(),
                                                            kMaxCloseReason)))
                : write_close_raw(false, 0, {});
        close_sent_ = true;
        if (st != Status::Ok) {
            failed_ = true;
            failure_ = st;
        }
    }
    conn_.stream().close();
    return Status::Closed;
}

Status Connection::receive(MessageView& out) noexcept
{
    return receive(out, io_timeout_ms_);
}

Status Connection::receive(MessageView& out, uint32_t timeout_ms) noexcept
{
    out = MessageView{};
    if (failed_) {
        return failure_ != Status::Ok ? failure_ : Status::Closed;
    }
    if (close_received_) {
        return Status::Closed;
    }
    for (;;) {
        Header header;
        const Status hs = read_header(header, timeout_ms);
        if (hs != Status::Ok) {
            return hs;
        }
        if (is_control(header.opcode)) {
            uint8_t control[125] = {};
            const Status ps = read_payload(
                header, std::span<uint8_t>(control, static_cast<size_t>(header.length)),
                timeout_ms);
            if (ps != Status::Ok) {
                return ps;
            }
            if (header.opcode == Opcode::Ping) {
                if (!close_sent_) {
                    const Status pong = write_frame(
                        Opcode::Pong, true,
                        std::span<const uint8_t>(control,
                                                 static_cast<size_t>(header.length)));
                    if (pong != Status::Ok) {
                        return transport_fail(pong);
                    }
                }
                continue;
            }
            if (header.opcode == Opcode::Pong) {
                continue;
            }
            return handle_close_control(
                std::span<const uint8_t>(control, static_cast<size_t>(header.length)));
        }

        if (header.opcode == Opcode::Continuation) {
            if (!fragment_active_) {
                return protocol_error(close_code::ProtocolError, Status::ParseError);
            }
        } else if (fragment_active_) {
            return protocol_error(close_code::ProtocolError, Status::ParseError);
        }
        if (header.length > COGITOR_WS_MAX_MESSAGE ||
            header.length > COGITOR_WS_MAX_MESSAGE - message_size_) {
            return protocol_error(close_code::MessageTooBig, Status::Full);
        }
        const size_t offset = message_size_;
        const size_t chunk = static_cast<size_t>(header.length);
        const Status ps = read_payload(
            header, std::span<uint8_t>(message_ + offset, chunk), timeout_ms);
        if (ps != Status::Ok) {
            return ps;
        }
        message_size_ += chunk;
        const Opcode message_opcode = header.opcode == Opcode::Continuation
                                          ? fragment_opcode_
                                          : header.opcode;
        if (!header.fin) {
            if (header.opcode != Opcode::Continuation) {
                fragment_active_ = true;
                fragment_opcode_ = header.opcode;
            }
            continue;
        }
        return finish_message(message_opcode, out);
    }
}

} // namespace cogitor::ws
