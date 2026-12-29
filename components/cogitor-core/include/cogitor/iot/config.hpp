#pragma once

#include <cstdint>
#include <string_view>

namespace cogitor::iot {

enum class TopicStyle : uint8_t { Short, Full };

struct DeviceConfig {
    std::string_view host;
    uint16_t port = 1883;
    std::string_view product_id;
    std::string_view device_id;
    std::string_view access_token;
    TopicStyle style = TopicStyle::Short;
    uint16_t keep_alive_s = 60;
};

} // namespace cogitor::iot
