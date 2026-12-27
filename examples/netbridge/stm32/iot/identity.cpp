#include "iot/identity.hpp"

#include "cogitor/core/json.hpp"

namespace cogitor_example {

cogitor::Result<std::size_t> render_identity(const Identity& id, std::span<char> out) noexcept
{
    using namespace cogitor;
    JsonWriter w(out);
    bool ok = w.begin_object() &&
              w.key("mcu") && w.string(id.mcu) &&
              w.key("netlink") && w.string(id.netlink) &&
              w.key("coreHz") && w.u64(id.core_hz) &&
              w.key("httpPort") && w.u64(id.http_port) &&
              w.key("tls") && w.boolean(id.tls) &&
              w.end_object();
    if (!ok) {
        return w.overflowed() ? Status::NoMem : Status::IoError;
    }
    const Result<std::size_t> r = w.finish();
    if (!r) {
        return Status::NoMem;
    }
    return r;
}

} // namespace cogitor_example
