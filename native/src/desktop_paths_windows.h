#ifndef ZSHARP_DESKTOP_PATHS_WINDOWS_H
#define ZSHARP_DESKTOP_PATHS_WINDOWS_H

#include <windows.h>
#include <stdlib.h>

/* Large stack frames leave pages committed on the UI thread even when a
 * shortcut or login registration is never requested. Callers own the paths. */
static inline WCHAR *windows_executable(void) {
    DWORD capacity = MAX_PATH;
    for (;;) {
        WCHAR *path = (WCHAR *)malloc((size_t)capacity * sizeof(*path));
        if (path == NULL) return NULL;
        DWORD length = GetModuleFileNameW(NULL, path, capacity);
        if (length != 0 && length < capacity) return path;
        free(path);
        if (length == 0 || capacity == 32768) return NULL;
        capacity = capacity > 16384 ? 32768 : capacity * 2;
    }
}

static inline WCHAR *windows_absolute_path(const WCHAR *input) {
    if (input == NULL) return NULL;
    DWORD capacity = GetFullPathNameW(input, 0, NULL, NULL);
    if (capacity == 0 || capacity > 32768) return NULL;
    WCHAR *full = (WCHAR *)malloc((size_t)capacity * sizeof(*full));
    if (full == NULL) return NULL;
    DWORD length = GetFullPathNameW(input, capacity, full, NULL);
    if (length != 0 && length < capacity) return full;
    free(full);
    return NULL;
}

#endif
