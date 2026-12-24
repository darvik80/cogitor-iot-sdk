#pragma once

namespace cogitor::app {

/// Long-lived device capability. Lifecycle is driven by ServiceManager in order.
class Service {
public:
    virtual ~Service() = default;

    virtual const char* name() const noexcept = 0;

    virtual bool init() noexcept { return true; }
    virtual bool start() noexcept { return true; }
    virtual void stop() noexcept {}
    virtual bool healthy() const noexcept { return true; }
};

} // namespace cogitor::app
