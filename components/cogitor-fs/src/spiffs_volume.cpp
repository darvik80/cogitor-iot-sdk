#include "cogitor/fs/spiffs_volume.hpp"

#ifdef COGITOR_FS_HAVE_SPIFFS

#include <climits>
#include <cstring>

#include "fs_common.hpp"

namespace cogitor::fs {

namespace {

constexpr int32_t kMaxVirtualDirs = 8;

bool entry_under(const char* raw, std::string_view dir) noexcept
{
    if (raw == nullptr || raw[0] != '/') {
        return false;
    }
    if (dir == "/") {
        return raw[1] != '\0';
    }
    const size_t n = dir.size();
    return std::strncmp(raw, dir.data(), n) == 0 && raw[n] == '/' && raw[n + 1] != '\0';
}

} // namespace

SpiffsVolume::SpiffsVolume(hal::BlockDevice& medium) noexcept
    : SpiffsVolume(medium, Config{})
{
}

SpiffsVolume::SpiffsVolume(hal::BlockDevice& medium, const Config& cfg) noexcept
    : medium_(medium), config_(cfg)
{
}

SpiffsVolume::~SpiffsVolume()
{
    unmount();
}

s32_t SpiffsVolume::hal_read(spiffs* fs, u32_t addr, u32_t size, u8_t* dst)
{
    if (fs == nullptr || fs->user_data == nullptr) {
        return -1;
    }
    auto* self = static_cast<SpiffsVolume*>(fs->user_data);
    const Status st = self->medium_.read(addr, std::span<uint8_t>(dst, size));
    return st == Status::Ok ? SPIFFS_OK : -1;
}

s32_t SpiffsVolume::hal_write(spiffs* fs, u32_t addr, u32_t size, u8_t* src)
{
    if (fs == nullptr || fs->user_data == nullptr) {
        return -1;
    }
    auto* self = static_cast<SpiffsVolume*>(fs->user_data);
    const Status st = self->medium_.program(addr, std::span<const uint8_t>(src, size));
    return st == Status::Ok ? SPIFFS_OK : -1;
}

s32_t SpiffsVolume::hal_erase(spiffs* fs, u32_t addr, u32_t size)
{
    if (fs == nullptr || fs->user_data == nullptr) {
        return -1;
    }
    auto* self = static_cast<SpiffsVolume*>(fs->user_data);
    return self->medium_.erase(addr, size) == Status::Ok ? 0 : -1;
}

Status SpiffsVolume::map_error(int32_t err) noexcept
{
    switch (err) {
    case SPIFFS_OK:
        return Status::Ok;
    case SPIFFS_ERR_NOT_FOUND:
    case SPIFFS_ERR_END_OF_OBJECT:
    case SPIFFS_ERR_DELETED:
        return Status::NotFound;
    case SPIFFS_ERR_FULL:
        return Status::Full;
    case SPIFFS_ERR_OUT_OF_FILE_DESCS:
        return Status::NoMem;
    case SPIFFS_ERR_CONFLICTING_NAME:
    case SPIFFS_ERR_FILE_EXISTS:
        return Status::AlreadyExists;
    case SPIFFS_ERR_NOT_MOUNTED:
        return Status::Closed;
    case SPIFFS_ERR_FILE_CLOSED:
        return Status::Closed;
    case SPIFFS_ERR_BAD_DESCRIPTOR:
    case SPIFFS_ERR_NOT_WRITABLE:
    case SPIFFS_ERR_NOT_READABLE:
    case SPIFFS_ERR_NOT_A_FILE:
    case SPIFFS_ERR_NAME_TOO_LONG:
    case SPIFFS_ERR_SEEK_BOUNDS:
    case SPIFFS_ERR_MAGIC_NOT_POSSIBLE:
    case SPIFFS_ERR_PROBE_TOO_FEW_BLOCKS:
        return Status::InvalidArg;
    case SPIFFS_ERR_NOT_A_FS:
    case SPIFFS_ERR_PROBE_NOT_A_FS:
    case SPIFFS_ERR_NOT_CONFIGURED:
        return Status::ParseError;
    case SPIFFS_ERR_RO_NOT_IMPL:
    case SPIFFS_ERR_RO_ABORTED_OPERATION:
        return Status::Unsupported;
    default:
        return Status::IoError;
    }
}

Status SpiffsVolume::map_api(spiffs& fs, int32_t res) noexcept
{
    if (res >= 0) {
        return Status::Ok;
    }
    const int32_t err = (res == -1) ? SPIFFS_errno(&fs) : res;
    return map_error(err);
}

Status SpiffsVolume::configure()
{
    const hal::BlockDeviceInfo info = medium_.info();
    if (info.capacity == 0u || info.erase_size == 0u) {
        return Status::InvalidArg;
    }
    const uint32_t page = config_.page_size;
    if (page < 256u || page > kMaxPageSize || (page & (page - 1u)) != 0u) {
        return Status::InvalidArg;
    }
    if ((info.erase_size % page) != 0u) {
        return Status::InvalidArg;
    }
    const uint32_t pages_per_block = info.erase_size / page;
    if (pages_per_block < 4u) {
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
    if (usable == 0u || usable > UINT32_MAX) {
        return Status::InvalidArg;
    }
    const uint64_t blocks = usable / info.erase_size;
    const uint64_t pages = usable / page;
    if (blocks < 3u || blocks > 0xFFFFu || pages > 0xFFFFu) {
        return Status::InvalidArg;
    }
    capacity_ = static_cast<uint32_t>(usable);

    spiffs_cfg_ = spiffs_config{};
    spiffs_cfg_.hal_read_f = &SpiffsVolume::hal_read;
    spiffs_cfg_.hal_write_f = &SpiffsVolume::hal_write;
    spiffs_cfg_.hal_erase_f = &SpiffsVolume::hal_erase;
    spiffs_cfg_.phys_size = capacity_;
    spiffs_cfg_.phys_addr = 0;
    spiffs_cfg_.phys_erase_block = info.erase_size;
    spiffs_cfg_.log_block_size = info.erase_size;
    spiffs_cfg_.log_page_size = page;

    spiffs probe{};
    probe.cfg.log_page_size = page;
    probe.cfg.log_block_size = info.erase_size;
    const u32_t fd_need =
        SPIFFS_buffer_bytes_for_filedescs(&probe, COGITOR_FS_MAX_OPEN_FILES);
    const u32_t cache_need =
        SPIFFS_buffer_bytes_for_cache(&probe, COGITOR_FS_MAX_OPEN_FILES);
    if (fd_need > sizeof(fd_space_) || cache_need > sizeof(cache_)) {
        return Status::NoMem;
    }
    return Status::Ok;
}

Status SpiffsVolume::mount_now()
{
    spiffs_.user_data = this;
    const int32_t err = SPIFFS_mount(
        &spiffs_, &spiffs_cfg_, work_, fd_space_, static_cast<u32_t>(sizeof(fd_space_)),
        cache_, static_cast<u32_t>(sizeof(cache_)), nullptr);
    if (err != SPIFFS_OK) {
        return map_error(err);
    }
    mounted_ = true;
    return Status::Ok;
}

Status SpiffsVolume::mount(bool format_if_blank)
{
    if (mounted_) {
        return Status::Ok;
    }
    const Status st = configure();
    if (st != Status::Ok) {
        return st;
    }
    spiffs_ = spiffs{};
    spiffs_.user_data = this;
    const int32_t err = SPIFFS_mount(
        &spiffs_, &spiffs_cfg_, work_, fd_space_, static_cast<u32_t>(sizeof(fd_space_)),
        cache_, static_cast<u32_t>(sizeof(cache_)), nullptr);
    if (err == SPIFFS_OK) {
        mounted_ = true;
        return Status::Ok;
    }
    const Status mount_st = map_error(err);
    if (!format_if_blank) {
        return mount_st;
    }
    const Result<bool> blank = detail::first_block_blank(medium_, spiffs_cfg_.log_block_size);
    if (!blank) {
        return blank.status();
    }
    if (!blank.value()) {
        return mount_st;
    }
    SPIFFS_clearerr(&spiffs_);
    const int32_t ferr = SPIFFS_format(&spiffs_);
    if (ferr < 0) {
        return map_api(spiffs_, ferr);
    }
    spiffs_.user_data = this;
    return mount_now();
}

Status SpiffsVolume::close_slots()
{
    Status first = Status::Ok;
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        if (!slots_[i].used) {
            continue;
        }
        const int32_t err = SPIFFS_close(&spiffs_, slots_[i].handle);
        slots_[i].used = false;
        if (first == Status::Ok && err < 0) {
            first = map_api(spiffs_, err);
        }
    }
    return first;
}

Status SpiffsVolume::unmount()
{
    if (!mounted_) {
        for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
            slots_[i].used = false;
        }
        return Status::Ok;
    }
    const Status st = close_slots();
    SPIFFS_unmount(&spiffs_);
    mounted_ = false;
    return st;
}

Status SpiffsVolume::format()
{
    if (mounted_) {
        close_slots();
        SPIFFS_unmount(&spiffs_);
        mounted_ = false;
    }
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        slots_[i].used = false;
    }
    const Status st = configure();
    if (st != Status::Ok) {
        return st;
    }
    spiffs_ = spiffs{};
    spiffs_.user_data = this;
    int32_t err = SPIFFS_mount(
        &spiffs_, &spiffs_cfg_, work_, fd_space_, static_cast<u32_t>(sizeof(fd_space_)),
        cache_, static_cast<u32_t>(sizeof(cache_)), nullptr);
    if (err == SPIFFS_OK) {
        SPIFFS_unmount(&spiffs_);
    } else {
        SPIFFS_clearerr(&spiffs_);
    }
    err = SPIFFS_format(&spiffs_);
    if (err < 0) {
        return map_api(spiffs_, err);
    }
    spiffs_.user_data = this;
    return mount_now();
}

Status SpiffsVolume::validate_user_path(std::string_view path, bool allow_root) const noexcept
{
    const Status st = detail::validate_path(path, allow_root);
    if (st != Status::Ok) {
        return st;
    }
    if (path != "/" && path.size() >= SPIFFS_OBJ_NAME_LEN) {
        return Status::InvalidArg;
    }
    return Status::Ok;
}

Result<bool> SpiffsVolume::has_children(std::string_view path)
{
    spiffs_DIR dir{};
    if (SPIFFS_opendir(&spiffs_, "/", &dir) == nullptr) {
        return map_error(SPIFFS_errno(&spiffs_));
    }
    SPIFFS_clearerr(&spiffs_);
    struct spiffs_dirent entry{};
    bool found = false;
    while (SPIFFS_readdir(&dir, &entry) != nullptr) {
        if (entry_under(reinterpret_cast<const char*>(entry.name), path)) {
            found = true;
            break;
        }
    }
    if (!found) {
        const int32_t err = SPIFFS_errno(&spiffs_);
        if (err < 0) {
            SPIFFS_closedir(&dir);
            return map_error(err);
        }
    }
    SPIFFS_closedir(&dir);
    return found;
}

Status SpiffsVolume::stat(std::string_view path, FileInfo& out)
{
    if (!mounted_) {
        return Status::Closed;
    }
    const Status valid = validate_user_path(path, true);
    if (valid != Status::Ok) {
        return valid;
    }
    if (path == "/") {
        out.size = 0;
        out.is_dir = true;
        return Status::Ok;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));
    spiffs_stat s{};
    const int32_t res = SPIFFS_stat(&spiffs_, path_buf, &s);
    if (res >= 0) {
        out.size = s.size;
        out.is_dir = false;
        return Status::Ok;
    }
    if (res != SPIFFS_ERR_NOT_FOUND) {
        return map_api(spiffs_, res);
    }
    const Result<bool> children = has_children(path);
    if (!children) {
        return children.status();
    }
    if (!children.value()) {
        return Status::NotFound;
    }
    out.size = 0;
    out.is_dir = true;
    return Status::Ok;
}

Status SpiffsVolume::remove(std::string_view path)
{
    if (!mounted_) {
        return Status::Closed;
    }
    const Status valid = validate_user_path(path, false);
    if (valid != Status::Ok) {
        return valid;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));
    return map_api(spiffs_, SPIFFS_remove(&spiffs_, path_buf));
}

Status SpiffsVolume::rename(std::string_view from, std::string_view to)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Status valid = validate_user_path(from, false);
    if (valid != Status::Ok) {
        return valid;
    }
    valid = validate_user_path(to, false);
    if (valid != Status::Ok) {
        return valid;
    }
    char from_buf[COGITOR_FS_PATH_MAX];
    char to_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(from, from_buf, sizeof(from_buf));
    detail::copy_path(to, to_buf, sizeof(to_buf));
    return map_api(spiffs_, SPIFFS_rename(&spiffs_, from_buf, to_buf));
}

Status SpiffsVolume::mkdir(std::string_view path)
{
    if (!mounted_) {
        return Status::Closed;
    }
    if (path == "/") {
        return Status::AlreadyExists;
    }
    const Status valid = validate_user_path(path, false);
    if (valid != Status::Ok) {
        return valid;
    }
    return Status::Unsupported;
}

Status SpiffsVolume::open(std::string_view path, const OpenOptions& opts, FileId& out)
{
    if (!mounted_) {
        return Status::Closed;
    }
    const Status valid = validate_user_path(path, false);
    if (valid != Status::Ok) {
        return valid;
    }
    if (opts.access == FileAccess::Read && (opts.create || opts.truncate)) {
        return Status::InvalidArg;
    }
    char path_buf[COGITOR_FS_PATH_MAX];
    detail::copy_path(path, path_buf, sizeof(path_buf));

    spiffs_flags flags = 0;
    if (opts.access == FileAccess::Read) {
        flags = SPIFFS_O_RDONLY;
    } else {
        flags = SPIFFS_O_WRONLY;
        if (opts.create) {
            flags |= SPIFFS_O_CREAT;
        }
        if (opts.truncate) {
            flags |= SPIFFS_O_TRUNC;
        }
        if (opts.access == FileAccess::Append) {
            flags |= SPIFFS_O_APPEND;
        }
    }
    const spiffs_file fh = SPIFFS_open(&spiffs_, path_buf, flags, 0);
    if (fh < 0) {
        return map_api(spiffs_, fh);
    }
    size_t index = COGITOR_FS_MAX_OPEN_FILES;
    for (size_t i = 0; i < COGITOR_FS_MAX_OPEN_FILES; ++i) {
        if (!slots_[i].used) {
            index = i;
            break;
        }
    }
    if (index == COGITOR_FS_MAX_OPEN_FILES) {
        SPIFFS_close(&spiffs_, fh);
        return Status::NoMem;
    }
    slots_[index].used = true;
    slots_[index].handle = fh;
    slots_[index].access = opts.access;
    out = static_cast<FileId>(index);
    return Status::Ok;
}

SpiffsVolume::Slot* SpiffsVolume::slot_for(FileId id) noexcept
{
    if (id >= COGITOR_FS_MAX_OPEN_FILES || !slots_[id].used) {
        return nullptr;
    }
    return &slots_[id];
}

Status SpiffsVolume::close(FileId id)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    const int32_t err = SPIFFS_close(&spiffs_, slot->handle);
    slot->used = false;
    return map_api(spiffs_, err);
}

Result<size_t> SpiffsVolume::read(FileId id, std::span<uint8_t> dst)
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
    if (dst.size() > static_cast<size_t>(INT32_MAX)) {
        return Status::InvalidArg;
    }
    const int32_t n = SPIFFS_read(&spiffs_, slot->handle, dst.data(),
                                  static_cast<int32_t>(dst.size()));
    if (n < 0) {
        return map_api(spiffs_, n);
    }
    return static_cast<size_t>(n);
}

Result<size_t> SpiffsVolume::write(FileId id, std::span<const uint8_t> src)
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
    if (src.size() > static_cast<size_t>(INT32_MAX)) {
        return Status::InvalidArg;
    }
    void* buf = const_cast<void*>(static_cast<const void*>(src.data()));
    const int32_t n = SPIFFS_write(&spiffs_, slot->handle, buf,
                                   static_cast<int32_t>(src.size()));
    if (n < 0) {
        return map_api(spiffs_, n);
    }
    return static_cast<size_t>(n);
}

Result<uint32_t> SpiffsVolume::seek(FileId id, int32_t offset, SeekOrigin origin)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    int whence = SPIFFS_SEEK_SET;
    if (origin == SeekOrigin::Current) {
        whence = SPIFFS_SEEK_CUR;
    } else if (origin == SeekOrigin::End) {
        whence = SPIFFS_SEEK_END;
    }
    const int32_t pos = SPIFFS_lseek(&spiffs_, slot->handle, offset, whence);
    if (pos < 0) {
        return map_api(spiffs_, pos);
    }
    return static_cast<uint32_t>(pos);
}

Result<uint32_t> SpiffsVolume::tell(FileId id)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    const int32_t pos = SPIFFS_lseek(&spiffs_, slot->handle, 0, SPIFFS_SEEK_CUR);
    if (pos < 0) {
        return map_api(spiffs_, pos);
    }
    return static_cast<uint32_t>(pos);
}

Status SpiffsVolume::flush(FileId id)
{
    if (!mounted_) {
        return Status::Closed;
    }
    Slot* slot = slot_for(id);
    if (slot == nullptr) {
        return Status::InvalidArg;
    }
    return map_api(spiffs_, SPIFFS_fflush(&spiffs_, slot->handle));
}

Status SpiffsVolume::list_dir(std::string_view path,
                              const function_ref<bool(const DirEntry&)>& visitor)
{
    if (!mounted_) {
        return Status::Closed;
    }
    const Status valid = validate_user_path(path, true);
    if (valid != Status::Ok) {
        return valid;
    }
    if (path != "/") {
        char path_buf[COGITOR_FS_PATH_MAX];
        detail::copy_path(path, path_buf, sizeof(path_buf));
        spiffs_stat s{};
        const int32_t res = SPIFFS_stat(&spiffs_, path_buf, &s);
        if (res >= 0) {
            return Status::InvalidArg;
        }
        if (res != SPIFFS_ERR_NOT_FOUND) {
            return map_api(spiffs_, res);
        }
        const Result<bool> children = has_children(path);
        if (!children) {
            return children.status();
        }
        if (!children.value()) {
            return Status::NotFound;
        }
    }

    spiffs_DIR dir{};
    if (SPIFFS_opendir(&spiffs_, "/", &dir) == nullptr) {
        return map_error(SPIFFS_errno(&spiffs_));
    }
    SPIFFS_clearerr(&spiffs_);

    char seen[kMaxVirtualDirs][SPIFFS_OBJ_NAME_LEN];
    int32_t seen_count = 0;
    Status result = Status::Ok;
    struct spiffs_dirent e{};
    while (SPIFFS_readdir(&dir, &e) != nullptr) {
        const char* raw = reinterpret_cast<const char*>(e.name);
        const size_t raw_len = strnlen(raw, SPIFFS_OBJ_NAME_LEN);
        if (raw_len >= SPIFFS_OBJ_NAME_LEN) {
            result = Status::InvalidArg;
            break;
        }
        if (!entry_under(raw, path)) {
            continue;
        }
        const char* rem = (path == "/") ? raw + 1 : raw + path.size() + 1;
        const char* slash = std::strchr(rem, '/');
        DirEntry entry{};
        if (slash != nullptr) {
            const size_t len = static_cast<size_t>(slash - rem);
            if (len == 0u || len >= COGITOR_FS_PATH_MAX) {
                result = Status::InvalidArg;
                break;
            }
            bool duplicate = false;
            for (int32_t i = 0; i < seen_count; ++i) {
                if (std::strncmp(seen[i], rem, len) == 0 && seen[i][len] == '\0') {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) {
                continue;
            }
            if (seen_count >= kMaxVirtualDirs) {
                result = Status::NoMem;
                break;
            }
            std::memcpy(seen[seen_count], rem, len);
            seen[seen_count][len] = '\0';
            ++seen_count;
            std::memcpy(entry.name, rem, len);
            entry.name[len] = '\0';
            entry.is_dir = true;
            entry.size = 0;
        } else {
            const size_t len = std::strlen(rem);
            if (len == 0u) {
                continue;
            }
            if (len >= COGITOR_FS_PATH_MAX) {
                result = Status::InvalidArg;
                break;
            }
            std::memcpy(entry.name, rem, len);
            entry.name[len] = '\0';
            entry.is_dir = false;
            entry.size = e.size;
        }
        if (!visitor(entry)) {
            break;
        }
    }
    if (result == Status::Ok) {
        const int32_t err = SPIFFS_errno(&spiffs_);
        if (err < 0) {
            result = map_error(err);
        }
    }
    SPIFFS_closedir(&dir);
    return result;
}

Result<VolumeInfo> SpiffsVolume::info()
{
    if (!mounted_) {
        return Status::Closed;
    }
    u32_t total = 0;
    u32_t used = 0;
    const int32_t res = SPIFFS_info(&spiffs_, &total, &used);
    if (res < 0) {
        return map_api(spiffs_, res);
    }
    VolumeInfo out{};
    out.total_bytes = total;
    out.used_bytes = used;
    return out;
}

} // namespace cogitor::fs

#endif // COGITOR_FS_HAVE_SPIFFS
