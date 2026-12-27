#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"
#include "cogitor/http/http.hpp"

#include "web/status_page.hpp"

namespace cogitor_example::web {

/// Live state behind the routes. On the target the application implements this
/// over its services; in the host tests it is a plain struct, which is what makes
/// every response branch reachable without a board.
class StatusSource {
public:
    virtual ~StatusSource() = default;

    /// Fills the fields the renderer owns; the LED field reports current state.
    virtual void fill(NodeStatus& st) noexcept = 0;
    /// Applies an LED request and reports whether the node has an LED to drive.
    virtual bool set_led(bool on) noexcept = 0;
};

/// Installs the state the route handlers read. Call before http::Server::add_route.
void install(StatusSource& source, std::span<char> scratch) noexcept;

/// Registers GET /, GET /api/status and POST /api/led. Method mismatches and
/// unknown paths are answered by http::Server itself, so no route duplicates them.
cogitor::Status add_routes(cogitor::http::Server& server) noexcept;

/// Served requests and responses the renderer refused for lack of scratch space.
std::size_t request_count() noexcept;
std::size_t rejected_count() noexcept;

} // namespace cogitor_example::web
