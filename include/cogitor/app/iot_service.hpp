#pragma once

#include "cogitor/app/service.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/iot/session.hpp"

namespace cogitor::app {

/// Glue between Loop, netlink events and the IoT session: connect/reconnect
/// backoff, NTP, log/metrics reporting. Business services use Session directly.
class IotService final : public Service {
public:
    IotService(iot::Session& session, Loop& loop) noexcept;

    const char* name() const noexcept override { return "iot"; }
    bool init() noexcept override;
    bool start() noexcept override;
    void stop() noexcept override;
    bool healthy() const noexcept override;

private:
    iot::Session& session_;
    Loop& loop_;
};

} // namespace cogitor::app
