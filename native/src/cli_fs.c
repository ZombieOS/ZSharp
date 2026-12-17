#define _CRT_SECURE_NO_WARNINGS
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#endif
#include "cli_fs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <wchar.h>
#define SEP '\\'
#else
#include <unistd.h>
#define SEP '/'
#endif

static char *copy_part(const char *s, size_t length) {
    char *p = malloc(length + 1);
    if (p) {
        memcpy(p, s, length);
        p[length] = 0;
    }
    return p;
}

static int valid_text(const char *s, size_t length) {
    const unsigned char *p = (const unsigned char *)s, *end = p + length;
    while (p < end) {
        unsigned first = *p++;
        if (!first) return 0;
        if (first < 128) continue;
        if (first < 0xc2 || first > 0xf4) return 0;
        unsigned extra = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        if ((size_t)(end - p) < extra ||
            (first == 0xe0 && *p < 0xa0) || (first == 0xed && *p > 0x9f) ||
            (first == 0xf0 && *p < 0x90) || (first == 0xf4 && *p > 0x8f)) return 0;
        while (extra--) if ((*p++ & 0xc0) != 0x80) return 0;
    }
    return 1;
}

#ifdef _WIN32
static int drive(const char *s) {
    return ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z')) && s[1] == ':';
}

static char *utf8(const WCHAR *s) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, NULL, 0, NULL, NULL);
    char *p = n ? malloc((size_t)n) : NULL;
    if (p && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s, -1, p, n, NULL, NULL)) {
        free(p);
        p = NULL;
    }
    return p;
}

/* Strip the extended-length namespace for display and component comparison. */
static char *dos_path(WCHAR *s) {
    if (!_wcsnicmp(s, L"\\\\?\\UNC\\", 8)) {
        s[6] = L'\\';
        return utf8(s + 6);
    }
    return utf8(wcsncmp(s, L"\\\\?\\", 4) ? s : s + 4);
}

static WCHAR *wide_part(const char *s, size_t length) {
    if (length > INT_MAX) return NULL;
    WCHAR *p = malloc((length + 1) * sizeof(*p));
    if (!p) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, (int)length, p, (int)length);
    if (!n) { free(p); return NULL; }
    p[n] = 0;
    return p;
}

/* Only used after fully qualifying a drive path or UNC share and eliminating
 * dot components. The extended form keeps long paths usable with older hosts. */
static WCHAR *wide_path(const char *s) {
    int unc = s[0] == SEP && s[1] == SEP;
    const WCHAR *prefix = unc ? L"\\\\?\\UNC\\" : L"\\\\?\\";
    size_t skip = unc ? 8 : 4;
    if (unc) s += 2;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (!n || n > 32767 - (int)skip) { errno = EINVAL; return NULL; }
    WCHAR *p = malloc((skip + (size_t)n) * sizeof(*p));
    if (!p) return NULL;
    memcpy(p, prefix, skip * sizeof(*p));
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, p + skip, n)) {
        free(p);
        return NULL;
    }
    return p;
}
#endif

char *zsharp_cli_cwd(char *error, size_t error_size) {
    char *cwd = NULL;
#ifdef _WIN32
    DWORD size = GetCurrentDirectoryW(0, NULL);
    WCHAR *path = size ? malloc((size_t)size * sizeof(*path)) : NULL;
    if (path) {
        DWORD n = GetCurrentDirectoryW(size, path);
        if (n && n < size) cwd = dos_path(path);
        free(path);
    }
#else
    for (size_t size = 256; size <= SIZE_MAX / 2; size *= 2) {
        cwd = malloc(size);
        if (!cwd || getcwd(cwd, size)) break;
        int retry = errno == ERANGE;
        free(cwd);
        cwd = NULL;
        if (!retry) break;
    }
    if (cwd && !valid_text(cwd, strlen(cwd))) { free(cwd); cwd = NULL; }
#endif
    if (!cwd) snprintf(error, error_size, "CLI.cwd: cannot determine the caller's UTF-8 working directory");
    return cwd;
}

static size_t root_length(const char *s) {
#ifdef _WIN32
    if (drive(s)) return s[2] == SEP ? 3 : 2;
    if (s[0] == SEP && s[1] == SEP) {
        const char *server = strchr(s + 2, SEP);
        const char *share = server ? strchr(server + 1, SEP) : NULL;
        return share ? (size_t)(share - s + 1) : strlen(s);
    }
#endif
    return *s == SEP;
}

static size_t last_part(const char *s, size_t length, size_t root) {
    while (length > root && s[length - 1] != SEP) --length;
    return length;
}

static size_t parent_length(const char *s, size_t length, size_t root) {
    size_t start = last_part(s, length, root);
    return start > root ? start - 1 : root;
}

/* Work in UTF-8, splitting only on ASCII separators. Keep leading .. in
 * relative paths and never climb above a POSIX, drive or UNC share root. */
static char *normalize(const char *s) {
    size_t n = strlen(s);
    char *p = malloc(n + 3);
    if (!p) return NULL;
    memcpy(p, s, n + 1);
#ifdef _WIN32
    for (size_t i = 0; i < n; ++i) if (p[i] == '/') p[i] = SEP;
    if (!strncmp(p, "\\\\?\\", 4) || !strncmp(p, "\\\\.\\", 4)) {
        free(p);
        errno = EINVAL;
        return NULL;
    }
#endif
    size_t root = root_length(p), out = root, i = root;
#ifdef _WIN32
    if (root > 1 && p[0] == SEP && p[root - 1] != SEP) p[out++] = SEP;
    int rooted = root && p[out - 1] == SEP;
    if (rooted) root = out;
#else
    int rooted = root != 0;
#endif
    while (i < n) {
        if (p[i] == SEP) { ++i; continue; }
        size_t start = i;
        while (i < n && p[i] != SEP) ++i;
        size_t len = i - start;
        if (len == 1 && p[start] == '.') continue;
        if (len == 2 && p[start] == '.' && p[start + 1] == '.') {
            size_t last = last_part(p, out, root);
            if (out > root && !(out - last == 2 && !memcmp(p + last, "..", 2))) {
                out = last > root ? last - 1 : root;
                continue;
            }
            if (rooted) continue;
        }
        if (out > root) p[out++] = SEP;
        memmove(p + out, p + start, len);
        out += len;
    }
    if (!out) p[out++] = '.';
    p[out] = 0;
    return p;
}

static char *join(const char *base, const char *child) {
    size_t n = strlen(base), m = strlen(child);
    if (m > SIZE_MAX - n - 2) return NULL;
    char *s = malloc(n + m + 2);
    if (!s) return NULL;
    memcpy(s, base, n);
    if (n && s[n - 1] != SEP) s[n++] = SEP;
    memcpy(s + n, child, m + 1);
    char *result = normalize(s);
    free(s);
    return result;
}

static char *absolute(const char *cwd, const char *name) {
    char *s = normalize(name);
    if (!s) return NULL;
#ifdef _WIN32
    if (drive(s) && s[2] != SEP) {
        if (drive(cwd) && (s[0] | 32) == (cwd[0] | 32)) {
            char *result = join(cwd, s + 2);
            free(s);
            return result;
        }
        WCHAR *input = wide_part(s, strlen(s));
        free(s);
        if (!input) return NULL;
        DWORD n = GetFullPathNameW(input, 0, NULL, NULL);
        WCHAR *path = n ? malloc((size_t)n * sizeof(*path)) : NULL;
        DWORD copied = path ? GetFullPathNameW(input, n, path, NULL) : 0;
        char *result = copied && copied < n ? dos_path(path) : NULL;
        free(input);
        free(path);
        return result;
    }
    if (root_length(s) == 1) {
        char *root = copy_part(cwd, root_length(cwd));
        char *result = root ? join(root, s + 1) : NULL;
        free(root);
        free(s);
        return result;
    }
#endif
    if (root_length(s)) return s;
    char *result = join(cwd, s);
    free(s);
    return result;
}

static int same_component(const char *a, size_t n, const char *b, size_t m) {
    if (n == m && !memcmp(a, b, n)) return 1;
#ifdef _WIN32
    WCHAR *wa = wide_part(a, n), *wb = wide_part(b, m);
    int equal = wa && wb && CompareStringOrdinal(wa, -1, wb, -1, TRUE) == CSTR_EQUAL;
    free(wa);
    free(wb);
    return equal;
#else
    return 0;
#endif
}

static char *relative(const char *a, const char *b, int *inside) {
    size_t x = root_length(a), y = root_length(b);
    *inside = 0;
    if (!same_component(a, x, b, y)) {
        char *s = copy_part(b, strlen(b));
        if (s) for (char *p = s; *p; ++p) if (*p == SEP) *p = '/';
        return s;
    }
    a += x;
    b += y;
    while (*a && *b) {
        x = strcspn(a, (char[]){SEP, 0});
        y = strcspn(b, (char[]){SEP, 0});
        if (!same_component(a, x, b, y)) break;
        a += x;
        b += y;
        if (*a) ++a;
        if (*b) ++b;
    }
    *inside = !*a && *b;
    size_t up = *a != 0;
    for (; *a; ++a) if (*a == SEP) ++up;
    char *result = malloc(up * 3 + strlen(b) + 2);
    if (!result) return NULL;
    char *out = result;
    while (up) {
        *out++ = '.';
        *out++ = '.';
        if (--up || *b) *out++ = '/';
    }
    for (; *b; ++b) *out++ = *b == SEP ? '/' : *b;
    if (out == result) *out++ = '.';
    *out = 0;
    return result;
}

enum { MISSING, FILE_ITEM, DIRECTORY_ITEM, LINK_ITEM, IO_ERROR };

#ifdef _WIN32
static int missing_error(DWORD code) {
    return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ||
           code == ERROR_INVALID_DRIVE || code == ERROR_DIRECTORY;
}

static HANDLE open_path(const WCHAR *path, int follow) {
    return CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS |
                       (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), NULL);
}

static int inspect(const char *path, int follow) {
    WCHAR *wide = wide_path(path);
    if (!wide) return IO_ERROR;
    HANDLE handle = open_path(wide, follow);
    DWORD code = GetLastError();
    free(wide);
    if (handle == INVALID_HANDLE_VALUE) return missing_error(code) ? MISSING : IO_ERROR;
    FILE_ATTRIBUTE_TAG_INFO info;
    int ok = GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info));
    CloseHandle(handle);
    if (!ok) return IO_ERROR;
    if (!follow && (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        (info.ReparseTag == IO_REPARSE_TAG_SYMLINK || info.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT))
        return LINK_ITEM;
    return info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY ? DIRECTORY_ITEM : FILE_ITEM;
}

static char *resolve_existing(const char *path) {
    WCHAR *wide = wide_path(path);
    if (!wide) return NULL;
    HANDLE h = open_path(wide, 1);
    free(wide);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD n = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED);
    WCHAR *buf = n ? malloc((size_t)n * sizeof(*buf)) : NULL;
    DWORD len = buf ? GetFinalPathNameByHandleW(h, buf, n, FILE_NAME_NORMALIZED) : 0;
    CloseHandle(h);
    char *result = len && len < n ? dos_path(buf) : NULL;
    free(buf);
    return result;
}

static int make_directory(const char *path) {
    WCHAR *wide = wide_path(path);
    if (!wide) return 0;
    int ok = CreateDirectoryW(wide, NULL) != 0;
    DWORD code = GetLastError();
    free(wide);
    return ok || (code == ERROR_ALREADY_EXISTS && inspect(path, 1) == DIRECTORY_ITEM);
}

static FILE *open_text(const char *path, int writing) {
    WCHAR *wide = wide_path(path);
    if (!wide) return NULL;
    int fd = _wopen(wide, _O_BINARY | _O_NOINHERIT |
                    (writing ? _O_WRONLY | _O_CREAT | _O_EXCL : _O_RDONLY),
                    _S_IREAD | _S_IWRITE);
    free(wide);
    if (fd < 0) return NULL;
    FILE *f = _fdopen(fd, writing ? "wb" : "rb");
    if (!f) _close(fd);
    return f;
}
#else
static int inspect(const char *path, int follow) {
    struct stat st;
    if ((follow ? stat(path, &st) : lstat(path, &st)) < 0)
        return errno == ENOENT || errno == ENOTDIR ? MISSING : IO_ERROR;
    if (S_ISLNK(st.st_mode)) return LINK_ITEM;
    return S_ISDIR(st.st_mode) ? DIRECTORY_ITEM : FILE_ITEM;
}

static char *resolve_existing(const char *path) {
    return realpath(path, NULL);
}

static int make_directory(const char *path) {
    return !mkdir(path, 0777) || (errno == EEXIST && inspect(path, 1) == DIRECTORY_ITEM);
}

static FILE *open_text(const char *path, int writing) {
    int fd = open(path, O_CLOEXEC | (writing ? O_WRONLY | O_CREAT | O_EXCL :
                                    O_RDONLY | O_NONBLOCK), 0666);
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        errno = EINVAL;
        return NULL;
    }
    FILE *f = fdopen(fd, writing ? "wb" : "rb");
    if (!f) close(fd);
    return f;
}
#endif

/* Resolve the longest existing prefix. Never treat a broken link, access
 * failure or non-directory as an absent folder below an otherwise safe parent. */
static char *canonical(const char *path) {
    size_t n = strlen(path), root = root_length(path);
    char *prefix = copy_part(path, n), *result = NULL;
    if (!prefix) return NULL;
    for (;;) {
        int kind = inspect(prefix, 0);
        if (kind != MISSING) {
            if (kind == IO_ERROR || (path[n] && inspect(prefix, 1) != DIRECTORY_ITEM)) break;
            char *resolved = resolve_existing(prefix);
            if (!resolved) break;
            const char *tail = path + n;
            while (*tail == SEP) ++tail;
            result = join(resolved, tail);
            free(resolved);
            break;
        }
        if (n <= root) break;
        n = parent_length(prefix, n, root);
        prefix[n] = 0;
    }
    free(prefix);
    return result;
}

static int make_directories(char *path) {
    size_t root = root_length(path);
    if (!path[root]) return inspect(path, 1) == DIRECTORY_ITEM;
    for (char *p = path + root; ; ++p) {
        if (*p && *p != SEP) continue;
        char saved = *p;
        *p = 0;
        int ok = make_directory(path);
        *p = saved;
        if (!ok || !saved) return ok;
    }
}

static int read_text(FILE *f, char **output, char *error, size_t size) {
    enum { LIMIT = 16 * 1024 * 1024 };
    long n;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0 || fseek(f, 0, SEEK_SET)) {
        snprintf(error, size, "FS.readText: cannot determine file size");
        return 0;
    }
    if (n > LIMIT) {
        snprintf(error, size, "FS.readText: file exceeds 16 MiB");
        return 0;
    }
    size_t len = (size_t)n;
    char *buffer = malloc(len + 1);
    if (!buffer) {
        snprintf(error, size, "FS.readText: out of memory");
        return 0;
    }
    if (fread(buffer, 1, len, f) != len || fgetc(f) != EOF || ferror(f)) {
        free(buffer);
        snprintf(error, size, "FS.readText: read failed or file changed");
        return 0;
    }
    if (!valid_text(buffer, len)) {
        free(buffer);
        snprintf(error, size, "FS.readText: invalid UTF-8 or embedded NUL");
        return 0;
    }
    if (len >= 3 && !memcmp(buffer, "\xef\xbb\xbf", 3)) {
        len -= 3;
        memmove(buffer, buffer + 3, len);
    }
    buffer[len] = 0;
    *output = buffer;
    return 1;
}

static int file_operation(const char *op, char *path, const char *contents,
                          char **out, int *status, char *error, size_t size) {
    if (!strcmp(op, "FS.exists") || !strcmp(op, "FS.isLink")) {
        int follow = !strcmp(op, "FS.exists");
        int kind = inspect(path, follow);
        if (kind != IO_ERROR) {
            *status = follow ? kind != MISSING : kind == LINK_ITEM;
            return 1;
        }
        snprintf(error, size, "%s: cannot inspect '%s'", op, path);
        return 0;
    }
    if (!strcmp(op, "FS.makeDirectories")) {
        if (make_directories(path)) return 1;
        snprintf(error, size, "%s: cannot create directory '%s'", op, path);
        return 0;
    }
    int writing = !strcmp(op, "FS.writeNew");
    if (!writing && strcmp(op, "FS.readText")) {
        snprintf(error, size, "Unknown CLI operation '%s'", op);
        return 0;
    }
    FILE *f = open_text(path, writing);
    if (!f) {
        snprintf(error, size, "%s: %s '%s'", op, strerror(errno), path);
        return 0;
    }
    int ok;
    if (writing) {
        size_t length = strlen(contents);
        ok = fwrite(contents, 1, length, f) == length;
    } else ok = read_text(f, out, error, size);
    if (fclose(f) || (!ok && writing)) {
        free(*out);
        *out = NULL;
        snprintf(error, size, "%s: I/O error for '%s'", op, path);
        return 0;
    }
    return ok;
}

int zsharp_cli_fs(const char *op, const char *cwd, const char *a, const char *b,
                  char **text, int *status, char *error, size_t error_size) {
    *text = NULL;
    *status = 0;
    if (!op || !cwd || !a || !valid_text(a, strlen(a)) || (b && !valid_text(b, strlen(b))) ||
        (!b && (!strcmp(op, "Path.join") || !strcmp(op, "Path.inside") ||
                !strcmp(op, "Path.relative") || !strcmp(op, "FS.writeNew")))) {
        snprintf(error, error_size, "CLI path operations require valid UTF-8 text");
        return 0;
    }
    if (!strcmp(op, "Path.parent") || !strcmp(op, "Path.name")) {
        char *path = normalize(a);
        if (path) {
            size_t n = strlen(path), root = root_length(path);
            if (!strcmp(op, "Path.name")) {
                size_t start = last_part(path, n, root);
                *text = copy_part(path + start, n - start);
                free(path);
            } else {
                size_t parent = parent_length(path, n, root);
                if (parent) path[parent] = 0;
                else { path[0] = '.'; path[1] = 0; }
                *text = path;
            }
        }
    } else if (!strcmp(op, "Path.join")) {
        char *child = normalize(b);
        if (child && root_length(child)) {
            free(child);
            snprintf(error, error_size, "Path.join: expected a relative child path");
            return 0;
        }
        if (child) *text = join(a, child);
        free(child);
    } else if (!strcmp(op, "Path.absolute")) {
        *text = absolute(cwd, a);
    } else if (!strcmp(op, "Path.relative") || !strcmp(op, "Path.inside")) {
        int inside = !strcmp(op, "Path.inside");
        char *left = absolute(cwd, a), *right = absolute(cwd, b);
        if (inside && left && right) {
            char *resolved_a = canonical(left), *resolved_b = canonical(right);
            free(left);
            free(right);
            left = resolved_a;
            right = resolved_b;
        }
        if (left && right) *text = relative(left, right, status);
        free(left);
        free(right);
        if (inside) {
            free(*text);
            *text = NULL;
            return 1;
        }
    } else {
        if (!*a) {
            if (!strcmp(op, "FS.exists") || !strcmp(op, "FS.isLink")) return 1;
            snprintf(error, error_size, "%s: expected a nonempty path", op);
            return 0;
        }
        char *path = absolute(cwd, a);
        if (path) {
            int ok = file_operation(op, path, b, text, status, error, error_size);
            free(path);
            return ok;
        }
    }
    if (*text) return 1;
    snprintf(error, error_size, "%s: invalid path or out of memory", op);
    return 0;
}
