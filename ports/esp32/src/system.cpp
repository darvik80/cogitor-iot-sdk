#include "cogitor/hal/system.hpp"

#include <cstddef>

#include "cogitor/hal/esp32.hpp"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace {

esp_netif_t* resolve_netif() noexcept
{
    esp_netif_t* netif = esp_netif_get_default_netif();
    if (netif == nullptr) {
        netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    }
    if (netif == nullptr) {
        netif = esp_netif_get_handle_from_ifkey("ETH_DEF");
    }
    return netif;
}

esp_log_level_t map_log_level(cogitor::hal::LogLevel level) noexcept
{
    switch (level) {
    case cogitor::hal::LogLevel::Debug: return ESP_LOG_DEBUG;
    case cogitor::hal::LogLevel::Info:  return ESP_LOG_INFO;
    case cogitor::hal::LogLevel::Warn:  return ESP_LOG_WARN;
    case cogitor::hal::LogLevel::Error: return ESP_LOG_ERROR;
    }
    return ESP_LOG_INFO;
}

} // namespace

namespace cogitor::hal {

namespace esp32 {

uint32_t clock_now_ms() noexcept
{
    const int64_t us = esp_timer_get_time();
    return us > 0 ? static_cast<uint32_t>(static_cast<uint64_t>(us) / 1000ull) : 0u;
}

} // namespace esp32

uint32_t now_ms() noexcept { return esp32::clock_now_ms(); }

uint64_t uptime_s() noexcept
{
    const int64_t us = esp_timer_get_time();
    return us > 0 ? static_cast<uint64_t>(us) / 1000000ull : 0ull;
}

void delay_ms(uint32_t ms) noexcept
{
    if (ms == 0u) {
        return;
    }
    TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks == 0) {
        ticks = 1;
    }
    vTaskDelay(ticks);
}

void reboot(uint32_t delay_ms) noexcept
{
    if (delay_ms > 0u) {
        TickType_t ticks = pdMS_TO_TICKS(delay_ms);
        if (ticks == 0) {
            ticks = 1;
        }
        vTaskDelay(ticks);
    }
    esp_restart();
    for (;;) {
    }
}

bool random(std::span<uint8_t> out) noexcept
{
    if (out.empty()) {
        return true;
    }
    esp_fill_random(out.data(), out.size());
    return true;
}

bool net_up() noexcept
{
    esp_netif_t* const netif = resolve_netif();
    return netif != nullptr && esp_netif_is_netif_up(netif);
}

Result<IpAddress> net_ip() noexcept
{
    esp_netif_t* const netif = resolve_netif();
    if (netif == nullptr || !esp_netif_is_netif_up(netif)) {
        return Status::NotFound;
    }
    esp_netif_ip_info_t info{};
    if (esp_netif_get_ip_info(netif, &info) != ESP_OK) {
        return Status::IoError;
    }
    if (info.ip.addr == 0u) {
        return Status::NotFound;
    }
    char buf[16] = {};
    if (esp_ip4addr_ntoa(&info.ip, buf, sizeof(buf)) == nullptr) {
        return Status::IoError;
    }
    IpAddress addr;
    if (!addr.assign(buf)) {
        return Status::IoError;
    }
    return addr;
}

void log_write(LogLevel level, std::string_view tag, std::string_view msg) noexcept
{
    char tag_buf[32] = {};
    const size_t n = tag.size() < sizeof(tag_buf) - 1 ? tag.size() : sizeof(tag_buf) - 1;
    for (size_t i = 0; i < n; ++i) {
        tag_buf[i] = tag[i];
    }
    if (tag_buf[0] == '\0') {
        tag_buf[0] = 'c';
        tag_buf[1] = 'o';
        tag_buf[2] = 'g';
        tag_buf[3] = 'i';
        tag_buf[4] = 't';
        tag_buf[5] = 'o';
        tag_buf[6] = 'r';
    }
    const char* const text = msg.empty() ? "" : msg.data();
    esp_log_write(map_log_level(level), tag_buf, "%.*s", static_cast<int>(msg.size()), text);
}

} // namespace cogitor::hal
