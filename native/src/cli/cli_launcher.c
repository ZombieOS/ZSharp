#define _CRT_SECURE_NO_WARNINGS
#ifndef _WIN32
#define _GNU_SOURCE
#endif
#include "cli_launcher.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define DISPATCH "--zsharp-cli-v1"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <wchar.h>
#endif

#ifdef ZSHARP_CLI_STUB

/* The installer appends the absolute ZVM path and a character count to this
 * small console executable. Never search PATH or the caller's working directory
 * for the interpreter. Preserve the raw user argument tail without a shell. */
int main(void) {
    static WCHAR self[32768], runtime[32768], line[32768];
    DWORD length = GetModuleFileNameW(NULL, self, 32768);
    if (!length || length >= 32768) goto failed;
    FILE *file = _wfopen(self, L"rb");
    if (!file) goto failed;
    uint32_t n;
    int ok = !fseek(file, -(long)sizeof(n), SEEK_END) && fread(&n, sizeof(n), 1, file) == 1 &&
             n && n < 32768 && !fseek(file, -(long)(n * sizeof(WCHAR) + sizeof(n)), SEEK_END) &&
             fread(runtime, sizeof(WCHAR), n, file) == n;
    fclose(file);
    if (!ok || !((runtime[1] == ':' && runtime[2] == '\\') ||
                 (runtime[0] == '\\' && runtime[1] == '\\'))) goto failed;
    const WCHAR *tail = GetCommandLineW();
    int quoted = 0;
    while (*tail && (quoted || (*tail != ' ' && *tail != '\t'))) {
        if (*tail == '"') quoted = !quoted;
        ++tail;
    }
    if (length + n + wcslen(tail) + 32 >= 32768) goto failed;
    if (swprintf(line, 32768, L"\"%ls\" --zsharp-cli-v1 \"%ls\"%ls", runtime, self, tail) < 0)
        goto failed;
    STARTUPINFOW si = {0};
    PROCESS_INFORMATION pi;
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessW(runtime, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) goto failed;
    CloseHandle(pi.hThread);
    DWORD status = 1;
    ok = WaitForSingleObject(pi.hProcess, INFINITE) == WAIT_OBJECT_0 &&
         GetExitCodeProcess(pi.hProcess, &status);
    CloseHandle(pi.hProcess);
    if (ok) return (int)status;
failed:
    fputs("Z# command could not start its installed runtime.\n", stderr);
    return 1;
}

#else

#include "language/hash.h"
#include "projects/settings.h"
#include <fcntl.h>
#include <sys/stat.h>

#ifdef _WIN32
#include "cli_launcher_stub.h"
#include <direct.h>
#include <io.h>
#define EXT ".exe"
#define MKDIR(path) _mkdir(path)
#define RMDIR(path) _rmdir(path)
#else
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#define EXT ""
#define MKDIR(path) mkdir(path, 0700)
#define RMDIR(path) rmdir(path)
#endif

enum { PATH_MISSING, PATH_FILE, PATH_DIR, PATH_OTHER };

/* The initial conflict check is advisory. Claim each file atomically even on
 * Windows runtimes where fopen does not support the C11 'x' modifier. */
static FILE *create_file(const char *path) {
#ifdef _WIN32
    int fd = _open(path, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return NULL;
    FILE *out = _fdopen(fd, "wb");
    if (!out) _close(fd);
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return NULL;
    FILE *out = fdopen(fd, "wb");
    if (!out) close(fd);
#endif
    if (!out) remove(path);
    return out;
}

static int kind(const char *path) {
#ifdef _WIN32
    DWORD a = GetFileAttributesA(path);
    if (a == INVALID_FILE_ATTRIBUTES) {
        DWORD code = GetLastError();
        return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ? PATH_MISSING : PATH_OTHER;
    }
    if (a & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) return PATH_OTHER;
    return a & FILE_ATTRIBUTE_DIRECTORY ? PATH_DIR : PATH_FILE;
#else
    struct stat s;
    if (lstat(path, &s)) return errno == ENOENT ? PATH_MISSING : PATH_OTHER;
    return S_ISREG(s.st_mode) ? PATH_FILE : S_ISDIR(s.st_mode) ? PATH_DIR : PATH_OTHER;
#endif
}

static int absolute(const char *path) {
#ifdef _WIN32
    return path && ((path[0] && path[1] == ':' && (path[2] == '\\' || path[2] == '/')) ||
                    (path[0] == '\\' && path[1] == '\\'));
#else
    return path && path[0] == '/';
#endif
}

static char *join(const char *dir, const char *name, const char *suffix) {
    size_t n = strlen(dir) + strlen(name) + strlen(suffix) + 2;
    char *path = malloc(n);
    if (path) snprintf(path, n, "%s/%s%s", dir, name, suffix);
    return path;
}

static char *base(char *path) {
    char *p = strrchr(path, '/');
#ifdef _WIN32
    char *q = strrchr(path, '\\');
    if (q && (!p || q > p)) p = q;
#endif
    return p ? p + 1 : path;
}

static char *runtime_path(void) {
    char *path = malloc(32768);
    if (!path) return NULL;
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, path, 32768);
    if (n > 0 && n < 32768) return path;
#elif defined(__APPLE__)
    uint32_t size = 32768;
    if (!_NSGetExecutablePath(path, &size)) {
        char *resolved = realpath(path, NULL);
        free(path);
        return resolved;
    }
#else
    ssize_t n = readlink("/proc/self/exe", path, 32767);
    if (n > 0 && n < 32767) { path[n] = 0; return path; }
#endif
    free(path);
    return NULL;
}

typedef struct {
    char *runtime, *dir, *alias, *storage, *package, *owner;
} Registration;

static void release(Registration *r) {
    free(r->runtime); free(r->dir); free(r->alias); free(r->storage);
    free(r->package); free(r->owner);
}

static int locations(Registration *r, const char *command, const char *alias) {
    const char *bin = getenv("ZSHARP_CLI_BIN");
    if (!zsharp_console_command_valid(command)) return 0;
    r->runtime = runtime_path();
    if (!r->runtime) return 0;
    if (alias || !bin || !*bin) {
        r->dir = strdup(alias ? alias : r->runtime);
        if (!r->dir || !absolute(r->dir)) return 0;
        char *name = base(r->dir);
        if (name == r->dir) return 0;
        name[-1] = 0;
        if (!*r->dir) strcpy(r->dir, "/");
    } else {
        if (!absolute(bin)) return 0;
        r->dir = strdup(bin);
    }
    if (!r->dir) return 0;
    char folder[ZSHARP_CONSOLE_COMMAND_MAX + 20];
    snprintf(folder, sizeof(folder), ".zsharp-cli-%s", command);
    r->alias = join(r->dir, command, EXT);
    r->storage = join(r->dir, folder, "");
    if (!r->alias || !r->storage) return 0;
    r->package = join(r->storage, "app.zapp", "");
    r->owner = join(r->storage, "owner", "");
    return r->package && r->owner;
}

static int on_path(const char *command) {
    const char *p = getenv("PATH");
#ifdef _WIN32
    const char separator = ';';
    const char *ext[] = {"", ".exe", ".cmd", ".bat", ".com", ".ps1", NULL};
#else
    const char separator = ':';
    const char *ext[] = {"", NULL};
#endif
    while (p) {
        const char *end = strchr(p, separator);
        size_t length = end ? (size_t)(end - p) : strlen(p);
#ifdef _WIN32
        if (length >= 2 && *p == '"' && p[length - 1] == '"') { ++p; length -= 2; }
#endif
        size_t cap = length + strlen(command) + 12;
        char *candidate = malloc(cap);
        if (!candidate) return 1;
        for (size_t i = 0; ext[i]; ++i) {
            snprintf(candidate, cap, "%.*s/%s%s", length ? (int)length : 1, length ? p : ".", command, ext[i]);
#ifdef _WIN32
            DWORD a = GetFileAttributesA(candidate);
            int exists = a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
#else
            struct stat st;
            int exists = !access(candidate, X_OK) && !stat(candidate, &st) && S_ISREG(st.st_mode);
#endif
            if (exists) { free(candidate); return 1; }
        }
        free(candidate);
        p = end ? end + 1 : NULL;
    }
    return 0;
}

#ifndef _WIN32
static int shell_quote(FILE *out, const char *text) {
    if (fputc('\'', out) == EOF) return 0;
    for (; *text; ++text) {
        if (*text == '\'') {
            if (fputs("'\\''", out) == EOF) return 0;
        } else if (fputc(*text, out) == EOF) return 0;
    }
    return fputc('\'', out) != EOF;
}
#endif

static int write_launcher(FILE *out, const Registration *r) {
#ifdef _WIN32
    WCHAR path[32768];
    DWORD len = GetModuleFileNameW(NULL, path, 32768);
    (void)r;
    return len && len < 32768 &&
        fwrite(zsharp_cli_stub, 1, sizeof(zsharp_cli_stub), out) == sizeof(zsharp_cli_stub) &&
        fwrite(path, sizeof(*path), len, out) == len && fwrite(&len, sizeof(len), 1, out) == 1;
#else
    return fputs("#!/bin/sh\nexec ", out) != EOF && shell_quote(out, r->runtime) &&
        fputs(" " DISPATCH " ", out) != EOF && shell_quote(out, r->alias) &&
        fputs(" \"$@\"\n", out) != EOF && !fchmod(fileno(out), 0700);
#endif
}

static int copy_package(FILE *out, const char *source) {
    FILE *in = fopen(source, "rb");
    if (!in) return 0;
    unsigned char buffer[32768];
    size_t n;
    int ok = 1;
    while ((n = fread(buffer, 1, sizeof(buffer), in))) {
        if (fwrite(buffer, 1, n, out) != n) { ok = 0; break; }
    }
    if (ferror(in)) ok = 0;
    fclose(in);
    return ok;
}

static int digest(const char *path, char *out) {
    unsigned char hash[ZSHARP_SHA256_SIZE];
    if (kind(path) != PATH_FILE || !zsharp_sha256_file(path, hash)) return 0;
    zsharp_hash_hex(hash, out);
    return 1;
}

static int valid_pid(const char *pid) {
    return pid && *pid && !pid[strspn(pid, "abcdefghijklmnopqrstuvwxyz0123456789_")];
}

static int owned(const Registration *r, const char *command, char *pid, char *package_hash) {
    if (kind(r->dir) != PATH_DIR || kind(r->storage) != PATH_DIR || kind(r->owner) != PATH_FILE)
        return 0;
    FILE *file = fopen(r->owner, "rb");
    if (!file) return 0;
    char alias_hash[65], actual[65], name[ZSHARP_CONSOLE_COMMAND_MAX + 1];
    int valid = fscanf(file, "ZSharpCLI1 %64s %255s %64s %64s", name, pid, alias_hash, package_hash) == 4 &&
                fgetc(file) == '\n' && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    return valid && !strcmp(name, command) && valid_pid(pid) &&
        digest(r->alias, actual) && !strcmp(actual, alias_hash) &&
        digest(r->package, actual) && !strcmp(actual, package_hash);
}

int zsharp_cli_install(const char *command, const char *pid, const char *package_path,
                       char *error, size_t size) {
    Registration r = {0};
    char saved_pid[256], saved_hash[65], package_hash[65], alias_hash[65];
    unsigned char source_digest[ZSHARP_SHA256_SIZE];
    int ok = 0, folder = 0, package = 0, alias = 0, owner = 0;
    FILE *out;
    const char *why = "invalid command, PID or launcher directory";
    if (!valid_pid(pid) || strlen(pid) >= sizeof(saved_pid) || !locations(&r, command, NULL)) goto done;
    why = "cannot read the application package";
    if (!package_path || !zsharp_sha256_file(package_path, source_digest)) goto done;
    zsharp_hash_hex(source_digest, package_hash);
    why = "cannot create command directory";
    if (kind(r.dir) == PATH_MISSING && MKDIR(r.dir)) goto done;
    if (kind(r.dir) != PATH_DIR) goto done;
    why = "command already exists or is owned by another installation";
    if (kind(r.storage) != PATH_MISSING || kind(r.alias) != PATH_MISSING) {
        ok = owned(&r, command, saved_pid, saved_hash) && !strcmp(saved_pid, pid) &&
             !strcmp(saved_hash, package_hash);
        goto done;
    }
    why = "a command with this name is already on PATH";
    if (on_path(command)) goto done;
    why = "cannot create private command directory";
    if (MKDIR(r.storage)) goto done;
    folder = 1;
    why = "cannot save a private copy of the console package";
    if (!(out = create_file(r.package))) goto done;
    package = 1;
    int written = copy_package(out, package_path);
    if (fclose(out) || !written || !digest(r.package, saved_hash) || strcmp(package_hash, saved_hash)) goto done;
    why = "could not create the command launcher";
    if (!(out = create_file(r.alias))) goto done;
    alias = 1;
    written = write_launcher(out, &r);
    if (fclose(out) || !written || !digest(r.alias, alias_hash)) goto done;
    why = "could not register command ownership";
    if (!(out = create_file(r.owner))) goto done;
    owner = 1;
    written = fprintf(out, "ZSharpCLI1 %s %s %s %s\n", command, pid, alias_hash, package_hash);
    if (fclose(out) || written < 0) goto done;
    ok = 1;
done:
    if (!ok) {
        snprintf(error, size, "%s", why);
        if (owner) remove(r.owner);
        if (alias) remove(r.alias);
        if (package) remove(r.package);
        if (folder) RMDIR(r.storage);
    }
    release(&r);
    return ok;
}

int zsharp_cli_uninstall(const char *command, const char *pid, const char *package_path,
                         char *error, size_t size) {
    Registration r = {0};
    char registered[256], package_hash[65];
    int ok = 0;
    const char *why = "invalid command, PID or launcher directory";
    if (!valid_pid(pid) || !locations(&r, command, NULL)) goto done;
    if (kind(r.storage) == PATH_MISSING) { ok = 1; goto done; }
    why = "command installation changed or belongs to another project, leaving files untouched";
    if (!owned(&r, command, registered, package_hash) || strcmp(pid, registered)) goto done;
    char supplied_hash[65];
    why = "this is a different build, use the originally installed .zapp";
    if (!digest(package_path, supplied_hash) || strcmp(supplied_hash, package_hash)) goto done;
    why = "cannot remove the registered command";
    if (remove(r.alias) || remove(r.package) || remove(r.owner)) goto done;
    /* Never recursively delete this directory. Unrelated files remain intact. */
    RMDIR(r.storage);
    ok = 1;
done:
    if (!ok) snprintf(error, size, "%s", why);
    release(&r);
    return ok;
}

#ifdef _WIN32
int zsharp_cli_windows_args(int count, char ***result, char *error, size_t size) {
    *result = NULL;
    int n = 0;
    LPWSTR *wide = CommandLineToArgvW(GetCommandLineW(), &n);
    char **args = wide && count >= 0 && count < n ? calloc((size_t)count + 1, sizeof(*args)) : NULL;
    if (args) {
        for (int i = 0; i < count; ++i) {
            LPCWSTR input = wide[n - count + i];
            int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input, -1, NULL, 0, NULL, NULL);
            if (!bytes || !(args[i] = malloc((size_t)bytes)) ||
                !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, input, -1, args[i], bytes, NULL, NULL)) {
                for (int j = 0; j <= i; ++j) free(args[j]);
                free(args);
                args = NULL;
                break;
            }
        }
    }
    if (wide) LocalFree(wide);
    if (!args) { snprintf(error, size, "cannot decode command arguments as UTF-8"); return 0; }
    *result = args;
    return 1;
}
#endif

int zsharp_cli_launcher(int argc, char **argv,
    int (*launch)(const char *, const char *, const char *, int, const char *const *)) {
    if (argc < 2 || strcmp(argv[1], DISPATCH)) return -1;
    Registration r = {0};
    char pid[256], hash[65], name[ZSHARP_CONSOLE_COMMAND_MAX + 1];
    int result = 1;
    const char *filename = argc > 2 ? base(argv[2]) : "";
    size_t n = strlen(filename);
#ifdef _WIN32
    if (n < 5 || _stricmp(filename + n - 4, EXT)) goto invalid;
    n -= 4;
#endif
    if (!n || n >= sizeof(name)) goto invalid;
    memcpy(name, filename, n);
    name[n] = 0;
    if (!locations(&r, name, argv[2]) || !owned(&r, name, pid, hash)) goto invalid;
#ifdef _WIN32
    char **args = NULL;
    char error[128];
    if (!zsharp_cli_windows_args(argc - 3, &args, error, sizeof(error))) {
        fprintf(stderr, "%s\n", error);
        goto done;
    }
#else
    char **args = argv + 3;
#endif
    result = launch(r.package, pid, name, argc - 3, (const char *const *)args);
#ifdef _WIN32
    for (int i = 0; i < argc - 3; ++i) free(args[i]);
    free(args);
#endif
    goto done;
invalid:
    fputs("Z# command registration is missing or has changed.\n", stderr);
done:
    release(&r);
    return result;
}
#endif
