#include "cogitor/hal/mbedtls_dtls.hpp"

#include <cstring>
#include <new>

#include "cogitor/hal/system.hpp"

#include <mbedtls/build_info.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>

#if !defined(MBEDTLS_SSL_CLI_C) || !defined(MBEDTLS_SSL_PROTO_DTLS) || \
    !defined(MBEDTLS_SSL_HANDSHAKE_WITH_PSK_ENABLED)
#error "cogitor DTLS requires mbedTLS client, DTLS and PSK support"
#endif

#if MBEDTLS_PSK_MAX_LEN < 64
#error "cogitor DTLS requires MBEDTLS_PSK_MAX_LEN >= 64 for the platform legacy PSK"
#endif

namespace cogitor::hal::mbedtls {

namespace {

constexpr std::size_t kMaxIdentity = 128;
constexpr std::size_t kMaxPsk = 64;
constexpr std::size_t kRxBuf = 1280;
constexpr std::size_t kPlainBuf = 1280;

struct Impl {
    mbedtls_ssl_config conf;
    mbedtls_ssl_context ssl;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    bool ssl_setup = false;
    bool handshake_done = false;
    bool conf_ready = false;
    bool drbg_ready = false;
    bool entropy_ready = false;

    uint32_t timer_start_ms = 0;
    uint32_t timer_int_ms = 0;
    uint32_t timer_fin_ms = 0;

    cogitor::hal::Datagram* udp = nullptr;
    uint32_t io_timeout_ms = 0;

    uint8_t identity[kMaxIdentity] = {};
    std::size_t identity_len = 0;
    uint8_t psk[kMaxPsk] = {};
    std::size_t psk_len = 0;

    uint8_t rx_buf[kRxBuf] = {};
    std::size_t rx_pos = 0;
    std::size_t rx_len = 0;

    uint8_t plain_buf[kPlainBuf] = {};
    std::size_t plain_pos = 0;
    std::size_t plain_len = 0;
};

static_assert(sizeof(Impl) <= DtlsDatagram::kStorageSize);
static_assert(alignof(Impl) <= alignof(unsigned char) * 16);
static_assert(sizeof(Impl::conf) + sizeof(Impl::ssl) + sizeof(Impl::entropy) +
                  sizeof(Impl::ctr_drbg) <
              DtlsDatagram::kStorageSize);

void set_delay(void* ctx, uint32_t int_ms, uint32_t fin_ms)
{
    auto* s = static_cast<Impl*>(ctx);
    s->timer_int_ms = int_ms;
    s->timer_fin_ms = fin_ms;
    s->timer_start_ms = cogitor::hal::now_ms();
}

int get_delay(void* ctx)
{
    auto* s = static_cast<Impl*>(ctx);
    if (s->timer_fin_ms == 0u) {
        return -1;
    }
    const uint32_t elapsed = cogitor::hal::now_ms() - s->timer_start_ms;
    if (elapsed >= s->timer_fin_ms) {
        return 2;
    }
    if (elapsed >= s->timer_int_ms) {
        return 1;
    }
    return 0;
}

int bio_send(void* ctx, const unsigned char* buf, std::size_t len)
{
    auto* s = static_cast<Impl*>(ctx);
    if (s->udp == nullptr || buf == nullptr || len == 0u) {
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    }
    return s->udp->send(std::span<const uint8_t>(buf, len))
               ? static_cast<int>(len)
               : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

int bio_recv(void* ctx, unsigned char* buf, std::size_t len)
{
    auto* s = static_cast<Impl*>(ctx);
    if (s->udp == nullptr || buf == nullptr || len == 0u) {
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
        s->udp->recv(std::span<uint8_t>(s->rx_buf, sizeof(s->rx_buf)), s->io_timeout_ms);
    if (!r) {
        if (r.status() == Status::Timeout) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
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
    if (s->ssl_setup && s->handshake_done) {
        (void)mbedtls_ssl_close_notify(&s->ssl);
    }
    if (s->ssl_setup) {
        mbedtls_ssl_free(&s->ssl);
        s->ssl_setup = false;
    }
    s->handshake_done = false;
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
    s->rx_pos = 0;
    s->rx_len = 0;
    s->plain_pos = 0;
    s->plain_len = 0;
    s->timer_int_ms = 0;
    s->timer_fin_ms = 0;
    s->timer_start_ms = 0;
    if (s->udp != nullptr) {
        s->udp->close();
        s->udp = nullptr;
    }
}

Status map_error(int rc) noexcept
{
    if (rc == MBEDTLS_ERR_SSL_FEATURE_UNAVAILABLE ||
        rc == MBEDTLS_ERR_SSL_BAD_INPUT_DATA) {
        return Status::Unsupported;
    }
    return Status::IoError;
}

const int* ciphersuites() noexcept
{
    static const int suites[] = {
#if defined(MBEDTLS_TLS_PSK_WITH_AES_128_CCM_8)
        MBEDTLS_TLS_PSK_WITH_AES_128_CCM_8,
#endif
#if defined(MBEDTLS_TLS_PSK_WITH_AES_128_GCM_SHA256)
        MBEDTLS_TLS_PSK_WITH_AES_128_GCM_SHA256,
#endif
        0,
    };
    return suites;
}

} // namespace

DtlsDatagram::DtlsDatagram(cogitor::hal::Datagram& udp) noexcept
    : udp_(&udp)
{
    new (storage_) Impl{};
    static_cast<Impl*>(static_cast<void*>(storage_))->udp = nullptr;
}

DtlsDatagram::~DtlsDatagram()
{
    close();
    static_cast<Impl*>(static_cast<void*>(storage_))->~Impl();
}

Status DtlsDatagram::configure(const cogitor::hal::TlsConfig& cfg) noexcept
{
    if (open_) {
        return Status::Busy;
    }
    if (cfg.auth != cogitor::hal::TlsConfig::Auth::Psk) {
        return Status::Unsupported;
    }
    if (cfg.trust != cogitor::hal::TlsConfig::Trust::Pinned) {
        return Status::Unsupported;
    }
    if (cfg.psk_identity.empty() || cfg.psk_identity.size() > kMaxIdentity ||
        cfg.psk.empty() || cfg.psk.size() > kMaxPsk) {
        return Status::InvalidArg;
    }
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    s->identity_len = cfg.psk_identity.size();
    std::memcpy(s->identity, cfg.psk_identity.data(), s->identity_len);
    s->psk_len = cfg.psk.size();
    std::memcpy(s->psk, cfg.psk.data(), s->psk_len);
    configured_ = true;
    return Status::Ok;
}

Status DtlsDatagram::open(std::string_view host, uint16_t port, uint32_t timeout_ms)
{
    close();
    if (!configured_) {
        return Status::InvalidArg;
    }
    if (host.empty() || udp_ == nullptr) {
        return Status::InvalidArg;
    }

    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    std::memset(&s->conf, 0, sizeof(s->conf));
    std::memset(&s->ssl, 0, sizeof(s->ssl));
    std::memset(&s->entropy, 0, sizeof(s->entropy));
    std::memset(&s->ctr_drbg, 0, sizeof(s->ctr_drbg));
    s->ssl_setup = false;
    s->handshake_done = false;
    s->conf_ready = false;
    s->drbg_ready = false;
    s->entropy_ready = false;
    s->rx_pos = 0;
    s->rx_len = 0;
    s->plain_pos = 0;
    s->plain_len = 0;
    s->timer_int_ms = 0;
    s->timer_fin_ms = 0;
    s->timer_start_ms = 0;
    s->udp = udp_;

    const Status opened = udp_->open(host, port, timeout_ms);
    if (opened != Status::Ok) {
        s->udp = nullptr;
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

    int rc = mbedtls_ssl_config_defaults(&s->conf, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_DATAGRAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        cleanup(s);
        return map_error(rc);
    }
    mbedtls_ssl_conf_authmode(&s->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_ciphersuites(&s->conf, ciphersuites());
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
    rc = mbedtls_ssl_conf_psk(&s->conf, s->psk, s->psk_len, s->identity, s->identity_len);
    if (rc != 0) {
        cleanup(s);
        return map_error(rc);
    }

    const int seed_rc =
        mbedtls_ctr_drbg_seed(&s->ctr_drbg, mbedtls_entropy_func, &s->entropy,
                              reinterpret_cast<const unsigned char*>("cogitor-coap"),
                              sizeof("cogitor-coap") - 1u);
    if (seed_rc != 0) {
        cleanup(s);
        return map_error(seed_rc);
    }
    rc = mbedtls_ssl_setup(&s->ssl, &s->conf);
    if (rc != 0) {
        cleanup(s);
        return map_error(rc);
    }
    mbedtls_ssl_set_bio(&s->ssl, s, bio_send, bio_recv, nullptr);
    mbedtls_ssl_set_timer_cb(&s->ssl, s, set_delay, get_delay);

    const uint32_t start = cogitor::hal::now_ms();
    const uint32_t total = timeout_ms == 0u ? 5000u : timeout_ms;
    for (;;) {
        const uint32_t elapsed = cogitor::hal::now_ms() - start;
        if (elapsed >= total) {
            cleanup(s);
            return Status::Timeout;
        }
        uint32_t wait = total - elapsed;
        if (s->timer_fin_ms != 0u) {
            const uint32_t telapsed = cogitor::hal::now_ms() - s->timer_start_ms;
            if (telapsed < s->timer_fin_ms) {
                const uint32_t left = s->timer_fin_ms - telapsed;
                if (left < wait) {
                    wait = left;
                }
            } else {
                wait = 1;
            }
        }
        s->io_timeout_ms = wait > 100u ? 100u : wait;
        rc = mbedtls_ssl_handshake(&s->ssl);
        if (rc == 0) {
            break;
        }
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            cleanup(s);
            return map_error(rc);
        }
    }
    s->handshake_done = true;
    s->io_timeout_ms = 0;

    open_ = true;
    return Status::Ok;
}

void DtlsDatagram::close() noexcept
{
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    if (s != nullptr) {
        cleanup(s);
    }
    open_ = false;
}

bool DtlsDatagram::is_open() const noexcept
{
    return open_ && udp_ != nullptr && udp_->is_open();
}

bool DtlsDatagram::send(std::span<const uint8_t> payload)
{
    if (!open_ || payload.empty()) {
        return false;
    }
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));
    int rc = 0;
    do {
        rc = mbedtls_ssl_write(&s->ssl, payload.data(), payload.size());
    } while (rc == MBEDTLS_ERR_SSL_WANT_WRITE || rc == MBEDTLS_ERR_SSL_WANT_READ);
    return rc > 0 && static_cast<std::size_t>(rc) == payload.size();
}

Result<std::size_t> DtlsDatagram::recv(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (!open_ || udp_ == nullptr || !udp_->is_open()) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return std::size_t{0};
    }
    auto* s = static_cast<Impl*>(static_cast<void*>(storage_));

    if (s->plain_pos < s->plain_len) {
        const std::size_t avail = s->plain_len - s->plain_pos;
        const std::size_t take = avail < dst.size() ? avail : dst.size();
        std::memcpy(dst.data(), s->plain_buf + s->plain_pos, take);
        s->plain_pos += take;
        if (s->plain_pos == s->plain_len) {
            s->plain_pos = 0;
            s->plain_len = 0;
        }
        return take;
    }

    s->io_timeout_ms = timeout_ms;
    const int rc =
        mbedtls_ssl_read(&s->ssl, s->plain_buf, sizeof(s->plain_buf));
    if (rc > 0) {
        s->plain_len = static_cast<std::size_t>(rc);
        s->plain_pos = 0;
        const std::size_t take =
            s->plain_len < dst.size() ? s->plain_len : dst.size();
        std::memcpy(dst.data(), s->plain_buf, take);
        s->plain_pos = take;
        if (s->plain_pos == s->plain_len) {
            s->plain_pos = 0;
            s->plain_len = 0;
        }
        return take;
    }
    if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE ||
        rc == MBEDTLS_ERR_SSL_TIMEOUT) {
        return std::size_t{0};
    }
    close();
    return Status::Closed;
}

} // namespace cogitor::hal::mbedtls
