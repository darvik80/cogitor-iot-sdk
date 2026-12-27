#include "harness.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "cogitor/app/ota_service.hpp"
#include "cogitor/core/hex.hpp"
#include "cogitor/core/loop.hpp"
#include "cogitor/core/sha256.hpp"
#include "cogitor/hal/host.hpp"
#include "cogitor/hal/storage.hpp"
#include "cogitor/iot/config.hpp"
#include "cogitor/iot/session.hpp"
#include "cogitor/iot/transport.hpp"
#include "cogitor/ota/ota.hpp"

namespace cogitor {
template <class T>
bool operator==(const Result<T>& result, Status status) noexcept
{
    return !result.ok() && result.status() == status;
}
} // namespace cogitor

namespace tests {

namespace {

using namespace cogitor;

std::span<const uint8_t> view_of(const std::string& s) noexcept
{
    return std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()),
                                    s.size());
}

std::vector<uint8_t> payload_of(size_t size, uint8_t seed = 0xA5u)
{
    std::vector<uint8_t> out(size);
    for (size_t i = 0; i < size; ++i) {
        out[i] = static_cast<uint8_t>(seed + static_cast<uint8_t>(i * 31u + (i >> 3u)));
    }
    return out;
}

std::string sha_hex(std::span<const uint8_t> data)
{
    const core::Sha256Digest digest = core::Sha256::hash(data);
    char out[64];
    const size_t n = core::hex_encode(std::span<const uint8_t>(digest.bytes, 32),
                                      std::span<char>(out, sizeof(out)));
    return std::string(out, n);
}

std::string sha_hex(const std::vector<uint8_t>& data)
{
    return sha_hex(std::span<const uint8_t>(data.data(), data.size()));
}

std::string make_manifest(const std::vector<uint8_t>& payload,
                          const std::string& module = "main",
                          const std::string& version = "2.2.0")
{
    return "{\"version\":\"" + version + "\",\"module\":\"" + module +
           "\",\"size\":" + std::to_string(payload.size()) +
           ",\"url\":\"http://example.com/fw.bin\",\"sha256\":\"" +
           sha_hex(payload) + "\"}";
}

std::string make_manifest_with(const std::vector<uint8_t>& payload,
                               const std::string& size_text,
                               const std::string& extra = {})
{
    std::string out = "{\"version\":\"2.2.0\",\"url\":\"http://example.com/fw.bin\"";
    if (!size_text.empty()) {
        out += ",\"size\":" + size_text;
    }
    out += ",\"sha256\":\"" + sha_hex(payload) + "\"";
    if (!extra.empty()) {
        out += "," + extra;
    }
    out += "}";
    return out;
}

std::vector<std::vector<uint8_t>> split_chunks(const std::vector<uint8_t>& data,
                                               size_t chunk_size)
{
    std::vector<std::vector<uint8_t>> out;
    for (size_t pos = 0; pos < data.size(); pos += chunk_size) {
        const size_t n = std::min(chunk_size, data.size() - pos);
        out.emplace_back(data.begin() + static_cast<std::ptrdiff_t>(pos),
                         data.begin() + static_cast<std::ptrdiff_t>(pos + n));
    }
    return out;
}

// ---- manifest / URL helpers ------------------------------------------------

void test_manifest_parsing()
{
    const std::string hex64(64, 'a');

    // Minimal object: module defaults to main, size 0 (unknown), force false.
    {
        const std::string json = "{\"version\":\"2.2.0\",\"url\":\"http://example.com/fw.bin\","
                                 "\"sha256\":\"" + hex64 + "\"}";
        const Result<ota::Manifest> m = ota::parse_manifest(json);
        CHECK(m.ok());
        CHECK(m.value().version.view() == "2.2.0");
        CHECK(m.value().module.view() == "main");
        CHECK(m.value().url.view() == "http://example.com/fw.bin");
        CHECK(m.value().sha256.view() == hex64);
        CHECK_EQ_INT(m.value().size, 0);
        CHECK(!m.value().force);
    }

    // Full object, whitespace, empty module fallback, unknown fields ignored,
    // uppercase SHA and escaped slash accepted.
    {
        const std::string json =
            " { \"version\" : \"2.3.0\" , \"module\":\"\" , \"size\": 1048576 ,"
            " \"url\":\"https:\\/\\/cdn.example.com:8443/fw/v2.bin?sig=1\","
            " \"sha256\":\"ABCDEF0123456789ABCDEF0123456789abcdef0123456789abcdef0123456789\","
            " \"force\":true, \"signMethod\":\"sha256-rsa\", \"sign\":\"abc\","
            " \"extra\":{\"nested\":[1,2,3]} } ";
        const Result<ota::Manifest> m = ota::parse_manifest(json);
        CHECK(m.ok());
        CHECK(m.value().version.view() == "2.3.0");
        CHECK(m.value().module.view() == "main");
        CHECK(m.value().url.view() == "https://cdn.example.com:8443/fw/v2.bin?sig=1");
        CHECK(m.value().sha256.size() == 64);
        CHECK_EQ_INT(m.value().size, 1048576);
        CHECK(m.value().force);
    }

    // Module, size 0, force false explicit.
    {
        const std::string json = "{\"version\":\"1\",\"module\":\"aux\",\"size\":0,"
                                 "\"url\":\"http://h/f\",\"sha256\":\"" + hex64 +
                                 "\",\"force\":false}";
        const Result<ota::Manifest> m = ota::parse_manifest(json);
        CHECK(m.ok());
        CHECK(m.value().module.view() == "aux");
        CHECK_EQ_INT(m.value().size, 0);
        CHECK(!m.value().force);
    }

    // Escapes in version and module; \/ is valid JSON.
    {
        const std::string json =
            "{\"version\":\"v\\\"1\\\\2\\/3\",\"module\":\"m\\/1\","
            "\"url\":\"http://h/f\",\"sha256\":\"" + hex64 + "\"}";
        const Result<ota::Manifest> m = ota::parse_manifest(json);
        CHECK(m.ok());
        CHECK(m.value().version.view() == "v\"1\\2/3");
        CHECK(m.value().module.view() == "m/1");
    }

    // Empty stream is treated as URL mode; non-empty streams are unsupported.
    {
        const std::string base = "{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                                 hex64 + "\"";
        CHECK(ota::parse_manifest(base + ",\"stream\":\"\"}").ok());
        CHECK(ota::parse_manifest(base + ",\"stream\":\"mqtt\"}") ==
              Status::Unsupported);
        CHECK(ota::parse_manifest(base + ",\"stream\":\"http\"}") ==
              Status::Unsupported);
        CHECK(ota::parse_manifest(base + ",\"stream\":\"" + std::string(20, 's') +
                                  "\"}") == Status::Unsupported);
        CHECK(ota::parse_manifest(base + ",\"stream\":7}") == Status::ParseError);
        CHECK(ota::parse_manifest(base + ",\"stream\":null}") == Status::ParseError);
    }

    // Missing / malformed top-level and required fields.
    CHECK(ota::parse_manifest("") == Status::ParseError);
    CHECK(ota::parse_manifest("   ") == Status::ParseError);
    CHECK(ota::parse_manifest("null") == Status::ParseError);
    CHECK(ota::parse_manifest("[]") == Status::ParseError);
    CHECK(ota::parse_manifest("\"x\"") == Status::ParseError);
    CHECK(ota::parse_manifest("{") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\"") == Status::ParseError);

    const std::string valid_tail =
        ",\"url\":\"http://h/f\",\"sha256\":\"" + hex64 + "\"}";
    CHECK(ota::parse_manifest("{\"url\":\"http://h/f\",\"sha256\":\"" + hex64 + "\"}") ==
          Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"\"" + valid_tail) == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":7" + valid_tail) == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":null" + valid_tail) == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"bad\\n\"" + valid_tail) ==
          Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"\\u0041\"" + valid_tail) ==
          Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"" + std::string(COGITOR_OTA_VERSION_MAX, 'v') +
                              "\"" + valid_tail).ok());
    CHECK(ota::parse_manifest("{\"version\":\"" +
                              std::string(COGITOR_OTA_VERSION_MAX + 1, 'v') + "\"" +
                              valid_tail) == Status::Full);

    // Module edge cases.
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"module\":7" + valid_tail) ==
          Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"module\":\"bad\\t\"" + valid_tail) ==
          Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"module\":\"" +
                              std::string(COGITOR_OTA_MODULE_MAX, 'm') + "\"" +
                              valid_tail).ok());
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"module\":\"" +
                              std::string(COGITOR_OTA_MODULE_MAX + 1, 'm') + "\"" +
                              valid_tail) == Status::Full);

    // URL field errors and unsupported schemes propagate from parse_url.
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"\",\"sha256\":\"" + hex64 +
                              "\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":7,\"sha256\":\"" + hex64 +
                              "\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"ftp://h/f\",\"sha256\":\"" +
                              hex64 + "\"}") == Status::Unsupported);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://user@h/f\","
                              "\"sha256\":\"" + hex64 + "\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f#x\","
                              "\"sha256\":\"" + hex64 + "\"}") == Status::ParseError);
    const std::string long_url =
        "http://h/" + std::string(COGITOR_OTA_URL_MAX, 'u');
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"" + long_url +
                              "\",\"sha256\":\"" + hex64 + "\"}") == Status::Full);

    // SHA-256 is required and exactly 64 hex characters.
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\"}") ==
          Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"\"}") ==
          Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              std::string(63, 'a') + "\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              std::string(65, 'a') + "\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              std::string(200, 'a') + "\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              std::string(63, 'a') + "g\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":7}") ==
          Status::ParseError);

    // Size validation.
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"size\":-1}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"size\":1.5}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"size\":\"5\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"size\":null}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"size\":9223372036854775807}").ok());
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"size\":9223372036854775808}") ==
          Status::ParseError);

    // Force validation.
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"force\":1}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"force\":\"true\"}") == Status::ParseError);
    CHECK(ota::parse_manifest("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              hex64 + "\",\"force\":null}") == Status::ParseError);
}

void test_url_parsing()
{
    {
        const Result<ota::Url> u = ota::parse_url("http://example.com");
        CHECK(u.ok());
        CHECK(!u.value().https);
        CHECK(!u.value().ipv6);
        CHECK(u.value().host.view() == "example.com");
        CHECK_EQ_INT(u.value().port, 80);
        CHECK(u.value().target.view() == "/");
        CHECK_EQ_INT(u.value().default_port(), 80);
    }
    {
        const Result<ota::Url> u =
            ota::parse_url("https://cdn.example.com:8443/fw/v2.bin?sig=a%20b&x=1");
        CHECK(u.ok());
        CHECK(u.value().https);
        CHECK(u.value().host.view() == "cdn.example.com");
        CHECK_EQ_INT(u.value().port, 8443);
        CHECK(u.value().target.view() == "/fw/v2.bin?sig=a%20b&x=1");
        CHECK_EQ_INT(u.value().default_port(), 443);
    }
    {
        const Result<ota::Url> u = ota::parse_url("HTTP://Example.COM/Path?A=B");
        CHECK(u.ok());
        CHECK(!u.value().https);
        CHECK(u.value().host.view() == "Example.COM");
        CHECK_EQ_INT(u.value().port, 80);
        CHECK(u.value().target.view() == "/Path?A=B");
    }
    CHECK(ota::parse_url("https://h") .value().port == 443);
    CHECK(ota::parse_url("https://h").value().target.view() == "/");
    CHECK(ota::parse_url("https://h:443/x").value().port == 443);
    CHECK(ota::parse_url("http://h:080/x").value().port == 80);
    CHECK(ota::parse_url("http://h?x=1").value().target.view() == "/?x=1");
    CHECK(ota::parse_url("http://h?").value().target.view() == "/?");
    CHECK(ota::parse_url("http://h/a//b?q=/z").value().target.view() == "/a//b?q=/z");
    CHECK(ota::parse_url("http://h:65535/x").value().port == 65535);
    CHECK(ota::parse_url("http://host_with-dash.example./x").ok());

    // IPv6 literals.
    {
        const Result<ota::Url> u = ota::parse_url("http://[::1]:8080/x");
        CHECK(u.ok());
        CHECK(u.value().ipv6);
        CHECK(u.value().host.view() == "::1");
        CHECK_EQ_INT(u.value().port, 8080);
        CHECK(u.value().target.view() == "/x");
    }
    {
        const Result<ota::Url> u = ota::parse_url("https://[2001:DB8::1]/fw");
        CHECK(u.ok());
        CHECK(u.value().ipv6);
        CHECK(u.value().host.view() == "2001:DB8::1");
        CHECK_EQ_INT(u.value().port, 443);
    }
    CHECK(ota::parse_url("http://[::1]").ok());
    CHECK(ota::parse_url("http://[::ffff:192.0.2.1]:80/f").ok());

    // Malformed / rejected forms.
    const char* bad[] = {
        "",
        "example.com/fw",
        "http:/h/x",
        "://h/x",
        "http://",
        "http:///x",
        "http://h#frag",
        "http://h/f#frag",
        "http://h/f?x#frag",
        "http://h/a b",
        "http://h/a\tb",
        "http://h/a\nb",
        "http://h/a\\b",
        "http://h/f\x7f",
        "http://h/f\x80",
        "http://exa mple.com/f",
        "http://exa$mple.com/f",
        "http://:80/x",
        "http://host:/x",
        "http://host:0/x",
        "http://host:00000/x",
        "http://host:65536/x",
        "http://host:123456/x",
        "http://host:12a/x",
        "http://host:-1/x",
        "http://host:+80/x",
        "http://host:80:90/x",
        "http://user@host/x",
        "http://user:pass@host/x",
        "http://[::1",
        "http://[]/x",
        "http://[::1]x/x",
        "http://[::1]:/x",
        "http://[::1]:0/x",
        "http://[::1]:65536/x",
        "http://[zz]/x",
        "http://[1.2.3.4]/x",
        "http://[fe80::1%25eth0]/x",
        "http://::1/x",
        "http://[::1]/a b",
        "http://[::1]/a\\b",
    };
    for (const char* text : bad) {
        CHECK(!ota::parse_url(text).ok());
    }
    CHECK(ota::parse_url("ftp://h/f") == Status::Unsupported);
    CHECK(ota::parse_url("ws://h/f") == Status::Unsupported);
    CHECK(ota::parse_url("file:///x") == Status::Unsupported);
    CHECK(ota::parse_url("HTTPX://h") == Status::Unsupported);

    // Host / target / overall capacities.
    const std::string host_max(COGITOR_HTTP_HOST_MAX, 'h');
    CHECK(ota::parse_url("http://" + host_max + "/f").ok());
    CHECK(ota::parse_url("http://" + host_max + "h/f") == Status::Full);

    const std::string target_max(COGITOR_HTTP_MAX_TARGET - 1u, 'p');
    CHECK(ota::parse_url("http://h/" + target_max).ok());
    CHECK(ota::parse_url("http://h/" + target_max + "p") == Status::Full);

    const std::string huge_url =
        "http://h/" + std::string(COGITOR_OTA_URL_MAX, 'u');
    CHECK(ota::parse_url(huge_url) == Status::Full);
    const std::string max_len_ok =
        "http://h/" + std::string(COGITOR_OTA_URL_MAX - 9u, 'u');
    CHECK(ota::parse_url(max_len_ok) == Status::Full); // target exceeds 256
}

void test_sha_helpers()
{
    CHECK(ota::is_valid_sha256_hex(std::string(64, '0')));
    CHECK(ota::is_valid_sha256_hex(std::string(64, 'f')));
    CHECK(ota::is_valid_sha256_hex(std::string(64, 'F')));
    CHECK(!ota::is_valid_sha256_hex(""));
    CHECK(!ota::is_valid_sha256_hex(std::string(63, 'a')));
    CHECK(!ota::is_valid_sha256_hex(std::string(65, 'a')));
    CHECK(!ota::is_valid_sha256_hex("g" + std::string(63, 'a')));
    CHECK(!ota::is_valid_sha256_hex(std::string(64, ' ')));

    const std::string abc = "abc";
    const core::Sha256Digest digest = core::Sha256::hash(view_of(abc));
    const std::string expected =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    CHECK(sha_hex(view_of(abc)) == expected);
    CHECK(ota::sha256_matches(digest, expected));
    std::string upper = expected;
    for (char& c : upper) {
        if (c >= 'a' && c <= 'f') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    CHECK(ota::sha256_matches(digest, upper));
    CHECK(!ota::sha256_matches(digest, std::string(64, '0')));
    CHECK(!ota::sha256_matches(digest, expected.substr(0, 63)));
    CHECK(!ota::sha256_matches(digest, "z" + expected.substr(1)));
    core::Sha256Digest wrong = digest;
    wrong.bytes[31] ^= 0x01u;
    CHECK(!ota::sha256_matches(wrong, expected));
}

// ---- BlockDeviceTarget -----------------------------------------------------

class ScriptedBlockDevice final : public hal::BlockDevice {
public:
    hal::BlockDeviceInfo info_{};
    std::vector<uint8_t> memory;
    Status erase_status = Status::Ok;
    Status program_status = Status::Ok;
    Status sync_status = Status::Ok;
    Status read_status = Status::Ok;
    int erase_fail_call = 0;
    int program_fail_call = 0;
    int erase_calls = 0;
    int program_calls = 0;
    int sync_calls = 0;
    int read_calls = 0;

    explicit ScriptedBlockDevice(const hal::BlockDeviceInfo& info, uint8_t fill = 0xFFu)
        : info_(info), memory(static_cast<size_t>(info.capacity), fill)
    {
    }

    hal::BlockDeviceInfo info() const override { return info_; }

    Status read(uint64_t address, std::span<uint8_t> dst) override
    {
        ++read_calls;
        if (read_status != Status::Ok) {
            return read_status;
        }
        if (dst.empty()) {
            return Status::Ok;
        }
        if (address > info_.capacity || dst.size() > info_.capacity - address) {
            return Status::InvalidArg;
        }
        std::memcpy(dst.data(), memory.data() + static_cast<size_t>(address), dst.size());
        return Status::Ok;
    }

    Status program(uint64_t address, std::span<const uint8_t> src) override
    {
        ++program_calls;
        if ((program_fail_call > 0 && program_calls == program_fail_call) ||
            program_status != Status::Ok) {
            return program_status != Status::Ok ? program_status : Status::IoError;
        }
        if (src.empty()) {
            return Status::Ok;
        }
        if (address > info_.capacity || src.size() > info_.capacity - address) {
            return Status::InvalidArg;
        }
        std::memcpy(memory.data() + static_cast<size_t>(address), src.data(), src.size());
        return Status::Ok;
    }

    Status erase(uint64_t address, uint64_t size) override
    {
        ++erase_calls;
        if ((erase_fail_call > 0 && erase_calls == erase_fail_call) ||
            erase_status != Status::Ok) {
            return erase_status != Status::Ok ? erase_status : Status::IoError;
        }
        if (info_.erase_size == 0u || (address % info_.erase_size) != 0u ||
            (size % info_.erase_size) != 0u || address > info_.capacity ||
            size > info_.capacity - address) {
            return Status::InvalidArg;
        }
        std::memset(memory.data() + static_cast<size_t>(address), 0xFF,
                    static_cast<size_t>(size));
        return Status::Ok;
    }

    Status sync() override
    {
        ++sync_calls;
        return sync_status;
    }
};

hal::BlockDeviceInfo geometry(uint64_t capacity, uint32_t erase = 4096u)
{
    hal::BlockDeviceInfo info{};
    info.capacity = capacity;
    info.erase_size = erase;
    info.read_size = 4;
    info.program_size = 2;
    return info;
}

void test_block_target()
{
    // Sequential writes across two erase blocks inside an offset region.
    {
        hal::host::MemoryBlockDevice dev(4u * 4096u, 4096u, 4u, 2u);
        dev.fill(0xAAu);
        ota::BlockDeviceTarget target(dev, 4096u, 8192u);
        const std::vector<uint8_t> chunk1 = payload_of(3000u, 0x11u);
        const std::vector<uint8_t> chunk2 = payload_of(4500u, 0x22u);
        const size_t expected = chunk1.size() + chunk2.size();

        CHECK(!target.active());
        CHECK(target.write(std::span<const uint8_t>()) == Status::InvalidArg);
        CHECK(target.finish() == Status::InvalidArg);
        target.abort();
        CHECK_EQ_INT(dev.erase_calls(), 0);

        CHECK(target.begin(expected) == Status::Ok);
        CHECK(target.active());
        CHECK_EQ_INT(target.region_size(), 8192);
        CHECK(target.begin(expected) == Status::Busy);
        // Empty writes are no-ops even before/after erases.
        CHECK(target.write(std::span<const uint8_t>()) == Status::Ok);
        CHECK_EQ_INT(dev.erase_calls(), 0);
        CHECK_EQ_INT(dev.program_calls(), 0);

        CHECK(target.write(chunk1) == Status::Ok);
        CHECK_EQ_INT(target.bytes_written(), 3000);
        CHECK_EQ_INT(dev.erase_calls(), 1);
        CHECK_EQ_INT(dev.program_calls(), 1);
        CHECK_EQ_INT(dev.sync_calls(), 0);

        CHECK(target.write(chunk2) == Status::Ok);
        CHECK_EQ_INT(target.bytes_written(), expected);
        CHECK_EQ_INT(dev.erase_calls(), 2);
        CHECK_EQ_INT(dev.program_calls(), 2);

        CHECK(target.finish() == Status::Ok);
        CHECK(!target.active());
        CHECK_EQ_INT(dev.sync_calls(), 1);
        CHECK(target.write(chunk1) == Status::InvalidArg);
        CHECK(target.finish() == Status::InvalidArg);

        const std::vector<uint8_t>& data = dev.data();
        for (size_t i = 0; i < 4096u; ++i) {
            CHECK(data[i] == 0xAAu);
        }
        for (size_t i = 0; i < chunk1.size(); ++i) {
            CHECK(data[4096u + i] == chunk1[i]);
        }
        for (size_t i = 0; i < chunk2.size(); ++i) {
            CHECK(data[4096u + chunk1.size() + i] == chunk2[i]);
        }
        for (size_t i = 4096u + expected; i < 3u * 4096u; ++i) {
            CHECK(data[i] == 0xFFu);
        }
        for (size_t i = 3u * 4096u; i < data.size(); ++i) {
            CHECK(data[i] == 0xAAu);
        }
    }

    // Expected-size enforcement, abort/retry, and unknown expected size.
    {
        hal::host::MemoryBlockDevice dev(8192u, 4096u, 4u, 2u);
        ota::BlockDeviceTarget target(dev);
        const std::vector<uint8_t> data = payload_of(5000u, 0x33u);

        CHECK(target.begin(6000u) == Status::Ok);
        CHECK(target.write(data) == Status::Ok);
        CHECK(target.finish() == Status::InvalidArg);
        CHECK(target.active());
        CHECK_EQ_INT(dev.sync_calls(), 0);
        target.abort();
        CHECK(!target.active());
        CHECK_EQ_INT(target.bytes_written(), 0);

        // Retry with the right expected size resets counters and bytes.
        CHECK(target.begin(data.size()) == Status::Ok);
        CHECK_EQ_INT(target.bytes_written(), 0);
        CHECK(target.write(data) == Status::Ok);
        CHECK(target.finish() == Status::Ok);
        CHECK_EQ_INT(dev.sync_calls(), 1);
        CHECK_EQ_INT(dev.erase_calls(), 4u);

        // Unknown expected size accepts any non-zero image.
        CHECK(target.begin(0) == Status::Ok);
        CHECK(target.write(data) == Status::Ok);
        CHECK(target.finish() == Status::Ok);
        CHECK_EQ_INT(dev.sync_calls(), 2);

        // Expected size larger than the region fails without becoming active.
        CHECK(target.begin(8193u) == Status::Full);
        CHECK(!target.active());
        CHECK(target.begin(8192u) == Status::Ok);
        target.abort();
    }

    // Capacity overflow does not erase or program beyond the region.
    {
        hal::host::MemoryBlockDevice dev(8192u, 4096u, 4u, 2u);
        dev.fill(0x5Au);
        ota::BlockDeviceTarget target(dev, 4096u, 4096u);
        CHECK(target.begin(0) == Status::Ok);
        const std::vector<uint8_t> nearly = payload_of(4000u, 0x44u);
        const std::vector<uint8_t> one = payload_of(1u, 0x55u);
        const std::vector<uint8_t> too_many = payload_of(100u, 0x66u);
        CHECK(target.write(nearly) == Status::Ok);
        CHECK(target.write(one) == Status::Ok);
        const int erases_before = dev.erase_calls();
        const int programs_before = dev.program_calls();
        CHECK(target.write(too_many) == Status::Full);
        CHECK_EQ_INT(dev.erase_calls(), erases_before);
        CHECK_EQ_INT(dev.program_calls(), programs_before);
        CHECK_EQ_INT(target.bytes_written(), 4001);
        const std::vector<uint8_t> remaining = payload_of(95u, 0x77u);
        CHECK(target.write(remaining) == Status::Ok);
        CHECK_EQ_INT(target.bytes_written(), 4096);
        CHECK(target.write(one) == Status::Full);
        target.abort();
        CHECK_EQ_INT(dev.sync_calls(), 0);
        // Bytes outside the region are untouched.
        for (size_t i = 0; i < 4096u; ++i) {
            CHECK(dev.data()[i] == 0x5Au);
        }
    }

    // Invalid geometry is rejected by begin().
    {
        ScriptedBlockDevice zero_erase(geometry(8192u, 0u));
        CHECK(ota::BlockDeviceTarget(zero_erase).begin(1) == Status::InvalidArg);

        ScriptedBlockDevice zero_capacity(geometry(0u, 4096u));
        CHECK(ota::BlockDeviceTarget(zero_capacity).begin(1) == Status::InvalidArg);

        ScriptedBlockDevice unaligned_capacity(geometry(100u, 64u));
        CHECK(ota::BlockDeviceTarget(unaligned_capacity, 0u, 64u).begin(1) ==
              Status::InvalidArg);

        ScriptedBlockDevice dev(geometry(12288u, 4096u));
        CHECK(ota::BlockDeviceTarget(dev, 10u, 0u).begin(1) == Status::InvalidArg);
        CHECK(ota::BlockDeviceTarget(dev, 4096u + 1u, 0u).begin(1) == Status::InvalidArg);
        CHECK(ota::BlockDeviceTarget(dev, 12288u, 0u).begin(1) == Status::InvalidArg);
        CHECK(ota::BlockDeviceTarget(dev, 16384u, 0u).begin(1) == Status::InvalidArg);
        CHECK(ota::BlockDeviceTarget(dev, 0u, 4095u).begin(1) == Status::InvalidArg);
        CHECK(ota::BlockDeviceTarget(dev, 4096u, 8193u).begin(1) == Status::InvalidArg);
        CHECK(ota::BlockDeviceTarget(dev, 4096u, 16384u).begin(1) == Status::InvalidArg);
        CHECK(ota::BlockDeviceTarget(dev, 0u, 12288u).begin(1) == Status::Ok);
        CHECK(ota::BlockDeviceTarget(dev, 4096u, 8192u).begin(1) == Status::Ok);
        CHECK(ota::BlockDeviceTarget(dev, 4096u, 0u).begin(8192u) == Status::Ok);
    }

    // Erase / program / sync failure propagation and abort reset.
    {
        ScriptedBlockDevice dev(geometry(12288u, 4096u));
        ota::BlockDeviceTarget target(dev);
        const std::vector<uint8_t> chunk = payload_of(5000u, 0x77u);

        dev.erase_fail_call = 1;
        CHECK(target.begin(0) == Status::Ok);
        CHECK(target.write(chunk) == Status::IoError);
        CHECK_EQ_INT(dev.program_calls, 0);
        CHECK_EQ_INT(target.bytes_written(), 0);
        target.abort();
        CHECK(!target.active());

        // First erase succeeds, second erase fails: written stays 0.
        dev.erase_calls = 0;
        dev.erase_fail_call = 2;
        CHECK(target.begin(0) == Status::Ok);
        CHECK(target.write(chunk) == Status::IoError);
        CHECK_EQ_INT(dev.erase_calls, 2);
        CHECK_EQ_INT(dev.program_calls, 0);
        CHECK_EQ_INT(target.bytes_written(), 0);
        target.abort();

        // Program failure after successful erase.
        dev.erase_calls = 0;
        dev.erase_fail_call = 0;
        dev.program_calls = 0;
        dev.program_fail_call = 1;
        CHECK(target.begin(0) == Status::Ok);
        CHECK(target.write(chunk) == Status::IoError);
        CHECK_EQ_INT(dev.erase_calls, 2);
        CHECK_EQ_INT(dev.program_calls, 1);
        CHECK_EQ_INT(target.bytes_written(), 0);
        target.abort();

        // Sync failure leaves the target active for abort; a retry works.
        dev.program_calls = 0;
        dev.program_fail_call = 0;
        dev.sync_status = Status::IoError;
        CHECK(target.begin(chunk.size()) == Status::Ok);
        CHECK(target.write(chunk) == Status::Ok);
        CHECK(target.finish() == Status::IoError);
        CHECK(target.active());
        target.abort();
        dev.sync_status = Status::Ok;
        CHECK(target.begin(chunk.size()) == Status::Ok);
        CHECK(target.write(chunk) == Status::Ok);
        CHECK(target.finish() == Status::Ok);
        CHECK_EQ_INT(dev.sync_calls, 2);
    }

    // Abort is idempotent and usable without begin.
    {
        hal::host::MemoryBlockDevice dev(4096u, 4096u, 4u, 2u);
        ota::BlockDeviceTarget target(dev);
        target.abort();
        target.abort();
        CHECK(!target.active());
    }
}

// ---- Updater ---------------------------------------------------------------

struct ProgressObs {
    struct Item {
        int step = 0;
        std::string desc;
    };
    bool module_set = false;
    std::string module;
    std::vector<Item> items;

    std::vector<int> steps() const
    {
        std::vector<int> out;
        for (const Item& item : items) {
            out.push_back(item.step);
        }
        return out;
    }
};

ProgressObs* g_progress = nullptr;

void record_progress(std::string_view module, int step, std::string_view desc)
{
    if (g_progress == nullptr) {
        return;
    }
    if (!g_progress->module_set) {
        g_progress->module_set = true;
        g_progress->module.assign(module);
    }
    g_progress->items.push_back(ProgressObs::Item{step, std::string(desc)});
}

struct CancelObs {
    int calls = 0;
    int cancel_at = 0;
    bool cancelled = false;
};

CancelObs* g_cancel = nullptr;

bool poll_cancel()
{
    if (g_cancel == nullptr) {
        return false;
    }
    ++g_cancel->calls;
    if (g_cancel->cancel_at > 0 && g_cancel->calls >= g_cancel->cancel_at) {
        g_cancel->cancelled = true;
    }
    return g_cancel->cancelled;
}

class FakeDownloader final : public ota::Downloader {
public:
    std::vector<std::vector<uint8_t>> chunks;
    Status pre_status = Status::Ok;
    Status post_status = Status::IoError;
    int fail_after_chunks = -1;
    uint64_t content_length = 0;
    int calls = 0;
    ota::Url last_url{};

    Status fetch(const ota::Url& url, ota::ChunkSink sink,
                 uint64_t& content_length_out) override
    {
        ++calls;
        last_url = url;
        content_length_out = 0;
        if (pre_status != Status::Ok) {
            return pre_status;
        }
        for (size_t i = 0; i < chunks.size(); ++i) {
            if (fail_after_chunks >= 0 &&
                static_cast<int>(i) >= fail_after_chunks) {
                return post_status;
            }
            const Status st = sink(std::span<const uint8_t>(
                chunks[i].data(), chunks[i].size()));
            if (st != Status::Ok) {
                return st;
            }
        }
        if (fail_after_chunks >= 0 &&
            fail_after_chunks <= static_cast<int>(chunks.size())) {
            return post_status;
        }
        content_length_out = content_length;
        return Status::Ok;
    }
};

class FakeTarget final : public ota::FirmwareTarget {
public:
    Status begin_status = Status::Ok;
    Status write_status = Status::Ok;
    Status finish_status = Status::Ok;
    int fail_write_at = 0;
    int begin_calls = 0;
    int write_calls = 0;
    int finish_calls = 0;
    int abort_calls = 0;
    uint64_t expected_size = 0;
    std::vector<uint8_t> bytes;

    Status begin(uint64_t expected) override
    {
        ++begin_calls;
        expected_size = expected;
        if (begin_status != Status::Ok) {
            return begin_status;
        }
        bytes.clear();
        return Status::Ok;
    }

    Status write(std::span<const uint8_t> data) override
    {
        ++write_calls;
        if (fail_write_at > 0) {
            if (write_calls == fail_write_at) {
                return write_status != Status::Ok ? write_status : Status::IoError;
            }
        } else if (write_status != Status::Ok) {
            return write_status;
        }
        bytes.insert(bytes.end(), data.begin(), data.end());
        return Status::Ok;
    }

    Status finish() override
    {
        ++finish_calls;
        return finish_status;
    }

    void abort() noexcept override { ++abort_calls; }
};

void expect_progress_steps(const ProgressObs& obs, std::initializer_list<int> expected)
{
    const std::vector<int> want(expected);
    const std::vector<int> got = obs.steps();
    CHECK(got == want);
}

void test_updater_success()
{
    const std::vector<uint8_t> payload = payload_of(1000u, 0x21u);

    // Regular 10% progress with chunks of 100 bytes; an empty chunk between
    // data chunks is ignored without extra writes.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        downloader.chunks.insert(downloader.chunks.begin() + 3,
                                 std::vector<uint8_t>{});
        downloader.content_length = payload.size();
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CancelObs cancel;
        g_cancel = &cancel;

        const ota::Outcome outcome = updater.install(
            make_manifest(payload), fn<&record_progress>(), fn<&poll_cancel>());
        CHECK(outcome == ota::Outcome::Completed);
        CHECK_EQ_INT(target.begin_calls, 1);
        CHECK_EQ_INT(target.begin_calls, 1);
        CHECK_EQ_INT(target.expected_size, payload.size());
        CHECK_EQ_INT(target.write_calls, 10);
        CHECK_EQ_INT(target.finish_calls, 1);
        CHECK_EQ_INT(target.abort_calls, 0);
        CHECK(target.bytes == payload);
        CHECK_EQ_INT(downloader.calls, 1);
        CHECK(downloader.last_url.host.view() == "example.com");
        CHECK(downloader.last_url.target.view() == "/fw.bin");

        CHECK(obs.module == "main");
        expect_progress_steps(obs, {0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 101});
        CHECK(obs.items.front().desc == "Starting OTA download");
        CHECK(obs.items.back().desc == "OTA complete");
        for (size_t i = 1; i + 1 < obs.items.size(); ++i) {
            CHECK(obs.items[i].desc == "Downloading firmware");
        }
        // Calls: pre-start, post-begin, 10 data chunks + empty chunk, post-fetch.
        CHECK_EQ_INT(cancel.calls, 14);
        g_progress = nullptr;
        g_cancel = nullptr;
    }

    // Custom module and custom progress step; uppercase SHA accepted.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::UpdaterOptions opts{};
        opts.progress_step = 25;
        ota::Updater updater(downloader, target, opts);
        ProgressObs obs;
        g_progress = &obs;
        std::string json = make_manifest(payload, "aux", "9.9.9");
        const size_t sha_pos = json.find("sha256\":\"") + 9u;
        for (size_t i = 0; i < 64u; ++i) {
            char& c = json[sha_pos + i];
            if (c >= 'a' && c <= 'f') {
                c = static_cast<char>(c - 'a' + 'A');
            }
        }
        CHECK(updater.install(json, fn<&record_progress>()) ==
              ota::Outcome::Completed);
        CHECK(obs.module == "aux");
        expect_progress_steps(obs, {0, 30, 60, 90, 101});
        CHECK(target.bytes == payload);
        g_progress = nullptr;
    }

    // Invalid progress_step values normalize to 10.
    for (uint8_t bad_step : {static_cast<uint8_t>(0), static_cast<uint8_t>(100),
                             static_cast<uint8_t>(255)}) {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::UpdaterOptions opts{};
        opts.progress_step = bad_step;
        ota::Updater updater(downloader, target, opts);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::Completed);
        expect_progress_steps(obs, {0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 101});
        g_progress = nullptr;
    }

    // Unknown manifest size falls back to the downloader content length or
    // completes without intermediate percentages.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        downloader.content_length = payload.size();
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest_with(payload, ""), fn<&record_progress>()) ==
              ota::Outcome::Completed);
        expect_progress_steps(obs, {0, 101});
        CHECK_EQ_INT(target.expected_size, 0);
        CHECK(target.bytes == payload);
        g_progress = nullptr;
    }
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        downloader.content_length = 0;
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest_with(payload, "0"), fn<&record_progress>()) ==
              ota::Outcome::Completed);
        expect_progress_steps(obs, {0, 101});
        g_progress = nullptr;
    }

    // Single large chunk jumps straight to clamped 99 without reporting 100.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, payload.size());
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::Completed);
        expect_progress_steps(obs, {0, 99, 101});
        CHECK(obs.items[1].desc == "Downloading firmware");
        g_progress = nullptr;
    }

    // Direct Manifest with empty module uses main; single-byte chunks.
    {
        const std::vector<uint8_t> tiny = payload_of(3u, 1u);
        FakeDownloader downloader;
        downloader.chunks = split_chunks(tiny, 1u);
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ota::Manifest manifest{};
        CHECK(manifest.version.assign("1.0.0"));
        CHECK(manifest.url.assign("https://h/fw"));
        CHECK(manifest.sha256.assign(sha_hex(tiny)));
        manifest.size = tiny.size();
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(manifest, fn<&record_progress>()) ==
              ota::Outcome::Completed);
        CHECK(obs.module == "main");
        CHECK(target.bytes == tiny);
        CHECK(downloader.last_url.https);
        CHECK_EQ_INT(downloader.last_url.port, 443);
        g_progress = nullptr;
    }
}

void test_updater_download_failures()
{
    const std::vector<uint8_t> payload = payload_of(300u, 0x42u);

    // Downloader fails before any chunk.
    {
        FakeDownloader downloader;
        downloader.pre_status = Status::Timeout;
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::DownloadFailed);
        expect_progress_steps(obs, {0, -1});
        CHECK(obs.items.back().desc == "download failed: Timeout");
        CHECK_EQ_INT(target.begin_calls, 1);
        CHECK_EQ_INT(target.write_calls, 0);
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }

    // Downloader fails mid-stream after writing two chunks.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        downloader.fail_after_chunks = 2;
        downloader.post_status = Status::Closed;
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::DownloadFailed);
        CHECK_EQ_INT(target.write_calls, 2);
        CHECK_EQ_INT(target.bytes.size(), 200u);
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        expect_progress_steps(obs, {0, 33, 66, -1});
        g_progress = nullptr;
    }

    // Declared size smaller than downloaded data.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest_with(payload, "150"),
                              fn<&record_progress>()) == ota::Outcome::DownloadFailed);
        expect_progress_steps(obs, {0, 66, -1});
        CHECK(obs.items.back().desc == "size mismatch");
        CHECK_EQ_INT(target.bytes.size(), 100u);
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }

    // Declared size larger than downloaded data.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest_with(payload, "500"),
                              fn<&record_progress>()) == ota::Outcome::DownloadFailed);
        expect_progress_steps(obs, {0, 20, 40, 60, -1});
        CHECK(obs.items.back().desc == "size mismatch");
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }

    // Content-Length mismatch with unknown manifest size.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        downloader.content_length = payload.size() + 1u;
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest_with(payload, ""),
                              fn<&record_progress>()) == ota::Outcome::DownloadFailed);
        expect_progress_steps(obs, {0, -1});
        CHECK(obs.items.back().desc == "size mismatch");
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        downloader.content_length = payload.size() - 1u;
        FakeTarget target;
        ota::Updater updater(downloader, target);
        CHECK(updater.install(make_manifest_with(payload, "")) ==
              ota::Outcome::DownloadFailed);
        CHECK_EQ_INT(target.abort_calls, 1);
    }

    // Empty response (only empty chunks or nothing) is rejected.
    {
        FakeDownloader downloader;
        downloader.chunks.emplace_back();
        downloader.chunks.emplace_back();
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest_with({}, ""), fn<&record_progress>()) ==
              ota::Outcome::DownloadFailed);
        expect_progress_steps(obs, {0, -1});
        CHECK(obs.items.back().desc == "empty image");
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }
    {
        FakeDownloader downloader;
        FakeTarget target;
        ota::Updater updater(downloader, target);
        CHECK(updater.install(make_manifest_with({}, "0")) ==
              ota::Outcome::DownloadFailed);
        CHECK_EQ_INT(target.abort_calls, 1);
    }

    // Policy size limit rejects known oversize before begin, and unknown-size
    // streams mid-transfer.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::UpdaterOptions opts{};
        opts.max_image_bytes = payload.size() - 1u;
        ota::Updater updater(downloader, target, opts);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::DownloadFailed);
        expect_progress_steps(obs, {0, -1});
        CHECK(obs.items.back().desc == "image too large");
        CHECK_EQ_INT(target.begin_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 0);
        CHECK_EQ_INT(downloader.calls, 0);
        g_progress = nullptr;
    }
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::UpdaterOptions opts{};
        opts.max_image_bytes = 200u;
        ota::Updater updater(downloader, target, opts);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest_with(payload, ""),
                              fn<&record_progress>()) == ota::Outcome::DownloadFailed);
        expect_progress_steps(obs, {0, -1});
        CHECK(obs.items.back().desc == "image too large");
        CHECK_EQ_INT(target.write_calls, 2);
        CHECK_EQ_INT(target.bytes.size(), 200u);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }
    {
        const std::vector<uint8_t> exact = payload_of(200u, 7u);
        FakeDownloader downloader;
        downloader.chunks = split_chunks(exact, 100u);
        FakeTarget target;
        ota::UpdaterOptions opts{};
        opts.max_image_bytes = 200u;
        ota::Updater updater(downloader, target, opts);
        CHECK(updater.install(make_manifest_with(exact, "")) ==
              ota::Outcome::Completed);
        CHECK(target.bytes == exact);
    }
}

class ReasonDownloader final : public ota::Downloader {
public:
    Status status = Status::IoError;
    ota::DownloadError error{};
    int calls = 0;

    Status fetch(const ota::Url&, ota::ChunkSink, uint64_t& content_length) override
    {
        ++calls;
        content_length = 0;
        return status;
    }

    ota::DownloadError last_error() const noexcept override { return error; }
};

// The `o/p` description names whatever the transport could tell us: the HTTP status,
// else the connect class, else the Status; the bare sentence when nothing is known.
void test_updater_download_reasons()
{
    const std::vector<uint8_t> payload = payload_of(64u, 0x10u);

    struct Case {
        Status status;
        hal::OpenFailure link;
        uint16_t http_status;
        const char* desc;
    };

    const Case cases[] = {
        {Status::IoError, hal::OpenFailure::Unknown, 404, "download failed: HTTP 404"},
        {Status::IoError, hal::OpenFailure::Unknown, 503, "download failed: HTTP 503"},
        {Status::IoError, hal::OpenFailure::Unknown, 302, "download failed: HTTP 302"},
        {Status::IoError, hal::OpenFailure::Name, 0, "download failed: host not found"},
        {Status::IoError, hal::OpenFailure::Refused, 0, "download failed: connection refused"},
        {Status::IoError, hal::OpenFailure::Unreachable, 0,
         "download failed: network unreachable"},
        {Status::Timeout, hal::OpenFailure::Timeout, 0, "download failed: connect timeout"},
        {Status::IoError, hal::OpenFailure::TlsUntrusted, 0,
         "download failed: TLS certificate not trusted"},
        {Status::IoError, hal::OpenFailure::TlsAlert, 0, "download failed: TLS handshake failed"},
        {Status::NoMem, hal::OpenFailure::Socket, 0, "download failed: socket unavailable"},
        // No transport class: the Status is the only signal left, except for the
        // IoError catch-all, which repeats nothing.
        {Status::Closed, hal::OpenFailure::Unknown, 0, "download failed: Closed"},
        {Status::Timeout, hal::OpenFailure::Unknown, 0, "download failed: Timeout"},
        {Status::IoError, hal::OpenFailure::Unknown, 0, "download failed"},
        // An answer from the server outranks the transport class.
        {Status::IoError, hal::OpenFailure::TlsAlert, 413, "download failed: HTTP 413"},
    };

    for (const Case& c : cases) {
        ReasonDownloader downloader;
        downloader.status = c.status;
        downloader.error = {c.link, c.http_status};
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::DownloadFailed);
        g_progress = nullptr;
        expect_progress_steps(obs, {0, -1});
        CHECK(obs.items.back().desc == c.desc);
        CHECK_EQ_INT(target.abort_calls, 1);
    }
}

void test_updater_manifest_errors()
{
    FakeDownloader downloader;
    downloader.chunks = split_chunks(payload_of(4u, 1u), 4u);
    FakeTarget target;
    ota::Updater updater(downloader, target);
    ProgressObs obs;
    g_progress = &obs;

    // Malformed JSON through install(json).
    const char* bad_json[] = {
        "",
        "not json",
        "{}",
        "{\"version\":\"1\"}",
        "{\"version\":\"1\",\"url\":\"http://h/f\"}",
        "{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"00\"}",
        "{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\""
        "000000000000000000000000000000000000000000000000000000000000000\"}",
        "{\"version\":\"1\",\"url\":\"ftp://h/f\",\"sha256\":\""
        "0000000000000000000000000000000000000000000000000000000000000000\"}",
    };
    for (const char* json : bad_json) {
        const ota::Outcome outcome = updater.install(json, fn<&record_progress>());
        CHECK(outcome == ota::Outcome::InvalidManifest);
        CHECK(!obs.items.empty());
        CHECK(obs.items.back().step == -1);
        CHECK(obs.items.back().desc == "invalid OTA manifest");
        CHECK(obs.module == "main");
       obs.items.clear();
        obs.module_set = false;
        obs.module.clear();
    }

    // Unsupported stream mode.
    const std::string sha = std::string(64, '0');
    CHECK(updater.install("{\"version\":\"1\",\"url\":\"http://h/f\",\"sha256\":\"" +
                              sha + "\",\"stream\":\"mqtt\"}",
                          fn<&record_progress>()) == ota::Outcome::InvalidManifest);
    CHECK(obs.items.back().step == -1);
    obs.items.clear();
    obs.module_set = false;
    obs.module.clear();

    // Manually constructed invalid manifests: empty version, bad/unsupported
    // URL, bad sha256. No downloader/target calls occur.
    ota::Manifest manifest{};
    CHECK(manifest.url.assign("http://h/f"));
    CHECK(manifest.sha256.assign(sha));
    CHECK(updater.install(manifest, fn<&record_progress>()) ==
          ota::Outcome::InvalidManifest);
    CHECK(obs.items.size() == 1 && obs.items[0].step == -1);
    obs.items.clear();
    obs.module_set = false;
    obs.module.clear();

    CHECK(manifest.version.assign("1"));
    CHECK(manifest.url.assign("ftp://h/f"));
    CHECK(updater.install(manifest, fn<&record_progress>()) ==
          ota::Outcome::InvalidManifest);
    obs.items.clear();
    obs.module_set = false;
    obs.module.clear();

    CHECK(manifest.url.assign("http://h/f"));
    CHECK(manifest.sha256.assign("bad"));
    CHECK(updater.install(manifest, fn<&record_progress>()) ==
          ota::Outcome::InvalidManifest);
    obs.items.clear();
    obs.module_set = false;
    obs.module.clear();

    CHECK_EQ_INT(downloader.calls, 0);
    CHECK_EQ_INT(target.begin_calls, 0);
    CHECK_EQ_INT(target.write_calls, 0);
    CHECK_EQ_INT(target.finish_calls, 0);
    CHECK_EQ_INT(target.abort_calls, 0);
    g_progress = nullptr;
}

void test_updater_checksum_and_flash_failures()
{
    const std::vector<uint8_t> payload = payload_of(250u, 0x13u);

    // SHA mismatch: full payload written, no finish/sync/commit.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        downloader.content_length = payload.size();
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        std::string json = make_manifest(payload);
        const size_t sha_pos = json.find("sha256\":\"") + 9u;
        for (size_t i = 0; i < 64u; ++i) {
            json[sha_pos + i] = '0';
        }
        CHECK(updater.install(json, fn<&record_progress>()) ==
              ota::Outcome::ChecksumFailed);
        expect_progress_steps(obs, {0, 40, 80, 99, -2});
        CHECK(obs.items.back().desc == "sha256 mismatch");
        CHECK(target.bytes == payload);
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }

    // Target begin failure: no download.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        target.begin_status = Status::NoMem;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::FlashFailed);
        expect_progress_steps(obs, {0, -3});
        CHECK(obs.items.back().desc == "flash begin failed");
        CHECK_EQ_INT(target.abort_calls, 0);
        CHECK_EQ_INT(downloader.calls, 0);
        CHECK_EQ_INT(target.write_calls, 0);
        g_progress = nullptr;
    }

    // Target write failure on the first chunk.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        target.write_status = Status::IoError;
        target.fail_write_at = 1;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::FlashFailed);
        expect_progress_steps(obs, {0, -3});
        CHECK(obs.items.back().desc == "flash write failed");
        CHECK_EQ_INT(target.begin_calls, 1);
        CHECK_EQ_INT(target.write_calls, 1);
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        CHECK(target.bytes.empty());
        g_progress = nullptr;
    }

    // Target write failure on the second chunk keeps the first chunk bytes.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        target.fail_write_at = 2;
        target.write_status = Status::Full;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::FlashFailed);
        expect_progress_steps(obs, {0, 40, -3});
        CHECK_EQ_INT(target.write_calls, 2);
        CHECK_EQ_INT(target.bytes.size(), 100u);
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }

    // Target finish/sync failure: abort is still invoked.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        target.finish_status = Status::IoError;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>()) ==
              ota::Outcome::FlashFailed);
        expect_progress_steps(obs, {0, 40, 80, 99, -3});
        CHECK(obs.items.back().desc == "flash finish failed");
        CHECK(target.bytes == payload);
        CHECK_EQ_INT(target.finish_calls, 1);
        CHECK_EQ_INT(target.abort_calls, 1);
        g_progress = nullptr;
    }
}

void test_updater_cancel_and_reuse()
{
    const std::vector<uint8_t> payload = payload_of(300u, 0x66u);

    // Pre-cancelled: no begin, no download.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CancelObs cancel;
        cancel.cancelled = true;
        g_cancel = &cancel;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>(),
                              fn<&poll_cancel>()) == ota::Outcome::Cancelled);
        expect_progress_steps(obs, {0, -4});
        CHECK(obs.items.back().desc == "cancelled");
        CHECK_EQ_INT(cancel.calls, 1);
        CHECK_EQ_INT(target.begin_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 0);
        CHECK_EQ_INT(downloader.calls, 0);
        g_progress = nullptr;
        g_cancel = nullptr;
    }

    // Cancelled after begin, before fetch.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CancelObs cancel;
        cancel.cancel_at = 2;
        g_cancel = &cancel;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>(),
                              fn<&poll_cancel>()) == ota::Outcome::Cancelled);
        expect_progress_steps(obs, {0, -4});
        CHECK_EQ_INT(cancel.calls, 2);
        CHECK_EQ_INT(target.begin_calls, 1);
        CHECK_EQ_INT(target.abort_calls, 1);
        CHECK_EQ_INT(downloader.calls, 0);
        g_progress = nullptr;
        g_cancel = nullptr;
    }

    // Cancelled on the first chunk.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CancelObs cancel;
        cancel.cancel_at = 3;
        g_cancel = &cancel;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>(),
                              fn<&poll_cancel>()) == ota::Outcome::Cancelled);
        expect_progress_steps(obs, {0, -4});
        CHECK_EQ_INT(cancel.calls, 3);
        CHECK_EQ_INT(target.write_calls, 0);
        CHECK_EQ_INT(target.abort_calls, 1);
        CHECK_EQ_INT(target.finish_calls, 0);
        g_progress = nullptr;
        g_cancel = nullptr;
    }

    // Cancelled mid-download after the first chunk.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CancelObs cancel;
        cancel.cancel_at = 4; // pre-start, post-begin, chunk 1 poll, chunk 2 poll
        g_cancel = &cancel;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>(),
                              fn<&poll_cancel>()) == ota::Outcome::Cancelled);
        expect_progress_steps(obs, {0, 33, -4});
        CHECK_EQ_INT(cancel.calls, 4);
        CHECK_EQ_INT(target.write_calls, 1);
        CHECK_EQ_INT(target.bytes.size(), 100u);
        CHECK_EQ_INT(target.abort_calls, 1);
        CHECK_EQ_INT(target.finish_calls, 0);
        g_progress = nullptr;
        g_cancel = nullptr;
    }

    // Cancellation requested during the final chunk is honored before commit.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, payload.size());
        FakeTarget target;
        ota::Updater updater(downloader, target);
        ProgressObs obs;
        g_progress = &obs;
        CancelObs cancel;
        cancel.cancel_at = 4; // pre-start, post-begin, single chunk, post-fetch
        g_cancel = &cancel;
        CHECK(updater.install(make_manifest(payload), fn<&record_progress>(),
                              fn<&poll_cancel>()) == ota::Outcome::Cancelled);
        expect_progress_steps(obs, {0, 99, -4});
        CHECK_EQ_INT(cancel.calls, 4);
        CHECK(target.bytes == payload);
        CHECK_EQ_INT(target.abort_calls, 1);
        CHECK_EQ_INT(target.finish_calls, 0);
        g_progress = nullptr;
        g_cancel = nullptr;
    }

    // Reuse after cancellation without a cancel callback clears old state and
    // hashes from scratch; a second retry after a checksum failure also works.
    {
        FakeDownloader downloader;
        downloader.chunks = split_chunks(payload, 100u);
        FakeTarget target;
        ota::Updater updater(downloader, target);

        CancelObs cancel;
        cancel.cancel_at = 3;
        g_cancel = &cancel;
        CHECK(updater.install(make_manifest(payload), {}, fn<&poll_cancel>()) ==
              ota::Outcome::Cancelled);
        g_cancel = nullptr;

        CHECK(updater.install(make_manifest(payload)) == ota::Outcome::Completed);
        CHECK(target.bytes == payload);
        CHECK_EQ_INT(target.abort_calls, 1);
        CHECK_EQ_INT(target.finish_calls, 1);

        // Different payload with wrong manifest hash, then correct retry.
        const std::vector<uint8_t> other = payload_of(200u, 0x99u);
        downloader.chunks = split_chunks(other, 50u);
        FakeTarget target2;
        ota::Updater updater2(downloader, target2);
        std::string bad = make_manifest(other);
        bad.replace(bad.find(sha_hex(other)), 64u, std::string(64, '0'));
        CHECK(updater2.install(bad) == ota::Outcome::ChecksumFailed);
        CHECK(updater2.install(make_manifest(other)) == ota::Outcome::Completed);
        CHECK(target2.bytes == other);
        CHECK_EQ_INT(target2.begin_calls, 2);
        CHECK_EQ_INT(target2.abort_calls, 1);
        CHECK_EQ_INT(target2.finish_calls, 1);
    }
}

struct ReenterObs {
    ota::Updater* updater = nullptr;
    ota::Manifest manifest{};
    bool attempted = false;
    int nested_progress_calls = 0;
    ota::Outcome nested = ota::Outcome::Completed;
};

ReenterObs* g_reenter = nullptr;

void reenter_progress(std::string_view, int step, std::string_view)
{
    if (g_reenter == nullptr) {
        return;
    }
    if (step == 0 && !g_reenter->attempted) {
        g_reenter->attempted = true;
        g_reenter->nested = g_reenter->updater->install(g_reenter->manifest, {}, {});
    }
}

void test_updater_reentrancy()
{
    const std::vector<uint8_t> payload = payload_of(100u, 0x71u);
    FakeDownloader downloader;
    downloader.chunks = split_chunks(payload, 50u);
    FakeTarget target;
    ota::Updater updater(downloader, target);
    const Result<ota::Manifest> parsed = ota::parse_manifest(make_manifest(payload));
    CHECK(parsed.ok());

    ReenterObs reenter;
    reenter.updater = &updater;
    reenter.manifest = parsed.value();
    g_reenter = &reenter;
    CHECK(updater.install(parsed.value(), fn<&reenter_progress>()) ==
          ota::Outcome::Completed);
    CHECK(reenter.attempted);
    CHECK(reenter.nested == ota::Outcome::Busy);
    CHECK_EQ_INT(downloader.calls, 1);
    CHECK_EQ_INT(target.begin_calls, 1);
    CHECK_EQ_INT(target.finish_calls, 1);
    CHECK(target.bytes == payload);
    g_reenter = nullptr;
}

// ---- HTTP downloader -------------------------------------------------------

#ifdef COGITOR_OTA_HAVE_HTTP

class OtaTestStream final : public hal::Stream {
public:
    Status open_status = Status::Ok;
    hal::OpenFailure open_failure_ = hal::OpenFailure::Unknown;
    Status read_error = Status::Ok;
    bool eof = false;
    bool is_open_ = false;
    size_t max_read = 0;
    int open_count = 0;
    int close_count = 0;
    std::string opened_host;
    uint16_t opened_port = 0;
    std::string rx;
    size_t rx_pos = 0;
    std::string tx;

    Status open(std::string_view host, uint16_t port, uint32_t) override
    {
        ++open_count;
        opened_host.assign(host);
        opened_port = port;
        if (open_status != Status::Ok) {
            return open_status;
        }
        open_failure_ = hal::OpenFailure::Unknown;
        is_open_ = true;
        return Status::Ok;
    }

    hal::OpenFailure open_failure() const noexcept override { return open_failure_; }

    void close() noexcept override
    {
        if (is_open_) {
            ++close_count;
        }
        is_open_ = false;
    }

    bool is_open() const noexcept override { return is_open_; }

    Result<size_t> read(std::span<uint8_t> dst, uint32_t) override
    {
        if (!is_open_) {
            return Status::Closed;
        }
        if (rx_pos >= rx.size()) {
            if (read_error != Status::Ok) {
                return read_error;
            }
            if (eof) {
                return Status::Closed;
            }
            return size_t{0};
        }
        if (dst.empty()) {
            return size_t{0};
        }
        size_t n = std::min(dst.size(), rx.size() - rx_pos);
        if (max_read != 0u && n > max_read) {
            n = max_read;
        }
        for (size_t i = 0; i < n; ++i) {
            dst[i] = static_cast<uint8_t>(rx[rx_pos + i]);
        }
        rx_pos += n;
        return n;
    }

    bool write(std::span<const uint8_t> head,
               std::span<const uint8_t> tail = {}) override
    {
        if (!is_open_) {
            return false;
        }
        tx.append(reinterpret_cast<const char*>(head.data()), head.size());
        tx.append(reinterpret_cast<const char*>(tail.data()), tail.size());
        return true;
    }

    void feed(std::string_view text) { rx.append(text); }
};

struct Collector {
    std::vector<uint8_t> bytes;
    Status stop_status = Status::Ok;
    size_t stop_after = 0;
    int calls = 0;

    Status on(std::span<const uint8_t> data)
    {
        ++calls;
        const size_t take =
            stop_after == 0u ? data.size() : std::min(data.size(), stop_after - bytes.size());
        bytes.insert(bytes.end(), data.begin(),
                     data.begin() + static_cast<std::ptrdiff_t>(take));
        if (stop_status != Status::Ok && bytes.size() >= stop_after) {
            return stop_status;
        }
        return Status::Ok;
    }
};

std::string bytes_string(const std::vector<uint8_t>& data)
{
    return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

void test_http_downloader()
{
    const std::string body = "firmware-bytes";

    // 200 with Content-Length, explicit port, Host header, path+query.
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\n\r\n" + body);
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url =
            ota::parse_url("http://example.com:8080/fw/a.bin?sig=1");
        CHECK(url.ok());
        Collector col;
        uint64_t cl = 123;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(cl, body.size());
        CHECK(bytes_string(col.bytes) == body);
        CHECK_EQ_INT(stream.open_count, 1);
        CHECK(stream.opened_host == "example.com");
        CHECK_EQ_INT(stream.opened_port, 8080);
        CHECK(stream.tx.find("GET /fw/a.bin?sig=1 HTTP/1.1\r\n") != std::string::npos);
        CHECK(stream.tx.find("Host: example.com:8080\r\n") != std::string::npos);
    }

    // Default HTTP port omits :80 in Host; Host header for HTTPS default 443
    // and explicit 8443; opened port always reflects URL.
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        ota::HttpDownloader downloader(stream);
        Collector col;
        uint64_t cl = 0;
        const Result<ota::Url> url = ota::parse_url("http://example.com/fw.bin");
        CHECK(url.ok());
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(stream.opened_port, 80);
        CHECK(stream.tx.find("Host: example.com\r\n") != std::string::npos);
        CHECK(stream.tx.find("Host: example.com:80") == std::string::npos);
        CHECK(bytes_string(col.bytes) == "ok");
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        ota::HttpDownloader downloader(stream);
        Collector col;
        uint64_t cl = 0;
        const Result<ota::Url> url = ota::parse_url("https://cdn.example.com/fw.bin");
        CHECK(url.ok());
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(stream.opened_port, 443);
        CHECK(stream.tx.find("Host: cdn.example.com\r\n") != std::string::npos);
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        ota::HttpDownloader downloader(stream);
        Collector col;
        uint64_t cl = 0;
        const Result<ota::Url> url =
            ota::parse_url("https://cdn.example.com:8443/fw.bin");
        CHECK(url.ok());
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(stream.opened_port, 8443);
        CHECK(stream.tx.find("Host: cdn.example.com:8443\r\n") != std::string::npos);
        // A successful fetch leaves no cause behind, so a later failure cannot
        // inherit the class of an earlier attempt.
        CHECK(downloader.last_error().link == hal::OpenFailure::Unknown);
        CHECK_EQ_INT(downloader.last_error().http_status, 0);
    }

    // IPv6 Host header keeps brackets; stream receives the raw host.
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nx");
        ota::HttpDownloader downloader(stream);
        Collector col;
        uint64_t cl = 0;
        const Result<ota::Url> url = ota::parse_url("http://[::1]:8080/fw");
        CHECK(url.ok());
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK(stream.opened_host == "::1");
        CHECK_EQ_INT(stream.opened_port, 8080);
        CHECK(stream.tx.find("Host: [::1]:8080\r\n") != std::string::npos);
    }

    // Chunked response with trailers, read one byte at a time.
    {
        OtaTestStream stream;
        stream.max_read = 1;
        stream.feed("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                    "5\r\nhello\r\n6\r\n world\r\n0\r\nX-Trailer: 1\r\n\r\n");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 99;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(cl, 0);
        CHECK(bytes_string(col.bytes) == "hello world");
    }

    // Close-delimited HTTP/1.0 response body.
    {
        OtaTestStream stream;
        stream.eof = true;
        stream.feed("HTTP/1.0 200 OK\r\n\r\nabcde");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 77;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(cl, 0);
        CHECK(bytes_string(col.bytes) == "abcde");
        CHECK_EQ_INT(stream.close_count, 1);
    }

    // Large fragmented body across many internal 128-byte client reads.
    {
        std::vector<uint8_t> large = payload_of(1500u, 0x31u);
        OtaTestStream stream;
        stream.max_read = 7;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 1500\r\n\r\n" +
                    bytes_string(large));
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 0;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(cl, 1500);
        CHECK(col.bytes == large);
    }

    // Sink failure aborts the request and closes the stream; content_length is
    // not reported on failure.
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\n" +
                    std::string(100, 'x'));
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        col.stop_status = Status::Busy;
        col.stop_after = 10;
        uint64_t cl = 55;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Busy);
        CHECK_EQ_INT(cl, 0);
        CHECK_EQ_INT(col.bytes.size(), 10u);
        CHECK(stream.close_count >= 1);
    }

    // Non-200 statuses are IoError, never delivered to the sink and never
    // followed as redirects.
    const char* non_ok[] = {
        "HTTP/1.1 404 Not Found\r\nContent-Length: 7\r\n\r\nmissing",
        "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n",
        "HTTP/1.1 500 Internal Server Error\r\nTransfer-Encoding: chunked\r\n\r\n"
        "4\r\noops\r\n0\r\n\r\n",
        "HTTP/1.1 302 Found\r\nLocation: http://h/other\r\nContent-Length: 4\r\n\r\nmove",
        "HTTP/1.1 302 Found\r\nContent-Length: 0\r\n\r\n",
        "HTTP/1.1 204 No Content\r\n\r\n",
        "HTTP/1.1 201 Created\r\nContent-Length: 2\r\n\r\nok",
        "HTTP/1.1 206 Partial Content\r\nContent-Length: 2\r\n\r\nok",
    };
    for (const char* response : non_ok) {
        OtaTestStream stream;
        stream.feed(response);
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 44;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::IoError);
        CHECK_EQ_INT(cl, 0);
        CHECK_EQ_INT(col.calls, 0);
        CHECK(stream.tx.find("GET /fw HTTP/1.1\r\n") != std::string::npos);
        CHECK_EQ_INT(downloader.last_error().http_status,
                     (response[9] - 0x30) * 100 + (response[10] - 0x30) * 10 +
                         (response[11] - 0x30));
    }

    // A connect failure keeps the port's class for the report, and the next fetch
    // clears it: a stale cause must not describe a later attempt on the same
    // downloader.
    {
        OtaTestStream stream;
        stream.open_status = Status::IoError;
        stream.open_failure_ = hal::OpenFailure::Name;
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 4;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::IoError);
        CHECK(downloader.last_error().link == hal::OpenFailure::Name);
        CHECK_EQ_INT(downloader.last_error().http_status, 0);

        stream.open_status = Status::Ok;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
        cl = 9;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK(downloader.last_error().link == hal::OpenFailure::Unknown);
        CHECK_EQ_INT(downloader.last_error().http_status, 0);
    }

    // Interim 100 Continue before the final 200 is skipped.
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 100 Continue\r\n\r\n"
                    "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\ndata");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 0;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(cl, 4);
        CHECK(bytes_string(col.bytes) == "data");
    }

    // Empty Content-Length: 0 is a valid empty 200 body.
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 12;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Ok);
        CHECK_EQ_INT(cl, 0);
        CHECK_EQ_INT(col.calls, 0);
    }

    // Open failure and read failures propagate.
    {
        OtaTestStream stream;
        stream.open_status = Status::IoError;
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 9;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::IoError);
        CHECK_EQ_INT(cl, 0);
        CHECK_EQ_INT(col.calls, 0);
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n123");
        stream.eof = true;
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 9;
        const Status st = downloader.fetch(url.value(), bind<&Collector::on>(&col), cl);
        CHECK(st != Status::Ok);
        CHECK_EQ_INT(cl, 0);
        CHECK_EQ_INT(col.bytes.size(), 3u);
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n");
        stream.read_error = Status::Timeout;
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 0;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::Timeout);
        CHECK_EQ_INT(cl, 0);
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: abc\r\n\r\n");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 0;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) ==
              Status::ParseError);
        CHECK_EQ_INT(col.calls, 0);
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 1\r\n"
                    "Content-Length: 1\r\n\r\nx");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 0;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) !=
              Status::Ok);
        CHECK_EQ_INT(col.calls, 0);
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
                    "zz\r\n");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        Collector col;
        uint64_t cl = 0;
        CHECK(downloader.fetch(url.value(), bind<&Collector::on>(&col), cl) !=
              Status::Ok);
    }

    // Invalid arguments.
    {
        OtaTestStream stream;
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url = ota::parse_url("http://h/fw");
        uint64_t cl = 0;
        CHECK(downloader.fetch(url.value(), ota::ChunkSink{}, cl) ==
              Status::InvalidArg);
        CHECK_EQ_INT(stream.open_count, 0);

        ota::Url empty{};
        Collector col;
        CHECK(downloader.fetch(empty, bind<&Collector::on>(&col), cl) ==
              Status::InvalidArg);
        CHECK_EQ_INT(stream.open_count, 0);
        ota::Url no_port = url.value();
        no_port.port = 0;
        CHECK(downloader.fetch(no_port, bind<&Collector::on>(&col), cl) ==
              Status::InvalidArg);
        ota::Url no_target = url.value();
        no_target.target.clear();
        CHECK(downloader.fetch(no_target, bind<&Collector::on>(&col), cl) ==
              Status::InvalidArg);
        ota::Url no_host = url.value();
        no_host.host.clear();
        CHECK(downloader.fetch(no_host, bind<&Collector::on>(&col), cl) ==
              Status::InvalidArg);
        CHECK_EQ_INT(stream.open_count, 0);
    }

    // Keep-alive reuse for the same host and reopen after host change.
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\naaa");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url1 = ota::parse_url("http://h/fw1");
        const Result<ota::Url> url2 = ota::parse_url("http://h/fw2");
        CHECK(url1.ok() && url2.ok());
        Collector c1;
        Collector c2;
        uint64_t cl1 = 0;
        uint64_t cl2 = 0;
        CHECK(downloader.fetch(url1.value(), bind<&Collector::on>(&c1), cl1) ==
              Status::Ok);
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nbbb");
        CHECK(downloader.fetch(url2.value(), bind<&Collector::on>(&c2), cl2) ==
              Status::Ok);
        CHECK(bytes_string(c1.bytes) == "aaa");
        CHECK(bytes_string(c2.bytes) == "bbb");
        CHECK_EQ_INT(stream.open_count, 1);
        CHECK_EQ_INT(stream.close_count, 0);
        CHECK(stream.tx.find("GET /fw1 HTTP/1.1\r\n") != std::string::npos);
        CHECK(stream.tx.find("GET /fw2 HTTP/1.1\r\n") != std::string::npos);
    }
    {
        OtaTestStream stream;
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\na");
        ota::HttpDownloader downloader(stream);
        const Result<ota::Url> url1 = ota::parse_url("http://a/fw");
        const Result<ota::Url> url2 = ota::parse_url("http://b/fw");
        Collector c1;
        Collector c2;
        uint64_t cl1 = 0;
        uint64_t cl2 = 0;
        CHECK(downloader.fetch(url1.value(), bind<&Collector::on>(&c1), cl1) ==
              Status::Ok);
        stream.feed("HTTP/1.1 200 OK\r\nContent-Length: 1\r\n\r\nb");
        CHECK(downloader.fetch(url2.value(), bind<&Collector::on>(&c2), cl2) ==
              Status::Ok);
        CHECK_EQ_INT(stream.open_count, 2);
        CHECK(bytes_string(c1.bytes) == "a");
        CHECK(bytes_string(c2.bytes) == "b");
    }
}

// End-to-end: Updater + HttpDownloader + BlockDeviceTarget over a real
// hal::MemoryBlockDevice and scripted HTTP response.
void test_ota_end_to_end()
{
    const std::vector<uint8_t> payload = payload_of(9000u, 0x5Bu);
    const std::string body = bytes_string(payload);
    OtaTestStream stream;
    stream.max_read = 13;
    stream.feed("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
                std::to_string(payload.size()) + "\r\n\r\n" + body);

    hal::host::MemoryBlockDevice dev(16u * 4096u, 4096u, 4u, 2u);
    dev.fill(0xEEu);
    ota::BlockDeviceTarget target(dev, 4096u, 12u * 4096u);
    ota::HttpDownloader downloader(stream);
    ota::Updater updater(downloader, target);
    ProgressObs obs;
    g_progress = &obs;

    std::string json = make_manifest(payload);
    json.replace(json.find("http://example.com/fw.bin"),
                 std::string("http://example.com/fw.bin").size(),
                 "http://cdn.example.com/fw.bin?token=abc");
    CHECK(updater.install(json, fn<&record_progress>()) == ota::Outcome::Completed);
    CHECK(obs.items.front().step == 0);
    CHECK(obs.items.back().step == 101);
    CHECK_EQ_INT(dev.sync_calls(), 1);
    CHECK_EQ_INT(dev.erase_calls(), 3); // 9000 bytes spans 3 x 4096 blocks
    for (size_t i = 0; i < payload.size(); ++i) {
        CHECK(dev.data()[4096u + i] == payload[i]);
    }
    for (size_t i = 0; i < 4096u; ++i) {
        CHECK(dev.data()[i] == 0xEEu);
    }
    for (size_t i = 4096u + payload.size(); i < 4u * 4096u; ++i) {
        CHECK(dev.data()[i] == 0xFFu);
    }
    for (size_t i = 4u * 4096u; i < dev.data().size(); ++i) {
        CHECK(dev.data()[i] == 0xEEu);
    }
    g_progress = nullptr;

    // Checksum failure leaves the previously written image untouched in the
    // target contract (target is aborted; before image bytes stay).
    const std::vector<uint8_t> bad_payload = payload_of(100u, 0x10u);
    OtaTestStream stream2;
    stream2.feed("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: 100\r\n\r\n" +
                 bytes_string(bad_payload));
    ota::HttpDownloader downloader2(stream2);
    ota::BlockDeviceTarget target2(dev, 4096u, 12u * 4096u);
    ota::Updater updater2(downloader2, target2);
    std::string bad_json = make_manifest(bad_payload);
    bad_json.replace(bad_json.find(sha_hex(bad_payload)), 64u, std::string(64, '0'));
    CHECK(updater2.install(bad_json) == ota::Outcome::ChecksumFailed);
    CHECK_EQ_INT(dev.sync_calls(), 1);
    CHECK(!target2.active());
}

#endif // COGITOR_OTA_HAVE_HTTP

// ---- app::OtaService session bridge ----------------------------------------

uint32_t g_svc_now = 0;

uint32_t svc_now(void*) noexcept { return g_svc_now; }

Loop::Hooks svc_hooks()
{
    Loop::Hooks h{};
    h.now_ms = &svc_now;
    return h;
}

void svc_advance(Loop& loop)
{
    g_svc_now += 1u;
    (void)loop.step(g_svc_now);
}

struct SvcStorage final : hal::Storage {
    Result<size_t> get(std::string_view, std::span<uint8_t>) override
    {
        return Status::NotFound;
    }
    Status set(std::string_view, std::span<const uint8_t>) override { return Status::Ok; }
    Status erase(std::string_view) override { return Status::Ok; }
    Status commit() override { return Status::Ok; }
};

struct SvcTransport final : iot::Transport {
    const char* name() const noexcept override { return "svc-fake"; }

    bool connected_ = true;
    int poll_calls = 0;
    std::string queued_json;
    iot::Channel queued_ch = iot::Channel::OtaCancel;
    bool queued = false;

    struct Sent {
        iot::Channel ch = iot::Channel::OtaProgress;
        std::string json;
    };
    std::vector<Sent> sent;

    Status start() override { return Status::Ok; }
    void stop() noexcept override {}
    bool connected() const noexcept override { return connected_; }

    void poll(uint32_t) noexcept override
    {
        ++poll_calls;
        if (!queued) {
            return;
        }
        queued = false;
        if (on_message) {
            on_message(queued_ch, queued_json);
        }
    }

    Status send(iot::Channel ch, std::string_view json, iot::QoS, bool) override
    {
        if (!connected_) {
            return Status::Closed;
        }
        sent.push_back(Sent{ch, std::string(json)});
        return Status::Ok;
    }

    void queue(iot::Channel ch, std::string json)
    {
        queued_ch = ch;
        queued_json = std::move(json);
        queued = true;
    }

    void emit(iot::Channel ch, std::string_view json)
    {
        if (on_message) {
            on_message(ch, json);
        }
    }

    int count(iot::Channel ch) const
    {
        int n = 0;
        for (const Sent& s : sent) {
            if (s.ch == ch) {
                ++n;
            }
        }
        return n;
    }

    /// Index of the last message on `ch`, or -1.
    int last_index(iot::Channel ch) const
    {
        for (size_t i = sent.size(); i-- > 0;) {
            if (sent[i].ch == ch) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /// Progress messages with the given step and (optionally) a description
    /// substring. The trailing comma pins the number against longer steps.
    int steps(int step, std::string_view desc = {}) const
    {
        const std::string key = "\"step\":" + std::to_string(step) + ",";
        int n = 0;
        for (const Sent& s : sent) {
            if (s.ch != iot::Channel::OtaProgress || s.json.find(key) == std::string::npos) {
                continue;
            }
            if (!desc.empty() && s.json.find(desc) == std::string::npos) {
                continue;
            }
            ++n;
        }
        return n;
    }

    bool has_module(iot::Channel ch, std::string_view needle) const
    {
        for (const Sent& s : sent) {
            if (s.ch == ch && s.json.find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
};

int g_sentinel_calls = 0;

void sentinel_downlink(std::string_view)
{
    ++g_sentinel_calls;
}

struct SvcHook {
    SvcTransport* tr = nullptr;
    std::string payload;
    bool cancel = true;
    int before_chunk = 0;
    int fired = 0;
};

SvcHook* g_svc_hook = nullptr;

class SvcDownloader final : public ota::Downloader {
public:
    std::vector<std::vector<uint8_t>> chunks;
    uint64_t content_length = 0;
    int calls = 0;

    Status fetch(const ota::Url&, ota::ChunkSink sink, uint64_t& cl_out) override
    {
        ++calls;
        cl_out = content_length;
        for (size_t i = 0; i < chunks.size(); ++i) {
            if (g_svc_hook != nullptr && g_svc_hook->before_chunk == static_cast<int>(i)) {
                ++g_svc_hook->fired;
                g_svc_hook->tr->queue(
                    g_svc_hook->cancel ? iot::Channel::OtaCancel : iot::Channel::OtaUpdate,
                    g_svc_hook->payload);
            }
            const std::span<const uint8_t> data(chunks[i].data(), chunks[i].size());
            if (sink(data) != Status::Ok) {
                return Status::Closed;
            }
        }
        return Status::Ok;
    }
};

std::string svc_manifest(const std::vector<uint8_t>& payload, const std::string& module = "main",
                         const std::string& version = "2.2.0", const std::string& extra = {})
{
    std::string out = "{\"version\":\"" + version + "\",\"module\":\"" + module +
                      "\",\"size\":" + std::to_string(payload.size()) +
                      ",\"url\":\"http://example.com/fw.bin\",\"sha256\":\"" +
                      sha_hex(payload) + "\"";
    if (!extra.empty()) {
        out += "," + extra;
    }
    out += "}";
    return out;
}

struct InstallObs {
    const SvcTransport* tr = nullptr;
    int calls = 0;
    size_t sent_at = 0;
};

void on_installed_cb(void* ctx) noexcept
{
    InstallObs* obs = static_cast<InstallObs*>(ctx);
    obs->sent_at = obs->tr->sent.size();
    ++obs->calls;
}

void dummy_post() noexcept {}

void test_ota_service_ownership()
{
    g_svc_now = 0;
    g_svc_hook = nullptr;
    Loop loop(svc_hooks());
    SvcTransport tr;
    SvcStorage st;
    iot::DeviceConfig cfg{};
    cfg.host = "broker.test";
    cfg.port = 8883;
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "tok";
    iot::Session session(tr, cfg, st);
    CHECK(session.start() == Status::Ok);

    FakeDownloader downloader;
    FakeTarget target;
    app::OtaService svc(session, loop, downloader, target);

    // Without the service, the previous owner keeps the downlinks.
    g_sentinel_calls = 0;
    session.on_ota_update = &sentinel_downlink;
    session.on_ota_cancel = &sentinel_downlink;
    tr.emit(iot::Channel::OtaUpdate, "{\"version\":\"2.2.0\"}");
    tr.emit(iot::Channel::OtaCancel, "{\"module\":\"main\"}");
    CHECK_EQ_INT(g_sentinel_calls, 2);
    CHECK_EQ_INT(tr.count(iot::Channel::OtaProgress), 0);
    CHECK(svc.start());

    // A payload the parser rejects is answered with a failure step, not a queue.
    tr.emit(iot::Channel::OtaUpdate, "not json");
    CHECK_EQ_INT(g_sentinel_calls, 2);
    CHECK_EQ_INT(tr.steps(-1), 1);
    CHECK(tr.has_module(iot::Channel::OtaProgress, "\"module\":\"main\""));
    CHECK(!svc.pending());
    CHECK_EQ_INT(downloader.calls, 0);

    svc.stop();
    CHECK(!svc.healthy());
    tr.emit(iot::Channel::OtaUpdate, "still broken");
    CHECK_EQ_INT(g_sentinel_calls, 3);
    CHECK_EQ_INT(tr.steps(-1), 1);
    session.stop();
}

void test_ota_service_install_and_report()
{
    g_svc_now = 0;
    g_svc_hook = nullptr;
    Loop loop(svc_hooks());
    SvcTransport tr;
    SvcStorage st;
    iot::DeviceConfig cfg{};
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "tok";
    iot::Session session(tr, cfg, st);
    CHECK(session.start() == Status::Ok);

    const std::vector<uint8_t> payload = payload_of(100u, 0x3du);
    SvcDownloader downloader;
    downloader.chunks = split_chunks(payload, 50u);
    downloader.content_length = payload.size();
    FakeTarget target;
    InstallObs obs;
    obs.tr = &tr;
    app::OtaServiceOptions opts{};
    opts.current_version = "1.0.0";
    opts.on_installed = &on_installed_cb;
    opts.on_installed_ctx = &obs;
    app::OtaService svc(session, loop, downloader, target, opts);
    CHECK(svc.start());

    tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload, "modem"));
    // Deferred: nothing is flashed until the loop drains the post.
    CHECK(svc.pending());
    CHECK_EQ_INT(downloader.calls, 0);
    CHECK_EQ_INT(tr.count(iot::Channel::OtaProgress), 0);

    svc_advance(loop);
    CHECK(!svc.pending());
    CHECK(!svc.installing());
    CHECK_EQ_INT(downloader.calls, 1);
    CHECK_EQ_INT(target.finish_calls, 1);
    CHECK(target.bytes == payload);
    CHECK_EQ_INT(tr.steps(0), 1);
    CHECK_EQ_INT(tr.steps(101), 1);
    CHECK_EQ_INT(obs.calls, 1);
    // The reported version is the last uplink: the reboot hook must not cut it off.
    CHECK_EQ_INT(obs.sent_at, tr.sent.size());
    const int ver = tr.last_index(iot::Channel::OtaVersion);
    CHECK_EQ_INT(ver, static_cast<int>(tr.sent.size()) - 1);
    CHECK(tr.sent[ver].json == "{\"version\":\"2.2.0\",\"module\":\"modem\"}");
    CHECK(tr.has_module(iot::Channel::OtaProgress, "\"module\":\"modem\""));

    svc_advance(loop);
    CHECK_EQ_INT(downloader.calls, 1);
    session.stop();
}

void test_ota_service_version_skip_and_force()
{
    g_svc_now = 0;
    g_svc_hook = nullptr;
    Loop loop(svc_hooks());
    SvcTransport tr;
    SvcStorage st;
    iot::DeviceConfig cfg{};
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "tok";
    iot::Session session(tr, cfg, st);
    CHECK(session.start() == Status::Ok);

    const std::vector<uint8_t> payload = payload_of(64u, 0x11u);
    SvcDownloader downloader;
    downloader.chunks = split_chunks(payload, 32u);
    downloader.content_length = payload.size();
    FakeTarget target;
    app::OtaServiceOptions opts{};
    opts.current_version = "2.2.0";
    app::OtaService svc(session, loop, downloader, target, opts);
    CHECK(svc.start());

    // Already running this version: close the job without touching the target.
    tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload));
    svc_advance(loop);
    CHECK_EQ_INT(downloader.calls, 0);
    CHECK_EQ_INT(target.begin_calls, 0);
    CHECK_EQ_INT(tr.steps(101, "version already installed"), 1);
    CHECK_EQ_INT(tr.steps(0), 0);
    CHECK(tr.has_module(iot::Channel::OtaVersion, "\"version\":\"2.2.0\""));

    // A forced job installs even when the version matches.
    tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload, "main", "2.2.0", "\"force\":true"));
    svc_advance(loop);
    CHECK_EQ_INT(downloader.calls, 1);
    CHECK_EQ_INT(tr.steps(0), 1);
    CHECK_EQ_INT(tr.steps(101, "version already installed"), 1);
    CHECK_EQ_INT(tr.steps(101, "OTA complete"), 1);
    CHECK_EQ_INT(tr.count(iot::Channel::OtaVersion), 2);
    session.stop();
}

void test_ota_service_cancel()
{
    g_svc_now = 0;
    Loop loop(svc_hooks());
    SvcTransport tr;
    SvcStorage st;
    iot::DeviceConfig cfg{};
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "tok";
    iot::Session session(tr, cfg, st);
    CHECK(session.start() == Status::Ok);

    const std::vector<uint8_t> payload = payload_of(100u, 0x5eu);
    {
        // Cancelled while still queued: the image is never fetched.
        SvcDownloader downloader;
        downloader.chunks = split_chunks(payload, 50u);
        FakeTarget target;
        app::OtaService svc(session, loop, downloader, target);
        CHECK(svc.start());
        tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload));
        tr.emit(iot::Channel::OtaCancel, "{\"module\":\"main\",\"reason\":\"rolled back\"}");
        svc_advance(loop);
        CHECK(!svc.pending());
        CHECK_EQ_INT(downloader.calls, 0);
        CHECK_EQ_INT(tr.steps(-4, "cancelled before install"), 1);
        CHECK_EQ_INT(tr.count(iot::Channel::OtaVersion), 0);
        svc.stop();
    }
    {
        // Cancelled mid-download: the session is pumped from the cancel check,
        // which is the only way `o/can` can arrive while the loop is busy.
        g_svc_hook = nullptr;
        tr.sent.clear();
        SvcDownloader downloader;
        downloader.chunks = split_chunks(payload, 50u);
        downloader.content_length = payload.size();
        FakeTarget target;
        app::OtaService svc(session, loop, downloader, target);
        CHECK(svc.start());
        SvcHook hook;
        hook.tr = &tr;
        hook.cancel = true;
        hook.payload = "{\"module\":\"main\",\"reason\":\"user\"}";
        hook.before_chunk = 1;
        g_svc_hook = &hook;
        const int polls_before = tr.poll_calls;
        tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload));
        svc_advance(loop);
        g_svc_hook = nullptr;
        CHECK_EQ_INT(hook.fired, 1);
        CHECK(tr.poll_calls > polls_before);
        CHECK_EQ_INT(downloader.calls, 1);
        CHECK_EQ_INT(target.abort_calls, 1);
        CHECK_EQ_INT(target.finish_calls, 0);
        CHECK_EQ_INT(tr.steps(-4, "cancelled"), 1);
        CHECK_EQ_INT(tr.steps(101), 0);
        CHECK_EQ_INT(tr.count(iot::Channel::OtaVersion), 0);
        svc.stop();
    }
    {
        // A cancel for another module leaves the running job alone.
        g_svc_hook = nullptr;
        tr.sent.clear();
        SvcDownloader downloader;
        downloader.chunks = split_chunks(payload, 50u);
        downloader.content_length = payload.size();
        FakeTarget target;
        app::OtaService svc(session, loop, downloader, target);
        CHECK(svc.start());
        SvcHook hook;
        hook.tr = &tr;
        hook.cancel = true;
        hook.payload = "{\"module\":\"modem\",\"reason\":\"user\"}";
        hook.before_chunk = 1;
        g_svc_hook = &hook;
        tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload));
        svc_advance(loop);
        g_svc_hook = nullptr;
        CHECK_EQ_INT(hook.fired, 1);
        CHECK_EQ_INT(tr.steps(-4), 0);
        CHECK_EQ_INT(tr.steps(101), 1);
        CHECK_EQ_INT(target.abort_calls, 0);
        CHECK_EQ_INT(tr.count(iot::Channel::OtaVersion), 1);
        svc.stop();
    }
    session.stop();
}

void test_ota_service_busy_and_queue_full()
{
    g_svc_now = 0;
    Loop loop(svc_hooks());
    SvcTransport tr;
    SvcStorage st;
    iot::DeviceConfig cfg{};
    cfg.product_id = "prod";
    cfg.device_id = "dev";
    cfg.access_token = "tok";
    iot::Session session(tr, cfg, st);
    CHECK(session.start() == Status::Ok);

    const std::vector<uint8_t> payload = payload_of(100u, 0x27u);
    {
        // A different version pushed mid-download is refused: the engine borrows
        // the module name from the manifest it is installing, so the running job
        // keeps its slot and finishes.
        g_svc_hook = nullptr;
        SvcDownloader downloader;
        downloader.chunks = split_chunks(payload, 50u);
        downloader.content_length = payload.size();
        FakeTarget target;
        app::OtaService svc(session, loop, downloader, target);
        CHECK(svc.start());
        SvcHook hook;
        hook.tr = &tr;
        hook.cancel = false;
        hook.payload = svc_manifest(payload, "main", "9.9.9");
        hook.before_chunk = 1;
        g_svc_hook = &hook;
        tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload));
        svc_advance(loop);
        g_svc_hook = nullptr;
        CHECK_EQ_INT(hook.fired, 1);
        CHECK_EQ_INT(downloader.calls, 1);
        CHECK_EQ_INT(tr.steps(-1, "ota busy"), 1);
        CHECK_EQ_INT(tr.steps(101), 1);
        CHECK(tr.has_module(iot::Channel::OtaVersion, "\"version\":\"2.2.0\""));
        CHECK_EQ_INT(tr.count(iot::Channel::OtaVersion), 1);
        svc.stop();
    }
    {
        // A re-push of the job being installed is silently ignored.
        g_svc_hook = nullptr;
        tr.sent.clear();
        SvcDownloader downloader;
        downloader.chunks = split_chunks(payload, 50u);
        downloader.content_length = payload.size();
        FakeTarget target;
        app::OtaService svc(session, loop, downloader, target);
        CHECK(svc.start());
        SvcHook hook;
        hook.tr = &tr;
        hook.cancel = false;
        hook.payload = svc_manifest(payload);
        hook.before_chunk = 1;
        g_svc_hook = &hook;
        tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload));
        svc_advance(loop);
        g_svc_hook = nullptr;
        CHECK_EQ_INT(hook.fired, 1);
        CHECK_EQ_INT(tr.steps(-1), 0);
        CHECK_EQ_INT(tr.steps(101), 1);
        svc.stop();
    }
    {
        // A full post queue is reported instead of dropping the job silently.
        g_svc_hook = nullptr;
        tr.sent.clear();
        SvcDownloader downloader;
        downloader.chunks = split_chunks(payload, 50u);
        FakeTarget target;
        app::OtaService svc(session, loop, downloader, target);
        CHECK(svc.start());
        int accepted = 0;
        for (int i = 0; i < Loop::kMaxPosts; ++i) {
            accepted += loop.post(&dummy_post) ? 1 : 0;
        }
        CHECK_EQ_INT(accepted, Loop::kMaxPosts);
        tr.emit(iot::Channel::OtaUpdate, svc_manifest(payload));
        CHECK(!svc.pending());
        CHECK_EQ_INT(tr.steps(-1, "loop post queue is full"), 1);
        svc_advance(loop);
        CHECK_EQ_INT(downloader.calls, 0);
        svc.stop();
    }
    session.stop();
}

} // namespace

void ota()
{
    test_manifest_parsing();
    test_url_parsing();
    test_sha_helpers();
    test_block_target();
    test_updater_success();
    test_updater_download_failures();
    test_updater_download_reasons();
    test_updater_manifest_errors();
    test_updater_checksum_and_flash_failures();
    test_updater_cancel_and_reuse();
    test_updater_reentrancy();
    test_ota_service_ownership();
    test_ota_service_install_and_report();
    test_ota_service_version_skip_and_force();
    test_ota_service_cancel();
    test_ota_service_busy_and_queue_full();
#ifdef COGITOR_OTA_HAVE_HTTP
    test_http_downloader();
    test_ota_end_to_end();
#endif
}

} // namespace tests
