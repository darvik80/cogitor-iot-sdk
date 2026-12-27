#include "cogitor/hal/esp32.hpp"

#include <cerrno>
#include <climits>
#include <cstring>
#include <sys/select.h>
#include <sys/time.h>

#include "cogitor/hal/detail/link_errno.hpp"
#include "cogitor/hal/mem.hpp"
#include "esp_tls.h"
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
#include "esp_crt_bundle.h"
#endif

namespace cogitor::hal::esp32 {

namespace {

// 1 = ready, 0 = timeout, -1 = error; retries on EINTR.
int wait_fd(int fd, uint32_t timeout_ms) noexcept
{
    for (;;) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        timeval tv{};
        tv.tv_sec = static_cast<time_t>(timeout_ms / 1000u);
        tv.tv_usec = static_cast<suseconds_t>((timeout_ms % 1000u) * 1000u);
        const int rc = ::select(fd + 1, &set, nullptr, nullptr, &tv);
        if (rc > 0) {
            return 1;
        }
        if (rc == 0) {
            return 0;
        }
        if (errno != EINTR) {
            return -1;
        }
    }
}

void copy_cstr(char* dst, size_t dst_size, std::string_view src) noexcept
{
    const size_t n = src.size() < dst_size - 1 ? src.size() : dst_size - 1;
    for (size_t i = 0; i < n; ++i) {
        dst[i] = src[i];
    }
    dst[n] = '\0';
}

// esp-tls keeps the cause of a failed connect in three places: the certificate-
// verification bits, its own ESP_ERR_ESP_TLS_* code, and the raw errno it captured
// from the socket layer. FAILED_CONNECT_TO_HOST alone does not say why the socket
// broke, so errno decides that case; a non-zero tls_code without any of them is an
// mbedTLS handshake failure.
OpenFailure classify(esp_err_t last, int tls_code, int verify_flags,
                     int sock_errno) noexcept
{
    if (verify_flags != 0) {
        return OpenFailure::TlsUntrusted;
    }
    if (static_cast<int>(last) == ESP_ERR_ESP_TLS_CONNECTION_TIMEOUT) {
        return OpenFailure::Timeout;
    }
    if (static_cast<int>(last) == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST) {
        const OpenFailure link = detail::from_connect_errno(sock_errno);
        if (link != OpenFailure::Unknown) {
            return link;
        }
    }
    switch (static_cast<int>(last)) {
    case ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME: return OpenFailure::Name;
    case ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST:  return OpenFailure::Refused;
    case ESP_ERR_ESP_TLS_CANNOT_CREATE_SOCKET:    return OpenFailure::Socket;
    default:                                      break;
    }
    return tls_code != 0 ? OpenFailure::TlsAlert : OpenFailure::Unknown;
}

} // namespace

TlsStream::~TlsStream()
{
    close();
}

Status TlsStream::configure(const TlsConfig& cfg) noexcept
{
    if (cfg.sni.size() >= 128) {
        return Status::InvalidArg;
    }
    if (cfg.auth == TlsConfig::Auth::Ca) {
        if (cfg.trust == TlsConfig::Trust::Bundle) {
            // esp-tls lets the bundle branch win over cacert_* without a warning,
            // so a pinned CA alongside Bundle would silently loosen verification.
            if (!cfg.ca_pem.empty()) {
                return Status::InvalidArg;
            }
#if !defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
            return Status::Unsupported;
#endif
        } else if (cfg.ca_pem.empty() || cfg.ca_pem.size() >= 0xFFFFFFFFu) {
            return Status::InvalidArg;
        }
    } else {
        if (cfg.trust == TlsConfig::Trust::Bundle) {
            return Status::InvalidArg;
        }
#if defined(CONFIG_ESP_TLS_PSK_VERIFICATION)
        if (cfg.psk.empty() || cfg.psk_identity.empty() || cfg.psk_identity.size() >= 128) {
            return Status::InvalidArg;
        }
#else
        return Status::Unsupported;
#endif
    }
    close();
    cfg_ = cfg;
    configured_ = true;
    return Status::Ok;
}

Status TlsStream::open(std::string_view host, uint16_t port, uint32_t timeout_ms)
{
    close();
    failure_ = OpenFailure::Unknown;
    if (host.empty() || !configured_ || host.size() > static_cast<size_t>(INT_MAX)) {
        return Status::InvalidArg;
    }

    esp_tls_cfg_t tls_cfg{};
    if (timeout_ms == 0u) {
        tls_cfg.timeout_ms = 10000;
    } else if (timeout_ms > static_cast<uint32_t>(INT_MAX)) {
        tls_cfg.timeout_ms = INT_MAX;
    } else {
        tls_cfg.timeout_ms = static_cast<int>(timeout_ms);
    }

    char sni_buf[128] = {};
    if (!cfg_.sni.empty()) {
        copy_cstr(sni_buf, sizeof(sni_buf), cfg_.sni);
        tls_cfg.common_name = sni_buf;
    }

    char* ca_buf = nullptr;
#if defined(CONFIG_ESP_TLS_PSK_VERIFICATION)
    char psk_id_buf[128] = {};
    psk_hint_key_t psk_cfg{};
#endif

    if (cfg_.auth == TlsConfig::Auth::Ca) {
        if (cfg_.trust == TlsConfig::Trust::Bundle) {
#if defined(CONFIG_MBEDTLS_CERTIFICATE_BUNDLE)
            tls_cfg.crt_bundle_attach = &esp_crt_bundle_attach;
#else
            return Status::Unsupported;
#endif
        } else {
            const size_t len = cfg_.ca_pem.size();
            ca_buf = static_cast<char*>(
                cogitor::hal::malloc_place(len + 1, cogitor::hal::MemPlace::PreferPsram));
            if (ca_buf == nullptr) {
                return Status::NoMem;
            }
            for (size_t i = 0; i < len; ++i) {
                ca_buf[i] = cfg_.ca_pem[i];
            }
            ca_buf[len] = '\0';
            tls_cfg.cacert_pem_buf = reinterpret_cast<const unsigned char*>(ca_buf);
            tls_cfg.cacert_pem_bytes = static_cast<unsigned int>(len + 1);
        }
    } else {
#if defined(CONFIG_ESP_TLS_PSK_VERIFICATION)
        copy_cstr(psk_id_buf, sizeof(psk_id_buf), cfg_.psk_identity);
        psk_cfg.key = cfg_.psk.data();
        psk_cfg.key_size = cfg_.psk.size();
        psk_cfg.hint = psk_id_buf;
        tls_cfg.psk_hint_key = &psk_cfg;
#else
        return Status::Unsupported;
#endif
    }

    esp_tls_t* const tls = esp_tls_init();
    if (tls == nullptr) {
        cogitor::hal::free_place(ca_buf);
        return Status::NoMem;
    }

    const int rc = esp_tls_conn_new_sync(host.data(), static_cast<int>(host.size()),
                                         static_cast<int>(port), &tls_cfg, tls);
    cogitor::hal::free_place(ca_buf);
    if (rc != 1) {
        esp_tls_error_handle_t errors = nullptr;
        if (esp_tls_get_error_handle(tls, &errors) == ESP_OK) {
            int tls_code = 0;
            int verify_flags = 0;
            int sock_errno = 0;
            const esp_err_t last =
                esp_tls_get_and_clear_last_error(errors, &tls_code, &verify_flags);
            esp_tls_get_and_clear_error_type(errors, ESP_TLS_ERR_TYPE_SYSTEM, &sock_errno);
            failure_ = classify(last, tls_code, verify_flags, sock_errno);
        }
        esp_tls_conn_destroy(tls);
        return Status::IoError;
    }
    tls_ = tls;
    return Status::Ok;
}

void TlsStream::close() noexcept
{
    if (tls_ != nullptr) {
        esp_tls_conn_destroy(static_cast<esp_tls_t*>(tls_));
        tls_ = nullptr;
    }
}

bool TlsStream::is_open() const noexcept
{
    return tls_ != nullptr;
}

Result<size_t> TlsStream::read(std::span<uint8_t> dst, uint32_t timeout_ms)
{
    if (tls_ == nullptr) {
        return Status::Closed;
    }
    if (dst.empty()) {
        return size_t{0};
    }
    esp_tls_t* const tls = static_cast<esp_tls_t*>(tls_);
    if (esp_tls_get_bytes_avail(tls) <= 0) {
        int fd = -1;
        if (esp_tls_get_conn_sockfd(tls, &fd) != ESP_OK || fd < 0) {
            close();
            return Status::IoError;
        }
        const int ready = wait_fd(fd, timeout_ms);
        if (ready == 0) {
            return size_t{0};
        }
        if (ready < 0) {
            return Status::IoError;
        }
    }
    const ssize_t n = esp_tls_conn_read(tls, dst.data(), dst.size());
    if (n > 0) {
        return static_cast<size_t>(n);
    }
    if (n == 0) {
        close();
        return Status::Closed;
    }
    close();
    return Status::IoError;
}

bool TlsStream::write(std::span<const uint8_t> head, std::span<const uint8_t> tail)
{
    if (tls_ == nullptr) {
        return false;
    }
    esp_tls_t* const tls = static_cast<esp_tls_t*>(tls_);
    auto send_all = [&](std::span<const uint8_t> part) -> bool {
        while (!part.empty()) {
            const ssize_t n = esp_tls_conn_write(tls, part.data(), part.size());
            if (n > 0) {
                part = part.subspan(static_cast<size_t>(n));
                continue;
            }
            return false;
        }
        return true;
    };
    if (send_all(head) && send_all(tail)) {
        return true;
    }
    close();
    return false;
}

} // namespace cogitor::hal::esp32
