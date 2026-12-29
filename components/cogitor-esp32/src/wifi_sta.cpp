#include "cogitor/hal/esp32.hpp"

#include <cstring>

#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"

namespace cogitor::hal::esp32 {

namespace {

constexpr const char* kTag = "cogitor-wifi";

void copy_bounded(char* dst, size_t dst_size, std::string_view src) noexcept
{
    const size_t n = src.size() < dst_size - 1 ? src.size() : dst_size - 1;
    for (size_t i = 0; i < n; ++i) {
        dst[i] = src[i];
    }
    dst[n] = '\0';
}

size_t bounded_len(const char* s, size_t max) noexcept
{
    size_t n = 0;
    while (n < max && s[n] != '\0') {
        ++n;
    }
    return n;
}

} // namespace

WifiSta::WifiSta(std::string_view ssid, std::string_view password) noexcept
{
    copy_bounded(ssid_, sizeof(ssid_), ssid);
    copy_bounded(password_, sizeof(password_), password);
}

WifiSta::~WifiSta()
{
    stop();
}

void WifiSta::on_event(void* arg, const char* base, int32_t id, void* data)
{
    auto* self = static_cast<WifiSta*>(arg);
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            (void)esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            self->link_up_ = false;
            (void)esp_wifi_connect();
        }
        return;
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const auto* got = static_cast<const ip_event_got_ip_t*>(data);
        self->link_up_ = true;
        ESP_LOGI(kTag, "link up, ip " IPSTR, IP2STR(&got->ip_info.ip));
    }
}

Status WifiSta::start()
{
    if (started_) {
        return Status::Ok;
    }
    if (ssid_[0] == '\0') {
        ESP_LOGE(kTag, "ssid is empty");
        return Status::InvalidArg;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "esp_netif_init failed: %d", static_cast<int>(err));
        return Status::IoError;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(kTag, "esp_event_loop_create_default failed: %d", static_cast<int>(err));
        return Status::IoError;
    }

    netif_ = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (netif_ == nullptr) {
        netif_ = esp_netif_create_default_wifi_sta();
        if (netif_ == nullptr) {
            ESP_LOGE(kTag, "esp_netif_create_default_wifi_sta failed");
            return Status::IoError;
        }
    }

    const wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_wifi_init failed: %d", static_cast<int>(err));
        return Status::IoError;
    }

    esp_event_handler_instance_t wifi_handle = nullptr;
    esp_event_handler_instance_t ip_handle = nullptr;
    if (esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &WifiSta::on_event,
                                            this, &wifi_handle) != ESP_OK) {
        ESP_LOGE(kTag, "wifi event handler registration failed");
        (void)esp_wifi_deinit();
        return Status::IoError;
    }
    if (esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &WifiSta::on_event,
                                            this, &ip_handle) != ESP_OK) {
        ESP_LOGE(kTag, "ip event handler registration failed");
        (void)esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_handle);
        (void)esp_wifi_deinit();
        return Status::IoError;
    }
    wifi_event_ = wifi_handle;
    ip_event_ = ip_handle;

    wifi_config_t cfg{};
    copy_bounded(reinterpret_cast<char*>(cfg.sta.ssid), sizeof(cfg.sta.ssid), ssid_);
    copy_bounded(reinterpret_cast<char*>(cfg.sta.password), sizeof(cfg.sta.password), password_);
    cfg.sta.threshold.authmode =
        cfg.sta.password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;

    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    }
    if (err == ESP_OK) {
        err = esp_wifi_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "wifi start failed: %d", static_cast<int>(err));
        stop();
        (void)esp_wifi_deinit();
        return Status::IoError;
    }

    started_ = true;
    return Status::Ok;
}

void WifiSta::stop() noexcept
{
    if (wifi_event_ != nullptr) {
        (void)esp_event_handler_instance_unregister(
            WIFI_EVENT, ESP_EVENT_ANY_ID,
            static_cast<esp_event_handler_instance_t>(wifi_event_));
        wifi_event_ = nullptr;
    }
    if (ip_event_ != nullptr) {
        (void)esp_event_handler_instance_unregister(
            IP_EVENT, IP_EVENT_STA_GOT_IP,
            static_cast<esp_event_handler_instance_t>(ip_event_));
        ip_event_ = nullptr;
    }
    if (started_) {
        (void)esp_wifi_stop();
        (void)esp_wifi_deinit();
        started_ = false;
    }
    link_up_ = false;
}

bool WifiSta::link_up() const noexcept
{
    return link_up_;
}

bool WifiSta::write(cogitor::JsonWriter& out) noexcept
{
    wifi_ap_record_t ap{};
    const bool associated = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    bool ok = out.key("wifiConnected") && out.boolean(associated);
    if (associated) {
        const char* const ssid = reinterpret_cast<const char*>(ap.ssid);
        ok = ok && out.key("wifiRssi") && out.i64(ap.rssi) &&
             out.key("wifiChannel") && out.u64(ap.primary) &&
             out.key("wifiSsid") &&
             out.string(std::string_view(ssid, bounded_len(ssid, sizeof(ap.ssid))));
    }
    if (ok) {
        const Result<IpAddress> ip = cogitor::hal::net_ip();
        if (ip) {
            ok = out.key("wifiIp") && out.string(ip.value().view());
        }
    }
    return ok;
}

} // namespace cogitor::hal::esp32
