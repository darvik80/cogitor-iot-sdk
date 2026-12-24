#include "cogitor/hal/linux.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace cogitor::hal::linux {

namespace {

bool valid_key(std::string_view key) noexcept
{
    if (key.empty() || key.size() > FileStorage::kMaxKey || key == "." || key == "..") {
        return false;
    }
    for (char c : key) {
        const bool alnum =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alnum && c != '.' && c != '_' && c != '-') {
            return false;
        }
    }
    return true;
}

bool format_path(const char* dir, const char* prefix, std::string_view key, const char* suffix,
                 char* out, size_t cap) noexcept
{
    const int n = std::snprintf(out, cap, "%s/%s%.*s%s", dir, prefix,
                                static_cast<int>(key.size()), key.data(), suffix);
    return n > 0 && static_cast<size_t>(n) < cap;
}

bool write_all(int fd, const uint8_t* data, size_t size) noexcept
{
    while (size > 0) {
        const ssize_t n = ::write(fd, data, size);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        data += n;
        size -= static_cast<size_t>(n);
    }
    return true;
}

} // namespace

FileStorage::FileStorage(std::string_view dir) noexcept
{
    if (dir.empty() || dir.size() > kMaxDir) {
        return;
    }
    std::memcpy(dir_, dir.data(), dir.size());
    dir_[dir.size()] = '\0';
    if (::mkdir(dir_, 0700) != 0 && errno != EEXIST) {
        return;
    }
    struct stat st{};
    ok_ = ::stat(dir_, &st) == 0 && S_ISDIR(st.st_mode);
}

Result<size_t> FileStorage::get(std::string_view key, std::span<uint8_t> dst)
{
    if (!valid_key(key)) {
        return Status::InvalidArg;
    }
    if (!ok_) {
        return Status::IoError;
    }
    char path[kMaxDir + kMaxKey + 2];
    if (!format_path(dir_, "", key, "", path, sizeof(path))) {
        return Status::InvalidArg;
    }
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return errno == ENOENT ? Status::NotFound : Status::IoError;
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || st.st_size < 0) {
        ::close(fd);
        return Status::IoError;
    }
    const size_t size = static_cast<size_t>(st.st_size);
    if (size > dst.size()) {
        ::close(fd);
        return Status::NoMem;
    }
    size_t done = 0;
    while (done < size) {
        const ssize_t n = ::read(fd, dst.data() + done, size - done);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ::close(fd);
            return Status::IoError;
        }
        if (n == 0) {
            break;
        }
        done += static_cast<size_t>(n);
    }
    ::close(fd);
    return done;
}

Status FileStorage::set(std::string_view key, std::span<const uint8_t> value)
{
    if (!valid_key(key)) {
        return Status::InvalidArg;
    }
    if (!ok_) {
        return Status::IoError;
    }
    char path[kMaxDir + kMaxKey + 2];
    char tmp[kMaxDir + kMaxKey + 8];
    if (!format_path(dir_, "", key, "", path, sizeof(path)) ||
        !format_path(dir_, ".", key, ".tmp", tmp, sizeof(tmp))) {
        return Status::InvalidArg;
    }
    const int fd = ::open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return Status::IoError;
    }
    bool written = write_all(fd, value.data(), value.size());
    if (written && ::fsync(fd) != 0) {
        written = false;
    }
    if (::close(fd) != 0) {
        written = false;
    }
    if (!written) {
        ::unlink(tmp);
        return Status::IoError;
    }
    if (::rename(tmp, path) != 0) {
        ::unlink(tmp);
        return Status::IoError;
    }
    return Status::Ok;
}

Status FileStorage::erase(std::string_view key)
{
    if (!valid_key(key)) {
        return Status::InvalidArg;
    }
    if (!ok_) {
        return Status::IoError;
    }
    char path[kMaxDir + kMaxKey + 2];
    if (!format_path(dir_, "", key, "", path, sizeof(path))) {
        return Status::InvalidArg;
    }
    if (::unlink(path) != 0) {
        return errno == ENOENT ? Status::NotFound : Status::IoError;
    }
    return Status::Ok;
}

Status FileStorage::commit()
{
    if (!ok_) {
        return Status::IoError;
    }
    const int fd = ::open(dir_, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        return Status::IoError;
    }
    const int rc = ::fsync(fd);
    ::close(fd);
    return rc == 0 ? Status::Ok : Status::IoError;
}

} // namespace cogitor::hal::linux
