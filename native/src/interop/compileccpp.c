#define _CRT_SECURE_NO_WARNINGS

#include "compileccpp.h"
#include "compilekotlin.h"
#include "projects/project.h"
#include "android/quest_c_module.h"
#include "projects/zattributes.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#else
#include <dirent.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
extern char **environ;
#endif

#ifdef _WIN32
#define NATIVE_EXTENSION ".dll"
#elif defined(__APPLE__)
#define NATIVE_EXTENSION ".dylib"
#else
#define NATIVE_EXTENSION ".so"
#endif

typedef enum ModuleLanguage { MODULE_C, MODULE_CPP, MODULE_KOTLIN } ModuleLanguage;

typedef struct ModuleBuild {
    char *source;
    char *output;
    char *directory;
    char *staged;
    ModuleLanguage language;
} ModuleBuild;

static int path_separator(char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

static const char *path_name(const char *path) {
    const char *name = path;
    for (const char *cursor = path; *cursor != '\0'; cursor++) {
        if (path_separator(*cursor)) name = cursor + 1;
    }
    return name;
}

static char *file_with_name(const char *path, const char *name) {
    size_t parent = (size_t)(path_name(path) - path);
    size_t length = strlen(name) + 1;
    char *result = malloc(parent + length);
    if (result != NULL) {
        memcpy(result, path, parent);
        memcpy(result + parent, name, length);
    }
    return result;
}

static char *join_path(const char *folder, const char *name) {
    size_t folder_length = strlen(folder);
    size_t name_length = strlen(name);
    int needs_slash = folder_length != 0 && !path_separator(folder[folder_length - 1]);
    char *result = malloc(folder_length + needs_slash + name_length + 1);
    if (result != NULL) {
        memcpy(result, folder, folder_length);
        if (needs_slash) result[folder_length++] = '/';
        memcpy(result + folder_length, name, name_length + 1);
    }
    return result;
}

static char *canonical_path(const char *path) {
#ifdef _WIN32
    HANDLE file = CreateFileA(path, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFinalPathNameByHandleA(file, NULL, 0, FILE_NAME_NORMALIZED);
    char *result = size == 0 ? NULL : malloc((size_t)size + 1);
    if (result != NULL) {
        DWORD length = GetFinalPathNameByHandleA(file, result, size + 1, FILE_NAME_NORMALIZED);
        if (length == 0 || length > size) {
            free(result);
            result = NULL;
        }
    }
    CloseHandle(file);
    return result;
#else
    return realpath(path, NULL);
#endif
}

static int same_path_char(char first, char second) {
#ifdef _WIN32
    if (path_separator(first) && path_separator(second)) return 1;
    return tolower((unsigned char)first) == tolower((unsigned char)second);
#else
    return first == second;
#endif
}

static int inside_root(const char *root, const char *candidate) {
    size_t length = strlen(root);
    while (length != 0 && path_separator(root[length - 1])) length--;
    for (size_t index = 0; index < length; index++) {
        if (candidate[index] == '\0' || !same_path_char(root[index], candidate[index])) return 0;
    }
    return path_separator(candidate[length]) && candidate[length + 1] != '\0';
}

static int same_path(const char *first, const char *second) {
    for (; *first != '\0' && *second != '\0'; first++, second++) {
        if (!same_path_char(*first, *second)) return 0;
    }
    return *first == *second;
}

static int regular_file(const char *path) {
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat status;
    return stat(path, &status) == 0 && S_ISREG(status.st_mode);
#endif
}

static int safe_relative(const char *path) {
    if (path[0] == '\0' || path[0] == '/' || path[0] == '\\') return 0;
    const char *segment = path;
    for (const char *cursor = path; ; cursor++) {
        char c = *cursor;
        if (c == '/' || c == '\\' || c == '\0') {
            size_t length = (size_t)(cursor - segment);
            if (length == 0 || (length == 2 && segment[0] == '.' && segment[1] == '.')) return 0;
            if (c == '\0') return 1;
            segment = cursor + 1;
        } else if ((unsigned char)c < 32 || strchr(":<>|\"*?", c) != NULL) {
            return 0;
        }
    }
}

static int quest_source_name(const char *path, const char *extension) {
    int segment_start = 1;
    for (const char *cursor = path; cursor < extension; cursor++) {
        char letter = *cursor;
        if (segment_start && letter == '.' && path_separator(cursor[1])) {
            cursor++;
            continue;
        }
        if (!segment_start && path_separator(letter)) {
            segment_start = 1;
            continue;
        }
        if (!(letter == '_' || (letter >= 'a' && letter <= 'z') ||
              (letter >= 'A' && letter <= 'Z') ||
              (!segment_start && letter >= '0' && letter <= '9'))) return 0;
        segment_start = 0;
    }
    return !segment_start;
}

static int build_paths(ModuleBuild *build, const char *root, const char *canonical_root,
                       const char *relative, unsigned target, char *error, size_t error_size) {
    const char *module_suffix;
    const char *extension = strrchr(path_name(relative), '.');
    char *canonical = NULL;
    if (!safe_relative(relative)) {
        snprintf(error, error_size, "source path must be relative to the project: '%s'", relative);
        return 0;
    }
    if (extension != NULL && strcmp(extension, ".c") == 0) {
        build->language = MODULE_C;
        module_suffix = target == ZSHARP_BUILD_SXR ? ZSHARP_QUEST_C_MODULE_SUFFIX : ".zc" NATIVE_EXTENSION;
    } else if (extension != NULL &&
               (strcmp(extension, ".cpp") == 0 || strcmp(extension, ".cc") == 0 || strcmp(extension, ".cxx") == 0)) {
        build->language = MODULE_CPP;
        module_suffix = target == ZSHARP_BUILD_SXR ? ZSHARP_QUEST_CPP_MODULE_SUFFIX : ".zcpp" NATIVE_EXTENSION;
    } else if (target == ZSHARP_BUILD_SXR) {
        snprintf(error, error_size, "--target SXR accepts C (.c) and C++ (.cpp/.cc/.cxx) sources: '%s'", relative);
        return 0;
    } else if (extension != NULL && strcmp(extension, ".kt") == 0) {
        build->language = MODULE_KOTLIN;
        module_suffix = ".zkt" NATIVE_EXTENSION;
    } else {
        snprintf(error, error_size, "expected a C (.c), C++ (.cpp/.cc/.cxx), or Kotlin (.kt) source: '%s'; headers are included by source files", relative);
        return 0;
    }
    if (target == ZSHARP_BUILD_SXR && !quest_source_name(relative, extension)) {
        snprintf(error, error_size, "source path must use importable identifiers for SXR: '%s'", relative);
        return 0;
    }
    build->source = join_path(root, relative);
    if (build->source == NULL) goto memory;
    if (!regular_file(build->source)) {
        snprintf(error, error_size, "source file '%s' does not exist in the project", relative);
        return 0;
    }
    canonical = canonical_path(build->source);
    if (canonical == NULL || !inside_root(canonical_root, canonical)) {
        snprintf(error, error_size, "source file '%s' resolves outside the project or cannot be opened", relative);
        free(canonical);
        return 0;
    }

    /* Both the compilation and replacement operate beside the validated source. */
    free(build->source);
    build->source = canonical;
#ifdef _WIN32
    if (strncmp(canonical, "\\\\?\\UNC\\", 8) == 0) {
        memmove(canonical + 2, canonical + 8, strlen(canonical + 8) + 1);
    } else if (strncmp(canonical, "\\\\?\\", 4) == 0 &&
               canonical[4] != '\0' && canonical[5] == ':') {
        memmove(canonical, canonical + 4, strlen(canonical + 4) + 1);
    }
#endif
    extension = strrchr(path_name(build->source), '.');
    if (extension == NULL || extension == path_name(build->source)) {
        snprintf(error, error_size, "source file '%s' needs a name before its extension", relative);
        return 0;
    }
    size_t base = (size_t)(extension - build->source);
    size_t suffix_length = strlen(module_suffix) + 1;
    build->output = malloc(base + suffix_length);
    if (build->output == NULL) goto memory;
    memcpy(build->output, build->source, base);
    memcpy(build->output + base, module_suffix, suffix_length);
    return 1;

memory:
    snprintf(error, error_size, "out of memory preparing '%s'", relative);
    return 0;
}

#ifdef _WIN32
/* Build a CRT-compatible command line, preserving whitespace and quotes
 * inside individual arguments. */
static char *windows_command_line(const char *const *argv) {
    size_t capacity = 1;
    for (size_t index = 0; argv[index] != NULL; index++) {
        size_t length = strlen(argv[index]);
        if (length > (SIZE_MAX - capacity - 3) / 2) return NULL;
        capacity += length * 2 + 3;
    }
    char *result = malloc(capacity);
    if (result == NULL) return NULL;
    char *output = result;
    for (size_t index = 0; argv[index] != NULL; index++) {
        const char *cursor = argv[index];
        if (index != 0) *output++ = ' ';
        if (*cursor != '\0' && strpbrk(cursor, " \t\r\n\v\"") == NULL) {
            size_t length = strlen(cursor);
            memcpy(output, cursor, length);
            output += length;
            continue;
        }
        *output++ = '"';
        while (*cursor != '\0') {
            size_t slashes = 0;
            while (*cursor == '\\') { slashes++; cursor++; }
            if (*cursor == '\0' || *cursor == '"') slashes *= 2;
            memset(output, '\\', slashes);
            output += slashes;
            if (*cursor == '\0') break;
            if (*cursor == '"') *output++ = '\\';
            *output++ = *cursor++;
        }
        *output++ = '"';
    }
    if (output - result >= 32767) {
        free(result);
        return NULL;
    }
    *output = '\0';
    return result;
}

static char *windows_executable(const char *name) {
    if (name != path_name(name)) return regular_file(name) ? join_path("", name) : NULL;
    const char *search = getenv("PATH");
    DWORD required = SearchPathA(search != NULL ? search : "", name, ".exe", 0, NULL, NULL);
    char *resolved = required == 0 ? NULL : malloc(required);
    if (resolved != NULL) {
        DWORD length = SearchPathA(search != NULL ? search : "", name, ".exe", required, resolved, NULL);
        if (length == 0 || length >= required) {
            free(resolved);
            resolved = NULL;
        }
    }
    return resolved;
}

int zsharp_run_tool(const char *const *argv, const char *directory,
                    char *error, size_t error_size) {
    char *executable = windows_executable(argv[0]);
    if (executable == NULL) return -1;
    char *command = windows_command_line(argv);
    if (command == NULL) {
        snprintf(error, error_size, "command is too long or could not be prepared");
        free(executable);
        return -2;
    }
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process;
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    BOOL created = CreateProcessA(executable, command, NULL, NULL, TRUE, 0,
                                  NULL, directory, &startup, &process);
    DWORD process_error = GetLastError();
    free(command);
    free(executable);
    if (!created) {
        snprintf(error, error_size, "could not start '%s' (Windows error %lu)", argv[0], (unsigned long)process_error);
        return -2;
    }
    DWORD exit_code = 0;
    int finished = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                   GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (!finished || exit_code > INT_MAX) {
        snprintf(error, error_size, "could not complete '%s' (code %lu)", argv[0], (unsigned long)exit_code);
        return -2;
    }
    return (int)exit_code;
}
#else
int zsharp_run_tool(const char *const *argv, const char *directory,
                    char *error, size_t error_size) {
    if (directory != NULL) {
        snprintf(error, error_size, "setting the compiler working directory is unavailable on this platform");
        return -2;
    }
    pid_t process;
    int result = posix_spawnp(&process, argv[0], NULL, NULL, (char *const *)argv, environ);
    if (result == ENOENT) return -1;
    if (result != 0) {
        snprintf(error, error_size, "could not start '%s': %s", argv[0], strerror(result));
        return -2;
    }
    int status;
    do {
        result = waitpid(process, &status, 0) < 0 ? errno : 0;
    } while (result == EINTR);
    if (result != 0) {
        snprintf(error, error_size, "could not wait for '%s': %s", argv[0], strerror(result));
        return -2;
    }
    if (!WIFEXITED(status)) {
        snprintf(error, error_size, "'%s' was interrupted", argv[0]);
        return -2;
    }
    return WEXITSTATUS(status);
}
#endif

int zsharp_compile_ccpp_run_in(const char *const *argv, const char *directory,
                              char *error, size_t error_size) {
    int result = zsharp_run_tool(argv, directory, error, error_size);
    if (result == -1) return -1;
    if (result > 0) snprintf(error, error_size, "%s failed with exit code %d", argv[0], result);
    return result == 0;
}

int zsharp_compile_ccpp_run(const char *const *argv, char *error, size_t error_size) {
    return zsharp_compile_ccpp_run_in(argv, NULL, error, error_size);
}

static char *executable_directory(void) {
    char path[32768];
#ifdef _WIN32
    DWORD length = GetModuleFileNameA(NULL, path, sizeof(path));
    if (length == 0 || length >= sizeof(path)) return NULL;
#elif defined(__APPLE__)
    uint32_t available = sizeof(path);
    if (_NSGetExecutablePath(path, &available) != 0) return NULL;
#else
    ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length < 0) return NULL;
    path[length] = '\0';
#endif
    return file_with_name(path, "");
}

static char *include_folder(const char *executable_folder) {
    const char *configured = getenv("ZSHARP_INCLUDE_DIR");
    if (configured != NULL && configured[0] != '\0') return join_path("", configured);
    if (executable_folder == NULL) return NULL;
    const char *const relative[] = {"interop/include", "include", "../include"};
    for (size_t index = 0; index < sizeof(relative) / sizeof(relative[0]); index++) {
        char *dir = join_path(executable_folder, relative[index]);
        char *header = dir == NULL ? NULL : join_path(dir, "zsharp_interop.h");
        int found = header != NULL && regular_file(header);
        free(header);
        if (found) return dir;
        free(dir);
    }
    return NULL;
}

static char *create_stage(const char *output) {
#ifdef _WIN32
    for (unsigned index = 0; index < 1000; index++) {
        char name[80];
        snprintf(name, sizeof(name), ".zsharp-ccpp.install-%lu-%u", (unsigned long)GetCurrentProcessId(), index);
        char *directory = file_with_name(output, name);
        if (directory == NULL) return NULL;
        if (CreateDirectoryA(directory, NULL)) return directory;
        DWORD result = GetLastError();
        free(directory);
        if (result != ERROR_ALREADY_EXISTS) return NULL;
    }
    return NULL;
#else
    char *directory = file_with_name(output, ".zsharp-ccpp.install-XXXXXX");
    if (directory != NULL && mkdtemp(directory) == NULL) {
        free(directory);
        directory = NULL;
    }
    return directory;
#endif
}

static void cleanup_build(ModuleBuild *build) {
    if (build->staged != NULL) {
        remove(build->staged);
#ifdef _WIN32
        /* Windows linkers can emit sidecars with or without the Z# infix. */
        char *sidecar = join_path("", build->staged);
        if (sidecar != NULL) {
            for (int suffix_count = 0; suffix_count < 2; suffix_count++) {
                char *extension = strrchr(path_name(sidecar), '.');
                if (extension == NULL) break;
                memcpy(extension, ".lib", 5); remove(sidecar);
                memcpy(extension, ".exp", 5); remove(sidecar);
                memcpy(extension, ".pdb", 5); remove(sidecar);
                *extension = '\0';
            }
            free(sidecar);
        }
#endif
    }
    if (build->directory != NULL) {
#ifdef _WIN32
        _rmdir(build->directory);
#else
        rmdir(build->directory);
#endif
    }
    free(build->source);
    free(build->output);
    free(build->directory);
    free(build->staged);
}

static int compile_native(const ModuleBuild *build, const char *compiler, int zig,
                          const char *include, char *error, size_t error_size) {
    const char *arguments[12];
    size_t count = 0;
    arguments[count++] = compiler;
    if (zig) arguments[count++] = build->language == MODULE_CPP ? "c++" : "cc";
#ifdef __APPLE__
    arguments[count++] = "-dynamiclib";
#else
    arguments[count++] = "-shared";
#endif
#ifndef _WIN32
    arguments[count++] = "-fPIC";
#endif
    if (include != NULL) {
        arguments[count++] = "-I";
        arguments[count++] = include;
    }
    arguments[count++] = "-o";
    arguments[count++] = build->staged;
    arguments[count++] = build->source;
    arguments[count] = NULL;
    return zsharp_compile_ccpp_run(arguments, error, error_size);
}

static int compile_one(const ModuleBuild *build, const char *executable_folder,
                       const char *include, char *error, size_t error_size) {
    if (build->language == MODULE_KOTLIN)
        return zsharp_compile_kotlin(build->source, build->staged, error, error_size);
    int cpp = build->language == MODULE_CPP;
    const char *override_name = cpp ? "ZSHARP_CXX" : "ZSHARP_CC";
    const char *override = getenv(override_name);
    const char *zig = getenv("ZSHARP_ZIG");
    if (override != NULL && *override != '\0') {
        int result = compile_native(build, override, 0, include, error, error_size);
        if (result < 0) snprintf(error, error_size, "%s executable '%s' was not found", override_name, override);
        return result > 0;
    }
    if (zig != NULL && *zig != '\0') {
        int result = compile_native(build, zig, 1, include, error, error_size);
        if (result < 0) snprintf(error, error_size, "ZSHARP_ZIG executable '%s' was not found", zig);
        return result > 0;
    }
    const char *const c_compilers[] = {"clang", "cc", "gcc"};
    const char *const cpp_compilers[] = {"clang++", "c++", "g++"};
    const char *const *compilers = cpp ? cpp_compilers : c_compilers;
    for (size_t index = 0; index < sizeof(c_compilers) / sizeof(c_compilers[0]); index++) {
        int result = compile_native(build, compilers[index], 0, include, error, error_size);
        if (result >= 0) return result;
    }
    if (executable_folder != NULL) {
#ifdef _WIN32
        const char bundled_name[] = "zig.exe";
#else
        const char bundled_name[] = "zig";
#endif
        char *bundled_zig = join_path(executable_folder, bundled_name);
        int result = bundled_zig == NULL ? -1 :
                     compile_native(build, bundled_zig, 1, include, error, error_size);
        free(bundled_zig);
        if (result >= 0) return result;
    }
    int result = compile_native(build, "zig", 1, include, error, error_size);
    if (result < 0)
        snprintf(error, error_size, "no %s compiler found; install Clang or Zig or set %s", cpp ? "C++" : "C", override_name);
    return result > 0;
}

static int install_module(const ModuleBuild *build, char *error, size_t error_size) {
#ifdef _WIN32
    if (MoveFileExA(build->staged, build->output, MOVEFILE_REPLACE_EXISTING)) return 1;
    snprintf(error, error_size, "could not replace '%s' (Windows error %lu)",
             build->output, (unsigned long)GetLastError());
#else
    if (rename(build->staged, build->output) == 0) return 1;
    snprintf(error, error_size, "could not replace '%s': %s", build->output, strerror(errno));
#endif
    return 0;
}

static char *ndk_compiler(const char *ndk) {
    const char *const hosts[] = {
#ifdef _WIN32
        "windows-x86_64", "windows-arm64"
#elif defined(__APPLE__)
        "darwin-arm64", "darwin-x86_64"
#else
        "linux-arm64", "linux-aarch64", "linux-x86_64"
#endif
    };
    if (ndk == NULL || *ndk == '\0') return NULL;
    char *prebuilt = join_path(ndk, "toolchains/llvm/prebuilt");
    if (prebuilt == NULL) return NULL;
    char *compiler = NULL;
    for (size_t index = 0; index < sizeof(hosts) / sizeof(hosts[0]); index++) {
        char *host = join_path(prebuilt, hosts[index]);
        if (host == NULL) continue;
        char libc_path[96];
        snprintf(libc_path, sizeof(libc_path), "sysroot/usr/lib/aarch64-linux-android/%u/libc.so",
                 (unsigned)ZSHARP_QUEST_C_ANDROID_API);
        char *libc = join_path(host, libc_path);
        if (libc != NULL && regular_file(libc)) {
#ifdef _WIN32
            compiler = join_path(host, "bin/clang.exe");
#else
            compiler = join_path(host, "bin/clang");
#endif
        }
        free(libc);
        free(host);
        if (compiler != NULL && regular_file(compiler)) break;
        free(compiler);
        compiler = NULL;
    }
    free(prebuilt);
    return compiler;
}

static int newer_ndk(const char *candidate, const char *previous) {
    if (!isdigit((unsigned char)*candidate)) return 0;
    if (*previous == '\0') return 1;
    while (isdigit((unsigned char)*candidate) && isdigit((unsigned char)*previous)) {
        char *candidate_end, *previous_end;
        unsigned long candidate_part = strtoul(candidate, &candidate_end, 10);
        unsigned long previous_part = strtoul(previous, &previous_end, 10);
        if (candidate_part != previous_part) return candidate_part > previous_part;
        candidate = candidate_end;
        previous = previous_end;
        if (*candidate != '.' || *previous != '.') break;
        candidate++;
        previous++;
    }
    /* Prefer a stable version over its corresponding prerelease. */
    if (*candidate == '\0' || *previous == '\0')
        return *previous == '\0' ? *candidate == '.' : 1;
    return strcmp(candidate, previous) > 0;
}

static void consider_ndk(const char *versions, const char *version, char **latest,
                         char **compiler) {
    if (!newer_ndk(version, *latest == NULL ? "" : *latest)) return;
    char *ndk = join_path(versions, version);
    char *candidate = ndk_compiler(ndk);
    free(ndk);
    if (candidate == NULL) return;
    char *chosen = join_path("", version);
    if (chosen == NULL) {
        free(candidate);
        return;
    }
    free(*latest);
    free(*compiler);
    *latest = chosen;
    *compiler = candidate;
}

static char *sdk_compiler(const char *sdk) {
    if (sdk == NULL || *sdk == '\0') return NULL;
    char *versions = join_path(sdk, "ndk");
    char *compiler = NULL, *latest = NULL;
    if (versions == NULL) return NULL;
#ifdef _WIN32
    char *pattern = join_path(versions, "*");
    if (pattern != NULL) {
        WIN32_FIND_DATAA entry;
        HANDLE search = FindFirstFileA(pattern, &entry);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    consider_ndk(versions, entry.cFileName, &latest, &compiler);
            } while (FindNextFileA(search, &entry));
            FindClose(search);
        }
        free(pattern);
    }
#else
    DIR *directory = opendir(versions);
    if (directory != NULL) {
        struct dirent *entry;
        while ((entry = readdir(directory)) != NULL)
            consider_ndk(versions, entry->d_name, &latest, &compiler);
        closedir(directory);
    }
#endif
    free(latest);
    free(versions);
    if (compiler == NULL) {
        char *bundle = join_path(sdk, "ndk-bundle");
        compiler = ndk_compiler(bundle);
        free(bundle);
    }
    return compiler;
}

static char *quest_compiler(char *error, size_t error_size) {
    const char *const ndk_options[] = {"ZSHARP_ANDROID_NDK", "ANDROID_NDK_HOME", "ANDROID_NDK_ROOT"};
    for (size_t index = 0; index < sizeof(ndk_options) / sizeof(ndk_options[0]); index++) {
        const char *ndk = getenv(ndk_options[index]);
        if (ndk == NULL || *ndk == '\0') continue;
        char *compiler = ndk_compiler(ndk);
        if (compiler == NULL)
            snprintf(error, error_size, "%s does not point to an Android NDK with ARM64 support", ndk_options[index]);
        return compiler;
    }
    char *compiler = sdk_compiler(getenv("ANDROID_HOME"));
    if (compiler == NULL) compiler = sdk_compiler(getenv("ANDROID_SDK_ROOT"));
    if (compiler == NULL) {
#ifdef _WIN32
        const char *home = getenv("LOCALAPPDATA");
        const char *sdk_name = "Android/Sdk";
#elif defined(__APPLE__)
        const char *home = getenv("HOME");
        const char *sdk_name = "Library/Android/sdk";
#else
        const char *home = getenv("HOME");
        const char *sdk_name = "Android/Sdk";
#endif
        if (home != NULL && *home != '\0') {
            char *sdk = join_path(home, sdk_name);
            compiler = sdk_compiler(sdk);
            free(sdk);
        }
    }
    if (compiler == NULL)
        snprintf(error, error_size, "Android NDK not found for --target SXR; set ZSHARP_ANDROID_NDK to its directory");
    return compiler;
}

static int compile_quest(const ModuleBuild *build, const char *compiler,
                         const char *include, char *error, size_t error_size) {
    char target[64];
    snprintf(target, sizeof(target), "--target=aarch64-linux-android%u",
             (unsigned)ZSHARP_QUEST_C_ANDROID_API);
    const char *arguments[16];
    size_t count = 0;
    arguments[count++] = compiler;
    if (build->language == MODULE_CPP) {
        arguments[count++] = "--driver-mode=g++";
        arguments[count++] = "-static-libstdc++";
    }
    arguments[count++] = target;
    arguments[count++] = "-shared";
    arguments[count++] = "-fPIC";
    arguments[count++] = "-Wl,-z,max-page-size=16384";
    arguments[count++] = "-Wl,-z,common-page-size=16384";
    arguments[count++] = "-Wl,--no-undefined";
    if (include != NULL) {
        arguments[count++] = "-I";
        arguments[count++] = include;
    }
    arguments[count++] = "-o";
    arguments[count++] = build->staged;
    arguments[count++] = build->source;
    arguments[count] = NULL;
    int result = zsharp_compile_ccpp_run(arguments, error, error_size);
    if (result < 0) snprintf(error, error_size, "could not find Android NDK clang at '%s'", compiler);
    return result > 0;
}

int zsharp_compile_ccpp(const char *project_path, const char *source_list,
                        unsigned target, char *error, size_t error_size) {
    char *root = zsharp_project_find_root(project_path, error, error_size);
    if (root == NULL) return 0;
    char *canonical_root = canonical_path(root);
    char *files = join_path("", source_list);
    char *executable_folder = executable_directory();
    char *include = include_folder(executable_folder);
    char *android_clang = NULL;
    ModuleBuild *builds = NULL;
    size_t count = 0;
    int ok = 0;
    if (canonical_root == NULL) {
        snprintf(error, error_size, "could not resolve project '%s' for a native module build", root);
        goto done;
    }
    if (files == NULL) {
        snprintf(error, error_size, "out of memory preparing native modules");
        goto done;
    }

    for (char *current = files; current != NULL; ) {
        char *next = strchr(current, ',');
        if (next != NULL) *next++ = '\0';
        while (isspace((unsigned char)*current)) current++;
        char *end = current + strlen(current);
        while (end > current && isspace((unsigned char)end[-1])) *--end = '\0';
        if (*current == '\0') {
            snprintf(error, error_size, "expected a source file between commas");
            goto done;
        }
        ModuleBuild *resized = realloc(builds, (count + 1) * sizeof(*builds));
        if (resized == NULL) {
            snprintf(error, error_size, "out of memory preparing native modules");
            goto done;
        }
        builds = resized;
        ModuleBuild *build = &builds[count++];
        *build = (ModuleBuild){0};
        if (!build_paths(build, root, canonical_root, current, target, error, error_size)) goto done;
        for (size_t earlier = 0; earlier + 1 < count; earlier++) {
            if (same_path(builds[earlier].output, build->output)) {
                snprintf(error, error_size, "multiple sources would write '%s'", build->output);
                goto done;
            }
        }
        current = next;
    }
    if (target == ZSHARP_BUILD_SXR) {
        android_clang = quest_compiler(error, error_size);
        if (android_clang == NULL) goto done;
    }
    for (size_t index = 0; index < count; index++) {
        ModuleBuild *build = &builds[index];
        build->directory = create_stage(build->output);
        build->staged = build->directory == NULL ? NULL :
                        join_path(build->directory, path_name(build->output));
        if (build->staged == NULL) {
            snprintf(error, error_size, "could not stage the output next to '%s'", build->source);
            goto done;
        }
        if (!(android_clang != NULL
                ? compile_quest(build, android_clang, include, error, error_size)
                : compile_one(build, executable_folder, include, error, error_size))) goto done;
        if (!regular_file(build->staged)) {
            snprintf(error, error_size, "the compiler did not produce '%s'", path_name(build->output));
            goto done;
        }
    }
    for (size_t index = 0; index < count; index++) {
        if (!install_module(&builds[index], error, error_size)) goto done;
        printf("compiled %s\n", builds[index].output);
    }
    ok = 1;

done:
    for (size_t index = 0; index < count; index++) cleanup_build(&builds[index]);
    free(builds);
    free(executable_folder);
    free(include);
    free(android_clang);
    free(files);
    free(canonical_root);
    free(root);
    return ok;
}
