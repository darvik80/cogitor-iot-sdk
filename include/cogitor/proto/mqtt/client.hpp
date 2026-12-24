#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "cogitor/core/function_ref.hpp"
#include "cogitor/hal/stream.hpp"
#include "cogitor/proto/mqtt/types.hpp"

namespace cogitor::mqtt {

/// MQTT 5.0 client over a Stream. Not thread-safe: the Loop owner drives it.
/// Callbacks fire from poll(), publish(), subscribe() and unsubscribe().
class Client {
public:
    explicit Client(hal::Stream& stream) noexcept;

    void on_publish(function_ref<void(const PublishView&)> cb) noexcept;

    Status connect(const ConnectConfig& cfg, uint32_t timeout_ms);
    Status publish(const Publish& msg);
    Status subscribe(std::span<const Subscription> subs);
    Status unsubscribe(std::span<const std::string_view> filters);
    Status poll(uint32_t timeout_ms);
    Status disconnect() noexcept;

    bool connected() const noexcept;

private:
    hal::Stream& stream_;
    function_ref<void(const PublishView&)> on_publish_{};
    bool connected_ = false;
};

} // namespace cogitor::mqtt
