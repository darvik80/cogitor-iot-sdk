#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/result.hpp"

namespace cogitor::hal {

/// Key-value storage for credentials and configuration.
class Storage {
public:
    virtual ~Storage() = default;

    /// Ok + stored size; NoMem if dst is too small; NotFound if key is absent.
    virtual Result<size_t> get(std::string_view key, std::span<uint8_t> dst) = 0;
    virtual Status set(std::string_view key, std::span<const uint8_t> value) = 0;
    virtual Status erase(std::string_view key) = 0;
    virtual Status commit() = 0;
};

} // namespace cogitor::hal
