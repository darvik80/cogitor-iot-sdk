#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "cogitor/core/result.hpp"
#include "cogitor/http/connection.hpp"
#include "cogitor/http/headers.hpp"
#include "cogitor/http/types.hpp"

namespace cogitor::http::detail {

bool ascii_iequals(std::string_view a, std::string_view b) noexcept;
bool is_token(std::string_view value) noexcept;
bool is_field_value(std::string_view value) noexcept;
bool is_reason_phrase(std::string_view value) noexcept;
bool is_valid_target(std::string_view target) noexcept;
bool is_valid_route_path(std::string_view path) noexcept;

/// Parses "name: value" without accepting obs-fold or whitespace before ':'.
Status validate_header_line(std::string_view line, std::string_view& name,
                            std::string_view& value) noexcept;

Status write_request_line(Connection& conn, std::string_view method,
                          std::string_view target, Version version) noexcept;
Status write_status_line(Connection& conn, Version version, uint16_t code,
                         std::string_view reason) noexcept;
Status write_header(Connection& conn, std::string_view name,
                    std::string_view value) noexcept;
void format_u64(uint64_t value, char* out, size_t& len) noexcept;
Status write_content_length(Connection& conn, uint64_t value) noexcept;
bool has_header_token(const Headers& headers, std::string_view name,
                      std::string_view token) noexcept;

} // namespace cogitor::http::detail
