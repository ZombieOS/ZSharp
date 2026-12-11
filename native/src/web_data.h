#ifndef ZSHARP_WEB_DATA_H
#define ZSHARP_WEB_DATA_H

#include <stddef.h>

typedef struct ZSharpWebData ZSharpWebData;

typedef enum ZSharpWebDataKind {
    ZSHARP_WEB_DATA_TEXT,
    ZSHARP_WEB_DATA_NUMBER,
    ZSHARP_WEB_DATA_STATUS,
    ZSHARP_WEB_DATA_NULL
} ZSharpWebDataKind;

/* The caller owns successful results. SQL driver failures are represented as
   script values and are available through SQL.error(). */
int zsharp_web_data_call(ZSharpWebData **state, const char *project_root,
    const char *operation, const char *const *args,
    const ZSharpWebDataKind *kinds, size_t argc, char **result,
    char *error, size_t error_size);
void zsharp_web_data_destroy(ZSharpWebData *state);

int zsharp_crypto_random_bytes(unsigned char *bytes, size_t length);
int zsharp_crypto_equal_bytes(const unsigned char *left,
    const unsigned char *right, size_t length);

#endif
