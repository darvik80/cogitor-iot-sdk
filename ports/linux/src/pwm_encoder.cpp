#include "cogitor/hal/linux.hpp"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <unistd.h>

namespace cogitor::hal::linux {

namespace {

Status map_fs_errno(int err) noexcept
{
    switch (err) {
    case ENOENT:
    case ENODEV:
        return Status::NotFound;
    case EINVAL:
        return Status::InvalidArg;
    case EBUSY:
        return Status::Busy;
    default:
        return Status::IoError;
    }
}

Status write_sysfs(const char* path, std::string_view text) noexcept
{
    const int fd = ::open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return map_fs_errno(errno);
    }
    const ssize_t rc = ::write(fd, text.data(), text.size());
    const int err = errno;
    (void)::close(fd);
    if (rc < 0) {
        return map_fs_errno(err);
    }
    return static_cast<size_t>(rc) == text.size() ? Status::Ok : Status::IoError;
}

} // namespace

PwmSysfs::~PwmSysfs()
{
    close();
}

Status PwmSysfs::open(const char* chip_path) noexcept
{
    close();
    if (chip_path == nullptr || chip_path[0] == '\0') {
        return Status::InvalidArg;
    }
    const size_t len = std::strlen(chip_path);
    if (len > kMaxPath) {
        return Status::InvalidArg;
    }
    char probe[kMaxPath + 32];
    const int n = std::snprintf(probe, sizeof(probe), "%s/pwm%u", chip_path,
                                static_cast<unsigned>(channel_));
    if (n < 0 || static_cast<size_t>(n) >= sizeof(probe)) {
        return Status::InvalidArg;
    }
    const int fd = ::open(chip_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
        return map_fs_errno(errno);
    }
    (void)::close(fd);
    std::memcpy(chip_, chip_path, len);
    chip_[len] = '\0';
    opened_ = true;
    return Status::Ok;
}

void PwmSysfs::close() noexcept
{
    if (opened_) {
        if (begun_) {
            (void)write_attr_u64("enable", 0u);
        }
        if (exported_) {
            char text[16];
            const int n = std::snprintf(text, sizeof(text), "%u",
                                        static_cast<unsigned>(channel_));
            if (n > 0 && static_cast<size_t>(n) < sizeof(text)) {
                (void)write_chip_attr(
                    "unexport", std::string_view(text, static_cast<size_t>(n)));
            }
        }
    }
    chip_[0] = '\0';
    period_ns_ = 0;
    frequency_hz_ = 0;
    duty_bp_ = 0;
    opened_ = false;
    begun_ = false;
    enabled_ = false;
    exported_ = false;
}

Status PwmSysfs::write_attr(const char* attr, std::string_view text) noexcept
{
    char path[kMaxPath + 64];
    const int n = std::snprintf(path, sizeof(path), "%s/pwm%u/%s", chip_,
                                static_cast<unsigned>(channel_), attr);
    if (n < 0 || static_cast<size_t>(n) >= sizeof(path)) {
        return Status::InvalidArg;
    }
    return write_sysfs(path, text);
}

Status PwmSysfs::write_attr_u64(const char* attr, uint64_t value) noexcept
{
    char text[32];
    const int n = std::snprintf(text, sizeof(text), "%llu",
                                static_cast<unsigned long long>(value));
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(text)) {
        return Status::IoError;
    }
    return write_attr(attr, std::string_view(text, static_cast<size_t>(n)));
}

Status PwmSysfs::write_chip_attr(const char* attr, std::string_view text) noexcept
{
    char path[kMaxPath + 64];
    const int n = std::snprintf(path, sizeof(path), "%s/%s", chip_, attr);
    if (n < 0 || static_cast<size_t>(n) >= sizeof(path)) {
        return Status::InvalidArg;
    }
    return write_sysfs(path, text);
}

Status PwmSysfs::ensure_exported() noexcept
{
    if (exported_) {
        return Status::Ok;
    }
    char dir[kMaxPath + 32];
    const int dn = std::snprintf(dir, sizeof(dir), "%s/pwm%u", chip_,
                                 static_cast<unsigned>(channel_));
    if (dn < 0 || static_cast<size_t>(dn) >= sizeof(dir)) {
        return Status::InvalidArg;
    }
    if (::access(dir, F_OK) == 0) {
        return Status::Ok;
    }
    char text[16];
    const int n = std::snprintf(text, sizeof(text), "%u",
                                static_cast<unsigned>(channel_));
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(text)) {
        return Status::InvalidArg;
    }
    const Status st = write_chip_attr(
        "export", std::string_view(text, static_cast<size_t>(n)));
    if (st == Status::Ok) {
        exported_ = true;
    }
    return st;
}

Status PwmSysfs::apply_period_duty(uint64_t period_ns, uint16_t duty_bp,
                                   bool enable) noexcept
{
    Status st = write_attr_u64("enable", 0u);
    if (st != Status::Ok) {
        return st;
    }
    st = write_attr_u64("duty_cycle", 0u);
    if (st != Status::Ok) {
        return st;
    }
    st = write_attr_u64("period", period_ns);
    if (st != Status::Ok) {
        return st;
    }
    const uint64_t duty_ns = period_ns * duty_bp / kPwmDutyMax;
    st = write_attr_u64("duty_cycle", duty_ns);
    if (st != Status::Ok) {
        return st;
    }
    if (enable) {
        return write_attr_u64("enable", 1u);
    }
    return Status::Ok;
}

Status PwmSysfs::begin(const PwmConfig& cfg)
{
    begun_ = false;
    enabled_ = false;
    if (!opened_) {
        return Status::Closed;
    }
    if (cfg.frequency_hz == 0u || cfg.duty_bp > kPwmDutyMax) {
        return Status::InvalidArg;
    }
    const uint64_t period_ns = 1000000000ull / cfg.frequency_hz;
    if (period_ns == 0u) {
        return Status::InvalidArg;
    }
    Status st = ensure_exported();
    if (st != Status::Ok) {
        return st;
    }
    st = write_attr_u64("enable", 0u);
    if (st == Status::Ok) {
        st = write_attr_u64("duty_cycle", 0u);
    }
    if (st == Status::Ok) {
        st = write_attr_u64("period", period_ns);
    }
    if (st == Status::Ok) {
        st = write_attr(
            "polarity", cfg.inverted ? std::string_view("inversed")
                                     : std::string_view("normal"));
    }
    if (st == Status::Ok) {
        const uint64_t duty_ns = period_ns * cfg.duty_bp / kPwmDutyMax;
        st = write_attr_u64("duty_cycle", duty_ns);
    }
    if (st == Status::Ok) {
        st = write_attr_u64("enable", 0u);
    }
    if (st != Status::Ok) {
        return st;
    }
    period_ns_ = period_ns;
    frequency_hz_ = cfg.frequency_hz;
    duty_bp_ = cfg.duty_bp;
    begun_ = true;
    return Status::Ok;
}

Status PwmSysfs::set_frequency(uint32_t frequency_hz)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (frequency_hz == 0u) {
        return Status::InvalidArg;
    }
    const uint64_t period_ns = 1000000000ull / frequency_hz;
    if (period_ns == 0u) {
        return Status::InvalidArg;
    }
    const bool was_enabled = enabled_;
    const Status st = apply_period_duty(period_ns, duty_bp_, was_enabled);
    enabled_ = st == Status::Ok ? was_enabled : false;
    if (st != Status::Ok) {
        return st;
    }
    period_ns_ = period_ns;
    frequency_hz_ = frequency_hz;
    return Status::Ok;
}

Status PwmSysfs::set_duty(uint16_t duty_bp)
{
    if (!begun_) {
        return Status::Closed;
    }
    if (duty_bp > kPwmDutyMax) {
        return Status::InvalidArg;
    }
    const uint64_t duty_ns = period_ns_ * duty_bp / kPwmDutyMax;
    const Status st = write_attr_u64("duty_cycle", duty_ns);
    if (st != Status::Ok) {
        return st;
    }
    duty_bp_ = duty_bp;
    return Status::Ok;
}

Status PwmSysfs::set_enabled(bool enabled)
{
    if (!begun_) {
        return Status::Closed;
    }
    const Status st = write_attr_u64("enable", enabled ? 1u : 0u);
    if (st != Status::Ok) {
        return st;
    }
    enabled_ = enabled;
    return Status::Ok;
}

uint8_t GpioEncoder::sample() const noexcept
{
    return static_cast<uint8_t>((a_.read() ? 1u : 0u) | (b_.read() ? 2u : 0u));
}

Status GpioEncoder::begin(const EncoderConfig& cfg)
{
    begun_ = false;
    if (cfg.counts_per_rev == 0u) {
        return Status::InvalidArg;
    }
    cfg_ = cfg;
    count_ = 0;
    prev_state_ = sample();
    begun_ = true;
    return Status::Ok;
}

Result<int32_t> GpioEncoder::position()
{
    if (!begun_) {
        return Status::Closed;
    }
    static constexpr int8_t kQuadrature[16] = {
        0, 1, -1, 0,
        -1, 0, 0, 1,
        1, 0, 0, -1,
        0, -1, 1, 0,
    };
    const uint8_t cur = sample();
    count_ += kQuadrature[(prev_state_ << 2) | cur];
    prev_state_ = cur;
    int64_t value = count_;
    if (value > std::numeric_limits<int32_t>::max()) {
        value = std::numeric_limits<int32_t>::max();
    } else if (value < std::numeric_limits<int32_t>::min()) {
        value = std::numeric_limits<int32_t>::min();
    }
    if (cfg_.inverted) {
        value = -value;
    }
    if (value > std::numeric_limits<int32_t>::max()) {
        value = std::numeric_limits<int32_t>::max();
    } else if (value < std::numeric_limits<int32_t>::min()) {
        value = std::numeric_limits<int32_t>::min();
    }
    return static_cast<int32_t>(value);
}

Status GpioEncoder::reset()
{
    if (!begun_) {
        return Status::Closed;
    }
    count_ = 0;
    prev_state_ = sample();
    return Status::Ok;
}

} // namespace cogitor::hal::linux
