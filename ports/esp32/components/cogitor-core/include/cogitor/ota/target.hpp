#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"
#include "cogitor/hal/block_device.hpp"

namespace cogitor::ota {

/// Destination for a verified firmware image. The updater calls begin(), zero
/// or more write() calls, then finish() only after the SHA-256 matches; any
/// failure after begin() is followed by abort().
class FirmwareTarget {
public:
    virtual ~FirmwareTarget() = default;

    virtual Status begin(uint64_t expected_size) = 0;
    virtual Status write(std::span<const uint8_t> data) = 0;
    virtual Status finish() = 0;
    virtual void abort() noexcept = 0;
};

/// Writes a sequential image into a region of a hal::BlockDevice, erasing each
/// erase block before its first program. abort() resets the target handle; it
/// does not erase already written blocks.
class BlockDeviceTarget final : public FirmwareTarget {
public:
    /// offset and max_size must be erase-block aligned; max_size == 0 selects
    /// the region from offset to the end of the device.
    explicit BlockDeviceTarget(hal::BlockDevice& device, uint64_t offset = 0,
                               uint64_t max_size = 0) noexcept;

    Status begin(uint64_t expected_size) override;
    Status write(std::span<const uint8_t> data) override;
    Status finish() override;
    void abort() noexcept override;

    uint64_t bytes_written() const noexcept { return written_; }
    uint64_t region_size() const noexcept { return region_size_; }
    bool active() const noexcept { return active_; }

private:
    hal::BlockDevice& device_;
    uint64_t offset_ = 0;
    uint64_t max_size_ = 0;
    uint64_t region_size_ = 0;
    uint64_t erase_size_ = 0;
    uint64_t expected_size_ = 0;
    uint64_t written_ = 0;
    uint64_t erased_until_ = 0;
    bool active_ = false;
};

} // namespace cogitor::ota
