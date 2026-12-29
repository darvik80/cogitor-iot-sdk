#include "cogitor/ota/esp_ota_target.hpp"

#include <cstring>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"

namespace cogitor::ota::esp32 {

namespace {

constexpr const char* kTag = "cogitor-ota";

Status map_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:
        return Status::Ok;
    case ESP_ERR_INVALID_ARG:
    case ESP_ERR_INVALID_SIZE:
    case ESP_ERR_INVALID_STATE:
    case ESP_ERR_OTA_VALIDATE_FAILED:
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

Status EspOtaTarget::begin(uint64_t expected_size)
{
    if (handle_ != 0) {
        return Status::Busy;
    }
    const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
    if (part == nullptr) {
        ESP_LOGE(kTag, "no update partition: the table needs two app slots for OTA");
        return Status::NotFound;
    }
    if (part->size == 0u || (expected_size != 0u && expected_size > part->size)) {
        ESP_LOGE(kTag, "image %llu B does not fit %s (%u B)", static_cast<unsigned long long>(expected_size),
                 part->label, static_cast<unsigned>(part->size));
        return Status::Full;
    }
    esp_ota_handle_t handle = 0;
    const esp_err_t err = esp_ota_begin(part, OTA_SIZE_UNKNOWN, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_ota_begin(%s) failed: %s", part->label, esp_err_to_name(err));
        return map_error(err);
    }
    partition_ = part;
    handle_ = static_cast<uintptr_t>(handle);
    slot_size_ = part->size;
    expected_size_ = expected_size;
    written_ = 0;
    std::memset(label_, 0, sizeof(label_));
    std::memcpy(label_, part->label, sizeof(label_) - 1u);
    const esp_partition_t* running = esp_ota_get_running_partition();
    ESP_LOGI(kTag, "installing into %s (%u B), running from %s", part->label,
             static_cast<unsigned>(part->size),
             running != nullptr ? running->label : "?");
    return Status::Ok;
}

Status EspOtaTarget::write(std::span<const uint8_t> data)
{
    if (handle_ == 0) {
        return Status::InvalidArg;
    }
    if (data.empty()) {
        return Status::Ok;
    }
    if (data.size() > slot_size_ - written_) {
        return Status::Full;
    }
    const esp_err_t err = esp_ota_write(static_cast<esp_ota_handle_t>(handle_), data.data(),
                                       data.size());
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_ota_write at %llu failed: %s",
                 static_cast<unsigned long long>(written_), esp_err_to_name(err));
        return map_error(err);
    }
    written_ += data.size();
    return Status::Ok;
}

Status EspOtaTarget::finish()
{
    if (handle_ == 0) {
        return Status::InvalidArg;
    }
    esp_err_t err = esp_ota_end(static_cast<esp_ota_handle_t>(handle_));
    handle_ = 0;
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_ota_end failed: %s", esp_err_to_name(err));
        partition_ = nullptr;
        return map_error(err);
    }
    if (expected_size_ != 0u && written_ != expected_size_) {
        ESP_LOGE(kTag, "image incomplete: %llu of %llu B", static_cast<unsigned long long>(written_),
                 static_cast<unsigned long long>(expected_size_));
        partition_ = nullptr;
        return Status::InvalidArg;
    }
    err = esp_ota_set_boot_partition(static_cast<const esp_partition_t*>(partition_));
    partition_ = nullptr;
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(err));
        return map_error(err);
    }
    ESP_LOGI(kTag, "%s committed as the boot slot after %llu B", label_,
             static_cast<unsigned long long>(written_));
    return Status::Ok;
}

void EspOtaTarget::abort() noexcept
{
    if (handle_ != 0) {
        const esp_err_t err = esp_ota_abort(static_cast<esp_ota_handle_t>(handle_));
        if (err != ESP_OK) {
            ESP_LOGW(kTag, "esp_ota_abort failed: %s", esp_err_to_name(err));
        }
        handle_ = 0;
    }
    partition_ = nullptr;
    written_ = 0;
    expected_size_ = 0;
}

} // namespace cogitor::ota::esp32
