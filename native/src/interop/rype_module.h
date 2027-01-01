#ifndef ZSHARP_RYPE_MODULE_H
#define ZSHARP_RYPE_MODULE_H

/* A renamed RYPE --lib output, with the host platform's extension. */
#if defined(_WIN32)
#define ZSHARP_RYPE_MODULE_SUFFIX ".zryp.dll"
#elif defined(__APPLE__)
#define ZSHARP_RYPE_MODULE_SUFFIX ".zryp.dylib"
#else
#define ZSHARP_RYPE_MODULE_SUFFIX ".zryp.so"
#endif

/* Accept the same identifier segments in source references, bytecode and
 * runtime callbacks. Only the module may have multiple dotted segments. */
static inline int zsharp_ryp_valid_name(const char *name, int dotted) {
    int start = 1;
    if (!name) return 0;
    for (; *name; ++name) {
        if (dotted && !start && *name == '.') {
            start = 1;
            continue;
        }
        if (!((*name >= 'a' && *name <= 'z') || (*name >= 'A' && *name <= 'Z') ||
              *name == '_' || (!start && *name >= '0' && *name <= '9'))) return 0;
        start = 0;
    }
    return !start;
}

#endif
