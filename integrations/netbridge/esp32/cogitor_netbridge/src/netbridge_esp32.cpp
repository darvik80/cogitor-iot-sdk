#include "cogitor/app/netbridge_esp32.hpp"

namespace cogitor::app {

NetbridgeEsp32::NetbridgeEsp32(const NetbridgeEsp32Options& opts) noexcept
    : opts_(opts)
{
}

bool NetbridgeEsp32::init() noexcept
{
    return true;
}

bool NetbridgeEsp32::start() noexcept
{
    if (started_) {
        return true;
    }
    if (!link_.start(opts_.task_priority, opts_.stack_bytes)) {
        link_.stop();
        return false;
    }
    esp_netif_t* const nif = link_.netif();
    if (nif == nullptr) {
        link_.stop();
        return false;
    }
    previous_default_ = nullptr;
    if (opts_.set_default_netif) {
        esp_netif_t* const prev = esp_netif_get_default_netif();
        if (prev != nif) {
            if (esp_netif_set_default_netif(nif) != ESP_OK) {
                link_.stop();
                return false;
            }
            previous_default_ = prev;
        }
    }
    started_ = true;
    return true;
}

void NetbridgeEsp32::stop() noexcept
{
    if (!started_) {
        return;
    }
    if (opts_.set_default_netif && previous_default_ != nullptr &&
        link_.netif() != nullptr &&
        esp_netif_get_default_netif() == link_.netif()) {
        (void)esp_netif_set_default_netif(previous_default_);
    }
    started_ = false;
    previous_default_ = nullptr;
    link_.stop();
}

bool NetbridgeEsp32::healthy() const noexcept
{
    return started_ && link_.netif() != nullptr;
}

netlink::Status NetbridgeEsp32::configure_wifi(const char* ssid, const char* pass,
                                               bool save) noexcept
{
    if (!started_) {
        return netlink::Status::NoLink;
    }
    return link_.wifi_config(ssid, pass, save);
}

netlink::Status NetbridgeEsp32::connect_wifi() noexcept
{
    if (!started_) {
        return netlink::Status::NoLink;
    }
    return link_.wifi_connect();
}

netlink::Status NetbridgeEsp32::disconnect_wifi() noexcept
{
    if (!started_) {
        return netlink::Status::NoLink;
    }
    return link_.wifi_disconnect();
}

} // namespace cogitor::app
