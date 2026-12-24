#include "cogitor/hal/linux.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/gpio.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace cogitor::hal::linux {

GpioLine::~GpioLine()
{
    close();
}

Status GpioLine::begin(const char* chip_path, uint32_t line, bool output, bool initial) noexcept
{
    close();
    if (chip_path == nullptr || chip_path[0] == '\0') {
        return Status::InvalidArg;
    }
    const int chip = ::open(chip_path, O_RDWR | O_CLOEXEC);
    if (chip < 0) {
        return Status::IoError;
    }
    gpiohandle_request req{};
    req.lineoffsets[0] = line;
    req.flags = output ? GPIOHANDLE_REQUEST_OUTPUT : GPIOHANDLE_REQUEST_INPUT;
    req.default_values[0] = initial ? 1 : 0;
    req.lines = 1;
    std::snprintf(req.consumer_label, sizeof(req.consumer_label), "cogitor");
    const int rc = ::ioctl(chip, GPIO_GET_LINEHANDLE_IOCTL, &req);
    const int err = errno;
    ::close(chip);
    if (rc < 0) {
        return err == EBUSY ? Status::Busy : Status::IoError;
    }
    fd_ = req.fd;
    level_ = initial;
    return Status::Ok;
}

void GpioLine::close() noexcept
{
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

void GpioLine::write(bool high) noexcept
{
    if (fd_ < 0) {
        level_ = high;
        return;
    }
    gpiohandle_data data{};
    data.values[0] = high ? 1 : 0;
    if (::ioctl(fd_, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &data) == 0) {
        level_ = high;
    }
}

bool GpioLine::read() const noexcept
{
    if (fd_ < 0) {
        return level_;
    }
    gpiohandle_data data{};
    if (::ioctl(fd_, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &data) == 0) {
        const_cast<GpioLine*>(this)->level_ = data.values[0] != 0;
    }
    return level_;
}

} // namespace cogitor::hal::linux
