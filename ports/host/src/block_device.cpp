#include "cogitor/hal/host.hpp"

#include <algorithm>
#include <cstring>

namespace cogitor::hal::host {

MemoryBlockDevice::MemoryBlockDevice(uint32_t capacity, uint32_t erase_size,
                                     uint32_t read_size, uint32_t program_size)
{
    if (erase_size == 0u) {
        erase_size = 1u;
    }
    if (read_size == 0u) {
        read_size = 1u;
    }
    if (program_size == 0u) {
        program_size = 1u;
    }
    const uint32_t usable = capacity - (capacity % erase_size);
    info_.capacity = usable;
    info_.read_size = read_size;
    info_.program_size = program_size;
    info_.erase_size = erase_size;
    data_.assign(usable, 0xFFu);
}

BlockDeviceInfo MemoryBlockDevice::info() const
{
    return info_;
}

Status MemoryBlockDevice::read(uint64_t address, std::span<uint8_t> dst)
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (dst.empty()) {
        return Status::Ok;
    }
    if (address > info_.capacity || dst.size() > info_.capacity - address) {
        return Status::InvalidArg;
    }
    ++read_calls_;
    std::memcpy(dst.data(), data_.data() + static_cast<size_t>(address), dst.size());
    return Status::Ok;
}

Status MemoryBlockDevice::program(uint64_t address, std::span<const uint8_t> src)
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if (src.empty()) {
        return Status::Ok;
    }
    if (address > info_.capacity || src.size() > info_.capacity - address) {
        return Status::InvalidArg;
    }
    ++program_calls_;
    std::memcpy(data_.data() + static_cast<size_t>(address), src.data(), src.size());
    return Status::Ok;
}

Status MemoryBlockDevice::erase(uint64_t address, uint64_t size)
{
    if (error_ != Status::Ok) {
        return error_;
    }
    if ((address % info_.erase_size) != 0u || (size % info_.erase_size) != 0u ||
        address > info_.capacity || size > info_.capacity - address) {
        return Status::InvalidArg;
    }
    if (size == 0u) {
        return Status::Ok;
    }
    ++erase_calls_;
    std::memset(data_.data() + static_cast<size_t>(address), 0xFF,
                static_cast<size_t>(size));
    return Status::Ok;
}

Status MemoryBlockDevice::sync()
{
    ++sync_calls_;
    return error_;
}

void MemoryBlockDevice::fill(uint8_t value)
{
    std::fill(data_.begin(), data_.end(), value);
}

void MemoryBlockDevice::clear_counters() noexcept
{
    read_calls_ = 0;
    program_calls_ = 0;
    erase_calls_ = 0;
    sync_calls_ = 0;
}

} // namespace cogitor::hal::host
