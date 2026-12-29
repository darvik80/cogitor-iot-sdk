#include "cogitor/hal/esp32.hpp"

#include <cstring>

#include "esp_partition.h"

namespace cogitor::hal::esp32 {

namespace {

Status map_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:
        return Status::Ok;
    case ESP_ERR_INVALID_ARG:
    case ESP_ERR_INVALID_SIZE:
        return Status::InvalidArg;
    case ESP_ERR_NO_MEM:
        return Status::NoMem;
    case ESP_ERR_NOT_SUPPORTED:
        return Status::Unsupported;
    case ESP_ERR_TIMEOUT:
        return Status::Timeout;
    case ESP_ERR_NOT_FOUND:
        return Status::NotFound;
    default:
        return Status::IoError;
    }
}

} // namespace

FlashBlockDevice::FlashBlockDevice(std::string_view label) noexcept
{
    if (!label.empty() && label.size() <= sizeof(label_) - 1u) {
        std::memcpy(label_, label.data(), label.size());
        label_[label.size()] = '\0';
        label_ok_ = true;
    } else if (label.empty()) {
        label_[0] = '\0';
        label_ok_ = true;
    }
}

FlashBlockDevice::~FlashBlockDevice()
{
    deinit();
}

Status FlashBlockDevice::init() noexcept
{
    deinit();
    if (!label_ok_) {
        return Status::InvalidArg;
    }
    const esp_partition_t* part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label_);
    if (part == nullptr) {
        return Status::NotFound;
    }
    if (part->readonly) {
        return Status::Unsupported;
    }
    if (part->size == 0u || part->erase_size == 0u) {
        return Status::InvalidArg;
    }
    partition_ = part;
    size_ = static_cast<uint32_t>(part->size);
    erase_size_ = static_cast<uint32_t>(part->erase_size);
    return Status::Ok;
}

void FlashBlockDevice::deinit() noexcept
{
    partition_ = nullptr;
    size_ = 0;
    erase_size_ = 0;
}

BlockDeviceInfo FlashBlockDevice::info() const
{
    if (partition_ == nullptr) {
        return {};
    }
    BlockDeviceInfo out{};
    out.capacity = size_;
    out.read_size = 1;
    out.program_size = 1;
    out.erase_size = erase_size_;
    return out;
}

Status FlashBlockDevice::read(uint64_t address, std::span<uint8_t> dst)
{
    if (partition_ == nullptr) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return Status::Ok;
    }
    if (address > size_ || dst.size() > size_ - address) {
        return Status::InvalidArg;
    }
    return map_error(esp_partition_read(static_cast<const esp_partition_t*>(partition_),
                                        static_cast<size_t>(address), dst.data(),
                                        dst.size()));
}

Status FlashBlockDevice::program(uint64_t address, std::span<const uint8_t> src)
{
    if (partition_ == nullptr) {
        return Status::Closed;
    }
    if (src.empty()) {
        return Status::Ok;
    }
    if (address > size_ || src.size() > size_ - address) {
        return Status::InvalidArg;
    }
    return map_error(esp_partition_write(static_cast<const esp_partition_t*>(partition_),
                                         static_cast<size_t>(address), src.data(),
                                         src.size()));
}

Status FlashBlockDevice::erase(uint64_t address, uint64_t size)
{
    if (partition_ == nullptr) {
        return Status::Closed;
    }
    if ((address % erase_size_) != 0u || (size % erase_size_) != 0u ||
        address > size_ || size > size_ - address) {
        return Status::InvalidArg;
    }
    if (size == 0u) {
        return Status::Ok;
    }
    return map_error(esp_partition_erase_range(
        static_cast<const esp_partition_t*>(partition_), static_cast<size_t>(address),
        static_cast<size_t>(size)));
}

Status FlashBlockDevice::sync()
{
    return partition_ == nullptr ? Status::Closed : Status::Ok;
}

} // namespace cogitor::hal::esp32
