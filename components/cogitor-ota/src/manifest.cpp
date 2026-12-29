#include "cogitor/ota/manifest.hpp"

#include "cogitor/core/json.hpp"

namespace cogitor::ota {

namespace {

bool is_ws(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view trim_ws(std::string_view s) noexcept
{
    size_t a = 0;
    while (a < s.size() && is_ws(s[a])) {
        ++a;
    }
    size_t b = s.size();
    while (b > a && is_ws(s[b - 1])) {
        --b;
    }
    return s.substr(a, b - a);
}

bool ascii_ieq(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') {
            ca = static_cast<char>(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = static_cast<char>(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

bool is_alpha(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool is_digit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

bool is_hex(char c) noexcept
{
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hex_nibble(char c) noexcept
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool is_host_char(char c) noexcept
{
    return is_alpha(c) || is_digit(c) || c == '-' || c == '.' || c == '_';
}

bool is_ipv6_char(char c) noexcept
{
    return is_hex(c) || c == ':' || c == '.';
}

// Decodes a JSON string token without heap. Unsupported escapes and control
// characters are ParseError; values longer than the destination are Full.
template <size_t N>
Status decode_string(std::string_view raw, FixedString<N>& out) noexcept
{
    raw = trim_ws(raw);
    if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"') {
        return Status::ParseError;
    }
    char scratch[N];
    size_t n = 0;
    for (size_t i = 1; i + 1 < raw.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == '\\') {
            ++i;
            if (i + 1 >= raw.size()) {
                return Status::ParseError;
            }
            const char esc = raw[i];
            switch (esc) {
            case '"':  c = '"';  break;
            case '\\': c = '\\'; break;
            case '/':  c = '/';  break;
            case 'b':  c = '\b'; break;
            case 'f':  c = '\f'; break;
            case 'n':  c = '\n'; break;
            case 'r':  c = '\r'; break;
            case 't':  c = '\t'; break;
            default:   return Status::ParseError;
            }
        }
        if (c < 0x20u || c == 0x7Fu) {
            return Status::ParseError;
        }
        if (n >= N) {
            return Status::Full;
        }
        scratch[n++] = static_cast<char>(c);
    }
    out.assign(std::string_view(scratch, n));
    return Status::Ok;
}

} // namespace

bool is_valid_sha256_hex(std::string_view hex) noexcept
{
    if (hex.size() != COGITOR_OTA_SHA256_MAX) {
        return false;
    }
    for (char c : hex) {
        if (hex_nibble(c) < 0) {
            return false;
        }
    }
    return true;
}

bool sha256_matches(const core::Sha256Digest& digest, std::string_view hex) noexcept
{
    if (!is_valid_sha256_hex(hex)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(digest.bytes); ++i) {
        const int hi = hex_nibble(hex[i * 2]);
        const int lo = hex_nibble(hex[i * 2 + 1]);
        if (digest.bytes[i] != static_cast<uint8_t>((hi << 4) | lo)) {
            return false;
        }
    }
    return true;
}

Result<Url> parse_url(std::string_view text) noexcept
{
    if (text.empty()) {
        return Status::ParseError;
    }
    if (text.size() > COGITOR_OTA_URL_MAX) {
        return Status::Full;
    }
    for (char raw : text) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c <= 0x20u || c >= 0x7Fu || c == '#' || c == '\\') {
            return Status::ParseError;
        }
    }

    const size_t scheme_end = text.find("://");
    if (scheme_end == std::string_view::npos || scheme_end == 0u) {
        return Status::ParseError;
    }
    const std::string_view scheme = text.substr(0, scheme_end);
    bool https = false;
    if (ascii_ieq(scheme, "http")) {
        https = false;
    } else if (ascii_ieq(scheme, "https")) {
        https = true;
    } else {
        return Status::Unsupported;
    }

    const size_t authority_start = scheme_end + 3u;
    size_t authority_end = text.find_first_of("/?", authority_start);
    if (authority_end == std::string_view::npos) {
        authority_end = text.size();
    }
    const std::string_view authority =
        text.substr(authority_start, authority_end - authority_start);
    if (authority.empty() || authority.find('@') != std::string_view::npos) {
        return Status::ParseError;
    }

    Url url;
    url.https = https;
    std::string_view host;
    std::string_view port_text;
    bool has_port = false;

    if (authority.front() == '[') {
        const size_t close = authority.find(']');
        if (close == std::string_view::npos || close <= 1u) {
            return Status::ParseError;
        }
        host = authority.substr(1, close - 1u);
        bool has_colon = false;
        for (char c : host) {
            if (!is_ipv6_char(c)) {
                return Status::ParseError;
            }
            has_colon = has_colon || c == ':';
        }
        if (!has_colon) {
            return Status::ParseError;
        }
        url.ipv6 = true;
        if (close + 1u < authority.size()) {
            if (authority[close + 1u] != ':') {
                return Status::ParseError;
            }
            port_text = authority.substr(close + 2u);
            has_port = true;
            if (port_text.empty()) {
                return Status::ParseError;
            }
        }
    } else {
        if (authority.find('[') != std::string_view::npos ||
            authority.find(']') != std::string_view::npos) {
            return Status::ParseError;
        }
        const size_t colon = authority.find(':');
        if (colon != std::string_view::npos) {
            if (authority.find(':', colon + 1u) != std::string_view::npos) {
                return Status::ParseError;
            }
            host = authority.substr(0, colon);
            port_text = authority.substr(colon + 1u);
            has_port = true;
            if (port_text.empty()) {
                return Status::ParseError;
            }
        } else {
            host = authority;
        }
        if (host.empty()) {
            return Status::ParseError;
        }
        for (char c : host) {
            if (!is_host_char(c)) {
                return Status::ParseError;
            }
        }
    }

    if (host.size() > COGITOR_HTTP_HOST_MAX || !url.host.assign(host)) {
        return Status::Full;
    }
    uint16_t port = url.default_port();
    if (has_port) {
        if (port_text.size() > 5u) {
            return Status::ParseError;
        }
        uint32_t value = 0;
        for (char c : port_text) {
            if (!is_digit(c)) {
                return Status::ParseError;
            }
            value = value * 10u + static_cast<uint32_t>(c - '0');
        }
        if (value == 0u || value > 65535u) {
            return Status::ParseError;
        }
        port = static_cast<uint16_t>(value);
    }
    url.port = port;

    const std::string_view rest = text.substr(authority_end);
    if (rest.empty()) {
        if (!url.target.assign("/")) {
            return Status::Full;
        }
    } else if (rest.front() == '?') {
        if (!url.target.assign("/") || !url.target.append(rest)) {
            return Status::Full;
        }
    } else if (!url.target.assign(rest)) {
        return Status::Full;
    }
    return url;
}

Result<Manifest> parse_manifest(std::string_view json) noexcept
{
    const std::string_view trimmed = trim_ws(json);
    if (trimmed.size() < 2u || trimmed.front() != '{' || trimmed.back() != '}') {
        return Status::ParseError;
    }
    JsonReader rd(json);
    Manifest manifest;
    std::string_view raw;

    if (!rd.find("version", raw)) {
        return Status::ParseError;
    }
    Status st = decode_string(raw, manifest.version);
    if (st != Status::Ok) {
        return st;
    }
    if (manifest.version.empty()) {
        return Status::ParseError;
    }

    if (rd.find("module", raw)) {
        st = decode_string(raw, manifest.module);
        if (st != Status::Ok) {
            return st;
        }
        if (manifest.module.empty()) {
            (void)manifest.module.assign("main");
        }
    } else {
        (void)manifest.module.assign("main");
    }

    if (rd.find("stream", raw)) {
        FixedString<COGITOR_OTA_MODULE_MAX> stream;
        st = decode_string(raw, stream);
        if (st == Status::Full || st == Status::Ok) {
            if (st == Status::Full || !stream.empty()) {
                return Status::Unsupported;
            }
        } else {
            return st;
        }
    }

    if (!rd.find("url", raw)) {
        return Status::ParseError;
    }
    st = decode_string(raw, manifest.url);
    if (st != Status::Ok) {
        return st;
    }
    if (manifest.url.empty()) {
        return Status::ParseError;
    }
    const Result<Url> url = parse_url(manifest.url.view());
    if (!url) {
        return url.status();
    }

    if (!rd.find("sha256", raw)) {
        return Status::ParseError;
    }
    st = decode_string(raw, manifest.sha256);
    if (st == Status::Full) {
        return Status::ParseError;
    }
    if (st != Status::Ok) {
        return st;
    }
    if (!is_valid_sha256_hex(manifest.sha256.view())) {
        return Status::ParseError;
    }

    if (rd.find("size", raw)) {
        int64_t value = 0;
        if (!JsonReader::as_i64(raw, value) || value < 0) {
            return Status::ParseError;
        }
        manifest.size = static_cast<uint64_t>(value);
    }

    if (rd.find("force", raw)) {
        bool value = false;
        if (!JsonReader::as_bool(raw, value)) {
            return Status::ParseError;
        }
        manifest.force = value;
    }
    return manifest;
}

} // namespace cogitor::ota
