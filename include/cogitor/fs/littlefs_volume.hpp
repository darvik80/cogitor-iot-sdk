#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/fs/filesystem.hpp"
#include "cogitor/hal/block_device.hpp"

#ifdef COGITOR_FS_HAVE_LITTLEFS
#include "lfs.h"

namespace cogitor::fs {

/// LittleFS 2.x volume backed by a hal::BlockDevice with all buffers static.
class LittleFsVolume final : public FileSystem {
public:
    struct Config {
        int32_t block_cycles = 500;
        uint32_t cache_size = 512;
        uint32_t lookahead_size = 32;
        uint64_t volume_bytes = 0; ///< 0 uses the whole medium capacity.
    };

    static constexpr size_t kMaxCacheSize = 512;
    static constexpr size_t kMaxLookaheadSize = 64;

    explicit LittleFsVolume(hal::BlockDevice& medium) noexcept;
    LittleFsVolume(hal::BlockDevice& medium, const Config& cfg) noexcept;
    ~LittleFsVolume() override;
    LittleFsVolume(const LittleFsVolume&) = delete;
    LittleFsVolume& operator=(const LittleFsVolume&) = delete;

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
        FileAccess access = FileAccess::Read;
        lfs_file_t file{};
        lfs_file_config file_cfg{};
        alignas(std::max_align_t) uint8_t cache[kMaxCacheSize] = {};
    };

    static int lfs_read(const lfs_config* c, lfs_block_t block, lfs_off_t off,
                        void* buffer, lfs_size_t size);
    static int lfs_prog(const lfs_config* c, lfs_block_t block, lfs_off_t off,
                        const void* buffer, lfs_size_t size);
    static int lfs_erase(const lfs_config* c, lfs_block_t block);
    static int lfs_sync(const lfs_config* c);
    static Status map_error(int err) noexcept;

    Status configure();
    Status ensure_parents(std::string_view path);
    Status close_all();
    Slot* slot_for(FileId id) noexcept;

    hal::BlockDevice& medium_;
    Config config_{};
    lfs_t lfs_{};
    lfs_config lfs_cfg_{};
    bool mounted_ = false;
    alignas(std::max_align_t) uint8_t read_cache_[kMaxCacheSize] = {};
    alignas(std::max_align_t) uint8_t prog_cache_[kMaxCacheSize] = {};
    alignas(std::max_align_t) uint8_t lookahead_[kMaxLookaheadSize] = {};
    Slot slots_[COGITOR_FS_MAX_OPEN_FILES];
};

} // namespace cogitor::fs

#endif // COGITOR_FS_HAVE_LITTLEFS
