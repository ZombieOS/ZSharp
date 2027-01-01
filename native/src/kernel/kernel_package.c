#define _CRT_SECURE_NO_WARNINGS
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include "kernel_package.h"
#include "cli/cli_process.h"
#include "kernel.h"
#include "language/lexer.h"
#include "projects/settings.h"
#include "projects/package.h"
#include "zsharp.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#define KERNEL_SOURCE_LIMIT (4u * 1024u * 1024u)
#define KERNEL_SOURCE_TOTAL_LIMIT (16u * 1024u * 1024u)
#define KERNEL_SOURCE_COUNT_LIMIT 128

static char *kernel_copy(const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}

#ifdef _WIN32
static WCHAR *kernel_wide(const char *text) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    WCHAR *wide = length ? malloc((size_t)length * sizeof(WCHAR)) : NULL;
    if (wide && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, length)) {
        free(wide); return NULL;
    }
    return wide;
}
#endif

static FILE *kernel_open(const char *path, const char *mode) {
#ifdef _WIN32
    WCHAR *wide = kernel_wide(path);
    FILE *file = wide ? _wfopen(wide, mode[0] == 'r' ? L"rb" : L"wb") : NULL;
    free(wide);
    return file;
#else
    return fopen(path, mode);
#endif
}

static int kernel_file_exists(const char *path) {
    FILE *file = kernel_open(path, "rb");
    if (!file) return 0;
    fclose(file);
    return 1;
}

static int kernel_same_file(const char *left, const char *right) {
#ifdef _WIN32
    FILE *a = kernel_open(left, "rb"), *b = kernel_open(right, "rb");
    BY_HANDLE_FILE_INFORMATION ai, bi;
    int same = a && b &&
        GetFileInformationByHandle((HANDLE)_get_osfhandle(_fileno(a)), &ai) &&
        GetFileInformationByHandle((HANDLE)_get_osfhandle(_fileno(b)), &bi) &&
        ai.dwVolumeSerialNumber == bi.dwVolumeSerialNumber &&
        ai.nFileIndexHigh == bi.nFileIndexHigh && ai.nFileIndexLow == bi.nFileIndexLow;
    if (a) fclose(a);
    if (b) fclose(b);
    return same;
#else
    struct stat a, b;
    return !stat(left, &a) && !stat(right, &b) && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
#endif
}

static int kernel_version_compare(const uint32_t *left, const uint32_t *right) {
    size_t index;
    for (index = 0; index < ZSHARP_VERSION_PART_COUNT; ++index) {
        if (left[index] < right[index]) return -1;
        if (left[index] > right[index]) return 1;
    }
    return 0;
}

static int kernel_settings_profile(const char *source, const ZSharpSettings *settings) {
    static const char *const allowed[] = {
        "Project", "PID", "Version", "Authors", "Description", "ZSharp", "Dependencies"
    };
    static const uint32_t minimum[] = {1, 5, 0, 0};
    static const uint32_t current[] = {
        ZSHARP_VERSION_MAJOR, ZSHARP_VERSION_MINOR,
        ZSHARP_VERSION_PATCH, ZSHARP_VERSION_REVISION
    };
    ZSharpLexer lexer;
    ZSharpToken token;
    size_t index;
    unsigned depth = 0;
    if (kernel_version_compare(settings->zsharp_version, minimum) < 0) {
        fputs("kernel-settings: freestanding kernels require ZSharp: [1.5.0.0]: or newer\n", stderr);
        return 0;
    }
    if (kernel_version_compare(settings->zsharp_version, current) > 0) {
        fprintf(stderr, "kernel-settings: project requires ZSharp %u.%u.%u.%u, newer than this compiler %u.%u.%u.%u; upgrade the compiler\n",
                settings->zsharp_version[0], settings->zsharp_version[1], settings->zsharp_version[2], settings->zsharp_version[3],
                current[0], current[1], current[2], current[3]);
        return 0;
    }
    /* The full native parser has accepted this source already. Inspect only
     * top-level setting names, including hosted options explicitly set false
     * or empty, which are not all represented by presence flags in settings. */
    zsharp_lexer_init(&lexer, source);
    for (index = 0; index < 5; ++index) (void)zsharp_lexer_next(&lexer);
    while ((token = zsharp_lexer_next(&lexer)).type != ZTOKEN_EOF) {
        if (token.type == ZTOKEN_LEFT_PAREN || token.type == ZTOKEN_LEFT_BRACKET || token.type == ZTOKEN_LEFT_BRACE) {
            ++depth;
        } else if (token.type == ZTOKEN_RIGHT_PAREN || token.type == ZTOKEN_RIGHT_BRACKET || token.type == ZTOKEN_RIGHT_BRACE) {
            if (depth) --depth;
        } else if (!depth && token.type == ZTOKEN_IDENTIFIER) {
            int accepted = 0;
            for (index = 0; index < sizeof(allowed) / sizeof(*allowed); ++index) {
                if (zsharp_token_equals(&token, allowed[index])) { accepted = 1; break; }
            }
            if (!accepted) {
                fprintf(stderr, "kernel-settings:%u:%u: hosted setting '%.*s' is not supported by the freestanding kernel profile\n",
                        token.line, token.column, (int)token.length, token.start);
                return 0;
            }
            if (zsharp_token_equals(&token, "PID")) {
                ZSharpLexer lookahead = lexer;
                ZSharpToken value;
                (void)zsharp_lexer_next(&lookahead); /* colon */
                value = zsharp_lexer_next(&lookahead);
                if (value.type != ZTOKEN_STRING || value.length < 3) return 0;
                for (index = 1; index + 1 < value.length; ++index) {
                    unsigned char character = (unsigned char)value.start[index];
                    if ((character < 'a' || character > 'z') &&
                        (character < '0' || character > '9') && character != '_') {
                        fputs("kernel-settings: kernel PID must use lowercase ASCII letters, numbers, and underscores only\n", stderr);
                        return 0;
                    }
                }
            }
        }
    }
    return 1;
}

static void kernel_json_string(const char *value) {
    const unsigned char *at = (const unsigned char *)value;
    putchar('"');
    for (; *at; ++at) {
        if (*at == '"' || *at == '\\') { putchar('\\'); putchar(*at); }
        else if (*at < 32) printf("\\u%04x", (unsigned)*at);
        else putchar(*at);
    }
    putchar('"');
}

static void kernel_json_version(const uint32_t *version) {
    printf("[%u,%u,%u,%u]", version[0], version[1], version[2], version[3]);
}

static void kernel_settings_json(const ZSharpSettings *settings) {
    size_t index;
    fputs("{\"pid\":", stdout); kernel_json_string(settings->project_id);
    fputs(",\"name\":", stdout); kernel_json_string(settings->project_name);
    fputs(",\"version\":", stdout); kernel_json_version(settings->version);
    fputs(",\"zsharp\":", stdout); kernel_json_version(settings->zsharp_version);
    fputs(",\"dependencies\":[", stdout);
    for (index = 0; index < settings->dependency_count; ++index) {
        if (index) putchar(',');
        fputs("{\"pid\":", stdout); kernel_json_string(settings->dependencies[index].project_id);
        fputs(",\"version\":", stdout); kernel_json_version(settings->dependencies[index].version);
        putchar('}');
    }
    puts("]}");
}

static int kernel_settings_command(int argc, char **argv) {
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic = {0};
    char error[512] = {0};
    char *source;
    FILE *file;
    long length;
    int ok;
    if (argc != 3 && !(argc == 4 && strcmp(argv[3], "--json") == 0)) {
        fputs("kernel-settings: use 'zsharp kernel-settings <project.zsettings> [--json]'\n", stderr);
        return 2;
    }
    file = kernel_open(argv[2], "rb");
    if (!file) {
        fprintf(stderr, "kernel-settings: cannot read %s: %s\n", argv[2], strerror(errno));
        return 1;
    }
    if (fseek(file, 0, SEEK_END) || (length = ftell(file)) < 0 ||
        length > 1024 * 1024 || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        fputs("kernel-settings: cannot size settings or settings exceed the 1 MiB limit\n", stderr);
        return 1;
    }
    source = malloc((size_t)length + 1);
    if (!source) {
        fclose(file);
        fputs("kernel-settings: out of memory\n", stderr);
        return 1;
    }
    if (fread(source, 1, (size_t)length, file) != (size_t)length || ferror(file)) {
        fclose(file); free(source);
        fputs("kernel-settings: settings read failed\n", stderr);
        return 1;
    }
    fclose(file);
    if (memchr(source, '\0', (size_t)length)) {
        free(source);
        fputs("kernel-settings: settings contain a NUL byte\n", stderr);
        return 1;
    }
    source[length] = '\0';
    if (!zsharp_settings_parse_source(source, &settings, &diagnostic, error, sizeof(error))) {
        if (diagnostic.message[0])
            fprintf(stderr, "%s:%u:%u: kernel settings error: %s\n", argv[2], diagnostic.line, diagnostic.column, diagnostic.message);
        else fprintf(stderr, "kernel-settings: %s\n", error);
        free(source);
        return 1;
    }
    ok = kernel_settings_profile(source, &settings);
    if (ok) {
        if (argc == 4) kernel_settings_json(&settings);
        else printf("%s: freestanding kernel settings accepted (PID %s)\n", argv[2], settings.project_id);
    }
    zsharp_settings_free(&settings);
    free(source);
    return ok ? 0 : 1;
}

static int valid_module(const char *name) {
    int first = 1;
    const unsigned char *at = (const unsigned char *)name;
    if (!*at) return 0;
    for (; *at; ++at) {
        if (*at == '.') { if (first) return 0; first = 1; continue; }
        if ((*at >= 'A' && *at <= 'Z') || (*at >= 'a' && *at <= 'z') || *at == '_') first = 0;
        else if (!first && *at >= '0' && *at <= '9') { /* identifier continuation */ }
        else return 0;
    }
    return !first;
}

static int valid_package_id(const char *name) {
    const unsigned char *at = (const unsigned char *)name;
    if (!((*at >= 'a' && *at <= 'z') || *at == '_')) return 0;
    for (++at; *at; ++at)
        if (!((*at >= 'a' && *at <= 'z') || (*at >= '0' && *at <= '9') || *at == '_')) return 0;
    return 1;
}

static int valid_dependency_ids(const char *list) {
    const char *at = list;
    if (!*at) return 1;
    while (*at) {
        const char *end = strchr(at, ',');
        size_t length = end ? (size_t)(end - at) : strlen(at);
        char id[129];
        if (!length || length >= sizeof(id)) return 0;
        memcpy(id, at, length); id[length] = '\0';
        if (!valid_package_id(id)) return 0;
        if (!end) return 1;
        at = end + 1;
        if (!*at) return 0;
    }
    return 1;
}

static int kernel_emit_command(int argc, char **argv) {
    ZSharpKernelSource *sources = NULL;
    char *owned_sources[KERNEL_SOURCE_COUNT_LIMIT] = {0};
    char *packages[KERNEL_SOURCE_COUNT_LIMIT] = {0};
    const char *dependencies[KERNEL_SOURCE_COUNT_LIMIT] = {0};
    ZSharpDiagnostic diagnostic = {0};
    char *generated = NULL;
    size_t count = 0, total = 0, i, package_count = 0;
    int argument;
    int result = 1;
    FILE *output;
    if (argc < 5) {
        fputs("kernel-emit: use OUTPUT_C ENTRY [--kernel-package PID=DEPENDENCIES] [PID/]MODULE=SOURCE... (at most 128 sources)\n", stderr);
        return 2;
    }
    sources = calloc(KERNEL_SOURCE_COUNT_LIMIT, sizeof(*sources));
    if (!sources) goto memory_error;
    for (argument = 4; argument < argc; ++argument) {
        char *module;
        char *separator;
        FILE *file;
        long length;
        char *source;
        if (strcmp(argv[argument], "--kernel-package") == 0) {
            char *equals;
            size_t j;
            if (++argument >= argc || package_count >= KERNEL_SOURCE_COUNT_LIMIT) {
                fputs("kernel-emit: --kernel-package requires PID=DEPENDENCIES\n", stderr); goto cleanup;
            }
            packages[package_count] = kernel_copy(argv[argument]);
            if (!packages[package_count]) goto memory_error;
            equals = strchr(packages[package_count], '=');
            if (!equals) { ++package_count; fputs("kernel-emit: invalid package metadata\n", stderr); goto cleanup; }
            *equals++ = '\0'; dependencies[package_count] = equals;
            ++package_count;
            if ((*packages[package_count - 1] && !valid_package_id(packages[package_count - 1])) || !valid_dependency_ids(equals)) {
                fputs("kernel-emit: invalid package ID or dependency IDs\n", stderr); goto cleanup;
            }
            for (j = 0; j + 1 < package_count; ++j) if (!strcmp(packages[j], packages[package_count - 1])) {
                fputs("kernel-emit: duplicate package metadata\n", stderr); goto cleanup;
            }
            continue;
        }
        if (count >= KERNEL_SOURCE_COUNT_LIMIT) { fputs("kernel-emit: at most 128 sources\n", stderr); goto cleanup; }
        i = count++;
        module = kernel_copy(argv[argument]);
        if (!module) goto memory_error;
        owned_sources[i] = module;
        separator = strchr(module, '=');
        if (!separator) { fputs("kernel-emit: expected MODULE=SOURCE\n", stderr); goto cleanup; }
        *separator++ = '\0';
        {
            char *slash = strchr(module, '/');
            if (slash) {
                *slash++ = '\0';
                if (!valid_package_id(module)) { fputs("kernel-emit: invalid source package ID\n", stderr); goto cleanup; }
                sources[i].package_id = module;
                module = slash;
            }
        }
        sources[i].module_name = module;
        if (!valid_module(module) || !*separator) {
            fputs("kernel-emit: invalid module name or source path\n", stderr); goto cleanup;
        }
        sources[i].source_name = separator;
        file = kernel_open(separator, "rb");
        if (!file) { fprintf(stderr, "kernel-emit: cannot read %s: %s\n", separator, strerror(errno)); goto cleanup; }
        if (fseek(file, 0, SEEK_END) || (length = ftell(file)) < 0 ||
            (unsigned long)length > KERNEL_SOURCE_LIMIT ||
            total + (size_t)length > KERNEL_SOURCE_TOTAL_LIMIT || fseek(file, 0, SEEK_SET)) {
            fclose(file); fputs("kernel-emit: cannot size source or source limit exceeded (4 MiB/file, 16 MiB total)\n", stderr); goto cleanup;
        }
        source = malloc((size_t)length + 1);
        if (!source) { fclose(file); goto memory_error; }
        sources[i].source = source;
        if (fread(source, 1, (size_t)length, file) != (size_t)length || ferror(file)) {
            fclose(file); fputs("kernel-emit: source read failed\n", stderr); goto cleanup;
        }
        fclose(file);
        if (memchr(source, '\0', (size_t)length)) {
            fputs("kernel-emit: source contains a NUL byte\n", stderr); goto cleanup;
        }
        source[length] = '\0';
        total += (size_t)length;
    }
    if (!count) { fputs("kernel-emit: at least one source is required\n", stderr); goto cleanup; }
    for (i = 0; i < count; ++i) {
        size_t j;
        const char *pid = sources[i].package_id ? sources[i].package_id : "";
        for (j = 0; j < package_count; ++j) if (!strcmp(pid, packages[j])) break;
        if (j < package_count) sources[i].dependency_ids = dependencies[j];
        else if (*pid || package_count) { fputs("kernel-emit: source package lacks --kernel-package metadata\n", stderr); goto cleanup; }
    }
    if (!zsharp_kernel_emit_c(sources, count, strcmp(argv[3], "-") ? argv[3] : NULL, &generated, &diagnostic)) {
        fprintf(stderr, "kernel error:%u:%u: %s\n", diagnostic.line, diagnostic.column, diagnostic.message);
        goto cleanup;
    }
    for (i = 0; i < count; ++i) {
        if (kernel_same_file(argv[2], sources[i].source_name)) {
            fputs("kernel-emit: output must not refer to an input source file\n", stderr);
            goto cleanup;
        }
    }
    /* Compilation completes before opening output, preserving existing output
     * for all language errors. The package helper owns this staging path. */
    output = kernel_open(argv[2], "wb");
    if (!output) { fprintf(stderr, "kernel-emit: cannot write %s: %s\n", argv[2], strerror(errno)); goto cleanup; }
    {
        size_t length = strlen(generated);
        int failed = fwrite(generated, 1, length, output) != length;
        if (fclose(output)) failed = 1;
        if (failed) { fputs("kernel-emit: output write failed\n", stderr); goto cleanup; }
    }
    result = 0;
    goto cleanup;
memory_error:
    fputs("kernel-emit: out of memory\n", stderr);
cleanup:
    if (sources) for (i = 0; i < count; ++i) {
        free((void *)sources[i].source);
        free(owned_sources[i]);
    }
    for (i = 0; i < package_count; ++i) free(packages[i]);
    free(sources);
    free(generated);
    return result;
}

static char *kernel_executable(void) {
    char path[32768];
#ifdef _WIN32
    WCHAR wide[32768];
    DWORD length = GetModuleFileNameW(NULL, wide, 32768);
    if (!length || length >= 32768 || !WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, sizeof(path), NULL, NULL)) return NULL;
#elif defined(__linux__)
    ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length < 0 || (size_t)length >= sizeof(path) - 1) return NULL;
    path[length] = '\0';
#elif defined(__APPLE__)
    uint32_t length = sizeof(path);
    char *resolved;
    if (_NSGetExecutablePath(path, &length)) return NULL;
    resolved = realpath(path, NULL);
    return resolved;
#else
    return NULL;
#endif
    return kernel_copy(path);
}

static int kernel_run(const char *const *arguments) {
#ifdef _WIN32
    WCHAR *command = zsharp_windows_command(arguments);
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    DWORD code;
    memset(&startup, 0, sizeof(startup)); startup.cb = sizeof(startup);
    memset(&process, 0, sizeof(process));
    if (!command || !CreateProcessW(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process)) {
        free(command); fputs("kernel package: could not start Python 3; install Python or set ZSHARP_KERNEL_PYTHON to its executable\n", stderr); return 1;
    }
    free(command);
    WaitForSingleObject(process.hProcess, INFINITE);
    if (!GetExitCodeProcess(process.hProcess, &code)) code = 1;
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    return code > 255 ? 1 : (int)code;
#else
    int status;
    pid_t child = fork();
    if (child < 0) { perror("kernel package: fork"); return 1; }
    if (!child) {
        execvp(arguments[0], (char *const *)arguments);
        fputs("kernel package: could not start Python 3; install python3 or set ZSHARP_KERNEL_PYTHON to its executable\n", stderr);
        _exit(127);
    }
    while (waitpid(child, &status, 0) < 0) if (errno != EINTR) { perror("kernel package: wait"); return 1; }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
#endif
}

static int kernel_package_command(int argc, char **argv) {
    char *executable = kernel_executable(), *directory;
    char assets[32768], helper[32768], managed_python[32768];
    const char *python = getenv("ZSHARP_KERNEL_PYTHON");
    const char **arguments;
    size_t i;
    int result;
    int library = argc == 6 && !strcmp(argv[2], "pack") && !strcmp(argv[5], "--kernel");
    int efi = !strcmp(argv[2], "efi");
    if (efi && argc < 5) {
        fputs("error: use 'zsharp package efi <project> <filename> [--zig path]'\n", stderr);
        free(executable);
        return 2;
    }
    if (argc < 5) {
        fputs("error: use 'zsharp package iso <project> <filename> [--link-object file.o|lib.a]... [--cc compiler] [--host-cc compiler] [--xorriso path] [--wsl]' (.iso is added automatically; entry script is selected by Kernel.zkern)\n", stderr); free(executable); return 2;
    }
    for (int arg = 3; arg < argc; ++arg) {
        size_t key = strcspn(argv[arg], "=");
        if ((key == 8 && (!strncmp(argv[arg], "--zsharp", key) || !strncmp(argv[arg], "--assets", key))) ||
            (key == 9 && !strncmp(argv[arg], "--library", key)) ||
            (key == 5 && !strncmp(argv[arg], "--efi", key))) {
            fputs("kernel package: internal helper options cannot be overridden\n", stderr);
            free(executable);
            return 2;
        }
    }
    if (!executable) { fputs("kernel package: cannot locate this executable\n", stderr); return 1; }
    directory = kernel_copy(executable);
    if (!directory) { free(executable); return 1; }
    for (i = strlen(directory); i; --i) if (directory[i - 1] == '/' || directory[i - 1] == '\\') { directory[i - 1] = '\0'; break; }
    if (snprintf(assets, sizeof(assets), "%s/kernel", directory) >= (int)sizeof(assets) ||
        snprintf(helper, sizeof(helper), "%s/build_iso.py", assets) >= (int)sizeof(helper)) {
        free(directory); free(executable); return 1;
    }
    if (!kernel_file_exists(helper)) {
        if (snprintf(assets, sizeof(assets), "%s/interop/kernel", directory) >= (int)sizeof(assets) ||
            snprintf(helper, sizeof(helper), "%s/build_iso.py", assets) >= (int)sizeof(helper)) {
            free(directory); free(executable); return 1;
        }
    }
    if (!kernel_file_exists(helper)) {
        fputs("kernel package: kernel build assets are missing; install the matching Z# SDK assets\n", stderr);
        free(directory); free(executable); return 1;
    }
    if (!python || !*python) {
#ifdef _WIN32
        snprintf(managed_python, sizeof(managed_python), "%s/python/python.exe", directory);
        python = kernel_file_exists(managed_python) ? managed_python : "python";
#else
        snprintf(managed_python, sizeof(managed_python), "%s/python/bin/python3", directory);
        python = kernel_file_exists(managed_python) ? managed_python : "python3";
#endif
    }
    free(directory);
    arguments = calloc((size_t)argc + 6, sizeof(*arguments));
    if (!arguments) { free(executable); return 1; }
    arguments[0] = python; arguments[1] = helper;
    arguments[2] = "--zsharp"; arguments[3] = executable;
    arguments[4] = "--assets"; arguments[5] = assets;
    if (library) arguments[6] = "--library";
    if (efi) arguments[6] = "--efi";
    for (i = 3; i < (size_t)(argc - library); ++i) arguments[i + 3 + library + efi] = argv[i];
    result = kernel_run(arguments);
    free(arguments); free(executable);
    return result;
}

static int kernel_project_settings(const char *root) {
    char path[32768];
    char *arguments[] = {"zsharp", "kernel-settings", path, NULL};
    if (snprintf(path, sizeof(path), "%s/project.zsettings", root) >= (int)sizeof(path)) {
        fputs("kernel: project path is too long\n", stderr); return 1;
    }
    return kernel_settings_command(3, arguments);
}

static int kernel_dependencies_command(int argc, char **argv) {
    char error[1024] = {0};
    const char *store = NULL;
    if (argc == 5 && !strcmp(argv[3], "--store-url")) store = argv[4];
    else if (argc != 3) {
        fputs("kernel-dependencies: use PROJECT [--store-url HTTPS_URL]\n", stderr); return 2;
    }
    if (kernel_project_settings(argv[2])) return 1;
    if (!zsharp_package_prepare_kernel_dependencies(argv[2], store, error, sizeof(error))) {
        fprintf(stderr, "kernel-dependencies: %s\n", error); return 1;
    }
    return 0;
}

static int kernel_pack_command(int argc, char **argv) {
    char error[1024] = {0};
    if (argc != 4) { fputs("kernel-pack: use PROJECT OUTPUT.zpackage\n", stderr); return 2; }
    if (kernel_project_settings(argv[2])) return 1;
    if (!zsharp_package_create_kernel_source(argv[2], argv[3], error, sizeof(error))) {
        fprintf(stderr, "kernel-pack: %s\n", error); return 1;
    }
    return 0;
}

static int kernel_utf8_command(int argc, char **argv, int (*command)(int, char **)) {
#ifdef _WIN32
    int wide_count, result = 1;
    WCHAR **wide = CommandLineToArgvW(GetCommandLineW(), &wide_count);
    char **utf8 = NULL;
    int i;
    (void)argv;
    if (!wide || wide_count != argc) goto cleanup;
    utf8 = calloc((size_t)argc + 1, sizeof(*utf8));
    if (!utf8) goto cleanup;
    for (i = 0; i < argc; ++i) {
        int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, NULL, 0, NULL, NULL);
        utf8[i] = length ? malloc((size_t)length) : NULL;
        if (!utf8[i] || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, utf8[i], length, NULL, NULL)) goto cleanup;
    }
    result = command(argc, utf8);
cleanup:
    if (utf8) { for (i = 0; i < argc; ++i) free(utf8[i]); free(utf8); }
    if (wide) LocalFree(wide);
    return result;
#else
    return command(argc, argv);
#endif
}

int zsharp_kernel_emit_command(int argc, char **argv) {
    return kernel_utf8_command(argc, argv, kernel_emit_command);
}

int zsharp_kernel_package_command(int argc, char **argv) {
    return kernel_utf8_command(argc, argv, kernel_package_command);
}

int zsharp_kernel_settings_command(int argc, char **argv) {
    return kernel_utf8_command(argc, argv, kernel_settings_command);
}

int zsharp_kernel_dependencies_command(int argc, char **argv) {
    return kernel_utf8_command(argc, argv, kernel_dependencies_command);
}

int zsharp_kernel_pack_command(int argc, char **argv) {
    return kernel_utf8_command(argc, argv, kernel_pack_command);
}
