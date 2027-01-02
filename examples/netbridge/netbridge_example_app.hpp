#pragma once

#include <cstdint>
#include <string_view>

#include "cogitor/app/iot_service.hpp"
#include "cogitor/app/metrics_service.hpp"
#include "cogitor/core/function_ref.hpp"
#include "cogitor/core/json.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/extensions/extension_service.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/iot/transport.hpp"

namespace cogitor_example {

/// Shared business glue for the ESP32 and STM32 netbridge examples. The caller
/// owns the transport (MqttTransport over hal::Stream or CoapTransport over
/// hal::Datagram), so both transports drive the same session and metrics.
class NetbridgeExampleApp {
public:
    NetbridgeExampleApp(cogitor::iot::Transport& transport, cogitor::Loop& loop,
                        const cogitor::iot::DeviceConfig& cfg,
                        cogitor::hal::Storage& storage,
                        const cogitor::app::IotServiceOptions& iot_opts = {},
                        const cogitor::extensions::ExtensionServiceOptions& ext_opts = {}) noexcept
        : session_(transport, cfg, storage), iot_(session_, loop, iot_opts),
          metrics_(session_, loop), extensions_(session_, ext_opts)
    {
    }

    bool setup() noexcept
    {
        return session_.register_rpc(
                   "ping", cogitor::bind<&NetbridgeExampleApp::on_ping>(this)) ==
               cogitor::Status::Ok;
    }

    /// Declares an extension before start_extensions(); the target owns the definition because
    /// only it knows what runs on top of this shared glue.
    bool add_extension(const cogitor::extensions::ExtensionDef& def) noexcept
    {
        return extensions_.add(def) == cogitor::Status::Ok;
    }

    /// Takes the `extension` RPC and the online/desired callbacks, so it has to run before
    /// iot().start(): IotService chains whatever callback is installed at that point.
    bool start_extensions() noexcept
    {
        if (!extensions_.start()) {
            return false;
        }
        prev_online_ = session_.on_online;
        prev_attribute_update_ = session_.on_attribute_update;
        session_.on_online = cogitor::bind<&NetbridgeExampleApp::on_online>(this);
        session_.on_attribute_update =
            cogitor::bind<&NetbridgeExampleApp::on_attribute_update>(this);
        return true;
    }

    cogitor::app::IotService& iot() noexcept { return iot_; }
    cogitor::app::MetricsService& metrics() noexcept { return metrics_; }
    cogitor::iot::Session& session() noexcept { return session_; }

private:
    void on_online() noexcept
    {
        extensions_.on_online();
        if (prev_online_) {
            prev_online_();
        }
    }

    void on_attribute_update(std::string_view json) noexcept
    {
        extensions_.on_attribute_update(json);
        if (prev_attribute_update_) {
            prev_attribute_update_(json);
        }
    }

    int on_ping(std::string_view, cogitor::JsonWriter& resp) noexcept
    {
        const bool ok = resp.begin_object() && resp.key("pong") &&
                        resp.boolean(true) && resp.end_object();
        return ok ? 0 : 1;
    }

    cogitor::iot::Session session_;
    cogitor::app::IotService iot_;
    cogitor::app::MetricsService metrics_;
    cogitor::extensions::ExtensionService extensions_;
    cogitor::function_ref<void()> prev_online_{};
    cogitor::function_ref<void(std::string_view)> prev_attribute_update_{};
};

} // namespace cogitor_example
