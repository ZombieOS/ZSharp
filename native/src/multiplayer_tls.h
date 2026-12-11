#ifndef ZSHARP_MULTIPLAYER_TLS_H
#define ZSHARP_MULTIPLAYER_TLS_H

#include <stddef.h>

typedef struct ZSharpMultiplayerTls ZSharpMultiplayerTls;

/* Socket callbacks return bytes transferred, 0 to retry, or -1 for EOF/error. */
typedef int (*ZSharpMultiplayerTlsSend)(void *ctx, const unsigned char *data,
                                       size_t length);
typedef int (*ZSharpMultiplayerTlsRecv)(void *ctx, unsigned char *data,
                                       size_t length);

ZSharpMultiplayerTls *zsharp_multiplayer_tls_create(
    const char *hostname, const char *leaf_sha256_hex,
    ZSharpMultiplayerTlsSend send, ZSharpMultiplayerTlsRecv recv, void *ctx,
    char *error, size_t error_size);

/* Handshake returns 1 when authenticated, 0 to retry, or -1 on failure. */
int zsharp_multiplayer_tls_handshake(ZSharpMultiplayerTls *tls);

/* Reads and writes return bytes transferred, 0 to retry, or -1 for EOF/error.
 * After a pending write, retry the unconsumed bytes. The buffer may move and
 * additional bytes may be appended. Callers serialize access to the client. */
int zsharp_multiplayer_tls_read(ZSharpMultiplayerTls *tls, unsigned char *data,
                               size_t length);
int zsharp_multiplayer_tls_write(ZSharpMultiplayerTls *tls,
                                const unsigned char *data, size_t length);
const char *zsharp_multiplayer_tls_error(const ZSharpMultiplayerTls *tls);

/* The caller still owns the underlying socket. */
void zsharp_multiplayer_tls_destroy(ZSharpMultiplayerTls *tls);

#endif
