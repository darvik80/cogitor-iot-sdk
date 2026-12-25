#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/config.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/result.hpp"

namespace cogitor::fs {

using FileId = uint8_t;
inline constexpr FileId kInvalidFile = 0xFF;

enum class FileAccess : uint8_t { Read, Write, Append };

struct OpenOptions {
    FileAccess access = FileAccess::Read;
    bool create = false;
    bool truncate = false;
};

enum class SeekOrigin : uint8_t { Start, Current, End };

struct FileInfo {
    uint64_t size = 0;
    bool is_dir = false;
};

struct DirEntry {
    char name[COGITOR_FS_PATH_MAX] = {};
    bool is_dir = false;
    uint64_t size = 0;
};

struct VolumeInfo {
    uint64_t total_bytes = 0;
    uint64_t used_bytes = 0;
};

/// Transport-independent filesystem volume API. Paths are absolute ("/a/b"),
/// use '/' separators and have no trailing slash except the root "/".
/// All operations run on the single core::Loop thread.
class FileSystem {
public:
    virtual ~FileSystem() = default;

    /// Mounts an existing filesystem. With format_if_blank an unformatted
    /// (all 0xFF) medium is formatted first; non-blank foreign data is never
    /// erased by mount().
    virtual Status mount(bool format_if_blank = false) = 0;
    virtual Status unmount() = 0;
    virtual bool mounted() const noexcept = 0;
    virtual Status format() = 0;

    virtual Status stat(std::string_view path, FileInfo& out) = 0;
    virtual Status remove(std::string_view path) = 0;
    virtual Status rename(std::string_view from, std::string_view to) = 0;
    virtual Status mkdir(std::string_view path) = 0;

    virtual Status open(std::string_view path, const OpenOptions& opts, FileId& out) = 0;
    virtual Status close(FileId id) = 0;
    virtual Result<size_t> read(FileId id, std::span<uint8_t> dst) = 0;
    virtual Result<size_t> write(FileId id, std::span<const uint8_t> src) = 0;
    virtual Result<uint32_t> seek(FileId id, int32_t offset, SeekOrigin origin) = 0;
    virtual Result<uint32_t> tell(FileId id) = 0;
    virtual Status flush(FileId id) = 0;

    /// Emits immediate children of `path` using basename-only entries.
    /// The visitor returns false to stop iteration early.
    virtual Status list_dir(std::string_view path,
                            const function_ref<bool(const DirEntry&)>& visitor) = 0;
    virtual Result<VolumeInfo> info() = 0;
};

} // namespace cogitor::fs
