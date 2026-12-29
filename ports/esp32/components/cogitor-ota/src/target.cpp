#include "cogitor/ota/target.hpp"

namespace cogitor::ota {

BlockDeviceTarget::BlockDeviceTarget(hal::BlockDevice& device, uint64_t offset,
                                     uint64_t max_size) noexcept
    : device_(device), offset_(offset), max_size_(max_size)
{
}

Status BlockDeviceTarget::begin(uint64_t expected_size)
{
    if (active_) {
        return Status::Busy;
    }
    const hal::BlockDeviceInfo info = device_.info();
    if (info.erase_size == 0u || info.capacity == 0u ||
        (info.capacity % info.erase_size) != 0u) {
        return Status::InvalidArg;
    }
    const uint64_t erase = info.erase_size;
    if ((offset_ % erase) != 0u || offset_ >= info.capacity) {
        return Status::InvalidArg;
    }
    const uint64_t available = info.capacity - offset_;
    uint64_t region = available;
    if (max_size_ != 0u) {
        if ((max_size_ % erase) != 0u || max_size_ > available) {
            return Status::InvalidArg;
        }
        region = max_size_;
    }
    if (region == 0u || (region % erase) != 0u) {
        return Status::InvalidArg;
    }
    if (expected_size != 0u && expected_size > region) {
        return Status::Full;
    }
    region_size_ = region;
    erase_size_ = erase;
    expected_size_ = expected_size;
    written_ = 0;
    erased_until_ = 0;
    active_ = true;
    return Status::Ok;
}

Status BlockDeviceTarget::write(std::span<const uint8_t> data)
{
    if (!active_) {
        return Status::InvalidArg;
    }
    if (data.empty()) {
        return Status::Ok;
    }
    if (data.size() > region_size_ - written_) {
        return Status::Full;
    }
    const uint64_t end = written_ + data.size();
    const uint64_t end_blocks = ((end - 1u) / erase_size_ + 1u) * erase_size_;
    while (erased_until_ < end_blocks) {
        const Status st = device_.erase(offset_ + erased_until_, erase_size_);
        if (st != Status::Ok) {
            return st;
        }
        erased_until_ += erase_size_;
    }
    const Status st = device_.program(offset_ + written_, data);
    if (st != Status::Ok) {
        return st;
    }
    written_ = end;
    return Status::Ok;
}

Status BlockDeviceTarget::finish()
{
    if (!active_) {
        return Status::InvalidArg;
    }
    if (expected_size_ != 0u && written_ != expected_size_) {
        return Status::InvalidArg;
    }
    const Status st = device_.sync();
    if (st != Status::Ok) {
        return st;
    }
    active_ = false;
    return Status::Ok;
}

void BlockDeviceTarget::abort() noexcept
{
    active_ = false;
    expected_size_ = 0;
    written_ = 0;
    erased_until_ = 0;
}

} // namespace cogitor::ota
