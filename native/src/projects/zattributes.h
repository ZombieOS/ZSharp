#ifndef ZSHARP_ZATTRIBUTES_H
#define ZSHARP_ZATTRIBUTES_H

#include "package_ignore.h"

#define ZSHARP_BUILD_SXR 1u
#define ZSHARP_BUILD_UNIVERSAL 2u
#define ZSHARP_BUILD_ANDROID 4u

typedef struct ZSharpAttributes {
    ZSharpPackageIgnore sxr;
    ZSharpPackageIgnore android;
} ZSharpAttributes;

int zsharp_attributes_load(const char *root, ZSharpAttributes *attributes,
                           char *error, size_t error_size);
void zsharp_attributes_free(ZSharpAttributes *attributes);

/* Returns 1 for excluded paths, 0 for allowed paths, and -1 on allocation failure. */
int zsharp_attributes_excludes(const ZSharpAttributes *attributes,
                               const char *relative, int directory, unsigned target);

#endif
