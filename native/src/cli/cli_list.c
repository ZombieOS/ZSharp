#ifndef _WIN32
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "cli_list.h"
#include "cli_fs.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#endif

typedef struct {
    char **names;
    size_t count, capacity;
} Listing;

static char *append_name(Listing *list, size_t bytes) {
    if (list->count == list->capacity) {
        size_t next = list->capacity ? list->capacity * 2 : 32;
        if (next < list->capacity || next > SIZE_MAX / sizeof(char *)) return NULL;
        char **names = realloc(list->names, next * sizeof(char *));
        if (!names) return NULL;
        list->names = names;
        list->capacity = next;
    }
    char *name = malloc(bytes + 1);
    if (!name) return NULL;
    name[bytes] = 0;
    list->names[list->count++] = name;
    return name;
}

static int compare_names(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

#ifdef _WIN32
/* Hold checked ancestor handles without FILE_SHARE_DELETE until the final
 * directory opens. Reject name surrogates (links and junctions) while
 * allowing ordinary cloud-backed directories such as OneDrive. */
static HANDLE open_directory(const char *path) {
    WCHAR *wide = zsharp_cli_wide_path(path);
    if (!wide) return INVALID_HANDLE_VALUE;
    HANDLE result = INVALID_HANDLE_VALUE;
    size_t count = 0;
    HANDLE *held = calloc(wcslen(wide) + 1, sizeof(*held));
    if (!held) goto done;
    WCHAR *part = wide + 4; /* Skip \\?\ */
    if (wcsncmp(part, L"UNC\\", 4) == 0) {
        part = wcschr(part + 4, L'\\');
        if (!part) goto done;
        part = wcschr(part + 1, L'\\');
        if (!part) goto done;
    } else {
        if (!part[0] || part[1] != L':' || part[2] != L'\\') goto done;
        part += 2;
    }
    ++part;
    for (;;) {
        WCHAR *end = wcschr(part, L'\\');
        if (end) *end = 0;
        HANDLE handle = CreateFileW(wide, end ? FILE_READ_ATTRIBUTES : FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                    FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (handle == INVALID_HANDLE_VALUE) break;
        FILE_ATTRIBUTE_TAG_INFO info;
        if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info)) ||
            !(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(info.ReparseTag))) {
            CloseHandle(handle);
            break;
        }
        if (!end) { result = handle; break; }
        held[count++] = handle;
        *end = L'\\';
        part = end + 1;
    }
done:
    while (count) CloseHandle(held[--count]);
    free(held);
    free(wide);
    return result;
}

static const char *enumerate(const char *path, Listing *list) {
    HANDLE dir = open_directory(path);
    if (dir == INVALID_HANDLE_VALUE) return "cannot open directory without following links";
    const DWORD size = 64 * 1024;
    unsigned char *buffer = malloc(size);
    const char *failure = "out of memory";
    if (!buffer) goto done;
    for (;;) {
        if (!GetFileInformationByHandleEx(dir, FileIdBothDirectoryInfo, buffer, size)) {
            failure = GetLastError() == ERROR_NO_MORE_FILES ? NULL : "cannot read directory";
            break;
        }
        FILE_ID_BOTH_DIR_INFO *entry = (FILE_ID_BOTH_DIR_INFO *)buffer;
        for (;;) {
            const WCHAR *name = entry->FileName;
            int units = (int)(entry->FileNameLength / sizeof(WCHAR));
            if (!(units == 1 && name[0] == L'.') && !(units == 2 && name[0] == L'.' && name[1] == L'.')) {
                int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, units, NULL, 0, NULL, NULL);
                if (!n) { failure = "invalid Unicode filename"; goto done; }
                char *out = append_name(list, (size_t)n);
                if (!out) goto done;
                if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, units, out, n, NULL, NULL)) {
                    failure = "cannot convert filename to UTF-8";
                    goto done;
                }
            }
            if (!entry->NextEntryOffset) break;
            entry = (FILE_ID_BOTH_DIR_INFO *)((unsigned char *)entry + entry->NextEntryOffset);
        }
    }
done:
    free(buffer);
    CloseHandle(dir);
    return failure;
}

#else
/* Each next component is opened relative to an already checked descriptor.
 * No stat-then-open window, including for intermediate directory links. */
static DIR *open_directory(const char *path) {
    if (path[0] != '/') return NULL;
    char *parts = strdup(path + 1);
    if (!parts) return NULL;
    const int flags = O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int search = O_RDONLY;
#ifdef O_PATH
    search = O_PATH;
#elif defined(O_SEARCH)
    search = O_SEARCH;
#endif
    int fd = open("/", flags | (*parts ? search : O_RDONLY));
    char *part = parts;
    while (fd >= 0 && *part) {
        char *end = strchr(part, '/');
        if (end) *end = 0;
        int next = openat(fd, part, flags | (end ? search : O_RDONLY));
        close(fd);
        fd = next;
        if (!end) break;
        part = end + 1;
    }
    free(parts);
    if (fd < 0) return NULL;
    DIR *dir = fdopendir(fd);
    if (!dir) close(fd);
    return dir;
}

static const char *enumerate(const char *path, Listing *list) {
    DIR *dir = open_directory(path);
    if (!dir) return "cannot open directory without following links";
    const char *failure = NULL;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno) failure = "cannot read directory";
            break;
        }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        size_t n = strlen(name);
        if (!zsharp_cli_valid_text(name, n)) { failure = "filename is not valid UTF-8"; break; }
        char *out = append_name(list, n);
        if (!out) { failure = "out of memory"; break; }
        memcpy(out, name, n);
    }
    closedir(dir);
    return failure;
}
#endif

int zsharp_cli_list(const char *absolute_path, char ***names, size_t *count,
                    char *error, size_t error_size) {
    Listing list = {0};
    *names = NULL;
    *count = 0;
    const char *failure = enumerate(absolute_path, &list);
    if (failure) {
        for (size_t i = 0; i < list.count; ++i) free(list.names[i]);
        free(list.names);
        snprintf(error, error_size, "FS.list: %s", failure);
        return 0;
    }
    if (list.count > 1) qsort(list.names, list.count, sizeof(char *), compare_names);
    *names = list.names;
    *count = list.count;
    return 1;
}
