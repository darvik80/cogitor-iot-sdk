#pragma once

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/result.hpp"
#include "cogitor/hal/block_device.hpp"

namespace cogitor::fs::detail {

inline Status validate_path(std::string_view path, bool allow_root) noexcept
{
    if (path.empty() || path.size() >= COGITOR_FS_PATH_MAX || path.front() != '/') {
        return Status::InvalidArg;
    }
    if (path == "/") {
        return allow_root ? Status::Ok : Status::InvalidArg;
    }
    if (path.back() == '/') {
        return Status::InvalidArg;
    }
    size_t seg_start = 1;
    while (seg_start <= path.size()) {
        size_t seg_end = path.find('/', seg_start);
        if (seg_end == std::string_view::npos) {
            seg_end = path.size();
        }
        const std::string_view seg = path.substr(seg_start, seg_end - seg_start);
        if (seg.empty() || seg == "." || seg == "..") {
            return Status::InvalidArg;
        }
        if (seg_end == path.size()) {
            break;
        }
        seg_start = seg_end + 1;
    }
    return Status::Ok;
}

inline size_t copy_path(std::string_view path, char* dst, size_t cap) noexcept
{
    const size_t n = std::min(path.size(), cap - 1u);
    std::memcpy(dst, path.data(), n);
    dst[n] = '\0';
    return n;
}

inline std::string_view parent_path(std::string_view path) noexcept
{
    if (path.size() <= 1) {
        return {};
    }
    const size_t slash = path.rfind('/');
    if (slash == 0) {
        return "/";
    }
    return path.substr(0, slash);
}

inline std::string_view base_name(std::string_view path) noexcept
{
    const size_t slash = path.rfind('/');
    if (slash == std::string_view::npos) {
        return path;
    }
    return path.substr(slash + 1);
}

/// True when the first erase block contains only 0xFF (fresh or erased media).
inline Result<bool> first_block_blank(hal::BlockDevice& medium, uint32_t erase_size)
{
    const hal::BlockDeviceInfo info = medium.info();
    if (info.capacity == 0u || erase_size == 0u) {
        return false;
    }
    const uint64_t check = std::min<uint64_t>(erase_size, info.capacity);
    uint8_t buf[256];
    uint64_t pos = 0;
    while (pos < check) {
        const size_t chunk = static_cast<size_t>(std::min<uint64_t>(sizeof(buf), check - pos));
        const Status st = medium.read(pos, std::span<uint8_t>(buf, chunk));
        if (st != Status::Ok) {
            return st;
        }
        for (size_t i = 0; i < chunk; ++i) {
            if (buf[i] != 0xFFu) {
                return false;
            }
        }
        pos += chunk;
    }
    return true;
}

} // namespace cogitor::fs::detail
