#ifndef ZSHARP_QUEST_C_MODULE_H
#define ZSHARP_QUEST_C_MODULE_H

#include <stddef.h>
#include <string.h>

#define ZSHARP_QUEST_C_MODULE_SUFFIX ".zc.sxr.so"
#define ZSHARP_QUEST_CPP_MODULE_SUFFIX ".zcpp.sxr.so"
#define ZSHARP_QUEST_C_ANDROID_API 26

/* A module is a dot-separated list of identifiers such as C.Utilities.
 * With no root, the result is relative to its own project. */
static inline int zsharp_quest_native_module_path(char *path, size_t capacity,
    const char *root, const char *local_module, const char *language) {
    size_t used = root == NULL ? 0 : strlen(root);
    int starts_segment = 1;
    const char *suffix;
    size_t suffix_size;
    if (path == NULL || capacity == 0 || used >= capacity || local_module == NULL ||
        language == NULL)
        return 0;
    if (strcmp(language, "c") == 0) {
        suffix = ZSHARP_QUEST_C_MODULE_SUFFIX;
        suffix_size = sizeof(ZSHARP_QUEST_C_MODULE_SUFFIX);
    } else if (strcmp(language, "cpp") == 0) {
        suffix = ZSHARP_QUEST_CPP_MODULE_SUFFIX;
        suffix_size = sizeof(ZSHARP_QUEST_CPP_MODULE_SUFFIX);
    } else {
        return 0;
    }
    if (used != 0) {
        memcpy(path, root, used);
        if (path[used - 1] != '/') {
            if (used + 1 >= capacity) return 0;
            path[used++] = '/';
        }
    }
    for (const char *segment = local_module; *segment != '\0'; ++segment) {
        char letter = *segment;
        int identifier_start = letter == '_' ||
            (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z');
        if (used + 1 >= capacity) return 0;
        if (!starts_segment && letter == '.') {
            path[used++] = '/';
            starts_segment = 1;
        } else {
            if (!identifier_start && (starts_segment || letter < '0' || letter > '9'))
                return 0;
            path[used++] = letter;
            starts_segment = 0;
        }
    }
    if (starts_segment || suffix_size > capacity - used)
        return 0;
    memcpy(path + used, suffix, suffix_size);
    return 1;
}

static inline int zsharp_quest_c_module_path(char *path, size_t capacity,
    const char *root, const char *local_module) {
    return zsharp_quest_native_module_path(path, capacity, root, local_module, "c");
}

#endif
