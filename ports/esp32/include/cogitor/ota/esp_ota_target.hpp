#pragma once

#include <cstdint>

#include "cogitor/ota/target.hpp"

namespace cogitor::ota::esp32 {

/// Installs a verified image through the ESP-IDF OTA API, which is what actually
/// changes the boot target on an ESP32: `BlockDeviceTarget` only writes bytes into
/// a partition and leaves otadata alone.
///
/// begin() selects the slot that follows the running one, write() streams the
/// chunks, finish() closes the image and marks the slot bootable. The image is
/// expected to be complete: `esp_ota_end` validates the header and, when the build
/// appends it, the image hash.
///
/// Requires a partition table with at least two app slots; with a single-app table
/// begin() returns NotFound because there is no slot to install into.
class EspOtaTarget final : public FirmwareTarget {
public:
    EspOtaTarget() noexcept = default;
    EspOtaTarget(const EspOtaTarget&) = delete;
    EspOtaTarget& operator=(const EspOtaTarget&) = delete;

    Status begin(uint64_t expected_size) override;
    Status write(std::span<const uint8_t> data) override;
    Status finish() override;
    void abort() noexcept override;

    /// Name of the slot chosen by the last begin() ("" while idle).
    const char* slot_label() const noexcept { return label_; }
    uint64_t slot_size() const noexcept { return slot_size_; }
    uint64_t bytes_written() const noexcept { return written_; }
    bool active() const noexcept { return handle_ != 0; }

private:
    const void* partition_ = nullptr;
    uintptr_t handle_ = 0;
    char label_[17] = {};
    uint64_t slot_size_ = 0;
    uint64_t expected_size_ = 0;
    uint64_t written_ = 0;
};

} // namespace cogitor::ota::esp32
