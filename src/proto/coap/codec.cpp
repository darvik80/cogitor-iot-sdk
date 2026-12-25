#include "cogitor/proto/coap/codec.hpp"

#include <cstring>

namespace cogitor::proto::coap {

namespace {

Status copy_path(Message& msg, std::string_view value) noexcept
{
    if (!value.empty() && value.front() == '/') {
        value.remove_prefix(1);
    }
    while (!value.empty() && value.back() == '/') {
        value.remove_suffix(1);
    }
    for (const char c : value) {
        if (c == '\0') {
            return Status::InvalidArg;
        }
    }
    if (value.size() > COGITOR_COAP_PATH_MAX) {
        return Status::NoMem;
    }
    msg.path_len = static_cast<uint16_t>(value.size());
    if (!value.empty()) {
        std::memcpy(msg.path, value.data(), value.size());
    }
    return Status::Ok;
}

Status copy_query(Message& msg, std::string_view value) noexcept
{
    if (!value.empty() && value.front() == '?') {
        value.remove_prefix(1);
    }
    for (const char c : value) {
        if (c == '\0') {
            return Status::InvalidArg;
        }
    }
    if (value.size() > COGITOR_COAP_QUERY_MAX) {
        return Status::NoMem;
    }
    msg.query_len = static_cast<uint16_t>(value.size());
    if (!value.empty()) {
        std::memcpy(msg.query, value.data(), value.size());
    }
    return Status::Ok;
}

size_t uint_encoded_len(uint32_t value) noexcept
{
    if (value == 0u) {
        return 0;
    }
    if (value <= 0xFFu) {
        return 1;
    }
    if (value <= 0xFFFFu) {
        return 2;
    }
    if (value <= 0xFFFFFFu) {
        return 3;
    }
    return 4;
}

void write_uint(uint8_t* dst, uint32_t value, size_t len) noexcept
{
    for (size_t i = 0; i < len; ++i) {
        dst[len - 1u - i] = static_cast<uint8_t>(value >> (i * 8u));
    }
}

bool parse_uint(const uint8_t* data, size_t len, uint32_t& out) noexcept
{
    if (len > 4u) {
        return false;
    }
    if (len > 1u && data[0] == 0) {
        return false; // RFC 7252 section 3.2: shortest encoding
    }
    uint32_t value = 0;
    for (size_t i = 0; i < len; ++i) {
        value = (value << 8u) | data[i];
    }
    out = value;
    return true;
}

bool is_critical(uint16_t option) noexcept { return (option & 1u) != 0u; }

} // namespace

Status set_path(Message& msg, std::string_view path) noexcept
{
    return copy_path(msg, path);
}

Status set_query(Message& msg, std::string_view query) noexcept
{
    return copy_query(msg, query);
}

Status encode(const Message& msg, std::span<uint8_t> out, size_t& written) noexcept
{
    written = 0;
    if (msg.token_len > sizeof(msg.token)) {
        return Status::InvalidArg;
    }
    if (msg.code == kEmpty) {
        if (msg.token_len != 0 || msg.path_len != 0 || msg.query_len != 0 ||
            msg.payload_len != 0) {
            return Status::InvalidArg;
        }
    }
    if (msg.payload_len > 0 && msg.payload == nullptr) {
        return Status::InvalidArg;
    }
    if (msg.has_block1 && block_szx(msg.block1) == 7u) {
        return Status::InvalidArg;
    }
    if (msg.has_block2 && block_szx(msg.block2) == 7u) {
        return Status::InvalidArg;
    }

    if (out.size() < 4u + msg.token_len) {
        return Status::NoMem;
    }
    out[0] = static_cast<uint8_t>((1u << 6u) |
                                  ((static_cast<uint8_t>(msg.type) & 0x03u) << 4u) |
                                  (msg.token_len & 0x0Fu));
    out[1] = msg.code;
    out[2] = static_cast<uint8_t>(msg.mid >> 8u);
    out[3] = static_cast<uint8_t>(msg.mid);
    if (msg.token_len > 0) {
        std::memcpy(out.data() + 4, msg.token, msg.token_len);
    }
    size_t pos = 4u + msg.token_len;
    uint16_t last_option = 0;

    auto emit_option = [&](uint16_t number, std::span<const uint8_t> value) -> bool {
        if (number < last_option) {
            return false;
        }
        const uint32_t delta = static_cast<uint32_t>(number - last_option);
        last_option = number;
        const uint32_t len = static_cast<uint32_t>(value.size());
        uint32_t dn = 0;
        uint32_t ln = 0;
        uint32_t dext = 0;
        uint32_t lext = 0;
        uint8_t dext_bytes = 0;
        uint8_t lext_bytes = 0;
        if (delta < 13u) {
            dn = delta;
        } else if (delta < 269u) {
            dn = 13u;
            dext = delta - 13u;
            dext_bytes = 1;
        } else if (delta <= 65804u) {
            dn = 14u;
            dext = delta - 269u;
            dext_bytes = 2;
        } else {
            return false;
        }
        if (len < 13u) {
            ln = len;
        } else if (len < 269u) {
            ln = 13u;
            lext = len - 13u;
            lext_bytes = 1;
        } else if (len <= 65804u) {
            ln = 14u;
            lext = len - 269u;
            lext_bytes = 2;
        } else {
            return false;
        }
        const size_t need = 1u + dext_bytes + lext_bytes + value.size();
        if (out.size() - pos < need) {
            return false;
        }
        out[pos++] = static_cast<uint8_t>((dn << 4u) | (ln & 0x0Fu));
        if (dext_bytes == 1u) {
            out[pos++] = static_cast<uint8_t>(dext);
        } else if (dext_bytes == 2u) {
            out[pos++] = static_cast<uint8_t>(dext >> 8u);
            out[pos++] = static_cast<uint8_t>(dext);
        }
        if (lext_bytes == 1u) {
            out[pos++] = static_cast<uint8_t>(lext);
        } else if (lext_bytes == 2u) {
            out[pos++] = static_cast<uint8_t>(lext >> 8u);
            out[pos++] = static_cast<uint8_t>(lext);
        }
        if (!value.empty()) {
            std::memcpy(out.data() + pos, value.data(), value.size());
        }
        pos += value.size();
        return true;
    };

    auto emit_uint_option = [&](uint16_t number, uint32_t value) -> bool {
        uint8_t tmp[4] = {};
        const size_t len = uint_encoded_len(value);
        write_uint(tmp, value, len);
        return emit_option(number, std::span<const uint8_t>(tmp, len));
    };

    if (msg.has_observe) {
        if (!emit_uint_option(kOptObserve, msg.observe)) return Status::NoMem;
    }

    if (msg.path_len > 0) {
        std::string_view path(msg.path, msg.path_len);
        size_t start = 0;
        while (start <= path.size()) {
            size_t slash = path.find('/', start);
            if (slash == std::string_view::npos) {
                slash = path.size();
            }
            const std::string_view segment = path.substr(start, slash - start);
            if (!segment.empty()) {
                if (!emit_option(kOptUriPath,
                                 std::span<const uint8_t>(
                                     reinterpret_cast<const uint8_t*>(segment.data()),
                                     segment.size()))) {
                    return Status::NoMem;
                }
            }
            if (slash == path.size()) {
                break;
            }
            start = slash + 1u;
        }
    }

    if (msg.has_content_format) {
        if (!emit_uint_option(kOptContentFormat, msg.content_format)) return Status::NoMem;
    }

    if (msg.query_len > 0) {
        std::string_view query(msg.query, msg.query_len);
        size_t start = 0;
        while (start <= query.size()) {
            size_t amp = query.find('&', start);
            if (amp == std::string_view::npos) {
                amp = query.size();
            }
            const std::string_view part = query.substr(start, amp - start);
            if (!part.empty()) {
                if (!emit_option(kOptUriQuery,
                                 std::span<const uint8_t>(
                                     reinterpret_cast<const uint8_t*>(part.data()),
                                     part.size()))) {
                    return Status::NoMem;
                }
            }
            if (amp == query.size()) {
                break;
            }
            start = amp + 1u;
        }
    }

    if (msg.has_accept) {
        if (!emit_uint_option(kOptAccept, msg.accept)) return Status::NoMem;
    }
    if (msg.has_block2) {
        if (!emit_uint_option(kOptBlock2, msg.block2)) return Status::NoMem;
    }
    if (msg.has_block1) {
        if (!emit_uint_option(kOptBlock1, msg.block1)) return Status::NoMem;
    }
    if (msg.has_size2) {
        if (!emit_uint_option(kOptSize2, msg.size2)) return Status::NoMem;
    }
    if (msg.has_size1) {
        if (!emit_uint_option(kOptSize1, msg.size1)) return Status::NoMem;
    }

    if (msg.payload_len > 0) {
        if (out.size() - pos < 1u + msg.payload_len) {
            return Status::NoMem;
        }
        out[pos++] = 0xFFu;
        std::memcpy(out.data() + pos, msg.payload, msg.payload_len);
        pos += msg.payload_len;
    }
    written = pos;
    return Status::Ok;
}

Status decode(std::span<const uint8_t> datagram, Message& msg,
              bool* unknown_critical) noexcept
{
    msg = Message{};
    if (unknown_critical != nullptr) {
        *unknown_critical = false;
    }
    if (datagram.size() < 4u) {
        return Status::ParseError;
    }
    const uint8_t b0 = datagram[0];
    if ((b0 >> 6u) != 1u) {
        return Status::ParseError;
    }
    const uint8_t type_bits = static_cast<uint8_t>((b0 >> 4u) & 0x03u);
    const uint8_t tkl = static_cast<uint8_t>(b0 & 0x0Fu);
    if (tkl > 8u || datagram.size() < 4u + tkl) {
        return Status::ParseError;
    }
    msg.type = static_cast<Type>(type_bits);
    msg.code = datagram[1];
    msg.mid = static_cast<uint16_t>((static_cast<uint16_t>(datagram[2]) << 8u) |
                                    datagram[3]);
    msg.token_len = tkl;
    if (tkl > 0) {
        std::memcpy(msg.token, datagram.data() + 4, tkl);
    }
    size_t pos = 4u + tkl;

    if (msg.type == Type::Rst && msg.code != kEmpty) {
        return Status::ParseError;
    }
    if (msg.code == kEmpty) {
        if (tkl != 0 || pos != datagram.size()) {
            return Status::ParseError;
        }
        return Status::Ok;
    }

    uint16_t last_option = 0;
    while (pos < datagram.size()) {
        const uint8_t b = datagram[pos++];
        if (b == 0xFFu) {
            if (pos >= datagram.size()) {
                return Status::ParseError;
            }
            const size_t payload_len = datagram.size() - pos;
            if (payload_len > 0xFFFFu) {
                return Status::ParseError;
            }
            msg.payload = datagram.data() + pos;
            msg.payload_len = static_cast<uint16_t>(payload_len);
            return Status::Ok;
        }
        uint32_t delta = static_cast<uint32_t>(b >> 4u);
        uint32_t len = static_cast<uint32_t>(b & 0x0Fu);
        if (delta == 15u || len == 15u) {
            return Status::ParseError;
        }
        if (delta == 13u) {
            if (pos >= datagram.size()) return Status::ParseError;
            delta = static_cast<uint32_t>(datagram[pos++]) + 13u;
        } else if (delta == 14u) {
            if (datagram.size() - pos < 2u) return Status::ParseError;
            delta = (((static_cast<uint32_t>(datagram[pos]) << 8u) |
                      static_cast<uint32_t>(datagram[pos + 1u])) + 269u);
            pos += 2u;
        }
        if (len == 13u) {
            if (pos >= datagram.size()) return Status::ParseError;
            len = static_cast<uint32_t>(datagram[pos++]) + 13u;
        } else if (len == 14u) {
            if (datagram.size() - pos < 2u) return Status::ParseError;
            len = (((static_cast<uint32_t>(datagram[pos]) << 8u) |
                    static_cast<uint32_t>(datagram[pos + 1u])) + 269u);
            pos += 2u;
        }
        const uint32_t option32 = static_cast<uint32_t>(last_option) + delta;
        if (option32 > 0xFFFFu) {
            return Status::ParseError;
        }
        const uint16_t option = static_cast<uint16_t>(option32);
        last_option = option;
        if (datagram.size() - pos < len) {
            return Status::ParseError;
        }
        const uint8_t* value = datagram.data() + pos;
        uint32_t number_value = 0;

        switch (option) {
        case kOptObserve:
            if (msg.has_observe || !parse_uint(value, len, number_value) ||
                len > 3u) {
                return Status::ParseError;
            }
            msg.has_observe = true;
            msg.observe = number_value;
            break;
        case kOptUriPath: {
            if (msg.path_len > 0) {
                if (msg.path_len >= COGITOR_COAP_PATH_MAX) return Status::ParseError;
                msg.path[msg.path_len++] = '/';
            }
            if (len > static_cast<uint32_t>(COGITOR_COAP_PATH_MAX) - msg.path_len) {
                return Status::ParseError;
            }
            for (uint32_t i = 0; i < len; ++i) {
                if (value[i] == 0) return Status::ParseError;
                msg.path[msg.path_len++] = static_cast<char>(value[i]);
            }
            break;
        }
        case kOptContentFormat:
            if (msg.has_content_format || len > 2u ||
                !parse_uint(value, len, number_value)) {
                return Status::ParseError;
            }
            msg.has_content_format = true;
            msg.content_format = static_cast<uint16_t>(number_value);
            break;
        case kOptUriQuery: {
            if (msg.query_len > 0) {
                if (msg.query_len >= COGITOR_COAP_QUERY_MAX) return Status::ParseError;
                msg.query[msg.query_len++] = '&';
            }
            if (len > static_cast<uint32_t>(COGITOR_COAP_QUERY_MAX) - msg.query_len) {
                return Status::ParseError;
            }
            for (uint32_t i = 0; i < len; ++i) {
                if (value[i] == 0) return Status::ParseError;
                msg.query[msg.query_len++] = static_cast<char>(value[i]);
            }
            break;
        }
        case kOptAccept:
            if (msg.has_accept || len > 2u || !parse_uint(value, len, number_value)) {
                return Status::ParseError;
            }
            msg.has_accept = true;
            msg.accept = static_cast<uint16_t>(number_value);
            break;
        case kOptBlock2:
            if (msg.has_block2 || len > 3u || !parse_uint(value, len, number_value) ||
                block_szx(number_value) == 7u) {
                return Status::ParseError;
            }
            msg.has_block2 = true;
            msg.block2 = number_value;
            break;
        case kOptBlock1:
            if (msg.has_block1 || len > 3u || !parse_uint(value, len, number_value) ||
                block_szx(number_value) == 7u) {
                return Status::ParseError;
            }
            msg.has_block1 = true;
            msg.block1 = number_value;
            break;
        case kOptSize2:
            if (msg.has_size2 || len > 4u || !parse_uint(value, len, number_value)) {
                return Status::ParseError;
            }
            msg.has_size2 = true;
            msg.size2 = number_value;
            break;
        case kOptSize1:
            if (msg.has_size1 || len > 4u || !parse_uint(value, len, number_value)) {
                return Status::ParseError;
            }
            msg.has_size1 = true;
            msg.size1 = number_value;
            break;
        default:
            if (is_critical(option)) {
                if (unknown_critical != nullptr) {
                    *unknown_critical = true;
                }
                return Status::Unsupported;
            }
            break;
        }
        pos += len;
    }
    return Status::Ok;
}

} // namespace cogitor::proto::coap
