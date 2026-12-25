#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"
#include "cogitor/hal/block_device.hpp"
#include "cogitor/hal/sdio.hpp"

namespace cogitor::fs {

struct SdCardConfig {
    uint32_t init_clock_hz = 400000;
    uint32_t max_clock_hz = 25000000;
    uint8_t bus_width = 4; ///< 1 or 4 data lines.
    uint32_t init_timeout_ms = 1000;
    uint32_t timeout_ms = 1000;
};

struct SdCardInfo {
    bool high_capacity = false;
    uint8_t version = 1;
    uint16_t rca = 0;
    uint32_t sectors = 0;

    uint64_t capacity_bytes() const noexcept
    {
        return static_cast<uint64_t>(sectors) * 512u;
    }
};

/// SD card protocol driver over a raw hal::Sdio host controller. Uses
/// single-block CMD17/CMD24 transfers and exposes 512-byte sectors through a
/// byte-addressed BlockDevice with 4 KiB erase blocks.
class SdCardBlockDevice final : public hal::BlockDevice {
public:
    explicit SdCardBlockDevice(hal::Sdio& sdio, const SdCardConfig& cfg = {}) noexcept;
    ~SdCardBlockDevice() override;
    SdCardBlockDevice(const SdCardBlockDevice&) = delete;
    SdCardBlockDevice& operator=(const SdCardBlockDevice&) = delete;

    Status init();
    void deinit() noexcept;
    bool initialized() const noexcept { return initialized_; }
    const SdCardInfo& card_info() const noexcept { return info_; }

    hal::BlockDeviceInfo info() const override;
    Status read(uint64_t address, std::span<uint8_t> dst) override;
    Status program(uint64_t address, std::span<const uint8_t> src) override;
    Status erase(uint64_t address, uint64_t size) override;
    Status sync() override;

private:
    Status send(uint8_t index, uint32_t arg, hal::SdioResponseType type,
                hal::SdioResponse* out = nullptr);
    Status app_command(uint8_t index, uint32_t arg, hal::SdioResponseType type,
                       hal::SdioResponse* out = nullptr);
    Status read_sector(uint32_t sector, uint8_t (&buf)[512]);
    Status write_sector(uint32_t sector, const uint8_t (&buf)[512]);
    Status wait_ready();

    hal::Sdio& sdio_;
    SdCardConfig cfg_{};
    SdCardInfo info_{};
    bool initialized_ = false;
    uint32_t capacity_ = 0;
};

} // namespace cogitor::fs
