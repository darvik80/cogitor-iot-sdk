#include "cogitor/hal/esp32.hpp"

#include <cstddef>
#include <cstdint>

#include "esp_err.h"
#include "nvs.h"

namespace cogitor::hal::esp32 {

namespace {

void copy_bounded(char* dst, size_t dst_size, std::string_view src) noexcept
{
    const size_t n = src.size() < dst_size - 1 ? src.size() : dst_size - 1;
    for (size_t i = 0; i < n; ++i) {
        dst[i] = src[i];
    }
    dst[n] = '\0';
}

void make_nvs_key(std::string_view key, char suffix, char out[16]) noexcept
{
    uint64_t hash = 14695981039346656037ull;
    for (const char c : key) {
        hash ^= static_cast<uint8_t>(c);
        hash *= 1099511628211ull;
    }
    static constexpr char kHex[] = "0123456789abcdef";
    for (int i = 13; i >= 0; --i) {
        out[i] = kHex[hash & 0xFull];
        hash >>= 4;
    }
    out[14] = suffix;
    out[15] = '\0';
}

Status map_error(esp_err_t err) noexcept
{
    switch (err) {
    case ESP_OK:
        return Status::Ok;
    case ESP_ERR_NVS_NOT_FOUND:
        return Status::NotFound;
    case ESP_ERR_NVS_NOT_ENOUGH_SPACE:
    case ESP_ERR_NVS_VALUE_TOO_LONG:
    case ESP_ERR_NVS_INVALID_LENGTH:
    case ESP_ERR_NO_MEM:
        return Status::NoMem;
    case ESP_ERR_INVALID_ARG:
    case ESP_ERR_NVS_INVALID_NAME:
    case ESP_ERR_NVS_INVALID_HANDLE:
    case ESP_ERR_NVS_KEY_TOO_LONG:
        return Status::InvalidArg;
    default:
        return Status::IoError;
    }
}

} // namespace

NvsStorage::NvsStorage(std::string_view ns, std::string_view partition) noexcept
{
    copy_bounded(ns_, sizeof(ns_), ns);
    copy_bounded(partition_, sizeof(partition_), partition);
}

NvsStorage::~NvsStorage()
{
    if (initialized_) {
        nvs_close(static_cast<nvs_handle_t>(handle_));
        initialized_ = false;
        handle_ = 0;
    }
}

Status NvsStorage::init() noexcept
{
    if (initialized_) {
        return Status::Ok;
    }
    if (ns_[0] == '\0') {
        return Status::InvalidArg;
    }
    nvs_handle_t handle = 0;
    esp_err_t err = ESP_FAIL;
    if (partition_[0] != '\0') {
        err = nvs_open_from_partition(partition_, ns_, NVS_READWRITE, &handle);
    } else {
        err = nvs_open(ns_, NVS_READWRITE, &handle);
    }
    if (err != ESP_OK) {
        return map_error(err);
    }
    handle_ = static_cast<uint32_t>(handle);
    initialized_ = true;
    return Status::Ok;
}

Result<size_t> NvsStorage::get(std::string_view key, std::span<uint8_t> dst)
{
    const Status ready = init();
    if (ready != Status::Ok) {
        return ready;
    }
    if (key.empty()) {
        return Status::InvalidArg;
    }
    char blob_key[16] = {};
    char empty_key[16] = {};
    make_nvs_key(key, 'b', blob_key);
    make_nvs_key(key, 'e', empty_key);

    const nvs_handle_t h = static_cast<nvs_handle_t>(handle_);
    size_t len = 0;
    esp_err_t err = nvs_get_blob(h, blob_key, nullptr, &len);
    if (err == ESP_OK) {
        if (len == 0) {
            return size_t{0};
        }
        if (dst.size() < len) {
            return Status::NoMem;
        }
        size_t stored_len = len;
        err = nvs_get_blob(h, blob_key, dst.data(), &stored_len);
        if (err != ESP_OK) {
            return map_error(err);
        }
        return stored_len;
    }
    if (err != ESP_ERR_NVS_NOT_FOUND) {
        return map_error(err);
    }

    uint8_t marker = 0;
    err = nvs_get_u8(h, empty_key, &marker);
    if (err == ESP_OK) {
        return size_t{0};
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return Status::NotFound;
    }
    return map_error(err);
}

Status NvsStorage::set(std::string_view key, std::span<const uint8_t> value)
{
    const Status ready = init();
    if (ready != Status::Ok) {
        return ready;
    }
    if (key.empty()) {
        return Status::InvalidArg;
    }
    char blob_key[16] = {};
    char empty_key[16] = {};
    make_nvs_key(key, 'b', blob_key);
    make_nvs_key(key, 'e', empty_key);

    const nvs_handle_t h = static_cast<nvs_handle_t>(handle_);
    for (const char* k : {blob_key, empty_key}) {
        const esp_err_t err = nvs_erase_key(h, k);
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
            return map_error(err);
        }
    }
    const esp_err_t err = value.empty()
        ? nvs_set_u8(h, empty_key, 0)
        : nvs_set_blob(h, blob_key, value.data(), value.size());
    if (err != ESP_OK) {
        return map_error(err);
    }
    return Status::Ok;
}

Status NvsStorage::erase(std::string_view key)
{
    const Status ready = init();
    if (ready != Status::Ok) {
        return ready;
    }
    if (key.empty()) {
        return Status::InvalidArg;
    }
    char blob_key[16] = {};
    char empty_key[16] = {};
    make_nvs_key(key, 'b', blob_key);
    make_nvs_key(key, 'e', empty_key);

    const nvs_handle_t h = static_cast<nvs_handle_t>(handle_);
    bool removed = false;
    for (const char* k : {blob_key, empty_key}) {
        const esp_err_t err = nvs_erase_key(h, k);
        if (err == ESP_OK) {
            removed = true;
        } else if (err != ESP_ERR_NVS_NOT_FOUND) {
            return map_error(err);
        }
    }
    return removed ? Status::Ok : Status::NotFound;
}

Status NvsStorage::commit()
{
    const Status ready = init();
    if (ready != Status::Ok) {
        return ready;
    }
    return map_error(nvs_commit(static_cast<nvs_handle_t>(handle_)));
}

} // namespace cogitor::hal::esp32
