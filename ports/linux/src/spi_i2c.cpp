#include "cogitor/hal/linux.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace cogitor::hal::linux {

namespace {

Status map_bus_errno(int err) noexcept
{
    switch (err) {
    case ENOENT:
    case ENODEV:
    case ENXIO:
    case EREMOTEIO:
        return Status::NotFound;
    case EINVAL:
        return Status::InvalidArg;
    case EBUSY:
        return Status::Busy;
    case ETIMEDOUT:
        return Status::Timeout;
    default:
        return Status::IoError;
    }
}

} // namespace

SpiDev::~SpiDev()
{
    close();
}

Status SpiDev::open(const char* device_path) noexcept
{
    close();
    begun_ = false;
    if (device_path == nullptr || device_path[0] == '\0') {
        return Status::InvalidArg;
    }
    const int fd = ::open(device_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return map_bus_errno(errno);
    }
    fd_ = fd;
    return Status::Ok;
}

void SpiDev::close() noexcept
{
    begun_ = false;
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

Status SpiDev::begin(const SpiConfig& cfg)
{
    begun_ = false;
    if (fd_ < 0) {
        return Status::Closed;
    }
    if (cfg.clock_hz == 0u || static_cast<uint8_t>(cfg.mode) > 3u) {
        return Status::InvalidArg;
    }
    uint8_t mode = static_cast<uint8_t>(cfg.mode);
    if (cfg.lsb_first) {
        mode |= SPI_LSB_FIRST;
    }
    uint8_t bits = 8;
    uint32_t speed = cfg.clock_hz;
    if (::ioctl(fd_, SPI_IOC_WR_MODE, &mode) < 0 ||
        ::ioctl(fd_, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ::ioctl(fd_, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        return map_bus_errno(errno);
    }
    cfg_ = cfg;
    begun_ = true;
    return Status::Ok;
}

Status SpiDev::transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx)
{
    if (!begun_ || fd_ < 0) {
        return Status::Closed;
    }
    if (tx.empty() && rx.empty()) {
        return Status::Ok;
    }
    if (!tx.empty() && !rx.empty() && tx.size() != rx.size()) {
        return Status::InvalidArg;
    }

    if (rx.empty()) {
        spi_ioc_transfer tr{};
        tr.tx_buf = reinterpret_cast<unsigned long>(tx.data());
        tr.rx_buf = 0;
        tr.len = static_cast<uint32_t>(tx.size());
        tr.speed_hz = cfg_.clock_hz;
        tr.bits_per_word = 8;
        tr.delay_usecs = 0;
        tr.cs_change = 0;
        const int rc = ::ioctl(fd_, SPI_IOC_MESSAGE(1), &tr);
        if (rc == static_cast<int>(tx.size())) {
            return Status::Ok;
        }
        return rc < 0 ? map_bus_errno(errno) : Status::IoError;
    }

    if (!tx.empty()) {
        spi_ioc_transfer tr{};
        tr.tx_buf = reinterpret_cast<unsigned long>(tx.data());
        tr.rx_buf = reinterpret_cast<unsigned long>(rx.data());
        tr.len = static_cast<uint32_t>(rx.size());
        tr.speed_hz = cfg_.clock_hz;
        tr.bits_per_word = 8;
        const int rc = ::ioctl(fd_, SPI_IOC_MESSAGE(1), &tr);
        if (rc == static_cast<int>(rx.size())) {
            return Status::Ok;
        }
        return rc < 0 ? map_bus_errno(errno) : Status::IoError;
    }

    // Read-only transfers clock out 0xFF as required by the HAL contract.
    uint8_t ff[64];
    std::memset(ff, 0xFF, sizeof(ff));
    size_t done = 0;
    while (done < rx.size()) {
        const size_t chunk = (rx.size() - done) < sizeof(ff) ? (rx.size() - done) : sizeof(ff);
        spi_ioc_transfer tr{};
        tr.tx_buf = reinterpret_cast<unsigned long>(ff);
        tr.rx_buf = reinterpret_cast<unsigned long>(rx.data() + done);
        tr.len = static_cast<uint32_t>(chunk);
        tr.speed_hz = cfg_.clock_hz;
        tr.bits_per_word = 8;
        const int rc = ::ioctl(fd_, SPI_IOC_MESSAGE(1), &tr);
        if (rc != static_cast<int>(chunk)) {
            return rc < 0 ? map_bus_errno(errno) : Status::IoError;
        }
        done += chunk;
    }
    return Status::Ok;
}

I2cDev::~I2cDev()
{
    close();
}

Status I2cDev::open(const char* device_path) noexcept
{
    close();
    begun_ = false;
    if (device_path == nullptr || device_path[0] == '\0') {
        return Status::InvalidArg;
    }
    const int fd = ::open(device_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return map_bus_errno(errno);
    }
    fd_ = fd;
    return Status::Ok;
}

void I2cDev::close() noexcept
{
    begun_ = false;
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

Status I2cDev::begin(const I2cConfig& cfg)
{
    begun_ = false;
    if (fd_ < 0) {
        return Status::Closed;
    }
    if (cfg.clock_hz == 0u) {
        return Status::InvalidArg;
    }
    cfg_ = cfg;
    begun_ = true;
    return Status::Ok;
}

Status I2cDev::write(uint8_t address, std::span<const uint8_t> data)
{
    if (!begun_ || fd_ < 0) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    i2c_msg msg{};
    msg.addr = address;
    msg.flags = 0;
    msg.len = static_cast<uint16_t>(data.size());
    msg.buf = data.empty() ? nullptr : const_cast<uint8_t*>(data.data());
    i2c_rdwr_ioctl_data io{};
    io.msgs = &msg;
    io.nmsgs = 1;
    const int rc = ::ioctl(fd_, I2C_RDWR, &io);
    if (rc < 0) {
        return map_bus_errno(errno);
    }
    return rc == 1 ? Status::Ok : Status::NotFound;
}

Status I2cDev::read(uint8_t address, std::span<uint8_t> dst)
{
    if (!begun_ || fd_ < 0) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    if (dst.empty()) {
        return Status::Ok;
    }
    i2c_msg msg{};
    msg.addr = address;
    msg.flags = I2C_M_RD;
    msg.len = static_cast<uint16_t>(dst.size());
    msg.buf = dst.data();
    i2c_rdwr_ioctl_data io{};
    io.msgs = &msg;
    io.nmsgs = 1;
    const int rc = ::ioctl(fd_, I2C_RDWR, &io);
    if (rc < 0) {
        return map_bus_errno(errno);
    }
    return rc == 1 ? Status::Ok : Status::NotFound;
}

Status I2cDev::write_read(uint8_t address, std::span<const uint8_t> tx,
                          std::span<uint8_t> rx)
{
    if (tx.empty() && rx.empty()) {
        return write(address, {});
    }
    if (rx.empty()) {
        return write(address, tx);
    }
    if (tx.empty()) {
        return read(address, rx);
    }
    if (!begun_ || fd_ < 0) {
        return Status::Closed;
    }
    if (address > 0x7Fu) {
        return Status::InvalidArg;
    }
    i2c_msg msgs[2]{};
    msgs[0].addr = address;
    msgs[0].flags = 0;
    msgs[0].len = static_cast<uint16_t>(tx.size());
    msgs[0].buf = const_cast<uint8_t*>(tx.data());
    msgs[1].addr = address;
    msgs[1].flags = I2C_M_RD;
    msgs[1].len = static_cast<uint16_t>(rx.size());
    msgs[1].buf = rx.data();
    i2c_rdwr_ioctl_data io{};
    io.msgs = msgs;
    io.nmsgs = 2;
    const int rc = ::ioctl(fd_, I2C_RDWR, &io);
    if (rc < 0) {
        return map_bus_errno(errno);
    }
    return rc == 2 ? Status::Ok : Status::NotFound;
}

} // namespace cogitor::hal::linux
