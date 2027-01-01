#define _CRT_SECURE_NO_WARNINGS
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#endif
#include "cli_fs.h"
#include "language/hash.h"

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

int zsharp_cli_valid_text(const char *s, size_t length) {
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
WCHAR *zsharp_cli_wide_path(const char *s) {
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
    if (cwd && !zsharp_cli_valid_text(cwd, strlen(cwd))) { free(cwd); cwd = NULL; }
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
    WCHAR *wide = zsharp_cli_wide_path(path);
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
    WCHAR *wide = zsharp_cli_wide_path(path);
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
    WCHAR *wide = zsharp_cli_wide_path(path);
    if (!wide) return 0;
    int ok = CreateDirectoryW(wide, NULL) != 0;
    DWORD code = GetLastError();
    free(wide);
    return ok || (code == ERROR_ALREADY_EXISTS && inspect(path, 1) == DIRECTORY_ITEM);
}

static FILE *open_text(const char *path, int writing) {
    WCHAR *wide = zsharp_cli_wide_path(path);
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
    if (!zsharp_cli_valid_text(buffer, len)) {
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

enum { BINARY_LIMIT = 16 * 1024 * 1024 };

/* Binary reads and appends require an existing regular file. Refuse links
 * in the final component at open time, including Windows reparse points. */
FILE *zsharp_cli_open_binary(const char *path, int append) {
#ifdef _WIN32
    if (strchr(path + root_length(path), ':')) return NULL;
    WCHAR *wide = zsharp_cli_wide_path(path);
    if (!wide) return NULL;
    HANDLE h = CreateFileW(wide, append ? FILE_APPEND_DATA | FILE_READ_ATTRIBUTES : GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    free(wide);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) != FILE_TYPE_DISK || !GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        CloseHandle(h);
        return NULL;
    }
    int fd = _open_osfhandle((intptr_t)h, _O_BINARY | _O_NOINHERIT |
                            (append ? _O_WRONLY : _O_RDONLY));
    if (fd < 0) { CloseHandle(h); return NULL; }
    FILE *file = _fdopen(fd, append ? "wb" : "rb");
    if (!file) _close(fd);
#else
    int fd = open(path, O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW |
                  (append ? O_WRONLY | O_APPEND : O_RDONLY));
    if (fd < 0) return NULL;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { close(fd); return NULL; }
    FILE *file = fdopen(fd, append ? "ab" : "rb");
    if (!file) close(fd);
#endif
    return file;
}

int zsharp_cli_read_hex(const char *cwd, const char *name, size_t offset, size_t count,
                        char **text, char *error, size_t size) {
    static const char digits[] = "0123456789abcdef";
    *text = NULL;
    if (!cwd || !name || !*name || !zsharp_cli_valid_text(name, strlen(name)) ||
        count > BINARY_LIMIT || offset > (uint64_t)INT64_MAX - count) {
        snprintf(error, size, "FS.readHex: expected a path, signed 64-bit file range and at most 16 MiB");
        return 0;
    }
    char *path = absolute(cwd, name);
    FILE *file = path ? zsharp_cli_open_binary(path, 0) : NULL;
    free(path);
    if (!file) {
        snprintf(error, size, "FS.readHex: cannot open regular file '%s'", name);
        return 0;
    }
#ifdef _WIN32
    int ok = _fseeki64(file, (int64_t)offset, SEEK_SET) == 0;
#else
    int ok = fseeko(file, (off_t)offset, SEEK_SET) == 0;
#endif
    char *hex = ok ? malloc(count * 2 + 1) : NULL;
    unsigned char block[8192];
    size_t used = 0;
    while (hex && used < count) {
        size_t bytes = count - used;
        if (bytes > sizeof(block)) bytes = sizeof(block);
        size_t n = fread(block, 1, bytes, file);
        for (size_t i = 0; i < n; ++i) {
            hex[2 * used] = digits[block[i] >> 4];
            hex[2 * used + 1] = digits[block[i] & 15];
            ++used;
        }
        if (n < bytes) { ok = feof(file) && !ferror(file); break; }
    }
    if (fclose(file) || !hex || !ok) {
        free(hex);
        snprintf(error, size, "FS.readHex: cannot read requested range from '%s'", name);
        return 0;
    }
    hex[2 * used] = 0;
    *text = hex;
    return 1;
}

static int file_checksum(const char *op, const char *path, char **out, char *error, size_t size) {
    FILE *file = zsharp_cli_open_binary(path, 0);
    if (!file) {
        snprintf(error, size, "%s: cannot open regular file '%s'", op, path);
        return 0;
    }
    int sha = !strcmp(op, "FS.sha256");
    ZSharpSha256 context;
    uint32_t crc = 0;
    unsigned char block[8192];
    if (sha) zsharp_sha256_init(&context);
    size_t count;
    while ((count = fread(block, 1, sizeof(block), file)) != 0) {
        if (sha) zsharp_sha256_update(&context, block, count);
        else crc = zsharp_crc32_update(crc, block, count);
    }
    int ok = feof(file) && !ferror(file);
    if (fclose(file) || !ok) {
        snprintf(error, size, "%s: cannot read '%s'", op, path);
        return 0;
    }
    *out = malloc(sha ? ZSHARP_SHA256_SIZE * 2 + 1 : 9);
    if (!*out) {
        snprintf(error, size, "%s: out of memory", op);
        return 0;
    }
    if (sha) {
        unsigned char digest[ZSHARP_SHA256_SIZE];
        zsharp_sha256_final(&context, digest);
        zsharp_hash_hex(digest, *out);
    } else snprintf(*out, 9, "%08x", (unsigned)crc);
    return 1;
}

static int nibble(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int write_and_close(FILE *file, const void *data, size_t length) {
    int ok = fwrite(data, 1, length, file) == length;
    return fclose(file) == 0 && ok;
}

/* Publish only a completely written sibling. Do not truncate the target
 * in place or fall back to a non-atomic copy when replacement fails. */
int zsharp_cli_replace(const char *path, ZSharpFileWriter writer, void *context) {
    size_t prefix = last_part(path, strlen(path), root_length(path));
    if (!path[prefix]) return 0;
    char *temp = malloc(prefix + 64);
    if (!temp) return 0;
    memcpy(temp, path, prefix);
    int ok = 0;
#ifdef _WIN32
    WCHAR *target = strchr(path + root_length(path), ':') ? NULL : zsharp_cli_wide_path(path);
    if (!target) { free(temp); return 0; }
    DWORD attrs = GetFileAttributesW(target);
    int exists = attrs != INVALID_FILE_ATTRIBUTES;
    if (exists ? !(attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT |
                             FILE_ATTRIBUTE_READONLY)) : GetLastError() == ERROR_FILE_NOT_FOUND) {
        for (unsigned i = 0; i < 64; ++i) {
            snprintf(temp + prefix, 64, ".zsharp-%lu-%lu-%u.tmp",
                     (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount(), i);
            WCHAR *wide = zsharp_cli_wide_path(temp);
            if (!wide) break;
            int fd = _wopen(wide, _O_BINARY | _O_NOINHERIT | _O_WRONLY | _O_CREAT | _O_EXCL,
                            _S_IREAD | _S_IWRITE);
            if (fd < 0) {
                int collision = errno == EEXIST;
                free(wide);
                if (collision) continue;
                break;
            }
            FILE *file = _fdopen(fd, "wb");
            if (!file) _close(fd);
            else {
                int ready = writer(file, context);
                if (!fclose(file) && ready)
                    ok = exists ? ReplaceFileW(target, wide, NULL, 0, NULL, NULL) != 0 :
                                  MoveFileExW(wide, target, 0) != 0;
            }
            if (!ok) DeleteFileW(wide);
            free(wide);
            break;
        }
    }
    free(target);
#else
    struct stat st;
    int exists = lstat(path, &st) == 0;
    if (exists ? S_ISREG(st.st_mode) && !access(path, W_OK) : errno == ENOENT) {
        strcpy(temp + prefix, ".zsharp-XXXXXX");
        int fd = mkstemp(temp);
        if (fd >= 0) {
            FILE *file = fcntl(fd, F_SETFD, FD_CLOEXEC) == 0 ? fdopen(fd, "wb") : NULL;
            if (!file) close(fd);
            else {
                int ready = writer(file, context) && !fflush(file) &&
                            (!exists || !fchmod(fd, st.st_mode & 0777));
                if (!fclose(file) && ready) ok = !rename(temp, path);
            }
            if (!ok) unlink(temp);
        }
    }
#endif
    free(temp);
    return ok;
}

typedef struct FileBytes { const void *data; size_t length; } FileBytes;

static int write_bytes(FILE *file, void *context) {
    const FileBytes *bytes = context;
    return fwrite(bytes->data, 1, bytes->length, file) == bytes->length;
}

static int write_contents(const char *op, const char *path, const char *contents,
                          char *error, size_t size) {
#ifdef _WIN32
    if (strchr(path + root_length(path), ':')) {
        snprintf(error, size, "%s: expected a regular file path", op);
        return 0;
    }
#endif
    size_t length = strlen(contents);
    unsigned char *decoded = NULL;
    if (strcmp(op, "FS.replaceText")) {
        if ((length & 1) || length / 2 > BINARY_LIMIT) {
            snprintf(error, size, "%s: expected hex byte pairs, at most 16 MiB decoded", op);
            return 0;
        }
        length /= 2;
        decoded = malloc(length ? length : 1);
        if (!decoded) { snprintf(error, size, "%s: out of memory", op); return 0; }
        for (size_t i = 0; i < length; ++i) {
            int a = nibble(contents[2 * i]), b = nibble(contents[2 * i + 1]);
            if (a < 0 || b < 0) {
                free(decoded);
                snprintf(error, size, "%s: invalid hex byte at offset %zu", op, i);
                return 0;
            }
            decoded[i] = (unsigned char)((a << 4) | b);
        }
    }
    const void *data = decoded ? (const void *)decoded : (const void *)contents;
    int ok;
    if (!strcmp(op, "FS.writeNewHex") || !strcmp(op, "FS.appendHex")) {
        FILE *file = !strcmp(op, "FS.appendHex") ? zsharp_cli_open_binary(path, 1) : open_text(path, 1);
        ok = file && write_and_close(file, data, length);
    } else {
        FileBytes bytes = {data, length};
        ok = zsharp_cli_replace(path, write_bytes, &bytes);
    }
    free(decoded);
    if (!ok) snprintf(error, size, "%s: cannot write regular file '%s'", op, path);
    return ok;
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
    if (!strcmp(op, "FS.sha256") || !strcmp(op, "FS.crc32"))
        return file_checksum(op, path, out, error, size);
    if (!strcmp(op, "FS.writeNewHex") || !strcmp(op, "FS.replaceHex") ||
        !strcmp(op, "FS.replaceText") || !strcmp(op, "FS.appendHex")) {
        if (!contents) { snprintf(error, size, "%s: missing contents", op); return 0; }
        return write_contents(op, path, contents, error, size);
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
    if (!op || !cwd || !a || !zsharp_cli_valid_text(a, strlen(a)) ||
        (b && !zsharp_cli_valid_text(b, strlen(b))) ||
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
