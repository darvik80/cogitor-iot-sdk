#pragma once

namespace cogitor::hal {

class Gpio {
public:
    virtual ~Gpio() = default;
    virtual void write(bool high) noexcept = 0;
    virtual bool read() const noexcept = 0;
};

} // namespace cogitor::hal
