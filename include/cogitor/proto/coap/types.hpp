#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"

namespace cogitor::proto::coap {

enum class Type : uint8_t { Con = 0, Non = 1, Ack = 2, Rst = 3 };

constexpr uint8_t make_code(uint8_t cls, uint8_t detail) noexcept
{
    return static_cast<uint8_t>(((cls & 0x07u) << 5u) | (detail & 0x1Fu));
}

constexpr uint8_t code_class(uint8_t code) noexcept { return static_cast<uint8_t>(code >> 5u); }
constexpr uint8_t code_detail(uint8_t code) noexcept { return static_cast<uint8_t>(code & 0x1Fu); }
constexpr bool code_is_success(uint8_t code) noexcept { return code_class(code) == 2u; }
constexpr bool code_is_error(uint8_t code) noexcept { return code_class(code) >= 4u; }
constexpr bool code_is_empty(uint8_t code) noexcept { return code == 0u; }

constexpr uint8_t kEmpty = make_code(0, 0);
constexpr uint8_t kGet = make_code(0, 1);
constexpr uint8_t kPost = make_code(0, 2);
constexpr uint8_t kPut = make_code(0, 3);
constexpr uint8_t kDelete = make_code(0, 4);

constexpr uint8_t kCreated = make_code(2, 1);
constexpr uint8_t kDeleted = make_code(2, 2);
constexpr uint8_t kValid = make_code(2, 3);
constexpr uint8_t kChanged = make_code(2, 4);
constexpr uint8_t kContent = make_code(2, 5);
constexpr uint8_t kContinue = make_code(2, 31);

constexpr uint8_t kBadRequest = make_code(4, 0);
constexpr uint8_t kBadOption = make_code(4, 2);
constexpr uint8_t kForbidden = make_code(4, 3);
constexpr uint8_t kNotFound = make_code(4, 4);
constexpr uint8_t kMethodNotAllowed = make_code(4, 5);
constexpr uint8_t kNotAcceptable = make_code(4, 6);
constexpr uint8_t kRequestEntityIncomplete = make_code(4, 8);
constexpr uint8_t kRequestEntityTooLarge = make_code(4, 13);

constexpr uint8_t kInternalServerError = make_code(5, 0);
constexpr uint8_t kNotImplemented = make_code(5, 1);
constexpr uint8_t kServiceUnavailable = make_code(5, 3);

// RFC 7252 / 7641 / 7959 option numbers.
constexpr uint16_t kOptObserve = 6;
constexpr uint16_t kOptUriPath = 11;
constexpr uint16_t kOptContentFormat = 12;
constexpr uint16_t kOptUriQuery = 15;
constexpr uint16_t kOptAccept = 17;
constexpr uint16_t kOptBlock2 = 23;
constexpr uint16_t kOptBlock1 = 27;
constexpr uint16_t kOptSize2 = 28;
constexpr uint16_t kOptSize1 = 60;

constexpr uint16_t kFormatTextPlain = 0;
constexpr uint16_t kFormatJson = 50;
constexpr uint16_t kFormatCbor = 60;

constexpr uint32_t make_block(uint32_t num, bool more, uint8_t szx) noexcept
{
    return ((num & 0xFFFFFu) << 4u) | (more ? 0x08u : 0u) | (szx & 0x07u);
}
constexpr uint32_t block_num(uint32_t value) noexcept { return value >> 4u; }
constexpr bool block_more(uint32_t value) noexcept { return (value & 0x08u) != 0u; }
constexpr uint8_t block_szx(uint32_t value) noexcept { return static_cast<uint8_t>(value & 0x07u); }
constexpr size_t block_size(uint8_t szx) noexcept { return size_t{1} << (szx + 4u); }

struct Message {
    Type type = Type::Con;
    uint8_t code = kEmpty;
    uint16_t mid = 0;
    uint8_t token[8] = {};
    uint8_t token_len = 0;

    bool has_observe = false;
    uint32_t observe = 0;
    bool has_content_format = false;
    uint16_t content_format = 0;
    bool has_accept = false;
    uint16_t accept = 0;
    bool has_block1 = false;
    uint32_t block1 = 0;
    bool has_block2 = false;
    uint32_t block2 = 0;
    bool has_size1 = false;
    uint32_t size1 = 0;
    bool has_size2 = false;
    uint32_t size2 = 0;

    uint16_t path_len = 0;
    char path[COGITOR_COAP_PATH_MAX] = {};
    uint16_t query_len = 0;
    char query[COGITOR_COAP_QUERY_MAX] = {};

    const uint8_t* payload = nullptr;
    uint16_t payload_len = 0;

    std::string_view path_view() const noexcept { return {path, path_len}; }
    std::string_view query_view() const noexcept { return {query, query_len}; }
    std::span<const uint8_t> payload_view() const noexcept
    {
        return payload != nullptr ? std::span<const uint8_t>(payload, payload_len)
                                  : std::span<const uint8_t>{};
    }
};

} // namespace cogitor::proto::coap
