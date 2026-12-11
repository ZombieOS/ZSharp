#include "multiplayer_tls.h"

#include <mbedtls/constant_time.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum TlsState { TLS_CONNECTING, TLS_READY, TLS_FAILED };

struct ZSharpMultiplayerTls {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context random;
    ZSharpMultiplayerTlsSend send;
    ZSharpMultiplayerTlsRecv recv;
    void *ctx;
    unsigned char pin[32];
    int pin_verified;
    int pin_mismatch;
    enum TlsState state;
    unsigned char pending_write[16384];
    size_t pending_write_size;
    char error[256];
};

static int hex_value(char digit) {
    if (digit >= '0' && digit <= '9') return digit - '0';
    if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
    if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
    return -1;
}

static int decode_pin(const char *hex, unsigned char pin[32]) {
    size_t index;
    if (hex == NULL || strlen(hex) != 64) return 0;
    for (index = 0; index < 32; index++) {
        int high = hex_value(hex[2 * index]);
        int low = hex_value(hex[2 * index + 1]);
        if (high < 0 || low < 0) return 0;
        pin[index] = (unsigned char)((high << 4) | low);
    }
    return 1;
}

static int verify_leaf(void *ctx, mbedtls_x509_crt *cert, int depth,
                       uint32_t *flags) {
    ZSharpMultiplayerTls *tls = ctx;
    unsigned char digest[32];
    if (depth == 0) {
        tls->pin_verified = mbedtls_sha256(cert->raw.p, cert->raw.len, digest, 0) == 0 &&
            mbedtls_ct_memcmp(tls->pin, digest, sizeof(digest)) == 0;
        if (!tls->pin_verified) {
            tls->pin_mismatch = 1;
            return MBEDTLS_ERR_X509_FATAL_ERROR;
        }
    }
    /* The configured leaf fingerprint supplies trust, including for a
       self-signed certificate. The TLS handshake still proves key possession. */
    *flags = 0;
    return 0;
}

static int socket_send(void *ctx, const unsigned char *data, size_t length) {
    ZSharpMultiplayerTls *tls = ctx;
    int result = tls->send(tls->ctx, data, length);
    if (result > 0) return (size_t)result <= length ? result : MBEDTLS_ERR_NET_SEND_FAILED;
    return result == 0 ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
}

static int socket_recv(void *ctx, unsigned char *data, size_t length) {
    ZSharpMultiplayerTls *tls = ctx;
    int result = tls->recv(tls->ctx, data, length);
    if (result > 0) return (size_t)result <= length ? result : MBEDTLS_ERR_NET_RECV_FAILED;
    return result == 0 ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_CONN_RESET;
}

static void tls_error(char *buffer, size_t length, const char *operation, int code) {
    char detail[160];
    if (buffer == NULL || length == 0) return;
    mbedtls_strerror(code, detail, sizeof(detail));
    snprintf(buffer, length, "%s: %s", operation, detail);
}

static int fail(ZSharpMultiplayerTls *tls, const char *message) {
    tls->state = TLS_FAILED;
    snprintf(tls->error, sizeof(tls->error), "%s", message);
    return -1;
}

static int would_wait(int result) {
    return result == MBEDTLS_ERR_SSL_WANT_READ ||
           result == MBEDTLS_ERR_SSL_WANT_WRITE;
}

ZSharpMultiplayerTls *zsharp_multiplayer_tls_create(
    const char *hostname, const char *leaf_sha256_hex,
    ZSharpMultiplayerTlsSend send, ZSharpMultiplayerTlsRecv recv, void *ctx,
    char *error, size_t error_size) {
    static const unsigned char personalization[] = "ZSharp multiplayer relay";
    unsigned char pin[32];
    ZSharpMultiplayerTls *tls;
    int result;
    if (hostname == NULL || *hostname == '\0' || send == NULL || recv == NULL ||
        !decode_pin(leaf_sha256_hex, pin)) {
        if (error != NULL && error_size != 0)
            snprintf(error, error_size, "Relay TLS requires a host and a 64-digit SHA-256 certificate pin");
        return NULL;
    }
    tls = calloc(1, sizeof(*tls));
    if (tls == NULL) {
        if (error != NULL && error_size != 0)
            snprintf(error, error_size, "Could not allocate relay TLS state");
        return NULL;
    }

    memcpy(tls->pin, pin, sizeof(pin));
    tls->send = send;
    tls->recv = recv;
    tls->ctx = ctx;
    mbedtls_ssl_init(&tls->ssl);
    mbedtls_ssl_config_init(&tls->config);
    mbedtls_entropy_init(&tls->entropy);
    mbedtls_ctr_drbg_init(&tls->random);
    result = mbedtls_ctr_drbg_seed(&tls->random, mbedtls_entropy_func, &tls->entropy,
                                   personalization, sizeof(personalization) - 1);
    if (result == 0) {
        result = mbedtls_ssl_config_defaults(&tls->config, MBEDTLS_SSL_IS_CLIENT,
                                            MBEDTLS_SSL_TRANSPORT_STREAM,
                                            MBEDTLS_SSL_PRESET_DEFAULT);
    }
    if (result == 0) {
        mbedtls_ssl_conf_min_tls_version(&tls->config, MBEDTLS_SSL_VERSION_TLS1_2);
        /* Mbed TLS requires a CA chain in VERIFY_REQUIRED mode. The callback
           rejects a bad pin fatally and handshake also requires a matching leaf
           and zero verification flags before exposing any application data. */
        mbedtls_ssl_conf_authmode(&tls->config, MBEDTLS_SSL_VERIFY_OPTIONAL);
        mbedtls_ssl_conf_verify(&tls->config, verify_leaf, tls);
        mbedtls_ssl_conf_rng(&tls->config, mbedtls_ctr_drbg_random, &tls->random);
        result = mbedtls_ssl_setup(&tls->ssl, &tls->config);
    }
    if (result == 0) result = mbedtls_ssl_set_hostname(&tls->ssl, hostname);
    if (result != 0) {
        tls_error(error, error_size, "Could not initialize relay TLS", result);
        zsharp_multiplayer_tls_destroy(tls);
        return NULL;
    }
    mbedtls_ssl_set_bio(&tls->ssl, tls, socket_send, socket_recv, NULL);
    return tls;
}

int zsharp_multiplayer_tls_handshake(ZSharpMultiplayerTls *tls) {
    int result;
    if (tls->state == TLS_READY) return 1;
    if (tls->state == TLS_FAILED) return -1;
    result = mbedtls_ssl_handshake(&tls->ssl);
    if (would_wait(result)) return 0;
    if (tls->pin_mismatch) return fail(tls, "Relay TLS certificate pin does not match");
    if (result != 0) {
        tls->state = TLS_FAILED;
        tls_error(tls->error, sizeof(tls->error), "Relay TLS handshake failed", result);
        return -1;
    }
    if (!tls->pin_verified || mbedtls_ssl_get_verify_result(&tls->ssl) != 0)
        return fail(tls, "Relay TLS certificate verification failed");
    tls->state = TLS_READY;
    return 1;
}

static int transfer_result(ZSharpMultiplayerTls *tls, const char *operation,
                           int result) {
    if (result > 0) return result;
    if (would_wait(result)) return 0;
    if (result == 0 || result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
        return fail(tls, "Relay TLS connection closed");
    tls->state = TLS_FAILED;
    tls_error(tls->error, sizeof(tls->error), operation, result);
    return -1;
}

int zsharp_multiplayer_tls_read(ZSharpMultiplayerTls *tls, unsigned char *data,
                               size_t length) {
    if (tls->state == TLS_FAILED) return -1;
    if (tls->state != TLS_READY || length == 0) return 0;
    return transfer_result(tls, "Relay TLS read failed",
                           mbedtls_ssl_read(&tls->ssl, data, length));
}

int zsharp_multiplayer_tls_write(ZSharpMultiplayerTls *tls,
                                const unsigned char *data, size_t length) {
    int result;
    if (tls->state == TLS_FAILED) return -1;
    if (tls->state != TLS_READY || length == 0) return 0;
    if (tls->pending_write_size == 0) {
        tls->pending_write_size = length < sizeof(tls->pending_write)
            ? length : sizeof(tls->pending_write);
        memcpy(tls->pending_write, data, tls->pending_write_size);
    } else if (length < tls->pending_write_size ||
               memcmp(tls->pending_write, data, tls->pending_write_size) != 0) {
        return fail(tls, "Relay TLS write retry changed the pending bytes");
    }
    /* Mbed TLS requires an identical buffer and size on a nonblocking retry. */
    result = mbedtls_ssl_write(&tls->ssl, tls->pending_write, tls->pending_write_size);
    if (result > 0) tls->pending_write_size = 0;
    return transfer_result(tls, "Relay TLS write failed", result);
}

const char *zsharp_multiplayer_tls_error(const ZSharpMultiplayerTls *tls) {
    return tls->error;
}

void zsharp_multiplayer_tls_destroy(ZSharpMultiplayerTls *tls) {
    if (tls == NULL) return;
    mbedtls_ssl_free(&tls->ssl);
    mbedtls_ssl_config_free(&tls->config);
    mbedtls_ctr_drbg_free(&tls->random);
    mbedtls_entropy_free(&tls->entropy);
    free(tls);
}
