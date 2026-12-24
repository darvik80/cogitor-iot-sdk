#include "harness.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <span>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "cogitor/core/loop.hpp"
#include "cogitor/hal/host.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/hal/system.hpp"

namespace tests {
namespace {

using cogitor::Status;

void test_memory_storage()
{
    cogitor::hal::host::MemoryStorage st;
    std::array<uint8_t, 8> buf{};
    CHECK(st.get("missing", buf) .status() == Status::NotFound);
    CHECK(st.set("k", std::span<const uint8_t>()) == Status::Ok);
    auto empty = st.get("k", buf);
    CHECK(empty.ok());
    CHECK_EQ_INT(empty.value(), 0);

    const uint8_t value[] = {1, 2, 3};
    CHECK(st.set("k", value) == Status::Ok);
    auto got = st.get("k", buf);
    CHECK(got.ok());
    CHECK_EQ_INT(got.value(), 3);
    CHECK(buf[0] == 1 && buf[1] == 2 && buf[2] == 3);

    uint8_t small[2] = {};
    CHECK(st.get("k", small).status() == Status::NoMem);

    const uint8_t next[] = {9};
    CHECK(st.set("k", next) == Status::Ok);
    auto replaced = st.get("k", buf);
    CHECK(replaced.ok());
    CHECK_EQ_INT(replaced.value(), 1);
    CHECK(buf[0] == 9);

    CHECK(st.commit() == Status::Ok);
    CHECK(st.erase("k") == Status::Ok);
    CHECK(st.erase("k") == Status::NotFound);
}

void test_fake_gpio_uart()
{
    cogitor::hal::host::FakeGpio gpio;
    CHECK(!gpio.read());
    gpio.write(true);
    CHECK(gpio.read());
    gpio.write(false);
    CHECK(!gpio.read());

    cogitor::hal::host::FakeUart uart;
    CHECK(uart.begin(115200) == Status::Ok);
    CHECK_EQ_INT(uart.baud(), 115200);
    const uint8_t tx[] = {'h', 'i'};
    CHECK(uart.write(tx));
    uint8_t one[1] = {};
    auto r1 = uart.read(one, 10);
    CHECK(r1.ok());
    CHECK_EQ_INT(r1.value(), 1);
    CHECK(one[0] == 'h');
    uint8_t rest[8] = {};
    auto r2 = uart.read(rest, 10);
    CHECK(r2.ok());
    CHECK_EQ_INT(r2.value(), 1);
    CHECK(rest[0] == 'i');
    auto r3 = uart.read(rest, 10);
    CHECK(r3.ok());
    CHECK_EQ_INT(r3.value(), 0);
}

void test_host_system()
{
    const uint32_t t0 = cogitor::hal::now_ms();
    const uint32_t t1 = cogitor::hal::now_ms();
    CHECK(t1 >= t0);
    (void)cogitor::hal::uptime_s();
    CHECK(cogitor::hal::net_up());
    auto ip = cogitor::hal::net_ip();
    CHECK(ip.ok());
    CHECK(ip.value().view() == "127.0.0.1");

    std::array<uint8_t, 16> random{};
    CHECK(cogitor::hal::random(random));
    bool any = false;
    for (uint8_t byte : random) {
        if (byte != 0) {
            any = true;
        }
    }
    CHECK(any);
}

std::atomic<bool> g_posted{false};

void on_posted() noexcept { g_posted.store(true); }

void test_host_loop_cross_thread()
{
    const cogitor::Loop::Hooks hooks = cogitor::hal::loop_hooks();
    cogitor::Loop loop(hooks);
    g_posted.store(false);

    std::thread worker([&loop] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        loop.post(&on_posted);
    });

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    bool woke = false;
    while (std::chrono::steady_clock::now() < deadline) {
        const uint32_t wait = loop.step(cogitor::hal::now_ms());
        if (g_posted.load()) {
            woke = true;
            break;
        }
        if (wait == 0) {
            continue;
        }
        hooks.wait(hooks.ctx, wait);
        if (g_posted.load()) {
            woke = true;
            break;
        }
    }
    worker.join();
    CHECK(woke);
    CHECK(g_posted.load());
    CHECK_EQ_INT(loop.pending_posts(), 0);
}

#ifdef _WIN32
using Sock = SOCKET;
constexpr Sock kBadSock = INVALID_SOCKET;
void sock_close(Sock s) noexcept { closesocket(s); }
#else
using Sock = int;
constexpr Sock kBadSock = -1;
void sock_close(Sock s) noexcept { ::close(s); }
#endif

void test_tcp_loopback()
{
#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    const Sock listener = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(listener != kBadSock);
    if (listener == kBadSock) {
        return;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    CHECK(::listen(listener, 1) == 0);

    sockaddr_in bound{};
#ifdef _WIN32
    int blen = sizeof(bound);
#else
    socklen_t blen = sizeof(bound);
#endif
    CHECK(::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &blen) == 0);
    const uint16_t port = ntohs(bound.sin_port);
    CHECK(port != 0);

    std::atomic<bool> server_ok{false};
    std::thread server([&] {
        const Sock conn = ::accept(listener, nullptr, nullptr);
        if (conn == kBadSock) {
            return;
        }
        char buf[4] = {};
        size_t got = 0;
        while (got < sizeof(buf)) {
            const int n =
                static_cast<int>(::recv(conn, buf + got, static_cast<int>(sizeof(buf) - got), 0));
            if (n <= 0) {
                break;
            }
            got += static_cast<size_t>(n);
        }
        bool ok = got == sizeof(buf) && std::memcmp(buf, "ping", 4) == 0;
        if (ok) {
            ok = ::send(conn, "pong", 4, 0) == 4;
        }
        server_ok.store(ok);
        sock_close(conn);
    });

    cogitor::hal::host::TcpStream stream;
    CHECK(stream.open("127.0.0.1", port, 2000) == Status::Ok);
    CHECK(stream.is_open());
    const uint8_t head[] = {'p', 'i'};
    const uint8_t tail[] = {'n', 'g'};
    CHECK(stream.write(head, tail));

    uint8_t rbuf[8] = {};
    size_t got = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (got < 4 && std::chrono::steady_clock::now() < deadline) {
        const auto r = stream.read(std::span<uint8_t>(rbuf + got, sizeof(rbuf) - got), 100);
        if (!r) {
            break;
        }
        got += r.value();
    }
    CHECK_EQ_INT(got, 4);
    CHECK(std::memcmp(rbuf, "pong", 4) == 0);
    server.join();
    CHECK(server_ok.load());

    Status end_status = Status::Ok;
    for (int i = 0; i < 100; ++i) {
        const auto r = stream.read(std::span<uint8_t>(rbuf, 1), 20);
        if (!r) {
            end_status = r.status();
            break;
        }
    }
    CHECK(end_status == Status::Closed);
    CHECK(!stream.is_open());

    cogitor::hal::host::TcpStream bad;
    CHECK(bad.open("", 1883, 100) == Status::InvalidArg);
    CHECK(!bad.is_open());
    CHECK(bad.read(std::span<uint8_t>(rbuf, 1), 10).status() == Status::Closed);
    CHECK(!bad.write(head));

    sock_close(listener);
    stream.close();
#ifdef _WIN32
    WSACleanup();
#endif
}

} // namespace

void host()
{
    test_memory_storage();
    test_fake_gpio_uart();
    test_host_system();
    test_host_loop_cross_thread();
    test_tcp_loopback();
}

} // namespace tests
