#include "vm.h"

#include "zsharp.h"
#include "zsharp_cpp.h"
#include "zsharp_c.h"
#include "language/decimal.h"
#include "game/game_model.h"
#include "game/game_addons.h"
#include "language/lexer.h"
#include "game/game_runtime.h"
#include "language/time_api.h"
#include "language/system_ops.h"
#include "desktop/hardware_stats.h"
#if !defined(ZSHARP_PLAYER_ONLY) && !defined(__ANDROID__)
#include "cli/cli_fs.h"
#include "cli/cli_process.h"
#include "cli/cli_list.h"
#endif
#include "media/audio_api.h"
#include "media/speech_api.h"
#include "media/speech_input.h"
#include "desktop/desktop_api.h"
#include "interop/interop_process.h"
#include "interop/interop_embedded.h"
#include "interop/rype_module.h"
#include "interop/interop_script.h"
#include "language/hash.h"
#include "projects/project.h"
#include "network/multiplayer.h"
#include "web/web_ops.h"
#ifdef ZSHARP_NATIVE_WEB
#include "web/web_env.h"
#include "web/web_data.h"
#include "web/web_server.h"
#endif
#ifdef ZSHARP_PLAYER_ONLY
#include "android/player_runtime.h"
#endif
#include "desktop/updater.h"
#include "window/window.h"
#include "window/window_style.h"
#include "cli/terminal.h"
#include "quickjs.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"

#include <errno.h>
#include <math.h>
#include <limits.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <fcntl.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#define ZSHARP_MAX_CALL_DEPTH 256

#ifdef _WIN32
static int extract_python_archive(const char *archive, const char *destination) {
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process = {0};
    char tar[MAX_PATH];
    char command[4800];
    DWORD exit_code = 1;
    UINT length = GetSystemDirectoryA(tar, sizeof(tar));
    if (!length || length > sizeof(tar) - sizeof("\\tar.exe")) return 0;
    memcpy(tar + length, "\\tar.exe", sizeof("\\tar.exe"));
    if (snprintf(command, sizeof(command), "\"%s\" -xzf \"%s\" -C \"%s\"",
                 tar, archive, destination) >= (int)sizeof(command)) return 0;
    startup.cb = sizeof(startup);
    if (!CreateProcessA(tar, command, NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &startup, &process)) return 0;
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return exit_code == 0;
}
#else
static int extract_python_archive(const char *archive, const char *destination) {
    int status;
    pid_t child = fork();
    pid_t waited;
    if (child < 0) return 0;
    if (child == 0) {
        execlp("tar", "tar", "-xzf", archive, "-C", destination, (char *)NULL);
        _exit(127);
    }
    do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
    return waited == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

typedef struct RuntimeValue {
    ZSharpValueType type;
    int32_t number;
    const char *number_text;
    const char *text;
    ZSharpVariable *array;
    struct RuntimeObject *object;
} RuntimeValue;

typedef struct LocalValue {
    const char *name;
    RuntimeValue value;
} LocalValue;

typedef struct RuntimeField {
    const char *name;
    ZSharpValueType type;
    ZSharpVariable *definition;
    RuntimeValue value;
    int is_json_object;
    int json_omitted;
} RuntimeField;

typedef struct RuntimeObject {
    ZSharpRoom *room;
    RuntimeField *fields;
    size_t field_count;
    const char *foreign_language;
    const char *foreign_module;
    const char *foreign_ref;
    int foreign_released;
} RuntimeObject;

typedef struct RuntimeTextBlock {
    struct RuntimeTextBlock *previous;
    size_t used;
    size_t capacity;
    char bytes[];
} RuntimeTextBlock;

typedef struct RuntimeHeap {
    RuntimeTextBlock *text_block;
    /* Large buffers and smaller buffers already referenced by a waiting task. */
    char **texts;
    size_t text_count;
    ZSharpVariable **arrays;
    size_t array_count;
    RuntimeObject **objects;
    size_t object_count;
} RuntimeHeap;

typedef struct RuntimeModule {
    char *source_path;
    char *project_root;
    ZSharpProgram *program;
    int objects_initialized;
} RuntimeModule;

typedef struct RuntimeForeignScope {
    char *owner_root;
    char *module;
    char *resolved_root;
    char *local_module;
    char *packaged_library;
    int quest_cpp;
} RuntimeForeignScope;

typedef struct RuntimeSpeechService {
    char *root;
    ZSharpSpeechService *service;
} RuntimeSpeechService;

typedef struct RuntimeModuleCache {
    ZSharpConsole *console;
#ifdef ZSHARP_NATIVE_WEB
    ZSharpWebServer *web_server;
    ZSharpWebServer **shared_server;
    ZSharpWebRequest *web_request;
    ZSharpWebData *web_data;
    struct WebDispatch *web_dispatch;
#endif
    RuntimeModule *modules;
    size_t module_count;
    RuntimeForeignScope *foreign_scopes;
    size_t foreign_scope_count;
    const ZSharpWindowRuntime *window_runtime;
    const ZSharpWindowEntry *windows;
    size_t window_count;
    const ZSharpWindowRuntime *window_audio_runtime;
    int window_audio_on_main;
    const ZSharpActivePlacement *placement;
    ZSharpSettings callback_settings;
    int callback_settings_loaded;
    struct RuntimeNativeService *services;
    size_t service_count;
    int pumping_services;
    struct RuntimeNetworkService *network;
    size_t network_count;
    uint64_t network_poll;
    ZSharpMultiplayer *multiplayer;
    int headless;
    char multiplayer_sender[32];
    struct WindowTaskYield *window_yield;
    RuntimeSpeechService *speech;
    size_t speech_count;
    struct InteropVMState *interop;
    struct RuntimeModuleCache *interop_owner;
    ZSharpEmbeddedInterop *shared_modules;
    struct RuntimeModuleCache *service_owner;
    ZSharpHardwareStats *hardware;
    struct DesktopEvents *desktop_events;
#ifdef _WIN32
    HANDLE delay_timer;
#endif
} RuntimeModuleCache;

/* Only synchronized resources with application lifetime (hardware sampler
 * and Rust/RYPE libraries) use this owner across requests. */
static RuntimeModuleCache *runtime_service_owner(RuntimeModuleCache *cache) {
    if (cache->service_owner) return cache->service_owner;
    return cache->interop_owner ? cache->interop_owner : cache;
}

#ifdef _WIN32
static SRWLOCK multiplayer_lock = SRWLOCK_INIT;
#define LOCK_MULTIPLAYER() AcquireSRWLockExclusive(&multiplayer_lock)
#define UNLOCK_MULTIPLAYER() ReleaseSRWLockExclusive(&multiplayer_lock)
#else
static pthread_mutex_t multiplayer_lock = PTHREAD_MUTEX_INITIALIZER;
#define LOCK_MULTIPLAYER() pthread_mutex_lock(&multiplayer_lock)
#define UNLOCK_MULTIPLAYER() pthread_mutex_unlock(&multiplayer_lock)
#endif

typedef struct RuntimeNetworkService {
    ZSharpProgram *owner;
    char *root;
    char scope[128];
} RuntimeNetworkService;

typedef struct RuntimeNativeService {
    ZSharpCServiceV1 entry;
    ZSharpProgram *owner;
    char *root;
} RuntimeNativeService;

static int pump_native_services(RuntimeHeap *heap, RuntimeModuleCache *cache,
    const ZSharpProviderBinding *providers, size_t provider_count,
    int *active, char *error, size_t error_size);

static int cooperative_window_wait(RuntimeModuleCache *cache, RuntimeHeap *heap,
    const char *milliseconds, char *error, size_t error_size);
static int cooperative_window_suspend(RuntimeModuleCache *cache, int *released,
    char *error, size_t error_size);
static int cooperative_window_resume(RuntimeModuleCache *cache, RuntimeHeap *heap,
    int released, char *error, size_t error_size);
static int system_operation_blocks(const ZSharpSystemOperation *operation);

static char *heap_add_text(RuntimeHeap *heap, char *text);

static int resolve_foreign_scope(RuntimeModuleCache *cache, const char *root, const char *module,
    const char *language,
    const char **resolved_root, const char **local_module, const char **packaged_library,
    char *error, size_t error_size) {
    RuntimeForeignScope scope = {0}, *resized;
    const char *local;
    size_t index;
#if defined(ZSHARP_PLAYER_ONLY) && defined(ZSHARP_ANDROID_OPENXR)
    scope.quest_cpp = strcmp(language, "cpp") == 0;
#else
    (void)language;
#endif
    if (root == NULL || module == NULL || *module == '\0') {
        snprintf(error, error_size, "invalid foreign module path");
        return 0;
    }
    for (index = 0; index < cache->foreign_scope_count; index++) {
        RuntimeForeignScope *item = &cache->foreign_scopes[index];
        if (item->quest_cpp == scope.quest_cpp &&
            strcmp(item->owner_root, root) == 0 && strcmp(item->module, module) == 0) {
            *resolved_root = item->resolved_root; *local_module = item->local_module;
            *packaged_library = item->packaged_library;
            return 1;
        }
    }
    if (!zsharp_project_foreign_root(root, module, &scope.resolved_root, &local, error, error_size)) return 0;
#if defined(ZSHARP_PLAYER_ONLY) && defined(ZSHARP_ANDROID_OPENXR)
    scope.packaged_library = zsharp_player_quest_native_module(scope.resolved_root, local,
                                                               language, error, error_size);
    if (scope.packaged_library == NULL) {
        free(scope.resolved_root);
        return 0;
    }
#endif
    scope.owner_root = zsharp_copy_text(root, strlen(root));
    scope.module = zsharp_copy_text(module, strlen(module));
    scope.local_module = zsharp_copy_text(local, strlen(local));
    if (!scope.owner_root || !scope.module || !scope.local_module) goto failed;
    resized = (RuntimeForeignScope *)realloc(cache->foreign_scopes,
        (cache->foreign_scope_count + 1) * sizeof(*resized));
    if (!resized) goto failed;
    cache->foreign_scopes = resized;
    resized[cache->foreign_scope_count++] = scope;
    *resolved_root = scope.resolved_root; *local_module = scope.local_module;
    *packaged_library = scope.packaged_library;
    return 1;
failed:
    free(scope.owner_root); free(scope.module); free(scope.local_module); free(scope.resolved_root);
    free(scope.packaged_library);
    snprintf(error, error_size, "out of memory"); return 0;
}
static ZSharpVariable *heap_add_array(RuntimeHeap *heap,
                                      ZSharpVariable *array);
static void free_runtime_array(ZSharpVariable *array);

static int runtime_wait(const char *milliseconds, char *error,
                        size_t error_size) {
    char *end = NULL;
    double value = strtod(milliseconds == NULL ? "" : milliseconds, &end);
    if (end == milliseconds || end == NULL || *end != '\0' ||
        !isfinite(value) || value < 0.0 || value > 604800000.0) {
        snprintf(error, error_size,
                 "wait/delay must be between 0ms and 604800000ms");
        return 0;
    }
#ifdef _WIN32
    {
        unsigned long duration = (unsigned long)(value + 0.5);
        Sleep(duration);
    }
#else
    {
        struct timespec duration;
        duration.tv_sec = (time_t)(value / 1000.0);
        duration.tv_nsec = (long)((value -
            (double)duration.tv_sec * 1000.0) * 1000000.0 + 0.5);
        if (duration.tv_nsec >= 1000000000L) {
            duration.tv_sec++;
            duration.tv_nsec -= 1000000000L;
        }
        while (nanosleep(&duration, &duration) != 0) {
            if (errno != EINTR) {
                snprintf(error, error_size, "wait/delay failed");
                return 0;
            }
        }
    }
#endif
    return 1;
}

static int runtime_file_exists(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return 0;
    fclose(file);
    return 1;
}

static void hex_write(FILE *file, const char *text) {
    static const char digits[] = "0123456789abcdef";
    const unsigned char *cursor = (const unsigned char *)text;
    while (*cursor != 0) {
        fputc(digits[*cursor >> 4], file);
        fputc(digits[*cursor & 15], file);
        cursor++;
    }
}

static int hex_value(int value) {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static char *hex_decode(const char *text) {
    size_t length = strlen(text), index;
    char *decoded;
    if ((length & 1u) != 0) return NULL;
    decoded = (char *)malloc(length / 2 + 1);
    if (decoded == NULL) return NULL;
    for (index = 0; index < length; index += 2) {
        int high = hex_value((unsigned char)text[index]);
        int low = hex_value((unsigned char)text[index + 1]);
        if (high < 0 || low < 0) {
            free(decoded);
            return NULL;
        }
        decoded[index / 2] = (char)((high << 4) | low);
    }
    decoded[length / 2] = '\0';
    return decoded;
}

static const char *python_platform_id(void) {
#if defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
    return "windows-aarch64";
#elif defined(_WIN32)
    return "windows-x86_64";
#elif defined(__APPLE__) && defined(__aarch64__)
    return "macos-aarch64";
#elif defined(__APPLE__)
    return "macos-x86_64";
#elif defined(__aarch64__)
    return "linux-aarch64";
#else
    return "linux-x86_64";
#endif
}

static int valid_sha256_text(const char *text) {
    size_t index;
    for (index = 0; index < 64; index++)
        if (!((text[index] >= '0' && text[index] <= '9') ||
              (text[index] >= 'a' && text[index] <= 'f') ||
              (text[index] >= 'A' && text[index] <= 'F'))) return 0;
    return text[64] == '\0' || text[64] == '\r' || text[64] == '\n' ||
           text[64] == ' ' || text[64] == '\t';
}

static int bootstrap_python_archive(const char *directory,
                                    const char *archive, char *error,
                                    size_t error_size) {
    char base_url[1024], archive_url[1200], checksum_url[1200];
    char temporary[2300], checksum_path[2300], expected[128] = {0};
    unsigned char digest[ZSHARP_SHA256_SIZE];
    char actual[ZSHARP_SHA256_SIZE * 2 + 1];
    FILE *file;
    snprintf(base_url, sizeof(base_url),
             "https://zsharp.zombieos.com/assets/download/installers/"
             "%d.%d.%d.%d/%s", ZSHARP_VERSION_MAJOR,
             ZSHARP_VERSION_MINOR, ZSHARP_VERSION_PATCH,
             ZSHARP_VERSION_REVISION, python_platform_id());
    snprintf(archive_url, sizeof(archive_url),
             "%s/python-runtime.tar.gz", base_url);
    snprintf(checksum_url, sizeof(checksum_url),
             "%s/python-runtime.tar.gz.sha256", base_url);
    snprintf(temporary, sizeof(temporary), "%s%c.python-runtime.tmp",
             directory,
#ifdef _WIN32
             '\\');
#else
             '/');
#endif
    snprintf(checksum_path, sizeof(checksum_path), "%s.sha256", temporary);
    if (!zsharp_update_download_component(checksum_url, checksum_path, 4096,
                                           error, error_size) ||
        !zsharp_update_download_component(archive_url, temporary,
                                           256u * 1024u * 1024u,
                                           error, error_size)) {
        remove(checksum_path); remove(temporary); return 0;
    }
    file = fopen(checksum_path, "rb");
    if (file == NULL || fgets(expected, sizeof(expected), file) == NULL) {
        if (file != NULL) fclose(file);
        remove(checksum_path); remove(temporary);
        snprintf(error, error_size, "could not read the Python runtime checksum");
        return 0;
    }
    fclose(file);
    remove(checksum_path);
    expected[strcspn(expected, " \t\r\n")] = '\0';
    {
        size_t index;
        for (index = 0; expected[index] != '\0'; index++)
            if (expected[index] >= 'A' && expected[index] <= 'F')
                expected[index] = (char)(expected[index] - 'A' + 'a');
    }
    if (!valid_sha256_text(expected) ||
        !zsharp_sha256_file(temporary, digest)) {
        remove(temporary);
        snprintf(error, error_size, "the Python runtime checksum is invalid");
        return 0;
    }
    zsharp_hash_hex(digest, actual);
    if (strcmp(expected, actual) != 0) {
        remove(temporary);
        snprintf(error, error_size,
                 "the downloaded Python runtime failed SHA-256 verification");
        return 0;
    }
#ifdef _WIN32
    if (!MoveFileExA(temporary, archive,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
#else
    if (rename(temporary, archive) != 0) {
#endif
        remove(temporary);
        snprintf(error, error_size, "could not install the Python runtime archive");
        return 0;
    }
    return 1;
}

#ifdef _WIN32
#define PYTHON_EXECUTABLE "python/python.exe"
#else
#define PYTHON_EXECUTABLE "python/bin/python3"
#endif
#define PYTHON_BRIDGE "python/zsharp_bridge.py"
#define PYTHON_NETWORK "python/zsharp_network.py"

static int python_path(char *path, size_t capacity, const char *directory,
                       const char *name) {
    int needed = snprintf(path, capacity, "%s/%s", directory, name);
    return needed >= 0 && (size_t)needed < capacity;
}

static int python_directory_is_regular(const char *path) {
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) &&
        !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat info;
    return lstat(path, &info) == 0 && S_ISDIR(info.st_mode);
#endif
}

static int python_make_directory(const char *path) {
#ifdef _WIN32
    if (CreateDirectoryA(path, NULL)) return 1;
#else
    if (mkdir(path, 0700) == 0) return 1;
#endif
    return python_directory_is_regular(path);
}

typedef struct PythonArchiveLock {
#ifdef _WIN32
    HANDLE file;
#else
    int file;
#endif
} PythonArchiveLock;

static int python_archive_lock(const char *path, PythonArchiveLock *lock) {
#ifdef _WIN32
    OVERLAPPED request = {0};
    BY_HANDLE_FILE_INFORMATION info;
    lock->file = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock->file == INVALID_HANDLE_VALUE) return 0;
    if (GetFileInformationByHandle(lock->file, &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        LockFileEx(lock->file, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &request)) return 1;
    CloseHandle(lock->file);
#else
    int result;
    struct flock request = {.l_type = F_WRLCK, .l_whence = SEEK_SET, .l_len = 1};
    lock->file = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (lock->file < 0) return 0;
    do { result = fcntl(lock->file, F_SETLKW, &request); } while (result < 0 && errno == EINTR);
    if (result == 0) return 1;
    close(lock->file);
#endif
    return 0;
}

static void python_archive_unlock(PythonArchiveLock *lock) {
#ifdef _WIN32
    CloseHandle(lock->file);
#else
    close(lock->file);
#endif
}

/* Extract an immutable, content-addressed copy. Replacing the live python/
 * directory would break other ZVM processes that still use its interpreter. */
static int python_archive_directory(const char *directory, const char *archive,
                                    char *resolved, size_t resolved_size,
                                    char *error, size_t error_size) {
    unsigned char digest[ZSHARP_SHA256_SIZE], after[ZSHARP_SHA256_SIZE];
    char hex[ZSHARP_SHA256_SIZE * 2 + 1];
    char lock_path[2300], cache[2300], marker[2300];
    char interpreter[2300], bridge[2300], network[2300], python[2300];
    PythonArchiveLock lock;
    const char *failure = NULL;
    FILE *file;
    if (!python_path(lock_path, sizeof(lock_path), directory, ".zsharp-python.lock") ||
        !python_path(cache, sizeof(cache), directory, ".zsharp-python")) {
        snprintf(error, error_size, "bundled Python runtime location is too long");
        return 0;
    }
    if (!python_archive_lock(lock_path, &lock)) {
        snprintf(error, error_size, "could not lock the bundled Python runtime cache");
        return 0;
    }
    if (!runtime_file_exists(archive) &&
        !bootstrap_python_archive(directory, archive, error, error_size)) {
        python_archive_unlock(&lock);
        return 0;
    }
    if (!zsharp_sha256_file(archive, digest)) {
        failure = "could not read the bundled Python runtime archive";
        goto done;
    }
    zsharp_hash_hex(digest, hex);
    if (!python_path(resolved, resolved_size, cache, hex) ||
        !python_path(marker, sizeof(marker), resolved, ".complete") ||
        !python_path(interpreter, sizeof(interpreter), resolved, PYTHON_EXECUTABLE) ||
        !python_path(bridge, sizeof(bridge), resolved, PYTHON_BRIDGE) ||
        !python_path(network, sizeof(network), resolved, PYTHON_NETWORK) ||
        !python_path(python, sizeof(python), resolved, "python")) {
        failure = "bundled Python runtime location is too long";
        goto done;
    }
    if (python_directory_is_regular(cache) && python_directory_is_regular(resolved) &&
        python_directory_is_regular(python) && runtime_file_exists(marker) &&
        runtime_file_exists(interpreter) && runtime_file_exists(bridge) &&
        runtime_file_exists(network)) goto done;

    if (!python_make_directory(cache) || !python_make_directory(resolved) ||
        !python_make_directory(python)) {
        failure = "could not create the bundled Python runtime cache";
        goto done;
    }
    if (remove(marker) != 0 && errno != ENOENT) {
        failure = "could not refresh the bundled Python runtime cache";
        goto done;
    }
    if (!extract_python_archive(archive, resolved) ||
        !runtime_file_exists(interpreter) || !runtime_file_exists(bridge) ||
        !runtime_file_exists(network)) {
        failure = "could not unpack the bundled Python runtime and its helpers";
        goto done;
    }
    if (!zsharp_sha256_file(archive, after) || memcmp(digest, after, sizeof(digest))) {
        failure = "the bundled Python archive changed during extraction; retry the command";
        goto done;
    }
    file = fopen(marker, "wb");
    if (!file || fclose(file) != 0) {
        failure = "could not mark the bundled Python runtime cache ready";
        remove(marker);
    }
done:
    python_archive_unlock(&lock);
    if (failure) snprintf(error, error_size, "%s", failure);
    return failure == NULL;
}

static int python_bundle_directory(const char *executable, int allow_download,
                                   char *resolved, size_t resolved_size,
                                   char *error, size_t error_size) {
    char archive[2300], development_bridge[2300];
    if (!python_path(archive, sizeof(archive), executable, "python-runtime.tar.gz") ||
        !python_path(development_bridge, sizeof(development_bridge), executable, PYTHON_BRIDGE)) {
        snprintf(error, error_size, "bundled Python runtime location is too long");
        return 0;
    }
    if (runtime_file_exists(archive) ||
        (allow_download && !runtime_file_exists(development_bridge))) {
        return python_archive_directory(executable, archive, resolved, resolved_size, error, error_size);
    }
    int needed = snprintf(resolved, resolved_size, "%s", executable);
    return needed >= 0 && (size_t)needed < resolved_size;
}

static int python_runtime_paths(char *python, size_t python_size,
                                char *bridge, size_t bridge_size,
                                char *error, size_t error_size) {
    const char *override_python = getenv("ZSHARP_PYTHON_RUNTIME");
    const char *override_bridge = getenv("ZSHARP_PYTHON_BRIDGE");
    char executable[2048] = {0};
    char resolved[2300];
    char *separator;
    if (override_python != NULL && override_python[0] != '\0') {
        if (strlen(override_python) >= python_size) {
            snprintf(error, error_size, "ZSHARP_PYTHON_RUNTIME path is too long");
            return 0;
        }
        snprintf(python, python_size, "%s", override_python);
    }
    if (override_bridge != NULL && override_bridge[0] != '\0') {
        if (strlen(override_bridge) >= bridge_size) {
            snprintf(error, error_size, "ZSHARP_PYTHON_BRIDGE path is too long");
            return 0;
        }
        snprintf(bridge, bridge_size, "%s", override_bridge);
    }
#ifdef _WIN32
    DWORD length = GetModuleFileNameA(NULL, executable, (DWORD)sizeof(executable));
    if (!length || length >= sizeof(executable))
        executable[0] = '\0';
    separator = strrchr(executable, '\\');
#elif defined(__APPLE__)
    {
        uint32_t length = (uint32_t)sizeof(executable);
        if (_NSGetExecutablePath(executable, &length) != 0)
            executable[0] = '\0';
    }
    separator = strrchr(executable, '/');
#else
    {
        ssize_t length = readlink("/proc/self/exe", executable,
                                  sizeof(executable) - 1);
        if (length > 0) executable[length] = '\0';
        else executable[0] = '\0';
    }
    separator = strrchr(executable, '/');
#endif
    if (separator != NULL && (!*python || !*bridge)) {
        *separator = '\0';
        if (!python_bundle_directory(executable, !*python && !*bridge,
                                     resolved, sizeof(resolved), error, error_size)) return 0;
        if ((!*python && !python_path(python, python_size, resolved, PYTHON_EXECUTABLE)) ||
            (!*bridge && !python_path(bridge, bridge_size, resolved, PYTHON_BRIDGE))) {
            snprintf(error, error_size, "bundled Python helper path is too long");
            return 0;
        }
        if ((!override_python || !*override_python) && !runtime_file_exists(python)) *python = '\0';
    }
    if (python[0] == '\0') {
#ifdef _WIN32
        snprintf(python, python_size, "python");
#else
        snprintf(python, python_size, "python3");
#endif
    }
    return bridge[0] != '\0' && runtime_file_exists(bridge);
}

/* One serialized Python worker per ZVM process. Unlike a per-task cache this
 * survives Start/Shutdown task boundaries and retains Python module globals. */
#ifdef _WIN32
static SRWLOCK python_worker_lock = SRWLOCK_INIT;
static HANDLE python_worker_process, python_worker_input, python_worker_output;
static HANDLE python_worker_job;
#define PYTHON_LOCK() AcquireSRWLockExclusive(&python_worker_lock)
#define PYTHON_UNLOCK() ReleaseSRWLockExclusive(&python_worker_lock)
#else
static pthread_mutex_t python_worker_lock = PTHREAD_MUTEX_INITIALIZER;
static pid_t python_worker_process;
static int python_worker_socket = -1;
#define PYTHON_LOCK() pthread_mutex_lock(&python_worker_lock)
#define PYTHON_UNLOCK() pthread_mutex_unlock(&python_worker_lock)
#endif
static int python_worker_cleanup_registered;

static void python_worker_cleanup(void) {
#ifdef _WIN32
    if (python_worker_input) CloseHandle(python_worker_input);
    if (python_worker_output) CloseHandle(python_worker_output);
    if (python_worker_process) {
        if (WaitForSingleObject(python_worker_process, 2000) == WAIT_TIMEOUT)
            TerminateProcess(python_worker_process, 1);
        WaitForSingleObject(python_worker_process, 2000);
        CloseHandle(python_worker_process);
    }
    if (python_worker_job) CloseHandle(python_worker_job);
    python_worker_input = python_worker_output = python_worker_process = python_worker_job = NULL;
#else
    int status, attempt;
    if (python_worker_socket >= 0) close(python_worker_socket);
    if (python_worker_process > 0) {
        for (attempt = 0; attempt < 200; attempt++) {
            pid_t done = waitpid(python_worker_process, &status, WNOHANG);
            if (done != 0) break;
            { struct timespec delay = {0, 10000000}; nanosleep(&delay, NULL); }
        }
        if (attempt == 200) {
            kill(python_worker_process, SIGKILL);
            while (waitpid(python_worker_process, &status, 0) < 0 && errno == EINTR) {}
        }
    }
    python_worker_socket = -1;
    python_worker_process = 0;
#endif
}

static int python_worker_start(char *error, size_t error_size) {
    char python[2300] = {0}, bridge[2300] = {0};
    if (python_worker_process) return 1;
    if (!python_runtime_paths(python, sizeof(python), bridge, sizeof(bridge),
                              error, error_size)) {
        if (!*error) snprintf(error, error_size, "the Python worker script zsharp_bridge.py was not found");
        return 0;
    }
#ifdef _WIN32
    SECURITY_ATTRIBUTES security = {sizeof(security), NULL, TRUE};
    HANDLE child_input = NULL, child_output = NULL;
    STARTUPINFOA startup = {0};
    PROCESS_INFORMATION process = {0};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    char command[4700];
    if (!CreatePipe(&child_input, &python_worker_input, &security, 0) ||
        !CreatePipe(&python_worker_output, &child_output, &security, 0)) goto fail;
    SetHandleInformation(python_worker_input, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(python_worker_output, HANDLE_FLAG_INHERIT, 0);
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = child_input;
    startup.hStdOutput = child_output;
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    snprintf(command, sizeof(command), "\"%s\" -B -u \"%s\" --worker", python, bridge);
    if (!CreateProcessA(NULL, command, NULL, NULL, TRUE,
                        CREATE_NO_WINDOW | CREATE_SUSPENDED, NULL, NULL, &startup, &process)) goto fail;
    python_worker_job = CreateJobObjectA(NULL, NULL);
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!python_worker_job ||
        !SetInformationJobObject(python_worker_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) ||
        !AssignProcessToJobObject(python_worker_job, process.hProcess)) {
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread); CloseHandle(process.hProcess);
        goto fail;
    }
    python_worker_process = process.hProcess;
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    CloseHandle(child_input); CloseHandle(child_output);
#else
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) {
        snprintf(error, error_size, "could not open the Python worker pipe");
        return 0;
    }
    fcntl(sockets[0], F_SETFD, FD_CLOEXEC);
    fcntl(sockets[1], F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    { int enabled = 1; setsockopt(sockets[0], SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)); }
#endif
    python_worker_process = fork();
    if (python_worker_process == 0) {
        close(sockets[0]);
        dup2(sockets[1], STDIN_FILENO); dup2(sockets[1], STDOUT_FILENO);
        if (sockets[1] > STDERR_FILENO) close(sockets[1]);
        execlp(python, python, "-B", "-u", bridge, "--worker", (char *)NULL);
        _exit(127);
    }
    close(sockets[1]);
    if (python_worker_process < 0) {
        close(sockets[0]);
        python_worker_process = 0;
        snprintf(error, error_size, "could not start Python for the Z# worker");
        return 0;
    }
    python_worker_socket = sockets[0];
#endif
    if (!python_worker_cleanup_registered) {
        atexit(python_worker_cleanup);
        python_worker_cleanup_registered = 1;
    }
    return 1;
#ifdef _WIN32
fail:
    if (child_input) CloseHandle(child_input);
    if (child_output) CloseHandle(child_output);
    python_worker_cleanup();
    snprintf(error, error_size, "could not start Python for the Z# worker");
    return 0;
#endif
}

static int python_worker_write(const char *data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
#ifdef _WIN32
        DWORD count;
        if (!WriteFile(python_worker_input, data + sent, (DWORD)(size - sent), &count, NULL) || !count) return 0;
#else
        ssize_t count = send(python_worker_socket, data + sent, size - sent,
#ifdef MSG_NOSIGNAL
                             MSG_NOSIGNAL
#else
                             0
#endif
        );
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return 0;
#endif
        sent += count;
    }
    return 1;
}

static int python_worker_read(char *data, size_t size) {
    size_t index = 0;
    while (index < size) {
#ifdef _WIN32
        DWORD count;
        if (!ReadFile(python_worker_output, data + index, (DWORD)(size - index), &count, NULL) || !count) return 0;
#else
        ssize_t count = recv(python_worker_socket, data + index, size - index, 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return 0;
#endif
        index += count;
    }
    return 1;
}

static int python_worker_request(const char *module, const char *function,
                                 const char *input, const char *output,
                                 char *error, size_t error_size) {
    const char *fields[4] = {module, function, input, output};
    const char *hex = "0123456789abcdef";
    char request[22000], ack[5];
    size_t used = 0, field, index;
    if (!python_worker_start(error, error_size)) return 0;
    for (field = 0; field < 4; field++) {
        for (index = 0; fields[field][index]; index++) {
            unsigned char c = (unsigned char)fields[field][index];
            if (used + 3 >= sizeof(request)) return 0;
            request[used++] = hex[c >> 4]; request[used++] = hex[c & 15];
        }
        request[used++] = field == 3 ? '\n' : '\t';
    }
    if (python_worker_write(request, used) && python_worker_read(ack, sizeof(ack)) &&
        memcmp(ack, "DONE\n", sizeof(ack)) == 0) return 1;
    python_worker_cleanup();
    return 0;
}

/* Network data uses the private worker transport. In particular, request
 * headers and bodies never enter the generic foreign-call file protocol. */
static char *python_worker_network(const char *scope, const char *operation,
                                  const char *payload, char *error,
                                  size_t error_size) {
    enum { frame_limit = 8 * 1024 * 1024 };
    char header[14], *reply = NULL;
    const char *failure;
    size_t scope_size = strlen(scope) + 1, op_size = strlen(operation) + 1;
    size_t payload_size = strlen(payload), size = 0, index;
    int good;
    if (payload_size > frame_limit - scope_size - op_size) {
        snprintf(error, error_size, "network request exceeds the worker limit");
        return NULL;
    }
    snprintf(header, sizeof(header), "NET %08lx\n", (unsigned long)(scope_size + op_size + payload_size));
    PYTHON_LOCK();
    if (!python_worker_start(error, error_size)) {
        PYTHON_UNLOCK();
        return NULL;
    }
    failure = "the Python network worker closed while receiving the request";
    if (!python_worker_write(header, 13) ||
        !python_worker_write(scope, scope_size) || !python_worker_write(operation, op_size) ||
        !python_worker_write(payload, payload_size)) goto failed;
    failure = "the Python network worker exited before replying";
    if (!python_worker_read(header, 13)) goto failed;
    failure = "the Python network worker returned an incompatible reply";
    good = memcmp(header, "OK  ", 4) == 0;
    if (header[12] != '\n' || (!good && memcmp(header, "ERR ", 4) != 0)) goto failed;
    for (index = 4; index < 12; index++) {
        int digit = hex_value((unsigned char)header[index]);
        if (digit < 0) goto failed;
        size = (size << 4) | (size_t)digit;
    }
    if (size > frame_limit) goto failed;
    reply = malloc(size + 1);
    if (!reply) {
        failure = "out of memory reading the Python network worker reply";
        goto failed;
    }
    if (!python_worker_read(reply, size) || memchr(reply, '\0', size) != NULL) goto failed;
    reply[size] = '\0';
    if (!good) {
        snprintf(error, error_size, "network worker: %s", reply);
        free(reply);
        reply = NULL;
    }
    PYTHON_UNLOCK();
    return reply;
failed:
    free(reply);
    python_worker_cleanup();
    PYTHON_UNLOCK();
    snprintf(error, error_size, "%s", failure);
    return NULL;
}

static int execute_python_call_unlocked(const ZSharpProgram *program,
                               const ZSharpInstruction *instruction,
                               const RuntimeValue *arguments,
                               const char *project_root, RuntimeHeap *heap,
                               RuntimeValue *result, char *error,
                               size_t error_size) {
    char module[2048], input_path[2300], output_path[2300];
    char relative[1024];
    const char *module_name = instruction->call_file;
    size_t project_length = program->project_id == NULL ? 0
        : strlen(program->project_id);
    size_t index;
    FILE *file;
    char *response;
    char *first_tab, *second_tab, *decoded;
    int process_result;
    if (project_length > 0 &&
        strncmp(module_name, program->project_id, project_length) == 0 &&
        module_name[project_length] == '.')
        module_name += project_length + 1;
    snprintf(relative, sizeof(relative), "%s", module_name);
    for (index = 0; relative[index] != '\0'; index++)
        if (relative[index] == '.') relative[index] =
#ifdef _WIN32
            '\\';
#else
            '/';
#endif
    snprintf(module, sizeof(module), "%s%c%s.py", project_root,
#ifdef _WIN32
             '\\',
#else
             '/',
#endif
             relative);
    snprintf(input_path, sizeof(input_path), "%s%c.zsharp-python-%lu-%lu.in",
             project_root,
#ifdef _WIN32
             '\\', (unsigned long)_getpid(), (unsigned long)clock());
#else
             '/', (unsigned long)getpid(), (unsigned long)clock());
#endif
    snprintf(output_path, sizeof(output_path), "%s.out",
             input_path);
    file = fopen(input_path, "wb");
    if (file == NULL) {
        snprintf(error, error_size, "could not create the Python call input");
        return 0;
    }
    for (index = 0; index < instruction->argument_count; index++) {
        const RuntimeValue *value = &arguments[index];
        if (value->type == ZVALUE_TEXT) {
            fputs("text\t", file);
            hex_write(file, value->text == NULL ? "" : value->text);
        } else if (value->type == ZVALUE_NUMBER) {
            fprintf(file, "number\t%s", value->number_text);
        } else if (value->type == ZVALUE_STATUS) {
            fprintf(file, "status\t%d", value->number != 0);
        } else if (value->type == ZVALUE_NULL) {
            fputs("null\t", file);
        } else {
            fclose(file);
            remove(input_path);
            snprintf(error, error_size,
                     "Python arguments currently support text, number, status, and null");
            return 0;
        }
        fputc('\n', file);
    }
    fclose(file);
    process_result = python_worker_request(module, instruction->call_function,
        input_path, output_path, error, error_size) ? 0 : -1;
    file = fopen(output_path, "rb");
    remove(input_path);
    if (file == NULL || process_result != 0) {
        if (file != NULL) fclose(file);
        remove(output_path);
        if (!*error) snprintf(error, error_size, "Python runtime exited without a result");
        return 0;
    }
    response = (char *)malloc(1024u * 1024u);
    if (response == NULL) {
        fclose(file);
        remove(output_path);
        snprintf(error, error_size, "out of memory reading the Python result");
        return 0;
    }
    index = fread(response, 1, 1024u * 1024u - 1u, file);
    fclose(file);
    remove(output_path);
    response[index] = '\0';
    response[strcspn(response, "\r\n")] = '\0';
    first_tab = strchr(response, '\t');
    if (first_tab == NULL) {
        snprintf(error, error_size, "invalid response from the Python runtime");
        free(response);
        return 0;
    }
    *first_tab++ = '\0';
    if (strcmp(response, "ERROR") == 0) {
        decoded = hex_decode(first_tab);
        snprintf(error, error_size, "Python call %s:%s failed:\n%s",
                 instruction->call_file, instruction->call_function,
                 decoded == NULL ? "invalid Python traceback" : decoded);
        free(decoded);
        free(response);
        return 0;
    }
    second_tab = strchr(first_tab, '\t');
    if (strcmp(response, "OK") != 0 || second_tab == NULL) {
        snprintf(error, error_size, "invalid response from the Python runtime");
        free(response);
        return 0;
    }
    *second_tab++ = '\0';
    memset(result, 0, sizeof(*result));
    if (strcmp(first_tab, "text") == 0) {
        decoded = hex_decode(second_tab);
        decoded = heap_add_text(heap, decoded);
        if (decoded == NULL) {
            snprintf(error, error_size, "out of memory");
            free(response);
            return 0;
        }
        result->type = ZVALUE_TEXT;
        result->text = decoded;
    } else if (strcmp(first_tab, "number") == 0) {
        decoded = zsharp_copy_text(second_tab, strlen(second_tab));
        decoded = heap_add_text(heap, decoded);
        if (decoded == NULL) {
            snprintf(error, error_size, "out of memory");
            free(response);
            return 0;
        }
        result->type = ZVALUE_NUMBER;
        result->number_text = decoded;
        result->number = (int32_t)strtol(decoded, NULL, 10);
    } else if (strcmp(first_tab, "status") == 0) {
        result->type = ZVALUE_STATUS;
        result->number = strcmp(second_tab, "1") == 0;
    } else if (strcmp(first_tab, "null") == 0) {
        result->type = ZVALUE_NULL;
    } else {
        snprintf(error, error_size, "unsupported Python result type '%s'", first_tab);
        free(response);
        return 0;
    }
    free(response);
    return 1;
}

static int execute_python_call(const ZSharpProgram *program,
                               const ZSharpInstruction *instruction,
                               const RuntimeValue *arguments,
                               const char *project_root, RuntimeHeap *heap,
                               RuntimeValue *result, char *error, size_t error_size) {
    int success;
    PYTHON_LOCK();
    success = execute_python_call_unlocked(program, instruction, arguments,
        project_root, heap, result, error, error_size);
    PYTHON_UNLOCK();
    return success;
}

typedef struct KotlinLibraryCache {
    char *path;
    void *handle;
    struct KotlinLibraryCache *next;
} KotlinLibraryCache;

static KotlinLibraryCache *kotlin_libraries;
#ifdef _WIN32
static SRWLOCK kotlin_library_lock = SRWLOCK_INIT;
#define KOTLIN_CACHE_LOCK() AcquireSRWLockExclusive(&kotlin_library_lock)
#define KOTLIN_CACHE_UNLOCK() ReleaseSRWLockExclusive(&kotlin_library_lock)
#else
static pthread_mutex_t kotlin_library_lock = PTHREAD_MUTEX_INITIALIZER;
#define KOTLIN_CACHE_LOCK() pthread_mutex_lock(&kotlin_library_lock)
#define KOTLIN_CACHE_UNLOCK() pthread_mutex_unlock(&kotlin_library_lock)
#endif

/* Stateful C++ SDKs and Kotlin/Native can keep callbacks/background threads
 * alive after a call. Retain one reference per full module path until process
 * exit, rather than unloading code still in use or leaking a ref per call.
 * Modules remain responsible for their own explicit SDK shutdown. */
static void *load_retained_native_library(const char *path) {
    KotlinLibraryCache *cached;
    void *handle;
    KOTLIN_CACHE_LOCK();
    for (cached = kotlin_libraries; cached != NULL; cached = cached->next) {
        if (strcmp(cached->path, path) == 0) {
            handle = cached->handle;
            KOTLIN_CACHE_UNLOCK();
            return handle;
        }
    }
#ifdef _WIN32
    handle = (void *)LoadLibraryExA(path, NULL,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
#else
    handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
    if (handle != NULL) {
        cached = (KotlinLibraryCache *)calloc(1, sizeof(*cached));
        if (cached == NULL ||
            (cached->path = zsharp_copy_text(path, strlen(path))) == NULL) {
            free(cached);
#ifdef _WIN32
            FreeLibrary((HMODULE)handle);
#else
            dlclose(handle);
#endif
            handle = NULL;
        } else {
            cached->handle = handle;
            cached->next = kotlin_libraries;
            kotlin_libraries = cached;
        }
    }
    KOTLIN_CACHE_UNLOCK();
    return handle;
}

static int execute_native_bridge_call(const ZSharpProgram *program,
                            const ZSharpInstruction *instruction,
                            const RuntimeValue *arguments,
                            const char *project_root, const char *packaged_library, RuntimeHeap *heap,
                            RuntimeModuleCache *cache, const char *owner_root,
                            int native_language, RuntimeValue *result, char *error,
                            size_t error_size) {
    char relative[1024];
    char desktop_library[2048];
    const char *library_path = packaged_library;
    const char *module_name = instruction->call_file;
    size_t project_length = program->project_id == NULL ? 0
        : strlen(program->project_id);
    size_t index;
    void *library;
    ZSharpCppCallV1 entry;
    ZSharpCppValue *cpp_arguments = NULL;
    ZSharpCppValue cpp_result;
    char cpp_error[1024] = {0};
    const char *label = native_language == 1 ? "Rust" :
                        native_language == 2 ? "C" :
                        native_language == 3 ? "Kotlin" : "C++";
    const char *entry_name = native_language == 1 ? "zsharp_rust_call_v1" :
                              native_language == 2 ? ZSHARP_C_ENTRY_NAME :
                              native_language == 3 ? "zsharp_kotlin_call_v1" :
                              ZSHARP_CPP_ENTRY_NAME;
    const char *suffix = native_language == 1 ? "zrust" :
                         native_language == 2 ? "zc" :
                         native_language == 3 ? "zkt" : "zcpp";
    int ok = 0;
    if (library_path == NULL) {
        if (project_length > 0 &&
            strncmp(module_name, program->project_id, project_length) == 0 &&
            module_name[project_length] == '.')
            module_name += project_length + 1;
        snprintf(relative, sizeof(relative), "%s", module_name);
        for (index = 0; relative[index] != '\0'; index++)
            if (relative[index] == '.') relative[index] =
#ifdef _WIN32
                '\\';
#else
                '/';
#endif
#ifdef _WIN32
        snprintf(desktop_library, sizeof(desktop_library), "%s\\%s.%s.dll",
                 project_root, relative, suffix);
#elif defined(__APPLE__)
        snprintf(desktop_library, sizeof(desktop_library), "%s/%s.%s.dylib",
                 project_root, relative, suffix);
#else
        snprintf(desktop_library, sizeof(desktop_library), "%s/%s.%s.so",
                 project_root, relative, suffix);
#endif
        library_path = desktop_library;
    }
    if (native_language != 1)
        library = load_retained_native_library(library_path);
    else {
        library = zsharp_embedded_rust_library(&runtime_service_owner(cache)->shared_modules,
                                                library_path, error, error_size);
        if (!library) return 0;
    }
    if (library == NULL) {
#ifdef _WIN32
        DWORD code = GetLastError();
        char detail[256] = {0};
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS, NULL, code, 0,
                       detail, sizeof(detail), NULL);
        detail[strcspn(detail, "\r\n")] = '\0';
        snprintf(error, error_size,
                 "could not load %s module '%s' (%s): Windows error %lu: %s",
                 label, instruction->call_file, library_path,
                 (unsigned long)code,
                 detail[0] == '\0' ? "unknown loader error" : detail);
#else
        snprintf(error, error_size,
                 "%s module '%s' is not compiled for this platform (%s)",
                 label, instruction->call_file, library_path);
#endif
        return 0;
    }
#ifdef _WIN32
    entry = (ZSharpCppCallV1)(void *)GetProcAddress(
        (HMODULE)library, entry_name);
#else
    entry = (ZSharpCppCallV1)dlsym(library, entry_name);
#endif
    if (entry == NULL) {
        snprintf(error, error_size,
                 "%s module '%s' does not export %s",
                 label, instruction->call_file, entry_name);
        goto cleanup;
    }
    if (native_language == 2) {
        ZSharpCServiceV1 service;
        #ifdef _WIN32
        service = (ZSharpCServiceV1)(void *)GetProcAddress((HMODULE)library, ZSHARP_C_SERVICE_NAME);
        #else
        service = (ZSharpCServiceV1)dlsym(library, ZSHARP_C_SERVICE_NAME);
        #endif
        if (service != NULL) {
            size_t s;
            for (s = 0; s < cache->service_count; s++)
                if (cache->services[s].entry == service && cache->services[s].owner == program) break;
            if (s == cache->service_count) {
                RuntimeNativeService *resized = (RuntimeNativeService *)realloc(cache->services,
                    (s + 1) * sizeof(*resized));
                char *root = zsharp_copy_text(owner_root, strlen(owner_root));
                if (!resized || !root) { if (resized) cache->services = resized; free(root); snprintf(error, error_size, "out of memory"); goto cleanup; }
                cache->services = resized;
                resized[s].entry = service; resized[s].owner = (ZSharpProgram *)program; resized[s].root = root;
                cache->service_count++;
            }
        }
    }
    if (instruction->argument_count > 0) {
        cpp_arguments = (ZSharpCppValue *)calloc(
            instruction->argument_count, sizeof(*cpp_arguments));
        if (cpp_arguments == NULL) {
            snprintf(error, error_size, "out of memory");
            goto cleanup;
        }
    }
    for (index = 0; index < instruction->argument_count; index++) {
        if (arguments[index].type == ZVALUE_TEXT) {
            cpp_arguments[index].type = ZSHARP_CPP_TEXT;
            cpp_arguments[index].text = arguments[index].text;
        } else if (arguments[index].type == ZVALUE_NUMBER) {
            cpp_arguments[index].type = ZSHARP_CPP_NUMBER;
            cpp_arguments[index].number = strtod(arguments[index].number_text,
                                                  NULL);
        } else if (arguments[index].type == ZVALUE_STATUS) {
            cpp_arguments[index].type = ZSHARP_CPP_STATUS;
            cpp_arguments[index].number = arguments[index].number != 0;
        } else if (arguments[index].type == ZVALUE_NULL) {
            cpp_arguments[index].type = ZSHARP_CPP_NULL;
        } else {
            snprintf(error, error_size,
                     "%s arguments support text, number, status, and null",
                     label);
            goto cleanup;
        }
    }
    memset(&cpp_result, 0, sizeof(cpp_result));
    if (!entry(native_language == 2 ? ZSHARP_C_ABI_VERSION :
               ZSHARP_CPP_ABI_VERSION, instruction->call_function,
               cpp_arguments, instruction->argument_count, &cpp_result,
               cpp_error, sizeof(cpp_error))) {
        snprintf(error, error_size, "%s call %s:%s failed: %s",
                 label, instruction->call_file, instruction->call_function,
                 cpp_error[0] == '\0' ? "native function failed" : cpp_error);
        goto cleanup;
    }
    memset(result, 0, sizeof(*result));
    if (cpp_result.type == ZSHARP_CPP_TEXT) {
        char *copy = zsharp_copy_text(cpp_result.text == NULL ? "" :
                                     cpp_result.text,
                                     strlen(cpp_result.text == NULL ? "" :
                                            cpp_result.text));
        copy = heap_add_text(heap, copy);
        if (copy == NULL) {
            snprintf(error, error_size, "out of memory");
            goto cleanup;
        }
        result->type = ZVALUE_TEXT;
        result->text = copy;
    } else if (cpp_result.type == ZSHARP_CPP_NUMBER) {
        char buffer[512];
        char *end;
        char *copy;
        if (!isfinite(cpp_result.number)) {
            snprintf(error, error_size,
                     "%s returned a non-finite number", label);
            goto cleanup;
        }
        snprintf(buffer, sizeof(buffer), "%.17f", cpp_result.number);
        end = buffer + strlen(buffer) - 1;
        while (end > buffer && *end == '0') *end-- = '\0';
        if (*end == '.') *end = '\0';
        if (strcmp(buffer, "-0") == 0) {
            buffer[0] = '0';
            buffer[1] = '\0';
        }
        copy = zsharp_copy_text(buffer, strlen(buffer));
        copy = heap_add_text(heap, copy);
        if (copy == NULL) {
            snprintf(error, error_size, "out of memory");
            goto cleanup;
        }
        result->type = ZVALUE_NUMBER;
        result->number_text = copy;
        result->number = (int32_t)cpp_result.number;
    } else if (cpp_result.type == ZSHARP_CPP_STATUS) {
        result->type = ZVALUE_STATUS;
        result->number = cpp_result.number != 0.0;
    } else if (cpp_result.type == ZSHARP_CPP_NULL) {
        result->type = ZVALUE_NULL;
    } else {
        snprintf(error, error_size, "%s returned an unsupported value type",
                 label);
        goto cleanup;
    }
    ok = 1;
cleanup:
    free(cpp_arguments);
    return ok;
}

typedef struct LuaMemoryLimit {
    size_t used;
    size_t limit;
} LuaMemoryLimit;

typedef struct LuaDeadline {
    time_t expires;
} LuaDeadline;

static void *lua_limited_alloc(void *opaque, void *pointer, size_t old_size,
                               size_t new_size) {
    LuaMemoryLimit *memory = (LuaMemoryLimit *)opaque;
    void *resized;
    if (pointer == NULL) old_size = 0;
    if (new_size == 0) {
        free(pointer);
        memory->used = old_size > memory->used ? 0 : memory->used - old_size;
        return NULL;
    }
    if (new_size > old_size && new_size - old_size > memory->limit - memory->used)
        return NULL;
    resized = realloc(pointer, new_size);
    if (resized != NULL) {
        memory->used = old_size > memory->used ? new_size :
            memory->used - old_size + new_size;
    }
    return resized;
}

static void lua_timeout_hook(lua_State *state, lua_Debug *debug) {
    LuaDeadline *deadline = *(LuaDeadline **)lua_getextraspace(state);
    (void)debug;
    if (deadline != NULL && time(NULL) >= deadline->expires)
        luaL_error(state, "Lua execution exceeded the 5 second limit");
}

static int lua_traceback_handler(lua_State *state) {
    const char *message = lua_tostring(state, 1);
    luaL_traceback(state, state,
                   message == NULL ? "Lua error" : message, 1);
    return 1;
}

static int lua_failure(lua_State *state,
                       const ZSharpInstruction *instruction,
                       char *error, size_t error_size) {
    const char *message = lua_tostring(state, -1);
    snprintf(error, error_size, "Lua call %s:%s failed:\n%s",
             instruction->call_file, instruction->call_function,
             message == NULL ? "Lua error" : message);
    lua_pop(state, 1);
    return 0;
}

static int push_lua_argument(lua_State *state, const RuntimeValue *value,
                             char *error, size_t error_size) {
    size_t index;
    if (value->type == ZVALUE_TEXT) {
        lua_pushstring(state, value->text == NULL ? "" : value->text);
    } else if (value->type == ZVALUE_NUMBER) {
        lua_pushnumber(state, strtod(value->number_text == NULL ? "0" :
                                    value->number_text, NULL));
    } else if (value->type == ZVALUE_STATUS) {
        lua_pushboolean(state, value->number != 0);
    } else if (value->type == ZVALUE_NULL) {
        lua_pushnil(state);
    } else if (value->type == ZVALUE_TEXT_ARRAY ||
               value->type == ZVALUE_NUMBER_ARRAY) {
        size_t count = value->type == ZVALUE_TEXT_ARRAY
            ? value->array->text_item_count : value->array->number_item_count;
        lua_createtable(state, (int)count, 0);
        for (index = 0; index < count; index++) {
            if (value->type == ZVALUE_TEXT_ARRAY)
                lua_pushstring(state, value->array->text_items[index]);
            else
                lua_pushnumber(state, strtod(
                    value->array->number_items[index], NULL));
            lua_rawseti(state, -2, (lua_Integer)index + 1);
        }
    } else {
        snprintf(error, error_size,
                 "Lua arguments support text, number, status, null, and text/number arrays");
        return 0;
    }
    return 1;
}

static int read_lua_result(lua_State *state, RuntimeHeap *heap,
                           RuntimeValue *result, char *error,
                           size_t error_size) {
    size_t index;
    memset(result, 0, sizeof(*result));
    if (lua_type(state, -1) == LUA_TSTRING) {
        size_t length;
        const char *text = lua_tolstring(state, -1, &length);
        char *copy;
        if (memchr(text, '\0', length) != NULL) {
            snprintf(error, error_size,
                     "Lua returned text containing an embedded null byte");
            return 0;
        }
        copy = zsharp_copy_text(text, length);
        copy = heap_add_text(heap, copy);
        if (copy == NULL) return 0;
        result->type = ZVALUE_TEXT;
        result->text = copy;
    } else if (lua_type(state, -1) == LUA_TBOOLEAN) {
        result->type = ZVALUE_STATUS;
        result->number = lua_toboolean(state, -1);
    } else if (lua_type(state, -1) == LUA_TNUMBER) {
        char buffer[64];
        char *copy;
        double number = (double)lua_tonumber(state, -1);
        snprintf(buffer, sizeof(buffer), "%.17g", number);
        copy = zsharp_copy_text(buffer, strlen(buffer));
        copy = heap_add_text(heap, copy);
        if (copy == NULL) return 0;
        result->type = ZVALUE_NUMBER;
        result->number_text = copy;
        result->number = (int32_t)number;
    } else if (lua_type(state, -1) == LUA_TTABLE) {
        lua_Unsigned item_count = lua_rawlen(state, -1);
        int array_type = 0;
        ZSharpVariable *array;
        if (item_count > 100000) {
            snprintf(error, error_size,
                     "Lua returned an excessively large array");
            return 0;
        }
        array = (ZSharpVariable *)calloc(1, sizeof(*array));
        if (array == NULL) return 0;
        array->name = "Lua result";
        for (index = 0; index < (size_t)item_count; index++) {
            int type;
            lua_rawgeti(state, -1, (lua_Integer)index + 1);
            type = lua_type(state, -1);
            if (array_type == 0)
                array_type = type == LUA_TSTRING ? ZVALUE_TEXT_ARRAY :
                             type == LUA_TNUMBER ? ZVALUE_NUMBER_ARRAY : -1;
            if ((array_type == ZVALUE_TEXT_ARRAY && type != LUA_TSTRING) ||
                (array_type == ZVALUE_NUMBER_ARRAY && type != LUA_TNUMBER) ||
                array_type < 0) {
                lua_pop(state, 1);
                free_runtime_array(array);
                snprintf(error, error_size,
                         "Lua arrays must contain only text or only numbers");
                return 0;
            }
            if (array_type == ZVALUE_TEXT_ARRAY) {
                size_t length;
                const char *text = lua_tolstring(state, -1, &length);
                char *copy = memchr(text, '\0', length) == NULL
                    ? zsharp_copy_text(text, length) : NULL;
                char **resized = copy == NULL ? NULL : (char **)realloc(
                    array->text_items,
                    (array->text_item_count + 1) * sizeof(*resized));
                if (resized == NULL) {
                    free(copy); lua_pop(state, 1); free_runtime_array(array);
                    return 0;
                }
                array->text_items = resized;
                array->text_items[array->text_item_count++] = copy;
            } else {
                char buffer[64];
                char *copy;
                char **resized;
                snprintf(buffer, sizeof(buffer), "%.17g",
                         (double)lua_tonumber(state, -1));
                copy = zsharp_copy_text(buffer, strlen(buffer));
                resized = copy == NULL ? NULL : (char **)realloc(
                    array->number_items,
                    (array->number_item_count + 1) * sizeof(*resized));
                if (resized == NULL) {
                    free(copy); lua_pop(state, 1); free_runtime_array(array);
                    return 0;
                }
                array->number_items = resized;
                array->number_items[array->number_item_count++] = copy;
            }
            lua_pop(state, 1);
        }
        if (array_type == 0) array_type = ZVALUE_TEXT_ARRAY;
        array->type = (ZSharpValueType)array_type;
        if (heap_add_array(heap, array) == NULL) return 0;
        result->type = array->type;
        result->array = array;
    } else if (lua_isnil(state, -1)) {
        result->type = ZVALUE_NULL;
    } else {
        snprintf(error, error_size,
                 "Lua returned an unsupported %s value",
                 luaL_typename(state, -1));
        return 0;
    }
    return 1;
}

static int execute_lua_call(const ZSharpProgram *program,
                            const ZSharpInstruction *instruction,
                            const RuntimeValue *arguments,
                            const char *project_root, RuntimeHeap *heap,
                            RuntimeValue *result, char *error,
                            size_t error_size) {
    const char *module_name = instruction->call_file;
    size_t project_length = program->project_id == NULL ? 0 :
        strlen(program->project_id);
    char relative[1024], path[2048];
    size_t index;
    LuaMemoryLimit memory = {0, 64u * 1024u * 1024u};
    LuaDeadline deadline;
    lua_State *state;
    int module_is_table = 0;
    int error_handler;
    int function_index;
    int ok = 0;
    if (project_length > 0 &&
        strncmp(module_name, program->project_id, project_length) == 0 &&
        module_name[project_length] == '.')
        module_name += project_length + 1;
    snprintf(relative, sizeof(relative), "%s", module_name);
    for (index = 0; relative[index] != '\0'; index++)
        if (relative[index] == '.') relative[index] =
#ifdef _WIN32
            '\\';
#else
            '/';
#endif
    snprintf(path, sizeof(path), "%s%c%s.lua", project_root,
#ifdef _WIN32
             '\\',
#else
             '/',
#endif
             relative);
    state = lua_newstate(lua_limited_alloc, &memory, (unsigned)time(NULL));
    if (state == NULL) {
        snprintf(error, error_size, "could not create the Lua runtime");
        return 0;
    }
    deadline.expires = time(NULL) + 5;
    *(LuaDeadline **)lua_getextraspace(state) = &deadline;
    lua_sethook(state, lua_timeout_hook, LUA_MASKCOUNT, 10000);
    luaL_openlibs(state);
    if (luaL_loadfile(state, path) != LUA_OK) {
        lua_failure(state, instruction, error, error_size);
        goto cleanup;
    }
    lua_pushcfunction(state, lua_traceback_handler);
    lua_insert(state, -2);
    error_handler = lua_gettop(state) - 1;
    if (lua_pcall(state, 0, 1, error_handler) != LUA_OK) {
        lua_failure(state, instruction, error, error_size);
        goto cleanup;
    }
    lua_remove(state, error_handler);
    module_is_table = lua_istable(state, -1);
    if (module_is_table)
        lua_getfield(state, -1, instruction->call_function);
    else {
        lua_pop(state, 1);
        lua_getglobal(state, instruction->call_function);
    }
    if (!lua_isfunction(state, -1)) {
        snprintf(error, error_size,
                 "Lua module '%s' has no exported function '%s'",
                 instruction->call_file, instruction->call_function);
        goto cleanup;
    }
    function_index = lua_gettop(state);
    for (index = 0; index < instruction->argument_count; index++)
        if (!push_lua_argument(state, &arguments[index], error, error_size))
            goto cleanup;
    lua_pushcfunction(state, lua_traceback_handler);
    lua_insert(state, function_index);
    error_handler = function_index;
    if (lua_pcall(state, (int)instruction->argument_count, 1,
                  error_handler) != LUA_OK) {
        lua_failure(state, instruction, error, error_size);
        goto cleanup;
    }
    lua_remove(state, error_handler);
    if (!read_lua_result(state, heap, result, error, error_size)) goto cleanup;
    ok = 1;
cleanup:
    if (!ok && error[0] == '\0') snprintf(error, error_size, "out of memory");
    lua_close(state);
    return ok;
}

static int javascript_exception(JSContext *context,
                                const ZSharpInstruction *instruction,
                                char *error, size_t error_size) {
    JSValue exception = JS_GetException(context);
    JSValue stack = JS_GetPropertyStr(context, exception, "stack");
    const char *message = JS_ToCString(context, exception);
    const char *trace = JS_IsException(stack) ? NULL :
        JS_ToCString(context, stack);
    snprintf(error, error_size, "JavaScript call %s:%s failed:\n%s%s%s",
             instruction->call_file, instruction->call_function,
             message == NULL ? "JavaScript exception" : message,
             trace == NULL ? "" : "\n", trace == NULL ? "" : trace);
    if (trace != NULL) JS_FreeCString(context, trace);
    if (message != NULL) JS_FreeCString(context, message);
    JS_FreeValue(context, stack);
    JS_FreeValue(context, exception);
    return 0;
}

typedef struct JavaScriptDeadline {
    time_t expires;
} JavaScriptDeadline;

static int javascript_interrupt(JSRuntime *runtime, void *opaque) {
    JavaScriptDeadline *deadline = (JavaScriptDeadline *)opaque;
    (void)runtime;
    return deadline != NULL && time(NULL) >= deadline->expires;
}

/* Reuse the bundled RegExp engine without evaluating user input as code.
 * Each call owns its context, so concurrent Z# tasks cannot race JS state. */
static int execute_regex(const ZSharpInstruction *instruction,
                         const RuntimeValue *arguments, RuntimeHeap *heap,
                         RuntimeValue *result, char *error, size_t error_size) {
    static const char code[] =
        "(function(text,pattern,replacement,flags,kind){"
        "if(/[^gimsu]/.test(flags))throw new Error('supported flags: g, i, m, s, u');"
        "if(kind!==1&&!flags.includes('g'))flags+='g';"
        "const re=new RegExp(pattern,flags);"
        "if(kind===1)return re.test(text);"
        "if(kind===3)return text.replace(re,replacement);"
        "const out=[];for(const m of text.matchAll(re)){"
        "if(out.length===100000)throw new Error('too many matches (maximum 100000)');"
        "out.push(m[0]);}return out;})";
    JSRuntime *rt=NULL;
    JSContext *ctx=NULL;
    JSValue fn=JS_UNDEFINED, returned=JS_UNDEFINED, values[5];
    JavaScriptDeadline deadline;
    ZSharpVariable *array=NULL;
    size_t i;
    int ok=0;
    for(i=0;i<5;i++) values[i]=JS_UNDEFINED;
    for(i=0;i<instruction->argument_count;i++) {
        if(arguments[i].type!=ZVALUE_TEXT) {
            snprintf(error,error_size,"Regex arguments must be text");return 0;
        }
    }
    rt=JS_NewRuntime();if(!rt)goto done;
    JS_SetMemoryLimit(rt,16u*1024u*1024u);
    JS_SetMaxStackSize(rt,1024u*1024u);
    deadline.expires=time(NULL)+2;
    JS_SetInterruptHandler(rt,javascript_interrupt,&deadline);
    ctx=JS_NewContext(rt);if(!ctx)goto done;
    fn=JS_Eval(ctx,code,sizeof(code)-1,"Regex",JS_EVAL_TYPE_GLOBAL);
    if(JS_IsException(fn))goto exception;
    values[0]=JS_NewString(ctx,arguments[0].text);
    values[1]=JS_NewString(ctx,arguments[1].text);
    values[2]=JS_NewString(ctx,instruction->number_operand==3?arguments[2].text:"");
    values[3]=JS_NewString(ctx,instruction->argument_count==(instruction->number_operand==3?4u:3u)
        ? arguments[instruction->argument_count-1].text:"");
    values[4]=JS_NewInt32(ctx,instruction->number_operand);
    for(i=0;i<5;i++)if(JS_IsException(values[i]))goto exception;
    returned=JS_Call(ctx,fn,JS_UNDEFINED,5,values);
    if(JS_IsException(returned))goto exception;
    memset(result,0,sizeof(*result));
    if(instruction->number_operand==1) {
        result->type=ZVALUE_STATUS;result->number=JS_ToBool(ctx,returned);
    } else if(instruction->number_operand==3) {
        size_t length;
        const char *text=JS_ToCStringLen(ctx,&length,returned);
        if(!text)goto exception;
        if(memchr(text,0,length)) {JS_FreeCString(ctx,text);snprintf(error,error_size,"Regex result contains an unsupported NUL character");goto done;}
        result->text=heap_add_text(heap,zsharp_copy_text(text,length));
        JS_FreeCString(ctx,text);
        if(!result->text)goto done;
        result->type=ZVALUE_TEXT;
    } else {
        uint32_t count;
        JSValue length=JS_GetPropertyStr(ctx,returned,"length");
        int converted=JS_ToUint32(ctx,&count,length);JS_FreeValue(ctx,length);
        if(converted<0)goto exception;
        if(count>100000){snprintf(error,error_size,"Regex returned too many matches");goto done;}
        array=calloc(1,sizeof(*array));if(!array)goto done;
        array->name="Regex.matches";array->type=ZVALUE_TEXT_ARRAY;
        array->text_items=calloc(count?count:1,sizeof(char*));if(!array->text_items)goto done;
        for(i=0;i<count;i++) {
            JSValue item=JS_GetPropertyUint32(ctx,returned,(uint32_t)i);
            size_t length;const char *text=JS_ToCStringLen(ctx,&length,item);
            JS_FreeValue(ctx,item);
            if(!text)goto exception;
            if(memchr(text,0,length)){JS_FreeCString(ctx,text);snprintf(error,error_size,"Regex match contains an unsupported NUL character");goto done;}
            array->text_items[i]=zsharp_copy_text(text,length);
            JS_FreeCString(ctx,text);
            if(!array->text_items[i])goto done;
            array->text_item_count++;
        }
        result->array=heap_add_array(heap,array);array=NULL;
        if(!result->array)goto done;
        result->type=ZVALUE_TEXT_ARRAY;
    }
    ok=1;goto done;
exception:
    {
        JSValue ex=JS_GetException(ctx);
        const char *message=JS_ToCString(ctx,ex);
        snprintf(error,error_size,"Regex failed: %s",message?message:"execution interrupted or out of memory");
        if(message)JS_FreeCString(ctx,message);
        JS_FreeValue(ctx,ex);
    }
done:
    if(array)free_runtime_array(array);
    if(ctx){for(i=0;i<5;i++)JS_FreeValue(ctx,values[i]);JS_FreeValue(ctx,returned);JS_FreeValue(ctx,fn);JS_FreeContext(ctx);}
    if(rt)JS_FreeRuntime(rt);
    if(!ok && !error[0])snprintf(error,error_size,"Regex could not allocate its result");
    return ok;
}

/* Keep source offsets intact so QuickJS line/column diagnostics still point
   at the author's file. Only blank module export keywords that occur in code;
   an `export` inside a comment, string, or template literal is data. */
static void javascript_expose_exports(char *source, size_t length) {
    enum { JS_CODE, JS_SINGLE, JS_DOUBLE, JS_TEMPLATE, JS_LINE_COMMENT,
           JS_BLOCK_COMMENT } state = JS_CODE;
    size_t index;
    for (index = 0; index < length; index++) {
        char current = source[index];
        char next = index + 1 < length ? source[index + 1] : '\0';
        if (state == JS_LINE_COMMENT) {
            if (current == '\n' || current == '\r') state = JS_CODE;
            continue;
        }
        if (state == JS_BLOCK_COMMENT) {
            if (current == '*' && next == '/') state = JS_CODE, index++;
            continue;
        }
        if (state != JS_CODE) {
            if (current == '\\') {
                index++;
                continue;
            }
            if ((state == JS_SINGLE && current == '\'') ||
                (state == JS_DOUBLE && current == '"') ||
                (state == JS_TEMPLATE && current == '`')) state = JS_CODE;
            continue;
        }
        if (current == '/' && next == '/') {
            state = JS_LINE_COMMENT;
            index++;
            continue;
        }
        if (current == '/' && next == '*') {
            state = JS_BLOCK_COMMENT;
            index++;
            continue;
        }
        if (current == '\'') { state = JS_SINGLE; continue; }
        if (current == '"') { state = JS_DOUBLE; continue; }
        if (current == '`') { state = JS_TEMPLATE; continue; }
        if (index + 6 <= length && memcmp(source + index, "export", 6) == 0 &&
            (index == 0 || !((source[index - 1] >= 'a' && source[index - 1] <= 'z') ||
                             (source[index - 1] >= 'A' && source[index - 1] <= 'Z') ||
                             (source[index - 1] >= '0' && source[index - 1] <= '9') ||
                             source[index - 1] == '_' || source[index - 1] == '$')) &&
            (index + 6 == length || !((source[index + 6] >= 'a' && source[index + 6] <= 'z') ||
                                      (source[index + 6] >= 'A' && source[index + 6] <= 'Z') ||
                                      (source[index + 6] >= '0' && source[index + 6] <= '9') ||
                                      source[index + 6] == '_' || source[index + 6] == '$'))) {
            size_t after = index + 6;
            memset(source + index, ' ', 6);
            while (after < length && (source[after] == ' ' || source[after] == '\t')) after++;
            if (after + 7 <= length && memcmp(source + after, "default", 7) == 0) {
                memset(source + after, ' ', 7);
            }
            index += 5;
        }
    }
}

static int execute_javascript_call(const ZSharpProgram *program,
                                   const ZSharpInstruction *instruction,
                                   const RuntimeValue *arguments,
                                   const char *project_root,
                                   RuntimeHeap *heap, RuntimeValue *result,
                                   char *error, size_t error_size) {
    const char *module_name = instruction->call_file;
    size_t project_length = program->project_id == NULL ? 0 :
        strlen(program->project_id);
    char relative[1024];
    char path[2048];
    FILE *file;
    long length;
    char *source;
    size_t index;
    JSRuntime *runtime = NULL;
    JSContext *context = NULL;
    JSValue evaluated = JS_UNDEFINED;
    JSValue global = JS_UNDEFINED;
    JSValue function = JS_UNDEFINED;
    JSValue returned = JS_UNDEFINED;
    JSValue *values = NULL;
    JavaScriptDeadline deadline;
    int ok = 0;
    if (project_length > 0 &&
        strncmp(module_name, program->project_id, project_length) == 0 &&
        module_name[project_length] == '.')
        module_name += project_length + 1;
    snprintf(relative, sizeof(relative), "%s", module_name);
    for (index = 0; relative[index] != '\0'; index++)
        if (relative[index] == '.') relative[index] =
#ifdef _WIN32
            '\\';
#else
            '/';
#endif
    snprintf(path, sizeof(path), "%s%c%s.js", project_root,
#ifdef _WIN32
             '\\',
#else
             '/',
#endif
             relative);
    file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0 ||
        (length = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) {
        if (file != NULL) fclose(file);
        snprintf(error, error_size, "could not read JavaScript module '%s'",
                 path);
        return 0;
    }
    source = (char *)malloc((size_t)length + 1);
    if (source == NULL || fread(source, 1, (size_t)length, file) !=
                              (size_t)length) {
        fclose(file);
        free(source);
        snprintf(error, error_size, "could not read JavaScript module '%s'",
                 path);
        return 0;
    }
    fclose(file);
    source[length] = '\0';
    javascript_expose_exports(source, (size_t)length);
    runtime = JS_NewRuntime();
    if (runtime == NULL) goto cleanup;
    JS_SetMemoryLimit(runtime, 64u * 1024u * 1024u);
    JS_SetMaxStackSize(runtime, 1024u * 1024u);
    deadline.expires = time(NULL) + 5;
    JS_SetInterruptHandler(runtime, javascript_interrupt, &deadline);
    context = JS_NewContext(runtime);
    if (context == NULL) goto cleanup;
    evaluated = JS_Eval(context, source, (size_t)length, path,
                        JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(evaluated)) {
        javascript_exception(context, instruction, error, error_size);
        goto cleanup;
    }
    global = JS_GetGlobalObject(context);
    function = JS_GetPropertyStr(context, global,
                                 instruction->call_function);
    if (!JS_IsFunction(context, function)) {
        snprintf(error, error_size,
                 "JavaScript module '%s' has no exported function '%s'",
                 instruction->call_file, instruction->call_function);
        goto cleanup;
    }
    if (instruction->argument_count > 0) {
        values = (JSValue *)calloc(instruction->argument_count,
                                   sizeof(*values));
        if (values == NULL) goto cleanup;
    }
    for (index = 0; index < instruction->argument_count; index++) {
        if (arguments[index].type == ZVALUE_TEXT)
            values[index] = JS_NewString(context,
                arguments[index].text == NULL ? "" : arguments[index].text);
        else if (arguments[index].type == ZVALUE_NUMBER)
            values[index] = JS_NewFloat64(context,
                strtod(arguments[index].number_text, NULL));
        else if (arguments[index].type == ZVALUE_STATUS)
            values[index] = JS_NewBool(context, arguments[index].number != 0);
        else if (arguments[index].type == ZVALUE_NULL)
            values[index] = JS_NULL;
        else if (arguments[index].type == ZVALUE_TEXT_ARRAY ||
                 arguments[index].type == ZVALUE_NUMBER_ARRAY) {
            size_t item_count = arguments[index].type == ZVALUE_TEXT_ARRAY
                ? arguments[index].array->text_item_count
                : arguments[index].array->number_item_count;
            size_t item_index;
            values[index] = JS_NewArray(context);
            if (JS_IsException(values[index])) goto cleanup;
            for (item_index = 0; item_index < item_count; item_index++) {
                JSValue item = arguments[index].type == ZVALUE_TEXT_ARRAY
                    ? JS_NewString(context,
                        arguments[index].array->text_items[item_index])
                    : JS_NewFloat64(context, strtod(
                        arguments[index].array->number_items[item_index],
                        NULL));
                if (JS_IsException(item) || JS_SetPropertyUint32(
                        context, values[index], (uint32_t)item_index,
                        item) < 0) {
                    if (JS_IsException(item)) JS_FreeValue(context, item);
                    goto cleanup;
                }
            }
        }
        else {
            snprintf(error, error_size,
                     "JavaScript arguments support text, number, status, null, and text/number arrays");
            goto cleanup;
        }
    }
    returned = JS_Call(context, function, global,
                       (int)instruction->argument_count, values);
    if (JS_IsException(returned)) {
        javascript_exception(context, instruction, error, error_size);
        goto cleanup;
    }
    if (JS_IsPromise(returned)) {
        while (JS_PromiseState(context, returned) == JS_PROMISE_PENDING) {
            JSContext *job_context = NULL;
            int jobs = JS_ExecutePendingJob(runtime, &job_context);
            if (jobs < 0) {
                javascript_exception(job_context == NULL ? context : job_context,
                                     instruction, error, error_size);
                goto cleanup;
            }
            if (jobs == 0) {
                snprintf(error, error_size,
                         "JavaScript call %s:%s returned a promise that cannot resolve without an external event loop",
                         instruction->call_file, instruction->call_function);
                goto cleanup;
            }
        }
        if (JS_PromiseState(context, returned) == JS_PROMISE_REJECTED) {
            JSValue reason = JS_PromiseResult(context, returned);
            const char *message = JS_ToCString(context, reason);
            snprintf(error, error_size, "JavaScript call %s:%s rejected: %s",
                     instruction->call_file, instruction->call_function,
                     message == NULL ? "Promise rejected" : message);
            if (message != NULL) JS_FreeCString(context, message);
            JS_FreeValue(context, reason);
            goto cleanup;
        } else {
            JSValue resolved = JS_PromiseResult(context, returned);
            JS_FreeValue(context, returned);
            returned = resolved;
        }
    }
    memset(result, 0, sizeof(*result));
    if (JS_IsString(returned)) {
        const char *text = JS_ToCString(context, returned);
        char *copy = text == NULL ? NULL :
            zsharp_copy_text(text, strlen(text));
        if (text != NULL) JS_FreeCString(context, text);
        copy = heap_add_text(heap, copy);
        if (copy == NULL) goto cleanup;
        result->type = ZVALUE_TEXT;
        result->text = copy;
    } else if (JS_IsBool(returned)) {
        result->type = ZVALUE_STATUS;
        result->number = JS_ToBool(context, returned);
    } else if (JS_IsNumber(returned)) {
        double number;
        char buffer[64];
        char *copy;
        if (JS_ToFloat64(context, &number, returned) != 0) goto cleanup;
        snprintf(buffer, sizeof(buffer), "%.17g", number);
        copy = zsharp_copy_text(buffer, strlen(buffer));
        copy = heap_add_text(heap, copy);
        if (copy == NULL) goto cleanup;
        result->type = ZVALUE_NUMBER;
        result->number_text = copy;
        result->number = (int32_t)number;
    } else if (JS_IsArray(returned)) {
        int64_t item_count = 0;
        int array_type = 0;
        ZSharpVariable *array;
        if (JS_GetLength(context, returned, &item_count) < 0 ||
            item_count < 0 || item_count > 100000) {
            snprintf(error, error_size,
                     "JavaScript returned an invalid or excessively large array");
            goto cleanup;
        }
        array = (ZSharpVariable *)calloc(1, sizeof(*array));
        if (array == NULL) goto cleanup;
        array->name = "JavaScript result";
        for (index = 0; index < (size_t)item_count; index++) {
            JSValue item = JS_GetPropertyUint32(context, returned,
                                                (uint32_t)index);
            if (JS_IsException(item)) {
                free_runtime_array(array);
                javascript_exception(context, instruction, error, error_size);
                goto cleanup;
            }
            if (array_type == 0)
                array_type = JS_IsString(item) ? ZVALUE_TEXT_ARRAY
                    : JS_IsNumber(item) ? ZVALUE_NUMBER_ARRAY : -1;
            if ((array_type == ZVALUE_TEXT_ARRAY && !JS_IsString(item)) ||
                (array_type == ZVALUE_NUMBER_ARRAY && !JS_IsNumber(item)) ||
                array_type < 0) {
                JS_FreeValue(context, item);
                free_runtime_array(array);
                snprintf(error, error_size,
                         "JavaScript arrays must contain only text or only numbers");
                goto cleanup;
            }
            if (array_type == ZVALUE_TEXT_ARRAY) {
                const char *text = JS_ToCString(context, item);
                char *copy = text == NULL ? NULL :
                    zsharp_copy_text(text, strlen(text));
                char **resized;
                if (text != NULL) JS_FreeCString(context, text);
                resized = copy == NULL ? NULL : (char **)realloc(
                    array->text_items,
                    (array->text_item_count + 1) * sizeof(*resized));
                if (resized == NULL) {
                    free(copy);
                    JS_FreeValue(context, item);
                    free_runtime_array(array);
                    goto cleanup;
                }
                array->text_items = resized;
                array->text_items[array->text_item_count++] = copy;
            } else {
                double number;
                char buffer[64];
                char *copy;
                char **resized;
                if (JS_ToFloat64(context, &number, item) != 0) {
                    JS_FreeValue(context, item);
                    free_runtime_array(array);
                    goto cleanup;
                }
                snprintf(buffer, sizeof(buffer), "%.17g", number);
                copy = zsharp_copy_text(buffer, strlen(buffer));
                resized = copy == NULL ? NULL : (char **)realloc(
                    array->number_items,
                    (array->number_item_count + 1) * sizeof(*resized));
                if (resized == NULL) {
                    free(copy);
                    JS_FreeValue(context, item);
                    free_runtime_array(array);
                    goto cleanup;
                }
                array->number_items = resized;
                array->number_items[array->number_item_count++] = copy;
            }
            JS_FreeValue(context, item);
        }
        if (array_type == 0) array_type = ZVALUE_TEXT_ARRAY;
        array->type = (ZSharpValueType)array_type;
        if (heap_add_array(heap, array) == NULL) goto cleanup;
        result->type = array->type;
        result->array = array;
    } else if (JS_IsNull(returned) || JS_IsUndefined(returned)) {
        result->type = ZVALUE_NULL;
    } else {
        snprintf(error, error_size,
                 "JavaScript returned an unsupported object value");
        goto cleanup;
    }
    ok = 1;
cleanup:
    if (!ok && error[0] == '\0') snprintf(error, error_size, "out of memory");
    if (context != NULL) {
        for (index = 0; values != NULL &&
                        index < instruction->argument_count; index++)
            JS_FreeValue(context, values[index]);
        JS_FreeValue(context, returned);
        JS_FreeValue(context, function);
        JS_FreeValue(context, global);
        JS_FreeValue(context, evaluated);
        JS_FreeContext(context);
    }
    if (runtime != NULL) JS_FreeRuntime(runtime);
    free(values);
    free(source);
    return ok;
}

static RuntimeObject *create_object_from_values(
    ZSharpProgram *program, const char *object_type,
    const RuntimeValue *arguments, size_t argument_count, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, RuntimeModuleCache *module_cache, unsigned depth,
    char *error, size_t error_size);

static char *heap_take_text(RuntimeHeap *heap, char *text, size_t length) {
    enum { small_text_limit = 128, first_block_size = 512, max_block_size = 16384 };
    char **resized;
    /* Small numbers and strings dominate tight loops. Store them together
       while keeping their addresses stable. Large buffers transfer ownership
       directly to avoid holding both copies of a file in RAM. */
    if (length <= small_text_limit) {
        RuntimeTextBlock *block = heap->text_block;
        char *owned;
        if (block == NULL || length > block->capacity - block->used) {
            size_t capacity = block == NULL ? first_block_size : block->capacity;
            if (block != NULL && capacity < max_block_size) capacity *= 2;
            block = malloc(sizeof(*block) + capacity);
            if (block == NULL) {
                free(text);
                return NULL;
            }
            block->previous = heap->text_block;
            block->capacity = capacity;
            block->used = 0;
            heap->text_block = block;
        }
        owned = block->bytes + block->used;
        memcpy(owned, text, length);
        block->used += length;
        free(text);
        return owned;
    }
    resized = realloc(heap->texts,
                      (heap->text_count + 1) * sizeof(*heap->texts));
    if (resized == NULL) {
        free(text);
        return NULL;
    }
    heap->texts = resized;
    heap->texts[heap->text_count++] = text;
    return text;
}

static char *heap_add_text(RuntimeHeap *heap, char *text) {
    return text == NULL ? NULL : heap_take_text(heap, text, strlen(text) + 1);
}

static ZSharpVariable *heap_add_array(RuntimeHeap *heap,
                                      ZSharpVariable *array) {
    ZSharpVariable **resized = (ZSharpVariable **)realloc(
        heap->arrays, (heap->array_count + 1) * sizeof(*heap->arrays));
    if (resized == NULL) {
        free_runtime_array(array);
        return NULL;
    }
    heap->arrays = resized;
    heap->arrays[heap->array_count++] = array;
    return array;
}

static void free_runtime_array(ZSharpVariable *array) {
    size_t index;
    if (array == NULL) return;
    for (index = 0; index < array->text_item_count; index++)
        free(array->text_items[index]);
    for (index = 0; index < array->number_item_count; index++)
        free(array->number_items[index]);
    free(array->text_items);
    free(array->number_items);
    free(array->object_items);
    free(array);
}

static RuntimeObject *heap_add_object(RuntimeHeap *heap,
                                      RuntimeObject *object) {
    RuntimeObject **resized = (RuntimeObject **)realloc(
        heap->objects, (heap->object_count + 1) * sizeof(*heap->objects));
    if (resized == NULL) {
        free(object->fields);
        free(object);
        return NULL;
    }
    heap->objects = resized;
    heap->objects[heap->object_count++] = object;
    return object;
}

static int runtime_array_length(RuntimeHeap *heap, RuntimeValue *value,
                                char *error, size_t error_size) {
    size_t count;
    char buffer[32];
    char *copy;
    if (value->type == ZVALUE_TEXT_ARRAY) {
        count = value->array->text_item_count;
    } else if (value->type == ZVALUE_NUMBER_ARRAY) {
        count = value->array->number_item_count;
    } else if (value->type == ZVALUE_OBJECT_ARRAY) {
        count = value->array->object_item_count;
    } else if (value->type == ZVALUE_JSON_ARRAY) {
        count = value->object->field_count;
    } else {
        snprintf(error, error_size, "Length is only available on arrays");
        return 0;
    }
    snprintf(buffer, sizeof(buffer), "%zu", count);
    copy = zsharp_copy_text(buffer, strlen(buffer));
    if (copy == NULL || (copy = heap_add_text(heap, copy)) == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    value->type = ZVALUE_NUMBER;
    value->number_text = copy;
    return 1;
}

static int coerce_number_to_text(RuntimeHeap *heap, RuntimeValue *value,
                                 char *error, size_t error_size) {
    char *copy;
    if (value->type != ZVALUE_NUMBER) return 1;
    copy = zsharp_copy_text(value->number_text, strlen(value->number_text));
    copy = heap_add_text(heap, copy);
    if (copy == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    value->type = ZVALUE_TEXT;
    value->text = copy;
    return 1;
}

/* Concatenation immediately copies both operands into the result. */
static const char *concat_text(const RuntimeValue *value) {
    if (value->type == ZVALUE_TEXT) return value->text;
    if (value->type == ZVALUE_NUMBER) return value->number_text;
    if (value->type == ZVALUE_STATUS) return value->number ? "alive" : "dead";
    if (value->type == ZVALUE_NULL) return "null";
    return NULL;
}

static uint64_t random_bits(void) {
    static _Thread_local uint64_t state;
    if (state == 0) {
        state = ((uint64_t)time(NULL) << 32) ^
                (uint64_t)(uintptr_t)&state ^ 0x9E3779B97F4A7C15ULL;
    }
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return state * 2685821657736338717ULL;
}

static double random_unit(void) {
    return (double)(random_bits() >> 11) * (1.0 / 9007199254740992.0);
}

static void heap_rewind_text(RuntimeHeap *heap, RuntimeTextBlock *block,
                             size_t used, size_t text_count) {
    while (heap->text_block != block) {
        RuntimeTextBlock *discard = heap->text_block;
        heap->text_block = discard->previous;
        free(discard);
    }
    if (block != NULL) block->used = used;
    while (heap->text_count > text_count)
        free(heap->texts[--heap->text_count]);
}

static void heap_free(RuntimeHeap *heap) {
    size_t index;
    heap_rewind_text(heap, NULL, 0, 0);
    free(heap->texts);
    for (index = 0; index < heap->array_count; index++) {
        free_runtime_array(heap->arrays[index]);
    }
    free(heap->arrays);
    for (index = 0; index < heap->object_count; index++) {
        free(heap->objects[index]->fields);
        free(heap->objects[index]);
    }
    free(heap->objects);
}

static ZSharpJsonSchema *find_json_schema(ZSharpRoom *room,
                                          const char *name) {
    size_t index;
    for (index = 0; index < room->json_schema_count; index++) {
        if (strcmp(room->json_schemas[index].name, name) == 0)
            return &room->json_schemas[index];
    }
    return NULL;
}

#include "language/json_text.inc"

static int json_project_path(const char *project_root, const char *relative,
                             char *path, size_t path_size) {
    if (relative == NULL || relative[0] == '\0' ||
        relative[0] == '/' || relative[0] == '\\' ||
        (strlen(relative) > 1 && relative[1] == ':') ||
        strstr(relative, "..") != NULL) return 0;
    return snprintf(path, path_size, "%s/%s", project_root, relative) > 0 &&
           strlen(path) < path_size;
}

static int read_project_text(const char *project_root, const char *relative,
                             RuntimeHeap *heap, RuntimeValue *output,
                             char *error, size_t error_size) {
    char path[4096];
    FILE *file;
    long length;
    char *contents;
    if (!json_project_path(project_root, relative, path, sizeof(path))) {
        snprintf(error, error_size,
                 "File.read requires a safe project-relative path");
        return 0;
    }
    file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0 ||
        (length = ftell(file)) < 0 || length > 16 * 1024 * 1024 ||
        fseek(file, 0, SEEK_SET) != 0) {
        if (file != NULL) fclose(file);
        snprintf(error, error_size, "could not read file '%s'", relative);
        return 0;
    }
    contents = (char *)malloc((size_t)length + 1);
    if (contents == NULL ||
        fread(contents, 1, (size_t)length, file) != (size_t)length) {
        free(contents); fclose(file);
        snprintf(error, error_size, "could not read file '%s'", relative);
        return 0;
    }
    fclose(file);
    contents[length] = '\0';
    output->type = ZVALUE_TEXT;
    output->text = heap_take_text(heap, contents, (size_t)length + 1);
    if (output->text == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    return 1;
}

static int project_file_exists(const char *project_root, const char *relative,
                               int *exists, char *error, size_t error_size) {
    char path[4096];
    FILE *file;
    if (!json_project_path(project_root, relative, path, sizeof(path))) {
        snprintf(error, error_size,
                 "File.exists requires a safe project-relative path");
        return 0;
    }
    file = fopen(path, "rb");
    *exists = file != NULL;
    if (file != NULL) fclose(file);
    return 1;
}

static int compare_search_paths(const void *a,const void *b) {
    return strcmp(*(const char *const *)a,*(const char *const *)b);
}

static int write_project_text(const char *project_root, const char *relative,
                              const char *contents, int append,
                              char *error, size_t error_size) {
    char path[4096];
    FILE *file;
    size_t length = strlen(contents);
    int close_result;
    if (!json_project_path(project_root, relative, path, sizeof(path))) {
        snprintf(error, error_size,
                 "File.%s requires a safe project-relative path",
                 append ? "append" : "write");
        return 0;
    }
    file = fopen(path, append ? "ab" : "wb");
    if (file == NULL) {
        snprintf(error, error_size, "could not %s file '%s'",
                 append ? "append to" : "write", relative);
        return 0;
    }
    if (fwrite(contents, 1, length, file) != length) {
        fclose(file);
        snprintf(error, error_size, "could not %s file '%s'",
                 append ? "append to" : "write", relative);
        return 0;
    }
    close_result = fclose(file);
    if (close_result != 0) {
        snprintf(error, error_size, "could not finish writing file '%s'",
                 relative);
        return 0;
    }
    return 1;
}



static ZSharpVariable *parse_json_array(const char **cursor,
                                       const ZSharpJsonField *field,
                                       JsonBudget *budget, char *error,
                                       size_t error_size) {
    ZSharpVariable *array;
    char ***items;
    size_t *count;
    size_t capacity = 0;
    if (**cursor != '[') return NULL;
    array = (ZSharpVariable *)calloc(1, sizeof(*array));
    if (array == NULL) goto no_memory;
    array->name = field->name;
    array->type = field->type;
    items = field->type == ZVALUE_TEXT_ARRAY
        ? &array->text_items : &array->number_items;
    count = field->type == ZVALUE_TEXT_ARRAY
        ? &array->text_item_count : &array->number_item_count;
    *cursor = json_skip_space(*cursor + 1);
    if (**cursor != ']') {
        for (;;) {
            if (*count == JSON_MAX_ARRAY_ITEMS ||
                !json_take_budget(&budget->values, 1)) goto invalid;
            char *item = field->type == ZVALUE_TEXT_ARRAY
                ? json_parse_text_value(cursor) : json_parse_number_value(cursor, budget);
            if (item == NULL) goto invalid;
            if (*count == capacity) {
                char **resized;
                capacity = capacity == 0 ? 8 : capacity * 2;
                resized = (char **)realloc(*items, capacity * sizeof(**items));
                if (resized == NULL) {
                    free(item);
                    goto no_memory;
                }
                *items = resized;
            }
            (*items)[(*count)++] = item;
            *cursor = json_skip_space(*cursor);
            if (**cursor != ',') break;
            *cursor = json_skip_space(*cursor + 1);
        }
    }
    if (**cursor != ']') goto invalid;
    (*cursor)++;
    return array;

no_memory:
    snprintf(error, error_size, "out of memory");
invalid:
    free_runtime_array(array);
    return NULL;
}

static int parse_json_value(const char **cursor, const ZSharpJsonField *expected,
                            unsigned depth, int flexible, JsonBudget *budget,
                            RuntimeHeap *heap,
                            RuntimeValue *value, char *error, size_t error_size);

static RuntimeField *append_json_field(RuntimeObject *object, size_t *capacity,
                                       size_t limit) {
    if (object->field_count >= limit) return NULL;
    if (object->field_count == *capacity) {
        size_t larger = *capacity < 8 ? 8 : *capacity * 2;
        RuntimeField *fields = realloc(object->fields, larger * sizeof(*fields));
        if (!fields) return NULL;
        object->fields = fields;
        *capacity = larger;
    }
    return &object->fields[object->field_count++];
}

static RuntimeObject *parse_json_container(const char **cursor,
                                           const ZSharpJsonField *expected,
                                           unsigned depth, int flexible,
                                           JsonBudget *budget, RuntimeHeap *heap, char *error,
                                           size_t error_size) {
    int array = **cursor == '[';
    char close = array ? ']' : '}';
    int typed = expected && expected->type == ZVALUE_OBJECT;
    size_t field_count = typed ? expected->field_count : 0;
    size_t capacity = field_count;
    RuntimeObject *object;
    size_t index;
    if (depth > ZSHARP_JSON_SCHEMA_MAX_DEPTH || field_count > JSON_MAX_OBJECT_FIELDS ||
        !json_take_budget(&budget->values, field_count))
        return NULL;
    object = calloc(1, sizeof(*object));
    if (!object) return NULL;
    if (field_count) {
        object->fields = calloc(field_count, sizeof(*object->fields));
        if (!object->fields) goto invalid;
    }
    object->field_count = field_count;
    for (index = 0; index < field_count; index++) {
        RuntimeField *field = &object->fields[index];
        field->name = expected->fields[index].name;
        field->type = expected->fields[index].type;
        field->value.type = ZVALUE_NULL;
        field->json_omitted = 1;
        field->is_json_object = field->type == ZVALUE_OBJECT;
    }
    *cursor = json_skip_space(*cursor + 1);
    if (**cursor != close) {
        for (;;) {
            const ZSharpJsonField *rule = NULL;
            RuntimeField *field;
            const char *name = NULL;
            if (!array) {
                char *key = json_parse_text_value(cursor);
                if (!key) goto invalid;
                if (!json_key_budget(budget, key, object->field_count)) {
                    free(key);
                    goto invalid;
                }
                for (index = 0; index < object->field_count; index++)
                    if (strcmp(object->fields[index].name, key) == 0) break;
                *cursor = json_skip_space(*cursor);
                if (**cursor != ':' ||
                    (index < object->field_count && !object->fields[index].json_omitted) ||
                    (index >= field_count && typed && !flexible)) {
                    free(key);
                    goto invalid;
                }
                if (index < field_count) free(key);
                else {
                    name = heap_add_text(heap, key);
                    if (!name) goto invalid;
                }
                *cursor = json_skip_space(*cursor + 1);
            } else index = object->field_count;
            if (index < field_count) {
                rule = &expected->fields[index];
                field = &object->fields[index];
            } else {
                field = append_json_field(object, &capacity,
                            array ? JSON_MAX_ARRAY_ITEMS : JSON_MAX_OBJECT_FIELDS);
                if (!field) goto invalid;
                memset(field, 0, sizeof(*field));
                field->name = name;
            }
            if (!parse_json_value(cursor, rule, depth + 1, flexible, budget, heap,
                                  &field->value, error, error_size)) goto invalid;
            if (!rule) field->type = field->value.type;
            field->json_omitted = 0;
            *cursor = json_skip_space(*cursor);
            if (**cursor != ',') break;
            *cursor = json_skip_space(*cursor + 1);
        }
    }
    if (**cursor != close) goto invalid;
    for (index = 0; index < field_count; index++)
        if (object->fields[index].json_omitted && !expected->fields[index].optional)
            goto invalid;
    (*cursor)++;
    return object;

invalid:
    free(object->fields);
    free(object);
    return NULL;
}

static int parse_json_value(const char **cursor, const ZSharpJsonField *expected,
                            unsigned depth, int flexible, JsonBudget *budget,
                            RuntimeHeap *heap,
                            RuntimeValue *value, char *error, size_t error_size) {
    ZSharpValueType type;
    if (!json_take_budget(&budget->values, 1)) return 0;
    memset(value, 0, sizeof(*value));
    switch (**cursor) {
        case '{': type = ZVALUE_OBJECT; break;
        case '[':
            type = expected && (expected->type == ZVALUE_TEXT_ARRAY ||
                                expected->type == ZVALUE_NUMBER_ARRAY)
                ? expected->type : ZVALUE_JSON_ARRAY;
            break;
        case '"': type = ZVALUE_TEXT; break;
        case 't':
        case 'f': type = ZVALUE_STATUS; break;
        case 'n': type = ZVALUE_NULL; break;
        default: type = ZVALUE_NUMBER; break;
    }
    if (expected && expected->type != ZVALUE_JSON_ANY && expected->type != type)
        return 0;
    value->type = type;
    switch (type) {
        case ZVALUE_NULL:
            if (strncmp(*cursor, "null", 4)) return 0;
            *cursor += 4;
            return 1;
        case ZVALUE_STATUS:
            if (!strncmp(*cursor, "true", 4)) {
                value->number = 1;
                *cursor += 4;
            } else if (!strncmp(*cursor, "false", 5)) {
                *cursor += 5;
            } else return 0;
            return 1;
        case ZVALUE_TEXT:
            value->text = heap_add_text(heap, json_parse_text_value(cursor));
            return value->text != NULL;
        case ZVALUE_NUMBER:
            value->number_text = heap_add_text(heap, json_parse_number_value(cursor, budget));
            return value->number_text != NULL;
        case ZVALUE_TEXT_ARRAY:
        case ZVALUE_NUMBER_ARRAY: {
            ZSharpVariable *array = parse_json_array(cursor, expected, budget,
                                                     error, error_size);
            value->array = array ? heap_add_array(heap, array) : NULL;
            return value->array != NULL;
        }
        case ZVALUE_JSON_ARRAY:
        case ZVALUE_OBJECT: {
            RuntimeObject *object = parse_json_container(cursor, expected, depth, flexible,
                                                          budget, heap, error, error_size);
            value->object = object ? heap_add_object(heap, object) : NULL;
            return value->object != NULL;
        }
        default:
            return 0;
    }
}

static int decode_json_object(const ZSharpJsonSchema *schema, const char *source,
                              size_t length, const char *relative_path,
                              RuntimeHeap *heap, int track_in_heap, int flexible,
                              RuntimeValue *output, char *error,
                              size_t error_size) {
    const char *cursor = json_skip_space(source);
    RuntimeValue value;
    ZSharpJsonField root = {.type = ZVALUE_OBJECT};
    JsonBudget budget = {JSON_MAX_VALUES, JSON_MAX_KEY_WORK, JSON_MAX_SIZE};
    size_t original_objects = heap->object_count;
    size_t original_arrays = heap->array_count;
    size_t original_texts = heap->text_count;
    RuntimeTextBlock *original_text_block = heap->text_block;
    size_t original_used = original_text_block != NULL ? original_text_block->used : 0;
    if (schema) {
        root.fields = schema->fields;
        root.field_count = schema->field_count;
    }
    if (memchr(source, 0, length) || !json_valid_utf8(source, length) ||
        !parse_json_value(&cursor, schema ? &root : NULL, 0, flexible, &budget, heap,
                          &value, error, error_size) ||
        json_skip_space(cursor) != source + length) {
        while (heap->object_count > original_objects) {
            RuntimeObject *child = heap->objects[--heap->object_count];
            free(child->fields);
            free(child);
        }
        while (heap->array_count > original_arrays) {
            free_runtime_array(heap->arrays[--heap->array_count]);
        }
        heap_rewind_text(heap, original_text_block, original_used, original_texts);
        if (error[0] == '\0') {
            if (schema == NULL) {
                snprintf(error, error_size, "invalid JSON or JSON exceeds the supported limits");
            } else if (relative_path == NULL) {
                snprintf(error, error_size, "JSON text does not match schema '%s'",
                         schema->name);
            } else {
                snprintf(error, error_size,
                         "JSON file '%s' does not match schema '%s'",
                         relative_path, schema->name);
            }
        }
        return 0;
    }
    if (!track_in_heap && value.type == ZVALUE_OBJECT) heap->object_count--;
    *output = value;
    return 1;
}

static int decode_json_text(ZSharpRoom *room, const char *schema_name,
                            const char *source, RuntimeHeap *heap,
                            RuntimeValue *output, char *error, size_t error_size) {
    int flexible = *schema_name == '?';
    ZSharpJsonSchema *schema = *schema_name
        ? find_json_schema(room, schema_name + flexible) : NULL;
    size_t length;
    if (*schema_name && schema == NULL) {
        snprintf(error, error_size, "room '%s' has no JSON schema named '%s'",
                 room->name, schema_name);
        return 0;
    }
    length = strlen(source);
    if (length > JSON_MAX_SIZE) {
        snprintf(error, error_size, "JSON accepts at most 16 MiB of text");
        return 0;
    }
    return decode_json_object(schema, source, length, NULL, heap, 1, flexible, output,
                              error, error_size);
}

static int json_imported(const ZSharpRoom *room) {
    size_t index;
    for (index = 0; index < room->import_count; index++)
        if (strcmp(room->imports[index].path, "ZSharp.JSON") == 0) return 1;
    return 0;
}

static int parse_json_text(ZSharpRoom *room, const char *schema_name,
                           const char *source, RuntimeHeap *heap,
                           RuntimeValue *output, char *error, size_t error_size) {
    if (!json_imported(room)) {
        snprintf(error, error_size, "JSON.parse requires import ZSharp.JSON()");
        return 0;
    }
    return decode_json_text(room, schema_name, source, heap, output, error,
                            error_size);
}

static int load_json_object(ZSharpRoom *room, const char *schema_name,
                            const char *relative_path,
                            const char *project_root, RuntimeHeap *heap,
                            int track_in_heap, RuntimeValue *output, char *error,
                            size_t error_size) {
    ZSharpJsonSchema *schema = *schema_name ? find_json_schema(room, schema_name) : NULL;
    char path[4096];
    FILE *file;
    long length;
    char *source;
    int loaded;
    if (*schema_name && schema == NULL) {
        snprintf(error, error_size, "room '%s' has no JSON schema named '%s'",
                 room->name, schema_name);
        return 0;
    }
    if (!json_project_path(project_root, relative_path, path, sizeof(path))) {
        snprintf(error, error_size, "JSON.load requires a safe project-relative path");
        return 0;
    }
    file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0 ||
        (length = ftell(file)) < 0 || length > 16 * 1024 * 1024 ||
        fseek(file, 0, SEEK_SET) != 0) {
        if (file != NULL) fclose(file);
        snprintf(error, error_size, "could not read JSON file '%s'", relative_path);
        return 0;
    }
    source = (char *)malloc((size_t)length + 1);
    if (source == NULL || fread(source, 1, (size_t)length, file) !=
                              (size_t)length) {
        free(source);
        fclose(file);
        snprintf(error, error_size, "could not read JSON file '%s'", relative_path);
        return 0;
    }
    fclose(file);
    source[length] = '\0';
    loaded = decode_json_object(schema, source, (size_t)length, relative_path,
                                heap, track_in_heap, 0, output, error, error_size);
    free(source);
    return loaded;
}

static int load_json_value(ZSharpRoom *room, const char *schema_name,
                           const char *input, const char *project_root,
                           RuntimeHeap *heap, RuntimeValue *output, char *error,
                           size_t error_size) {
    const char *cursor = json_skip_space(input);
    if (!*schema_name) {
        if (!json_imported(room)) {
            snprintf(error, error_size, "JSON.load requires import ZSharp.JSON()");
            return 0;
        }
        return load_json_object(room, schema_name, input, project_root, heap, 1,
                                output, error, error_size);
    }
    if (*cursor == '{') {
        cursor = json_skip_space(cursor + 1);
        if (*cursor == '"' ||
            (*cursor == '}' && *json_skip_space(cursor + 1) == '\0')) {
            return decode_json_text(room, schema_name, input, heap, output,
                                    error, error_size);
        }
    }
    return load_json_object(room, schema_name, input, project_root, heap, 1,
                            output, error, error_size);
}

static ZSharpRoom *find_room(ZSharpProgram *program, const char *name) {
    size_t index;
    for (index = 0; index < program->room_count; index++) {
        if ((program->rooms[index].qualified_name != NULL &&
             strcmp(program->rooms[index].qualified_name, name) == 0) ||
            strcmp(program->rooms[index].name, name) == 0) {
            return &program->rooms[index];
        }
    }
    return NULL;
}

static int room_is_visible(const ZSharpRoom *target,
                           const ZSharpRoom *caller, int cross_file) {
    if (target == caller) return 1;
    if (cross_file) return target->visibility == ZVISIBILITY_NOTICED;
    if (target->visibility != ZVISIBILITY_SILENT) return 1;
    return target->parent_name != NULL && target->parent_name[0] != '\0' &&
           caller != NULL && caller->qualified_name != NULL &&
           strcmp(target->parent_name, caller->qualified_name) == 0;
}

static ZSharpFunction *find_function(ZSharpRoom *room, const char *name) {
    size_t index;
    for (index = 0; index < room->function_count; index++) {
        if (strcmp(room->functions[index].name, name) == 0) {
            return &room->functions[index];
        }
    }
    return NULL;
}

static ZSharpVariable *find_variable(ZSharpRoom *room, const char *name) {
    size_t index;
    for (index = 0; index < room->variable_count; index++) {
        if (strcmp(room->variables[index].name, name) == 0) {
            return &room->variables[index];
        }
    }
    return NULL;
}

static RuntimeValue variable_value(ZSharpVariable *variable) {
    RuntimeValue value;
    memset(&value, 0, sizeof(value));
    value.type = variable->type;
    if (variable->type == ZVALUE_NUMBER) {
        value.number_text = variable->number_text;
    } else if (variable->type == ZVALUE_TEXT || variable->type == ZVALUE_FUNCTION) {
        value.text = variable->text_value;
    } else if (variable->type == ZVALUE_TEXT_ARRAY) {
        value.array = variable;
    } else if (variable->type == ZVALUE_NUMBER_ARRAY) {
        value.array = variable;
    } else if (variable->type == ZVALUE_OBJECT_ARRAY) {
        value.array = variable;
    } else if (variable->type == ZVALUE_STATUS) {
        value.number = variable->number_value;
    } else if (variable->type == ZVALUE_OBJECT) {
        value.object = (RuntimeObject *)variable->runtime_object;
    }
    return value;
}

static int push(RuntimeValue *stack, size_t capacity, size_t *count,
                RuntimeValue value, char *error, size_t error_size) {
    if (*count >= capacity) {
        snprintf(error, error_size, "expression stack overflow");
        return 0;
    }
    stack[(*count)++] = value;
    return 1;
}

static int pop(RuntimeValue *stack, size_t *count, RuntimeValue *value,
               char *error, size_t error_size) {
    if (*count == 0) {
        snprintf(error, error_size, "invalid bytecode: expression stack underflow");
        return 0;
    }
    *value = stack[--(*count)];
    return 1;
}

static RuntimeField *find_field(RuntimeObject *object, const char *name) {
    size_t index;
    if (object == NULL) return NULL;
    for (index = 0; index < object->field_count; index++) {
        if (strcmp(object->fields[index].name, name) == 0) {
            return &object->fields[index];
        }
    }
    return NULL;
}

static RuntimeValue runtime_field_value(const RuntimeField *field) {
    if (field->definition != NULL && field->definition->is_horde) {
        return variable_value(field->definition);
    }
    return field->value;
}

static int json_output_value(JsonOutput *output, const RuntimeValue *value,
                             unsigned depth) {
    size_t index;
    switch (value->type) {
        case ZVALUE_NULL:
            return json_output_add(output, "null", 4);
        case ZVALUE_STATUS:
            return value->number ? json_output_add(output, "true", 4)
                                 : json_output_add(output, "false", 5);
        case ZVALUE_NUMBER:
            return value->number_text && json_output_add(output, value->number_text,
                                                          strlen(value->number_text));
        case ZVALUE_TEXT:
            return value->text && json_output_string(output, value->text);
        case ZVALUE_OBJECT:
        case ZVALUE_JSON_ARRAY: {
            const RuntimeObject *object = value->object;
            int array = value->type == ZVALUE_JSON_ARRAY;
            int emitted = 0;
            if (depth > ZSHARP_JSON_SCHEMA_MAX_DEPTH || !object || object->room ||
                object->foreign_language || !json_output_add(output, array ? "[" : "{", 1))
                return 0;
            for (index = 0; index < object->field_count; index++) {
                const RuntimeField *field = &object->fields[index];
                RuntimeValue item;
                if (field->json_omitted) continue;
                if (emitted && !json_output_add(output, ",", 1)) return 0;
                if (!array && (!field->name || !json_output_string(output, field->name) ||
                               !json_output_add(output, ":", 1))) return 0;
                item = runtime_field_value(field);
                if (!json_output_value(output, &item, depth + 1)) return 0;
                emitted = 1;
            }
            return json_output_add(output, array ? "]" : "}", 1);
        }
        case ZVALUE_TEXT_ARRAY:
        case ZVALUE_NUMBER_ARRAY: {
            int strings = value->type == ZVALUE_TEXT_ARRAY;
            size_t count;
            if (depth > ZSHARP_JSON_SCHEMA_MAX_DEPTH || !value->array ||
                !json_output_add(output, "[", 1)) return 0;
            count = strings ? value->array->text_item_count : value->array->number_item_count;
            for (index = 0; index < count; index++) {
                if (index && !json_output_add(output, ",", 1)) return 0;
                if (strings) {
                    if (!json_output_string(output, value->array->text_items[index])) return 0;
                } else {
                    const char *number = value->array->number_items[index];
                    if (!json_output_add(output, number, strlen(number))) return 0;
                }
            }
            return json_output_add(output, "]", 1);
        }
        default:
            return 0;
    }
}

static int stringify_json(ZSharpRoom *room, RuntimeHeap *heap,
                          RuntimeValue *value, char *error, size_t error_size) {
    JsonOutput output = {0};
    if (!json_imported(room)) {
        snprintf(error, error_size, "JSON.stringify requires import ZSharp.JSON()");
        return 0;
    }
    if (!json_output_value(&output, value, 0)) {
        free(output.text);
        snprintf(error, error_size, "JSON.stringify requires a JSON value within the supported limits");
        return 0;
    }
    memset(value, 0, sizeof(*value));
    value->type = ZVALUE_TEXT;
    value->text = heap_take_text(heap, output.text, output.length + 1);
    if (value->text) return 1;
    snprintf(error, error_size, "out of memory");
    return 0;
}

static int runtime_field_assign(RuntimeField *field,
                                const RuntimeValue *value, char *error,
                                size_t error_size) {
    if (field->type != value->type) {
        fprintf(stderr,
                "runtime warning: assignment to '%s' has the wrong type; "
                "the assignment was skipped\n",
                field->name);
        return 1;
    }
    if (field->is_json_object) {
        snprintf(error, error_size,
                 "JSON object fields cannot be replaced; assign a nested field");
        return 0;
    }
    if (field->definition == NULL || !field->definition->is_horde) {
        field->value = *value;
        field->json_omitted = 0;
        return 1;
    }
    if (value->type == ZVALUE_NUMBER) {
        char *copy = zsharp_copy_text(value->number_text,
                                      strlen(value->number_text));
        if (copy == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        free(field->definition->number_text);
        field->definition->number_text = copy;
        return 1;
    }
    if (value->type == ZVALUE_STATUS) {
        field->definition->number_value = value->number;
        return 1;
    }
    if (value->type == ZVALUE_TEXT || value->type == ZVALUE_FUNCTION) {
        char *copy = zsharp_copy_text(value->text, strlen(value->text));
        if (copy == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        free(field->definition->text_value);
        field->definition->text_value = copy;
        return 1;
    }
    snprintf(error, error_size,
             "horde assignment to '%s' is not defined for this type",
             field->name);
    return 0;
}

static int lookup_name(ZSharpRoom *room, RuntimeObject *current_object,
                       LocalValue *locals, size_t local_count, const char *name,
                       RuntimeValue *value) {
    size_t index = local_count;
    ZSharpVariable *variable;
    while (index > 0) {
        index--;
        if (strcmp(locals[index].name, name) == 0) {
            *value = locals[index].value;
            return 1;
        }
    }
    {
        RuntimeField *field = find_field(current_object, name);
        if (field != NULL) {
            *value = runtime_field_value(field);
            return 1;
        }
    }
    variable = find_variable(room, name);
    if (variable == NULL) return 0;
    *value = variable_value(variable);
    return 1;
}

static const ZSharpProviderBinding *find_provider(
    const ZSharpProviderBinding *providers, size_t provider_count,
    const char *project_name) {
    size_t index;
    for (index = 0; index < provider_count; index++) {
        if (strcmp(providers[index].project_name, project_name) == 0) {
            return &providers[index];
        }
    }
    return NULL;
}

static int copy_text_value(RuntimeHeap *heap, const char *text,
                           RuntimeValue *value, char *error,
                           size_t error_size) {
    size_t length;
    char *copy;
    if (text == NULL) {
        snprintf(error, error_size, "a text provider returned no text");
        return 0;
    }
    length = strlen(text);
    copy = (char *)malloc(length + 1);
    if (copy == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    memcpy(copy, text, length + 1);
    value->type = ZVALUE_TEXT;
    value->text = heap_add_text(heap, copy);
    if (value->text == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    return 1;
}

static int is_window_input_read(const char *path) {
    const char *field = path == NULL ? NULL : strrchr(path, '.');
    if (field == NULL) return 0;
    field++;
    return strcmp(field, "contents") == 0 ||
           strcmp(field, "selected") == 0 ||
           strcmp(field, "totalcharacters") == 0 ||
           strcmp(field, "currentcolumn") == 0 ||
           strcmp(field, "totallines") == 0 ||
           strcmp(field, "currentline") == 0;
}

static int is_self_property(const ZSharpRoom *room, const char *path) {
    return room != NULL && room->attribute_field_count != 0 && path != NULL &&
           strncmp(path, "Self.", 5) == 0;
}

/* Window identifiers are the same file stems used by File.Element.field.
 * Packaged startup bytecode can carry a relative path instead of a stem. */
static int window_stem_matches(const char *source, const char *name, size_t length) {
    if (!source || !name || !length) return 0;
    for (const char *p = source; *p; ++p)
        if (*p == '/' || *p == '\\') source = p + 1;
    size_t n = strlen(source);
    if (n > 7 && !strcmp(source + n - 7, ".zsharp")) n -= 7;
    return n == length && !memcmp(source, name, n);
}

static const ZSharpWindowRuntime *named_window(const RuntimeModuleCache *cache,
                                               const char *name, size_t length) {
    for (size_t i = 0; i < cache->window_count; ++i) {
        const ZSharpWindowEntry *entry = &cache->windows[i];
        if (window_stem_matches(entry->program->source_name, name, length))
            return entry->runtime;
    }
    return NULL;
}

static const ZSharpWindowRuntime *property_window(const RuntimeModuleCache *cache,
                                                  const char *path) {
    if (cache->window_count > 1) {
        const char *dot = strchr(path, '.');
        if (dot && strchr(dot + 1, '.')) {
            const ZSharpWindowRuntime *target = named_window(cache, path, (size_t)(dot - path));
            if (target) return target;
        }
    }
    return cache->window_runtime;
}

static int set_runtime_property(RuntimeModuleCache *cache, const ZSharpRoom *room, const char *path,
                                ZSharpWindowValueType type, const char *value, ZSharpUIUnit unit,
                                char *error, size_t error_size) {
    const ZSharpWindowRuntime *runtime = property_window(cache, path);
    if (is_self_property(room, path)) {
        if (cache->placement == NULL || runtime == NULL || runtime->set_placement_property == NULL) {
            snprintf(error, error_size, "Self requires an attached scene placement");
            return 0;
        }
        return runtime->set_placement_property(runtime->state, cache->placement, path + 5,
                                               type, value, error, error_size);
    }
    if (runtime == NULL || runtime->set_property == NULL) {
        snprintf(error, error_size, "window properties can only be changed while a window callback is running");
        return 0;
    }
    return runtime->set_property(runtime->state, path, type, value, unit, error, error_size);
}

static int read_runtime_property(RuntimeModuleCache *module_cache, const ZSharpRoom *room,
                                 RuntimeHeap *heap, const char *path,
                                 RuntimeValue *value, char *error,
                                 size_t error_size) {
    ZSharpWindowReadType read_type;
    char *text = NULL;
    const ZSharpWindowRuntime *runtime = property_window(module_cache, path);
    if (is_self_property(room, path)) {
        if (module_cache->placement == NULL || runtime == NULL || runtime->get_placement_property == NULL) {
            snprintf(error, error_size, "Self requires an attached scene placement");
            return -1;
        }
        if (!runtime->get_placement_property(runtime->state, module_cache->placement, path + 5,
                                            &read_type, &text, error, error_size)) return -1;
    } else {
        if (runtime == NULL || runtime->get_property == NULL) return 0;
        if (runtime->owns_property != NULL) {
            if (!runtime->owns_property(runtime->state, path)) return 0;
        } else if (!is_window_input_read(path)) return 0;
        if (!runtime->get_property(runtime->state, path, &read_type, &text, error, error_size)) return -1;
    }
    if (text == NULL) {
        snprintf(error, error_size,
                 "the window returned no value for '%s'", path);
        return -1;
    }
    memset(value, 0, sizeof(*value));
    if (read_type == ZWINDOW_READ_TEXT) {
        value->type = ZVALUE_TEXT;
        value->text = heap_add_text(heap, text);
        if (value->text == NULL) {
            snprintf(error, error_size, "out of memory");
            return -1;
        }
    } else if (read_type == ZWINDOW_READ_NUMBER) {
        value->type = ZVALUE_NUMBER;
        value->number_text = heap_add_text(heap, text);
        if (value->number_text == NULL) {
            snprintf(error, error_size, "out of memory");
            return -1;
        }
    } else if (read_type == ZWINDOW_READ_STATUS) {
        if (strcmp(text, "alive") != 0 && strcmp(text, "dead") != 0) {
            free(text);
            snprintf(error, error_size,
                     "the runtime returned an invalid status for '%s'", path);
            return -1;
        }
        value->type = ZVALUE_STATUS;
        value->number = strcmp(text, "alive") == 0;
        free(text);
    } else {
        free(text);
        snprintf(error, error_size,
                 "the window returned an invalid value type for '%s'", path);
        return -1;
    }
    return 1;
}

static int provider_to_runtime_value(RuntimeHeap *heap,
                                     const ZSharpProviderValue *provider,
                                     RuntimeValue *value, char *error,
                                     size_t error_size) {
    if (provider->type == ZSHARP_PROVIDER_NUMBER) {
        char buffer[32];
        char *copy;
        snprintf(buffer, sizeof(buffer), "%d", (int)provider->number);
        copy = zsharp_copy_text(buffer, strlen(buffer));
        if (copy == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        value->type = ZVALUE_NUMBER;
        value->number_text = heap_add_text(heap, copy);
        if (value->number_text == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        return 1;
    }
    if (provider->type == ZSHARP_PROVIDER_STATUS) {
        value->type = ZVALUE_STATUS;
        value->number = provider->number != 0;
        return 1;
    }
    if (provider->type == ZSHARP_PROVIDER_TEXT) {
        return copy_text_value(heap, provider->text, value, error, error_size);
    }
    snprintf(error, error_size,
             "provider returned an unsupported value type");
    return 0;
}

static int room_imports_project_file(const ZSharpRoom *room,
                                     const char *project,
                                     const char *file) {
    size_t index;
    size_t project_length = strlen(project);
    size_t file_length = strlen(file);
    for (index = 0; index < room->import_count; index++) {
        const char *path = room->imports[index].path;
        size_t length = strlen(path);
        if (strncmp(path, project, project_length) == 0 &&
            path[project_length] == '.' && length > file_length &&
            path[length - file_length - 1] == '.' &&
            strcmp(path + length - file_length, file) == 0) {
            return 1;
        }
    }
    return 0;
}

static int split_value_path(const char *path, uint32_t expected_count,
                            char **storage, char **parts, size_t capacity,
                            size_t *part_count, char *error, size_t error_size) {
    char *copy;
    char *cursor;
    size_t count = 1;
    copy = zsharp_copy_text(path, strlen(path));
    if (copy == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    parts[0] = copy;
    for (cursor = copy; *cursor != '\0'; cursor++) {
        if (*cursor != '.') continue;
        *cursor = '\0';
        if (count == capacity || cursor[1] == '\0') {
            free(copy);
            snprintf(error, error_size, "invalid qualified value path '%s'",
                     path);
            return 0;
        }
        parts[count++] = cursor + 1;
    }
    if (count != expected_count || count < 2) {
        free(copy);
        snprintf(error, error_size, "invalid qualified value path '%s'",
                 path);
        return 0;
    }
    *storage = copy;
    *part_count = count;
    return 1;
}

static int initialize_program_objects(
    ZSharpProgram *program, RuntimeHeap *heap, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    RuntimeModuleCache *module_cache, unsigned depth, char *error,
    size_t error_size);
static void cleanup_program_objects(ZSharpProgram *program);

static int is_placement_script(const ZSharpProgram *program) {
    size_t index;
    for (index = 0; index < program->room_count; index++)
        if (program->rooms[index].attribute_field_count != 0) return 1;
    return 0;
}

static int is_mod_script(const ZSharpProgram *program) {
    if (program->script_type == ZSCRIPT_MOD_DEFINITION) return 1;
    for (size_t i = 0; i < program->room_count; ++i)
        if (program->rooms[i].is_mod) return 1;
    return 0;
}

static int load_runtime_module(const char *path, ZSharpProgram *program,
                               ZSharpDiagnostic *diagnostic,
                               char *error, size_t error_size) {
#ifdef ZSHARP_PLAYER_ONLY
    memset(diagnostic, 0, sizeof(*diagnostic));
    return zsharp_player_read_module(path, program, error, error_size);
#else
    return zsharp_project_parse_file(path, program, diagnostic, error, error_size);
#endif
}

static int read_runtime_module(const char *path, ZSharpProgram *program,
                               char *error, size_t error_size) {
    ZSharpDiagnostic diagnostic;
    char load_error[512] = {0};
    if (load_runtime_module(path, program, &diagnostic,
                            load_error, sizeof(load_error))) return 1;
    if (diagnostic.message[0] != '\0')
        snprintf(error, error_size, "%s:%u:%u: %s", path,
                 diagnostic.line, diagnostic.column, diagnostic.message);
    else
        snprintf(error, error_size, "%s", load_error);
    return 0;
}

static ZSharpProgram *find_project_module(RuntimeModuleCache *cache,
                                          const char *source_path) {
    for (size_t index = 0; index < cache->module_count; index++)
        if (strcmp(cache->modules[index].source_path, source_path) == 0)
            return cache->modules[index].program;
    return NULL;
}

static ZSharpProgram *load_project_module_path(
    RuntimeModuleCache *cache, char *source_path, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, unsigned depth, ZSharpProgram *parsed,
    char *error, size_t error_size) {
    RuntimeModule *resized;
    RuntimeModule *module;
    ZSharpDiagnostic diagnostic;
    ZSharpProgram *loaded_program;
    (void)project_root;
    loaded_program = find_project_module(cache, source_path);
    if (loaded_program != NULL) {
        free(source_path);
        return loaded_program;
    }
    resized = (RuntimeModule *)realloc(
        cache->modules,
        (cache->module_count + 1) * sizeof(*cache->modules));
    if (resized == NULL) {
        free(source_path);
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    cache->modules = resized;
    module = &cache->modules[cache->module_count++];
    memset(module, 0, sizeof(*module));
    module->source_path = source_path;
    module->project_root = zsharp_project_find_root(source_path, error, error_size);
    if (!module->project_root) return NULL;
    module->program = (ZSharpProgram *)calloc(1, sizeof(*module->program));
    if (module->program == NULL) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    if (parsed != NULL) {
        *module->program = *parsed;
        memset(parsed, 0, sizeof(*parsed));
    } else if (!read_runtime_module(source_path, module->program, error, error_size)) {
        return NULL;
    }
#ifndef ZSHARP_PLAYER_ONLY
    {
        ZSharpSettings settings;
        if (!zsharp_settings_load(module->project_root, &settings, &diagnostic, error, error_size)) return NULL;
        module->program->project_id = zsharp_copy_text(settings.project_id, strlen(settings.project_id));
        zsharp_settings_free(&settings);
        if (!module->program->project_id) return NULL;
    }
#endif
    module->objects_initialized = 1;
    loaded_program = module->program;
    if ((!is_placement_script(loaded_program) || cache->placement != NULL) &&
        !initialize_program_objects(
            module->program, heap, module->project_root, providers, provider_count,
            cache, depth + 1, error, error_size)) {
        return NULL;
    }
    /* Initializing an object can load another module and resize the cache. */
    return loaded_program;
}

static ZSharpProgram *load_project_module(
    RuntimeModuleCache *cache, const char *file_name, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, unsigned depth, char *error, size_t error_size) {
    char *source_path = NULL;
    if (!zsharp_project_find_source(project_root, file_name, &source_path,
                                    error, error_size)) {
        return NULL;
    }
    return load_project_module_path(
        cache, source_path, heap, project_root, providers, provider_count,
        depth, NULL, error, error_size);
}

static int resolve_room_variable(ZSharpProgram *target_program,
                                 ZSharpRoom *caller_room,
                                 const char *target_room_name,
                                 const char *variable_name, int cross_file,
                                 RuntimeHeap *heap, RuntimeValue *value,
                                 char *error, size_t error_size) {
    ZSharpRoom *target_room = find_room(target_program, target_room_name);
    ZSharpVariable *variable;
    (void)heap;
    if (target_room == NULL) {
        snprintf(error, error_size, "file '%s' has no room named '%s'",
                 target_program->source_name, target_room_name);
        return 0;
    }
    if (!room_is_visible(target_room, caller_room, cross_file)) {
        snprintf(error, error_size, "room '%s.%s' is not visible here",
                 target_program->source_name, target_room_name);
        return 0;
    }
    variable = find_variable(target_room, variable_name);
    if (variable == NULL) {
        snprintf(error, error_size, "room '%s.%s' has no value named '%s'",
                 target_program->source_name, target_room_name,
                 variable_name);
        return 0;
    }
    if (target_room != caller_room && !variable->is_public) {
        snprintf(error, error_size, "value '%s.%s' is silent outside its room",
                 target_room_name, variable_name);
        return 0;
    }
    *value = variable_value(variable);
    return 1;
}

#include "interop/interop_vm.inc"

int zsharp_vm_pip_paths(char *python, size_t python_size, char *helper,
                        size_t helper_size, char *error, size_t error_size) {
    char bridge[4096] = {0};
    if (!interop_helper("python/zsharp_pip.py", helper, helper_size, error, error_size))
        return 0;
    python[0] = '\0';
    if (!python_runtime_paths(python, python_size, bridge, sizeof(bridge), error, error_size)) {
        if (!error[0]) snprintf(error, error_size, "Python runtime is not installed");
        return 0;
    }
    return 1;
}

/* A qualified JSON value starts with Room.Value or File.Room.Value.
 * Only JSON values opt in, leaving other qualified paths unchanged. */
static int resolve_qualified_json_root(
    ZSharpProgram *program, ZSharpRoom *room, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, RuntimeModuleCache *module_cache, unsigned depth,
    char **parts, size_t part_count, size_t *first_member, RuntimeValue *value,
    char *error, size_t error_size) {
    ZSharpProgram *target = program;
    ZSharpRoom *holder;
    ZSharpVariable *variable;
    int cross_file = 0;
    size_t holder_index = 0;
    if (part_count < 2) return 0;
    holder = find_room(program, parts[0]);
    variable = holder != NULL ? find_variable(holder, parts[1]) : NULL;
    if (variable == NULL || variable->object_type == NULL ||
        strncmp(variable->object_type, "$json:", 6) != 0) {
        if (part_count < 3) return 0;
        holder_index = 1;
        cross_file = strcmp(parts[0], program->source_name) != 0;
        if (cross_file) {
            char module_error[512] = {0};
            if (holder != NULL || program->project_id == NULL ||
                find_provider(providers, provider_count, parts[0]) != NULL ||
                room_imports_project_file(room, parts[0], parts[1]) ||
                !room_imports_project_file(room, program->project_id, parts[0]))
                return 0;
            target = load_project_module(module_cache, parts[0], heap,
                                         project_root, providers, provider_count,
                                         depth, module_error, sizeof(module_error));
            if (target == NULL) return 0;
        }
        holder = find_room(target, parts[1]);
        variable = holder != NULL ? find_variable(holder, parts[2]) : NULL;
        if (variable == NULL || variable->object_type == NULL ||
            strncmp(variable->object_type, "$json:", 6) != 0) return 0;
    }
    if (!resolve_room_variable(target, room, parts[holder_index],
                               parts[holder_index + 1], cross_file, heap, value,
                               error, error_size)) return -1;
    *first_member = holder_index + 2;
    return 1;
}

static int read_object_path(RuntimeValue *value, char **parts, size_t count,
                            char *error, size_t error_size) {
    size_t member;
    for (member = 0; member < count; member++) {
        if (value->type != ZVALUE_OBJECT || value->object == NULL) {
            snprintf(error, error_size,
                     "member '%s' requires an object value", parts[member]);
            return 0;
        }
        if (!interop_member_get(value->object, parts[member], value,
                                error, error_size)) return 0;
    }
    return 1;
}

static int resolve_value_path(
    ZSharpProgram *program, ZSharpRoom *room, RuntimeObject *current_object,
    LocalValue *locals, size_t local_count, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, RuntimeModuleCache *module_cache,
    unsigned depth, const ZSharpInstruction *instruction, RuntimeValue *value,
    char *error, size_t error_size) {
    char *storage = NULL;
    char *parts[ZSHARP_JSON_PATH_MAX_PARTS] = {0};
    size_t part_count = 0;
    int ok = 0;
    if (!split_value_path(instruction->operand, instruction->argument_count,
                          &storage, parts, ZSHARP_JSON_PATH_MAX_PARTS,
                          &part_count, error, error_size)) {
        return 0;
    }
    if (part_count >= 2 && lookup_name(room, current_object, locals, local_count,
            parts[0], value) && value->type == ZVALUE_OBJECT && value->object) {
        ok = read_object_path(value, parts + 1, part_count - 1,
                              error, error_size);
        free(storage);
        return ok;
    }
    if (part_count >= 3) {
        size_t first_member;
        int json = resolve_qualified_json_root(
            program, room, heap, project_root, providers, provider_count,
            module_cache, depth, parts, part_count, &first_member, value,
            error, error_size);
        if (json != 0) {
            ok = json > 0 && read_object_path(value, parts + first_member,
                                             part_count - first_member,
                                             error, error_size);
            free(storage);
            return ok;
        }
    }
    if (is_self_property(room, instruction->operand) || (part_count == 2 &&
         !lookup_name(room, current_object, locals, local_count, parts[0],
                      value)) ||
        part_count >= 3) {
        int window_read = read_runtime_property(
            module_cache, room, heap, instruction->operand, value, error,
            error_size);
        if (window_read != 0) {
            free(storage);
            return window_read > 0;
        }
    }
    if (part_count == 2) {
        RuntimeValue base;
        if (lookup_name(room, current_object, locals, local_count, parts[0],
                        &base) &&
            base.type == ZVALUE_OBJECT && base.object != NULL) {
            RuntimeField *field = find_field(base.object, parts[1]);
            if (field == NULL) {
                snprintf(error, error_size,
                         "room '%s' has no field named '%s'",
                         base.object->room == NULL ? "JSON" :
                             base.object->room->name,
                         parts[1]);
            } else {
                *value = runtime_field_value(field);
                ok = 1;
            }
        } else {
            ok = resolve_room_variable(program, room, parts[0], parts[1], 0,
                                       heap, value, error, error_size);
        }
    } else if (part_count == 3) {
        ZSharpRoom *candidate_room = find_room(program, parts[0]);
        if (candidate_room != NULL) {
            RuntimeValue object_value;
            RuntimeField *field;
            if (resolve_room_variable(program, room, parts[0], parts[1], 0,
                                      heap, &object_value, error,
                                      error_size) &&
                object_value.type == ZVALUE_OBJECT &&
                object_value.object != NULL &&
                (field = find_field(object_value.object, parts[2])) != NULL) {
                *value = runtime_field_value(field);
                ok = 1;
            } else if (error[0] == '\0') {
                snprintf(error, error_size,
                         "'%s.%s' is not an object with field '%s'", parts[0],
                         parts[1], parts[2]);
            }
        } else if (strcmp(parts[0], program->source_name) == 0) {
            ok = resolve_room_variable(program, room, parts[1], parts[2], 0,
                                       heap, value, error, error_size);
        } else {
            ZSharpProgram *target_program = load_project_module(
                module_cache, parts[0], heap, project_root, providers,
                provider_count, depth, error, error_size);
            if (target_program != NULL) {
                ok = resolve_room_variable(target_program, room, parts[1],
                                           parts[2], 1, heap, value, error,
                                           error_size);
            }
        }
    } else if (part_count == 4 &&
               (find_provider(providers, provider_count, parts[0]) != NULL ||
                room_imports_project_file(room, parts[0], parts[1]))) {
        const ZSharpProviderBinding *binding =
            find_provider(providers, provider_count, parts[0]);
        ZSharpProviderValue provider_value;
        char provider_error[512] = {0};
        memset(&provider_value, 0, sizeof(provider_value));
        if (binding == NULL) {
            char *dependency_root = zsharp_project_dependency_root(project_root, parts[0], error, error_size);
            if (dependency_root) {
                ZSharpProgram *target_program = load_project_module(module_cache, parts[1], heap,
                    dependency_root, providers, provider_count, depth, error, error_size);
                free(dependency_root);
                if (target_program) ok = resolve_room_variable(target_program, room, parts[2], parts[3],
                    1, heap, value, error, error_size);
            }
        } else if (binding->provider->get_variable == NULL) {
            snprintf(error, error_size,
                     "provider for project '%s' does not expose variables",
                     parts[0]);
        } else if (!binding->provider->get_variable(
                       binding->provider->user_data, parts[1], parts[2],
                       parts[3], &provider_value, provider_error,
                       sizeof(provider_error))) {
            snprintf(error, error_size, "provider '%s': %s", parts[0],
                     provider_error[0] == '\0' ? "variable lookup failed"
                                                : provider_error);
        } else {
            ok = provider_to_runtime_value(heap, &provider_value, value, error,
                                           error_size);
        }
    } else if (part_count == 4) {
        ZSharpProgram *target_program = program;
        RuntimeValue object_value;
        RuntimeField *field;
        int cross_file = strcmp(parts[0], program->source_name) != 0;
        if (cross_file) {
            target_program = load_project_module(
                module_cache, parts[0], heap, project_root, providers,
                provider_count, depth, error, error_size);
        }
        if (target_program != NULL &&
            resolve_room_variable(target_program, room, parts[1], parts[2],
                                  cross_file, heap, &object_value, error,
                                  error_size) &&
            object_value.type == ZVALUE_OBJECT &&
            object_value.object != NULL &&
            (field = find_field(object_value.object, parts[3])) != NULL) {
            *value = runtime_field_value(field);
            ok = 1;
        } else if (target_program != NULL && error[0] == '\0') {
            snprintf(error, error_size,
                     "'%s.%s.%s' is not an object with field '%s'", parts[0],
                     parts[1], parts[2], parts[3]);
        }
    } else if (part_count == 5) {
        const ZSharpProviderBinding *binding =
            find_provider(providers, provider_count, parts[0]);
        ZSharpProviderValue provider_value;
        char provider_error[512] = {0};
        memset(&provider_value, 0, sizeof(provider_value));
        if (binding == NULL) {
            snprintf(error, error_size,
                     "external project '%s' has no registered Z# provider",
                     parts[0]);
        } else if (binding->provider->get_member == NULL) {
            snprintf(error, error_size,
                     "provider for project '%s' does not expose object "
                     "fields",
                     parts[0]);
        } else if (!binding->provider->get_member(
                       binding->provider->user_data, parts[1], parts[2],
                       parts[3], parts[4], &provider_value, provider_error,
                       sizeof(provider_error))) {
            snprintf(error, error_size, "provider '%s': %s", parts[0],
                     provider_error[0] == '\0' ? "object field read failed"
                                                : provider_error);
        } else {
            ok = provider_to_runtime_value(heap, &provider_value, value, error,
                                           error_size);
        }
    }
    free(storage);
    return ok;
}

static int runtime_to_provider_value(const RuntimeValue *runtime,
                                     ZSharpProviderValue *provider,
                                     char *error, size_t error_size) {
    memset(provider, 0, sizeof(*provider));
    if (runtime->type == ZVALUE_NUMBER) {
        int32_t converted;
        if (!zsharp_decimal_to_int32(runtime->number_text, &converted)) {
            snprintf(error, error_size,
                     "provider ABI v1 numbers must be whole 32-bit values");
            return 0;
        }
        provider->type = ZSHARP_PROVIDER_NUMBER;
        provider->number = converted;
        return 1;
    }
    if (runtime->type == ZVALUE_STATUS) {
        provider->type = ZSHARP_PROVIDER_STATUS;
        provider->number = runtime->number != 0;
        return 1;
    }
    if (runtime->type == ZVALUE_TEXT) {
        provider->type = ZSHARP_PROVIDER_TEXT;
        provider->text = runtime->text;
        return 1;
    }
    snprintf(error, error_size,
             "external projects currently accept number, text, or status "
             "values");
    return 0;
}

static int assign_variable_value(ZSharpVariable *variable,
                                 const RuntimeValue *value, char *error,
                                 size_t error_size) {
    if (variable->type != value->type) {
        fprintf(stderr,
                "runtime warning: assignment to '%s' has the wrong type; "
                "the assignment was skipped\n",
                variable->name);
        return 1;
    }
    if (value->type == ZVALUE_NUMBER) {
        char *copy = zsharp_copy_text(value->number_text,
                                      strlen(value->number_text));
        if (copy == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        free(variable->number_text);
        variable->number_text = copy;
        return 1;
    }
    if (value->type == ZVALUE_STATUS) {
        variable->number_value = value->number;
        return 1;
    }
    if (value->type == ZVALUE_TEXT || value->type == ZVALUE_FUNCTION) {
        char *copy = zsharp_copy_text(value->text, strlen(value->text));
        if (copy == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        free(variable->text_value);
        variable->text_value = copy;
        return 1;
    }
    snprintf(error, error_size,
             "direct assignment to '%s' is not defined for this type",
             variable->name);
    return 0;
}

static int find_visible_variable(ZSharpProgram *target_program,
                                 ZSharpRoom *caller_room,
                                 const char *room_name,
                                 const char *variable_name, int cross_file,
                                 ZSharpVariable **variable_output,
                                 char *error, size_t error_size) {
    ZSharpRoom *target_room = find_room(target_program, room_name);
    ZSharpVariable *variable;
    if (target_room == NULL) {
        snprintf(error, error_size, "file '%s' has no room named '%s'",
                 target_program->source_name, room_name);
        return 0;
    }
    if (!room_is_visible(target_room, caller_room, cross_file)) {
        snprintf(error, error_size, "room '%s.%s' is not visible here",
                 target_program->source_name, room_name);
        return 0;
    }
    variable = find_variable(target_room, variable_name);
    if (variable == NULL) {
        snprintf(error, error_size, "room '%s.%s' has no value named '%s'",
                 target_program->source_name, room_name, variable_name);
        return 0;
    }
    if (target_room != caller_room && !variable->is_public) {
        snprintf(error, error_size, "value '%s.%s' is silent outside its room",
                 room_name, variable_name);
        return 0;
    }
    *variable_output = variable;
    return 1;
}

static int store_value_path(
    ZSharpProgram *program, ZSharpRoom *room, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, RuntimeModuleCache *module_cache, unsigned depth,
    const ZSharpInstruction *instruction, const RuntimeValue *value,
    char *error, size_t error_size) {
    char *storage = NULL;
    char *parts[ZSHARP_JSON_PATH_MAX_PARTS] = {0};
    size_t part_count = 0;
    ZSharpVariable *variable = NULL;
    int ok = 0;
    if (is_self_property(room, instruction->operand) || (module_cache->window_runtime != NULL &&
        module_cache->window_runtime->owns_property != NULL &&
        module_cache->window_runtime->set_property != NULL &&
        module_cache->window_runtime->owns_property(
            module_cache->window_runtime->state, instruction->operand))) {
        const char *text_value;
        ZSharpWindowValueType value_type;
        if (value->type == ZVALUE_NUMBER) {
            text_value = value->number_text;
            value_type = ZWINDOW_VALUE_MEASUREMENT;
        } else if (value->type == ZVALUE_TEXT) {
            text_value = value->text;
            value_type = ZWINDOW_VALUE_TEXT;
        } else if (value->type == ZVALUE_STATUS) {
            text_value = value->number ? "alive" : "dead";
            value_type = ZWINDOW_VALUE_STATUS;
        } else {
            snprintf(error, error_size,
                     "runtime properties accept number, text, or status values");
            return 0;
        }
        return set_runtime_property(module_cache, room, instruction->operand,
                                    value_type, text_value, ZUI_UNIT_NONE, error, error_size);
    }
    if (!split_value_path(instruction->operand, instruction->argument_count,
                          &storage, parts, ZSHARP_JSON_PATH_MAX_PARTS,
                          &part_count, error, error_size)) {
        return 0;
    }
    if (part_count >= 3) {
        RuntimeValue receiver;
        size_t first_member;
        int json = resolve_qualified_json_root(
            program, room, heap, project_root, providers, provider_count,
            module_cache, depth, parts, part_count, &first_member, &receiver,
            error, error_size);
        if (json < 0 || (json > 0 && first_member < part_count)) {
            ok = json > 0 && read_object_path(
                &receiver, parts + first_member, part_count - first_member - 1,
                error, error_size);
            if (ok && (receiver.type != ZVALUE_OBJECT || receiver.object == NULL)) {
                snprintf(error, error_size, "JSON field assignment requires an object");
                ok = 0;
            }
            if (ok) ok = interop_member_set(receiver.object, parts[part_count - 1],
                                            value, error, error_size);
            free(storage);
            return ok;
        }
    }
    if (part_count == 2) {
        if (find_visible_variable(program, room, parts[0], parts[1], 0,
                                  &variable, error, error_size)) {
            ok = assign_variable_value(variable, value, error, error_size);
        }
    } else if (part_count == 3) {
        ZSharpProgram *target_program = program;
        int cross_file = strcmp(parts[0], program->source_name) != 0;
        if (cross_file) {
            target_program = load_project_module(
                module_cache, parts[0], heap, project_root, providers,
                provider_count, depth, error, error_size);
        }
        if (target_program != NULL &&
            find_visible_variable(target_program, room, parts[1], parts[2],
                                  cross_file, &variable, error, error_size)) {
            ok = assign_variable_value(variable, value, error, error_size);
        }
    } else if (part_count == 4) {
        const ZSharpProviderBinding *binding =
            find_provider(providers, provider_count, parts[0]);
        ZSharpProviderValue provider_value;
        char provider_error[512] = {0};
        if (binding == NULL) {
            char *dependency_root = zsharp_project_dependency_root(project_root, parts[0], error, error_size);
            if (dependency_root) {
                ZSharpProgram *target_program = load_project_module(module_cache, parts[1], heap,
                    dependency_root, providers, provider_count, depth, error, error_size);
                free(dependency_root);
                if (target_program && find_visible_variable(target_program, room, parts[2], parts[3],
                        1, &variable, error, error_size)) ok = assign_variable_value(variable, value, error, error_size);
            }
        } else if (binding->provider->set_variable == NULL) {
            snprintf(error, error_size,
                     "provider for project '%s' does not allow variable "
                     "writes",
                     parts[0]);
        } else if (runtime_to_provider_value(value, &provider_value, error,
                                             error_size) &&
                   binding->provider->set_variable(
                       binding->provider->user_data, parts[1], parts[2],
                       parts[3], &provider_value, provider_error,
                       sizeof(provider_error))) {
            ok = 1;
        } else if (error[0] == '\0') {
            snprintf(error, error_size, "provider '%s': %s", parts[0],
                     provider_error[0] == '\0' ? "variable write failed"
                                                : provider_error);
        }
    } else {
        snprintf(error, error_size,
                 "object fields must be written with '.set.Field'");
    }
    free(storage);
    return ok;
}

typedef struct ResolvedObjectPath {
    ZSharpProgram *program;
    ZSharpRoom *room;
    RuntimeObject *object;
    int cross_file;
} ResolvedObjectPath;

static int resolve_object_path(
    ZSharpProgram *program, ZSharpRoom *caller_room, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, RuntimeModuleCache *module_cache, unsigned depth,
    const char *path, uint32_t expected_count, ResolvedObjectPath *resolved,
    char *error, size_t error_size) {
    char *storage = NULL;
    char *parts[ZSHARP_JSON_PATH_MAX_PARTS] = {0};
    size_t part_count = 0;
    ZSharpVariable *variable = NULL;
    ZSharpProgram *target_program = program;
    const char *room_name;
    const char *object_name;
    int cross_file = 0;
    if (!split_value_path(path, expected_count, &storage, parts, 5, &part_count,
                          error, error_size)) {
        return 0;
    }
    if (part_count == 2) {
        room_name = parts[0];
        object_name = parts[1];
    } else if (part_count == 3) {
        room_name = parts[1];
        object_name = parts[2];
        cross_file = strcmp(parts[0], program->source_name) != 0;
        if (cross_file) {
            target_program = load_project_module(
                module_cache, parts[0], heap, project_root, providers,
                provider_count, depth, error, error_size);
        }
    } else {
        free(storage);
        snprintf(error, error_size,
                 "external object paths are handled by their project "
                 "provider");
        return 0;
    }
    if (target_program != NULL &&
        find_visible_variable(target_program, caller_room, room_name,
                              object_name, cross_file, &variable, error,
                              error_size)) {
        if (variable->type != ZVALUE_OBJECT ||
            variable->runtime_object == NULL) {
            snprintf(error, error_size, "'%s' is not an object", object_name);
        } else {
            resolved->program = target_program;
            resolved->room = find_room(target_program, room_name);
            resolved->object = (RuntimeObject *)variable->runtime_object;
            resolved->cross_file = cross_file;
            free(storage);
            return 1;
        }
    }
    free(storage);
    return 0;
}

static uint64_t network_tick(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
#endif
}
static char *network_bridge(RuntimeNetworkService *service,const char *operation,
    const char *payload,char *error,size_t error_size) {
    return python_worker_network(service->scope, operation, payload, error, error_size);
}

static int multiplayer_integer(const RuntimeValue *value, unsigned maximum, unsigned *result) {
    double number;
    if (value->type != ZVALUE_NUMBER) return 0;
    number = strtod(value->number_text, NULL);
    if (!isfinite(number) || number < 1.0 || number > maximum || trunc(number) != number) return 0;
    *result = (unsigned)number;
    return 1;
}

static int multiplayer_instruction(RuntimeModuleCache *cache, RuntimeHeap *heap,
    const ZSharpInstruction *instruction, const RuntimeValue *args, RuntimeValue *value,
    char *error, size_t error_size) {
    RuntimeModuleCache *owner = cache->interop_owner ? cache->interop_owner : cache;
    int operation = instruction->number_operand;
    int online = operation == ZMULTIPLAYER_HOST_ONLINE || operation == ZMULTIPLAYER_JOIN_ONLINE;
    int hosting = operation == ZMULTIPLAYER_HOST || operation == ZMULTIPLAYER_HOST_ONLINE;
    unsigned port = 0, max_peers = 8;
    int ok = 1;
    char text[ZSHARP_MULTIPLAYER_MESSAGE_MAX + 1];
    ZSharpMultiplayer *session;

    if (hosting || operation == ZMULTIPLAYER_JOIN || online) {
        if (!multiplayer_integer(&args[online || operation == ZMULTIPLAYER_JOIN], 65535, &port)) {
            snprintf(error, error_size, "Multiplayer requires an integer port from 1 to 65535");
            return 0;
        }
    }
    if (hosting) {
        unsigned peer_arg = online ? 3 : 1;
        if (!owner->headless && cache->window_runtime == NULL) {
            snprintf(error, error_size, "Multiplayer.host requires a running game or zsharp run <script> --headless");
            return 0;
        }
        if (instruction->argument_count > peer_arg &&
            !multiplayer_integer(&args[peer_arg], ZSHARP_MULTIPLAYER_MAX_PEERS, &max_peers)) {
            snprintf(error, error_size, "Multiplayer.host requires an integer peer limit from 1 to 32");
            return 0;
        }
    }
    if ((operation == ZMULTIPLAYER_JOIN || operation == ZMULTIPLAYER_SEND) &&
        args[0].type != ZVALUE_TEXT) {
        snprintf(error, error_size, "Multiplayer.%s requires text as its first argument",
                 operation == ZMULTIPLAYER_JOIN ? "join" : "send");
        return 0;
    }
    if (online && (args[0].type != ZVALUE_TEXT || args[2].type != ZVALUE_TEXT ||
                   (!hosting && args[3].type != ZVALUE_TEXT))) {
        snprintf(error, error_size, "Online multiplayer requires text for the relay, fingerprint, and invite code");
        return 0;
    }

    LOCK_MULTIPLAYER();
    if (owner->multiplayer == NULL) owner->multiplayer = zsharp_multiplayer_create();
    session = owner->multiplayer;
    if (session == NULL) {
        UNLOCK_MULTIPLAYER();
        snprintf(error, error_size, "Could not allocate multiplayer state");
        return 0;
    }
    if (operation != ZMULTIPLAYER_SENDER && operation != ZMULTIPLAYER_CLOSE)
        zsharp_multiplayer_pump(session);
    value->type = ZVALUE_STATUS;
    switch (operation) {
        case ZMULTIPLAYER_HOST:
            value->number = zsharp_multiplayer_host(session, (uint16_t)port, max_peers);
            break;
        case ZMULTIPLAYER_JOIN:
            value->number = zsharp_multiplayer_join(session, args[0].text, (uint16_t)port);
            break;
        case ZMULTIPLAYER_HOST_ONLINE:
            value->number = zsharp_multiplayer_host_online(session, args[0].text, (uint16_t)port,
                                                          args[2].text, max_peers);
            break;
        case ZMULTIPLAYER_JOIN_ONLINE:
            value->number = zsharp_multiplayer_join_online(session, args[0].text, (uint16_t)port,
                                                          args[2].text, args[3].text);
            break;
        case ZMULTIPLAYER_INVITE_CODE:
            ok = copy_text_value(heap, zsharp_multiplayer_invite_code(session), value, error, error_size);
            break;
        case ZMULTIPLAYER_SEND:
            value->number = zsharp_multiplayer_send(session, args[0].text);
            if (value->number) zsharp_multiplayer_pump(session);
            break;
        case ZMULTIPLAYER_RECEIVE:
            zsharp_multiplayer_receive(session, text);
            snprintf(cache->multiplayer_sender, sizeof(cache->multiplayer_sender), "%s",
                     zsharp_multiplayer_sender(session));
            if (text[0]) ok = copy_text_value(heap, text, value, error, error_size);
            else { value->type = ZVALUE_TEXT; value->text = ""; }
            break;
        case ZMULTIPLAYER_CONNECTED:
            value->number = zsharp_multiplayer_connected(session);
            break;
        case ZMULTIPLAYER_IS_HOST:
            value->number = zsharp_multiplayer_is_host(session);
            break;
        case ZMULTIPLAYER_PEER_COUNT:
            snprintf(text, sizeof(text), "%u", zsharp_multiplayer_peer_count(session));
            ok = copy_text_value(heap, text, value, error, error_size);
            if (ok) {
                value->number_text = value->text;
                value->type = ZVALUE_NUMBER;
            }
            break;
        case ZMULTIPLAYER_SENDER:
            ok = copy_text_value(heap, cache->multiplayer_sender, value, error, error_size);
            break;
        case ZMULTIPLAYER_ERROR:
            ok = copy_text_value(heap, zsharp_multiplayer_error(session), value, error, error_size);
            break;
        case ZMULTIPLAYER_CLOSE:
            zsharp_multiplayer_close(session);
            cache->multiplayer_sender[0] = '\0';
            value->number = 1;
            break;
    }
    UNLOCK_MULTIPLAYER();
    return ok;
}

static RuntimeNetworkService *network_scope(RuntimeModuleCache *cache,ZSharpProgram *program,
    const char *root,char *error,size_t error_size) {
    RuntimeNetworkService *service;
    if(cache->network_count)return &cache->network[0];
    service=calloc(1,sizeof(*service));if(!service){snprintf(error,error_size,"out of memory");return NULL;}
    service->owner=program;service->root=zsharp_copy_text(root,strlen(root));
    if(!service->root){free(service);return NULL;}
    snprintf(service->scope,sizeof(service->scope),"%p:%p",(void*)cache,(void*)program);
    cache->network=service;cache->network_count=1;return service;
}
static int network_instruction(ZSharpProgram *program,ZSharpRoom *room,const ZSharpInstruction *in,
    RuntimeValue *args,RuntimeHeap *heap,const char *root,RuntimeModuleCache *cache,
    const ZSharpProviderBinding *providers,size_t provider_count,RuntimeValue *result,
    char *error,size_t error_size) {
    JSRuntime *rt=JS_NewRuntime();JSContext *ctx=rt?JS_NewContext(rt):NULL;JSValue list,json;
    const char *encoded=NULL;char *response=NULL;size_t i;int ok=1;
    RuntimeNetworkService *service=network_scope(cache,program,root,error,error_size);
    if(!ctx || !service){if(ctx)JS_FreeContext(ctx);if(rt)JS_FreeRuntime(rt);return 0;}
    list=JS_NewArray(ctx);
    for(i=0;i<in->argument_count;i++) {
        JSValue value;
        if(args[i].type!=ZVALUE_TEXT && args[i].type!=ZVALUE_NUMBER){snprintf(error,error_size,"network arguments require text or numbers");ok=0;break;}
        if(args[i].type==ZVALUE_TEXT &&
           ((!strcmp(in->operand,"HTTP.request") && i>0 && args[i-1].type==ZVALUE_TEXT && (!strcmp(args[i-1].text,"onResponse") || !strcmp(args[i-1].text,"onError"))) ||
            (i==1 && (!strcmp(in->operand,"Websocket.callback") || !strcmp(in->operand,"Websocket.connected") || !strcmp(in->operand,"Websocket.error") || !strcmp(in->operand,"Websocket.closed"))))) {
            ZSharpInstruction target={0};char storage[2048],canonical[2048];ZSharpProgram *owner=program;
            ZSharpRoom *target_room;ZSharpFunction *function;
            if(!zsharp_call_target_decode(args[i].text,&target,storage,sizeof(storage),error,error_size)){ok=0;break;}
            if(strcmp(target.call_file,program->source_name))
                owner=load_project_module(cache,target.call_file,heap,root,providers,provider_count,1,error,error_size);
            target_room=owner?find_room(owner,target.call_room):NULL;
            function=target_room?find_function(target_room,target.call_function):NULL;
            if(!function || !room_is_visible(target_room,room,owner!=program) ||
               (owner!=program && !function->is_public)) {snprintf(error,error_size,"invalid or inaccessible network callback");ok=0;break;}
            snprintf(canonical,sizeof(canonical),"%s:%s:%s",owner->source_name,target.call_room,target.call_function);
            value=JS_NewString(ctx,canonical);
        }else value=args[i].type==ZVALUE_TEXT?JS_NewString(ctx,args[i].text):JS_NewFloat64(ctx,strtod(args[i].number_text,NULL));
        JS_SetPropertyUint32(ctx,list,(uint32_t)i,value);
    }
    json=ok?JS_JSONStringify(ctx,list,JS_UNDEFINED,JS_UNDEFINED):JS_UNDEFINED;
    if(ok)encoded=JS_ToCString(ctx,json);
    if(ok && encoded)response=network_bridge(service,in->operand,encoded,error,error_size);
    if(!response)ok=0;
    if(ok && in->number_operand) {
        JSValue decoded=JS_ParseJSON(ctx,response,strlen(response),"network result");const char *text=JS_ToCString(ctx,decoded);
        if(!text || !JS_IsString(decoded)){snprintf(error,error_size,"invalid network response");ok=0;}
        else {memset(result,0,sizeof(*result));result->type=ZVALUE_TEXT;
            result->text=heap_add_text(heap,zsharp_copy_text(text,strlen(text)));if(!result->text)ok=0;}
        JS_FreeCString(ctx,text);JS_FreeValue(ctx,decoded);
    }
    free(response);JS_FreeCString(ctx,encoded);JS_FreeValue(ctx,json);JS_FreeValue(ctx,list);JS_FreeContext(ctx);JS_FreeRuntime(rt);
    return ok;
}

static int system_cancelled(void *context) {
    RuntimeModuleCache *cache = (RuntimeModuleCache *)context;
    return cache->window_runtime != NULL &&
        cache->window_runtime->is_cancelled != NULL &&
        cache->window_runtime->is_cancelled(cache->window_runtime->state);
}

static int system_prepare_window_audio(RuntimeModuleCache *cache, char *error,
                                       size_t error_size) {
    const ZSharpWindowRuntime *runtime = cache->window_audio_runtime;
    if (runtime != NULL && runtime->prepare_audio != NULL)
        return runtime->prepare_audio(runtime->state, error, error_size);
    /* Constructors before the window opens and Shutdown hooks run on the owner. */
    if (cache->window_audio_on_main) return zsharp_audio_prepare(error, error_size);
    return 1;
}

static int system_python_paths(const char *filename, char *python,
                                size_t python_size, char *helper,
                                size_t helper_size, char *error,
                                size_t error_size) {
    char *slash, *back;
    const char *override = getenv("ZSHARP_SPEECH_PYTHON");
    const char *home_override = getenv("ZSHARP_SPEECH_HOME");
    const char *bridge_override = getenv("ZSHARP_PYTHON_BRIDGE");
    const char *runtime_override = getenv("ZSHARP_PYTHON_RUNTIME");
    char home[2300] = {0}, managed[2600];
    char executable[2300] = {0};
    char bundled[2600] = {0};
    python[0] = '\0'; helper[0] = '\0';
    /* Speech has its own optional environment. Do not bootstrap the unrelated
     * language-bridge runtime or require zsharp_bridge.py just to locate it. */
#ifdef _WIN32
    {
        WCHAR wide[2300];
        DWORD length = GetModuleFileNameW(NULL, wide, sizeof(wide) / sizeof(wide[0]));
        if (length && length < sizeof(wide) / sizeof(wide[0]))
            WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1,
                                executable, sizeof(executable), NULL, NULL);
    }
#elif defined(__APPLE__)
    {
        uint32_t length = (uint32_t)sizeof(executable);
        if (_NSGetExecutablePath(executable, &length) != 0) executable[0] = '\0';
    }
#else
    {
        ssize_t length = readlink("/proc/self/exe", executable, sizeof(executable) - 1);
        if (length > 0) executable[length] = '\0';
    }
#endif
    slash = strrchr(executable, '/');
    back = strrchr(executable, '\\');
    if (back != NULL && (slash == NULL || back > slash)) slash = back;
    if (slash != NULL) *slash = '\0';
    else executable[0] = '\0';
    if (*executable) {
        int located;
        PYTHON_LOCK();
        located = python_bundle_directory(executable, 0, bundled, sizeof(bundled), error, error_size);
        PYTHON_UNLOCK();
        if (!located) return 0;
    }
    if (bridge_override != NULL && *bridge_override) {
        if (strlen(bridge_override) >= helper_size) {
            snprintf(error, error_size, "desktop speech helper path is too long");
            return 0;
        }
        snprintf(helper, helper_size, "%s", bridge_override);
        slash = strrchr(helper, '/');
        back = strrchr(helper, '\\');
        if (back != NULL && (slash == NULL || back > slash)) slash = back;
        if (slash == NULL || (size_t)(slash + 1 - helper) + strlen(filename) >= helper_size) {
            snprintf(error, error_size, "desktop speech helper path is invalid");
            return 0;
        }
        strcpy(slash + 1, filename);
    } else if (*bundled) {
        int count = snprintf(helper, helper_size, "%s/python/%s", bundled, filename);
        if (count < 0 || (size_t)count >= helper_size) {
            snprintf(error, error_size, "desktop speech helper path is too long");
            return 0;
        }
    } else {
        snprintf(error, error_size, "could not locate the desktop speech helper");
        return 0;
    }
    if (home_override != NULL) {
        if (!*home_override) {
            snprintf(error, error_size, "ZSHARP_SPEECH_HOME must be an absolute directory");
            return 0;
        }
        if (strlen(home_override) >= sizeof(home)) {
            snprintf(error, error_size, "ZSHARP_SPEECH_HOME is too long");
            return 0;
        }
        snprintf(home, sizeof(home), "%s", home_override);
#ifdef _WIN32
        if (!((home[0] == '/' && home[1] == '/') ||
              (home[0] == '\\' && home[1] == '\\') ||
              (strlen(home) >= 3 && home[1] == ':' && (home[2] == '/' || home[2] == '\\')))) {
#else
        if (home[0] != '/') {
#endif
            snprintf(error, error_size, "ZSHARP_SPEECH_HOME must be an absolute directory");
            return 0;
        }
    } else {
#ifdef _WIN32
        WCHAR local[2048];
        DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local,
                                                sizeof(local) / sizeof(local[0]));
        if (length && length < sizeof(local) / sizeof(local[0])) {
            char local_utf8[2000];
            if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, local, -1,
                                    local_utf8, sizeof(local_utf8), NULL, NULL))
                snprintf(home, sizeof(home), "%s/ZombieOS/ZSharp/speech", local_utf8);
        }
#else
        const char *user_home = getenv("HOME");
#ifdef __APPLE__
        if (user_home && *user_home == '/')
            snprintf(home, sizeof(home), "%s/Library/Application Support/ZSharp/speech", user_home);
#else
        const char *data_home = getenv("XDG_DATA_HOME");
        if (data_home && *data_home == '/')
            snprintf(home, sizeof(home), "%s/zsharp/speech", data_home);
        else if (user_home && *user_home == '/')
            snprintf(home, sizeof(home), "%s/.local/share/zsharp/speech", user_home);
#endif
#endif
    }
    if (override != NULL) {
        if (!*override || strlen(override) >= python_size) {
            snprintf(error, error_size, "ZSHARP_SPEECH_PYTHON must identify a Python executable"); return 0;
        }
        snprintf(python, python_size, "%s", override);
    } else if (*home) {
#ifdef _WIN32
        WCHAR wide[3000];
        snprintf(managed, sizeof(managed), "%s/venv/Scripts/python.exe", home);
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, managed, -1, wide,
                                sizeof(wide) / sizeof(wide[0])) &&
            GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES && strlen(managed) < python_size)
            snprintf(python, python_size, "%s", managed);
#else
        snprintf(managed, sizeof(managed), "%s/venv/bin/python", home);
        if (access(managed, X_OK) == 0 && strlen(managed) < python_size)
            snprintf(python, python_size, "%s", managed);
#endif
    }
    if (!*python && runtime_override != NULL && *runtime_override) {
        if (strlen(runtime_override) >= python_size) {
            snprintf(error, error_size, "ZSHARP_PYTHON_RUNTIME is too long"); return 0;
        }
        snprintf(python, python_size, "%s", runtime_override);
    }
    if (!*python && *bundled) {
        int present = python_path(managed, sizeof(managed), bundled, PYTHON_EXECUTABLE);
#ifdef _WIN32
        WCHAR wide[3000];
        if (present && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, managed, -1, wide,
                                sizeof(wide) / sizeof(wide[0])) &&
            GetFileAttributesW(wide) != INVALID_FILE_ATTRIBUTES && strlen(managed) < python_size)
            snprintf(python, python_size, "%s", managed);
#else
        if (present && access(managed, X_OK) == 0 && strlen(managed) < python_size)
            snprintf(python, python_size, "%s", managed);
#endif
    }
    if (!*python) {
#ifdef _WIN32
        snprintf(python, python_size, "python");
#else
        snprintf(python, python_size, "python3");
#endif
    }
    return 1;
}

static ZSharpSpeechService *system_speech(RuntimeModuleCache *cache,
                                          const char *root, char *error,
                                          size_t error_size) {
    char python[2048] = {0}, helper[2300] = {0}, ignored[512] = {0};
    RuntimeSpeechService entry, *resized;
    size_t index;
    for (index = 0; index < cache->speech_count; index++)
        if (strcmp(cache->speech[index].root, root) == 0)
            return cache->speech[index].service;
    /* Native system-voice presets do not depend on a Python installation. */
    if (!system_python_paths("zsharp_voice.py", python, sizeof(python), helper,
                              sizeof(helper), ignored, sizeof(ignored))) {
        python[0] = '\0';
        helper[0] = '\0';
    }
    entry.root = zsharp_copy_text(root, strlen(root));
    entry.service = entry.root == NULL ? NULL :
        zsharp_speech_create(root, python, helper, error, error_size);
    if (entry.service == NULL) {
        if (entry.root == NULL) snprintf(error, error_size, "out of memory");
        free(entry.root);
        return NULL;
    }
    resized = (RuntimeSpeechService *)realloc(cache->speech,
        (cache->speech_count + 1) * sizeof(*resized));
    if (resized == NULL) {
        zsharp_speech_destroy(entry.service); free(entry.root);
        snprintf(error, error_size, "out of memory"); return NULL;
    }
    cache->speech = resized;
    cache->speech[cache->speech_count++] = entry;
    return entry.service;
}

static FILE *system_open_file(const char *path) {
#ifdef _WIN32
    WCHAR wide[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide,
                             sizeof(wide) / sizeof(wide[0]))) return NULL;
    return _wfopen(wide, L"rb");
#else
    return fopen(path, "rb");
#endif
}

static void system_remove_file(const char *path) {
    if (path == NULL || !*path) return;
#ifdef _WIN32
    WCHAR wide[4096];
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide,
                            sizeof(wide) / sizeof(wide[0]))) DeleteFileW(wide);
#else
    remove(path);
#endif
}

static int system_temp_file(char *path, size_t capacity, char *error,
                             size_t error_size) {
#ifdef _WIN32
    WCHAR directory[MAX_PATH], filename[MAX_PATH];
    DWORD length = GetTempPathW(MAX_PATH, directory);
    if (!length || length >= MAX_PATH ||
        !GetTempFileNameW(directory, L"zsi", 0, filename)) {
        snprintf(error, error_size, "could not create a private speech result file");
        return 0;
    }
    if (capacity > INT_MAX ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, filename, -1,
                             path, (int)capacity, NULL, NULL)) {
        DeleteFileW(filename);
        if (capacity) path[0] = '\0';
        snprintf(error, error_size, "speech result temporary path is too long");
        return 0;
    }
#else
    const char *directory = getenv("TMPDIR");
    int descriptor;
    int length = snprintf(path, capacity, "%s/zsharp-input-XXXXXX",
                          directory && *directory == '/' ? directory : "/tmp");
    if (length < 0 || (size_t)length >= capacity || (descriptor = mkstemp(path)) < 0) {
        snprintf(error, error_size, "could not create a private speech result file");
        return 0;
    }
    close(descriptor);
#endif
    return 1;
}

static int system_microphone_input(RuntimeModuleCache *cache, RuntimeHeap *heap, double seconds,
                                    RuntimeValue *result, char *error,
                                    size_t error_size) {
    char python[2048], helper[2300], recording[4096] = {0}, output[4096] = {0};
    const char *preflight[] = {"preflight"};
    const char *transcribe[3];
    FILE *file;
    char *text;
    size_t length;
    int ok = 0;
    if (!system_python_paths("zsharp_speech_input.py", python, sizeof(python),
                              helper, sizeof(helper), error, error_size) ||
        !zsharp_speech_input_run(python, helper, preflight, 1, 30000,
                                  system_cancelled, cache, error, error_size)) return 0;
    /* Never open the microphone before checking the offline recognizer/model. */
    if (!system_prepare_window_audio(cache, error, error_size) ||
        !zsharp_audio_capture_temp(seconds, system_cancelled, cache, recording,
                                   sizeof(recording), error, error_size)) return 0;
    if (recording[0] == '\0') {
        result->type = ZVALUE_TEXT;
        result->text = "";
        return 1;
    }
    if (!system_temp_file(output, sizeof(output), error, error_size)) goto done;
    transcribe[0] = "transcribe";
    transcribe[1] = recording;
    transcribe[2] = output;
    if (!zsharp_speech_input_run(python, helper, transcribe, 3, 30000,
                                  system_cancelled, cache, error, error_size)) goto done;
    file = system_open_file(output);
    if (file == NULL) { snprintf(error, error_size, "speech recognition returned no result"); goto done; }
    text = (char *)malloc(65537);
    if (text == NULL) { fclose(file); snprintf(error, error_size, "out of memory"); goto done; }
    length = fread(text, 1, 65536, file);
    if (ferror(file) || fgetc(file) != EOF || memchr(text, '\0', length) != NULL) {
        free(text); fclose(file);
        snprintf(error, error_size, "speech recognition result exceeds 64 KiB or is invalid");
        goto done;
    }
    fclose(file);
    text[length] = '\0';
    result->type = ZVALUE_TEXT;
    result->text = heap_add_text(heap, text);
    ok = result->text != NULL;
    if (!ok) snprintf(error, error_size, "out of memory");
done:
    system_remove_file(recording);
    system_remove_file(output);
    return ok;
}


static int cli_instruction(const ZSharpSystemOperation *op,
                           const RuntimeValue *args, RuntimeHeap *heap,
                           ZSharpConsole *console, RuntimeValue *result,
                           char *error, size_t error_size) {
#if defined(ZSHARP_PLAYER_ONLY) || defined(__ANDROID__)
    (void)op; (void)args; (void)heap; (void)console; (void)result;
    snprintf(error, error_size, "ZSharp.CLI is unavailable in players");
    return 0;
#else
    if (!console) {
        snprintf(error, error_size, "%s requires a native console script", op->name);
        return 0;
    }
    result->type = op->result;
    if (!strcmp(op->name, "CLI.exit")) {
        int32_t code;
        if (args[0].type != ZVALUE_NUMBER || !args[0].number_text ||
            !zsharp_decimal_to_int32(args[0].number_text, &code) || code < 0 || code > 255) {
            snprintf(error, error_size, "CLI.exit requires an integer from 0 to 255");
            return 0;
        }
        console->exit_code = code;
        console->exit_requests++;
        return 1;
    }
    if (!strcmp(op->name, "CLI.args")) {
        ZSharpVariable *array = calloc(1, sizeof(*array));
        if (!array) goto oom;
        array->type = ZVALUE_TEXT_ARRAY;
        array->name = "CLI.args";
        if (console->argc) {
            array->text_items = calloc((size_t)console->argc, sizeof(*array->text_items));
            if (!array->text_items) { free_runtime_array(array); goto oom; }
        }
        for (int i = 0; i < console->argc; i++) {
            const char *arg = console->argv[i];
            array->text_items[i] = zsharp_copy_text(arg, strlen(arg));
            if (!array->text_items[i]) { free_runtime_array(array); goto oom; }
            array->text_item_count++;
        }
        result->array = heap_add_array(heap, array);
        if (!result->array) goto oom;
        return 1;
    }
    if (!strcmp(op->name, "CLI.cwd")) {
        result->text = console->cwd;
        return 1;
    }
    if (!strcmp(op->name, "FS.storeZip")) {
        if (args[0].type != ZVALUE_TEXT || args[1].type != ZVALUE_TEXT_ARRAY || !args[1].array) {
            snprintf(error, error_size, "FS.storeZip requires an output path and text() files");
            return 0;
        }
        return zsharp_cli_store_zip(console->cwd, args[0].text, args[1].array->text_items,
                                    args[1].array->text_item_count, error, error_size);
    }
    if (!strcmp(op->name, "FS.list")) {
        char *path = NULL;
        int status;
        if (args[0].type != ZVALUE_TEXT || !args[0].text || !*args[0].text) {
            snprintf(error, error_size, "FS.list requires a nonempty directory path");
            return 0;
        }
        if (!zsharp_cli_fs("Path.absolute", console->cwd, args[0].text, NULL, &path, &status, error, error_size))
            return 0;
        ZSharpVariable *array = calloc(1, sizeof(*array));
        if (!array) { free(path); goto oom; }
        array->name = "FS.list";
        array->type = ZVALUE_TEXT_ARRAY;
        int ok = zsharp_cli_list(path, &array->text_items, &array->text_item_count, error, error_size);
        free(path);
        if (!ok) { free_runtime_array(array); return 0; }
        result->array = heap_add_array(heap, array);
        if (!result->array) goto oom;
        return 1;
    }
    if (!strcmp(op->name, "CLI.run") || !strcmp(op->name, "CLI.runEnv") || !strcmp(op->name, "CLI.check")) {
        int with_env = op->minimum_arguments == 3;
        if (args[0].type != ZVALUE_TEXT || args[1].type != ZVALUE_TEXT_ARRAY || !args[1].array ||
            (with_env && (args[2].type != ZVALUE_TEXT_ARRAY || !args[2].array))) {
            snprintf(error, error_size, "%s requires an executable and text() arguments%s",
                     op->name, with_env ? " and text() environment overrides" : "");
            return 0;
        }
        const ZSharpVariable *argv = args[1].array, *env = with_env ? args[2].array : NULL;
        unsigned long code;
        if (!zsharp_cli_process(console->cwd, args[0].text, argv->text_items, argv->text_item_count,
                               env ? env->text_items : NULL, env ? env->text_item_count : 0,
                               &code, error, error_size)) return 0;
        if (!op->result) {
            if (code) snprintf(error, error_size, "CLI.check: child exited with code %lu", code);
            return code == 0;
        }
        char buffer[32];
        snprintf(buffer, sizeof(buffer), "%lu", code);
        result->number_text = heap_add_text(heap, zsharp_copy_text(buffer, strlen(buffer)));
        if (!result->number_text) goto oom;
        return 1;
    }
    if (!strcmp(op->name, "FS.readHex")) {
        size_t offset, count;
        char *hex = NULL;
        if (args[0].type != ZVALUE_TEXT ||
            args[1].type != ZVALUE_NUMBER || !args[1].number_text ||
            args[2].type != ZVALUE_NUMBER || !args[2].number_text ||
            !zsharp_decimal_to_size(args[1].number_text, &offset) ||
            !zsharp_decimal_to_size(args[2].number_text, &count)) {
            snprintf(error, error_size, "FS.readHex requires a path and nonnegative integer offset and count");
            return 0;
        }
        if (!zsharp_cli_read_hex(console->cwd, args[0].text, offset, count,
                                 &hex, error, error_size)) return 0;
        result->text = heap_add_text(heap, hex);
        if (!result->text) goto oom;
        return 1;
    }
    for (unsigned i = 0; i < op->minimum_arguments; i++) {
        if (args[i].type != ZVALUE_TEXT) {
            snprintf(error, error_size, "%s argument %u requires text", op->name, i + 1);
            return 0;
        }
    }
    if (!strcmp(op->name, "CLI.error")) {
        if (fprintf(stderr, "%s\n", args[0].text) < 0 || fflush(stderr) != 0) {
            snprintf(error, error_size, "CLI.error could not write to stderr");
            return 0;
        }
        return 1;
    }
    char *text = NULL;
    int status = 0;
    if (!zsharp_cli_fs(op->name, console->cwd, args[0].text,
                       op->minimum_arguments == 2 ? args[1].text : NULL,
                       &text, &status, error, error_size)) return 0;
    if (op->result == ZVALUE_TEXT) {
        result->text = heap_add_text(heap, text);
        if (!result->text) goto oom;
    } else result->number = status;
    return 1;
oom:
    snprintf(error, error_size, "out of memory in %s", op->name);
    return 0;
#endif
}

#include "vm_desktop.inc"

static int system_instruction(ZSharpProgram *program, ZSharpRoom *room,
                               const ZSharpInstruction *instruction,
                               const RuntimeValue *arguments, RuntimeHeap *heap,
                               const char *root, RuntimeModuleCache *cache,
                               RuntimeValue *result, char *error,
                               size_t error_size) {
    const ZSharpSystemOperation *operation = zsharp_system_operation(instruction->operand);
    const char *text[3] = {NULL, NULL, NULL};
    size_t i;
    int desktop_numbers = operation && !strcmp(operation->family, "Desktop") &&
        strcmp(operation->name, "Desktop.typeText") && strcmp(operation->name, "Desktop.sendKeys");
    int listen = operation && !strcmp(operation->name, "Microphone.listen");
    char *name;
    if (operation == NULL || instruction->argument_count < operation->minimum_arguments ||
        instruction->argument_count > operation->maximum_arguments || instruction->argument_count > 3) {
        snprintf(error, error_size, "invalid system API instruction");
        return 0;
    }
    memset(result, 0, sizeof(*result));
    if (!strcmp(operation->family, "CLI"))
        return cli_instruction(operation, arguments, heap, cache->console, result, error, error_size);
    if (!strcmp(operation->family, "Timer") || !strcmp(operation->family, "Hardware") ||
        (!strcmp(operation->family, "Desktop") && !instruction->argument_count)) {
#if defined(__ANDROID__) || defined(ZSHARP_PLAYER_ONLY)
        snprintf(error, error_size, "%s requires the native desktop runtime", operation->name);
        return 0;
#else
        if (!strcmp(operation->family, "Timer"))
            return desktop_timer(operation, arguments, heap, cache, program, room, root, result, error, error_size);
        if (!strcmp(operation->family, "Hardware"))
            return desktop_hardware(operation, arguments, heap, runtime_service_owner(cache),
                                    result, error, error_size);
        return zsharp_desktop_open_panel_ex(operation->name + 8, system_cancelled, cache, error, error_size);
#endif
    }
    if (!strcmp(operation->family, "Window")) {
        const ZSharpWindowRuntime *runtime = cache->window_runtime;
        int watch = !strcmp(operation->name, "Window.watchFullscreen");
        int unwatch = !strcmp(operation->name, "Window.unwatchFullscreen");
        int status = 0;
        if (!runtime || !runtime->window_command) {
            snprintf(error, error_size, "%s requires a running native desktop window", operation->name);
            return 0;
        }
        if (instruction->argument_count > (size_t)watch) {
            if (arguments[0].type != ZVALUE_TEXT || !arguments[0].text || !*arguments[0].text) {
                snprintf(error, error_size, "%s expects a window file name without the extension", operation->name);
                return 0;
            }
            runtime = named_window(cache, arguments[0].text, strlen(arguments[0].text));
            if (!runtime || !runtime->window_command) {
                snprintf(error, error_size, "unknown application window '%s'", arguments[0].text);
                return 0;
            }
        }
#if !defined(_WIN32) || defined(ZSHARP_PLAYER_ONLY)
        if (watch || unwatch || !strcmp(operation->name, "Window.isFullscreenCovered") ||
            !strcmp(operation->name, "Window.hidePreservingWorkArea")) {
            snprintf(error, error_size, "%s requires Windows", operation->name);
            return 0;
        }
#else
        if (watch || unwatch) {
            char callback[DESKTOP_TARGET_SIZE];
            if (watch && !desktop_validate_target(program, room, root,
                &arguments[instruction->argument_count - 1], 1, callback, error, error_size)) return 0;
            return desktop_watch((cache->interop_owner ? cache->interop_owner : cache)->desktop_events,
                runtime, watch ? callback : NULL, error, error_size);
        }
#endif
        if (!strcmp(operation->name, "Window.isOpen")) {
            result->type = ZVALUE_STATUS;
            result->number = !runtime->is_cancelled || !runtime->is_cancelled(runtime->state);
            return 1;
        }
        if (!runtime->window_command(runtime->state, operation->name + sizeof("Window.") - 1,
                                     &status, error, error_size)) return 0;
        result->type = operation->result;
        if (operation->result == ZVALUE_NUMBER) {
            char buffer[32];
            snprintf(buffer, sizeof(buffer), "%d", status);
            result->number_text = heap_add_text(heap, zsharp_copy_text(buffer, strlen(buffer)));
            if (!result->number_text) { snprintf(error, error_size, "out of memory"); return 0; }
        } else result->number = status != 0;
        return 1;
    }
    for (i = 0; i < instruction->argument_count; i++) {
        int duration = listen || (!strcmp(operation->name, "Microphone.record") && i == 1);
        if (duration && arguments[i].type != ZVALUE_NUMBER) {
            snprintf(error, error_size, "%s requires a numeric duration", operation->name);
            return 0;
        }
        if (arguments[i].type == ZVALUE_TEXT) text[i] = arguments[i].text;
        else if ((desktop_numbers || duration) &&
                 arguments[i].type == ZVALUE_NUMBER)
            text[i] = arguments[i].number_text;
        else {
            snprintf(error, error_size, "%s argument %zu requires text%s",
                     operation->name, i + 1, desktop_numbers ? " or a number" : "");
            return 0;
        }
    }
    if (!strcmp(operation->family, "Desktop"))
        return zsharp_desktop_action(operation->name + 8, text,
                                     instruction->argument_count, error, error_size);
    if (!strcmp(operation->name, "Speech.createVoice")) {
        ZSharpSpeechService *service = system_speech(cache, root, error, error_size);
        return service != NULL && zsharp_speech_create_voice(service, text[0], text[1],
            system_cancelled, cache, error, error_size);
    }
    if (!strcmp(operation->name, "Speech.speak")) {
        ZSharpSpeechService *service = system_speech(cache, root, error, error_size);
        if (service != NULL && text[0][0] != '\0') {
            char ignored[512] = {0};
            /* Playback runs on the speech worker. Preserve asynchronous errors. */
            (void)system_prepare_window_audio(cache, ignored, sizeof(ignored));
        }
        return service != NULL && zsharp_speech_speak(service, text[0],
            instruction->argument_count > 1 ? text[1] : "", error, error_size);
    }
    if (!strcmp(operation->name, "Speech.prepare")) {
        ZSharpSpeechService *service = system_speech(cache, root, error, error_size);
        return service != NULL && zsharp_speech_prepare(service, text[0],
            system_cancelled, cache, error, error_size);
    }
    if (!strcmp(operation->name, "Speech.isSpeaking")) {
        int active = 0;
        for (i = 0; i < cache->speech_count; i++) {
            if (strcmp(cache->speech[i].root, root) == 0 &&
                !zsharp_speech_poll(cache->speech[i].service, &active, error, error_size)) return 0;
        }
        result->type = ZVALUE_STATUS;
        result->number = active;
        return 1;
    }
    if (!strcmp(operation->name, "Microphone.setInputDevice"))
        return system_prepare_window_audio(cache, error, error_size) &&
            zsharp_audio_select_input(text[0], error, error_size);
    if (!strcmp(operation->name, "Speaker.setOutputDevice"))
        return system_prepare_window_audio(cache, error, error_size) &&
            zsharp_audio_select_output(text[0], error, error_size);
    if (!strcmp(operation->name, "Microphone.getInput"))
        return system_microphone_input(cache, heap, 30.0, result, error, error_size);
    if (listen) {
        char *end = NULL;
        double seconds = strtod(text[0], &end);
        if (end == text[0] || *end != '\0' || !isfinite(seconds) || seconds < 0.05 || seconds > 30.0) {
            snprintf(error, error_size, "Microphone.listen duration must be 0.05..30 seconds");
            return 0;
        }
        return system_microphone_input(cache, heap, seconds, result, error, error_size);
    }
    if (!strcmp(operation->name, "Microphone.record")) {
        char *end = NULL;
        double seconds = strtod(text[1], &end);
        if (end == text[1] || *end != '\0') {
            snprintf(error, error_size, "Microphone.record requires a duration in s or ms");
            return 0;
        }
        return system_prepare_window_audio(cache, error, error_size) &&
            zsharp_audio_record(root, text[0], seconds, system_cancelled,
                                cache, error, error_size);
    }
    if (!strcmp(operation->name, "Microphone.level")) {
        char level[64];
        snprintf(level, sizeof(level), "%.9f", zsharp_audio_level());
        result->type = ZVALUE_NUMBER;
        result->number_text = heap_add_text(heap, zsharp_copy_text(level, strlen(level)));
        if (result->number_text != NULL) return 1;
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    if (!strcmp(operation->name, "Microphone.getInputDevice") ||
        !strcmp(operation->name, "Speaker.getOutputDevice")) {
        if (!system_prepare_window_audio(cache, error, error_size)) return 0;
        name = !strcmp(operation->family, "Microphone") ?
            zsharp_audio_selected_input(error, error_size) :
            zsharp_audio_selected_output(error, error_size);
        if (name == NULL && error[0] != '\0') return 0;
        result->type = name == NULL ? ZVALUE_NULL : ZVALUE_TEXT;
        if (name != NULL && (result->text = heap_add_text(heap, name)) == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        return 1;
    }
    snprintf(error, error_size, "desktop API operation is not implemented");
    return 0;
}

static int execution_cancelled(const ZSharpWindowRuntime *runtime,
                               const ZSharpActivePlacement *placement) {
    if (runtime == NULL) return 0;
    return (runtime->is_cancelled != NULL && runtime->is_cancelled(runtime->state)) ||
           (placement != NULL && !runtime->placement_active(runtime->state, placement));
}

static int wait_for_placement(RuntimeModuleCache *cache, RuntimeHeap *heap,
                              const char *milliseconds, char *error, size_t error_size) {
    char *end;
    double remaining;
    char tail[16];
    if (cache->placement == NULL)
        return cooperative_window_wait(cache, heap, milliseconds, error, error_size);
    remaining = strtod(milliseconds, &end);
    if (*end != '\0' || !isfinite(remaining) || remaining <= 10.0 || remaining > 604800000.0)
        return cooperative_window_wait(cache, heap, milliseconds, error, error_size);
    while (remaining > 10.0) {
        if (execution_cancelled(cache->window_runtime, cache->placement)) {
            snprintf(error, error_size, "placement task stopped");
            return 0;
        }
        if (!cooperative_window_wait(cache, heap, "10", error, error_size)) return 0;
        remaining -= 10.0;
    }
    snprintf(tail, sizeof(tail), "%u", (unsigned)ceil(remaining));
    return cooperative_window_wait(cache, heap, tail, error, error_size);
}

#ifdef ZSHARP_NATIVE_WEB
typedef struct WebDispatch {
    ZSharpWebServer **server;
    RuntimeModuleCache *service_owner;
    const ZSharpProviderBinding *providers;
    size_t count;
    char *root;
    const ZSharpWindowRuntime *window_audio_runtime;
} WebDispatch;

static int run_web_handler(void *context, const char *name, ZSharpWebRequest *request,
                           char *error, size_t error_size);
static void finish_web_request(ZSharpWebRequest *request);

static int runtime_web_call(RuntimeModuleCache *cache, const char *root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    const ZSharpInstruction *instruction, const RuntimeValue *args, RuntimeHeap *heap,
    RuntimeValue *out, char *error, size_t error_size) {
    const char *text[32];
    ZSharpWebDataKind kinds[32];
    const ZSharpWebOperation *method = zsharp_web_operation(instruction->operand);
    size_t count = instruction->argument_count;
    const char *name = instruction->operand;
    char *result = NULL;
    ZSharpWebServer **server = cache->shared_server ? cache->shared_server : &cache->web_server;
    int ok;
    if (!method || count < method->minimum || count > method->maximum) {
        snprintf(error, error_size, "invalid native API operation");
        return 0;
    }
    for (size_t i = 0; i < count; ++i) {
        switch (args[i].type) {
            case ZVALUE_TEXT: text[i] = args[i].text; kinds[i] = ZSHARP_WEB_DATA_TEXT; break;
            case ZVALUE_NUMBER: text[i] = args[i].number_text; kinds[i] = ZSHARP_WEB_DATA_NUMBER; break;
            case ZVALUE_STATUS: text[i] = args[i].number ? "alive" : "dead"; kinds[i] = ZSHARP_WEB_DATA_STATUS; break;
            case ZVALUE_NULL: text[i] = NULL; kinds[i] = ZSHARP_WEB_DATA_NULL; break;
            default:
                snprintf(error, error_size, "%s expects text, numbers, status, or null", name);
                return 0;
        }
    }
    memset(out, 0, sizeof(*out));
    if (!strncmp(name, "ENV.", 4)) {
        if (kinds[0] != ZSHARP_WEB_DATA_TEXT || (count > 1 && kinds[1] != ZSHARP_WEB_DATA_TEXT)) {
            snprintf(error, error_size, "ENV expects text arguments");
            return 0;
        }
        ok = zsharp_env_get(root, text[0], count > 1 ? text[1] : NULL, &result, error, error_size);
    } else if (!strncmp(name, "Numeric.", 8)) {
        int divide = !strcmp(name, "Numeric.divide");
        unsigned precision = 0;
        size_t index = divide ? 2u : 1u;
        const char *digits = text[index];
        ok = kinds[0] == ZSHARP_WEB_DATA_NUMBER && (!divide || kinds[1] == ZSHARP_WEB_DATA_NUMBER) &&
             kinds[index] == ZSHARP_WEB_DATA_NUMBER && digits &&
             strlen(digits) <= 4 && digits[strspn(digits, "0123456789")] == 0 &&
             (count == index + 1 || kinds[index + 1] == ZSHARP_WEB_DATA_TEXT);
        if (!ok) {
            snprintf(error, error_size, "Numeric expects numbers, an integer precision, and an optional rounding mode");
            return 0;
        }
        precision = (unsigned)strtoul(digits, NULL, 10);
        result = zsharp_decimal_divide_rounded(text[0], divide ? text[1] : "1", precision,
            count > index + 1 ? text[index + 1] : "half-even", error, error_size);
        ok = result != NULL;
    } else if (!strncmp(name, "Server.", 7) || !strncmp(name, "Session.", 8)) {
        if (!strcmp(name, "Server.listen") && !cache->web_request && !cache->web_dispatch) {
            WebDispatch *dispatch = calloc(1, sizeof(*dispatch));
            if (!dispatch || !(dispatch->root = zsharp_copy_text(root, strlen(root)))) {
                free(dispatch);
                snprintf(error, error_size, "out of memory");
                return 0;
            }
            dispatch->server = server;
            dispatch->service_owner = runtime_service_owner(cache);
            dispatch->providers = providers;
            dispatch->count = provider_count;
            dispatch->window_audio_runtime = cache->window_audio_runtime;
            cache->web_dispatch = dispatch;
        }
        ok = zsharp_server_call(server, cache->web_request, root, name, text, count,
                                run_web_handler, cache->web_dispatch, finish_web_request,
                                &result, error, error_size);
    } else if (!strncmp(name, "Log.", 4)) {
        ok = zsharp_web_log(server, cache->web_request, name, text, count, error, error_size);
    } else {
        ok = zsharp_web_data_call(&cache->web_data, root, name, text, kinds,
                                  count, &result, error, error_size);
    }
    if (!ok || !instruction->number_operand) {
        free(result);
        return ok;
    }
    if (method->result == WEB_STATUS) {
        out->type = ZVALUE_STATUS;
        out->number = !strcmp(name, "ENV.has") ? result != NULL : result && !strcmp(result, "alive");
        free(result);
    } else {
        char *owned = heap_add_text(heap, result ? result : zsharp_copy_text("", 0));
        if (!owned) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        out->type = method->result == WEB_NUMBER ? ZVALUE_NUMBER : ZVALUE_TEXT;
        if (out->type == ZVALUE_NUMBER) out->number_text = owned;
        else out->text = owned;
    }
    return 1;
}
#endif

typedef struct RuntimeTry {
    struct RuntimeTry *previous;
    size_t catch_at, finally_at, end, begin, stack_height, catch_local;
    size_t jump;
    size_t error_instruction;
    char *error;
    int phase, action;
} RuntimeTry;

static void clear_try(RuntimeTry **current, LocalValue *locals, size_t *count) {
    RuntimeTry *region = *current;
    if (region->catch_local < *count) {
        memmove(locals + region->catch_local, locals + region->catch_local + 1,
                (*count - region->catch_local - 1) * sizeof(*locals));
        --*count;
    }
    *current = region->previous;
    free(region->error);
    free(region);
}

static int execute_function(ZSharpProgram *program, ZSharpRoom *room,
    ZSharpFunction *function, RuntimeObject *current_object, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers, size_t provider_count,
    RuntimeModuleCache *module_cache, unsigned depth, const RuntimeValue *arguments,
    size_t argument_count, const char *selected_outcome, RuntimeValue *return_value,
    int *did_return, char *error, size_t error_size);

static int mod_source_shape(const char *source) {
    ZSharpLexer lexer;
    size_t depth = 0;
    zsharp_lexer_init(&lexer, source);
    for (size_t i = 0; i < 1024; ++i) {
        ZSharpToken token = zsharp_lexer_next(&lexer);
        switch (token.type) {
            case ZTOKEN_EOF: return depth == 0;
            case ZTOKEN_IDENTIFIER: case ZTOKEN_STRING: case ZTOKEN_NUMBER:
            case ZTOKEN_COMMA: case ZTOKEN_EQUAL: case ZTOKEN_COLON: case ZTOKEN_DOT: case ZTOKEN_MINUS:
                break;
            case ZTOKEN_LEFT_BRACKET: case ZTOKEN_LEFT_PAREN:
                if (++depth > 4) return 0;
                break;
            case ZTOKEN_RIGHT_BRACKET: case ZTOKEN_RIGHT_PAREN:
                if (!depth) return 0;
                --depth;
                break;
            default: return 0;
        }
    }
    return 0;
}

static int run_mod_feed(const char *game_id, const char *project_root,
    const char *addon_id, const char *module, RuntimeHeap *heap,
    const ZSharpProviderBinding *providers, size_t provider_count, RuntimeModuleCache *cache,
    unsigned depth, char *error, size_t error_size) {
    ZSharpProgram submission;
    ZSharpProgram *definition;
    const ZSharpFunction *feed;
    ZSharpFunction *handler;
    ZSharpDiagnostic diagnostic = {0};
    ZSharpModFeed grouped;
    const ZSharpInstruction *inputs[ZSHARP_MOD_FEED_LIMIT] = {0};
    RuntimeValue values[ZSHARP_MOD_FEED_LIMIT] = {0}, ignored = {0};
    const char *definition_name;
    char *source = NULL, *archive = NULL, *path = NULL;
    int returned = 0, ok = 0, written, named;
    size_t path_size;
    if (!zsharp_addon_read_mod_module(game_id, addon_id, module, &source, &archive, error, error_size))
        return 0;
    zsharp_program_init(&submission);
    if (!mod_source_shape(source)) {
        snprintf(error, error_size, "the mod module must contain a bounded literal Mod.feed submission");
        goto done;
    }
    if (!zsharp_parse_source(source, module, &submission, &diagnostic)) {
        snprintf(error, error_size, "mod source:%u:%u: %s", diagnostic.line,
                 diagnostic.column, diagnostic.message);
        goto done;
    }
    if (!zsharp_mod_submission(&submission, game_id, &grouped, &feed, &definition_name,
                               error, error_size)) goto done;
    named = grouped.path_count > 0;
    if (named && !zsharp_package_check_mod_paths(archive, game_id, addon_id, module, source,
                                                &grouped, error, error_size)) goto done;
    path_size = strlen(project_root) + strlen(definition_name) + sizeof("/.zsmod");
    path = malloc(path_size);
    if (!path) {
        snprintf(error, error_size, "out of memory reading mod definition");
        goto done;
    }
    written = snprintf(path, path_size, "%s/%s.zsmod", project_root, definition_name);
    if (written < 0 || (size_t)written >= path_size) goto done;
    {
        char *owned_path = path;
        path = NULL;
        definition = load_project_module_path(cache, owned_path, heap, project_root,
                                              providers, provider_count, depth, NULL,
                                              error, error_size);
    }
    if (!definition || !zsharp_mod_definition_valid(definition, error, error_size)) goto done;
    handler = find_function(&definition->rooms[0], feed->name);
    if (!handler || !handler->is_public || handler->is_horde || handler->return_type != ZRETURN_VOID ||
        handler->parameter_count > ZSHARP_MOD_FEED_LIMIT ||
        (!named && handler->parameter_count != feed->instruction_count - 1)) {
        snprintf(error, error_size, "Mod.feed argument count or handler '%s' does not match the game definition",
                 feed->name);
        goto done;
    }
    if (named) {
        for (size_t i = 0; i < grouped.field_count; ++i) {
            const ZSharpModField *field = &grouped.fields[i];
            size_t parameter = 0;
            while (parameter < handler->parameter_count &&
                   !zsharp_mod_field_matches(handler->parameters[parameter].name, field->name))
                ++parameter;
            if (parameter == handler->parameter_count) {
                snprintf(error, error_size, "unknown Mod.feed field '%s' for game handler '%s'",
                         field->name, handler->name);
                goto done;
            }
            inputs[parameter] = field->value;
        }
    } else {
        for (size_t i = 0; i < handler->parameter_count; ++i) inputs[i] = &feed->instructions[i];
    }
    for (size_t i = 0; i < handler->parameter_count; ++i) {
        const ZSharpInstruction *input = inputs[i];
        RuntimeValue *value = &values[i];
        if (!input) {
            snprintf(error, error_size, "missing Mod.feed field '%s' for game handler '%s'",
                     handler->parameters[i].name, handler->name);
            goto done;
        }
        switch (input->op) {
            case ZOP_PUSH_TEXT:
                value->type = ZVALUE_TEXT;
                value->text = heap_add_text(heap, zsharp_copy_text(input->operand, strlen(input->operand)));
                if (!value->text) goto memory;
                break;
            case ZOP_PUSH_NUMBER:
                value->type = ZVALUE_NUMBER;
                value->number_text = heap_add_text(heap, zsharp_copy_text(input->operand, strlen(input->operand)));
                if (!value->number_text) goto memory;
                break;
            case ZOP_PUSH_STATUS:
                value->type = ZVALUE_STATUS;
                value->number = input->number_operand != 0;
                break;
            default: value->type = ZVALUE_NULL; break;
        }
        if (value->type != handler->parameters[i].type) {
            snprintf(error, error_size, "Mod.feed value for '%s' does not match the game parameter type",
                     handler->parameters[i].name);
            goto done;
        }
    }
    ok = execute_function(definition, &definition->rooms[0], handler, NULL,
        heap, project_root, providers, provider_count, cache, depth + 1,
        values, handler->parameter_count, NULL, &ignored, &returned, error, error_size);
    goto done;
memory:
    snprintf(error, error_size, "out of memory reading Mod.feed argument");
done:
    free(archive);
    free(source);
    free(path);
    zsharp_program_free(&submission);
    return ok;
}

static int execute_function(ZSharpProgram *program, ZSharpRoom *room,
                            ZSharpFunction *function,
                            RuntimeObject *current_object,
                            RuntimeHeap *heap,
                            const char *project_root,
                            const ZSharpProviderBinding *providers,
                            size_t provider_count,
                            RuntimeModuleCache *module_cache, unsigned depth,
                            const RuntimeValue *arguments,
                            size_t argument_count,
                            const char *selected_outcome,
                            RuntimeValue *return_value,
                            int *did_return, char *error, size_t error_size) {
    RuntimeValue *stack = NULL;
    LocalValue *locals = NULL;
    size_t stack_capacity = function->instruction_count + 8;
    size_t local_capacity = function->parameter_count +
                            function->instruction_count + 1;
    size_t stack_count = 0;
    size_t local_count = 0;
    size_t instruction_index = 0;
    size_t error_instruction = 0;
    uint64_t scene_cursor = 0;
    int watching_scene = 0;
    char *callback_storage = NULL;
    size_t index;
    int ok = 1;
    RuntimeTry *region = NULL;
    size_t jump = 0;
    enum { TRY_BODY, TRY_HANDLER, TRY_CLEANUP };
    enum { TRY_CONTINUE, TRY_ERROR, TRY_RETURN, TRY_JUMP };
    int action = TRY_CONTINUE, cancelling = 0;
    unsigned cleanup_budget = 10000;
    unsigned exit_requests = module_cache->console ? module_cache->console->exit_requests : 0;
    InteropVMFrame interop_frame;
    InteropVMFrame *previous_interop_frame;

    /* Calls within an imported project keep its own relative files/imports. */
    for (index = 0; index < module_cache->module_count; index++)
        if (module_cache->modules[index].program == program) {
            project_root = module_cache->modules[index].project_root;
            break;
        }
    *did_return = 0;
    if (depth > ZSHARP_MAX_CALL_DEPTH) {
        snprintf(error, error_size,
                 "Function.call exceeded the maximum call depth (%d)",
                 ZSHARP_MAX_CALL_DEPTH);
        return 0;
    }
    if (argument_count != function->parameter_count) {
        snprintf(error, error_size,
                 "function '%s' expects %zu argument(s), but received %zu",
                 function->name, function->parameter_count, argument_count);
        return 0;
    }
    stack = (RuntimeValue *)calloc(stack_capacity, sizeof(*stack));
    locals = (LocalValue *)calloc(local_capacity, sizeof(*locals));
    if (stack == NULL || locals == NULL) {
        snprintf(error, error_size, "out of memory");
        free(stack);
        free(locals);
        return 0;
    }
    memset(&interop_frame, 0, sizeof(interop_frame));
    interop_frame.program = program; interop_frame.room = room;
    interop_frame.heap = heap; interop_frame.root = project_root;
    interop_frame.providers = providers; interop_frame.provider_count = provider_count;
    interop_frame.cache = module_cache; interop_frame.depth = depth;
    previous_interop_frame = interop_current_frame;
    interop_frame.callback_wrapper = previous_interop_frame ? previous_interop_frame->callback_wrapper : NULL;
    interop_current_frame = &interop_frame;
    for (index = 0; index < function->parameter_count; index++) {
        if (arguments[index].type != function->parameters[index].type ||
            (arguments[index].type == ZVALUE_OBJECT &&
             (arguments[index].object == NULL ||
              (function->parameters[index].object_type && strcmp(function->parameters[index].object_type, "object") &&
               (!arguments[index].object->room || strcmp(arguments[index].object->room->name,
                     function->parameters[index].object_type) != 0))))) {
            snprintf(error, error_size,
                     "argument %zu for '%s' has the wrong type", index + 1,
                     function->name);
            ok = 0;
            goto done;
        }
        locals[local_count].name = function->parameters[index].name;
        locals[local_count].value = arguments[index];
        local_count++;
    }

resume_execution:
    while (instruction_index < function->instruction_count) {
        ZSharpInstruction *instruction =
            &function->instructions[instruction_index];
        ZSharpInstruction callback_instruction;
        RuntimeValue left;
        RuntimeValue right;
        RuntimeValue value;
        memset(&value, 0, sizeof(value));

        if (cancelling && !cleanup_budget--) {
            while (region) clear_try(&region, locals, &local_count);
            snprintf(error, error_size, "cancelled task exceeded its cleanup budget");
            ok = 0;
            goto done;
        }
#ifdef ZSHARP_NATIVE_WEB
        if (!cancelling && module_cache->web_request &&
            zsharp_web_request_expired(module_cache->web_request)) {
            cancelling = 1;
            snprintf(error, error_size, "HTTP request deadline exceeded");
            ok = 0;
            goto done;
        }
#endif
        if (!cancelling && execution_cancelled(module_cache->window_runtime, module_cache->placement)) {
            cancelling = 1;
            snprintf(error, error_size, "window task stopped");
            ok = 0;
            goto done;
        }
        if (!module_cache->pumping_services &&
            (((module_cache->service_count || module_cache->speech) && instruction_index % 64 == 0) ||
             (module_cache->network_count && network_tick()-module_cache->network_poll>=10))) {
            int active;
            if (!pump_native_services(heap, module_cache, providers, provider_count,
                                       &active, error, error_size)) { ok = 0; goto done; }
        }

        switch (instruction->op) {
            case ZOP_TRY: {
                size_t end = (size_t)instruction->number_operand;
                size_t handler = instruction->index_operand, cleanup = instruction->argument_count;
                RuntimeTry *next;
                if (end <= instruction_index || end >= function->instruction_count ||
                    function->instructions[end].op != ZOP_TRY_END ||
                    (!handler && !cleanup) ||
                    (handler && (handler <= instruction_index || handler >= end ||
                                 function->instructions[handler].op != ZOP_TRY_CATCH)) ||
                    (cleanup && (cleanup <= (handler ? handler : instruction_index) || cleanup >= end ||
                                 function->instructions[cleanup].op != ZOP_TRY_FINALLY))) {
                    snprintf(error, error_size, "invalid exception region");
                    ok = 0;
                    goto done;
                }
                next = calloc(1, sizeof(*next));
                if (!next) {
                    snprintf(error, error_size, "out of memory");
                    ok = 0;
                    goto done;
                }
                next->previous = region;
                next->begin = instruction_index;
                next->stack_height = stack_count;
                next->catch_at = handler;
                next->finally_at = cleanup;
                next->end = end;
                next->catch_local = SIZE_MAX;
                region = next;
                break;
            }
            case ZOP_TRY_CATCH:
                if (!region || instruction_index != region->catch_at) goto bad_exception_region;
                if (region->phase == TRY_HANDLER && region->error) {
                    LocalValue *local;
                    char *message = heap_add_text(heap, region->error);
                    region->error = NULL;
                    if (!message || local_count >= local_capacity) {
                        snprintf(error, error_size, "could not bind caught exception");
                        ok = 0;
                        goto done;
                    }
                    region->catch_local = local_count;
                    local = &locals[local_count++];
                    memset(local, 0, sizeof(*local));
                    local->name = instruction->operand;
                    local->value.type = ZVALUE_TEXT;
                    local->value.text = message;
                } else {
                    instruction_index = region->finally_at ? region->finally_at : region->end;
                    continue;
                }
                break;
            case ZOP_TRY_FINALLY:
                if (!region || instruction_index != region->finally_at) goto bad_exception_region;
                region->phase = TRY_CLEANUP;
                break;
            case ZOP_TRY_END:
                if (!region || instruction_index != region->end) goto bad_exception_region;
                action = region->action;
                if (action == TRY_ERROR) {
                    snprintf(error, error_size, "%s", region->error ? region->error : "runtime error");
                    error_instruction = region->error_instruction;
                    ok = 0;
                }
                jump = region->jump;
                clear_try(&region, locals, &local_count);
                if (action != TRY_CONTINUE) goto unwind_try;
                break;
            case ZOP_THROW:
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                snprintf(error, error_size, "%s", value.type == ZVALUE_TEXT && value.text[0]
                    ? value.text : "throw requires a nonempty text message");
                ok = 0;
                goto done;
            case ZOP_PUSH_NUMBER:
                value.type = ZVALUE_NUMBER;
                value.number_text = instruction->operand;
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_PUSH_STATUS:
                value.type = ZVALUE_STATUS;
                value.number = instruction->number_operand != 0;
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_PUSH_TEXT:
            case ZOP_PUSH_FUNCTION:
                value.type = instruction->op == ZOP_PUSH_FUNCTION ? ZVALUE_FUNCTION : ZVALUE_TEXT;
                value.text = instruction->operand;
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_PUSH_NULL:
                value.type = ZVALUE_NULL;
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_UI_SET:
            case ZOP_UI_SET_DYNAMIC:
            case ZOP_UI_SET_VALUE: {
                const char *property_path = instruction->operand;
                const char *property_value = instruction->call_function;
                ZSharpWindowValueType property_type =
                    (ZSharpWindowValueType)instruction->number_operand;
                if (instruction->op == ZOP_UI_SET_DYNAMIC) {
                    if (!pop(stack, &stack_count, &value, error,
                             error_size)) {
                        ok = 0;
                        goto done;
                    }
                    if (value.type != ZVALUE_TEXT || value.text == NULL ||
                        value.text[0] == '\0') {
                        snprintf(error, error_size,
                                 "a window property path alias must contain "
                                 "text such as "
                                 "'Startup.Design.background'");
                        ok = 0;
                        goto done;
                    }
                    property_path = value.text;
                }
                if (instruction->op == ZOP_UI_SET_VALUE) {
                    if (!pop(stack, &stack_count, &value, error,
                             error_size)) {
                        ok = 0;
                        goto done;
                    }
                    if (value.type == ZVALUE_NUMBER) {
                        property_type = ZWINDOW_VALUE_MEASUREMENT;
                        property_value = value.number_text;
                    } else if (value.type == ZVALUE_STATUS) {
                        property_type = ZWINDOW_VALUE_STATUS;
                        property_value = value.number ? "alive" : "dead";
                    } else if (value.type == ZVALUE_TEXT) {
                        property_type = ZWINDOW_VALUE_TEXT;
                        property_value = value.text;
                    } else {
                        snprintf(error, error_size,
                                 "window properties require text, number, or status values");
                        ok = 0;
                        goto done;
                    }
                }
                if (!set_runtime_property(module_cache, room, property_path, property_type,
                        property_value,
                        (ZSharpUIUnit)instruction->index_operand,
                        error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_DELAY:
#ifdef ZSHARP_NATIVE_WEB
                if (module_cache->web_request) {
                    char *end = NULL;
                    double remaining = instruction->operand ? strtod(instruction->operand, &end) : -1;
                    if (!end || end == instruction->operand || *end || remaining < 0 ||
                        !isfinite(remaining) || remaining > 604800000.0) {
                        snprintf(error, error_size, "invalid wait duration");
                        ok = 0;
                        goto done;
                    }
                    while (!zsharp_web_request_expired(module_cache->web_request) && remaining > 10) {
                        if (!runtime_wait("10", error, error_size)) { ok = 0; goto done; }
                        remaining -= 10;
                    }
                    if (zsharp_web_request_expired(module_cache->web_request)) {
                        cancelling = 1;
                        snprintf(error, error_size, "HTTP request deadline exceeded");
                        ok = 0;
                        goto done;
                    }
                    if (remaining > 0) {
                        char tail[32];
                        snprintf(tail, sizeof(tail), "%.6f", remaining);
                        if (!runtime_wait(tail, error, error_size)) { ok = 0; goto done; }
                    }
                    break;
                }
#endif
                if (!wait_for_placement(module_cache, heap,
                        instruction->operand, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_SCENE_WATCH: {
                const ZSharpWindowRuntime *runtime = module_cache->window_runtime;
                if (runtime == NULL || runtime->scene_generation == NULL ||
                    runtime->wait_scene_change == NULL ||
                    !runtime->scene_generation(runtime->state, &scene_cursor)) {
                    snprintf(error, error_size, "OnSceneChange is available only in games");
                    ok = 0;
                    goto done;
                }
                watching_scene = 1;
                break;
            }
            case ZOP_SCENE_WAIT: {
                const ZSharpWindowRuntime *runtime = module_cache->window_runtime;
                int released;
                if (!watching_scene) {
                    snprintf(error, error_size, "invalid OnSceneChange bytecode");
                    ok = 0;
                    goto done;
                }
                if (!cooperative_window_suspend(module_cache, &released, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                ok = runtime->wait_scene_change(runtime->state, scene_cursor, module_cache->placement,
                                               error, error_size);
                if (!cooperative_window_resume(module_cache, heap, released, error, error_size))
                    ok = 0;
                if (!ok) goto done;
                scene_cursor++;
                break;
            }
            case ZOP_LOAD_ATTR: {
                const ZSharpActivePlacement *placement = module_cache->placement;
                const ZSharpPlacementScript *script;
                size_t field;
                if (placement == NULL) {
                    snprintf(error, error_size, "Attr[%s] requires an attached scene placement",
                             instruction->operand);
                    ok = 0;
                    goto done;
                }
                script = placement->script;
                for (field = 0; field < script->attr_count; field++)
                    if (!strcmp(script->attrs[field].name, instruction->operand)) break;
                if (field == script->attr_count) {
                    snprintf(error, error_size, "placement script '%s' is missing attribute '%s'",
                             program->source_name, instruction->operand);
                    ok = 0;
                    goto done;
                }
                const ZSharpPlacementAttr *attr = &script->attrs[field];
                if (attr->type == ZGAME_ATTR_TEXT) {
                    value.type = ZVALUE_TEXT;
                    value.text = attr->value;
                } else {
                    value.type = ZVALUE_STATUS;
                    value.number = attr->type == ZGAME_ATTR_ALIVE;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_LOAD_NAME:
                if (!lookup_name(room, current_object, locals, local_count,
                                 instruction->operand, &value)) {
                    snprintf(error, error_size,
                             "room '%s' has no value named '%s'",
                             room->name, instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_LOAD_PATH:
                if (!resolve_value_path(
                        program, room, current_object, locals, local_count,
                        heap, project_root, providers, provider_count,
                        module_cache, depth, instruction, &value, error,
                        error_size) ||
                    !push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_STORE_PATH:
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0; goto done;
                }
                {
                    int handled = interop_local_set(room, current_object, locals, local_count,
                        instruction->operand, &value, error, error_size);
                    if (handled < 0) { ok = 0; goto done; }
                    if (handled) break;
                }
                if (!store_value_path(
                        program, room, heap, project_root, providers,
                        provider_count, module_cache, depth, instruction,
                        &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_STORE_GLOBAL: {
                size_t local_index;
                RuntimeField *field =
                    find_field(current_object, instruction->operand);
                ZSharpVariable *variable =
                    find_variable(room, instruction->operand);
                for (local_index = local_count; local_index > 0;
                     local_index--) {
                    if (strcmp(locals[local_index - 1].name,
                               instruction->operand) == 0) break;
                }
                if (field == NULL && variable == NULL && local_index == 0) {
                    snprintf(error, error_size,
                             "room '%s' has no number named '%s'",
                             room->name, instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if ((local_index > 0 &&
                     locals[local_index - 1].value.type != ZVALUE_NUMBER) ||
                    (local_index == 0 && field != NULL &&
                     field->type != ZVALUE_NUMBER) ||
                    (local_index == 0 && field == NULL &&
                     variable->type != ZVALUE_NUMBER)) {
                    snprintf(error, error_size,
                             "number.set requires a number variable");
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_NUMBER) {
                    fprintf(stderr,
                            "runtime warning: number assignment to '%s' "
                            "received a non-number; the assignment was "
                            "skipped\n",
                            instruction->operand);
                    break;
                }
                if (local_index > 0) {
                    locals[local_index - 1].value = value;
                } else if (field != NULL) {
                    if (!runtime_field_assign(field, &value, error,
                                              error_size)) {
                        ok = 0;
                        goto done;
                    }
                } else {
                    if (!assign_variable_value(variable, &value, error,
                                               error_size)) {
                        ok = 0;
                        goto done;
                    }
                }
                break;
            }
            case ZOP_STORE_FIELD: {
                size_t local_index;
                RuntimeField *field =
                    find_field(current_object, instruction->operand);
                ZSharpVariable *variable =
                    find_variable(room, instruction->operand);
                for (local_index = local_count; local_index > 0;
                     local_index--) {
                    if (strcmp(locals[local_index - 1].name,
                               instruction->operand) == 0) break;
                }
                if (field == NULL && variable == NULL && local_index == 0) {
                    snprintf(error, error_size,
                             "room '%s' has no text named '%s'",
                             room->name, instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (local_index > 0 &&
                    locals[local_index - 1].value.type != ZVALUE_TEXT) {
                    snprintf(error, error_size,
                             "text.set requires a text variable");
                    ok = 0;
                    goto done;
                }
                if ((local_index > 0 ||
                     (field != NULL && field->type == ZVALUE_TEXT) ||
                     (field == NULL && variable->type == ZVALUE_TEXT)) &&
                    !coerce_number_to_text(heap, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (local_index > 0) {
                    if (value.type != ZVALUE_TEXT) {
                        snprintf(error, error_size,
                                 "text.set requires a text value");
                        ok = 0;
                        goto done;
                    }
                    locals[local_index - 1].value = value;
                } else if (field != NULL) {
                    if (!runtime_field_assign(field, &value, error,
                                              error_size)) {
                        ok = 0;
                        goto done;
                    }
                } else if (!assign_variable_value(variable, &value, error,
                                                  error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_SYSTEM: {
                RuntimeValue system_arguments[3];
                const ZSharpSystemOperation *operation =
                    zsharp_system_operation(instruction->operand);
                size_t count = instruction->argument_count, i;
                int released = 0, call_ok;
                if (count > 3 || operation == NULL) {
                    snprintf(error, error_size, "invalid desktop API instruction");
                    ok = 0; goto done;
                }
                for (i = count; i > 0; i--)
                    if (!pop(stack, &stack_count, &system_arguments[i - 1], error, error_size)) {
                        ok = 0; goto done;
                    }
                /* Like wait, blocking capture/model/text-entry operations publish
                 * room scalars and let sibling tasks run (including live-level
                 * UI updates). Arguments/locals remain in this task's private
                 * program/heap until state is restored after the call. */
                if (system_operation_blocks(operation) &&
                    !cooperative_window_suspend(module_cache, &released,
                                                   error, error_size)) {
                    ok = 0; goto done;
                }
                call_ok = system_instruction(program, room, instruction, system_arguments, heap, project_root,
                                                module_cache, &value, error, error_size);
                /* Always reacquire, even after cancellation/backend failure,
                 * before unwinding or saving this task's final shared state. */
                if (!cooperative_window_resume(module_cache, heap, released,
                                                  error, error_size)) call_ok = 0;
                if (!call_ok ||
                    (operation->result &&
                     !push(stack, stack_capacity, &stack_count, value, error, error_size))) {
                    ok = 0; goto done;
                }
                break;
            }
            case ZOP_STORE_LOCAL_TEXT: {
                size_t local_index;
                if (!pop(stack, &stack_count, &value, error, error_size) ||
                    !coerce_number_to_text(heap, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_TEXT) {
                    fprintf(stderr,
                            "runtime warning: local text '%s' received a "
                            "non-text value; the assignment was skipped\n",
                            instruction->operand);
                    memset(&value, 0, sizeof(value));
                    value.type = ZVALUE_TEXT;
                    value.text = "";
                }
                for (local_index = 0; local_index < local_count;
                     local_index++) {
                    if (strcmp(locals[local_index].name,
                               instruction->operand) == 0) {
                        locals[local_index].value = value;
                        break;
                    }
                }
                if (local_index == local_count) {
                    if (local_count >= local_capacity) {
                        snprintf(error, error_size, "too many local values");
                        ok = 0;
                        goto done;
                    }
                    locals[local_count].name = instruction->operand;
                    locals[local_count].value = value;
                    local_count++;
                }
                break;
            }
            case ZOP_STORE_LOCAL: {
                size_t local_index;
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_NUMBER) {
                    fprintf(stderr,
                            "runtime warning: local number '%s' received a "
                            "non-number; the assignment was skipped\n",
                            instruction->operand);
                    memset(&value, 0, sizeof(value));
                    value.type = ZVALUE_NUMBER;
                    value.number_text = "0";
                }
                for (local_index = 0; local_index < local_count; local_index++) {
                    if (strcmp(locals[local_index].name,
                               instruction->operand) == 0) {
                        locals[local_index].value = value;
                        break;
                    }
                }
                if (local_index == local_count) {
                    if (local_count >= local_capacity) {
                        snprintf(error, error_size, "too many local values");
                        ok = 0;
                        goto done;
                    }
                    locals[local_count].name = instruction->operand;
                    locals[local_count].value = value;
                    local_count++;
                }
                break;
            }
            case ZOP_STORE_LOCAL_FUNCTION:
            case ZOP_STORE_LOCAL_TEXT_ARRAY:
            case ZOP_STORE_LOCAL_STATUS:
            case ZOP_STORE_LOCAL_VALUE: {
                size_t local_index;
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (instruction->op == ZOP_STORE_LOCAL_TEXT_ARRAY && value.type != ZVALUE_TEXT_ARRAY) {
                    snprintf(error,error_size,"local text array '%s' requires a text array value",instruction->operand);
                    ok=0;goto done;
                }
                if (instruction->op == ZOP_STORE_LOCAL_STATUS && value.type != ZVALUE_STATUS) {
                    snprintf(error, error_size,
                             "local status '%s' requires alive, dead, or a status-valued expression",
                             instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (instruction->op == ZOP_STORE_LOCAL_FUNCTION && value.type != ZVALUE_FUNCTION) {
                    snprintf(error, error_size, "function reference '%s' requires a function value", instruction->operand);
                    ok = 0;
                    goto done;
                }
                for (local_index = 0; local_index < local_count;
                     local_index++) {
                    if (strcmp(locals[local_index].name,
                               instruction->operand) == 0) {
                        locals[local_index].value = value;
                        break;
                    }
                }
                if (local_index == local_count) {
                    if (local_count >= local_capacity) {
                        snprintf(error, error_size, "too many local values");
                        ok = 0;
                        goto done;
                    }
                    locals[local_count].name = instruction->operand;
                    locals[local_count].value = value;
                    local_count++;
                }
                break;
            }
            case ZOP_JSON_LOAD:
            case ZOP_JSON_PARSE:
                if (!pop(stack, &stack_count, &value, error, error_size) ||
                    value.type != ZVALUE_TEXT ||
                    !(instruction->op == ZOP_JSON_LOAD
                        ? load_json_value(room, instruction->operand, value.text,
                                          project_root, heap, &value, error,
                                          error_size)
                        : parse_json_text(room, instruction->operand, value.text,
                                          heap, &value, error, error_size)) ||
                    !push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    if (error[0] == '\0')
                        snprintf(error, error_size, "%s",
                                 instruction->op == ZOP_JSON_LOAD
                                     ? "JSON.load requires a text file path or JSON object text"
                                     : "JSON.parse requires text data");
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_JSON_STRINGIFY:
                if (!pop(stack, &stack_count, &value, error, error_size) ||
                    !stringify_json(room, heap, &value, error, error_size) ||
                    !push(stack, stack_capacity, &stack_count, value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_MULTIPLAYER: {
                const ZSharpMultiplayerMethod *method = zsharp_multiplayer_method(instruction->number_operand);
                RuntimeValue args[4];
                size_t count = instruction->argument_count;
                if (!method || count < method->minimum_arguments || count > method->maximum_arguments ||
                    instruction->index_operand > 1 || count > stack_count || count > sizeof(args) / sizeof(args[0])) {
                    snprintf(error, error_size, "invalid Multiplayer bytecode");
                    ok = 0;
                    goto done;
                }
                while (count != 0) {
                    if (!pop(stack, &stack_count, &args[--count], error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                }
                if (!multiplayer_instruction(module_cache, heap, instruction, args, &value, error, error_size) ||
                    (instruction->index_operand && !push(stack, stack_capacity, &stack_count, value, error, error_size))) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_BROWSER_AWAIT_JS:
                snprintf(error, error_size, "await JavaScript.call is browser-only and requires bZVM");
                ok = 0;
                goto done;
            case ZOP_NETWORK: {
                RuntimeValue *args;size_t i,n=instruction->argument_count;
                if(n>32 || stack_count<n){snprintf(error,error_size,"invalid network argument stack");ok=0;goto done;}
                args=calloc(n?n:1,sizeof(*args));
                if(!args){snprintf(error,error_size,"out of memory");ok=0;goto done;}
                for(i=n;i>0;i--)if(!pop(stack,&stack_count,&args[i-1],error,error_size)){free(args);ok=0;goto done;}
                ok=network_instruction(program,room,instruction,args,heap,project_root,module_cache,providers,provider_count,&value,error,error_size);
                free(args);if(!ok)goto done;
                if(instruction->number_operand && !push(stack,stack_capacity,&stack_count,value,error,error_size)){ok=0;goto done;}
                break;
            }
            case ZOP_WEB: {
#ifdef ZSHARP_NATIVE_WEB
                RuntimeValue args[32];
                size_t n = instruction->argument_count;
                const char *import = zsharp_web_import(instruction->operand);
                int allowed = 0;
                for (size_t i = 0; import && i < room->import_count; ++i)
                    if (!strcmp(room->imports[i].path, import)) allowed = 1;
                for (size_t i = 0; i < program->room_count; ++i)
                    for (size_t j = 0; j < program->rooms[i].import_count; ++j)
                        if (!strcmp(program->rooms[i].imports[j].path, "ZSharp.Browser") ||
                            !strcmp(program->rooms[i].imports[j].path, "ZSharp.JavaScript")) allowed = 0;
                if (!allowed || n > sizeof(args) / sizeof(*args) || stack_count < n) {
                    snprintf(error, error_size, "native API requires its import and a backend script");
                    ok = 0;
                    goto done;
                }
                for (size_t i = n; i > 0; --i)
                    if (!pop(stack, &stack_count, &args[i - 1], error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                ok = runtime_web_call(module_cache, project_root, providers, provider_count,
                                      instruction, args, heap, &value, error, error_size);
                if (!ok) goto done;
                if (instruction->number_operand && !push(stack, stack_capacity, &stack_count, value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
#else
                snprintf(error, error_size, "this build does not include native Gen 2 web APIs");
                ok = 0;
                goto done;
#endif
            }
            case ZOP_TIME: {
                RuntimeValue args[3]; const char *texts[3];
                size_t n=instruction->argument_count, i; char result[512]; int is_text;
                if(n>3 || stack_count<n) { snprintf(error,error_size,"invalid Time bytecode");ok=0;goto done; }
                for(i=n;i>0;i--) {
                    if(!pop(stack,&stack_count,&args[i-1],error,error_size)) {ok=0;goto done;}
                    if(args[i-1].type!=ZVALUE_TEXT && args[i-1].type!=ZVALUE_NUMBER) {
                        snprintf(error,error_size,"Time arguments must be text or numbers");ok=0;goto done;
                    }
                    texts[i-1]=args[i-1].type==ZVALUE_TEXT?args[i-1].text:args[i-1].number_text;
                }
                if(!zsharp_time_evaluate(instruction->number_operand,texts,n,NULL,result,sizeof(result),&is_text,error,error_size)) {ok=0;goto done;}
                memset(&value,0,sizeof(value));
                value.type=is_text?ZVALUE_TEXT:ZVALUE_NUMBER;
                {
                    char *owned=heap_add_text(heap,zsharp_copy_text(result,strlen(result)));
                    if(!owned) {snprintf(error,error_size,"out of memory");ok=0;goto done;}
                    if(is_text)value.text=owned;else value.number_text=owned;
                }
                if(!push(stack,stack_capacity,&stack_count,value,error,error_size)){ok=0;goto done;}
                break;
            }
            case ZOP_REGEX: {
                RuntimeValue regex_arguments[4];size_t i;
                if(instruction->number_operand<1 || instruction->number_operand>3 ||
                   instruction->argument_count<(instruction->number_operand==3?3u:2u) ||
                   instruction->argument_count>(instruction->number_operand==3?4u:3u)) {
                    snprintf(error,error_size,"invalid Regex bytecode");ok=0;goto done;
                }
                for(i=instruction->argument_count;i>0;i--)
                    if(!pop(stack,&stack_count,&regex_arguments[i-1],error,error_size)){ok=0;goto done;}
                if(!execute_regex(instruction,regex_arguments,heap,&value,error,error_size) ||
                   !push(stack,stack_capacity,&stack_count,value,error,error_size)){ok=0;goto done;}
                break;
            }
            case ZOP_FILE_SEARCH_EXTENSION: {
                ZSharpSourceList files={0};
                ZSharpVariable *array=NULL;
                size_t i,root_length=strlen(project_root);
                while(root_length && (project_root[root_length-1]=='/' || project_root[root_length-1]=='\\'))root_length--;
                if(!pop(stack,&stack_count,&value,error,error_size)) {ok=0;goto done;}
                if(value.type!=ZVALUE_TEXT) {
                    snprintf(error,error_size,"File.searchExtension requires a text extension");ok=0;goto done;
                }
                if(!zsharp_project_search_files(project_root,value.text,&files,error,error_size)) {ok=0;goto done;}
                array=calloc(1,sizeof(*array));
                if(!array){zsharp_project_source_list_free(&files);snprintf(error,error_size,"out of memory");ok=0;goto done;}
                array->type=ZVALUE_TEXT_ARRAY;
                array->name="File.searchExtension";
                array->text_items=files.items;array->text_item_count=files.count;
                for(i=0;i<files.count;i++) {
                    char *path=array->text_items[i],*cursor;
                    memmove(path,path+root_length+1,strlen(path+root_length+1)+1);
                    for(cursor=path;*cursor;cursor++)if(*cursor=='\\')*cursor='/';
                }
                if(array->text_item_count>1)
                    qsort(array->text_items,array->text_item_count,sizeof(*array->text_items),compare_search_paths);
                if(!heap_add_array(heap,array)) {snprintf(error,error_size,"out of memory");ok=0;goto done;}
                memset(&value,0,sizeof(value));value.type=ZVALUE_TEXT_ARRAY;value.array=array;
                if(!push(stack,stack_capacity,&stack_count,value,error,error_size)){ok=0;goto done;}
                break;
            }
            case ZOP_MOD_FEED:
            case ZOP_MOD_FEED_GROUPED:
                snprintf(error, error_size, "Mod.feed is only used by a game through Mod.run");
                ok = 0;
                goto done;
            case ZOP_MOD_RUN: {
                size_t i = 0;
                RuntimeValue module, addon;
                while (i < room->import_count && strcmp(room->imports[i].path, "ZSharp.Mod")) ++i;
                if (room->is_mod || i == room->import_count ||
                    !pop(stack, &stack_count, &module, error, error_size) ||
                    !pop(stack, &stack_count, &addon, error, error_size) ||
                    addon.type != ZVALUE_TEXT || module.type != ZVALUE_TEXT) {
                    if (!error[0]) snprintf(error, error_size, "Mod.run requires ZSharp.Mod and two text arguments");
                    ok = 0;
                    goto done;
                }
                if (!run_mod_feed(program->project_id, project_root, addon.text, module.text, heap,
                                  providers, provider_count, module_cache, depth, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_DLC_INSTALLED:
            case ZOP_DLC_READ_TEXT: {
                size_t i = 0;
                const char *relative = NULL;
                char *contents = NULL;
                while (i < room->import_count && strcmp(room->imports[i].path, "ZSharp.DLC")) ++i;
                if (i == room->import_count ||
                    (instruction->op == ZOP_DLC_READ_TEXT &&
                     (!pop(stack, &stack_count, &value, error, error_size) ||
                      value.type != ZVALUE_TEXT || !(relative = value.text))) ||
                    !pop(stack, &stack_count, &value, error, error_size) || value.type != ZVALUE_TEXT) {
                    if (!error[0]) snprintf(error, error_size, "DLC operations require the DLC import and text arguments");
                    ok = 0;
                    goto done;
                }
                if (instruction->op == ZOP_DLC_INSTALLED) {
                    value.number = zsharp_addon_installed(program->project_id, value.text);
                    value.type = ZVALUE_STATUS;
                } else {
                    if (!zsharp_addon_read_dlc_text(program->project_id, value.text, relative, &contents,
                                                  error, error_size) ||
                        !(value.text = heap_add_text(heap, contents))) {
                        if (!error[0]) snprintf(error, error_size, "could not load DLC text");
                        ok = 0;
                        goto done;
                    }
                }
                if (!push(stack, stack_capacity, &stack_count, value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_FILE_READ:
                if (!pop(stack, &stack_count, &value, error, error_size) ||
                    value.type != ZVALUE_TEXT ||
                    !read_project_text(project_root, value.text, heap, &value,
                                       error, error_size) ||
                    !push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    if (error[0] == '\0')
                        snprintf(error, error_size,
                                 "File.read requires a text path");
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_FILE_EXISTS: {
                int exists = 0;
                if (!pop(stack, &stack_count, &value, error, error_size) ||
                    value.type != ZVALUE_TEXT ||
                    !project_file_exists(project_root, value.text, &exists,
                                         error, error_size)) {
                    if (error[0] == '\0')
                        snprintf(error, error_size,
                                 "File.exists requires a text path");
                    ok = 0;
                    goto done;
                }
                value.type = ZVALUE_STATUS;
                value.number = exists;
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_FILE_WRITE:
            case ZOP_FILE_APPEND:
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size) ||
                    left.type != ZVALUE_TEXT || right.type != ZVALUE_TEXT ||
                    !write_project_text(project_root, left.text, right.text,
                                        instruction->op == ZOP_FILE_APPEND,
                                        error, error_size)) {
                    if (error[0] == '\0')
                        snprintf(error, error_size,
                                 "File write operations require a text path and text contents");
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_STORE_NAME: {
                RuntimeField *field;
                ZSharpVariable *variable;
                size_t local_index;
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                for (local_index = local_count; local_index > 0; local_index--) {
                    if (strcmp(locals[local_index - 1].name,
                               instruction->operand) == 0) {
                        if (locals[local_index - 1].value.type != value.type) {
                            fprintf(stderr,
                                    "runtime warning: assignment to '%s' has "
                                    "the wrong type; the assignment was "
                                    "skipped\n",
                                    instruction->operand);
                            break;
                        }
                        locals[local_index - 1].value = value;
                        break;
                    }
                }
                if (local_index > 0) break;
                field = find_field(current_object, instruction->operand);
                if (field != NULL) {
                    if (field->type != value.type) {
                        snprintf(error, error_size,
                                 "assignment to '%s' has the wrong type",
                                 instruction->operand);
                        ok = 0;
                        goto done;
                    }
                    if (!runtime_field_assign(field, &value, error,
                                              error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                variable = find_variable(room, instruction->operand);
                if (variable == NULL || variable->type != value.type) {
                    snprintf(error, error_size,
                             "room '%s' has no compatible value named '%s'",
                             room->name, instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (!assign_variable_value(variable, &value, error,
                                           error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_SET_MEMBER: {
                RuntimeField *field;
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (left.type != ZVALUE_OBJECT || left.object == NULL) {
                    snprintf(error, error_size,
                             "object field assignment requires an object");
                    ok = 0;
                    goto done;
                }
                if (left.object->foreign_language) {
                    if (!interop_member_set(left.object, instruction->operand, &right, error, error_size)) {
                        ok = 0; goto done;
                    }
                    break;
                }
                field = find_field(left.object, instruction->operand);
                if (field == NULL || field->type != right.type) {
                    snprintf(error, error_size,
                             "room '%s' has no compatible field named '%s'",
                             left.object->room ? left.object->room->name : "JSON", instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (!runtime_field_assign(field, &right, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_SET_MEMBER_PATH: {
                char *storage = NULL;
                char *parts[ZSHARP_JSON_PATH_MAX_PARTS] = {0};
                size_t part_count = 0;
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !split_value_path(instruction->operand,
                                      instruction->index_operand, &storage,
                                      parts, ZSHARP_JSON_PATH_MAX_PARTS,
                                      &part_count, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (part_count == 1 && lookup_name(room, current_object, locals, local_count,
                        parts[0], &left) && left.type == ZVALUE_OBJECT && left.object) {
                    ok = interop_member_set(left.object, instruction->call_function, &right, error, error_size);
                    free(storage);
                    if (!ok) goto done;
                    break;
                }
                {
                    size_t first_member = 1;
                    int json;
                    if (lookup_name(room, current_object, locals, local_count,
                                    parts[0], &left) && left.type == ZVALUE_OBJECT &&
                        left.object != NULL && left.object->room == NULL &&
                        left.object->foreign_language == NULL) {
                        json = 1;
                    } else {
                        json = resolve_qualified_json_root(
                            program, room, heap, project_root, providers, provider_count,
                            module_cache, depth, parts, part_count, &first_member,
                            &left, error, error_size);
                    }
                    if (json != 0) {
                        ok = json > 0 && read_object_path(
                            &left, parts + first_member, part_count - first_member,
                            error, error_size);
                        if (ok && (left.type != ZVALUE_OBJECT || left.object == NULL)) {
                            snprintf(error, error_size,
                                     "JSON field assignment requires an object");
                            ok = 0;
                        }
                        if (ok) ok = interop_member_set(left.object, instruction->call_function,
                                                        &right, error, error_size);
                        free(storage);
                        if (!ok) goto done;
                        break;
                    }
                }
                if (part_count == 4) {
                    const ZSharpProviderBinding *binding =
                        find_provider(providers, provider_count, parts[0]);
                    ZSharpProviderValue provider_value;
                    char provider_error[512] = {0};
                    if (binding == NULL) {
                        snprintf(error, error_size,
                                 "external project '%s' has no registered "
                                 "Z# provider",
                                 parts[0]);
                        ok = 0;
                    } else if (binding->provider->set_member == NULL) {
                        snprintf(error, error_size,
                                 "provider for project '%s' does not allow "
                                 "object field writes",
                                 parts[0]);
                        ok = 0;
                    } else if (!runtime_to_provider_value(
                                   &right, &provider_value, error,
                                   error_size) ||
                               !binding->provider->set_member(
                                   binding->provider->user_data, parts[1],
                                   parts[2], parts[3],
                                   instruction->call_function,
                                   &provider_value, provider_error,
                                   sizeof(provider_error))) {
                        if (error[0] == '\0') {
                            snprintf(error, error_size, "provider '%s': %s",
                                     parts[0],
                                     provider_error[0] == '\0'
                                         ? "object field write failed"
                                         : provider_error);
                        }
                        ok = 0;
                    }
                } else {
                    ResolvedObjectPath resolved;
                    RuntimeField *field;
                    memset(&resolved, 0, sizeof(resolved));
                    if (!resolve_object_path(
                            program, room, heap, project_root, providers,
                            provider_count, module_cache, depth,
                            instruction->operand, instruction->index_operand,
                            &resolved, error, error_size)) {
                        ok = 0;
                    } else {
                        field = find_field(resolved.object,
                                           instruction->call_function);
                        if (field == NULL || field->type != right.type) {
                            snprintf(error, error_size,
                                     "room '%s' has no compatible field "
                                     "named '%s'",
                                     resolved.object->room->name,
                                     instruction->call_function);
                            ok = 0;
                        } else {
                            if (!runtime_field_assign(field, &right, error,
                                                      error_size)) {
                                ok = 0;
                            }
                        }
                    }
                }
                free(storage);
                if (!ok) goto done;
                break;
            }
            case ZOP_ADD:
            {
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (left.type == ZVALUE_NUMBER &&
                    right.type == ZVALUE_NUMBER) {
                    char *sum = zsharp_decimal_add(
                        left.number_text, right.number_text, error,
                        error_size);
                    if (sum == NULL) {
                        ok = 0;
                        goto done;
                    }
                    value.type = ZVALUE_NUMBER;
                    value.number_text = heap_add_text(heap, sum);
                    if (value.number_text == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                } else if (left.type == ZVALUE_TEXT ||
                           right.type == ZVALUE_TEXT) {
                    size_t left_length;
                    size_t right_length;
                    char *combined;
                    const char *left_text = concat_text(&left);
                    const char *right_text = concat_text(&right);
                    if (left_text == NULL || right_text == NULL) {
                        snprintf(error, error_size,
                                 "that value cannot be converted to text");
                        ok = 0;
                        goto done;
                    }
                    left_length = strlen(left_text);
                    right_length = strlen(right_text);
                    if (left_length > SIZE_MAX - right_length - 1) {
                        snprintf(error, error_size,
                                 "combined text value is too large");
                        ok = 0;
                        goto done;
                    }
                    combined = (char *)malloc(left_length + right_length + 1);
                    if (combined == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                    memcpy(combined, left_text, left_length);
                    memcpy(combined + left_length, right_text,
                           right_length + 1);
                    value.type = ZVALUE_TEXT;
                    value.text = heap_add_text(heap, combined);
                    if (value.text == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                } else {
                    snprintf(error, error_size,
                             "'+' requires numbers, or text combined with a printable value");
                    ok = 0;
                    goto done;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_RANDOM: {
                double minimum;
                double maximum;
                double generated;
                char buffer[64];
                if (!pop(stack, &stack_count, &right, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (instruction->argument_count == 2) {
                    if (!pop(stack, &stack_count, &left, error, error_size) ||
                        left.type != ZVALUE_NUMBER ||
                        right.type != ZVALUE_NUMBER) {
                        snprintf(error, error_size,
                                 "random bounds must be numbers");
                        ok = 0;
                        goto done;
                    }
                    minimum = strtod(left.number_text, NULL);
                    maximum = strtod(right.number_text, NULL);
                    if (maximum < minimum) {
                        snprintf(error, error_size,
                                 "random maximum must be at least the minimum");
                        ok = 0;
                        goto done;
                    }
                    if (instruction->number_operand == 1) {
                        double low = ceil(minimum);
                        double high = floor(maximum);
                        uint64_t choices;
                        if (high < low || high - low > 9007199254740991.0) {
                            snprintf(error, error_size,
                                     "random.number requires a usable integer range");
                            ok = 0;
                            goto done;
                        }
                        choices = (uint64_t)(high - low) + 1u;
                        generated = low + (double)(random_bits() % choices);
                        snprintf(buffer, sizeof(buffer), "%.0f", generated);
                    } else {
                        generated = minimum + (maximum - minimum) * random_unit();
                        snprintf(buffer, sizeof(buffer), "%.17g", generated);
                    }
                    value.type = ZVALUE_NUMBER;
                    value.number_text = heap_add_text(
                        heap, zsharp_copy_text(buffer, strlen(buffer)));
                    if (value.number_text == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                } else {
                    if (right.type != ZVALUE_NUMBER) {
                        snprintf(error, error_size,
                                 "random.chance requires a percentage number");
                        ok = 0;
                        goto done;
                    }
                    minimum = strtod(right.number_text, NULL);
                    if (minimum < 0.0 || minimum > 100.0) {
                        snprintf(error, error_size,
                                 "random.chance must be between 0 and 100");
                        ok = 0;
                        goto done;
                    }
                    value.type = ZVALUE_STATUS;
                    value.number = random_unit() * 100.0 < minimum;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_MATH: {
                double first;
                double second = 0.0;
                double result = 0.0;
                char buffer[768];
                int precision = 17;
                char *fraction_end;
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    right.type != ZVALUE_NUMBER) {
                    snprintf(error, error_size,
                             "Math functions require number arguments");
                    ok = 0;
                    goto done;
                }
                first = strtod(right.number_text, NULL);
                if (instruction->argument_count == 2) {
                    second = first;
                    if (!pop(stack, &stack_count, &left, error, error_size) ||
                        left.type != ZVALUE_NUMBER) {
                        snprintf(error, error_size,
                                 "Math functions require number arguments");
                        ok = 0;
                        goto done;
                    }
                    first = strtod(left.number_text, NULL);
                }
                switch (instruction->number_operand) {
                    case 1: result = sin(first); break;
                    case 2: result = cos(first); break;
                    case 3: result = tan(first); break;
                    case 4:
                        if (first < 0.0) {
                            snprintf(error, error_size,
                                     "Math.sqrt requires a number greater than or equal to zero");
                            ok = 0;
                            goto done;
                        }
                        result = sqrt(first);
                        break;
                    case 5: result = fabs(first); break;
                    case 6: result = fmin(first, second); break;
                    case 7: result = fmax(first, second); break;
                    case 8: result = first * 3.14159265358979323846 / 180.0; break;
                    case 9: result = first * 180.0 / 3.14159265358979323846; break;
                    case 10:
                        if (first < 0.0 && second != trunc(second)) {
                            snprintf(error, error_size, "Math.pow: negative bases require an integer exponent");
                            ok = 0; goto done;
                        }
                        if (first == 0.0 && second < 0.0) {
                            snprintf(error, error_size, "Math.pow: zero cannot have a negative exponent");
                            ok = 0; goto done;
                        }
                        result = pow(first, second);
                        break;
                    case ZMATH_ASIN:
                    case ZMATH_ACOS: {
                        int is_asin = instruction->number_operand == ZMATH_ASIN;
                        if (first < -1.0 || first > 1.0) {
                            snprintf(error, error_size, "Math.%s requires a number between -1 and 1",
                                     is_asin ? "asin" : "acos");
                            ok = 0;
                            goto done;
                        }
                        result = is_asin ? asin(first) : acos(first);
                        break;
                    }
                    case ZMATH_ATAN: result = atan(first); break;
                    case ZMATH_ATAN2:
                        result = first == 0.0 && second == 0.0 ? 0.0 : atan2(first, second);
                        break;
                    default:
                        snprintf(error, error_size, "unknown Math function");
                        ok = 0;
                        goto done;
                }
                if (!isfinite(result)) {
                    snprintf(error, error_size,
                             instruction->number_operand == 10
                             ? "Math.pow result exceeds the supported finite number range"
                             : "Math function produced a non-finite result");
                    ok = 0;
                    goto done;
                }
                /* Native Math results must remain valid Z# number text.  The
                   language deliberately rejects exponent notation, while %g
                   naturally emits it for trig residuals such as cos(pi / 2).
                   Collapse insignificant floating-point residue and always
                   serialize the remaining value in ordinary decimal form. */
                if (instruction->number_operand != 10 && fabs(result) < 1e-12) result = 0.0;
                if (instruction->number_operand == 10 && result != 0.0 && fabs(result) < 1.0)
                    precision = (int)ceil(-log10(fabs(result))) + 17;
                snprintf(buffer, sizeof(buffer), "%.*f", precision, result);
                fraction_end = buffer + strlen(buffer);
                while (fraction_end > buffer && fraction_end[-1] == '0')
                    *--fraction_end = '\0';
                if (fraction_end > buffer && fraction_end[-1] == '.')
                    *--fraction_end = '\0';
                if (strcmp(buffer, "-0") == 0) {
                    buffer[0] = '0';
                    buffer[1] = '\0';
                }
                value.type = ZVALUE_NUMBER;
                value.number_text = heap_add_text(
                    heap, zsharp_copy_text(buffer, strlen(buffer)));
                if (value.number_text == NULL ||
                    !push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    if (error[0] == '\0')
                        snprintf(error, error_size, "out of memory");
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_SUBTRACT:
            case ZOP_MULTIPLY:
            case ZOP_DIVIDE:
            case ZOP_REMAINDER: {
                char *result;
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (left.type != ZVALUE_NUMBER ||
                    right.type != ZVALUE_NUMBER) {
                    snprintf(error, error_size,
                             "number arithmetic requires two numbers");
                    ok = 0;
                    goto done;
                }
                if (instruction->op == ZOP_SUBTRACT) {
                    result = zsharp_decimal_subtract(
                        left.number_text, right.number_text, error,
                        error_size);
                } else if (instruction->op == ZOP_MULTIPLY) {
                    result = zsharp_decimal_multiply(
                        left.number_text, right.number_text, error,
                        error_size);
                } else if (instruction->op == ZOP_DIVIDE) {
                    result = zsharp_decimal_divide(
                        left.number_text, right.number_text, error,
                        error_size);
                } else {
                    result = zsharp_decimal_remainder(
                        left.number_text, right.number_text, error,
                        error_size);
                }
                if (result == NULL) {
                    ok = 0;
                    goto done;
                }
                value.type = ZVALUE_NUMBER;
                value.number_text = heap_add_text(heap, result);
                if (value.number_text == NULL) {
                    snprintf(error, error_size, "out of memory");
                    ok = 0;
                    goto done;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_GREATER_EQUAL:
            case ZOP_GREATER:
            case ZOP_LESS_EQUAL:
            case ZOP_LESS: {
                int comparison;
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (left.type == ZVALUE_NUMBER && right.type == ZVALUE_NUMBER) {
                    comparison = zsharp_decimal_compare(left.number_text, right.number_text);
                } else if (left.type == ZVALUE_TEXT && right.type == ZVALUE_TEXT) {
                    /* Locale-independent unsigned byte order, consistent with text equality. */
                    comparison = strcmp(left.text, right.text);
                } else {
                    snprintf(error, error_size,
                             "number comparison requires two numbers. Text comparison requires two text values");
                    ok = 0;
                    goto done;
                }
                value.type = ZVALUE_STATUS;
                if (instruction->op == ZOP_GREATER_EQUAL) {
                    value.number = comparison >= 0;
                } else if (instruction->op == ZOP_GREATER) {
                    value.number = comparison > 0;
                } else if (instruction->op == ZOP_LESS_EQUAL) {
                    value.number = comparison <= 0;
                } else {
                    value.number = comparison < 0;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_EQUAL:
            case ZOP_NOT_EQUAL:
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                value.type = ZVALUE_STATUS;
                if (left.type == ZVALUE_NULL || right.type == ZVALUE_NULL) {
                    /* Nullable reads must be testable without coercing or
                     * requiring the other operand to also have null's type. */
                    value.number = left.type == ZVALUE_NULL && right.type == ZVALUE_NULL;
                } else if (left.type != right.type) {
                    snprintf(error, error_size,
                             "comparison requires values of the same type");
                    ok = 0;
                    goto done;
                } else if (left.type == ZVALUE_NUMBER ||
                           left.type == ZVALUE_STATUS) {
                    value.number = left.type == ZVALUE_NUMBER
                        ? zsharp_decimal_compare(left.number_text,
                                                 right.number_text) == 0
                        : left.number == right.number;
                } else if (left.type == ZVALUE_TEXT) {
                    value.number = strcmp(left.text, right.text) == 0;
                } else if (left.type == ZVALUE_OBJECT || left.type == ZVALUE_JSON_ARRAY) {
                    value.number = left.object == right.object;
                } else {
                    snprintf(error, error_size,
                             "'==' is not defined for this value type");
                    ok = 0;
                    goto done;
                }
                if (instruction->op == ZOP_NOT_EQUAL) {
                    value.number = !value.number;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_NOT:
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_STATUS) {
                    snprintf(error, error_size,
                             "'not' requires a status value");
                    ok = 0;
                    goto done;
                }
                value.number = !value.number;
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_NEGATE:
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_NUMBER) {
                    snprintf(error, error_size,
                             "number negation requires a number");
                    ok = 0;
                    goto done;
                }
                {
                    char *negated = zsharp_decimal_negate(
                        value.number_text, error, error_size);
                    if (negated == NULL) {
                        ok = 0;
                        goto done;
                    }
                    value.number_text = heap_add_text(heap, negated);
                }
                if (value.number_text == NULL) {
                    snprintf(error, error_size, "out of memory");
                    ok = 0;
                    goto done;
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_AND:
            case ZOP_OR:
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (left.type != ZVALUE_STATUS ||
                    right.type != ZVALUE_STATUS) {
                    snprintf(error, error_size,
                             "logical operations require two status values");
                    ok = 0;
                    goto done;
                }
                value.type = ZVALUE_STATUS;
                value.number = instruction->op == ZOP_AND
                    ? left.number && right.number
                    : left.number || right.number;
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_GET_INDEX:
            {
                size_t array_index;
                if (!pop(stack, &stack_count, &right, error, error_size) ||
                    !pop(stack, &stack_count, &left, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (left.type == ZVALUE_OBJECT && left.object != NULL &&
                    left.object->room == NULL && right.type == ZVALUE_TEXT) {
                    RuntimeField *json_field =
                        find_field(left.object, right.text);
                    if (json_field == NULL) {
                        snprintf(error, error_size,
                                 "JSON value has no field named '%s'",
                                 right.text);
                        ok = 0;
                        goto done;
                    }
                    value = runtime_field_value(json_field);
                    if (!push(stack, stack_capacity, &stack_count, value,
                              error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                if (left.type == ZVALUE_JSON_ARRAY && left.object != NULL) {
                    if (right.type != ZVALUE_NUMBER ||
                        !zsharp_decimal_to_size(right.number_text, &array_index) ||
                        array_index >= left.object->field_count) {
                        snprintf(error, error_size, "JSON array index is out of range");
                        ok = 0;
                        goto done;
                    }
                    value = left.object->fields[array_index].value;
                    if (!push(stack, stack_capacity, &stack_count, value,
                              error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                if ((left.type != ZVALUE_TEXT_ARRAY &&
                     left.type != ZVALUE_NUMBER_ARRAY &&
                     left.type != ZVALUE_OBJECT_ARRAY) ||
                    right.type != ZVALUE_NUMBER) {
                    snprintf(error, error_size,
                             "array indexing requires an array and a number "
                             "index");
                    ok = 0;
                    goto done;
                }
                if (!zsharp_decimal_to_size(right.number_text, &array_index) ||
                    (left.type == ZVALUE_TEXT_ARRAY
                         ? array_index >= left.array->text_item_count
                         : left.type == ZVALUE_NUMBER_ARRAY
                               ? array_index >= left.array->number_item_count
                               : array_index >= left.array->object_item_count)) {
                    snprintf(error, error_size,
                             "index %s is outside array '%s'",
                             right.number_text, left.array->name);
                    ok = 0;
                    goto done;
                }
                if (left.type == ZVALUE_TEXT_ARRAY) {
                    value.type = ZVALUE_TEXT;
                    value.text = left.array->text_items[array_index];
                } else {
                    if (left.type == ZVALUE_NUMBER_ARRAY) {
                        value.type = ZVALUE_NUMBER;
                        value.number_text =
                            left.array->number_items[array_index];
                    } else {
                        value.type = ZVALUE_OBJECT;
                        value.object = (RuntimeObject *)left.array
                            ->object_items[array_index].runtime_object;
                    }
                }
                if (!push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_SET_INDEX:
            {
                RuntimeValue array_value;
                RuntimeValue index_value;
                size_t array_index;
                char *copy;
                if (!pop(stack, &stack_count, &value, error, error_size) ||
                    !pop(stack, &stack_count, &index_value, error,
                         error_size) ||
                    !pop(stack, &stack_count, &array_value, error,
                         error_size)) {
                    ok = 0;
                    goto done;
                }
                if ((array_value.type != ZVALUE_TEXT_ARRAY &&
                     array_value.type != ZVALUE_NUMBER_ARRAY) ||
                    index_value.type != ZVALUE_NUMBER ||
                    !zsharp_decimal_to_size(index_value.number_text,
                                             &array_index)) {
                    snprintf(error, error_size,
                             "array.set requires an array and a whole, "
                             "non-negative index");
                    ok = 0;
                    goto done;
                }
                if ((array_value.type == ZVALUE_TEXT_ARRAY &&
                     array_index >= array_value.array->text_item_count) ||
                    (array_value.type == ZVALUE_NUMBER_ARRAY &&
                     array_index >= array_value.array->number_item_count)) {
                    snprintf(error, error_size,
                             "index %s is outside array '%s'",
                             index_value.number_text,
                             array_value.array->name);
                    ok = 0;
                    goto done;
                }
                if (array_value.type == ZVALUE_TEXT_ARRAY &&
                    value.type == ZVALUE_NUMBER &&
                    !coerce_number_to_text(heap, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if ((array_value.type == ZVALUE_TEXT_ARRAY &&
                     value.type != ZVALUE_TEXT) ||
                    (array_value.type == ZVALUE_NUMBER_ARRAY &&
                     value.type != ZVALUE_NUMBER)) {
                    fprintf(stderr,
                            "runtime warning: array assignment to '%s' has "
                            "the wrong type; the assignment was skipped\n",
                            array_value.array->name);
                    break;
                }
                copy = zsharp_copy_text(
                    value.type == ZVALUE_TEXT ? value.text
                                              : value.number_text,
                    strlen(value.type == ZVALUE_TEXT ? value.text
                                                      : value.number_text));
                if (copy == NULL) {
                    snprintf(error, error_size, "out of memory");
                    ok = 0;
                    goto done;
                }
                if (array_value.type == ZVALUE_TEXT_ARRAY) {
                    free(array_value.array->text_items[array_index]);
                    array_value.array->text_items[array_index] = copy;
                } else {
                    free(array_value.array->number_items[array_index]);
                    array_value.array->number_items[array_index] = copy;
                }
                break;
            }
            case ZOP_ARRAY_LENGTH:
                if (!pop(stack, &stack_count, &value, error, error_size) ||
                    !runtime_array_length(heap, &value, error, error_size) ||
                    !push(stack, stack_capacity, &stack_count, value, error,
                          error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_ARRAY_ADD_OBJECT:
            {
                RuntimeValue array_value;
                RuntimeValue *constructor_arguments = NULL;
                RuntimeObject *created;
                ZSharpObjectArrayItem *resized;
                size_t argument_index = instruction->argument_count;
                if (argument_index > 0) {
                    constructor_arguments = (RuntimeValue *)calloc(
                        argument_index, sizeof(*constructor_arguments));
                    if (constructor_arguments == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                }
                while (argument_index > 0) {
                    argument_index--;
                    if (!pop(stack, &stack_count,
                             &constructor_arguments[argument_index], error,
                             error_size)) {
                        free(constructor_arguments);
                        ok = 0;
                        goto done;
                    }
                }
                if (!pop(stack, &stack_count, &array_value, error,
                         error_size) ||
                    array_value.type != ZVALUE_OBJECT_ARRAY ||
                    strcmp(array_value.array->array_object_type,
                           instruction->operand) != 0) {
                    free(constructor_arguments);
                    if (error[0] == '\0') {
                        snprintf(error, error_size,
                                 "array.add object type does not match the "
                                 "array type");
                    }
                    ok = 0;
                    goto done;
                }
                created = create_object_from_values(
                    program, instruction->operand, constructor_arguments,
                    instruction->argument_count, heap, project_root,
                    providers, provider_count, module_cache, depth + 1, error,
                    error_size);
                free(constructor_arguments);
                if (created == NULL) {
                    ok = 0;
                    goto done;
                }
                resized = (ZSharpObjectArrayItem *)realloc(
                    array_value.array->object_items,
                    (array_value.array->object_item_count + 1) *
                        sizeof(*array_value.array->object_items));
                if (resized == NULL) {
                    free(created->fields);
                    free(created);
                    snprintf(error, error_size, "out of memory");
                    ok = 0;
                    goto done;
                }
                array_value.array->object_items = resized;
                memset(&array_value.array->object_items[
                           array_value.array->object_item_count],
                       0, sizeof(*array_value.array->object_items));
                array_value.array->object_items[
                    array_value.array->object_item_count].runtime_object =
                    created;
                array_value.array->object_item_count++;
                break;
            }
            case ZOP_GET_MEMBER: {
                RuntimeField *field;
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if ((value.type == ZVALUE_TEXT_ARRAY ||
                     value.type == ZVALUE_NUMBER_ARRAY ||
                     value.type == ZVALUE_OBJECT_ARRAY ||
                     value.type == ZVALUE_JSON_ARRAY) &&
                    strcmp(instruction->operand, "Length") == 0) {
                    if (!runtime_array_length(heap, &value, error, error_size) ||
                        !push(stack, stack_capacity, &stack_count, value, error,
                              error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                if (value.type != ZVALUE_OBJECT || value.object == NULL) {
                    snprintf(error, error_size,
                             "member access requires an object value");
                    ok = 0;
                    goto done;
                }
                if (value.object->foreign_language) {
                    if (!interop_member_get(value.object, instruction->operand, &value, error, error_size) ||
                        !push(stack, stack_capacity, &stack_count, value, error, error_size)) {
                        ok = 0; goto done;
                    }
                    break;
                }
                field = find_field(value.object, instruction->operand);
                if (field == NULL) {
                    snprintf(error, error_size,
                             "room '%s' has no field named '%s'",
                             value.object->room == NULL ? "JSON" :
                                 value.object->room->name,
                             instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (field->definition != NULL &&
                    field->definition->is_horde) {
                    snprintf(error, error_size,
                             "horde field '%s.%s' must be accessed through "
                             "its room",
                             value.object->room == NULL ? "JSON" :
                                 value.object->room->name,
                             field->name);
                    ok = 0;
                    goto done;
                }
                value = runtime_field_value(field);
                if (!push(stack, stack_capacity, &stack_count, value,
                          error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_APPLICATION_QUIT_MODE: {
                const ZSharpWindowRuntime *runtime = module_cache->window_runtime;
                ZSharpApplicationQuitMode mode;
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_TEXT) {
                    snprintf(error, error_size,
                             "Application.Quit mode must be text: \"regular\" or \"tray\"");
                    ok = 0;
                    goto done;
                }
                if (value.text != NULL && strcmp(value.text, "regular") == 0)
                    mode = ZAPPLICATION_QUIT_REGULAR;
                else if (value.text != NULL && strcmp(value.text, "tray") == 0)
                    mode = ZAPPLICATION_QUIT_TRAY;
                else {
                    snprintf(error, error_size,
                             "Application.Quit mode must be \"regular\" or \"tray\"");
                    ok = 0;
                    goto done;
                }
                if (runtime != NULL && runtime->request_quit != NULL) {
                    if (!runtime->request_quit(runtime->state, mode, error, error_size)) {
                        if (mode == ZAPPLICATION_QUIT_TRAY) {
                            fprintf(stderr,
                                    "runtime warning: Application.Quit(\"tray\") failed: %s; the window remains open\n",
                                    error[0] != '\0' ? error : "system tray support is unavailable");
                            error[0] = '\0';
                            break;
                        }
                        if (error[0] == '\0')
                            snprintf(error, error_size, "Application.Quit request failed");
                        ok = 0;
                        goto done;
                    }
                } else if (mode == ZAPPLICATION_QUIT_REGULAR &&
                           runtime != NULL && runtime->request_close != NULL) {
                    runtime->request_close(runtime->state);
                } else if (mode == ZAPPLICATION_QUIT_TRAY && runtime != NULL) {
                    fprintf(stderr,
                            "runtime warning: Application.Quit(\"tray\") is unsupported by this app or game; the window remains open\n");
                    break;
                } else {
                    snprintf(error, error_size,
                             mode == ZAPPLICATION_QUIT_TRAY
                                 ? "Application.Quit(\"tray\") requires a running desktop app with system tray support"
                                 : "Application.Quit requires a running app or game");
                    ok = 0;
                    goto done;
                }
                if (mode == ZAPPLICATION_QUIT_REGULAR) goto done;
                break;
            }
            case ZOP_APPLICATION_QUIT:
                if (module_cache->window_runtime == NULL ||
                    module_cache->window_runtime->request_close == NULL) {
                    snprintf(error, error_size, "Application.Quit requires a running app or game");
                    ok = 0;
                } else if (module_cache->window_count > 1 && module_cache->window_runtime->request_quit) {
                    ok = module_cache->window_runtime->request_quit(module_cache->window_runtime->state,
                            ZAPPLICATION_QUIT_REGULAR, error, error_size);
                } else {
                    module_cache->window_runtime->request_close(module_cache->window_runtime->state);
                }
                goto done;
            case ZOP_PRINT:
            case ZOP_PRINT_UPDATE:
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type == ZVALUE_NUMBER) {
                    zsharp_terminal_print(value.number_text, instruction->op == ZOP_PRINT_UPDATE);
                } else if (value.type == ZVALUE_TEXT) {
                    zsharp_terminal_print(value.text, instruction->op == ZOP_PRINT_UPDATE);
                } else if (value.type == ZVALUE_STATUS) {
                    zsharp_terminal_print(value.number ? "alive" : "dead", instruction->op == ZOP_PRINT_UPDATE);
                } else if (value.type == ZVALUE_NULL) {
                    zsharp_terminal_print("null", instruction->op == ZOP_PRINT_UPDATE);
                } else {
                    snprintf(error, error_size,
                             "Print does not yet support this value type");
                    ok = 0;
                    goto done;
                }
                break;
            case ZOP_CALL_LOCAL: {
                ZSharpFunction *target =
                    find_function(room, instruction->operand);
                RuntimeValue *call_arguments = NULL;
                RuntimeValue call_return;
                int call_did_return = 0;
                size_t argument_index;
                if (target == NULL) {
                    snprintf(error, error_size,
                             "room '%s' has no function named '%s'",
                             room->name, instruction->operand);
                    ok = 0;
                    goto done;
                }
                if (instruction->argument_count > 0) {
                    call_arguments = (RuntimeValue *)calloc(
                        instruction->argument_count, sizeof(*call_arguments));
                    if (call_arguments == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                }
                argument_index = instruction->argument_count;
                while (argument_index > 0) {
                    argument_index--;
                    if (!pop(stack, &stack_count,
                             &call_arguments[argument_index], error,
                             error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                }
                if (!execute_function(program, room, target, current_object,
                                      heap, project_root, providers,
                                      provider_count, module_cache, depth + 1,
                                      call_arguments,
                                      instruction->argument_count,
                                      NULL,
                                      &call_return, &call_did_return, error,
                                      error_size)) {
                    free(call_arguments);
                    ok = 0;
                    goto done;
                }
                free(call_arguments);
                if (!call_did_return) {
                    snprintf(error, error_size,
                             "brain '%s' does not feed a value",
                             target->name);
                    ok = 0;
                    goto done;
                }
                if (!push(stack, stack_capacity, &stack_count, call_return,
                          error, error_size)) {
                    ok = 0;
                    goto done;
                }
                break;
            }
            case ZOP_CALL_METHOD: {
                RuntimeValue *call_arguments = NULL;
                RuntimeValue object_value;
                RuntimeValue ignored_return;
                int ignored_did_return = 0;
                size_t argument_index = instruction->argument_count;
                ZSharpFunction *target;
                if (instruction->argument_count > 0) {
                    call_arguments = (RuntimeValue *)calloc(
                        instruction->argument_count, sizeof(*call_arguments));
                    if (call_arguments == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                }
                while (argument_index > 0) {
                    argument_index--;
                    if (!pop(stack, &stack_count,
                             &call_arguments[argument_index], error,
                             error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                }
                if (!pop(stack, &stack_count, &object_value, error,
                         error_size) || object_value.type != ZVALUE_OBJECT ||
                    object_value.object == NULL) {
                    free(call_arguments);
                    if (error[0] == '\0') {
                        snprintf(error, error_size,
                                 "method calls require an object value");
                    }
                    ok = 0;
                    goto done;
                }
                if (object_value.object->foreign_language) {
                    ok = interop_object_invoke(object_value.object, instruction->operand,
                        call_arguments, instruction->argument_count, &ignored_return, error, error_size);
                    free(call_arguments);
                    if (!ok) goto done;
                    break;
                }
                if (!object_value.object->room) {
                    snprintf(error, error_size, "record objects do not define methods");
                    free(call_arguments); ok = 0; goto done;
                }
                target = find_function(object_value.object->room,
                                       instruction->operand);
                if (target == NULL) {
                    snprintf(error, error_size,
                             "room '%s' has no method named '%s'",
                             object_value.object->room->name,
                             instruction->operand);
                    free(call_arguments);
                    ok = 0;
                    goto done;
                }
                if (target->is_horde) {
                    snprintf(error, error_size,
                             "horde function '%s.%s' must be called with "
                             "Function.call",
                             object_value.object->room->name, target->name);
                    free(call_arguments);
                    ok = 0;
                    goto done;
                }
                if (!execute_function(
                        program, object_value.object->room, target,
                        object_value.object, heap, project_root, providers,
                        provider_count, module_cache, depth + 1,
                        call_arguments, instruction->argument_count,
                        NULL,
                        &ignored_return, &ignored_did_return, error,
                        error_size)) {
                    free(call_arguments);
                    ok = 0;
                    goto done;
                }
                free(call_arguments);
                break;
            }
            case ZOP_CALL_METHOD_PATH: {
                RuntimeValue *call_arguments = NULL;
                size_t argument_index = instruction->argument_count;
                char *storage = NULL;
                char *parts[ZSHARP_JSON_PATH_MAX_PARTS] = {0};
                size_t part_count = 0;
                if (instruction->argument_count > 0) {
                    call_arguments = (RuntimeValue *)calloc(
                        instruction->argument_count, sizeof(*call_arguments));
                    if (call_arguments == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                }
                while (argument_index > 0) {
                    argument_index--;
                    if (!pop(stack, &stack_count,
                             &call_arguments[argument_index], error,
                             error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                }
                if (instruction->index_operand == 1 && lookup_name(room, current_object, locals,
                        local_count, instruction->operand, &value) && value.type == ZVALUE_OBJECT && value.object) {
                    RuntimeValue ignored = {0};
                    if (value.object->foreign_language) {
                        ok = interop_object_invoke(value.object, instruction->call_function, call_arguments,
                            instruction->argument_count, &ignored, error, error_size);
                    } else {
                        ZSharpFunction *method = value.object->room ? find_function(value.object->room,
                            instruction->call_function) : NULL;
                        int did_return = 0;
                        if (!method || (!method->is_public && value.object->room != room)) {
                            snprintf(error, error_size, "object has no visible method '%s'", instruction->call_function);
                            ok = 0;
                        } else ok = execute_function(program, value.object->room, method, value.object, heap,
                            project_root, providers, provider_count, module_cache, depth + 1, call_arguments,
                            instruction->argument_count, NULL, &ignored, &did_return, error, error_size);
                    }
                    free(call_arguments);
                    if (!ok) goto done;
                    break;
                }
                if (!split_value_path(instruction->operand,
                                      instruction->index_operand, &storage,
                                      parts, 5, &part_count, error, error_size)) {
                    free(call_arguments);
                    ok = 0;
                    goto done;
                }
                if (part_count == 4) {
                    const ZSharpProviderBinding *binding =
                        find_provider(providers, provider_count, parts[0]);
                    ZSharpProviderValue *provider_arguments = NULL;
                    char provider_error[512] = {0};
                    if (instruction->argument_count > 0) {
                        provider_arguments = (ZSharpProviderValue *)calloc(
                            instruction->argument_count,
                            sizeof(*provider_arguments));
                    }
                    if (binding == NULL) {
                        snprintf(error, error_size,
                                 "external project '%s' has no registered "
                                 "Z# provider",
                                 parts[0]);
                        ok = 0;
                    } else if (binding->provider->call_method == NULL) {
                        snprintf(error, error_size,
                                 "provider for project '%s' does not expose "
                                 "object methods",
                                 parts[0]);
                        ok = 0;
                    } else if (instruction->argument_count > 0 &&
                               provider_arguments == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                    } else {
                        for (argument_index = 0;
                             argument_index < instruction->argument_count;
                             argument_index++) {
                            if (!runtime_to_provider_value(
                                    &call_arguments[argument_index],
                                    &provider_arguments[argument_index], error,
                                    error_size)) {
                                ok = 0;
                                break;
                            }
                        }
                        if (ok && !binding->provider->call_method(
                                      binding->provider->user_data, parts[1],
                                      parts[2], parts[3],
                                      instruction->call_function,
                                      provider_arguments,
                                      instruction->argument_count,
                                      provider_error,
                                      sizeof(provider_error))) {
                            snprintf(error, error_size, "provider '%s': %s",
                                     parts[0],
                                     provider_error[0] == '\0'
                                         ? "object method call failed"
                                         : provider_error);
                            ok = 0;
                        }
                    }
                    free(provider_arguments);
                } else {
                    ResolvedObjectPath resolved;
                    ZSharpFunction *target;
                    RuntimeValue ignored_return;
                    int ignored_did_return = 0;
                    memset(&resolved, 0, sizeof(resolved));
                    if (!resolve_object_path(
                            program, room, heap, project_root, providers,
                            provider_count, module_cache, depth,
                            instruction->operand, instruction->index_operand,
                            &resolved, error, error_size)) {
                        ok = 0;
                    } else {
                        target = find_function(resolved.object->room,
                                               instruction->call_function);
                        if (target == NULL) {
                            snprintf(error, error_size,
                                     "room '%s' has no method named '%s'",
                                     resolved.object->room->name,
                                     instruction->call_function);
                            ok = 0;
                        } else if (target->is_horde) {
                            snprintf(error, error_size,
                                     "horde function '%s.%s' must be called "
                                     "with Function.call",
                                     resolved.object->room->name,
                                     target->name);
                            ok = 0;
                        } else if (!target->is_public &&
                                   resolved.object->room != room) {
                            snprintf(error, error_size,
                                     "method '%s' is silent outside room "
                                     "'%s'",
                                     target->name,
                                     resolved.object->room->name);
                            ok = 0;
                        } else if (!execute_function(
                                       resolved.program,
                                       resolved.object->room, target,
                                       resolved.object, heap, project_root,
                                       providers, provider_count, module_cache,
                                       depth + 1, call_arguments,
                                       instruction->argument_count,
                                       NULL,
                                       &ignored_return, &ignored_did_return,
                                       error, error_size)) {
                            ok = 0;
                        }
                    }
                }
                free(storage);
                free(call_arguments);
                if (!ok) goto done;
                break;
            }
            case ZOP_CALL_QUALIFIED:
            case ZOP_CALL_QUALIFIED_VALUE: {
                ZSharpProgram *call_program = program;
                ZSharpRoom *target_room;
                ZSharpFunction *target_function;
                RuntimeValue call_return;
                RuntimeValue *call_arguments = NULL;
                int call_did_return = 0;
                int external;
                const char *foreign_root = NULL;
                const char *foreign_module = NULL;
                const char *packaged_library = NULL;
                const char *call_root = project_root;
                ZSharpInstruction scoped_instruction;
                size_t argument_index = instruction->argument_count;
                if (instruction->operand != NULL && strcmp(instruction->operand, "@callback") == 0) {
                    if (!pop(stack, &stack_count, &value, error, error_size)) {
                        ok = 0; goto done;
                    }
                    if (value.type != ZVALUE_TEXT && value.type != ZVALUE_FUNCTION) {
                        snprintf(error, error_size, "Function.call callback requires text or a function reference");
                        ok = 0; goto done;
                    }
                }
                if (instruction->argument_count > 0) {
                    call_arguments = (RuntimeValue *)calloc(
                        instruction->argument_count,
                        sizeof(*call_arguments));
                    if (call_arguments == NULL) {
                        snprintf(error, error_size, "out of memory");
                        ok = 0;
                        goto done;
                    }
                }
                while (argument_index > 0) {
                    argument_index--;
                    if (!pop(stack, &stack_count,
                             &call_arguments[argument_index], error,
                             error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                }
                if (instruction->operand != NULL && strcmp(instruction->operand, "@callback") == 0) {
                    ZSharpDiagnostic diagnostic;
                    callback_instruction = *instruction;
                    if (callback_storage == NULL) callback_storage = (char *)malloc(8192);
                    if (callback_storage == NULL) {
                        snprintf(error, error_size, "out of memory");
                        free(call_arguments); ok = 0; goto done;
                    }
                    if (!zsharp_call_target_decode(value.text, &callback_instruction,
                            callback_storage, 8192, error, error_size)) {
                        free(call_arguments); ok = 0; goto done;
                    }
                    if (module_cache->callback_settings_loaded && program->project_id != NULL &&
                        strcmp(module_cache->callback_settings.project_id, program->project_id) != 0) {
                        zsharp_settings_free(&module_cache->callback_settings);
                        module_cache->callback_settings_loaded = 0;
                    }
                    if (!module_cache->callback_settings_loaded) {
                        zsharp_settings_init(&module_cache->callback_settings);
                        if (project_root != NULL) {
                            if (!zsharp_settings_load(project_root, &module_cache->callback_settings,
                                    &diagnostic, error, error_size)) {
                                free(call_arguments); ok = 0; goto done;
                            }
                        } else {
                            module_cache->callback_settings.project_id = zsharp_copy_text(
                                program->project_id == NULL ? "" : program->project_id,
                                strlen(program->project_id == NULL ? "" : program->project_id));
                            if (module_cache->callback_settings.project_id == NULL) {
                                snprintf(error, error_size, "out of memory");
                                free(call_arguments); ok = 0; goto done;
                            }
                        }
                        module_cache->callback_settings_loaded = 1;
                    }
                    if (!zsharp_project_authorize_call(program, &module_cache->callback_settings,
                            room, &callback_instruction, error, error_size)) {
                        free(call_arguments); ok = 0; goto done;
                    }
                    instruction = &callback_instruction;
                }
#ifdef ZSHARP_PLAYER_ONLY
                if (instruction->operand != NULL && instruction->operand[0] == '@' &&
                    !zsharp_player_can_call_foreign(instruction->operand)) {
                    snprintf(error, error_size, "This foreign-language call is unavailable in this player.");
                    free(call_arguments); ok = 0; goto done;
                }
#endif
                if (instruction->operand != NULL && instruction->operand[0] == '@') {
                    if (!resolve_foreign_scope(module_cache, project_root, instruction->call_file,
                            instruction->operand + 1,
                            &foreign_root, &foreign_module, &packaged_library, error, error_size)) {
                        free(call_arguments); ok = 0; goto done;
                    }
                    scoped_instruction = *instruction;
                    scoped_instruction.call_file = (char *)foreign_module;
                    instruction = &scoped_instruction;
                    call_root = foreign_root;
                }
                if (instruction->operand && instruction->operand[0] == '@') {
                    int bridged = interop_qualified_call(instruction, call_arguments, call_root, packaged_library,
                        &call_return, error, error_size);
                    if (bridged >= 0) {
                        free(call_arguments);
                        if (!bridged || (instruction->op == ZOP_CALL_QUALIFIED_VALUE &&
                            !push(stack, stack_capacity, &stack_count, call_return, error, error_size))) {
                            ok = 0; goto done;
                        }
                        break;
                    }
                }
                if (instruction->operand != NULL &&
                    strcmp(instruction->operand, "@py") == 0) {
                    if (!execute_python_call(program, instruction,
                                             call_arguments, call_root,
                                             heap, &call_return, error,
                                             error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                    free(call_arguments);
                    if (instruction->op == ZOP_CALL_QUALIFIED_VALUE &&
                        !push(stack, stack_capacity, &stack_count, call_return,
                              error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                if (instruction->operand != NULL &&
                    strcmp(instruction->operand, "@js") == 0) {
                    if (!execute_javascript_call(program, instruction,
                                                 call_arguments, call_root,
                                                 heap, &call_return, error,
                                                 error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                    free(call_arguments);
                    if (instruction->op == ZOP_CALL_QUALIFIED_VALUE &&
                        !push(stack, stack_capacity, &stack_count, call_return,
                              error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                if (instruction->operand != NULL &&
                    strcmp(instruction->operand, "@lua") == 0) {
                    if (!execute_lua_call(program, instruction,
                                          call_arguments, call_root,
                                          heap, &call_return, error,
                                          error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                    free(call_arguments);
                    if (instruction->op == ZOP_CALL_QUALIFIED_VALUE &&
                        !push(stack, stack_capacity, &stack_count, call_return,
                              error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                if (instruction->operand != NULL &&
                    (strcmp(instruction->operand, "@c") == 0 ||
                     strcmp(instruction->operand, "@cpp") == 0 ||
                     strcmp(instruction->operand, "@kt") == 0 ||
                     strcmp(instruction->operand, "@rust") == 0)) {
                    if (!execute_native_bridge_call(program, instruction,
                                          call_arguments, call_root, packaged_library,
                                          heap,
                                          module_cache, project_root,
                                          strcmp(instruction->operand, "@rust") == 0 ? 1 :
                                          strcmp(instruction->operand, "@c") == 0 ? 2 :
                                          strcmp(instruction->operand, "@kt") == 0 ? 3 : 0,
                                          &call_return, error,
                                          error_size)) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                    free(call_arguments);
                    if (instruction->op == ZOP_CALL_QUALIFIED_VALUE &&
                        !push(stack, stack_capacity, &stack_count, call_return,
                              error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                    break;
                }
                if (instruction->operand != NULL &&
                    instruction->operand[0] != '\0') {
                    const ZSharpProviderBinding *binding = find_provider(
                        providers, provider_count, instruction->operand);
                    char provider_error[512] = {0};
                    if (binding == NULL) {
                        char *dependency_root = zsharp_project_dependency_root(project_root,
                            instruction->operand, error, error_size);
                        if (dependency_root != NULL) {
                            call_program = load_project_module(module_cache, instruction->call_file,
                                heap, dependency_root, providers, provider_count, depth, error, error_size);
                            free(dependency_root);
                            if (!call_program) { free(call_arguments); ok = 0; goto done; }
                            goto source_dependency_loaded;
                        }
                    }
                    if (binding == NULL) {
                        snprintf(error, error_size,
                                 "external project '%s' has no registered "
                                 "Z# provider; use --provider "
                                 "%s=path-to-library",
                                 instruction->operand, instruction->operand);
                        ok = 0;
                        free(call_arguments);
                        goto done;
                    }
                    if (instruction->argument_count != 0 ||
                        instruction->op == ZOP_CALL_QUALIFIED_VALUE) {
                        snprintf(error, error_size,
                                 "provider function arguments and returned "
                                 "values require the next provider ABI");
                        ok = 0;
                        free(call_arguments);
                        goto done;
                    }
                    if (binding->provider->call_function == NULL) {
                        snprintf(error, error_size,
                                 "provider for project '%s' does not expose "
                                 "functions",
                                 instruction->operand);
                        ok = 0;
                        free(call_arguments);
                        goto done;
                    }
                    if (!binding->provider->call_function(
                            binding->provider->user_data,
                            instruction->call_file, instruction->call_room,
                            instruction->call_function, provider_error,
                            sizeof(provider_error))) {
                        snprintf(error, error_size, "provider '%s': %s",
                                 instruction->operand,
                                 provider_error[0] == '\0'
                                     ? "function call failed"
                                     : provider_error);
                        ok = 0;
                        free(call_arguments);
                        goto done;
                    }
                    free(call_arguments);
                    break;
                }
                external = strcmp(instruction->call_file,
                                  program->source_name) != 0;
                if (external) {
                    call_program = load_project_module(
                        module_cache, instruction->call_file, heap,
                        project_root, providers, provider_count, depth, error,
                        error_size);
                    if (call_program == NULL) {
                        free(call_arguments);
                        ok = 0;
                        goto done;
                    }
                }
source_dependency_loaded:
                external = call_program != program;
                target_room = find_room(call_program, instruction->call_room);
                target_function = target_room == NULL
                    ? NULL
                    : find_function(target_room,
                                    instruction->call_function);
                if (target_room == NULL || target_function == NULL) {
                    snprintf(error, error_size,
                             "Function.call could not resolve '%s:%s:%s'",
                             instruction->call_file, instruction->call_room,
                             instruction->call_function);
                    ok = 0;
                    free(call_arguments);
                    goto done;
                }
                if (!room_is_visible(target_room, room, external)) {
                    snprintf(error, error_size,
                             "room '%s:%s' is not visible to room '%s:%s'",
                             instruction->call_file, target_room->name,
                             program->source_name, room->name);
                    ok = 0;
                    free(call_arguments);
                    goto done;
                }
                if (!target_function->is_public && target_room != room) {
                    snprintf(error, error_size,
                             "function '%s' is silent outside room '%s'",
                             target_function->name, target_room->name);
                    ok = 0;
                    free(call_arguments);
                    goto done;
                }
                if (!execute_function(call_program, target_room,
                                      target_function, NULL, heap, project_root,
                                      providers, provider_count, module_cache,
                                      depth + 1,
                                      call_arguments,
                                      instruction->argument_count,
                                      instruction->call_outcome != NULL &&
                                              instruction->call_outcome[0] != '\0'
                                          ? instruction->call_outcome
                                          : NULL,
                                      &call_return, &call_did_return, error,
                                      error_size)) {
                    free(call_arguments);
                    ok = 0;
                    goto done;
                }
                free(call_arguments);
                if (instruction->op == ZOP_CALL_QUALIFIED_VALUE) {
                    if (!call_did_return) {
                        if (target_function->return_type == ZRETURN_VOID &&
                            ((instruction->call_outcome != NULL && instruction->call_outcome[0] != '\0') ||
                             interop_frame.callback_wrapper == function)) {
                            memset(&call_return, 0, sizeof(call_return));
                            call_return.type = ZVALUE_NULL;
                        } else {
                            snprintf(error, error_size,
                                     "brain '%s' does not feed a value",
                                     target_function->name);
                            ok = 0;
                            goto done;
                        }
                    }
                    if (!push(stack, stack_capacity, &stack_count, call_return,
                              error, error_size)) {
                        ok = 0;
                        goto done;
                    }
                }
                break;
            }
            case ZOP_RETURN_VALUE:
                if (!pop(stack, &stack_count, return_value, error,
                         error_size)) {
                    ok = 0;
                    goto done;
                }
                if (function->return_type == ZRETURN_NUMBER &&
                    return_value->type != ZVALUE_NUMBER) {
                    snprintf(error, error_size,
                             "number function '%s' must feed a number",
                             function->name);
                    ok = 0;
                    goto done;
                }
                if (function->return_type == ZRETURN_TEXT &&
                    return_value->type != ZVALUE_TEXT) {
                    snprintf(error, error_size,
                             "text function '%s' must feed text",
                             function->name);
                    ok = 0;
                    goto done;
                }
                *did_return = 1;
                goto done;
            case ZOP_RETURN_VOID:
                *did_return = 0;
                goto done;
            case ZOP_NAMED_IF_START:
                if (selected_outcome != NULL &&
                    strcmp(selected_outcome, instruction->operand) != 0) {
                    if (instruction->index_operand >
                        function->instruction_count) {
                        snprintf(error, error_size,
                                 "invalid named if jump target");
                        ok = 0;
                        goto done;
                    }
                    instruction_index = instruction->index_operand;
                    continue;
                }
                break;
            case ZOP_RETURN_IF_FALSE:
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_STATUS &&
                    value.type != ZVALUE_NUMBER) {
                    snprintf(error, error_size,
                             "an if condition must produce a status");
                    ok = 0;
                    goto done;
                }
                if ((value.type == ZVALUE_STATUS && !value.number) ||
                    (value.type == ZVALUE_NUMBER &&
                     zsharp_decimal_is_zero(value.number_text))) {
                    *did_return = 0;
                    goto done;
                }
                break;
            case ZOP_JUMP_IF_FALSE:
                if (!pop(stack, &stack_count, &value, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (value.type != ZVALUE_STATUS &&
                    value.type != ZVALUE_NUMBER) {
                    snprintf(error, error_size,
                             "an if condition must produce a status");
                    ok = 0;
                    goto done;
                }
                if ((value.type == ZVALUE_STATUS && !value.number) ||
                    (value.type == ZVALUE_NUMBER &&
                     zsharp_decimal_is_zero(value.number_text))) {
                    if (instruction->index_operand >
                        function->instruction_count) {
                        snprintf(error, error_size,
                                 "invalid bytecode jump target");
                        ok = 0;
                        goto done;
                    }
                    instruction_index = instruction->index_operand;
                    continue;
                }
                break;
            case ZOP_JUMP:
                if (instruction->index_operand > function->instruction_count) {
                    snprintf(error, error_size,
                             "invalid bytecode jump target");
                    ok = 0;
                    goto done;
                }
                if (region && (instruction->index_operand <= region->begin ||
                               instruction->index_operand > region->end)) {
                    action = TRY_JUMP;
                    jump = instruction->index_operand;
                    goto unwind_try;
                }
                instruction_index = instruction->index_operand;
                continue;
            default:
                snprintf(error, error_size, "unsupported bytecode operation %d",
                         (int)instruction->op);
                ok = 0;
                goto done;
        }
        if (module_cache->console && module_cache->console->exit_requests != exit_requests)
            goto done;
        instruction_index++;
    }
    if (function->return_type != ZRETURN_VOID) {
        snprintf(error, error_size,
                 "%s function '%s' ended without feed",
                 function->return_type == ZRETURN_TEXT ? "text" : "number",
                 function->name);
        ok = 0;
    }

done:
    /* A nested CLI.exit also unwinds typed callers without requiring feed.
     * Consume it once per frame so finally bodies run to completion. */
    if (module_cache->console && module_cache->console->exit_requests != exit_requests) {
        exit_requests = module_cache->console->exit_requests;
        *did_return = 0;
        if (error_size) error[0] = 0;
        ok = 1;
    }
    error_instruction = instruction_index;
    action = ok ? TRY_RETURN : TRY_ERROR;
unwind_try:
    while (region) {
        if (action == TRY_JUMP && jump > region->begin && jump <= region->end) break;
        if (action == TRY_ERROR && !cancelling && region->phase == TRY_BODY && region->catch_at) {
            region->error = zsharp_copy_text(error[0] ? error : "runtime error",
                                             error[0] ? strlen(error) : 13);
            if (region->error) {
                stack_count = region->stack_height;
                region->phase = TRY_HANDLER;
                instruction_index = region->catch_at;
                error[0] = 0;
                ok = 1;
                goto resume_execution;
            }
        }
        if (region->phase != TRY_CLEANUP && region->finally_at) {
            free(region->error);
            region->error = action == TRY_ERROR ? zsharp_copy_text(error, strlen(error)) : NULL;
            region->action = action;
            region->jump = jump;
            region->error_instruction = error_instruction;
            stack_count = region->stack_height;
            instruction_index = region->finally_at;
            error[0] = 0;
            ok = 1;
            goto resume_execution;
        }
        clear_try(&region, locals, &local_count);
    }
    if (action == TRY_JUMP) {
        instruction_index = jump;
        action = TRY_CONTINUE;
        goto resume_execution;
    }
    interop_current_frame = previous_interop_frame;
    if (!ok && error != NULL && error_size > 0) {
        size_t used = strlen(error);
        const ZSharpSourceLocation *location = zsharp_function_find_location(function, error_instruction);
        const char *source = program->source_path && *program->source_path
            ? program->source_path : program->source_name;
        const char *room_name = room->qualified_name ? room->qualified_name : room->name;
        const char *function_name = function->name ? function->name : "<brain>";
        if (!source) source = "<source>";
        if (!room_name) room_name = "<room>";
        if (used < error_size - 1) {
            if (location != NULL)
                snprintf(error + used, error_size - used, "\n  at %s.%s (%s:%u:%u)",
                         room_name, function_name, source, location->line, location->column);
            else
                snprintf(error + used, error_size - used, "\n  at %s.%s (%s, instruction %zu)",
                         room_name, function_name, source, error_instruction + 1);
        }
    }
    free(callback_storage);
    free(stack);
    free(locals);
    return ok;

bad_exception_region:
    snprintf(error, error_size, "invalid exception region");
    ok = 0;
    goto done;
}

static RuntimeValue literal_value(const ZSharpLiteral *literal) {
    RuntimeValue value;
    memset(&value, 0, sizeof(value));
    value.type = literal->type;
    value.number = literal->number_value;
    value.number_text = literal->number_text;
    value.text = literal->text_value;
    return value;
}

static RuntimeObject *create_object_from_values(
    ZSharpProgram *program, const char *object_type,
    const RuntimeValue *arguments, size_t argument_count, RuntimeHeap *heap,
    const char *project_root, const ZSharpProviderBinding *providers,
    size_t provider_count, RuntimeModuleCache *module_cache, unsigned depth,
    char *error, size_t error_size) {
    ZSharpRoom *class_room = find_room(program, object_type);
    RuntimeObject *object;
    ZSharpFunction *constructor;
    RuntimeValue ignored_return;
    int ignored_did_return = 0;
    size_t index;
    if (class_room == NULL) {
        snprintf(error, error_size,
                 "new could not find room '%s'", object_type);
        return NULL;
    }
    if (class_room->is_horde) {
        snprintf(error, error_size,
                 "horde room '%s' cannot be created with new",
                 class_room->name);
        return NULL;
    }
    object = (RuntimeObject *)calloc(1, sizeof(*object));
    if (object == NULL) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    object->room = class_room;
    object->field_count = class_room->variable_count;
    if (object->field_count > 0) {
        object->fields = (RuntimeField *)calloc(object->field_count,
                                                sizeof(*object->fields));
        if (object->fields == NULL) {
            snprintf(error, error_size, "out of memory");
            free(object);
            return NULL;
        }
    }
    for (index = 0; index < object->field_count; index++) {
        object->fields[index].name = class_room->variables[index].name;
        object->fields[index].type = class_room->variables[index].type;
        object->fields[index].definition = &class_room->variables[index];
        object->fields[index].value =
            variable_value(&class_room->variables[index]);
    }
    constructor = find_function(class_room, object_type);
    if (constructor == NULL) {
        if (argument_count != 0) {
            snprintf(error, error_size,
                     "room '%s' has no matching constructor",
                     object_type);
            free(object->fields);
            free(object);
            return NULL;
        }
    } else if (!execute_function(
                   program, class_room, constructor, object, heap, project_root,
                   providers, provider_count, module_cache, depth + 1,
                   arguments, argument_count, NULL, &ignored_return,
                   &ignored_did_return, error, error_size)) {
        free(object->fields);
        free(object);
        return NULL;
    }
    return object;
}

static RuntimeObject *create_object(ZSharpProgram *program,
                                    ZSharpRoom *room, ZSharpVariable *variable,
                                    RuntimeHeap *heap,
                                    const char *project_root,
                                    const ZSharpProviderBinding *providers,
                                    size_t provider_count,
                                    RuntimeModuleCache *module_cache,
                                    unsigned depth, char *error,
                                    size_t error_size) {
    RuntimeValue *arguments = NULL;
    RuntimeObject *object;
    size_t index;
    if (variable->object_type != NULL &&
        strncmp(variable->object_type, "$json:", 6) == 0) {
        RuntimeValue loaded;
        if (variable->constructor_argument_count != 1 ||
            variable->constructor_arguments[0].type != ZVALUE_TEXT ||
            !load_json_object(room,
                              variable->object_type + 6,
                              variable->constructor_arguments[0].text_value,
                              project_root, heap, 0, &loaded, error,
                              error_size)) return NULL;
        return loaded.object;
    }
    if (variable->constructor_argument_count > 0) {
        arguments = (RuntimeValue *)calloc(
            variable->constructor_argument_count, sizeof(*arguments));
        if (arguments == NULL) {
            snprintf(error, error_size, "out of memory");
            return NULL;
        }
        for (index = 0; index < variable->constructor_argument_count; index++) {
            arguments[index] =
                literal_value(&variable->constructor_arguments[index]);
        }
    }
    object = create_object_from_values(
        program, variable->object_type, arguments,
        variable->constructor_argument_count, heap, project_root, providers,
        provider_count, module_cache, depth, error, error_size);
    free(arguments);
    return object;
}

#ifdef ZSHARP_NATIVE_WEB
static void cleanup_module_cache(RuntimeModuleCache *cache);
typedef struct {
    RuntimeHeap heap;
    RuntimeModuleCache cache;
} WebRequestRuntime;

static int run_web_handler(void *context, const char *name, ZSharpWebRequest *request,
                           char *error, size_t error_size) {
    WebDispatch *dispatch = context;
    void **slot = zsharp_web_request_context(request);
    WebRequestRuntime *runtime = *slot;
    ZSharpInstruction target = {0};
    char storage[2048];
    ZSharpProgram *program;
    ZSharpRoom *room;
    ZSharpFunction *function;
    RuntimeValue ignored = {0};
    int returned = 0;
    if (!runtime) {
        runtime = calloc(1, sizeof(*runtime));
        if (!runtime) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        *slot = runtime;
        runtime->cache.shared_server = dispatch->server;
        runtime->cache.service_owner = dispatch->service_owner;
        runtime->cache.web_request = request;
        runtime->cache.window_audio_runtime = dispatch->window_audio_runtime;
    }
    if (!zsharp_call_target_decode(name, &target, storage, sizeof(storage), error, error_size) ||
        (target.operand && *target.operand) || target.call_outcome) return 0;
    program = load_project_module(&runtime->cache, target.call_file, &runtime->heap, dispatch->root,
                                  dispatch->providers, dispatch->count, 1, error, error_size);
    room = program ? find_room(program, target.call_room) : NULL;
    function = room ? find_function(room, target.call_function) : NULL;
    if (!function || !function->is_public || function->parameter_count ||
        function->return_type != ZRETURN_VOID) {
        snprintf(error, error_size, "HTTP handlers must be public zero-argument brains");
        return 0;
    }
    if (!execute_function(program, room, function, NULL, &runtime->heap, dispatch->root,
        dispatch->providers, dispatch->count, &runtime->cache, 1, NULL, 0, NULL,
        &ignored, &returned, error, error_size)) return 0;
    while (runtime->cache.network_count || runtime->cache.service_count) {
        int active;
        if (zsharp_web_request_expired(request)) {
            snprintf(error, error_size, "HTTP request deadline exceeded");
            return 0;
        }
        if (!pump_native_services(&runtime->heap, &runtime->cache, dispatch->providers,
                                  dispatch->count, &active, error, error_size)) return 0;
        if (!active) break;
        if (!runtime_wait("10", error, error_size)) return 0;
    }
    return 1;
}

static void finish_web_request(ZSharpWebRequest *request) {
    void **slot = zsharp_web_request_context(request);
    WebRequestRuntime *runtime = *slot;
    if (runtime) {
        cleanup_module_cache(&runtime->cache);
        heap_free(&runtime->heap);
        free(runtime);
        *slot = NULL;
    }
}
#endif

static int pump_native_services(RuntimeHeap *heap, RuntimeModuleCache *cache,
    const ZSharpProviderBinding *providers, size_t provider_count,
    int *active, char *error, size_t error_size) {
    size_t s;
    int ok = 1;
    *active = 0;
    if (cache->pumping_services) return 1;
    cache->pumping_services = 1;
#ifdef ZSHARP_NATIVE_WEB
    if (cache->web_server && zsharp_server_running(cache->web_server)) *active = 1;
#endif
    if (cache->headless && cache->multiplayer != NULL) {
        LOCK_MULTIPLAYER();
        zsharp_multiplayer_pump(cache->multiplayer);
        *active |= zsharp_multiplayer_running(cache->multiplayer);
        UNLOCK_MULTIPLAYER();
    }
    for (s = 0; s < cache->speech_count; s++) {
        int speech_active = 0;
        if (!zsharp_speech_poll(cache->speech[s].service, &speech_active,
                                  error, error_size)) {
            cache->pumping_services = 0;
            return 0;
        }
        if (speech_active) *active = 1;
    }
    cache->network_poll = network_tick();
    for (s = 0; s < cache->network_count && ok; s++) {
        RuntimeNetworkService *service = &cache->network[s];
        char *reply = network_bridge(service, "poll", "[]", error, error_size);
        JSRuntime *rt = JS_NewRuntime();
        JSContext *ctx = rt ? JS_NewContext(rt) : NULL;
        JSValue data = JS_UNDEFINED, events = JS_UNDEFINED;
        uint32_t count = 0, e;
        if (!reply || !ctx) { ok = 0; }
        if (ok) {
            JSValue state, length;
            data = JS_ParseJSON(ctx, reply, strlen(reply), "network events");
            if (JS_IsException(data)) { snprintf(error, error_size, "invalid network event response"); ok = 0; }
            state = JS_GetPropertyStr(ctx, data, "active");
            *active |= JS_ToBool(ctx, state) > 0;
            JS_FreeValue(ctx, state);
            events = JS_GetPropertyStr(ctx, data, "events");
            length = JS_GetPropertyStr(ctx, events, "length");
            JS_ToUint32(ctx, &count, length); JS_FreeValue(ctx, length);
            /* A callback can start another operation; re-poll before exiting. */
            *active |= count != 0;
        }
        for (e = 0; ok && e < count && e < 16; e++) {
            JSValue event = JS_GetPropertyUint32(ctx, events, e);
            JSValue target_value = JS_GetPropertyStr(ctx, event, "target");
            JSValue list = JS_GetPropertyStr(ctx, event, "args");
            JSValue length = JS_GetPropertyStr(ctx, list, "length");
            const char *target_text = JS_ToCString(ctx, target_value);
            ZSharpInstruction target = {0}; char storage[2048];
            ZSharpProgram *owner = service->owner;
            ZSharpRoom *room = NULL; ZSharpFunction *function = NULL;
            RuntimeValue args[4] = {{0}}, ignored = {0};
            uint32_t n = 0, a; int returned = 0;
            JS_ToUint32(ctx, &n, length);
            if (!target_text || !zsharp_call_target_decode(target_text, &target, storage, sizeof(storage), error, error_size)) ok = 0;
            if (ok && strcmp(target.call_file, owner->source_name))
                owner = load_project_module(cache, target.call_file, heap, service->root, providers, provider_count, 1, error, error_size);
            if (ok && owner) { room = find_room(owner, target.call_room); function = room ? find_function(room, target.call_function) : NULL; }
            if (ok && (!function || n > 4 || n != function->parameter_count)) {
                snprintf(error, error_size, "network callback has an invalid target or argument count"); ok = 0;
            }
            for (a = 0; ok && a < n; a++) {
                JSValue value = JS_GetPropertyUint32(ctx, list, a);
                const char *text = JS_ToCString(ctx, value);
                args[a].type = JS_IsString(value) ? ZVALUE_TEXT : ZVALUE_NUMBER;
                if (!text || args[a].type != function->parameters[a].type) {
                    snprintf(error, error_size, "network callback argument type mismatch"); ok = 0;
                } else if (args[a].type == ZVALUE_TEXT)
                    args[a].text = heap_add_text(heap, zsharp_copy_text(text, strlen(text)));
                else args[a].number_text = heap_add_text(heap, zsharp_copy_text(text, strlen(text)));
                JS_FreeCString(ctx, text); JS_FreeValue(ctx, value);
            }
            if (ok) ok = execute_function(owner, room, function, NULL, heap, service->root,
                providers, provider_count, cache, 1, args, n, NULL, &ignored, &returned, error, error_size);
            JS_FreeCString(ctx, target_text); JS_FreeValue(ctx, length);
            JS_FreeValue(ctx, list); JS_FreeValue(ctx, target_value); JS_FreeValue(ctx, event);
        }
        if (ctx) { JS_FreeValue(ctx, events); JS_FreeValue(ctx, data); JS_FreeContext(ctx); }
        if (rt) JS_FreeRuntime(rt);
        free(reply);
    }
    for (s = 0; s < cache->service_count && ok; s++) {
        RuntimeNativeService service = cache->services[s];
        ZSharpCEventV1 event = {0};
        int state = service.entry(ZSHARP_C_SERVICE_ACTIVE, &event, error, error_size);
        int available;
        if (state < 0) { ok = 0; break; }
        *active |= state != 0;
        event.target = service.owner->source_name;
        available = service.entry(ZSHARP_C_SERVICE_POLL, &event, error, error_size);
        if (available < 0) { ok = 0; break; }
        if (available > 0) {
            char *target = event.target ? zsharp_copy_text(event.target, strlen(event.target)) : NULL;
            char *room_name, *function_name;
            RuntimeValue *values = NULL, ignored = {0};
            int returned = 0;
            size_t i;
            ZSharpRoom *room = NULL;
            ZSharpFunction *function = NULL;
            if (!target || !(room_name = strchr(target, ':'))) {
                snprintf(error, error_size, "native event has an invalid callback target"); ok = 0;
            } else {
                *room_name++ = 0; function_name = strchr(room_name, ':');
                if (function_name) {
                    *function_name++ = 0;
                    room = find_room(service.owner, room_name);
                    function = room ? find_function(room, function_name) : NULL;
                }
                if (strcmp(target, service.owner->source_name) || !function ||
                    !function->disable_auto_run || event.argument_count != function->parameter_count ||
                    event.argument_count > 64 || (event.argument_count && !event.arguments)) {
                    snprintf(error, error_size, "native event target is not an owned registered declaration"); ok = 0;
                }
            }
            if (ok && event.argument_count) {
                values = (RuntimeValue *)calloc(event.argument_count, sizeof(*values));
                if (!values) { snprintf(error, error_size, "out of memory"); ok = 0; }
            }
            for (i = 0; ok && i < event.argument_count; i++) {
                const ZSharpCValue *argument = &event.arguments[i];
                if (argument->type == ZSHARP_C_TEXT && function->parameters[i].type == ZVALUE_TEXT) {
                    values[i].type = ZVALUE_TEXT;
                    values[i].text = heap_add_text(heap, zsharp_copy_text(argument->text ? argument->text : "", strlen(argument->text ? argument->text : "")));
                    if (!values[i].text) ok = 0;
                } else if (argument->type == ZSHARP_C_NUMBER && function->parameters[i].type == ZVALUE_NUMBER && isfinite(argument->number)) {
                    char buffer[512];
                    snprintf(buffer, sizeof(buffer), "%.17f", argument->number);
                    values[i].type = ZVALUE_NUMBER;
                    values[i].number_text = heap_add_text(heap, zsharp_copy_text(buffer, strlen(buffer)));
                    if (!values[i].number_text) ok = 0;
                } else if (argument->type == ZSHARP_C_STATUS && function->parameters[i].type == ZVALUE_STATUS) {
                    values[i].type = ZVALUE_STATUS; values[i].number = argument->number != 0;
                } else {
                    snprintf(error, error_size, "native callback argument type mismatch"); ok = 0;
                }
            }
            if (ok) ok = execute_function(service.owner, room, function, NULL, heap, service.root,
                providers, provider_count, cache, 1, values, event.argument_count, NULL,
                &ignored, &returned, error, error_size);
            free(values); free(target);
            if (!service.entry(ZSHARP_C_SERVICE_COMPLETE, &event, error, error_size)) ok = 0;
        }
    }
    cache->pumping_services = 0;
    return ok;
}

static int initialize_program_objects(ZSharpProgram *program,
                                      RuntimeHeap *heap,
                                      const char *project_root,
                                      const ZSharpProviderBinding *providers,
                                      size_t provider_count,
                                      RuntimeModuleCache *module_cache,
                                      unsigned depth, char *error,
                                      size_t error_size) {
    size_t room_index;
    for (room_index = 0; room_index < program->room_count; room_index++) {
        ZSharpRoom *room = &program->rooms[room_index];
        size_t f;
        for (f = 0; f < room->function_count; f++) {
            ZSharpFunction *function = &room->functions[f];
            RuntimeValue ignored = {0};
            int returned = 0;
            if (strncmp(function->name, "__zsharp_c_init_", 16) != 0) continue;
            if (!execute_function(program, room, function, NULL, heap, project_root,
                providers, provider_count, module_cache, depth, NULL, 0, NULL,
                &ignored, &returned, error, error_size)) return 0;
        }
    }
    for (room_index = 0; room_index < program->room_count; room_index++) {
        ZSharpRoom *room = &program->rooms[room_index];
        size_t variable_index;
        for (variable_index = 0; variable_index < room->variable_count;
             variable_index++) {
            ZSharpVariable *variable = &room->variables[variable_index];
            if (variable->type == ZVALUE_OBJECT &&
                variable->runtime_object == NULL) {
                variable->runtime_object = create_object(
                    program, room, variable, heap, project_root, providers,
                    provider_count, module_cache, depth, error, error_size);
                if (variable->runtime_object == NULL) {
                    cleanup_program_objects(program);
                    return 0;
                }
            } else if (variable->type == ZVALUE_OBJECT_ARRAY) {
                size_t item_index;
                for (item_index = 0;
                     item_index < variable->object_item_count; item_index++) {
                    ZSharpObjectArrayItem *item =
                        &variable->object_items[item_index];
                    ZSharpVariable temporary;
                    if (item->runtime_object != NULL) continue;
                    memset(&temporary, 0, sizeof(temporary));
                    temporary.type = ZVALUE_OBJECT;
                    temporary.object_type = variable->array_object_type;
                    temporary.constructor_arguments =
                        item->constructor_arguments;
                    temporary.constructor_argument_count =
                        item->constructor_argument_count;
                    item->runtime_object = create_object(
                        program, room, &temporary, heap, project_root, providers,
                        provider_count, module_cache, depth, error,
                        error_size);
                    if (item->runtime_object == NULL) {
                        cleanup_program_objects(program);
                        return 0;
                    }
                }
            }
        }
    }
    for (room_index = 0; room_index < program->room_count; room_index++) {
        ZSharpRoom *room = &program->rooms[room_index];
        ZSharpFunction *initializer = find_function(room, ZSHARP_TEXT_INITIALIZER_NAME);
        RuntimeValue ignored = {0};
        int returned = 0;
        if (initializer != NULL && !execute_function(
                program, room, initializer, NULL, heap, project_root, providers,
                provider_count, module_cache, depth, NULL, 0, NULL, &ignored,
                &returned, error, error_size)) {
            cleanup_program_objects(program);
            return 0;
        }
    }
    return 1;
}

static void cleanup_program_objects(ZSharpProgram *program) {
    size_t room_index;
    for (room_index = 0; room_index < program->room_count; room_index++) {
        ZSharpRoom *room = &program->rooms[room_index];
        size_t variable_index;
        for (variable_index = 0; variable_index < room->variable_count;
             variable_index++) {
            ZSharpVariable *variable = &room->variables[variable_index];
            RuntimeObject *object =
                (RuntimeObject *)variable->runtime_object;
            if (object != NULL) {
                free(object->fields);
                free(object);
                variable->runtime_object = NULL;
            }
            if (variable->type == ZVALUE_OBJECT_ARRAY) {
                size_t item_index;
                for (item_index = 0;
                     item_index < variable->object_item_count; item_index++) {
                    object = (RuntimeObject *)
                        variable->object_items[item_index].runtime_object;
                    if (object != NULL) {
                        free(object->fields);
                        free(object);
                        variable->object_items[item_index].runtime_object =
                            NULL;
                    }
                }
            }
        }
    }
}

static void cleanup_module_cache(RuntimeModuleCache *cache) {
#ifdef ZSHARP_NATIVE_WEB
    zsharp_server_destroy(cache->web_server);
    zsharp_web_data_destroy(cache->web_data);
    if (cache->web_dispatch) {
        free(cache->web_dispatch->root);
        free(cache->web_dispatch);
    }
#endif
    zsharp_multiplayer_destroy(cache->multiplayer);
    interop_vm_free(cache->interop);
    cache->interop = NULL;
    size_t index;
    for (index = 0; index < cache->speech_count; index++) {
        zsharp_speech_destroy(cache->speech[index].service);
        free(cache->speech[index].root);
    }
    free(cache->speech);
    for (index = 0; index < cache->network_count; index++) {
        char ignored[256] = {0};
        free(network_bridge(&cache->network[index], "shutdown", "[]", ignored, sizeof(ignored)));
        free(cache->network[index].root);
    }
    free(cache->network);
    for (index = 0; index < cache->service_count; index++) {
        ZSharpCEventV1 event = {0};
        char ignored[256] = {0};
        cache->services[index].entry(ZSHARP_C_SERVICE_SHUTDOWN, &event, ignored, sizeof(ignored));
        free(cache->services[index].root);
    }
    free(cache->services);
    zsharp_settings_free(&cache->callback_settings);
    for (index = 0; index < cache->module_count; index++) {
        RuntimeModule *module = &cache->modules[index];
        if (module->program != NULL) {
            cleanup_program_objects(module->program);
            zsharp_program_free(module->program);
            free(module->program);
        }
        free(module->source_path);
        free(module->project_root);
    }
    free(cache->modules);
    for (index = 0; index < cache->foreign_scope_count; index++) {
        RuntimeForeignScope *scope = &cache->foreign_scopes[index];
        free(scope->owner_root); free(scope->module); free(scope->resolved_root); free(scope->local_module);
        free(scope->packaged_library);
    }
    free(cache->foreign_scopes);
    zsharp_embedded_interop_free(cache->shared_modules);
#if !defined(__ANDROID__) && !defined(ZSHARP_PLAYER_ONLY)
    zsharp_hardware_free(cache->hardware);
#endif
#ifdef _WIN32
    if (cache->delay_timer) CloseHandle(cache->delay_timer);
#endif
    memset(cache, 0, sizeof(*cache));
}

typedef struct WindowExecutionContext {
    ZSharpProgram *program;
    ZSharpWindowEntry single;
    RuntimeHeap *heap;
    const char *project_root;
    const ZSharpProviderBinding *providers;
    size_t provider_count;
    RuntimeModuleCache *module_cache;
    struct WindowTask **tasks;
    size_t task_count;
    struct WindowRoomState **room_states;
    size_t room_state_count;
    int stopping;
} WindowExecutionContext;

#include "vm_room_state.h"

typedef struct WindowTask {
    WindowExecutionContext *context;
    const ZSharpWindowRuntime *runtime;
    char *source_path;
    char *room_name;
    char *function_name;
    char *event_panel;
    int covered;
    ZSharpProgram *loaded_program;
    WindowRoomState *room_state;
    ZSharpActivePlacement placement;
    _Atomic int finished;
    int failed;
    char error[4096];
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
#endif
} WindowTask;


static char *window_room_source_key(const char *path, char *error,
                                    size_t error_size) {
#ifdef _WIN32
    DWORD size = GetFullPathNameA(path, 0, NULL, NULL);
    DWORD written;
    char *key;
    size_t index;
    if (size == 0) {
        snprintf(error, error_size, "could not resolve window task source");
        return NULL;
    }
    key = (char *)malloc(size);
    if (key == NULL) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    written = GetFullPathNameA(path, size, key, NULL);
    if (written == 0 || written >= size) {
        free(key);
        snprintf(error, error_size, "could not resolve window task source");
        return NULL;
    }
    for (index = 0; key[index] != '\0'; index++)
        if (key[index] == '/') key[index] = '\\';
    return key;
#else
    char *key = realpath(path, NULL);
    if (key == NULL)
        snprintf(error, error_size, "could not resolve window task source");
    return key;
#endif
}

static WindowRoomState *find_or_add_window_room_state(
    WindowExecutionContext *context, const char *source_path,
    const char *room_name, char *error, size_t error_size) {
    size_t index;
    WindowRoomState *state;
    WindowRoomState **resized;
    char *source_key = window_room_source_key(source_path, error, error_size);
    if (source_key == NULL) return NULL;
    for (index = 0; index < context->room_state_count; index++) {
        state = context->room_states[index];
        if (
#ifdef _WIN32
            _stricmp(state->source_path, source_key) == 0 &&
#else
            strcmp(state->source_path, source_key) == 0 &&
#endif
            strcmp(state->room_name, room_name) == 0) {
            free(source_key);
            return state;
        }
    }
    state = (WindowRoomState *)calloc(1, sizeof(*state));
    if (state == NULL) { free(source_key); goto out_of_memory; }
    state->source_path = source_key;
    state->room_name = zsharp_copy_text(room_name, strlen(room_name));
    if (state->source_path == NULL || state->room_name == NULL) {
        free(state->source_path);
        free(state->room_name);
        free(state);
        goto out_of_memory;
    }
#ifdef _WIN32
    InitializeCriticalSection(&state->mutex);
#else
    if (pthread_mutex_init(&state->mutex, NULL) != 0) {
        free(state->source_path);
        free(state->room_name);
        free(state);
        snprintf(error, error_size,
                 "could not initialize Z# window task state");
        return NULL;
    }
#endif
    resized = (WindowRoomState **)realloc(
        context->room_states,
        (context->room_state_count + 1) * sizeof(*context->room_states));
    if (resized == NULL) {
#ifdef _WIN32
        DeleteCriticalSection(&state->mutex);
#else
        pthread_mutex_destroy(&state->mutex);
#endif
        free(state->source_path);
        free(state->room_name);
        free(state);
        goto out_of_memory;
    }
    context->room_states = resized;
    context->room_states[context->room_state_count++] = state;
    return state;

out_of_memory:
    snprintf(error, error_size, "out of memory");
    return NULL;
}


static void cleanup_window_room_states(WindowExecutionContext *context) {
    size_t index;
    for (index = 0; index < context->room_state_count; index++) {
        WindowRoomState *state = context->room_states[index];
        size_t variable_index;
        for (variable_index = 0; variable_index < state->variable_count;
             variable_index++) {
            free(state->variables[variable_index].name);
            free(state->variables[variable_index].text);
        }
        free(state->variables);
#ifdef _WIN32
        DeleteCriticalSection(&state->mutex);
#else
        pthread_mutex_destroy(&state->mutex);
#endif
        free(state->source_path);
        free(state->room_name);
        free(state);
    }
    free(context->room_states);
    context->room_states = NULL;
    context->room_state_count = 0;
}

static int window_task_cancelled(const WindowTask *task) {
    return execution_cancelled(task->runtime, task->placement.script != NULL ? &task->placement : NULL);
}

static void run_window_task(WindowTask *task) {
    ZSharpProgram program;
    ZSharpDiagnostic diagnostic;
    RuntimeHeap heap;
    RuntimeModuleCache module_cache;
    WindowTaskYield yield = {0};
    ZSharpRoom *room;
    ZSharpFunction *function;
    RuntimeValue ignored_return;
    int ignored_did_return = 0;
    char parse_error[512] = {0};
    int initialized = 0;
    int state_locked = 0;
    int ok = 0;
    if (task->runtime != NULL && task->runtime->begin_task != NULL)
        task->runtime->begin_task(task->runtime->state);
    memset(&program, 0, sizeof(program));
    memset(&diagnostic, 0, sizeof(diagnostic));
    memset(&heap, 0, sizeof(heap));
    memset(&module_cache, 0, sizeof(module_cache));
    module_cache.window_runtime = task->runtime;
    if (task->runtime) {
        module_cache.windows = task->context->module_cache->windows;
        module_cache.window_count = task->context->module_cache->window_count;
    }
    module_cache.window_audio_runtime = task->runtime;
    module_cache.window_audio_on_main = task->runtime == NULL &&
        task->context->module_cache->window_audio_on_main;
    if (task->placement.script != NULL) module_cache.placement = &task->placement;
    module_cache.interop_owner = task->context->module_cache;
    if (window_task_cancelled(task)) goto done;
    if (task->loaded_program != NULL) {
        program = *task->loaded_program;
        free(task->loaded_program);
        task->loaded_program = NULL;
    } else if (!load_runtime_module(task->source_path, &program, &diagnostic,
                                   parse_error, sizeof(parse_error))) {
        if (diagnostic.message[0] != '\0') {
            snprintf(task->error, sizeof(task->error), "%s:%u:%u: %s",
                     task->source_path, diagnostic.line, diagnostic.column,
                     diagnostic.message);
        } else {
            snprintf(task->error, sizeof(task->error), "%s",
                     parse_error[0] == '\0' ? "could not load window task"
                                             : parse_error);
        }
        goto done;
    }
    if (!initialize_program_objects(
            &program, &heap, task->context->project_root,
            task->context->providers, task->context->provider_count,
            &module_cache, 1, task->error, sizeof(task->error))) {
        goto done;
    }
    initialized = 1;
    room = find_room(&program, task->room_name);
    function = room == NULL ? NULL : find_function(room, task->function_name);
    if (room == NULL || function == NULL) {
        snprintf(task->error, sizeof(task->error),
                 "window task could not resolve '%s:%s'",
                 task->room_name, task->function_name);
        goto done;
    }
    if (task->room_state != NULL) {
        yield.state = task->room_state;
        yield.room = room;
        yield.state_locked = &state_locked;
        lock_window_room_state(task->room_state);
        state_locked = 1;
        if (!restore_window_room_state(task->room_state, room, NULL, task->error,
                                       sizeof(task->error))) goto done;
        module_cache.window_yield = &yield;
    }
    RuntimeValue event_args[2] = {{.type = ZVALUE_TEXT, .text = task->event_panel},
                                  {.type = ZVALUE_STATUS, .number = task->covered}};
    ok = execute_function(
        &program, room, function, NULL, &heap, task->context->project_root,
        task->context->providers, task->context->provider_count,
        &module_cache, 1, event_args, task->event_panel ? 2 : 0, NULL, &ignored_return,
        &ignored_did_return, task->error, sizeof(task->error));
    while (ok && (module_cache.service_count || module_cache.network_count || module_cache.speech) && !window_task_cancelled(task)) {
        int active = 0;
        if (!pump_native_services(&heap, &module_cache, task->context->providers,
            task->context->provider_count, &active, task->error, sizeof(task->error))) { ok = 0; break; }
        if (!active) break;
        if (!cooperative_window_wait(&module_cache, &heap, "10", task->error,
                                      sizeof(task->error))) { ok = 0; break; }
    }
    if (task->room_state != NULL && (ok || window_task_cancelled(task)) &&
        !save_window_room_state(task->room_state, room, task->error,
                                      sizeof(task->error))) ok = 0;
done:
    if (state_locked) unlock_window_room_state(task->room_state);
    if (window_task_cancelled(task)) ok = 1;
    task->failed = !ok;
    /* The desktop backend closes the application, including sibling windows. */
    if (!ok && task->runtime && task->runtime->request_close)
        task->runtime->request_close(task->runtime->state);
    interop_vm_detach_heap(task->context->module_cache->interop, &heap);
    cleanup_module_cache(&module_cache);
    if (initialized) cleanup_program_objects(&program);
    zsharp_program_free(&program);
    heap_free(&heap);
}

static void execute_window_task(WindowTask *task) {
    const ZSharpWindowRuntime *runtime = task->runtime;
    run_window_task(task);
    atomic_store(&task->finished, 1);
    if (runtime != NULL && runtime->task_finished != NULL)
        runtime->task_finished(runtime->state);
}

#ifdef _WIN32
static DWORD WINAPI window_task_entry(LPVOID data) {
    execute_window_task(data);
    return 0;
}
#else
static void *window_task_entry(void *data) {
    execute_window_task(data);
    return NULL;
}
#endif

static void free_window_task(WindowTask *task) {
    if (task->loaded_program != NULL) {
        zsharp_program_free(task->loaded_program);
        free(task->loaded_program);
    }
    free(task->source_path);
    free(task->room_name);
    free(task->function_name);
    free(task->event_panel);
    free(task);
}

static int start_window_task_instance(WindowExecutionContext *context,
                             const ZSharpWindowRuntime *runtime,
                             const char *source_path, const char *room_name,
                             const char *function_name, const ZSharpActivePlacement *placement,
                             ZSharpProgram *loaded_program,
                             const char *event_panel, int covered,
                             char *error,
                             size_t error_size) {
    WindowTask *task;
    WindowTask **resized;
    if (context->stopping) {
        snprintf(error, error_size, "the window is closing");
        return 0;
    }
    task = (WindowTask *)calloc(1, sizeof(*task));
    if (task == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    task->context = context;
    task->runtime = runtime;
    atomic_init(&task->finished, 0);
    task->source_path = zsharp_copy_text(source_path, strlen(source_path));
    task->room_name = zsharp_copy_text(room_name, strlen(room_name));
    task->function_name = zsharp_copy_text(function_name,
                                           strlen(function_name));
    if (event_panel) {
        size_t n = strlen(event_panel);
        if (n > 7 && !strcmp(event_panel + n - 7, ".zsharp")) n -= 7;
        task->event_panel = zsharp_copy_text(event_panel, n);
        task->covered = covered;
    }
    if (placement != NULL) task->placement = *placement;
    else task->room_state = find_or_add_window_room_state(
        context, source_path, room_name, error, error_size);
    if ((event_panel && !task->event_panel) || task->source_path == NULL || task->room_name == NULL ||
        task->function_name == NULL || (placement == NULL && task->room_state == NULL)) {
        free_window_task(task);
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    if (loaded_program != NULL) {
        task->loaded_program = malloc(sizeof(*task->loaded_program));
        if (task->loaded_program == NULL) {
            free_window_task(task);
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        *task->loaded_program = *loaded_program;
        memset(loaded_program, 0, sizeof(*loaded_program));
    }
    resized = (WindowTask **)realloc(
        context->tasks, (context->task_count + 1) * sizeof(*context->tasks));
    if (resized == NULL) {
        free_window_task(task);
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    context->tasks = resized;
    context->tasks[context->task_count++] = task;
#ifdef _WIN32
    task->thread = CreateThread(NULL, 0, window_task_entry, task, 0, NULL);
    if (task->thread == NULL) {
#else
    if (pthread_create(&task->thread, NULL, window_task_entry, task) != 0) {
#endif
        context->task_count--;
        free_window_task(task);
        snprintf(error, error_size, "could not start a Z# runtime task");
        return 0;
    }
    return 1;
}

static int start_window_task(WindowExecutionContext *context,
                             const ZSharpWindowRuntime *runtime,
                             const char *source_path, const char *room_name,
                             const char *function_name, char *error,
                             size_t error_size) {
    return start_window_task_instance(context, runtime, source_path, room_name,
                                      function_name, NULL, NULL, NULL, 0, error, error_size);
}

static void join_window_task(WindowTask *task) {
#ifdef _WIN32
    WaitForSingleObject(task->thread, INFINITE);
    CloseHandle(task->thread);
#else
    pthread_join(task->thread, NULL);
#endif
}

static void reap_window_tasks(WindowExecutionContext *context) {
    size_t remaining = 0;
    for (size_t index = 0; index < context->task_count; index++) {
        WindowTask *task = context->tasks[index];
        /* Keep failures for ordered reporting at shutdown. An active placement
         * keeps its entry even after Start returns so it starts only once. */
        if (atomic_load(&task->finished) && !task->failed &&
            (task->placement.script == NULL || window_task_cancelled(task))) {
            join_window_task(task);
            free_window_task(task);
        } else {
            context->tasks[remaining++] = task;
        }
    }
    context->task_count = remaining;
    if (remaining == 0) {
        free(context->tasks);
        context->tasks = NULL;
    }
}

static int execute_project_shutdowns(WindowExecutionContext *context,
                                    char *error, size_t error_size);

static int stop_window_tasks(WindowExecutionContext *context, char *error,
                             size_t error_size) {
    size_t index;
    int ok = 1;
    context->stopping = 1;
    desktop_events_stop(context->module_cache->desktop_events);
    for (index = 0; index < context->task_count; index++) {
        WindowTask *task = context->tasks[index];
        join_window_task(task);
        if (ok && task->failed) {
            snprintf(error, error_size, "%s",
                     task->error[0] == '\0' ? "a Z# runtime task failed"
                                             : task->error);
            ok = 0;
        }
        free_window_task(task);
    }
    free(context->tasks);
    context->tasks = NULL;
    context->task_count = 0;
    {
        char shutdown_error[512] = {0};
        if (!execute_project_shutdowns(context, shutdown_error,
                                      sizeof(shutdown_error))) {
            if (ok) snprintf(error, error_size, "%s", shutdown_error);
            ok = 0;
        }
    }
    cleanup_window_room_states(context);
    return ok;
}

/* Cleanup runs serially after all normal tasks have stopped. No cancelled
 * window runtime is supplied: cleanup must not interact with closing UI. */
static int execute_project_shutdowns(WindowExecutionContext *context,
                                    char *error, size_t error_size) {
    ZSharpSourceList sources;
    size_t i;
    int ok = 1;
    const char *disabled = getenv("ZSHARP_DISABLE_PROJECT_STARTS");
    if (disabled != NULL) return 1;
    if (!zsharp_project_list_sources(context->project_root, &sources,
                                     error, error_size)) return 0;
    for (i = 0; i < sources.count; i++) {
        ZSharpProgram program;
        ZSharpDiagnostic diagnostic;
        char hook_error[512] = {0};
        size_t r, f;
        memset(&program, 0, sizeof(program));
        memset(&diagnostic, 0, sizeof(diagnostic));
        if (!load_runtime_module(sources.items[i], &program, &diagnostic,
                                      hook_error, sizeof(hook_error))) {
            if (ok) snprintf(error, error_size, "%s", hook_error);
            ok = 0;
            zsharp_program_free(&program);
            continue;
        }
        if (is_placement_script(&program)) {
            zsharp_program_free(&program);
            continue;
        }
        for (r = 0; r < program.room_count; r++) {
            ZSharpRoom *room = &program.rooms[r];
            for (f = 0; f < room->function_count; f++) {
                ZSharpFunction *function = &room->functions[f];
                WindowTask task;
                if (strcmp(function->name, "Shutdown") != 0 ||
                    function->disable_auto_run) continue;
                memset(&task, 0, sizeof(task));
                task.context = context;
                task.source_path = sources.items[i];
                task.room_name = room->qualified_name == NULL
                    ? room->name : room->qualified_name;
                task.function_name = function->name;
                task.room_state = find_or_add_window_room_state(
                    context, task.source_path, task.room_name,
                    hook_error, sizeof(hook_error));
                if (task.room_state != NULL) run_window_task(&task);
                if (task.room_state == NULL || task.failed) {
                    if (ok) snprintf(error, error_size, "%s",
                        task.failed ? task.error : hook_error);
                    ok = 0;
                }
            }
        }
        zsharp_program_free(&program);
    }
    zsharp_project_source_list_free(&sources);
    return ok;
}

static int split_window_target(const char *target, char **storage,
                               char **parts, size_t *count_output) {
    char *copy = zsharp_copy_text(target, strlen(target));
    char *cursor;
    size_t count = 1;
    if (copy == NULL) return 0;
    parts[0] = copy;
    for (cursor = copy; *cursor != '\0'; cursor++) {
        if (*cursor == ':') {
            *cursor = '\0';
            if (count == 4 || cursor[1] == '\0') {
                free(copy);
                return 0;
            }
            parts[count++] = cursor + 1;
        }
    }
    if (count != 3 && count != 4) {
        free(copy);
        return 0;
    }
    *storage = copy;
    *count_output = count;
    return 1;
}

static int needs_startup_module(const ZSharpProgram *program) {
    if (is_placement_script(program)) return 0;
    for (size_t r = 0; r < program->room_count; r++) {
        const ZSharpRoom *room = &program->rooms[r];
        for (size_t v = 0; v < room->variable_count; v++) {
            ZSharpValueType type = room->variables[v].type;
            if (type == ZVALUE_OBJECT || type == ZVALUE_OBJECT_ARRAY) return 1;
        }
        for (size_t f = 0; f < room->function_count; f++) {
            const char *name = room->functions[f].name;
            if (strcmp(name, ZSHARP_TEXT_INITIALIZER_NAME) == 0 ||
                strncmp(name, "__zsharp_c_init_", 16) == 0) return 1;
        }
    }
    return 0;
}

static ZSharpProgram *load_window_discovery_program(WindowExecutionContext *context,
                                                     const char *source_path,
                                                     ZSharpProgram *discovery,
                                                     char *error, size_t error_size) {
    ZSharpProgram *program = find_project_module(context->module_cache, source_path);
    char *owned_path;
    if (program != NULL) return program;
    if (!read_runtime_module(source_path, discovery, error, error_size)) return NULL;
    /* Callback workers load their own executable code and preserve room fields
     * separately. Only retain startup modules whose initialization may produce
     * application-owned state or side effects. */
    if (!needs_startup_module(discovery)) return discovery;
    owned_path = zsharp_copy_text(source_path, strlen(source_path));
    if (owned_path == NULL) {
        snprintf(error, error_size, "out of memory");
        return NULL;
    }
    return load_project_module_path(context->module_cache, owned_path, context->heap,
        context->project_root, context->providers, context->provider_count, 1,
        discovery, error, error_size);
}

static int execute_project_starts(WindowExecutionContext *context,
                                  const ZSharpWindowRuntime *runtime,
                                  char *error, size_t error_size) {
    ZSharpSourceList sources;
    size_t source_index;
    int ok = 1;
    if (!zsharp_project_list_sources(context->project_root, &sources,
                                     error, error_size)) return 0;
    for (source_index = 0; ok && source_index < sources.count;
         source_index++) {
        const char *source_path = sources.items[source_index];
        ZSharpProgram discovery = {0};
        ZSharpProgram *program = load_window_discovery_program(
            context, source_path, &discovery, error, error_size);
        if (program == NULL) {
            ok = 0;
        } else if (program->script_type != ZSCRIPT_WINDOW && !is_placement_script(program)) {
            for (size_t r = 0; ok && r < program->room_count; r++) {
                const ZSharpRoom *room = &program->rooms[r];
                for (size_t f = 0; f < room->function_count; f++) {
                    const ZSharpFunction *function = &room->functions[f];
                    if (strcmp(function->name, "Start") != 0 ||
                        function->disable_auto_run || function->parameter_count != 0) continue;
                    if (!start_window_task(context, runtime, source_path,
                            room->qualified_name == NULL ? room->name : room->qualified_name,
                            function->name, error, error_size)) {
                        ok = 0;
                        break;
                    }
                }
            }
        }
        zsharp_program_free(&discovery);
    }
    zsharp_project_source_list_free(&sources);
    return ok;
}

static int same_placement(const ZSharpActivePlacement *left, const ZSharpActivePlacement *right) {
    return left->script == right->script && left->object_index == right->object_index &&
           left->scene_generation == right->scene_generation &&
           left->placement_generation == right->placement_generation;
}

static int start_placement(WindowExecutionContext *context, const ZSharpWindowRuntime *runtime,
                           const ZSharpActivePlacement *placement, char *error, size_t error_size) {
    const ZSharpPlacementScript *attachment = placement->script;
    ZSharpProgram **programs = calloc(attachment->source_count, sizeof(*programs));
    size_t source_index;
    int ok = 0;
    if (programs == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    for (source_index = 0; source_index < attachment->source_count; source_index++) {
        const char *path = attachment->sources[source_index].script;
        char *source_path = zsharp_copy_text(path, strlen(path));
        if (source_path == NULL) {
            snprintf(error, error_size, "out of memory");
            goto done;
        }
        programs[source_index] = load_project_module_path(context->module_cache, source_path, context->heap,
            context->project_root, context->providers, context->provider_count, 1,
            NULL, error, error_size);
        if (programs[source_index] == NULL) goto done;
    }
    if (!zsharp_project_validate_placement_scripts(attachment, programs, error, error_size)) goto done;
    for (source_index = 0; source_index < attachment->source_count; source_index++) {
        ZSharpProgram *program = programs[source_index];
        size_t room_index;
        for (room_index = 0; room_index < program->room_count; room_index++) {
            ZSharpRoom *room = &program->rooms[room_index];
            ZSharpFunction *start;
            if (room->attribute_field_count == 0) continue;
            start = find_function(room, "Start");
            if (start == NULL || start->disable_auto_run || start->parameter_count != 0) continue;
            if (!start_window_task_instance(context, runtime, attachment->sources[source_index].script,
                room->qualified_name != NULL ? room->qualified_name : room->name,
                start->name, placement, NULL, NULL, 0, error, error_size)) goto done;
        }
    }
    ok = 1;
done:
    free(programs);
    return ok;
}

static int execute_placement_starts(WindowExecutionContext *context,
                                    const ZSharpWindowRuntime *runtime,
                                    char *error, size_t error_size) {
    ZSharpActivePlacement *items = NULL;
    size_t count = 0, index = 0;
    int ok = 1;
    while (index < context->task_count) {
        WindowTask *task = context->tasks[index];
        if (task->placement.script != NULL && atomic_load(&task->finished) &&
            window_task_cancelled(task)) {
            join_window_task(task);
            if (task->failed) {
                snprintf(error, error_size, "%s", task->error);
                ok = 0;
            }
            free_window_task(task);
            context->tasks[index] = context->tasks[--context->task_count];
        } else index++;
    }
    if (!ok || !runtime->active_placements(runtime->state, &items, &count, error, error_size))
        return 0;
    for (index = 0; ok && index < count; index++) {
        const ZSharpActivePlacement *placement = &items[index];
        size_t task_index;
        for (task_index = 0; task_index < context->task_count; task_index++)
            if (same_placement(&context->tasks[task_index]->placement, placement)) break;
        if (task_index != context->task_count ||
            !runtime->placement_active(runtime->state, placement)) continue;
        ok = start_placement(context, runtime, placement, error, error_size);
    }
    free(items);
    return ok;
}

static int execute_window_callback(void *user_data, const char *target,
                                   const ZSharpWindowRuntime *runtime,
                                   char *error, size_t error_size) {
    WindowExecutionContext *context = (WindowExecutionContext *)user_data;
    if (!context->module_cache->window_count && context->program->script_type == ZSCRIPT_WINDOW &&
        runtime && runtime->window_command) {
        /* The single-window backend (including applications without AlsoOpen)
         * supplies the runtime on its first callback. */
        context->single.runtime = runtime;
        context->module_cache->windows = &context->single;
        context->module_cache->window_count = 1;
    }
    char *storage = NULL;
    char *source_path = NULL;
    char *parts[4] = {0};
    size_t count = 0;
    const char *file;
    const char *room_name;
    const char *function_name;
    ZSharpProgram discovery = {0};
    ZSharpProgram *target_program;
    ZSharpRoom *room;
    ZSharpFunction *function;
    int ok;
    reap_window_tasks(context);
    char event_target[DESKTOP_TARGET_SIZE];
    const char *event_panel = NULL;
    int covered = !strcmp(target, ZSHARP_WINDOW_FULLSCREEN_ON);
    int coverage = covered || !strcmp(target, ZSHARP_WINDOW_FULLSCREEN_OFF);
    if (coverage || !strcmp(target, ZSHARP_WINDOW_TASKS_REAP)) {
        if (!desktop_take_event(context->module_cache->desktop_events, runtime, coverage, event_target))
            return 1;
        if (coverage) {
            for (size_t i = 0; i < context->module_cache->window_count; ++i) {
                const ZSharpWindowEntry *entry = &context->module_cache->windows[i];
                if (entry->runtime != runtime) continue;
                event_panel = entry->program->source_name;
                for (const char *p = event_panel; p && *p; ++p)
                    if (*p == '/' || *p == '\\') event_panel = p + 1;
                break;
            }
            if (!event_panel) return 1;
        }
        target = event_target;
    }
    if (strcmp(target, ZSHARP_WINDOW_PROJECT_STARTS) == 0) {
        return execute_project_starts(context, runtime, error, error_size);
    }
    if (strcmp(target, ZSHARP_WINDOW_PLACEMENT_STARTS) == 0) {
        return execute_placement_starts(context, runtime, error, error_size);
    }
    if (strcmp(target, ZSHARP_WINDOW_TASKS_STOP) == 0) {
        return stop_window_tasks(context, error, error_size);
    }
    if (!split_window_target(target, &storage, parts, &count)) {
        snprintf(error, error_size, "invalid window callback '%s'", target);
        return 0;
    }
    if (count == 4 &&
        (context->program->project_id == NULL ||
         strcmp(parts[0], context->program->project_id) != 0)) {
        const ZSharpProviderBinding *binding = find_provider(
            context->providers, context->provider_count, parts[0]);
        if (binding == NULL || binding->provider->call_function == NULL) {
            snprintf(error, error_size,
                     "external callback project '%s' has no function "
                     "provider", parts[0]);
            free(storage);
            return 0;
        }
        ok = binding->provider->call_function(
            binding->provider->user_data, parts[1], parts[2], parts[3],
            error, error_size);
        free(storage);
        return ok;
    }
    file = parts[count - 3];
    room_name = parts[count - 2];
    function_name = parts[count - 1];
    ok = 0;
    if (!zsharp_project_find_source(context->project_root, file, &source_path,
                                    error, error_size)) goto local_done;
    target_program = load_window_discovery_program(context, source_path,
        &discovery, error, error_size);
    if (target_program == NULL) goto local_done;
    room = find_room(target_program, room_name);
    function = room == NULL ? NULL : find_function(room, function_name);
    if (room == NULL || function == NULL) {
        snprintf(error, error_size,
                 "window callback could not resolve '%s'", target);
        goto local_done;
    }
    if (function->parameter_count != (coverage ? 2u : 0u)) {
        snprintf(error, error_size,
                 "window callback '%s' expects %s", target,
                 coverage ? "[text Panel, status CoveredNow]" : "no arguments");
        goto local_done;
    }
    ok = start_window_task_instance(context, runtime, source_path,
        room->qualified_name == NULL ? room->name : room->qualified_name,
        function->name, NULL, target_program == &discovery ? &discovery : NULL,
        event_panel, covered, error, error_size);
local_done:
    zsharp_program_free(&discovery);
    free(source_path);
    free(storage);
    return ok;
}

static int is_startup_window(const ZSharpProgram *program, const char *startup) {
    if (!startup) return 0;
    if (program->source_path && *program->source_path) {
#ifdef _WIN32
        return !_stricmp(program->source_path, startup);
#else
        return !strcmp(program->source_path, startup);
#endif
    }
    /* Older bytecode may only contain the file stem. */
    const char *file = strrchr(startup, '/');
    file = file ? file + 1 : startup;
    size_t length = strlen(file), suffix = strlen(ZSHARP_SOURCE_EXTENSION);
    return length > suffix && window_stem_matches(program->source_name, file, length - suffix);
}

static int run_desktop_windows(WindowExecutionContext *context, const ZSharpSettings *settings,
                               char *error, size_t error_size) {
    ZSharpProgram *program = context->program;
    const char *root = context->project_root;
    context->single = (ZSharpWindowEntry){.program = program};
    if (!zsharp_window_styles_apply(program, root, error, error_size)) return 0;
    /* Opening a different script (e.g. Uninstall) must not launch the dock. */
    if (!settings->window_also_open_count || !is_startup_window(program, settings->window_startup))
        return zsharp_window_run(program, root, execute_window_callback, context, error, error_size);
#if defined(__ANDROID__) || defined(ZSHARP_PLAYER_ONLY)
    snprintf(error, error_size, "Window AlsoOpen requires a native desktop runtime");
    return 0;
#else
    int ok = 0;
    size_t count = settings->window_also_open_count + 1;
    ZSharpWindowEntry *entries = calloc(count, sizeof(*entries));
    if (!entries) { snprintf(error, error_size, "out of memory"); goto done; }
    entries[0].program = program;
    for (size_t i = 1; i < count; ++i) {
        const char *file = settings->window_also_open[i - 1];
        size_t size = strlen(root) + strlen(file) + 2;
        char *path = malloc(size);
        ZSharpProgram *other = entries[i].program = calloc(1, sizeof(*other));
        if (!path || !other) {
            free(path);
            snprintf(error, error_size, "out of memory");
            goto done;
        }
        snprintf(path, size, "%s/%s", root, file);
        int loaded = read_runtime_module(path, other, error, error_size);
        free(path);
        if (!loaded) goto done;
        if (other->script_type != ZSCRIPT_WINDOW || !other->has_window) {
            snprintf(error, error_size, "Window AlsoOpen '%s' must be a window script", file);
            goto done;
        }
        if (!zsharp_project_validate(other, settings, root, error, error_size) ||
            !zsharp_window_styles_apply(other, root, error, error_size)) goto done;
        if (!other->project_id) {
            other->project_id = zsharp_copy_text(settings->project_id, strlen(settings->project_id));
            if (!other->project_id) { snprintf(error, error_size, "out of memory"); goto done; }
        }
    }
    context->module_cache->windows = entries;
    context->module_cache->window_count = count;
    ok = zsharp_window_run_group(entries, count, root, execute_window_callback,
                                 context, error, error_size);
    context->module_cache->windows = NULL;
    context->module_cache->window_count = 0;
done:
    for (size_t i = 1; entries && i < count; ++i) {
        if (entries[i].program) zsharp_program_free(entries[i].program);
        free(entries[i].program);
    }
    free(entries);
    return ok;
#endif
}

static int run_with_providers(
    ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    int headless, ZSharpConsole *console, char *error, size_t error_size) {
    size_t room_index;
    RuntimeHeap heap;
    RuntimeModuleCache module_cache;
    int ok = 1;
    if (is_mod_script(program)) {
        snprintf(error, error_size, "mod definitions and submissions run through Mod.run");
        return 0;
    }
    ZSharpSettings host_settings = {0};
    if (project_root && *project_root) {
        ZSharpDiagnostic diagnostic = {0};
        char ignored[512] = {0};
        if (zsharp_settings_load(project_root, &host_settings, &diagnostic, ignored, sizeof(ignored))) {
            int allowed = zsharp_settings_host_allowed(&host_settings, error, error_size);
            if (!allowed || program->script_type != ZSCRIPT_WINDOW || !host_settings.window_also_open_count)
                zsharp_settings_free(&host_settings);
            if (!allowed) return 0;
        }
    }
    memset(&heap, 0, sizeof(heap));
    memset(&module_cache, 0, sizeof(module_cache));
    module_cache.headless = headless;
    module_cache.console = console;
    module_cache.window_audio_on_main = console != NULL;
#ifdef _WIN32
    if (program->script_type == ZSCRIPT_WINDOW) module_cache.window_audio_on_main = 1;
#endif
    if (program->script_type == ZSCRIPT_NORMAL && is_placement_script(program)) {
        snprintf(error, error_size, "placement scripts run when attached to a game scene object");
        return 0;
    }
    if (!is_placement_script(program) && !initialize_program_objects(program, &heap, project_root, providers,
                                    provider_count, &module_cache, 1, error,
                                    error_size)) {
        zsharp_settings_free(&host_settings);
        cleanup_module_cache(&module_cache);
        heap_free(&heap);
        return 0;
    }
    if (program->script_type == ZSCRIPT_WINDOW ||
        program->script_type == ZSCRIPT_GAME ||
        program->script_type == ZSCRIPT_LEGACY_GAME) {
        WindowExecutionContext context;
        context.program = program;
        context.heap = &heap;
        context.project_root = project_root;
        context.providers = providers;
        context.provider_count = provider_count;
        context.module_cache = &module_cache;
        context.tasks = NULL;
        context.task_count = 0;
        context.room_states = NULL;
        context.room_state_count = 0;
        context.stopping = 0;
        /* Worker/module state belongs to the application, not one short-lived
         * button callback or Start task. Publish its owner before tasks start. */
        if (!interop_state(&module_cache, error, error_size)) { ok = 0; goto done; }
        if (program->script_type == ZSCRIPT_WINDOW) {
            DesktopEvents events = {0};
            module_cache.desktop_events = &events;
            ok = run_desktop_windows(&context, &host_settings, error, error_size);
            desktop_events_destroy(&events);
            module_cache.desktop_events = NULL;
        } else {
            ok = zsharp_game_run(
                program->project_id == NULL ? "Z#" : program->project_id,
                project_root,
                execute_window_callback, &context, error, error_size);
        }
        goto done;
    }
    for (room_index = 0; room_index < program->room_count; room_index++) {
        ZSharpRoom *room = &program->rooms[room_index];
        size_t function_index;
        for (function_index = 0; function_index < room->function_count;
             function_index++) {
            ZSharpFunction *function = &room->functions[function_index];
            if (strcmp(function->name, "Start") == 0 &&
                !function->disable_auto_run && function->parameter_count == 0) {
                RuntimeValue ignored_return;
                int ignored_did_return = 0;
                if (!execute_function(program, room, function, NULL, &heap,
                                      project_root, providers, provider_count,
                                      &module_cache, 1, NULL, 0, NULL,
                                      &ignored_return,
                                      &ignored_did_return, error, error_size)) {
                    ok = 0;
                    goto done;
                }
                if (console && console->exit_requests) goto done;
            }
        }
    }
    while (ok && !(console && console->exit_requests) &&
           (module_cache.service_count || module_cache.network_count || module_cache.speech ||
#ifdef ZSHARP_NATIVE_WEB
                  module_cache.web_server ||
#endif
                  (headless && module_cache.multiplayer))) {
        int active = 0;
        if (!pump_native_services(&heap, &module_cache, providers, provider_count,
                                   &active, error, error_size)) { ok = 0; break; }
        if (!active) break;
        if (!runtime_wait("10", error, error_size)) { ok = 0; break; }
    }
done:
    if (program->script_type != ZSCRIPT_WINDOW &&
        program->script_type != ZSCRIPT_GAME &&
        program->script_type != ZSCRIPT_LEGACY_GAME) {
        for (room_index = 0; room_index < program->room_count; room_index++) {
            ZSharpRoom *room = &program->rooms[room_index];
            size_t f;
            for (f = 0; f < room->function_count; f++) {
                ZSharpFunction *function = &room->functions[f];
                RuntimeValue ignored_return;
                int ignored_did_return = 0;
                char shutdown_error[512] = {0};
                if (strcmp(function->name, "Shutdown") != 0 ||
                    function->disable_auto_run) continue;
                if (!execute_function(program, room, function, NULL, &heap,
                        project_root, providers, provider_count, &module_cache,
                        1, NULL, 0, NULL, &ignored_return, &ignored_did_return,
                        shutdown_error, sizeof(shutdown_error))) {
                    if (ok) snprintf(error, error_size, "%s", shutdown_error);
                    ok = 0;
                }
            }
        }
    }
    zsharp_settings_free(&host_settings);
    cleanup_module_cache(&module_cache);
    cleanup_program_objects(program);
    heap_free(&heap);
    return ok;
}

int zsharp_vm_run_console(ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    ZSharpConsole *console, char *error, size_t error_size) {
    if (!console || program->script_type != ZSCRIPT_NORMAL) {
        snprintf(error, error_size, "console startup requires a normal Z# script");
        return 0;
    }
    console->exit_requests = 0;
    console->exit_code = 0;
    return run_with_providers(program, project_root, providers, provider_count,
                              0, console, error, error_size);
}

int zsharp_vm_run_with_providers(
    ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    char *error, size_t error_size) {
    return run_with_providers(program, project_root, providers, provider_count, 0, NULL, error, error_size);
}

int zsharp_vm_run_headless_with_providers(
    ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    char *error, size_t error_size) {
    if (program->script_type != ZSCRIPT_NORMAL) {
        snprintf(error, error_size, "headless mode requires a normal Z# script");
        return 0;
    }
    return run_with_providers(program, project_root, providers, provider_count, 1, NULL, error, error_size);
}

int zsharp_vm_run(ZSharpProgram *program, const char *project_root,
                  char *error, size_t error_size) {
    return zsharp_vm_run_with_providers(program, project_root, NULL, 0, error,
                                        error_size);
}

/* Standalone calls deliberately share the existing interop value codec, but
 * cannot accept process-local capabilities or return live VM objects. */
static int standalone_wire_value(JSContext *js, JSValueConst wire,
                                 unsigned depth, char *error, size_t size) {
    JSValue record = JS_UNDEFINED, tag = JS_UNDEFINED;
    JSPropertyEnum *properties = NULL;
    uint32_t count = 0, index;
    int ok = 0;
    if (depth > 32) {
        snprintf(error, size, "standalone call values exceed maximum depth 32");
        return 0;
    }
    if (!JS_IsObject(wire)) return 1; /* Scalar checks belong to the codec. */
    if (JS_IsArray(wire)) {
        JSValue length = JS_GetPropertyStr(js, wire, "length");
        JS_ToUint32(js, &count, length);
        JS_FreeValue(js, length);
        if (count > 65536) goto invalid;
        for (index = 0; index < count; index++) {
            JSValue item = JS_GetPropertyUint32(js, wire, index);
            ok = standalone_wire_value(js, item, depth + 1, error, size);
            JS_FreeValue(js, item);
            if (!ok) return 0;
        }
        return 1;
    }
    tag = JS_GetPropertyStr(js, wire, "$ref");
    if (!JS_IsUndefined(tag)) goto handle;
    JS_FreeValue(js, tag);
    tag = JS_GetPropertyStr(js, wire, "$zref");
    if (!JS_IsUndefined(tag)) goto handle;
    JS_FreeValue(js, tag); tag = JS_UNDEFINED;
    if (JS_GetOwnPropertyNames(js, &properties, &count, wire,
                              JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0 || count != 1)
        goto invalid;
    JS_FreePropertyEnum(js, properties, count); properties = NULL; count = 0;
    tag = JS_GetPropertyStr(js, wire, "$number");
    if (JS_IsString(tag)) { ok = 1; goto done; }
    JS_FreeValue(js, tag); tag = JS_UNDEFINED;
    record = JS_GetPropertyStr(js, wire, "$record");
    if (!JS_IsObject(record) || JS_IsArray(record) ||
        JS_GetOwnPropertyNames(js, &properties, &count, record,
                              JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0 || count > 65536)
        goto invalid;
    for (index = 0; index < count; index++) {
        JSValue key = JS_AtomToString(js, properties[index].atom);
        size_t length = 0;
        const char *name = JS_ToCStringLen(js, &length, key);
        JSValue item = JS_GetProperty(js, record, properties[index].atom);
        int valid_name = name && !memchr(name, 0, length);
        if (name) JS_FreeCString(js, name);
        JS_FreeValue(js, key);
        ok = valid_name && standalone_wire_value(js, item, depth + 1, error, size);
        JS_FreeValue(js, item);
        if (!ok) {
            if (!valid_name) snprintf(error, size, "standalone record keys cannot contain NUL bytes");
            goto done;
        }
    }
    ok = 1;
    goto done;
handle:
    snprintf(error, size, "standalone calls cannot accept live $ref or $zref object handles");
    goto done;
invalid:
    snprintf(error, size, "standalone values require exact $number/$record tags and bounded arrays/records");
done:
    if (properties) JS_FreePropertyEnum(js, properties, count);
    JS_FreeValue(js, tag); JS_FreeValue(js, record);
    return ok;
}

static int standalone_result_value(const RuntimeValue *value, unsigned depth,
                                   char *error, size_t size) {
    size_t index;
    if (depth > 32) {
        snprintf(error, size, "standalone result exceeds maximum depth 32 or contains a cycle");
        return 0;
    }
    if (value->type == ZVALUE_OBJECT && value->object) {
        RuntimeObject *object = value->object;
        if (object->room || object->foreign_language) {
            snprintf(error, size,
                     "standalone calls cannot return live Z# or foreign objects; return a scalar, array or record instead");
            return 0;
        }
        if (object->field_count > 65536) {
            snprintf(error, size, "standalone result records accept at most 65536 fields");
            return 0;
        }
        for (index = 0; index < object->field_count; index++) {
            RuntimeValue field = runtime_field_value(&object->fields[index]);
            if (!standalone_result_value(&field, depth + 1, error, size)) return 0;
        }
    } else if ((value->type == ZVALUE_OBJECT_ARRAY || value->type == ZVALUE_TEXT_ARRAY ||
                value->type == ZVALUE_NUMBER_ARRAY) && value->array) {
        size_t count = value->type == ZVALUE_OBJECT_ARRAY ? value->array->object_item_count :
            value->type == ZVALUE_TEXT_ARRAY ? value->array->text_item_count : value->array->number_item_count;
        if (count > 65536) {
            snprintf(error, size, "standalone result arrays accept at most 65536 elements");
            return 0;
        }
        if (value->type != ZVALUE_OBJECT_ARRAY) return 1;
        for (index = 0; index < value->array->object_item_count; index++) {
            RuntimeValue item = {0};
            item.type = ZVALUE_OBJECT;
            item.object = value->array->object_items[index].runtime_object;
            if (!standalone_result_value(&item, depth + 1, error, size)) return 0;
        }
    }
    return 1;
}

int zsharp_vm_call_with_providers(
    ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    const char *room_name, const char *function_name, const char *args_json,
    char **result_json, char *error, size_t error_size) {
    RuntimeHeap heap = {0};
    RuntimeModuleCache cache = {0};
    InteropVMFrame frame = {0};
    InteropDispatch dispatch = {0};
    RuntimeValue *arguments = NULL, result = {0};
    JSRuntime *runtime = NULL;
    JSContext *js = NULL;
    JSValue wire = JS_UNDEFINED, returned = JS_UNDEFINED;
    ZSharpRoom *room;
    ZSharpFunction *function;
    uint32_t count = 0, index;
    char fallback_error[512] = {0};
    int ok = 0, did_return = 0, initialized = 0;
    if (!error || !error_size) { error = fallback_error; error_size = sizeof(fallback_error); }
    error[0] = '\0';
    if (result_json) *result_json = NULL;
    if (!program || !room_name || !*room_name || !function_name || !*function_name ||
        !args_json || !result_json || (provider_count && !providers)) {
        snprintf(error, error_size, "standalone call requires a program, room, function and JSON arguments");
        return 0;
    }
    room = find_room(program, room_name);
    function = room ? find_function(room, function_name) : NULL;
    if (!room || !function) {
        snprintf(error, error_size, "standalone call could not resolve '%s:%s'", room_name, function_name);
        return 0;
    }
    if (room->is_mod || program->script_type == ZSCRIPT_MOD_DEFINITION ||
        room->visibility != ZVISIBILITY_NOTICED || !function->is_public) {
        snprintf(error, error_size, "standalone call requires a noticed room and a noticed brain/function");
        return 0;
    }
    if (strlen(args_json) > 1024u * 1024u) {
        snprintf(error, error_size, "standalone call arguments exceed 1 MiB");
        return 0;
    }
    if (!project_root || !*project_root) project_root = ".";
    {
        ZSharpSettings settings;
        ZSharpDiagnostic diagnostic;
        char ignored[512] = {0};
        if (zsharp_settings_load(project_root, &settings, &diagnostic, ignored, sizeof(ignored))) {
            int allowed = zsharp_settings_host_allowed(&settings, error, error_size);
            zsharp_settings_free(&settings);
            if (!allowed) return 0;
        }
    }
    runtime = JS_NewRuntime();
    if (!runtime) { snprintf(error, error_size, "out of memory"); goto done; }
    JS_SetMemoryLimit(runtime, 32u * 1024u * 1024u);
    JS_SetMaxStackSize(runtime, 1024u * 1024u);
    js = JS_NewContext(runtime);
    if (!js) { snprintf(error, error_size, "out of memory"); goto done; }
    wire = JS_ParseJSON(js, args_json, strlen(args_json), "<standalone call arguments>");
    if (!JS_IsArray(wire)) {
        snprintf(error, error_size, "standalone call arguments must be a valid JSON array"); goto done;
    }
    {
        JSValue length = JS_GetPropertyStr(js, wire, "length");
        JS_ToUint32(js, &count, length); JS_FreeValue(js, length);
    }
    if (count > 1024) { snprintf(error, error_size, "standalone calls accept at most 1024 arguments"); goto done; }
    if (count != function->parameter_count) {
        snprintf(error, error_size, "function '%s' expects %zu argument(s), but received %u",
                 function->name, function->parameter_count, count); goto done;
    }
    arguments = (RuntimeValue *)calloc(count ? count : 1, sizeof(*arguments));
    if (!arguments) { snprintf(error, error_size, "out of memory"); goto done; }
    frame.program = program; frame.room = room; frame.heap = &heap;
    frame.root = project_root; frame.providers = providers; frame.provider_count = provider_count;
    frame.cache = &cache; frame.depth = 1;
    dispatch.frame = &frame; dispatch.language = "standalone"; dispatch.module = "<one-shot>";
    dispatch.state = interop_state(&cache, error, error_size);
    if (!dispatch.state) goto done;
    for (index = 0; index < count; index++) {
        JSValue item = JS_GetPropertyUint32(js, wire, index);
        int decoded = standalone_wire_value(js, item, 0, error, error_size) &&
            interop_from_wire(js, &dispatch, item, &arguments[index], 0, error, error_size);
        JS_FreeValue(js, item);
        if (!decoded) goto done;
    }
    initialized = 1;
    if (!initialize_program_objects(program, &heap, project_root, providers,
                                    provider_count, &cache, 1, error, error_size)) goto done;
    if (!execute_function(program, room, function, NULL, &heap, project_root,
                           providers, provider_count, &cache, 1, arguments, count,
                           NULL, &result, &did_return, error, error_size)) goto done;
    if (!did_return) result.type = ZVALUE_NULL;
    if (!standalone_result_value(&result, 0, error, error_size)) goto done;
    returned = interop_to_wire(js, &dispatch, &result, 0, error, error_size);
    if (JS_IsException(returned) || JS_HasException(js)) goto done;
    *result_json = interop_json_string(js, returned);
    if (!*result_json) { snprintf(error, error_size, "could not encode standalone call result"); goto done; }
    if (strlen(*result_json) > 1024u * 1024u) {
        snprintf(error, error_size, "standalone call result exceeds 1 MiB");
        free(*result_json); *result_json = NULL; goto done;
    }
    ok = 1;
done:
    free(arguments);
    if (js) { JS_FreeValue(js, wire); JS_FreeValue(js, returned); JS_FreeContext(js); }
    if (runtime) JS_FreeRuntime(runtime);
    cleanup_module_cache(&cache);
    if (initialized) cleanup_program_objects(program);
    heap_free(&heap);
    if (!ok && !error[0]) snprintf(error, error_size, "standalone call failed to decode or allocate a value");
    return ok;
}
