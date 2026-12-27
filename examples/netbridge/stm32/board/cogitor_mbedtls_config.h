#ifndef COGITOR_EXAMPLE_MBEDTLS_CONFIG_H
#define COGITOR_EXAMPLE_MBEDTLS_CONFIG_H

/**
 * @file cogitor_mbedtls_config.h
 * @brief mbedTLS 3.6 configuration for one MQTTS client session on STM32H743.
 *
 * Selected with -DMBEDTLS_CONFIG_FILE=\"cogitor_mbedtls_config.h\" (see
 * CMakeLists.txt). The name is deliberately not mbedtls_config.h: mbedTLS includes
 * this file with quotes, so the vendor's own include/mbedtls/mbedtls_config.h would
 * win the search in an untrimmed tree.
 * The legacy (non-PSA) crypto path only: TLS 1.2, ECDHE-ECDSA-AEAD, server
 * certificate verified against a pinned platform CA. The Cogitor platform's own
 * certificate is EC P-256, and the LAN instance also serves TLS 1.2, so no RSA,
 * no TLS 1.3 and no session resumption is compiled in.
 *
 * Validity dates are not checked: this board has no RTC, so "not yet valid" and
 * "expired" are indistinguishable from clock drift. Chain signature, CA and host
 * name are checked, which is what stops an on-path impostor.
 */

/* Platform: one static buffer backs every mbedtls_calloc (see mbedtls_port.cpp). */
#define MBEDTLS_PLATFORM_C
#define MBEDTLS_PLATFORM_MEMORY
#define MBEDTLS_MEMORY_BUFFER_ALLOC_C
#define MBEDTLS_MEMORY_ALIGN_MULTIPLE 8

/* Entropy: on-chip RNG only. */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#define MBEDTLS_ENTROPY_C
#define MBEDTLS_ENTROPY_MAX_SOURCES 1
#define MBEDTLS_CTR_DRBG_C

/* Hashes, cipher, AEAD. */
#define MBEDTLS_AES_C
#define MBEDTLS_AES_ROM_TABLES
#define MBEDTLS_GCM_C
#define MBEDTLS_CIPHER_C
#define MBEDTLS_MD_C
#define MBEDTLS_SHA256_C

/* X.509 parsing for the platform CA (PEM) and the server certificate chain. */
#define MBEDTLS_ASN1_PARSE_C
#define MBEDTLS_ASN1_WRITE_C
#define MBEDTLS_BASE64_C
#define MBEDTLS_BIGNUM_C
#define MBEDTLS_OID_C
#define MBEDTLS_PK_C
#define MBEDTLS_PK_PARSE_C
#define MBEDTLS_PEM_PARSE_C
#define MBEDTLS_X509_USE_C
#define MBEDTLS_X509_CRT_PARSE_C

/* EC key exchange: ECDHE-ECDSA over P-256. */
#define MBEDTLS_ECP_C
#define MBEDTLS_ECP_DP_SECP256R1_ENABLED
#define MBEDTLS_ECDSA_C
#define MBEDTLS_ECDH_C
#define MBEDTLS_KEY_EXCHANGE_ECDHE_ECDSA_ENABLED

/* TLS 1.2 client over a stream. */
#define MBEDTLS_SSL_TLS_C
#define MBEDTLS_SSL_CLI_C
#define MBEDTLS_SSL_PROTO_TLS1_2
#define MBEDTLS_SSL_SERVER_NAME_INDICATION
#define MBEDTLS_SSL_CIPHERSUITES \
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256, \
    MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384

/* MQTT CONNECT packets and CONNACK are small; 1 KiB records keep the handshake
 * buffers (and therefore the static pool) down. */
#define MBEDTLS_SSL_IN_CONTENT_LEN  1024
#define MBEDTLS_SSL_OUT_CONTENT_LEN 1024

/* Not built: RSA, client certificates, DTLS, CRL/CSR, PKCS, debug, PSA, TLS 1.3,
 * sessions and tickets. */

#endif /* COGITOR_EXAMPLE_MBEDTLS_CONFIG_H */
