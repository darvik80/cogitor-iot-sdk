#include "cogitor/hal/mbedtls_tls.hpp"

#include <cstring>
#include <new>

#include "cogitor/hal/system.hpp"

#include <mbedtls/build_info.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <mbedtls/x509_crt.h>

#if !defined(MBEDTLS_SSL_CLI_C) || !defined(MBEDTLS_SSL_PROTO_TLS1_2)
#error "cogitor TLS requires an mbedTLS client with TLS 1.2 support"
#endif
#if !defined(MBEDTLS_X509_CRT_PARSE_C)
#error "cogitor TLS requires MBEDTLS_X509_CRT_PARSE_C for the pinned CA"
#endif

namespace cogitor::hal::mbedtls {

namespace {

constexpr std::size_t kRxBuf = 2048;
constexpr std::size_t kHandshakeFallbackMs = 5000;
constexpr std::size_t kIoSliceMs = 100;

struct Impl {
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt ca;
    bool ca_ready = false;
    bool ssl_setup = false;
    bool conf_ready = false;
    bool drbg_ready = false;
    bool entropy_ready = false;

    cogitor::hal::Stream* tcp = nullptr;
    uint32_t io_timeout_ms = 0;

    char ca_pem[TlsStream::kMaxCaBytes] = {};
    char sni[TlsStream::kMaxSniBytes] = {};

    uint8_t rx_buf[kRxBuf] = {};
    std::size_t rx_pos = 0;
    std::size_t rx_len = 0;
};

static_assert(sizeof(Impl) <= TlsStream::kStorageSize);
static_assert(alignof(Impl) <= alignof(unsigned char) * 16);
static_assert(sizeof(Impl::conf) + sizeof(Impl::ssl) + sizeof(Impl::entropy) +
                  sizeof(Impl::ctr_drbg) + sizeof(Impl::ca) <
              TlsStream::kStorageSize);

int bio_send(void* ctx, const unsigned char* buf, std::size_t len)
{
    auto* s = static_cast<Impl*>(ctx);
    if (s->tcp == nullptr || buf == nullptr || len == 0u) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return s->tcp->write(std::span<const uint8_t>(buf, len))
               ? static_cast<int>(len)
               : MBEDTLS_ERR_SSL_CONN_EOF;
}

// mbedTLS asks for record-sized chunks; the inner stream may return fewer bytes,
// so leftovers stay in rx_buf and the next call drains them before reading again.
int bio_recv(void* ctx, unsigned char* buf, std::size_t len)
{
    auto* s = static_cast<Impl*>(ctx);
    if (s->tcp == nullptr || buf == nullptr || len == 0u) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    if (s->rx_pos < s->rx_len) {
        const std::size_t avail = s->rx_len - s->rx_pos;
        const std::size_t take = avail < len ? avail : len;
        std::memcpy(buf, s->rx_buf + s->rx_pos, take);
        s->rx_pos += take;
        if (s->rx_pos == s->rx_len) {
            s->rx_pos = 0;
            s->rx_len = 0;
        }
        return static_cast<int>(take);
    }

    const Result<std::size_t> r =
        s->tcp->read(std::span<uint8_t>(s->rx_buf, sizeof(s->rx_buf)), s->io_timeout_ms);
    if (!r) {
        return r.status() == Status::Closed ? MBEDTLS_ERR_SSL_CONN_EOF
                                           : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    if (r.value() == 0u) {
        return MBEDTLS_ERR_SSL_WANT_READ;
    }
    s->rx_len = r.value();
    s->rx_pos = 0;
    const std::size_t take = s->rx_len < len ? s->rx_len : len;
    std::memcpy(buf, s->rx_buf, take);
    s->rx_pos = take;
    if (s->rx_pos == s->rx_len) {
        s->rx_pos = 0;
        s->rx_len = 0;
    }
    return static_cast<int>(take);
}

void cleanup(Impl* s) noexcept
{
    if (s->ssl_setup) {
        (void)mbedtls_ssl_close_notify(&s->ssl);
        mbedtls_ssl_free(&s->ssl);
        s->ssl_setup = false;
    }
    if (s->conf_ready) {
        mbedtls_ssl_config_free(&s->conf);
        s->conf_ready = false;
    }
    if (s->drbg_ready) {
        mbedtls_ctr_drbg_free(&s->ctr_drbg);
        s->drbg_ready = false;
    }
    if (s->entropy_ready) {
        mbedtls_entropy_free(&s->entropy);
        s->entropy_ready = false;
    }
    if (s->ca_ready) {
        mbedtls_x509_crt_free(&s->ca);
        s->ca_ready = false;
    }
    s->rx_pos = 0;
    s->rx_len = 0;
    s->io_timeout_ms = 0;
    if (s->tcp != nullptr) {
        s->tcp->close();
    }
}

// The two causes an operator can act on are separated: an untrusted chain means the
// pinned CA or the server name is wrong, everything else is a handshake abort.
OpenFailure classify(int rc) noexcept
{
    if (rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
        return OpenFailure::TlsUntrusted;
    }
    return OpenFailure::TlsAlert;
}

Status map_error(int rc) noexcept
{
    if (rc == MBEDTLS_ERR_SSL_FEATURE_UNAVAILABLE) {
        return Status::Unsupported;
    }
    if (rc == MBEDTLS_ERR_SSL_ALLOC_FAILED) {
        return Status::NoMem;
    }
    return Status::IoError;
}

const int* ciphersuites() noexcept
{
    static const int suites[] = {
#if defined(MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256)
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
#endif
#if defined(MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384)
        MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
#endif
#if defined(MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256)
        MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
#endif
        0,
    };
    return suites;
}

void copy_cstr(char* dst, std::size_t cap, std::string_view src) noexcept
{
    const std::size_t n = src.size() < cap - 1 ? src.size() : cap - 1;
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

} // namespace

TlsStream::TlsStream(cogitor::hal::Stream& tcp) noexcept : tcp_(&tcp)
{
    new (storage_) Impl{};
    static_cast<Impl*>(static_cast<void*>(storage_))->tcp = nullptr;
}

TlsStream::~TlsStream()
{
    close();
    static_cast<Impl*>(static_cast<void*>(storage_))->~Impl();
}

Status TlsStream::configure(const cogitor::hal::TlsConfig& cfg) noexcept
{
    if (open_) {
        return Status::Busy;
    }
    if (cfg.auth != cogitor::hal::TlsConfig::Auth::Ca ||
        cfg.trust != cogitor::hal::TlsConfig::Trust::Pinned) {
        return Status::Unsupported;
    }
    if (cfg.ca_pem.empty() || cfg.ca_pem.size() >= kMaxCaBytes ||
        cfg.sni.size() >= kMaxSniBytes) {
        return Status::InvalidArg;
    }
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    copy_cstr(s->ca_pem, sizeof(s->ca_pem), cfg.ca_pem);
    if (!cfg.sni.empty()) {
        copy_cstr(s->sni, sizeof(s->sni), cfg.sni);
    }
    configured_ = true;
    return Status::Ok;
}

Status TlsStream::open(std::string_view host, uint16_t port, uint32_t timeout_ms)
{
    close();
    failure_ = OpenFailure::Unknown;
    if (!configured_ || host.empty() || tcp_ == nullptr) {
        return Status::InvalidArg;
    }

    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    std::memset(&s->conf, 0, sizeof(s->conf));
    std::memset(&s->ssl, 0, sizeof(s->ssl));
    std::memset(&s->entropy, 0, sizeof(s->entropy));
    std::memset(&s->ctr_drbg, 0, sizeof(s->ctr_drbg));
    std::memset(&s->ca, 0, sizeof(s->ca));
    s->ca_ready = false;
    s->ssl_setup = false;
    s->conf_ready = false;
    s->drbg_ready = false;
    s->entropy_ready = false;
    s->rx_pos = 0;
    s->rx_len = 0;
    s->io_timeout_ms = 0;
    s->tcp = tcp_;

    const Status opened = tcp_->open(host, port, timeout_ms);
    if (opened != Status::Ok) {
        s->tcp = nullptr;
        failure_ = tcp_->open_failure();
        return opened;
    }

    mbedtls_ssl_config_init(&s->conf);
    s->conf_ready = true;
    mbedtls_ssl_init(&s->ssl);
    s->ssl_setup = true;
    mbedtls_entropy_init(&s->entropy);
    s->entropy_ready = true;
    mbedtls_ctr_drbg_init(&s->ctr_drbg);
    s->drbg_ready = true;
    mbedtls_x509_crt_init(&s->ca);
    s->ca_ready = true;

    int rc = mbedtls_x509_crt_parse(&s->ca,
                                    reinterpret_cast<const unsigned char*>(s->ca_pem),
                                    sizeof(s->ca_pem));
    if (rc != 0) {
        cleanup(s);
        return map_error(rc);
    }

    rc = mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM,
                                     MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        cleanup(s);
        return map_error(rc);
    }
    mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&s->conf, &s->ca, nullptr);
    mbedtls_ssl_conf_ciphersuites(&s->conf, ciphersuites());
    mbedtls_ssl_conf_min_tls_version(&s->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&s->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    bool suite_ready = false;
    for (const int* suite = ciphersuites(); *suite != 0; ++suite) {
        if (mbedtls_ssl_ciphersuite_from_id(*suite) != nullptr) {
            suite_ready = true;
            break;
        }
    }
    if (!suite_ready) {
        cleanup(s);
        return Status::Unsupported;
    }
    mbedtls_ssl_conf_rng(&s->conf, mbedtls_ctr_drbg_random, &s->ctr_drbg);

    const int seed_rc =
        mbedtls_ctr_drbg_seed(&s->ctr_drbg, mbedtls_entropy_func, &s->entropy,
                              reinterpret_cast<const unsigned char*>("cogitor-tls"),
                              sizeof("cogitor-tls") - 1u);
    if (seed_rc != 0) {
        cleanup(s);
        return map_error(seed_rc);
    }
    rc = mbedtls_ssl_setup(&s->ssl, &s->conf);
    if (rc != 0) {
        cleanup(s);
        return map_error(rc);
    }
    const char* peer_name = s->sni[0] != '\0' ? s->sni : nullptr;
    char host_name[kMaxSniBytes] = {};
    if (peer_name == nullptr) {
        copy_cstr(host_name, sizeof(host_name), host);
        peer_name = host_name;
    }
    rc = mbedtls_ssl_set_hostname(&s->ssl, peer_name);
    if (rc != 0) {
        cleanup(s);
        return map_error(rc);
    }
    mbedtls_ssl_set_bio(&s->ssl, s, bio_send, bio_recv, nullptr);

    const uint32_t start = cogitor::hal::now_ms();
    const uint32_t total = timeout_ms == 0u ? kHandshakeFallbackMs : timeout_ms;
    for (;;) {
        const uint32_t elapsed = cogitor::hal::now_ms() - start;
        if (elapsed >= total) {
            cleanup(s);
            failure_ = OpenFailure::Timeout;
            return Status::Timeout;
        }
        const uint32_t left = total - elapsed;
        s->io_timeout_ms = left < kIoSliceMs ? left : kIoSliceMs;
        rc = mbedtls_ssl_handshake(&s->ssl);
        if (rc == 0) {
            break;
        }
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            cleanup(s);
            failure_ = classify(rc);
            return map_error(rc);
        }
    }
    s->io_timeout_ms = 0;

    open_ = true;
    return Status::Ok;
}

void TlsStream::close() noexcept
{
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    if (s != nullptr) {
        cleanup(s);
    }
    open_ = false;
}

bool TlsStream::is_open() const noexcept
{
    return open_ && tcp_ != nullptr && tcp_->is_open();
}

Result<std::size_t> TlsStream::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (!is_open()) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return std::size_t{0};
    }
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    s->io_timeout_ms = timeout_ms;
    const int rc = mbedtls_ssl_read(&s->ssl, dst.data(), dst.size());
    if (rc > 0) {
        return static_cast<std::size_t>(rc);
    }
    if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
        return std::size_t{0};
    }
    close();
    return rc == MBEDTLS_ERR_SSL_CONN_EOF ? Status::Closed : Status::IoError;
}

bool TlsStream::write(std::span<const uint8_t> head, std::span<const uint8_t> tail)
{
    if (!is_open()) {
        return false;
    }
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    auto send_all = [&](std::span<const uint8_t> part) -> bool {
        std::size_t sent = 0;
        while (sent < part.size()) {
            const int rc = mbedtls_ssl_write(&s->ssl, part.data() + sent, part.size() - sent);
            if (rc == MBEDTLS_ERR_SSL_WANT_WRITE || rc == MBEDTLS_ERR_SSL_WANT_READ) {
                continue;
            }
            if (rc <= 0) {
                return false;
            }
            sent += static_cast<std::size_t>(rc);
        }
        return true;
    };
    if (send_all(head) && send_all(tail)) {
        return true;
    }
    close();
    return false;
}

} // namespace cogitor::hal::mbedtls
