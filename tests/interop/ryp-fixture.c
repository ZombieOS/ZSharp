/* RYPE ABI 1 test double. CI needs only the normal C toolchain. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#define EXPORT __attribute__((visibility("default")))
#endif

enum {
    NIL = 0, INTEGER = 1, TEXT = 2, NO_VALUE = 3,
    NOT_FOUND = -1, ARITY = -2, ARGUMENT = -3, RUNTIME = -5
};

/* The next call can detect a missed release on the previous one. */
static int outstanding;

static int32_t emit(int32_t kind, const char *text, char **out) {
    size_t length = strlen(text) + 1;
    *out = malloc(length);
    if (!*out) return RUNTIME;
    memcpy(*out, text, length);
    outstanding++;
    return kind;
}

EXPORT void rype_free(char *value) {
    if (value) outstanding--;
    free(value);
}

EXPORT const char *rype_exports(void) {
    return "Integer/1\nText/1\nNil/1\nVoid/0\nInvalid/0\n";
}

EXPORT int32_t rype_call(const char *name, int32_t count,
                         const char *const *args, char **out) {
    if (!out) return ARGUMENT;
    *out = NULL;
    if (outstanding) return emit(RUNTIME, "prior RYPE result was not released", out);
    if (!name || count < 0 || (count && !args)) return ARGUMENT;

    int integer = !strcmp(name, "Integer");
    int text = !strcmp(name, "Text");
    int nil = !strcmp(name, "Nil");
    int invalid = !strcmp(name, "Invalid");
    if (!integer && !text && !nil && !invalid && strcmp(name, "Void"))
        return emit(NOT_FOUND, "unknown public RYPE function", out);
    if (count != (integer || text || nil))
        return emit(ARITY, "incorrect RYPE argument count", out);
    if (nil) return args[0] ? emit(ARGUMENT, "expected a null pointer", out) : NIL;
    if (invalid) return emit(INTEGER, "12oops", out);
    if (!count) return NO_VALUE;
    if (!args[0]) return emit(ARGUMENT, "expected a scalar", out);
    return emit(integer ? INTEGER : TEXT, args[0], out);
}
