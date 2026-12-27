#pragma once

#include <cstdint>
#include <span>

#include "cogitor/core/result.hpp"
#include "cogitor/hal/stream.hpp"

namespace cogitor_example::net {

/// One server-side TCP connection, handed to cogitor::http::Server::handle_connection.
///
/// It implements cogitor::hal::Stream because that is what the HTTP server consumes;
/// open() has nothing to do here, the socket is already established when the object
/// exists, so it reports InvalidArg rather than pretending to dial.
class Accepted final : public cogitor::hal::Stream {
public:
    Accepted() = default;
    ~Accepted() override;
    Accepted(const Accepted&) = delete;
    Accepted& operator=(const Accepted&) = delete;

    cogitor::Status open(std::string_view host, uint16_t port, uint32_t timeout_ms) override;
    void close() noexcept override;
    bool is_open() const noexcept override;
    cogitor::Result<std::size_t> read(std::span<uint8_t> dst, uint32_t timeout_ms) override;
    bool write(std::span<const uint8_t> head, std::span<const uint8_t> tail = {}) override;

private:
    friend class Listener;
    explicit Accepted(int fd) noexcept : fd_(fd) {}

    int fd_ = -1;
};

/// TCP listen socket on the lwIP netif. Single-threaded by construction: the web
/// task calls accept(), serves the connection, closes it, and accepts again, which
/// is what a node with one browser at a time needs and what keeps the memory
/// profile fixed.
class Listener {
public:
    Listener() = default;
    ~Listener();
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    /// Binds every local address on `port`. NoMem means lwIP has no listen PCB free.
    cogitor::Status bind(uint16_t port);
    void close() noexcept;
    bool listening() const noexcept { return fd_ >= 0; }

    /// false when no client arrived within `timeout_ms`; on true, `conn` owns the
    /// new connection.
    bool accept(Accepted& conn, uint32_t timeout_ms);

private:
    int fd_ = -1;
};

} // namespace cogitor_example::net
