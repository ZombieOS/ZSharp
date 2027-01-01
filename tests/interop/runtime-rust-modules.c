/* Exercise both public Rust entry point ABIs without requiring a Rust toolchain. */
#include "zsharp_cpp.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static atomic_uint calls;

static unsigned next_value(const char *target, char *error, size_t size) {
    if (strcmp(target, "next")) {
        snprintf(error, size, "Rust fixture rejected the call");
        return 0;
    }
    return atomic_fetch_add(&calls, 1) + 1;
}

#ifdef TEST_RUST_V2
ZSHARP_INTEROP_EXPORT int ZSHARP_INTEROP_CALL zsharp_rust_call_v2(
    const ZSharpInteropHostV2 *host, const ZSharpInteropRequestV2 *request,
    const ZSharpInteropResultV2 *result, char *error, size_t size) {
    if (host->abi_version != ZSHARP_INTEROP_ABI_V2 ||
        request->abi_version != ZSHARP_INTEROP_ABI_V2) return 0;
    unsigned value = next_value(request->target, error, size);
    if (!value) return 0;
    char payload[64];
    int length = snprintf(payload, sizeof(payload), "{\"$number\":\"%u\"}", value);
    return result->write(result->context, payload, (size_t)length, error, size);
}
#else
ZSHARP_INTEROP_EXPORT int ZSHARP_INTEROP_CALL zsharp_rust_call_v1(
    uint32_t version, const char *function, const ZSharpCppValue *arguments,
    size_t count, ZSharpCppValue *result, char *error, size_t size) {
    (void)arguments;
    if (version != ZSHARP_CPP_ABI_VERSION || count) return 0;
    unsigned value = next_value(function, error, size);
    if (!value) return 0;
    *result = (ZSharpCppValue){.type = ZSHARP_CPP_NUMBER, .number = value};
    return 1;
}
#endif

ZSHARP_INTEROP_EXPORT void ZSHARP_INTEROP_CALL zsharp_rust_shutdown_v1(void) {
    const char *path = getenv("ZSHARP_TEST_RUST_LOG");
    FILE *file = path ? fopen(path, "ab") : NULL;
    if (file) {
        fprintf(file, "%u\n", atomic_load(&calls));
        fclose(file);
    }
}
