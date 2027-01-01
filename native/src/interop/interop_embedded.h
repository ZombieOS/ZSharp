#ifndef ZSHARP_INTEROP_EMBEDDED_H
#define ZSHARP_INTEROP_EMBEDDED_H

#include <stddef.h>

typedef struct ZSharpEmbeddedInterop ZSharpEmbeddedInterop;

/* The dispatcher returns one malloc-owned wire JSON value in result_json.
 * It runs synchronously on the owning ZVM task thread, never a module worker.
 */
typedef int (*ZSharpInteropHostDispatch)(
    void *context, const char *operation, const char *target,
    const char *member, const char *handle, const char *arguments_json,
    char **result_json, char *error, size_t error_size);

/* 1: success with malloc-owned result_json; 0: error; -1: no v2 entry, so the
 * caller may use the existing v1 bridge. No failed operation is ever replayed.
 * Cache cleanup requires all calls to have ended. Rust libraries may opt into
 * VM teardown by exporting void zsharp_rust_shutdown_v1(void). The hook must
 * stop and join any native workers before returning. Without that contract
 * background code may still be running, so libraries stay loaded until exit.
 */
int zsharp_embedded_interop_request(
    ZSharpEmbeddedInterop **cache, const char *language, const char *module_path,
    const char *operation, const char *target, const char *member,
    const char *handle, const char *arguments_json,
    ZSharpInteropHostDispatch host_dispatch, void *host_context,
    char **result_json, char *error, size_t error_size);

/* Borrow the Rust library already probed by the v2 dispatcher. The cache
 * owns the module reference across v1 calls, window tasks and HTTP requests. */
void *zsharp_embedded_rust_library(ZSharpEmbeddedInterop **cache,
    const char *path, char *error, size_t error_size);

/* RYPE ABI 1 returns scalars directly. The caller owns any non-null buffer. */
typedef enum {
    ZSHARP_RYPE_NULL, ZSHARP_RYPE_INTEGER, ZSHARP_RYPE_TEXT
} ZSharpRypeKind;
int zsharp_embedded_rype_call(ZSharpEmbeddedInterop **cache, const char *path,
    const char *name, const char *const *args, size_t count, ZSharpRypeKind *kind,
    char **result, char *error, size_t size);

void zsharp_embedded_interop_free(ZSharpEmbeddedInterop *cache);

#endif
