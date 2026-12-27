/* Host tests for the STM32 example's reported attributes.
 *
 * The document is what the platform shows as the device's identity, so the two
 * failure modes worth pinning are a truncated object reaching the broker (it would
 * replace the whole reported set) and a field quietly dropping out of the render.
 */

#include "harness.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "cogitor/core/json.hpp"
#include "iot/identity.hpp"

namespace {

using namespace cogitor;
using namespace cogitor_example;

bool contains(std::string_view hay, std::string_view needle)
{
    return hay.find(needle) != std::string_view::npos;
}

Identity sample()
{
    Identity id;
    id.mcu = "STM32H743VIT6";
    id.netlink = "spi2";
    id.core_hz = 400000000u;
    id.http_port = 80u;
    id.tls = true;
    return id;
}

std::string render(const Identity& id, std::span<char> buf, Status& status)
{
    const Result<size_t> r = render_identity(id, buf);
    status = r ? Status::Ok : r.status();
    return r ? std::string(buf.data(), r.value()) : std::string{};
}

void test_render_fields()
{
    alignas(4) char buf[256] = {};
    Status status = Status::Ok;
    const std::string json = render(sample(), buf, status);
    CHECK(status == Status::Ok);
    CHECK(json == R"({"mcu":"STM32H743VIT6","netlink":"spi2","coreHz":400000000,)"
                R"("httpPort":80,"tls":true})");

    JsonReader r{json};
    std::string_view raw;
    std::span<char> scratch{buf, sizeof(buf)};
    std::string_view out;
    CHECK(r.find("mcu", raw) && JsonReader::as_string(raw, scratch, out) &&
          out == "STM32H743VIT6");
    CHECK(r.find("netlink", raw) && JsonReader::as_string(raw, scratch, out) && out == "spi2");
    int64_t n = 0;
    CHECK(r.find("coreHz", raw) && JsonReader::as_i64(raw, n) && n == 400000000);
    CHECK(r.find("httpPort", raw) && JsonReader::as_i64(raw, n) && n == 80);
    bool flag = false;
    CHECK(r.find("tls", raw) && JsonReader::as_bool(raw, flag) && flag);
}

void test_render_tls_off()
{
    Identity id = sample();
    id.tls = false;
    alignas(4) char buf[256] = {};
    Status status = Status::Ok;
    const std::string json = render(id, buf, status);
    CHECK(status == Status::Ok);
    CHECK(contains(json, R"("tls":false)"));
}

/* An unknown part number is still an identity worth reporting; dropping the whole
 * document because one field is empty would lose the clock and the port too. */
void test_render_empty_strings()
{
    Identity id = sample();
    id.mcu = {};
    id.netlink = {};
    alignas(4) char buf[256] = {};
    Status status = Status::Ok;
    const std::string json = render(id, buf, status);
    CHECK(status == Status::Ok);
    CHECK(contains(json, R"("mcu":"")"));
    CHECK(contains(json, R"("netlink":"")"));
    CHECK(contains(json, R"("coreHz":400000000)"));
}

void test_render_escaping()
{
    Identity id = sample();
    id.netlink = "spi\"2\\x";
    alignas(4) char buf[256] = {};
    Status status = Status::Ok;
    const std::string json = render(id, buf, status);
    CHECK(status == Status::Ok);
    CHECK(contains(json, R"("netlink":"spi\"2\\x")"));

    JsonReader r{json};
    std::string_view raw;
    std::string_view out;
    CHECK(r.find("netlink", raw) &&
          JsonReader::as_string(raw, {buf, sizeof(buf)}, out) && out == id.netlink);
}

void test_render_capacity()
{
    alignas(4) char roomy[256] = {};
    Status status = Status::Ok;
    const std::string full = render(sample(), roomy, status);
    CHECK(status == Status::Ok);
    CHECK(!full.empty());

    alignas(4) char exact[128] = {};
    status = Status::Ok;
    const std::string fitted = render(sample(), {exact, full.size()}, status);
    CHECK(status == Status::Ok);
    CHECK(fitted == full);

    // One byte short: NoMem, and nothing that looks like a document comes out.
    alignas(4) char short_buf[128] = {};
    status = Status::Ok;
    const std::string truncated = render(sample(), {short_buf, full.size() - 1u}, status);
    CHECK(status == Status::NoMem);
    CHECK(truncated.empty());
}

} // namespace

namespace tests {

void stm32_identity()
{
    test_render_fields();
    test_render_tls_off();
    test_render_empty_strings();
    test_render_escaping();
    test_render_capacity();
}

} // namespace tests
