#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#else
#define WIN32_LEAN_AND_MEAN
#endif
#define _CRT_SECURE_NO_WARNINGS

#include "compilekotlin.h"
#include "compileccpp.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

#if defined(_M_ARM64) || defined(__aarch64__) || defined(__arm64__)
#define KOTLIN_ARM64 1
#else
#define KOTLIN_ARM64 0
#endif

#ifdef _WIN32
#define KOTLIN_SUFFIX ".dll"
#define KOTLIN_TARGET (KOTLIN_ARM64 ? "mingw_arm64" : "mingw_x64")
#elif defined(__APPLE__)
#define KOTLIN_SUFFIX ".dylib"
#define KOTLIN_TARGET (KOTLIN_ARM64 ? "macos_arm64" : "macos_x64")
#else
#define KOTLIN_SUFFIX ".so"
#define KOTLIN_TARGET (KOTLIN_ARM64 ? "linux_arm64" : "linux_x64")
#endif

static char *join_path(const char *left, const char *right) {
    size_t length = strlen(left) + strlen(right) + 2;
    char *path = malloc(length);
    if (path != NULL) snprintf(path, length, "%s/%s", left, right);
    return path;
}

static char *create_stage(const char *output_path, char *error, size_t error_size) {
    const char *slash = strrchr(output_path, '/');
#ifdef _WIN32
    const char *backslash = strrchr(output_path, '\\');
    if (backslash != NULL && (slash == NULL || backslash > slash)) slash = backslash;
#endif
    size_t parent_length = slash == NULL ? 1 : (size_t)(slash - output_path);
    size_t length = parent_length + 96;
    char *path = malloc(length);
    if (path == NULL) {
        snprintf(error, error_size, "out of memory while staging Kotlin output");
        return NULL;
    }
    memcpy(path, slash == NULL ? "." : output_path, parent_length);
#ifdef _WIN32
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        snprintf(path + parent_length, length - parent_length,
                 "/.install-kotlin-%lu-%llu-%u",
                 (unsigned long)GetCurrentProcessId(),
                 (unsigned long long)GetTickCount64(), attempt);
        if (CreateDirectoryA(path, NULL)) return path;
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    snprintf(error, error_size, "could not stage Kotlin output (Windows error %lu)",
             (unsigned long)GetLastError());
#else
    snprintf(path + parent_length, length - parent_length, "/.install-kotlin-XXXXXX");
    if (mkdtemp(path) != NULL) return path;
    snprintf(error, error_size, "could not stage Kotlin output: %s", strerror(errno));
#endif
    free(path);
    return NULL;
}

static void remove_stage(const char *stage) {
#ifdef _WIN32
    char *pattern = join_path(stage, "*");
    if (pattern != NULL) {
        WIN32_FIND_DATAA entry;
        HANDLE search = FindFirstFileA(pattern, &entry);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                char *path = join_path(stage, entry.cFileName);
                if (path != NULL) DeleteFileA(path);
                free(path);
            } while (FindNextFileA(search, &entry));
            FindClose(search);
        }
        free(pattern);
    }
    RemoveDirectoryA(stage);
#else
    DIR *directory = opendir(stage);
    if (directory != NULL) {
        struct dirent *entry;
        while ((entry = readdir(directory)) != NULL) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            char *path = join_path(stage, entry->d_name);
            if (path != NULL) unlink(path);
            free(path);
        }
        closedir(directory);
    }
    rmdir(stage);
#endif
}

static int regular_output(const char *path) {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA info;
    return GetFileAttributesExA(path, GetFileExInfoStandard, &info) &&
           !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
           (info.nFileSizeHigh != 0 || info.nFileSizeLow != 0);
#else
    struct stat info;
    return lstat(path, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0;
#endif
}

#ifdef _WIN32
static int write_option(FILE *file, const char *value) {
    if (fputc('"', file) == EOF) return 0;
    for (; *value != '\0'; value++) {
        /* Forward slashes avoid a second level of path escaping in argfiles. */
        if (*value == '"' && fputc('\\', file) == EOF) return 0;
        if (fputc(*value == '\\' ? '/' : *value, file) == EOF) return 0;
    }
    return fputs("\"\n", file) != EOF;
}

static int batch_on_path(const char *name) {
    DWORD length = GetEnvironmentVariableA("PATH", NULL, 0);
    char *path = length > 0 ? malloc(length) : NULL;
    int found = 0;
    if (path != NULL) {
        DWORD copied = GetEnvironmentVariableA("PATH", path, length);
        if (copied > 0 && copied < length)
            found = SearchPathA(path, name, NULL, 0, NULL, NULL) != 0;
        free(path);
    }
    return found;
}

static int run_batch_compiler(const char *const *options, const char *stage,
                              char *error, size_t error_size) {
    /* cmd only sees an installed compiler basename and a fixed ASCII filename.
     * Project-controlled paths go directly to Kotlin's argument-file reader. */
    const char *candidates[] = {"kotlinc-native.bat", "konanc.bat",
                                "kotlinc-native.cmd", "konanc.cmd"};
    const char *compiler = NULL;
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (batch_on_path(candidates[i])) {
            compiler = candidates[i];
            break;
        }
    }
    if (compiler == NULL) return -1;
    char *option_file = join_path(stage, "options.txt");
    FILE *file = option_file == NULL ? NULL : fopen(option_file, "wb");
    free(option_file);
    if (file == NULL) {
        snprintf(error, error_size, "could not stage Kotlin compiler options");
        return 0;
    }
    int written = 1;
    for (size_t i = 0; written && options[i] != NULL; i++)
        written = write_option(file, options[i]);
    if (fclose(file) != 0 || !written) {
        snprintf(error, error_size, "could not write Kotlin compiler options");
        return 0;
    }
    char command[32768];
    UINT length = GetSystemDirectoryA(command, sizeof(command));
    if (length == 0 || length >= sizeof(command) - sizeof("\\cmd.exe")) {
        snprintf(error, error_size, "could not find the Windows command interpreter");
        return 0;
    }
    memcpy(command + length, "\\cmd.exe", sizeof("\\cmd.exe"));
    const char *argv[] = {command, "/d", "/v:off", "/c", compiler, "@options.txt", NULL};
    return zsharp_compile_ccpp_run_in(argv, stage, error, error_size);
}
#endif

int zsharp_compile_kotlin(const char *source_path, const char *output_path,
                          char *error, size_t error_size) {
    char *stage = create_stage(output_path, error, error_size);
    if (stage == NULL) return 0;
    char *base = join_path(stage, "module");
    char *plain = join_path(stage, "module" KOTLIN_SUFFIX);
    char *prefixed = join_path(stage, "libmodule" KOTLIN_SUFFIX);
    int ok = 0;
    if (base == NULL || plain == NULL || prefixed == NULL) {
        snprintf(error, error_size, "out of memory while staging Kotlin output");
        goto done;
    }
    const char *argv[] = {
#ifdef _WIN32
        "kotlinc-native.exe",
#else
        "kotlinc-native",
#endif
        "-target", KOTLIN_TARGET, "-produce", "dynamic", "-o", base, source_path, NULL
    };
    int result = zsharp_compile_ccpp_run(argv, error, error_size);
    if (result < 0) {
#ifdef _WIN32
        argv[0] = "konanc.exe";
#else
        argv[0] = "konanc";
#endif
        result = zsharp_compile_ccpp_run(argv, error, error_size);
    }
#ifdef _WIN32
    if (result < 0) result = run_batch_compiler(argv + 1, stage, error, error_size);
#endif
    if (result <= 0) {
        if (result < 0)
            snprintf(error, error_size,
                     "Kotlin/Native compiler was not found; add kotlinc-native to PATH");
        goto done;
    }
    const char *output = regular_output(plain) ? plain : prefixed;
    if (!regular_output(output)) {
        snprintf(error, error_size, "Kotlin compiler did not produce a %s library",
                 KOTLIN_SUFFIX);
        goto done;
    }
#ifdef _WIN32
    ok = MoveFileExA(output, output_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok) snprintf(error, error_size, "could not publish Kotlin library (Windows error %lu)",
                      (unsigned long)GetLastError());
#else
    ok = rename(output, output_path) == 0;
    if (!ok) snprintf(error, error_size, "could not publish Kotlin library: %s", strerror(errno));
#endif
done:
    free(base);
    free(plain);
    free(prefixed);
    remove_stage(stage);
    free(stage);
    if (ok && error_size != 0) error[0] = '\0';
    return ok;
}
