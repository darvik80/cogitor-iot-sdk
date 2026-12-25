#include "cogitor/fs/littlefs_volume.hpp"

#ifdef COGITOR_FS_HAVE_LITTLEFS

#include <algorithm>
#include <cstring>

#include "fs_common.hpp"

namespace cogitor::fs {

namespace {

int status_to_lfs(Status st) noexcept
{
    switch (st) {
    case Status::Ok:         return 0;
    case Status::NoMem:      return LFS_ERR_NOMEM;
    case Status::InvalidArg: return LFS_ERR_INVAL;
    case Status::NotFound:   return LFS_ERR_NOENT;
    default:                 return LFS_ERR_IO;
    }
}

} // namespace

LittleFsVolume::LittleFsVolume(hal::BlockDevice& medium) noexcept
    : LittleFsVolume(medium, Config{})
{
}

LittleFsVolume::LittleFsVolume(hal::BlockDevice& medium, const Config& cfg) noexcept
    : medium_(medium), config_(cfg)
{
}

LittleFsVolume::~LittleFsVolume()
{
    unmount();
}

int LittleFsVolume::lfs_read(const lfs_config* c, lfs_block_t block, lfs_off_t off,
                             void* buffer, lfs_size_t size)
{
    if (c == nullptr || c->context == nullptr) {
        return LFS_ERR_IO;
    }
    auto* self = static_cast<LittleFsVolume*>(c->context);
    const uint64_t address = static_cast<uint64_t>(block) * c->block_size + off;
    const Status st = self->medium_.read(
        address, std::span<uint8_t>(static_cast<uint8_t*>(buffer), size));
    return status_to_lfs(st);
}

int LittleFsVolume::lfs_prog(const lfs_config* c, lfs_block_t block, lfs_off_t off,
                             const void* buffer, lfs_size_t size)
{
    if (c == nullptr || c->context == nullptr) {
        return LFS_ERR_IO;
    }
    auto* self = static_cast<LittleFsVolume*>(c->context);
    const uint64_t address = static_cast<uint64_t>(block) * c->block_size + off;
    const Status st = self->medium_.program(
        address, std::span<const uint8_t>(static_cast<const uint8_t*>(buffer), size));
    return status_to_lfs(st);
}

int LittleFsVolume::lfs_erase(const lfs_config* c, lfs_block_t block)
{
    if (c == nullptr || c->context == nullptr) {
        return LFS_ERR_IO;
    }
    auto* self = static_cast<LittleFsVolume*>(c->context);
    const uint64_t address = static_cast<uint64_t>(block) * c->block_size;
    const Status st = self->medium_.erase(address, c->block_size);
    return status_to_lfs(st);
}

int LittleFsVolume::lfs_sync(const lfs_config* c)
{
    if (c == nullptr || c->context == nullptr) {
        return LFS_ERR_IO;
    }
    auto* self = static_cast<LittleFsVolume*>(c->context);
    return status_to_lfs(self->medium_.sync());
}

Status LittleFsVolume::map_error(int err) noexcept
{
    switch (err) {
    case LFS_ERR_OK:
        return Status::Ok;
    case LFS_ERR_NOENT:
    case LFS_ERR_NOATTR:
        return Status::NotFound;
    case LFS_ERR_EXIST:
        return Status::AlreadyExists;
    case LFS_ERR_NOTEMPTY:
        return Status::NotEmpty;
    case LFS_ERR_NOSPC:
        return Status::Full;
    case LFS_ERR_NOMEM:
        return Status::NoMem;
    case LFS_ERR_NOTDIR:
    case LFS_ERR_ISDIR:
    case LFS_ERR_FBIG:
    case LFS_ERR_INVAL:
    case LFS_ERR_NAMETOOLONG:
        return Status::InvalidArg;
    case LFS_ERR_BADF:
        return Status::Closed;
    case LFS_ERR_CORRUPT:
        return Status::ParseError;
    case LFS_ERR_IO:
        return Status::IoError;
    default:
        return Status::IoError;
    }
}

Status LittleFsVolume::configure()
{
    const hal::BlockDeviceInfo info = medium_.info();
    if (info.capacity == 0u || info.read_size == 0u || info.program_size == 0u ||
        info.erase_size == 0u) {
        return Status::InvalidArg;
    }
    if (config_.block_cycles == 0) {
        return Status::InvalidArg;
    }
    if (config_.cache_size == 0u || config_.cache_size > kMaxCacheSize ||
        (config_.cache_size % info.read_size) != 0u ||
        (config_.cache_size % info.program_size) != 0u ||
        (info.erase_size % config_.cache_size) != 0u) {
        return Status::InvalidArg;
    }
    if (config_.lookahead_size == 0u || config_.lookahead_size > kMaxLookaheadSize) {
        return Status::InvalidArg;
    }
    if (info.erase_size < 128u) {
        return Status::InvalidArg;
    }

    uint64_t usable = info.capacity;
    if (config_.volume_bytes != 0u) {
        if (config_.volume_bytes > info.capacity) {
            return Status::InvalidArg;
        }
        usable = config_.volume_bytes;
    }
    usable -= usable % info.erase_size;
    if (usable == 0u) {
        return Status::InvalidArg;
    }
    const uint64_t blocks = usable / info.erase_size;
    if (blocks < 2u || blocks > UINT32_MAX) {
        return Status::InvalidArg;
    }

    lfs_cfg_ = lfs_config{};
    lfs_cfg_.context = this;
    lfs_cfg_.read = &LittleFsVolume::lfs_read;
    lfs_cfg_.prog = &LittleFsVolume::lfs_prog;
    lfs_cfg_.erase = &LittleFsVolume::lfs_erase;
    lfs_cfg_.sync = &LittleFsVolume::lfs_sync;
    lfs_cfg_.read_size = info.read_size;
    lfs_cfg_.prog_size = info.program_size;
    lfs_cfg_.block_size = info.erase_size;
    lfs_cfg_.block_count = static_cast<lfs_size_t>(blocks);
    lfs_cfg_.block_cycles = config_.block_cycles;
    lfs_cfg_.cache_size = config_.cache_size;
    lfs_cfg_.lookahead_size = config_.lookahead_size;
    lfs_cfg_.compact_thresh = 0;
    lfs_cfg_.read_buffer = read_cache_;
    lfs_cfg_.prog_buffer = prog_cache_;
    lfs_cfg_.lookahead_buffer = lookahead_;
    return Status::Ok;
}

Status LittleFsVolume::mount(bool format_if_blank)
{
    if (mounted_) {
        return Status::Ok;
    }
    Status st = configure();
    if (st != Status::Ok) {
        return st;
    }
    lfs_ = lfs_t{};
    int err = lfs_mount(&lfs_, &lfs_cfg_);
    if (err == 0) {
        mounted_ = true;
        return Status::Ok;
    }
    const Status mount_st =
        (err == LFS_ERR_INVAL || err == LFS_ERR_CORRUPT) ? Status::ParseError
                                                         : map_error(err);
    if (!format_if_blank) {
        return mount_st;
    }
    const Result<bool> blank = detail::first_block_blank(medium_, lfs_cfg_.block_size);
    if (!blank) {
        return blank.status();
    }
    if (!blank.value()) {
        return mount_st;
    }
    lfs_ = lfs_t{};
    err = lfs_format(&lfs_, &lfs_cfg_);
    if (err != 0) {
        return map_error(err);
    }
    lfs_ = lfs_t{};
    err = lfs_mount(&lfs_, &lfs_cfg_);
    if (err != 0) {
        return (err == LFS_ERR_INVAL || err == LFS_ERR_CORRUPT) ? Status::ParseError
                                                                 : map_error(err);
    }
    mounted_ = true;
    return Status::Ok;
}

Status LittleFsVolume::close_all()
{
    Status first = Status::Ok;
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        if (!slots_[i].used) {
            continue;
        }
        const int err = lfs_file_close(&lfs_, &slots_[i].file);
        slots_[i].used = false;
        if (err != 0 && first == Status::Ok) {
            first = map_error(err);
        }
    }
    return first;
}

Status LittleFsVolume::unmount()
{
    if (!mounted_) {
        for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
            slots_[i].used = false;
        }
        return Status::Ok;
    }
    Status st = close_all();
    const int err = lfs_unmount(&lfs_);
    mounted_ = false;
    if (st == Status::Ok && err != 0) {
        st = map_error(err);
    }
    return st;
}

Status LittleFsVolume::format()
{
    if (mounted_) {
        close_all();
        lfs_unmount(&lfs_);
        mounted_ = false;
    }
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        slots_[i].used = false;
    }
    const Status st = configure();
    if (st != Status::Ok) {
        return st;
    }
    lfs_ = lfs_t{};
    int err = lfs_format(&lfs_, &lfs_cfg_);
    if (err != 0) {
        return map_error(err);
    }
    lfs_ = lfs_t{};
    err = lfs_mount(&lfs_, &lfs_cfg_);
    if (err != 0) {
        return map_error(err);
    }
    mounted_ = true;
    return Status::Ok;
}

LittleFsVolume::Slot* LittleFsVolume::slot_for(FileId id) noexcept
{
    if (id >= COGITOR_FS_MAX_OPEN_FILES) {
        return nullptr;
    }
    Slot& slot = slots_[id];
    return slot.used ? &slot : nullptr;
}

Status LittleFsVolume::ensure_parents(std::string_view path)
{
    for (size_t i = 1; i < path.size(); ++i) {
        if (path[i] != '/') {
            continue;
        }
        const std::string_view parent = path.substr(0, i);
        char buf[COGITOR_FS_PATH_MAX];
        detail::copy_path(parent, buf, sizeof(buf));
        const int err = lfs_mkdir(&lfs_, buf);
        if (err != 0 && err != LFS_ERR_EXIST) {
            return map_error(err);
        }
    }
    return Status::Ok;
}

Status LittleFsVolume::open(std::string_view path, const OpenOptions& opts, FileId& out)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Status st = detail::validate_path(path, false);
    if (st != Status::Ok) {
        return st;
    }
    if (opts.access == FileAccess::Read && (opts.create || opts.truncate)) {
        return Status::InvalidArg;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));

    if (opts.create && opts.access != FileAccess::Read) {
        st = ensure_parents(path);
        if (st != Status::Ok) {
            return st;
        }
    }

    size_t index = COGITOR_FS_MAX_OPEN_FILES;
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        if (!slots_[i].used) {
            index = i;
            break;
        }
    }
    if (index == COGITOR_FS_MAX_OPEN_FILES) {
        return Status::NoMem;
    }

    int flags = 0;
    if (opts.access == FileAccess::Read) {
        flags = LFS_O_RDONLY;
    } else {
        flags = LFS_O_WRONLY;
        if (opts.create) {
            flags |= LFS_O_CREAT;
        }
        if (opts.truncate) {
            flags |= LFS_O_TRUNC;
        }
        if (opts.access == FileAccess::Append) {
            flags |= LFS_O_APPEND;
        }
    }

    Slot& slot = slots_[index];
    slot.file = lfs_file_t{};
    slot.file_cfg = lfs_file_config{};
    slot.file_cfg.buffer = slot.cache;
    slot.file_cfg.attrs = nullptr;
    slot.file_cfg.attr_count = 0;
    slot.access = opts.access;
    const int err = lfs_file_opencfg(&lfs_, &slot.file, path_buf, flags, &slot.file_cfg);
    if (err != 0) {
        return map_error(err);
    }
    slot.used = true;
    out = static_cast<FileId>(index);
    return Status::Ok;
}

Status LittleFsVolume::close(FileId id)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    const int err = lfs_file_close(&lfs_, &slot->file);
    slot->used = false;
    return map_error(err);
}

Result<size_t> LittleFsVolume::read(FileId id, std::span<uint8_t> dst)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr || slot->access != FileAccess::Read) {
        return Status::InvalidArg;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    const lfs_ssize_t n = lfs_file_read(&lfs_, &slot->file, dst.data(),
                                        static_cast<lfs_size_t>(dst.size()));
    if (n < 0) {
        return map_error(static_cast<int>(n));
    }
    return static_cast<size_t>(n);
}

Result<size_t> LittleFsVolume::write(FileId id, std::span<const uint8_t> src)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr || slot->access == FileAccess::Read) {
        return Status::InvalidArg;
    }
    if (src.empty()) {
        return size_t{0};
    }
    const lfs_ssize_t n = lfs_file_write(&lfs_, &slot->file, src.data(),
                                         static_cast<lfs_size_t>(src.size()));
    if (n < 0) {
        return map_error(static_cast<int>(n));
    }
    return static_cast<size_t>(n);
}

Result<uint32_t> LittleFsVolume::seek(FileId id, int32_t offset, SeekOrigin origin)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    int whence = LFS_SEEK_SET;
    if (origin == SeekOrigin::Current) {
        whence = LFS_SEEK_CUR;
    } else if (origin == SeekOrigin::End) {
        whence = LFS_SEEK_END;
    }
    const lfs_soff_t pos = lfs_file_seek(&lfs_, &slot->file,
                                         static_cast<lfs_soff_t>(offset), whence);
    if (pos < 0) {
        return map_error(static_cast<int>(pos));
    }
    return static_cast<uint32_t>(pos);
}

Result<uint32_t> LittleFsVolume::tell(FileId id)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    const lfs_soff_t pos = lfs_file_tell(&lfs_, &slot->file);
    if (pos < 0) {
        return map_error(static_cast<int>(pos));
    }
    return static_cast<uint32_t>(pos);
}

Status LittleFsVolume::flush(FileId id)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    return map_error(lfs_file_sync(&lfs_, &slot->file));
}

Status LittleFsVolume::stat(std::string_view path, FileInfo& out)
{
    if (!mounted_) {
        return Status::Closed;
    }
    const Status st = detail::validate_path(path, true);
    if (st != Status::Ok) {
        return st;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));
    lfs_info info{};
    const int err = lfs_stat(&lfs_, path_buf, &info);
    if (err != 0) {
        return map_error(err);
    }
    out.size = info.size;
    out.is_dir = info.type == LFS_TYPE_DIR;
    return Status::Ok;
}

Status LittleFsVolume::remove(std::string_view path)
{
    if (!mounted_) {
        return Status::Closed;
    }
    const Status st = detail::validate_path(path, false);
    if (st != Status::Ok) {
        return st;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));
    return map_error(lfs_remove(&lfs_, path_buf));
}

Status LittleFsVolume::rename(std::string_view from, std::string_view to)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Status st = detail::validate_path(from, false);
    if (st != Status::Ok) {
        return st;
    }
    st = detail::validate_path(to, false);
    if (st != Status::Ok) {
        return st;
    }
    char from_buf[COGITOR_FS_PATH_MAX];
    char to_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(from, from_buf, sizeof(from_buf));
    detail::copy_path(to, to_buf, sizeof(to_buf));
    return map_error(lfs_rename(&lfs_, from_buf, to_buf));
}

Status LittleFsVolume::mkdir(std::string_view path)
{
    if (!mounted_) {
        return Status::Closed;
    }
    if (path == "/") {
        return Status::AlreadyExists;
    }
    const Status st = detail::validate_path(path, false);
    if (st != Status::Ok) {
        return st;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));
    return map_error(lfs_mkdir(&lfs_, path_buf));
}

Status LittleFsVolume::list_dir(std::string_view path,
                                const function_ref<bool(const DirEntry&)>& visitor)
{
    if (!mounted_) {
        return Status::Closed;
    }
    const Status st = detail::validate_path(path, true);
    if (st != Status::Ok) {
        return st;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));
    lfs_dir_t dir{};
    int err = lfs_dir_open(&lfs_, &dir, path_buf);
    if (err != 0) {
        return map_error(err);
    }
    lfs_info info{};
    for (;;) {
        err = lfs_dir_read(&lfs_, &dir, &info);
        if (err < 0) {
            lfs_dir_close(&lfs_, &dir);
            return map_error(err);
        }
        if (err == 0) {
            break;
        }
        if (std::strcmp(info.name, ".") == 0 || std::strcmp(info.name, "..") == 0) {
            continue;
        }
        const size_t len = std::strlen(info.name);
        if (len >= COGITOR_FS_PATH_MAX) {
            lfs_dir_close(&lfs_, &dir);
            return Status::InvalidArg;
        }
        DirEntry entry{};
        std::memcpy(entry.name, info.name, len + 1u);
        entry.is_dir = info.type == LFS_TYPE_DIR;
        entry.size = info.size;
        if (!visitor(entry)) {
            break;
        }
    }
    const int close_err = lfs_dir_close(&lfs_, &dir);
    return close_err == 0 ? Status::Ok : map_error(close_err);
}

Result<VolumeInfo> LittleFsVolume::info()
{
    if (!mounted_) {
        return Status::Closed;
    }
    const lfs_ssize_t blocks = lfs_fs_size(&lfs_);
    if (blocks < 0) {
        return map_error(static_cast<int>(blocks));
    }
    VolumeInfo out{};
    out.total_bytes = static_cast<uint64_t>(lfs_cfg_.block_count) * lfs_cfg_.block_size;
    out.used_bytes = static_cast<uint64_t>(blocks) * lfs_cfg_.block_size;
    return out;
}

} // namespace cogitor::fs

#endif // COGITOR_FS_HAVE_LITTLEFS
