#pragma once

#include <string_view>

namespace cogitor::sse {

/// A dispatched Server-Sent Event. Views point into the parser's fixed
/// buffers and stay valid until the next feed()/receive() call.
struct EventView {
    std::string_view type; ///< "message" when the stream omitted an event field
    std::string_view data;
    std::string_view id;
};

} // namespace cogitor::sse
