#include "harness.hpp"

#include <arpa/inet.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <span>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

#include "cogitor/core/loop.hpp"
#include "cogitor/hal/host.hpp"
#include "cogitor/hal/linux.hpp"
#include "cogitor/hal/port.hpp"
#include "cogitor/hal/system.hpp"

namespace tests {
namespace {

using cogitor::Status;

std::atomic<bool> g_posted{false};

void on_posted() noexcept { g_posted.store(true); }

void test_loop_cross_thread()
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

void test_tcp_loopback()
{
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(listener >= 0);
    if (listener < 0) {
        return;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    CHECK(::listen(listener, 1) == 0);

    sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    CHECK(::getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &blen) == 0);
    const uint16_t port = ntohs(bound.sin_port);
    CHECK(port != 0);

    std::atomic<bool> server_ok{false};
    std::thread server([&] {
        const int conn = ::accept(listener, nullptr, nullptr);
        if (conn < 0) {
            return;
        }
        char buf[4] = {};
        size_t got = 0;
        while (got < sizeof(buf)) {
            const ssize_t n = ::recv(conn, buf + got, sizeof(buf) - got, 0);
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
        ::close(conn);
    });

    cogitor::hal::linux::TcpStream stream;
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

    cogitor::hal::linux::TcpStream bad;
    CHECK(bad.open("", 1883, 100) == Status::InvalidArg);
    CHECK(!bad.is_open());
    CHECK(bad.read(std::span<uint8_t>(rbuf, 1), 10).status() == Status::Closed);
    CHECK(!bad.write(head));
    ::close(listener);
}

void test_file_storage()
{
    char tmpl[] = "/tmp/cogitor_fs_XXXXXX";
    const char* dir = ::mkdtemp(tmpl);
    CHECK(dir != nullptr);
    if (dir == nullptr) {
        return;
    }
    const std::string root(dir);
    {
        cogitor::hal::linux::FileStorage st(root);
        CHECK(st.initialized());

        std::array<uint8_t, 16> buf{};
        CHECK(st.get("missing", buf).status() == Status::NotFound);
        CHECK(st.set("", std::span<const uint8_t>()) == Status::InvalidArg);
        CHECK(st.set("a/b", std::span<const uint8_t>()) == Status::InvalidArg);
        CHECK(st.set("..", std::span<const uint8_t>()) == Status::InvalidArg);
        CHECK(st.set(".", std::span<const uint8_t>()) == Status::InvalidArg);
        const std::string long_key(cogitor::hal::linux::FileStorage::kMaxKey + 1, 'a');
        CHECK(st.set(long_key, std::span<const uint8_t>()) == Status::InvalidArg);
        CHECK(st.get("bad key", buf).status() == Status::InvalidArg);
        CHECK(st.erase("../x") == Status::InvalidArg);

        const uint8_t binary[] = {0, 1, 2, 0xFF};
        CHECK(st.set("blob", binary) == Status::Ok);
        auto got = st.get("blob", buf);
        CHECK(got.ok());
        CHECK_EQ_INT(got.value(), 4);
        CHECK(std::memcmp(buf.data(), binary, 4) == 0);

        std::array<uint8_t, 2> small{};
        CHECK(st.get("blob", small).status() == Status::NoMem);

        CHECK(st.set("empty", std::span<const uint8_t>()) == Status::Ok);
        auto empty = st.get("empty", buf);
        CHECK(empty.ok());
        CHECK_EQ_INT(empty.value(), 0);

        const uint8_t next[] = {'9'};
        CHECK(st.set("blob", next) == Status::Ok);
        auto replaced = st.get("blob", buf);
        CHECK(replaced.ok());
        CHECK_EQ_INT(replaced.value(), 1);
        CHECK(buf[0] == '9');

        CHECK(st.commit() == Status::Ok);

        // Persistence across instances.
        cogitor::hal::linux::FileStorage reopened(root);
        CHECK(reopened.initialized());
        auto persisted = reopened.get("blob", buf);
        CHECK(persisted.ok());
        CHECK_EQ_INT(persisted.value(), 1);
        CHECK(buf[0] == '9');
        CHECK(reopened.get("missing", buf).status() == Status::NotFound);
        CHECK(reopened.erase("missing") == Status::NotFound);
        CHECK(reopened.erase("blob") == Status::Ok);
        CHECK(reopened.get("blob", buf).status() == Status::NotFound);
        CHECK(reopened.erase("empty") == Status::Ok);
        CHECK(reopened.commit() == Status::Ok);
    }
    // No stray files (e.g. .tmp) may remain.
    CHECK(::rmdir(dir) == 0);

    cogitor::hal::linux::FileStorage bad("/dev/null/cogitor-nope");
    CHECK(!bad.initialized());
    std::array<uint8_t, 4> b{};
    CHECK(bad.set("k", std::span<const uint8_t>()) == Status::IoError);
    CHECK(bad.get("k", b).status() == Status::IoError);
    CHECK(bad.commit() == Status::IoError);

    const std::string long_dir(cogitor::hal::linux::FileStorage::kMaxDir + 1, 'd');
    cogitor::hal::linux::FileStorage too_long(long_dir);
    CHECK(!too_long.initialized());
}

void test_gpio_line()
{
    cogitor::hal::linux::GpioLine gpio;
    CHECK(!gpio.is_open());
    gpio.write(true);
    CHECK(gpio.read());
    gpio.write(false);
    CHECK(!gpio.read());
    CHECK(gpio.begin(nullptr, 0, true) == Status::InvalidArg);
    CHECK(gpio.begin("", 0, true) == Status::InvalidArg);
    CHECK(gpio.begin("/dev/cogitor-no-such-gpiochip", 0, true) == Status::IoError);
    CHECK(gpio.begin("/dev/null", 0, true) == Status::IoError);
    CHECK(!gpio.is_open());
}

void test_tty_uart_errors()
{
    cogitor::hal::linux::TtyUart uart;
    CHECK(!uart.is_open());
    uint8_t b[4] = {};
    const uint8_t out[] = {'x'};
    CHECK(uart.read(b, 10).status() == Status::Closed);
    CHECK(!uart.write(out));
    CHECK(uart.begin(115200) == Status::Closed);
    CHECK(uart.open("") == Status::InvalidArg);
    CHECK(uart.open(nullptr) == Status::InvalidArg);
    CHECK(uart.open("/dev/cogitor-no-such-tty") == Status::NotFound);
    CHECK(uart.open("/tmp") == Status::IoError);
    CHECK(uart.open("/dev/null") == Status::Ok);
    CHECK(uart.begin(115200) == Status::IoError);
    uart.close();
    CHECK(!uart.is_open());
}

void test_tty_uart_pty()
{
    const int master = ::posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    CHECK(master >= 0);
    if (master < 0) {
        return;
    }
    CHECK(::grantpt(master) == 0);
    CHECK(::unlockpt(master) == 0);
    const char* slave = ::ptsname(master);
    CHECK(slave != nullptr);
    if (slave == nullptr) {
        ::close(master);
        return;
    }

    cogitor::hal::linux::TtyUart uart;
    CHECK(uart.open(slave) == Status::Ok);
    CHECK(uart.is_open());
    CHECK(uart.begin(115200) == Status::Ok);
    CHECK(uart.begin(12345) == Status::Unsupported);

    uint8_t buf[16] = {};
    auto timeout = uart.read(buf, 20);
    CHECK(timeout.ok());
    CHECK_EQ_INT(timeout.value(), 0);

    const uint8_t from_master[] = {'h', 'i'};
    CHECK(::write(master, from_master, 2) == 2);
    auto r = uart.read(buf, 200);
    CHECK(r.ok());
    CHECK_EQ_INT(r.value(), 2);
    CHECK(std::memcmp(buf, "hi", 2) == 0);

    const uint8_t to_master[] = {'o', 'k'};
    CHECK(uart.write(to_master));
    pollfd pfd{master, POLLIN, 0};
    CHECK(::poll(&pfd, 1, 200) > 0);
    uint8_t mread[8] = {};
    const ssize_t m = ::read(master, mread, sizeof(mread));
    CHECK_EQ_INT(m, 2);
    CHECK(std::memcmp(mread, "ok", 2) == 0);

    uart.close();
    CHECK(!uart.is_open());
    CHECK(uart.read(buf, 10).status() == Status::Closed);
    CHECK(!uart.write(to_master));
    CHECK(uart.begin(115200) == Status::Closed);
    ::close(master);
}

void test_spi_i2c_dev()
{
    {
        cogitor::hal::linux::SpiDev spi;
        CHECK(!spi.is_open());
        uint8_t byte = 0;
        cogitor::hal::SpiConfig cfg{};
        CHECK(spi.begin(cfg) == Status::Closed);
        CHECK(spi.transfer({}, std::span<uint8_t>(&byte, 1)) == Status::Closed);
        CHECK(spi.open(nullptr) == Status::InvalidArg);
        CHECK(spi.open("") == Status::InvalidArg);
        CHECK(spi.open("/dev/cogitor-no-such-spi") == Status::NotFound);
        CHECK(spi.open("/dev/null") == Status::Ok);
        CHECK(spi.is_open());
        cogitor::hal::SpiConfig bad{};
        bad.clock_hz = 0;
        CHECK(spi.begin(bad) == Status::InvalidArg);
        CHECK(!spi.begun());
        bad.clock_hz = 1000000;
        bad.mode = static_cast<cogitor::hal::SpiMode>(4);
        CHECK(spi.begin(bad) == Status::InvalidArg);
        CHECK(!spi.begun());
        CHECK(spi.begin(cfg) == Status::IoError);
        CHECK(!spi.begun());
        CHECK(spi.transfer({}, {}) == Status::Closed);
        spi.close();
        CHECK(!spi.is_open());
        CHECK(spi.begin(cfg) == Status::Closed);
    }
    {
        cogitor::hal::linux::I2cDev i2c;
        CHECK(!i2c.is_open());
        uint8_t buf[2] = {};
        const uint8_t tx[] = {1};
        cogitor::hal::I2cConfig cfg{};
        CHECK(i2c.write(0x50, tx) == Status::Closed);
        CHECK(i2c.read(0x50, buf) == Status::Closed);
        CHECK(i2c.write_read(0x50, tx, buf) == Status::Closed);
        CHECK(i2c.begin(cfg) == Status::Closed);
        CHECK(i2c.open(nullptr) == Status::InvalidArg);
        CHECK(i2c.open("") == Status::InvalidArg);
        CHECK(i2c.open("/dev/cogitor-no-such-i2c") == Status::NotFound);
        CHECK(i2c.open("/dev/null") == Status::Ok);
        CHECK(i2c.is_open());
        cogitor::hal::I2cConfig bad{};
        bad.clock_hz = 0;
        CHECK(i2c.begin(bad) == Status::InvalidArg);
        CHECK(!i2c.begun());
        CHECK(i2c.begin(cfg) == Status::Ok);
        CHECK(i2c.begun());
        CHECK(i2c.write(0x80, tx) == Status::InvalidArg);
        CHECK(i2c.read(0x80, buf) == Status::InvalidArg);
        CHECK(i2c.write_read(0x80, {}, buf) == Status::InvalidArg);
        CHECK(i2c.read(0x50, {}) == Status::Ok);
        CHECK(i2c.probe(0x50) == Status::IoError);
        CHECK(i2c.write(0x50, tx) == Status::IoError);
        CHECK(i2c.read(0x50, buf) == Status::IoError);
        CHECK(i2c.write_read(0x50, tx, buf) == Status::IoError);
        i2c.close();
        CHECK(!i2c.is_open());
        CHECK(i2c.write(0x50, tx) == Status::Closed);
    }
}

std::string read_file(const std::string& path)
{
    std::string out;
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return out;
    }
    char buf[64];
    for (;;) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        out.append(buf, static_cast<size_t>(n));
    }
    ::close(fd);
    return out;
}

bool make_empty_file(const std::string& path)
{
    const int fd =
        ::open(path.c_str(), O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        return false;
    }
    ::close(fd);
    return true;
}

void test_gpio_encoder()
{
    cogitor::hal::host::FakeGpio a;
    cogitor::hal::host::FakeGpio b;
    cogitor::hal::linux::GpioEncoder enc(a, b);
    CHECK(!enc.begun());
    CHECK(enc.position().status() == Status::Closed);
    CHECK(enc.reset() == Status::Closed);

    cogitor::hal::EncoderConfig cfg{};
    cfg.counts_per_rev = 0;
    CHECK(enc.begin(cfg) == Status::InvalidArg);
    CHECK(!enc.begun());
    cfg.counts_per_rev = 4;
    CHECK(enc.begin(cfg) == Status::Ok);
    CHECK(enc.begun());
    auto pos = enc.position();
    CHECK(pos.ok());
    CHECK_EQ_INT(pos.value(), 0);

    // Forward quadrature sequence 00 -> 01 -> 11 -> 10 -> 00.
    a.write(true);
    CHECK_EQ_INT(enc.position().value(), 1);
    b.write(true);
    CHECK_EQ_INT(enc.position().value(), 2);
    a.write(false);
    CHECK_EQ_INT(enc.position().value(), 3);
    b.write(false);
    CHECK_EQ_INT(enc.position().value(), 4);

    // Simultaneous 00 -> 11 is not a valid edge and must be ignored.
    a.write(true);
    b.write(true);
    CHECK_EQ_INT(enc.position().value(), 4);

    CHECK(enc.reset() == Status::Ok);
    CHECK_EQ_INT(enc.position().value(), 0);
    // Reset sampled 11; reverse transitions 11 -> 01 -> 00 count down.
    b.write(false);
    CHECK_EQ_INT(enc.position().value(), -1);
    a.write(false);
    CHECK_EQ_INT(enc.position().value(), -2);

    cfg.inverted = true;
    CHECK(enc.begin(cfg) == Status::Ok);
    CHECK_EQ_INT(enc.position().value(), 0);
    a.write(true);
    CHECK_EQ_INT(enc.position().value(), -1);
    b.write(true);
    CHECK_EQ_INT(enc.position().value(), -2);
    a.write(false);
    CHECK_EQ_INT(enc.position().value(), -3);
    b.write(false);
    CHECK_EQ_INT(enc.position().value(), -4);
    CHECK(enc.reset() == Status::Ok);
    CHECK_EQ_INT(enc.position().value(), 0);
    b.write(true);
    CHECK_EQ_INT(enc.position().value(), 1);
}

void test_pwm_sysfs()
{
    cogitor::hal::linux::PwmSysfs closed(0);
    CHECK(!closed.is_open());
    CHECK(!closed.begun());
    CHECK(!closed.enabled());
    cogitor::hal::PwmConfig cfg{};
    CHECK(closed.begin(cfg) == Status::Closed);
    CHECK(closed.set_frequency(1000) == Status::Closed);
    CHECK(closed.set_duty(0) == Status::Closed);
    CHECK(closed.set_enabled(true) == Status::Closed);
    closed.close();

    {
        cogitor::hal::linux::PwmSysfs bad;
        CHECK(bad.open(nullptr) == Status::InvalidArg);
        CHECK(bad.open("") == Status::InvalidArg);
        const std::string too_long(cogitor::hal::linux::PwmSysfs::kMaxPath + 1, 'p');
        CHECK(bad.open(too_long.c_str()) == Status::InvalidArg);
        CHECK(bad.open("/dev/cogitor-no-such-pwmchip") == Status::NotFound);
        CHECK(bad.open("/dev/null") == Status::IoError);
        CHECK(!bad.is_open());
    }

    char tmpl[] = "/tmp/cogitor_pwm_XXXXXX";
    const char* root_ptr = ::mkdtemp(tmpl);
    CHECK(root_ptr != nullptr);
    if (root_ptr == nullptr) {
        return;
    }
    const std::string root(root_ptr);
    const std::string ch = root + "/pwm0";
    const std::string export_path = root + "/export";
    const std::string unexport_path = root + "/unexport";
    CHECK(::mkdir(ch.c_str(), 0755) == 0);
    CHECK(make_empty_file(ch + "/enable"));
    CHECK(make_empty_file(ch + "/duty_cycle"));
    CHECK(make_empty_file(ch + "/period"));
    CHECK(make_empty_file(ch + "/polarity"));

    {
        cogitor::hal::linux::PwmSysfs pwm(0);
        CHECK(pwm.open(root.c_str()) == Status::Ok);
        CHECK(pwm.is_open());

        cfg = cogitor::hal::PwmConfig{};
        cfg.frequency_hz = 0;
        CHECK(pwm.begin(cfg) == Status::InvalidArg);
        CHECK(!pwm.begun());
        cfg.frequency_hz = 1000;
        cfg.duty_bp = 10001;
        CHECK(pwm.begin(cfg) == Status::InvalidArg);
        CHECK(!pwm.begun());

        cfg.duty_bp = 5000;
        CHECK(pwm.begin(cfg) == Status::Ok);
        CHECK(pwm.begun());
        CHECK(!pwm.enabled());
        CHECK_EQ_INT(pwm.frequency_hz(), 1000);
        CHECK_EQ_INT(pwm.duty_bp(), 5000);
        CHECK(read_file(ch + "/period") == "1000000");
        CHECK(read_file(ch + "/polarity") == "normal");
        CHECK(read_file(ch + "/duty_cycle") == "500000");
        CHECK(read_file(ch + "/enable") == "0");

        CHECK(pwm.set_frequency(0) == Status::InvalidArg);
        CHECK_EQ_INT(pwm.frequency_hz(), 1000);
        CHECK(pwm.set_duty(10001) == Status::InvalidArg);
        CHECK_EQ_INT(pwm.duty_bp(), 5000);

        CHECK(pwm.set_enabled(true) == Status::Ok);
        CHECK(pwm.enabled());
        CHECK(read_file(ch + "/enable") == "1");
        CHECK(pwm.set_frequency(500) == Status::Ok);
        CHECK_EQ_INT(pwm.frequency_hz(), 500);
        CHECK(read_file(ch + "/period") == "2000000");
        CHECK(read_file(ch + "/duty_cycle") == "1000000");
        CHECK(read_file(ch + "/enable") == "1");
        CHECK(pwm.set_duty(7500) == Status::Ok);
        CHECK_EQ_INT(pwm.duty_bp(), 7500);
        CHECK(read_file(ch + "/duty_cycle") == "1500000");
        CHECK(pwm.set_enabled(false) == Status::Ok);
        CHECK(!pwm.enabled());
        CHECK(read_file(ch + "/enable") == "0");

        cfg.inverted = true;
        cfg.frequency_hz = 1000;
        cfg.duty_bp = 10000;
        CHECK(pwm.begin(cfg) == Status::Ok);
        CHECK(pwm.begun());
        CHECK(!pwm.enabled());
        CHECK_EQ_INT(pwm.frequency_hz(), 1000);
        CHECK_EQ_INT(pwm.duty_bp(), 10000);
        CHECK(read_file(ch + "/period") == "1000000");
        CHECK(read_file(ch + "/polarity") == "inversed");
        CHECK(read_file(ch + "/duty_cycle") == "1000000");
        CHECK(read_file(ch + "/enable") == "0");

        pwm.close();
        CHECK(!pwm.is_open());
        CHECK(!pwm.begun());
        CHECK(!pwm.enabled());
        pwm.close();
        CHECK(pwm.begin(cfg) == Status::Closed);
    }

    // Channel 1 is not exported: begin fails after writing export, and close
    // unexports the channel it exported itself.
    CHECK(make_empty_file(export_path));
    CHECK(make_empty_file(unexport_path));
    {
        cogitor::hal::linux::PwmSysfs pwm1(1);
        CHECK(pwm1.open(root.c_str()) == Status::Ok);
        cfg = cogitor::hal::PwmConfig{};
        CHECK(pwm1.begin(cfg) == Status::NotFound);
        CHECK(!pwm1.begun());
        CHECK(read_file(export_path) == "1");
        pwm1.close();
        CHECK(!pwm1.is_open());
        CHECK(read_file(unexport_path) == "1");
    }

    for (const char* attr : {"/enable", "/duty_cycle", "/period", "/polarity"}) {
        CHECK(::unlink((ch + attr).c_str()) == 0);
    }
    CHECK(::rmdir(ch.c_str()) == 0);
    CHECK(::unlink(export_path.c_str()) == 0);
    CHECK(::unlink(unexport_path.c_str()) == 0);
    CHECK(::rmdir(root.c_str()) == 0);
}

void test_system()
{
    const uint32_t t0 = cogitor::hal::now_ms();
    const uint32_t t1 = cogitor::hal::now_ms();
    CHECK(t1 >= t0);
    (void)cogitor::hal::uptime_s();
    (void)cogitor::hal::net_up();

    auto ip = cogitor::hal::net_ip();
    if (ip.ok()) {
        const std::string text(ip.value().view());
        in_addr parsed{};
        CHECK(::inet_pton(AF_INET, text.c_str(), &parsed) == 1);
    } else {
        CHECK(ip.status() == Status::NotFound || ip.status() == Status::IoError);
    }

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

void test_netbridge_netdev()
{
    const char* expected = std::getenv("COGITOR_TEST_NETBRIDGE_IP");
    if (expected == nullptr || expected[0] == '\0') {
        return;
    }
    CHECK(cogitor::hal::net_up());
    const auto ip = cogitor::hal::net_ip();
    CHECK(ip.ok());
    if (ip.ok()) {
        CHECK(std::string(ip.value().view()) == expected);
    }
}

} // namespace

void linux_port()
{
    test_loop_cross_thread();
    test_tcp_loopback();
    test_file_storage();
    test_gpio_line();
    test_tty_uart_errors();
    test_tty_uart_pty();
    test_spi_i2c_dev();
    test_gpio_encoder();
    test_pwm_sysfs();
    test_system();
    test_netbridge_netdev();
}

} // namespace tests
