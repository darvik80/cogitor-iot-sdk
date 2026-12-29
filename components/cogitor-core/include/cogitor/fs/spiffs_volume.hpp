#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/fs/filesystem.hpp"
#include "cogitor/hal/block_device.hpp"

#ifdef COGITOR_FS_HAVE_SPIFFS
#include "spiffs.h"

namespace cogitor::fs {

/// SPIFFS volume backed by a hal::BlockDevice with static work, descriptor
/// and cache buffers. SPIFFS has a flat namespace; directories are virtual
/// and derived from object path prefixes, so mkdir() returns Unsupported.
class SpiffsVolume final : public FileSystem {
public:
    struct Config {
        uint32_t page_size = 256;
        uint64_t volume_bytes = 0; ///< 0 uses the whole medium capacity.
    };

    static constexpr uint32_t kMaxPageSize = 512;
    static constexpr uint32_t kWorkBytes = 2u * kMaxPageSize;
    static constexpr uint32_t kFdBytes = 32u + COGITOR_FS_MAX_OPEN_FILES * 96u;
    static constexpr uint32_t kCacheBytes =
        64u + COGITOR_FS_MAX_OPEN_FILES * (64u + kMaxPageSize);

    explicit SpiffsVolume(hal::BlockDevice& medium) noexcept;
    SpiffsVolume(hal::BlockDevice& medium, const Config& cfg) noexcept;
    ~SpiffsVolume() override;
    SpiffsVolume(const SpiffsVolume&) = delete;
    SpiffsVolume& operator=(const SpiffsVolume&) = delete;

    Status mount(bool format_if_blank = false) override;
    Status unmount() override;
    bool mounted() const noexcept override { return mounted_; }
    Status format() override;

    Status stat(std::string_view path, FileInfo& out) override;
    Status remove(std::string_view path) override;
    Status rename(std::string_view from, std::string_view to) override;
    Status mkdir(std::string_view path) override;

    Status open(std::string_view path, const OpenOptions& opts, FileId& out) override;
    Status close(FileId id) override;
    Result<size_t> read(FileId id, std::span<uint8_t> dst) override;
    Result<size_t> write(FileId id, std::span<const uint8_t> src) override;
    Result<uint32_t> seek(FileId id, int32_t offset, SeekOrigin origin) override;
    Result<uint32_t> tell(FileId id) override;
    Status flush(FileId id) override;

    Status list_dir(std::string_view path,
                    const function_ref<bool(const DirEntry&)>& visitor) override;
    Result<VolumeInfo> info() override;

private:
    struct Slot {
        bool used = false;
        spiffs_file handle = 0;
        FileAccess access = FileAccess::Read;
    };

    static s32_t hal_read(spiffs* fs, u32_t addr, u32_t size, u8_t* dst);
    static s32_t hal_write(spiffs* fs, u32_t addr, u32_t size, u8_t* src);
    static s32_t hal_erase(spiffs* fs, u32_t addr, u32_t size);
    static Status map_error(int32_t err) noexcept;
    static Status map_api(spiffs& fs, int32_t res) noexcept;

    Status configure();
    Status mount_now();
    Status validate_user_path(std::string_view path, bool allow_root) const noexcept;
    Result<bool> has_children(std::string_view path);
    Status close_slots();
    Slot* slot_for(FileId id) noexcept;

    hal::BlockDevice& medium_;
    Config config_{};
    spiffs spiffs_{};
    spiffs_config spiffs_cfg_{};
    bool mounted_ = false;
    uint32_t capacity_ = 0;
    alignas(std::max_align_t) uint8_t work_[kWorkBytes] = {};
    alignas(std::max_align_t) uint8_t fd_space_[kFdBytes] = {};
    alignas(std::max_align_t) uint8_t cache_[kCacheBytes] = {};
    Slot slots_[COGITOR_FS_MAX_OPEN_FILES];
};

} // namespace cogitor::fs

#endif // COGITOR_FS_HAVE_SPIFFS
