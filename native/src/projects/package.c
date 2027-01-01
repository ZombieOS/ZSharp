#define _CRT_SECURE_NO_WARNINGS

#include "package.h"
#include "web/web_env.h"
#include "package_ignore.h"
#include "package_executable.h"

#include "game/game_model.h"

#include "language/hash.h"
#include "project.h"
#include "android/quest_c_module.h"
#include "settings.h"
#include "zsharp.h"
#include "desktop/updater.h"
#include "zattributes.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <wchar.h>
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define PACKAGE_MAGIC "ZSPKG1\r\n"
#define PACKAGE_MAGIC_SIZE 8
#define PACKAGE_FORMAT 1u
#define PACKAGE_MAX_FILES 100000u
#define PACKAGE_MAX_TEXT (1024u * 1024u)
#define PACKAGE_MAX_TOTAL (32ull * 1024ull * 1024ull * 1024ull)
#define ADDON_MAX_PID 128u
#define ADDON_MAX_MANIFEST 256u
#define SOURCE_ZIP_COMMENT "ZSHARP-UNBYTECODED-1"
#define PACKAGE_INLINE_READ (4u * 1024u)
#define PACKAGE_STREAM_READ (64u * 1024u)

typedef struct PackageFile {
    char *relative;
    char *absolute;
    uint64_t size;
    unsigned char hash[ZSHARP_SHA256_SIZE];
    uint32_t zip_crc;
    uint32_t zip_offset;
    int generated;
    unsigned char *bytecode;
} PackageFile;

typedef struct PackageFileList {
    PackageFile *items;
    size_t count;
    size_t capacity;
    size_t staged_bytes;
} PackageFileList;

typedef struct PackageRules {
    ZSharpPackageIgnore ignore;
    ZSharpAttributes attributes;
    unsigned target;
    int console;
    int source_dependency;
    int universal_source;
    int kernel_library;
} PackageRules;

typedef struct BytecodedBuild {
    ZSharpPackageKind kind;
    unsigned target;
    const char *quest_payload;
    const char *android_payload;
    int transient;
} BytecodedBuild;

typedef struct PackageFileScope {
    const char *root;
    const PackageRules *rules;
} PackageFileScope;

static int prepare_package_dependencies(const char *root, const PackageRules *rules,
                                        char *error, size_t error_size);
static int make_directories(const char *path, char *error,
                            size_t error_size);
static int safe_relative_path(const char *path);
static int safe_project_id(const char *id);
static int remove_tree(const char *directory, char *error, size_t error_size);
static int source_cache_path(const char *base, const char *path, int directory,
                             int *exists, char *error, size_t error_size);
static FILE *source_cache_temporary(const char *target, char **path);
static FILE *source_cache_open(const char *path);
static int source_cache_replace(const char *temporary, const char *target,
                                char *error, size_t error_size);

static void package_error(char *error, size_t error_size,
                          const char *format, ...) {
    va_list arguments;
    if (error == NULL || error_size == 0) return;
    va_start(arguments, format);
    vsnprintf(error, error_size, format, arguments);
    va_end(arguments);
}

static char *copy_text(const char *text) {
    size_t length = strlen(text);
    char *copy = (char *)malloc(length + 1);
    if (copy != NULL) memcpy(copy, text, length + 1);
    return copy;
}

#ifdef _WIN32
/* Normalize before adding the extended prefix. Keep ordinary paths in package
 * metadata and diagnostics and use the wide form only for Windows file I/O. */
static wchar_t *package_windows_path(const char *path) {
    int length = MultiByteToWideChar(CP_ACP, 0, path, -1, NULL, 0);
    if (length == 0) return NULL;
    wchar_t *input = malloc((size_t)length * sizeof(*input));
    if (input == NULL) { SetLastError(ERROR_OUTOFMEMORY); return NULL; }
    MultiByteToWideChar(CP_ACP, 0, path, -1, input, length);
    for (wchar_t *cursor = input; *cursor != L'\0'; cursor++)
        if (*cursor == L'/') *cursor = L'\\';
    if (wcsncmp(input, L"\\\\?\\", 4) == 0) return input;
    DWORD capacity = GetFullPathNameW(input, 0, NULL, NULL);
    wchar_t *full = capacity == 0 ? NULL : malloc(((size_t)capacity + 8) * sizeof(*full));
    if (full == NULL) {
        DWORD failure = capacity == 0 ? GetLastError() : ERROR_OUTOFMEMORY;
        free(input);
        SetLastError(failure);
        return NULL;
    }
    wchar_t *absolute = full + 8;
    DWORD count = GetFullPathNameW(input, capacity, absolute, NULL);
    DWORD failure = count >= capacity ? ERROR_INSUFFICIENT_BUFFER : GetLastError();
    free(input);
    if (count == 0 || count >= capacity) {
        free(full);
        SetLastError(failure);
        return NULL;
    }
    int unc = absolute[0] == L'\\' && absolute[1] == L'\\';
    size_t prefix = unc ? 8 : 4, skip = unc ? 2 : 0;
    wmemmove(full + prefix, absolute + skip, (size_t)count + 1 - skip);
    wmemcpy(full, unc ? L"\\\\?\\UNC\\" : L"\\\\?\\", prefix);
    return full;
}

static DWORD package_file_attributes(const char *path) {
    wchar_t *wide = package_windows_path(path);
    if (wide == NULL) return INVALID_FILE_ATTRIBUTES;
    DWORD attributes = GetFileAttributesW(wide);
    DWORD failure = GetLastError();
    free(wide);
    SetLastError(failure);
    return attributes;
}

static int package_create_directory(const char *path) {
    wchar_t *wide = package_windows_path(path);
    if (wide == NULL) return 0;
    int ok = CreateDirectoryW(wide, NULL);
    DWORD failure = GetLastError();
    free(wide);
    SetLastError(failure);
    return ok;
}
#endif

static int remove_package_file(const char *path) {
#ifdef _WIN32
    wchar_t *wide = package_windows_path(path);
    int ok = wide != NULL && DeleteFileW(wide) != 0;
    free(wide);
    return ok;
#else
    return remove(path) == 0;
#endif
}

static void remove_temporary(const char *path) {
    (void)remove_package_file(path);
}

static char *join_path(const char *left, const char *right) {
    size_t left_length = strlen(left);
    size_t right_length = strlen(right);
    int separator = left_length > 0 && left[left_length - 1] != '/' &&
                    left[left_length - 1] != '\\';
    char *result = (char *)malloc(left_length + (size_t)separator +
                                  right_length + 1);
    if (result == NULL) return NULL;
    memcpy(result, left, left_length);
    if (separator) {
#ifdef _WIN32
        result[left_length++] = '\\';
#else
        result[left_length++] = '/';
#endif
    }
    memcpy(result + left_length, right, right_length + 1);
    return result;
}

static char *append_relative(const char *left, const char *right) {
    size_t left_length = left == NULL ? 0 : strlen(left);
    size_t right_length = strlen(right);
    char *result = (char *)malloc(left_length + (left_length != 0) +
                                  right_length + 1);
    if (result == NULL) return NULL;
    if (left_length != 0) {
        memcpy(result, left, left_length);
        result[left_length++] = '/';
    }
    memcpy(result + left_length, right, right_length + 1);
    return result;
}

static int package_rule_matches(const PackageRules *rules, const char *path, int directory) {
    /* Freestanding libraries carry dependency declarations, never a project's
     * editable sources, nested downloads or installation receipts. Skip the
     * tree before reading and hashing potentially large dependency caches. */
    if (rules->kernel_library &&
        ((directory && !strcmp(path, "Dependencies")) ||
         !strcmp(path, ".zsharp-package-complete"))) return 1;
    int excluded = zsharp_package_ignore_match(&rules->ignore, path, directory);
    return excluded != 0 ? excluded :
        zsharp_attributes_excludes(&rules->attributes, path, directory, rules->target);
}

static char normalized_separator(char character) {
#ifdef _WIN32
    if (character == '\\') return '/';
#endif
    return character;
}

static const char *path_relative_to_root(const char *root, const char *path) {
    size_t root_length = strlen(root);
    if (root_length > 0 && normalized_separator(root[root_length - 1]) == '/') root_length--;
    for (size_t index = 0; index < root_length; index++) {
        if (*path == '\0') return NULL;
        char left = normalized_separator(*root++);
        char right = normalized_separator(*path++);
#ifdef _WIN32
        if (tolower((unsigned char)left) != tolower((unsigned char)right)) return NULL;
#else
        if (left != right) return NULL;
#endif
    }
    return normalized_separator(*path) == '/' ? path + 1 : NULL;
}

static int source_excluded_for_target(void *data, const char *path, int directory) {
    const PackageFileScope *scope = data;
    if (scope->rules->target == 0 && !scope->rules->console) return 0;
    const char *relative_path = path_relative_to_root(scope->root, path);
    if (relative_path == NULL) return 0;
    char *relative = copy_text(relative_path);
    if (relative == NULL) return -1;
    for (char *cursor = relative; *cursor != '\0'; cursor++)
        *cursor = normalized_separator(*cursor);
    int excluded = scope->rules->console ? package_rule_matches(scope->rules, relative, directory)
        : zsharp_attributes_excludes(&scope->rules->attributes, relative, directory, scope->rules->target);
    for (char *cursor = relative; excluded == 0 && *cursor != '\0'; cursor++) {
        if (*cursor != '/') continue;
        *cursor = '\0';
        excluded = scope->rules->console ? package_rule_matches(scope->rules, relative, 1)
            : zsharp_attributes_excludes(&scope->rules->attributes, relative, 1, scope->rules->target);
        *cursor = '/';
    }
    free(relative);
    return excluded;
}

static int ends_with(const char *text, const char *suffix) {
    size_t text_length = strlen(text);
    size_t suffix_length = strlen(suffix);
    return text_length >= suffix_length &&
           strcmp(text + text_length - suffix_length, suffix) == 0;
}

static int is_addon(ZSharpPackageKind kind) {
    return kind == ZSHARP_PACKAGE_MOD || kind == ZSHARP_PACKAGE_DLC;
}

static int addon_fold_compare(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char x = (unsigned char)*a++, y = (unsigned char)*b++;
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y) return (int)x - y;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static int addon_path_compare(const char *a, const char *b) {
    int first = strcmp(a, ZSHARP_PACKAGE_ADDON_MANIFEST) == 0;
    int second = strcmp(b, ZSHARP_PACKAGE_ADDON_MANIFEST) == 0;
    return first != second ? second - first : addon_fold_compare(a, b);
}

static int addon_ends_with(const char *path, const char *suffix) {
    size_t path_size = strlen(path), suffix_size = strlen(suffix);
    return path_size >= suffix_size && addon_fold_compare(path + path_size - suffix_size, suffix) == 0;
}

static int addon_path_allowed(const char *path, int compiled) {
    static const char modules[] = ZSHARP_PACKAGE_MODULE_DIRECTORY "/";
    static const char *const unsafe_suffixes[] = {
        ".a", ".apk", ".app", ".bat", ".class", ".cmd", ".com", ".cpl", ".dll", ".dylib", ".elf",
        ".exe", ".hta", ".jar", ".js", ".lnk", ".lua", ".msi", ".node", ".pif", ".ps1", ".py",
        ".pyc", ".pyd", ".rb", ".scr", ".sh", ".so", ".wasm",
        ".vbs", ".zapp", ".zbc", ".zdlc", ".zgame", ".zgo", ".zmod", ".zpackage"
    };
    const char *cursor = path;
    if (!safe_relative_path(path)) return 0;
    if (compiled && strncmp(path, modules, sizeof(modules) - 1) == 0) {
        cursor += sizeof(modules) - 1;
        compiled = 1;
        if (!ends_with(cursor, ".zsharp.zbc")) return 0;
    } else {
        compiled = 0;
    }
    const char *first = cursor;
    while (*cursor) {
        char component[256];
        size_t length = strcspn(cursor, "/");
        if (length >= sizeof(component) || *cursor == '.' ||
            strspn(cursor, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-. /") < length)
            return 0;
        memcpy(component, cursor, length);
        component[length] = '\0';
        if (zsharp_dotenv_name(component) ||
            (cursor == first && addon_fold_compare(component, "Dependencies") == 0))
            return 0;
        cursor += length;
        if (*cursor) cursor++;
    }
    if (compiled) return 1;
    if (addon_ends_with(path, ZSHARP_SOURCE_EXTENSION))
        return ends_with(path, ZSHARP_SOURCE_EXTENSION);
    for (size_t i = 0; i < sizeof(unsafe_suffixes) / sizeof(*unsafe_suffixes); ++i) {
        if (addon_ends_with(path, unsafe_suffixes[i])) return 0;
    }
    if (addon_ends_with(path, ".zsmod")) return 0;
    if (addon_ends_with(path, ".zsettings")) return strcmp(path, ZSHARP_SETTINGS_FILE) == 0;
    if (addon_fold_compare(path, ZSHARP_PACKAGE_ADDON_MANIFEST) == 0)
        return strcmp(path, ZSHARP_PACKAGE_ADDON_MANIFEST) == 0;
    return 1;
}

static int safe_addon_id(const char *id) {
    return id && safe_project_id(id) && strlen(id) <= ADDON_MAX_PID &&
           safe_relative_path(id);
}

static int validate_addon_settings(const ZSharpSettings *settings, char *error, size_t size) {
    if (ZSHARP_VERSION_MAJOR < 2 || settings->zsharp_version[0] < 2) {
        package_error(error, size, "game add-ons require Z# 2 and ZSharp: [2.0.0.0]: or newer");
        return 0;
    }
    if (settings->has_window || settings->console_startup ||
        settings->game_start_scene || settings->native_target_count ||
        settings->dependency_count || settings->splash_count || settings->has_launch_at_start) {
        package_error(error, size, "game add-ons cannot declare startup, native targets, or dependencies");
        return 0;
    }
    if (!safe_addon_id(settings->project_id)) {
        package_error(error, size, "invalid add-on PID");
        return 0;
    }
    return 1;
}

static char *parse_addon_manifest(const char *content, size_t length, const char *project_id,
                                  char *error, size_t error_size) {
    char pid[ADDON_MAX_PID + 1];
    if (memchr(content, '\0', length) == NULL) {
        while (length && strchr(" \t\r\n", *content)) {
            content++;
            length--;
        }
        while (length && strchr(" \t\r\n", content[length - 1])) length--;
        if (length > 0 && length <= ADDON_MAX_PID) {
            memcpy(pid, content, length);
            pid[length] = '\0';
            if (safe_addon_id(pid) && strcmp(pid, project_id) != 0) {
                char *result = copy_text(pid);
                if (result == NULL) package_error(error, error_size, "out of memory");
                return result;
            }
        }
    }
    package_error(error, error_size, "%s must contain one target game PID different from the add-on PID",
                  ZSHARP_PACKAGE_ADDON_MANIFEST);
    return NULL;
}

static int exclude_native_module(const PackageRules *rules, const char *name) {
    if (rules->source_dependency || rules->universal_source) return 0;
    if (rules->target != ZSHARP_BUILD_SXR &&
        (ends_with(name, ZSHARP_QUEST_C_MODULE_SUFFIX) || ends_with(name, ZSHARP_QUEST_CPP_MODULE_SUFFIX)))
        return 1;
    return rules->target != 0 &&
           (ends_with(name, ".zc.dll") || ends_with(name, ".zc.so") ||
            ends_with(name, ".zc.dylib") || ends_with(name, ".zcpp.dll") ||
            ends_with(name, ".zcpp.so") || ends_with(name, ".zcpp.dylib") ||
            ends_with(name, ".zryp.dll") || ends_with(name, ".zryp.so") ||
            ends_with(name, ".zryp.dylib"));
}

static int is_variant_directory(const char *name) {
#ifdef _WIN32
    return _stricmp(name, ".zsharp-targets") == 0;
#else
    return strcasecmp(name, ".zsharp-targets") == 0;
#endif
}

static int ignored_directory(const char *relative, const char *name) {
    if (strcmp(name, "__pycache__") == 0) return 1;
    if (zsharp_dotenv_name(name)) return 1;
    if (is_variant_directory(name)) return 1;
    /* Wheel data may contain legitimate directories named "build" or "Packages". */
    if (strncmp(relative, ".zpip/", 6) == 0)
        return strcmp(name, ".git") == 0;
#ifdef _WIN32
    if (_stricmp(name, ".ztemp") == 0 || _stricmp(name, ".zsharp-bytecode") == 0)
        return 1;
#else
    if (strcmp(name, ".ztemp") == 0 || strcmp(name, ".zsharp-bytecode") == 0)
        return 1;
#endif
    return strstr(name, ".install-") != NULL || strcmp(name, ".git") == 0 || strcmp(name, ".godot") == 0 || strcmp(name, "build") == 0 ||
           strcmp(name, "Packages") == 0 || strcmp(name, ".gradle") == 0 ||
           strcmp(name, ".idea") == 0;
}

static int ignored_file(const char *name) {
    return zsharp_dotenv_name(name) || is_variant_directory(name) || strcmp(name, ".ztemp") == 0 || strcmp(name, ".zsharp-bytecode") == 0 ||
           strcmp(name, ".zignore") == 0 || strcmp(name, ".zattributes") == 0 ||
           ends_with(name, ".zapp") || ends_with(name, ".zgame") ||
           addon_ends_with(name, ".zmod") || addon_ends_with(name, ".zdlc") ||
           ends_with(name, ".zpackage") || ends_with(name, ".zbc") ||
           strstr(name, ".zsharp-tmp-") != NULL ||
           strncmp(name, ".zsharp-dependency-lock-", 24) == 0 || ends_with(name, ".tmp");
}

static int preserve_build_rule(const PackageRules *rules, const char *relative, const char *name) {
    return rules->universal_source && relative[0] == '\0' &&
           (strcmp(name, ".zignore") == 0 || strcmp(name, ".zattributes") == 0);
}

static int get_file_size(const char *path, uint64_t *size) {
#ifdef _WIN32
    struct _stat64 status;
    if (_stat64(path, &status) != 0 || status.st_size < 0) return 0;
    *size = (uint64_t)status.st_size;
#else
    struct stat status;
    if (stat(path, &status) != 0 || status.st_size < 0) return 0;
    *size = (uint64_t)status.st_size;
#endif
    return 1;
}

static void file_list_free(PackageFileList *list) {
    size_t index;
    for (index = 0; index < list->count; index++) {
        if (list->items[index].generated && list->items[index].absolute)
            remove_temporary(list->items[index].absolute);
        free(list->items[index].bytecode);
        free(list->items[index].relative);
        free(list->items[index].absolute);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int file_list_reserve(PackageFileList *list, char *error, size_t error_size) {
    PackageFile *resized;
    if (list->count >= PACKAGE_MAX_FILES) {
        package_error(error, error_size, "package has more than %u files",
                      PACKAGE_MAX_FILES);
        return 0;
    }
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 32 : list->capacity * 2;
        resized = (PackageFile *)realloc(list->items,
                                         capacity * sizeof(*resized));
        if (resized == NULL) {
            package_error(error, error_size, "out of memory");
            return 0;
        }
        list->items = resized;
        list->capacity = capacity;
    }
    return 1;
}

static int file_list_append(PackageFileList *list, char *relative,
                            char *absolute, char *error, size_t error_size) {
    if (!file_list_reserve(list, error, error_size)) return 0;
    PackageFile *item = &list->items[list->count];
    memset(item, 0, sizeof(*item));
    item->relative = relative;
    item->absolute = absolute;
    if (!get_file_size(absolute, &item->size) ||
        !zsharp_sha256_file(absolute, item->hash)) {
        package_error(error, error_size, "could not read '%s'", absolute);
        return 0;
    }
    list->count++;
    return 1;
}

static int append_game_variant(PackageFileList *files, const char *relative, const char *variant_path,
                                const ZSharpSettings *settings, char *error, size_t error_size) {
    ZSharpPackageInfo variant;
    if (!zsharp_package_read_info(variant_path, &variant, error, error_size)) return 0;
    int matches = variant.kind == ZSHARP_PACKAGE_GAME &&
                  strcmp(variant.project_id, settings->project_id) == 0 &&
                  strcmp(variant.project_name, settings->project_name) == 0 &&
                  memcmp(variant.version, settings->version, sizeof(variant.version)) == 0;
    zsharp_package_info_free(&variant);
    if (!matches) {
        package_error(error, error_size, "project settings changed between the platform builds");
        return 0;
    }
    char *name = copy_text(relative);
    char *path = copy_text(variant_path);
    int ok = name != NULL && path != NULL;
    if (!ok) package_error(error, error_size, "out of memory adding a platform build");
    else ok = file_list_append(files, name, path, error, error_size);
    if (!ok) {
        free(name);
        free(path);
    }
    return ok;
}

#ifdef _WIN32
static int collect_files(const char *root, const char *relative,
                         const PackageRules *rules, PackageFileList *list, char *error,
                         size_t error_size) {
    char *directory = relative[0] == '\0' ? copy_text(root)
                                           : join_path(root, relative);
    char *pattern;
    WIN32_FIND_DATAA entry;
    HANDLE search;
    int ok = 1;
    if (directory == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    pattern = join_path(directory, "*");
    if (pattern == NULL) {
        free(directory);
        package_error(error, error_size, "out of memory");
        return 0;
    }
    search = FindFirstFileA(pattern, &entry);
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) {
        free(directory);
        package_error(error, error_size, "could not enumerate '%s'", root);
        return 0;
    }
    do {
        char *child_relative;
        char *child_absolute;
        int is_directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        int build_rule = !is_directory && preserve_build_rule(rules, relative, entry.cFileName);
        if (strcmp(entry.cFileName, ".") == 0 ||
            strcmp(entry.cFileName, "..") == 0) continue;
        if (is_directory && ignored_directory(relative, entry.cFileName)) continue;
        if (!is_directory && !build_rule &&
            (ignored_file(entry.cFileName) || exclude_native_module(rules, entry.cFileName))) continue;
        if (relative[0] == '\0' && strcmp(entry.cFileName, ".zsharp-dependency-complete") == 0) continue;
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
            continue;
        child_relative = append_relative(relative, entry.cFileName);
        child_absolute = join_path(root, child_relative == NULL ? "" : child_relative);
        if (child_relative == NULL || child_absolute == NULL) {
            free(child_relative);
            free(child_absolute);
            package_error(error, error_size, "out of memory");
            ok = 0;
            break;
        }
        {
            int excluded = !build_rule ? package_rule_matches(rules, child_relative, is_directory) : 0;
            if (excluded) {
                free(child_relative); free(child_absolute);
                if (excluded < 0) { package_error(error, error_size, "out of memory applying package exclusions"); ok = 0; break; }
                continue;
            }
        }
        if (is_directory) {
            ok = collect_files(root, child_relative, rules, list, error, error_size);
            free(child_relative);
            free(child_absolute);
        } else if (!file_list_append(list, child_relative, child_absolute,
                                     error, error_size)) {
            free(child_relative);
            free(child_absolute);
            ok = 0;
        }
    } while (ok && FindNextFileA(search, &entry));
    FindClose(search);
    free(directory);
    return ok;
}
#else
static int collect_files(const char *root, const char *relative,
                         const PackageRules *rules, PackageFileList *list, char *error,
                         size_t error_size) {
    char *directory = relative[0] == '\0' ? copy_text(root)
                                           : join_path(root, relative);
    DIR *stream;
    struct dirent *entry;
    int ok = 1;
    if (directory == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    stream = opendir(directory);
    if (stream == NULL) {
        package_error(error, error_size, "could not enumerate '%s'", directory);
        free(directory);
        return 0;
    }
    while (ok && (entry = readdir(stream)) != NULL) {
        char *child_relative;
        char *child_absolute;
        struct stat status;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        if (relative[0] == '\0' && strcmp(entry->d_name, ".zsharp-dependency-complete") == 0) continue;
        child_relative = append_relative(relative, entry->d_name);
        child_absolute = join_path(root, child_relative == NULL ? "" : child_relative);
        if (child_relative == NULL || child_absolute == NULL) {
            free(child_relative);
            free(child_absolute);
            package_error(error, error_size, "out of memory");
            ok = 0;
            break;
        }
        if (lstat(child_absolute, &status) != 0 || S_ISLNK(status.st_mode)) {
            free(child_relative);
            free(child_absolute);
            continue;
        }
        int build_rule = S_ISREG(status.st_mode) && preserve_build_rule(rules, relative, entry->d_name);
        {
            int excluded = !build_rule ? package_rule_matches(rules, child_relative, S_ISDIR(status.st_mode)) : 0;
            if (excluded) {
                free(child_relative); free(child_absolute);
                if (excluded < 0) { package_error(error, error_size, "out of memory applying package exclusions"); ok = 0; break; }
                continue;
            }
        }
        if (S_ISDIR(status.st_mode)) {
            if (!ignored_directory(relative, entry->d_name))
                ok = collect_files(root, child_relative, rules, list, error, error_size);
            free(child_relative);
            free(child_absolute);
        } else if (S_ISREG(status.st_mode) && (build_rule || (!ignored_file(entry->d_name) &&
                   !exclude_native_module(rules, entry->d_name)))) {
            if (!file_list_append(list, child_relative, child_absolute,
                                  error, error_size)) {
                free(child_relative);
                free(child_absolute);
                ok = 0;
            }
        } else {
            free(child_relative);
            free(child_absolute);
        }
    }
    closedir(stream);
    free(directory);
    return ok;
}
#endif

static int require_packaged_file(const PackageFileList *files, const char *relative,
                                  char *error, size_t error_size) {
    size_t i;
    for (i = 0; i < files->count; i++)
        if (!strcmp(files->items[i].relative, relative)) return 1;
    package_error(error, error_size, "required package file '%s' is missing or excluded by .zignore or .zattributes", relative);
    return 0;
}

static int collect_package_files(const char *root, const ZSharpSettings *settings,
                                 const PackageRules *rules,
                                 PackageFileList *files, char *error, size_t error_size) {
    size_t i;
    int ok = collect_files(root, "", rules, files, error, error_size);
    if (!ok || !require_packaged_file(files, "project.zsettings", error, error_size)) return 0;
    if (settings->has_window && settings->window_startup &&
        !require_packaged_file(files, settings->window_startup, error, error_size)) return 0;
    for (size_t i = 0; i < settings->window_also_open_count; ++i)
        if (!require_packaged_file(files, settings->window_also_open[i], error, error_size)) return 0;
    /* A console entry can import a dependency on the very first build. Validate
     * it here after dependency extraction, with build exclusions in effect. */
    if (settings->console_startup &&
        (!require_packaged_file(files, settings->console_startup, error, error_size) ||
         !zsharp_project_validate_settings(settings, root, error, error_size))) return 0;
    if (settings->has_window && settings->window_uninstall &&
        !require_packaged_file(files, settings->window_uninstall, error, error_size)) return 0;
    if (settings->game_start_scene &&
        !require_packaged_file(files, settings->game_start_scene, error, error_size)) return 0;
    for (i = 0; i < settings->native_target_count; i++)
        if (!require_packaged_file(files, settings->native_targets[i].start, error, error_size)) return 0;
    return 1;
}

static int package_rules_load(PackageRules *rules, const char *root,
                              const ZSharpSettings *settings, char *error, size_t error_size) {
    rules->console = settings->console_startup != NULL;
    if (rules->target == ZSHARP_BUILD_SXR && !settings->xr_allowed) {
        package_error(error, error_size, "SXR packages require XR: true in AllowedDevices");
        return 0;
    }
    if (rules->target == ZSHARP_BUILD_SXR && settings->native_target_count != 0) {
        package_error(error, error_size, "SXR packages cannot use a desktop Native target");
        return 0;
    }
    if (rules->target == ZSHARP_BUILD_ANDROID) {
        if ((settings->allowed_devices & ZSHARP_DEVICE_ANDROID) == 0) {
            package_error(error, error_size, "Android packages require Android: true in AllowedDevices");
            return 0;
        }
        if (settings->xr_required || settings->native_target_count != 0) {
            package_error(error, error_size, "Android phone packages cannot require XR or use a desktop Native target");
            return 0;
        }
    }
    return zsharp_package_ignore_load(&rules->ignore, root, error, error_size) &&
           zsharp_attributes_load(root, &rules->attributes, error, error_size);
}

static void package_rules_free(PackageRules *rules) {
    zsharp_package_ignore_free(&rules->ignore);
    zsharp_attributes_free(&rules->attributes);
}

static int variant_rank(const char *relative) {
    if (strcmp(relative, ZSHARP_PACKAGE_QUEST_VARIANT) == 0) return 0;
    if (strcmp(relative, ZSHARP_PACKAGE_ANDROID_VARIANT) == 0) return 1;
    return 2;
}

static int compare_files(const void *left, const void *right) {
    const char *first = ((const PackageFile *)left)->relative;
    const char *second = ((const PackageFile *)right)->relative;
    int order = variant_rank(first) - variant_rank(second);
    if (order != 0) return order;
    return strcmp(first, second);
}

static int compare_addon_files(const void *left, const void *right) {
    return addon_path_compare(((const PackageFile *)left)->relative,
                              ((const PackageFile *)right)->relative);
}

static int compare_kernel_files(const void *left, const void *right) {
    return addon_fold_compare(((const PackageFile *)left)->relative,
                              ((const PackageFile *)right)->relative);
}

static int write_u32(FILE *file, uint32_t value) {
    unsigned char bytes[4] = {(unsigned char)value,
                              (unsigned char)(value >> 8),
                              (unsigned char)(value >> 16),
                              (unsigned char)(value >> 24)};
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

static int write_u16(FILE *file, uint16_t value) {
    unsigned char bytes[2] = {(unsigned char)value,
                              (unsigned char)(value >> 8)};
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

static int write_u64(FILE *file, uint64_t value) {
    unsigned char bytes[8];
    size_t index;
    for (index = 0; index < 8; index++)
        bytes[index] = (unsigned char)(value >> (index * 8));
    return fwrite(bytes, 1, sizeof(bytes), file) == sizeof(bytes);
}

static int read_u32(FILE *file, uint32_t *value) {
    unsigned char bytes[4];
    if (fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes)) return 0;
    *value = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
             ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    return 1;
}

static int read_u16(FILE *file, uint16_t *value) {
    unsigned char bytes[2];
    if (fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes)) return 0;
    *value = (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
    return 1;
}

static int read_u64(FILE *file, uint64_t *value) {
    unsigned char bytes[8];
    size_t index;
    uint64_t result = 0;
    if (fread(bytes, 1, sizeof(bytes), file) != sizeof(bytes)) return 0;
    for (index = 0; index < 8; index++) result |= (uint64_t)bytes[index] << (index * 8);
    *value = result;
    return 1;
}

static int write_text(FILE *file, const char *text) {
    size_t length = strlen(text);
    return length <= UINT32_MAX && write_u32(file, (uint32_t)length) &&
           fwrite(text, 1, length, file) == length;
}

static char *read_text(FILE *file) {
    uint32_t length;
    char *text;
    if (!read_u32(file, &length) || length > PACKAGE_MAX_TEXT) return NULL;
    text = (char *)malloc((size_t)length + 1);
    if (text == NULL) return NULL;
    if (fread(text, 1, length, file) != length) {
        free(text);
        return NULL;
    }
    if (memchr(text, '\0', length) != NULL) {
        free(text);
        return NULL;
    }
    text[length] = '\0';
    return text;
}



static int copy_package_file(const PackageFile *item, FILE *output, int source_zip) {
    if (item->bytecode)
        return !source_zip && fwrite(item->bytecode, 1, (size_t)item->size, output) == item->size;
    FILE *input = fopen(item->absolute, "rb");
    unsigned char buffer[64 * 1024];
    unsigned char digest[ZSHARP_SHA256_SIZE];
    ZSharpSha256 sha;
    uint32_t crc = 0;
    uint64_t remaining = item->size;
    int ok = 1;
    if (input == NULL) return 0;
    if (!source_zip) zsharp_sha256_init(&sha);
    while (remaining != 0) {
        size_t count = remaining > sizeof(buffer) ? sizeof(buffer) : (size_t)remaining;
        if (fread(buffer, 1, count, input) != count ||
            fwrite(buffer, 1, count, output) != count) {
            ok = 0;
            break;
        }
        if (source_zip) crc = zsharp_crc32_update(crc, buffer, count);
        else zsharp_sha256_update(&sha, buffer, count);
        remaining -= count;
    }
    if (ok) ok = fgetc(input) == EOF && !ferror(input);
    if (fclose(input) != 0 || !ok) return 0;
    if (source_zip) return crc == item->zip_crc;
    zsharp_sha256_final(&sha, digest);
    return memcmp(digest, item->hash, sizeof(digest)) == 0;
}

static int crc32_file(const char *path, uint32_t *crc) {
    FILE *file = fopen(path, "rb");
    unsigned char buffer[64 * 1024];
    size_t count;
    uint32_t result = 0;
    if (file == NULL) return 0;
    while ((count = fread(buffer, 1, sizeof(buffer), file)) != 0)
        result = zsharp_crc32_update(result, buffer, count);
    if (ferror(file) || fclose(file) != 0) return 0;
    *crc = result;
    return 1;
}

typedef struct PackageSourceCache {
    const char *root;
    const PackageFileScope *scope;
    const PackageFileList *addon_files;
    char *directory;
    size_t hits;
    size_t parsed;
    size_t function_hits;
    size_t function_stores;
    int has_dynamic_syntax;
} PackageSourceCache;

static int parse_addon_source(const PackageFile *item, ZSharpProgram *program,
                              ZSharpDiagnostic *diagnostic, char *error, size_t error_size);

#ifdef ZSHARP_PARSER_CACHE_ID
static char *package_function_path(const PackageSourceCache *cache, const char *key) {
    static const char compiler[] = ZSHARP_PARSER_CACHE_ID;
    ZSharpSha256 hash;
    unsigned char digest[ZSHARP_SHA256_SIZE];
    char name[sizeof("function-") + ZSHARP_SHA256_SIZE * 2 + sizeof(".zbc")] = "function-";
    zsharp_sha256_init(&hash);
    zsharp_sha256_update(&hash, compiler, sizeof(compiler));
    zsharp_sha256_update(&hash, key, strlen(key));
    zsharp_sha256_final(&hash, digest);
    zsharp_hash_hex(digest, name + sizeof("function-") - 1);
    strcat(name, ".zbc");
    return join_path(cache->directory, name);
}

static int load_package_function(void *data, const char *key, ZSharpFunction *function) {
    PackageSourceCache *cache = data;
    char *entry = package_function_path(cache, key);
    int ok = entry != NULL &&
             source_cache_path(cache->root, entry, 0, NULL, NULL, 0) &&
             zsharp_bytecode_read_cached_function(entry, key, function);
    free(entry);
    if (ok) cache->function_hits++;
    return ok;
}

static void store_package_function(void *data, const char *key, const ZSharpFunction *function) {
    PackageSourceCache *cache = data;
    char *entry = package_function_path(cache, key);
    char *temporary = NULL;
    FILE *file;
    if (entry == NULL) return;
    if (source_cache_path(cache->root, entry, 0, NULL, NULL, 0)) {
        file = source_cache_temporary(entry, &temporary);
        if (file != NULL) {
            int written = zsharp_bytecode_write_cached_function(file, key, function);
            if (fclose(file) == 0 && written &&
                source_cache_path(cache->root, entry, 0, NULL, NULL, 0) &&
                source_cache_replace(temporary, entry, NULL, 0))
                cache->function_stores++;
            remove_temporary(temporary);
            free(temporary);
        }
    }
    free(entry);
}
#endif

static int parse_package_source(PackageSourceCache *cache, const char *path,
                                const unsigned char *known_hash,
                                ZSharpProgram *program, ZSharpDiagnostic *diagnostic,
                                char *error, size_t error_size) {
    int ok, cacheable;
    const ZSharpFunctionCache *function_cache = NULL;
#ifdef ZSHARP_PARSER_CACHE_ID
    unsigned char file_hash[ZSHARP_SHA256_SIZE], path_hash[ZSHARP_SHA256_SIZE];
    char slot[ZSHARP_SHA256_SIZE * 2 + sizeof(".zbc")];
    char key[sizeof(ZSHARP_PARSER_CACHE_ID) + ZSHARP_SHA256_SIZE * 2];
    char *entry = NULL;
    ZSharpFunctionCache functions = { cache, load_package_function, store_package_function };
    if (cache->directory != NULL &&
        (known_hash != NULL || zsharp_sha256_file(path, file_hash))) {
        if (known_hash == NULL) known_hash = file_hash;
        zsharp_project_identity(path, path_hash);
        zsharp_hash_hex(path_hash, slot);
        strcat(slot, ".zbc");
        memcpy(key, ZSHARP_PARSER_CACHE_ID, sizeof(ZSHARP_PARSER_CACHE_ID) - 1);
        zsharp_hash_hex(known_hash, key + sizeof(ZSHARP_PARSER_CACHE_ID) - 1);
        entry = join_path(cache->directory, slot);
        if (entry != NULL) {
            if (!source_cache_path(cache->root, entry, 0, NULL, NULL, 0)) {
                free(entry);
                entry = NULL;
            } else if (zsharp_bytecode_read_cached(entry, key, program)) {
                memset(diagnostic, 0, sizeof(*diagnostic));
                free(program->project_id);
                program->project_id = NULL;
                memset(program->project_identity, 0, sizeof(program->project_identity));
                memset(program->build_hash, 0, sizeof(program->build_hash));
                cache->hits++;
                free(entry);
                return 1;
            } else function_cache = &functions;
        }
    }
#endif
    cache->parsed++;
    ok = zsharp_project_parse_uncached(path, program, diagnostic, error,
                                       error_size, known_hash, &cacheable, function_cache);
    if (ok && !cacheable) cache->has_dynamic_syntax = 1;
#ifdef ZSHARP_PARSER_CACHE_ID
    if (ok && cacheable && entry != NULL) {
        char *temporary = NULL;
        FILE *reserved = source_cache_temporary(entry, &temporary);
        if (reserved != NULL) {
            int written = zsharp_bytecode_write_stream(reserved, program, key, NULL, 0);
            if (fclose(reserved) == 0 && written &&
                source_cache_path(cache->root, entry, 0, NULL, NULL, 0))
                source_cache_replace(temporary, entry, NULL, 0);
            remove_temporary(temporary);
            free(temporary);
        }
    }
    free(entry);
#endif
    return ok;
}

static int parse_package_import(void *data, const char *path, ZSharpProgram *program,
                                ZSharpDiagnostic *diagnostic, char *error,
                                size_t error_size) {
    PackageSourceCache *cache = data;
    if (cache->addon_files != NULL) {
        const char *relative = path_relative_to_root(cache->root, path);
        if (relative != NULL) {
            for (size_t i = 0; i < cache->addon_files->count; ++i) {
                const PackageFile *item = &cache->addon_files->items[i];
                const char *requested = relative, *entry = item->relative;
                while (*entry && normalized_separator(*requested) == *entry) {
                    ++entry;
                    ++requested;
                }
                if (!*entry && !*requested && ends_with(item->relative, ZSHARP_SOURCE_EXTENSION))
                    return parse_addon_source(item, program, diagnostic, error, error_size);
            }
        }
        memset(diagnostic, 0, sizeof(*diagnostic));
        package_error(error, error_size, "an add-on can only use its own packaged script modules");
        return 0;
    }
    int excluded = source_excluded_for_target((void *)cache->scope, path, 0);
    if (excluded != 0) {
        memset(diagnostic, 0, sizeof(*diagnostic));
        if (excluded > 0 && cache->scope->rules->console)
            package_error(error, error_size, "required script '%s' is excluded by .zignore", path);
        else if (excluded > 0)
            package_error(error, error_size, "required script '%s' is excluded by .zattributes for %s", path,
                          cache->scope->rules->target == ZSHARP_BUILD_SXR ? "SXR" : "Android");
        else package_error(error, error_size, "out of memory applying package exclusions");
        return 0;
    }
    return parse_package_source(cache, path, NULL, program, diagnostic, error, error_size);
}

static void prepare_package_source_cache(PackageSourceCache *cache, const char *root) {
    cache->root = root;
#ifdef ZSHARP_PARSER_CACHE_ID
    cache->directory = join_path(root, ".ztemp");
    if (cache->directory != NULL &&
        !source_cache_path(root, cache->directory, 1, NULL, NULL, 0)) {
        free(cache->directory);
        cache->directory = NULL;
    }
#endif
}

static void finish_package_source_cache(PackageSourceCache *cache,
                                       const ZSharpSourceCache *previous) {
    zsharp_project_use_source_cache(previous);
    if (getenv("ZSHARP_PACKAGE_PROFILE") != NULL) {
        fprintf(stderr, "package source cache: hits=%zu, parsed=%zu\n",
                cache->hits, cache->parsed);
        fprintf(stderr, "package function cache: hits=%zu, stored=%zu\n",
                cache->function_hits, cache->function_stores);
    }
    free(cache->directory);
}

typedef struct PackageStamp {
    unsigned char input[ZSHARP_SHA256_SIZE];
    unsigned char output[ZSHARP_SHA256_SIZE];
} PackageStamp;

static char *package_stamp_path(PackageSourceCache *cache, const char *output_path,
                                const PackageFileList *files, ZSharpPackageKind kind,
                                const char *startup, PackageStamp *stamp) {
#ifdef ZSHARP_PARSER_CACHE_ID
    static const char format[] = "zsharp-package-inputs-v2:" ZSHARP_PARSER_CACHE_ID;
    ZSharpSha256 context;
    unsigned char output_path_hash[ZSHARP_SHA256_SIZE];
    unsigned char kind_tag = (unsigned char)kind;
    char stamp_name[ZSHARP_SHA256_SIZE * 2 + sizeof(".package")];
    if (cache->directory == NULL) return NULL;
    zsharp_sha256_init(&context);
    zsharp_sha256_update(&context, format, sizeof(format));
    zsharp_sha256_update(&context, &kind_tag, sizeof(kind_tag));
    for (size_t index = 0; index < files->count; index++) {
        const PackageFile *file = &files->items[index];
        if (file->generated) continue;
        zsharp_sha256_update(&context, file->relative, strlen(file->relative) + 1);
        zsharp_sha256_update(&context, file->hash, sizeof(file->hash));
    }
    if (startup != NULL) {
        char *path = join_path(cache->root, startup);
        unsigned char hash[ZSHARP_SHA256_SIZE];
        int ok = path != NULL && zsharp_sha256_file(path, hash);
        free(path);
        if (!ok) return NULL;
        zsharp_sha256_update(&context, startup, strlen(startup) + 1);
        zsharp_sha256_update(&context, hash, sizeof(hash));
    }
    zsharp_sha256_final(&context, stamp->input);
    zsharp_project_identity(output_path, output_path_hash);
    zsharp_hash_hex(output_path_hash, stamp_name);
    strcat(stamp_name, ".package");
    return join_path(cache->directory, stamp_name);
#else
    (void)cache; (void)output_path; (void)files; (void)kind;
    (void)startup; (void)stamp;
    return NULL;
#endif
}

static int package_stamp_matches(const char *path, const char *output_path,
                                 const PackageStamp *current) {
    FILE *file;
    PackageStamp previous;
    unsigned char existing[ZSHARP_SHA256_SIZE];
    int ok;
    if (path == NULL) return 0;
    file = source_cache_open(path);
    if (file == NULL) return 0;
    ok = fread(&previous, 1, sizeof(previous), file) == sizeof(previous) &&
         fgetc(file) == EOF && !ferror(file) &&
         memcmp(previous.input, current->input, sizeof(current->input)) == 0;
    if (fclose(file) != 0 || !ok) return 0;
    return zsharp_sha256_file(output_path, existing) &&
           memcmp(previous.output, existing, sizeof(existing)) == 0;
}

static void save_package_stamp(const PackageSourceCache *cache, const char *path,
                               const PackageStamp *stamp) {
    char *temporary = NULL;
    FILE *file;
    int ok;
    if (!source_cache_path(cache->root, path, 0, NULL, NULL, 0)) return;
    file = source_cache_temporary(path, &temporary);
    if (file == NULL) return;
    ok = fwrite(stamp, 1, sizeof(*stamp), file) == sizeof(*stamp);
    if (fclose(file) == 0 && ok &&
        source_cache_path(cache->root, path, 0, NULL, NULL, 0))
        source_cache_replace(temporary, path, NULL, 0);
    remove_temporary(temporary);
    free(temporary);
}

static int append_program_bytecode(PackageFileList *files, const ZSharpProgram *program,
                                   const char *project_id, const char *relative,
                                   const char *output_path, char *error, size_t error_size) {
    /* Avoid creating and reopening a temporary file for every small module.
       Cap the total across the package and spill larger programs to disk. */
    enum { staging_limit = 512 * 1024 };
    unsigned char *data;
    size_t length;
    if (!file_list_reserve(files, error, error_size)) return 0;
    char *name = copy_text(relative);
    if (!name) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    if (files->staged_bytes < staging_limit &&
        zsharp_bytecode_encode(program, project_id, staging_limit - files->staged_bytes,
                               &data, &length)) {
        PackageFile *item = &files->items[files->count++];
        *item = (PackageFile){.relative = name, .size = length, .generated = 1, .bytecode = data};
        zsharp_sha256_bytes(data, length, item->hash);
        files->staged_bytes += length;
        return 1;
    }
    char *temporary = NULL;
    FILE *reserved = source_cache_temporary(output_path, &temporary);
    if (!reserved) {
        free(name);
        package_error(error, error_size, "could not stage compiled module '%s'", relative);
        return 0;
    }
    int ok = zsharp_bytecode_write_stream(reserved, program, project_id, error, error_size);
    if (fclose(reserved) != 0) {
        package_error(error, error_size, "could not stage compiled module '%s'", relative);
        ok = 0;
    }
    if (!ok || !file_list_append(files, name, temporary, error, error_size)) {
        remove_temporary(temporary);
        free(temporary);
        free(name);
        return 0;
    }
    files->items[files->count - 1].generated = 1;
    return 1;
}

static int append_module_bytecode(PackageFileList *files, const ZSharpProgram *program,
                                  const char *project_id, const char *source,
                                  const char *output_path, char *error, size_t error_size) {
    static const char prefix[] = ZSHARP_PACKAGE_MODULE_DIRECTORY;
    char *relative = malloc(sizeof(prefix) + strlen(source) + sizeof(".zbc"));
    int ok;
    if (relative == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    sprintf(relative, "%s/%s.zbc", prefix, source);
    ok = append_program_bytecode(files, program, project_id, relative, output_path, error, error_size);
    free(relative);
    return ok;
}

static int validate_quest_native_modules(const PackageFileList *files, const char *root,
                                    const char *project_root, const ZSharpProgram *program,
                                    char *error, size_t error_size) {
    for (size_t r = 0; r < program->room_count; r++) {
        const ZSharpRoom *room = &program->rooms[r];
        for (size_t i = 0; i < room->import_count; i++) {
            if (!strncmp(room->imports[i].path, "ryp:", 4)) {
                package_error(error, error_size,
                    "%s: RYPE requires a desktop ZVM. Exclude the script from SXR with .zattributes.",
                    program->source_name);
                return 0;
            }
        }
        for (size_t f = 0; f < room->function_count; f++) {
            const ZSharpFunction *function = &room->functions[f];
            for (size_t i = 0; i < function->instruction_count; i++) {
                const ZSharpInstruction *instruction = &function->instructions[i];
                const char *local_module;
                char *dependency_root;
                char path[4096];
                if ((instruction->op != ZOP_CALL_QUALIFIED && instruction->op != ZOP_CALL_QUALIFIED_VALUE) ||
                    instruction->operand == NULL || (strcmp(instruction->operand, "@c") != 0 &&
                    strcmp(instruction->operand, "@cpp") != 0)) continue;
                if (instruction->call_file == NULL ||
                    !zsharp_project_foreign_root(project_root, instruction->call_file,
                                                &dependency_root, &local_module, error, error_size))
                    return 0;
                int valid = zsharp_quest_native_module_path(path, sizeof(path), dependency_root,
                                                            local_module, instruction->operand + 1);
                free(dependency_root);
                if (!valid) {
                    package_error(error, error_size, "invalid Quest native module name '%s'", instruction->call_file);
                    return 0;
                }
                for (char *p = path; *p != '\0'; p++)
                    *p = normalized_separator(*p);
                const char *relative = path_relative_to_root(root, path);
                if (relative == NULL) {
                    package_error(error, error_size, "Quest native module '%s' is outside the project", local_module);
                    return 0;
                }
                size_t entry;
                for (entry = 0; entry < files->count; entry++)
                    if (strcmp(files->items[entry].relative, relative) == 0) break;
                if (entry == files->count) {
                    package_error(error, error_size,
                        "SXR needs '%s' for '%s'. Use compileccpp --target SXR and include the result.",
                        relative, program->source_name);
                    return 0;
                }
                unsigned char header[20];
                FILE *binary = fopen(files->items[entry].absolute, "rb");
                size_t bytes = binary == NULL ? 0 : fread(header, 1, sizeof(header), binary);
                if (binary != NULL) fclose(binary);
                if (bytes != sizeof(header) || memcmp(header, "\x7f" "ELF\x02\x01\x01", 7) != 0 ||
                    header[16] != 3 || header[17] != 0 || header[18] != 183 || header[19] != 0) {
                    package_error(error, error_size, "SXR module '%s' must be an ARM64 ELF shared library", relative);
                    return 0;
                }
            }
        }
    }
    return 1;
}

static int mod_definition_name(const char *name, size_t length) {
    static const char start[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_";
    static const char rest[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789";
    if (!length || !*name || !strchr(start, *name)) return 0;
    for (size_t i = 1; i < length; ++i)
        if (!name[i] || !strchr(rest, name[i])) return 0;
    return 1;
}

static const char modding_guide_name[] = "MODDING.md";
static const char modding_guide_start[] = "<!-- BEGIN ZSHARP MODDING GUIDE -->";
static const char modding_guide_end[] = "<!-- END ZSHARP MODDING GUIDE -->";

#define MODDING_GUIDE_MAX (16u * 1024u * 1024u)

typedef struct ModdingGuide {
    FILE *output;
    char *temporary;
    char *path;
    char *original;
    size_t original_size;
    size_t prefix_size;
    size_t suffix_offset;
    int has_section;
    int remove_empty;
} ModdingGuide;

static const char *modding_guide_marker(const char *text, const char *marker) {
    size_t length = strlen(marker);
    for (const char *match = text; (match = strstr(match, marker)) != NULL; match += length) {
        if ((match == text || match[-1] == '\n') &&
            (match[length] == '\0' || match[length] == '\n' ||
             (match[length] == '\r' && match[length + 1] == '\n')))
            return match;
    }
    return NULL;
}

static int load_modding_guide(ModdingGuide *guide, const char *root,
                              char *error, size_t error_size) {
    int exists;
    uint64_t size;
    FILE *input;
    if (guide->path != NULL) return 1;
    guide->path = join_path(root, modding_guide_name);
    if (guide->path == NULL) {
        package_error(error, error_size, "out of memory preparing %s", modding_guide_name);
        return 0;
    }
    if (!source_cache_path(root, guide->path, 0, &exists, error, error_size)) return 0;
    if (!exists) return 1;
    if (!get_file_size(guide->path, &size) || size > MODDING_GUIDE_MAX ||
        (guide->original = malloc((size_t)size + 1)) == NULL ||
        (input = source_cache_open(guide->path)) == NULL) goto failed;
    int ok = fread(guide->original, 1, (size_t)size, input) == (size_t)size &&
             fgetc(input) == EOF && !ferror(input);
    if (fclose(input) != 0 || !ok || memchr(guide->original, '\0', (size_t)size) != NULL)
        goto failed;
    guide->original_size = (size_t)size;
    guide->prefix_size = guide->suffix_offset = (size_t)size;
    guide->original[size] = '\0';

    const char *begin = modding_guide_marker(guide->original, modding_guide_start);
    const char *end = modding_guide_marker(guide->original, modding_guide_end);
    if (begin == NULL && end == NULL) return 1;
    if (begin == NULL || end == NULL || begin >= end ||
        modding_guide_marker(begin + 1, modding_guide_start) != NULL ||
        modding_guide_marker(end + 1, modding_guide_end) != NULL) {
        package_error(error, error_size, "malformed generated section in %s", guide->path);
        return 0;
    }
    guide->prefix_size = (size_t)(begin - guide->original);
    end += sizeof(modding_guide_end) - 1;
    if (*end == '\r') end++;
    if (*end == '\n') end++;
    guide->suffix_offset = (size_t)(end - guide->original);
    guide->has_section = 1;
    return 1;
failed:
    package_error(error, error_size, "could not read Markdown from '%s'", guide->path);
    return 0;
}

static int open_modding_guide(ModdingGuide *guide) {
    guide->output = source_cache_temporary(guide->path, &guide->temporary);
    return guide->output != NULL &&
        (guide->prefix_size == 0 ||
         fwrite(guide->original, 1, guide->prefix_size, guide->output) == guide->prefix_size);
}

static int mod_handler_is_public(const ZSharpFunction *handler) {
    return handler->is_public && handler->return_type == ZRETURN_VOID && !handler->is_horde;
}

static const char *mod_parameter_type(const ZSharpParameter *parameter) {
    switch (parameter->type) {
        case ZVALUE_NUMBER: return "number";
        case ZVALUE_TEXT: return "text";
        case ZVALUE_STATUS: return "status";
        case ZVALUE_FUNCTION: return "function";
        case ZVALUE_OBJECT: return parameter->object_type ? parameter->object_type : "object";
        default: return "unknown";
    }
}

static const char *mod_parameter_example(const ZSharpParameter *parameter) {
    switch (parameter->type) {
        case ZVALUE_NUMBER: return "0";
        case ZVALUE_TEXT: return "\"Example\"";
        case ZVALUE_STATUS: return "alive";
        default: return NULL;
    }
}

static int write_modding_handler(FILE *output, const ZSharpFunction *handler,
                                 const char *pid, const char *module, int module_length) {
    int example = handler->parameter_count <= ZSHARP_MOD_FEED_LIMIT;
    fprintf(output, "\n### `%s`\n\n", handler->name);
    if (handler->parameter_count == 0) fputs("This handler takes no fields.\n", output);
    for (size_t i = 0; i < handler->parameter_count; i++) {
        const ZSharpParameter *parameter = &handler->parameters[i];
        fprintf(output, "- `%s` (`%s`)\n", parameter->name, mod_parameter_type(parameter));
        if (mod_parameter_example(parameter) == NULL) example = 0;
        for (size_t j = 0; example && j < i; j++)
            if (zsharp_mod_field_matches(parameter->name, handler->parameters[j].name)) example = 0;
    }
    if (!example) {
        fputs("\nThis signature cannot use grouped `Mod.feed()` calls. Such feeds accept up to "
              "64 distinct `text`, `number`, and `status` fields.\n", output);
        return !ferror(output);
    }
    fprintf(output, "\nSave this example as `Script.zsharp` in the mod project. Replace the "
                    "example values with values accepted by the game.\n\n"
                    "```zsharp\nzsharp = type.script\n\nnoticed room[Mod] Submission[] (\n"
                    "    import %s.%.*s():\n\n    noticed brain %s[] (\n"
                    "        Mod.feed([\"Script.zsharp\"]", pid, module_length, module, handler->name);
    if (handler->parameter_count > 0) {
        fputs(",\n            [\"Script.zsharp\"", output);
        for (size_t i = 0; i < handler->parameter_count; i++) {
            const ZSharpParameter *parameter = &handler->parameters[i];
            fprintf(output, ",\n                \"%s\":%s", parameter->name, mod_parameter_example(parameter));
        }
        fputs("\n            ]\n        ", output);
    }
    fputs("):\n    )\n)\n```\n", output);
    return !ferror(output);
}

static int append_modding_definition(ModdingGuide *guide, const char *root, const char *pid,
                                     const char *relative, const ZSharpProgram *program,
                                     char *error, size_t error_size) {
    int module_length = (int)(strlen(relative) - strlen(ZSHARP_MOD_DEFINITION_EXTENSION));
    if (guide->output == NULL) {
        if (!load_modding_guide(guide, root, error, error_size)) return 0;
        if (!open_modding_guide(guide)) goto failed;
        if (!guide->has_section && guide->prefix_size != 0) {
            if (guide->original[guide->prefix_size - 1] != '\n') fputc('\n', guide->output);
            fputc('\n', guide->output);
        }
        fprintf(guide->output, "%s\n# Modding `%s`\n\n"
            "Create a separate Z# 2 project with its own PID and an empty `Dependencies` "
            "block. Put `%s` on the only line of `game-addon.txt` at its root.\n\n"
            "Use one of the submissions below. The first list in `Mod.feed()` declares "
            "the packaged scripts by project-relative path. Each additional list starts "
            "with one of those paths and gives its named fields. Field names match the game "
            "handler without regard to case and must be unique across all groups. Companion "
            "scripts can appear in the first list without any fields or definition import. "
            "Only the submission script needs its matching import, and the game decides "
            "when to handle a submission.\n\n"
            "Build with `zsharp package mod . MyMod` and install with `zsharp addon install "
            "Packages/MyMod.zmod`. On Android or Quest, open the `.zmod` in the player.\n",
            modding_guide_start, pid, pid);
    }
    fprintf(guide->output, "\n## `%s`\n\nImport with `import %s.%.*s():`.\n",
            relative, pid, module_length, relative);
    const ZSharpRoom *room = &program->rooms[0];
    for (size_t i = 0; i < room->function_count; i++) {
        const ZSharpFunction *handler = &room->functions[i];
        if (mod_handler_is_public(handler) &&
            !write_modding_handler(guide->output, handler, pid, relative, module_length))
            goto failed;
    }
    if (!ferror(guide->output)) return 1;
failed:
    package_error(error, error_size, "could not generate '%s'", guide->path);
    return 0;
}

static int finish_modding_guide(ModdingGuide *guide, const char *root, const PackageRules *rules,
                                PackageFileList *files, int *changed,
                                char *error, size_t error_size) {
    size_t entry;
    uint64_t size;
    unsigned char digest[ZSHARP_SHA256_SIZE], original_digest[ZSHARP_SHA256_SIZE];
    int generated = guide->output != NULL;
    for (entry = 0; entry < files->count; ++entry) {
#ifdef _WIN32
        if (addon_fold_compare(files->items[entry].relative, modding_guide_name) == 0) break;
#else
        if (strcmp(files->items[entry].relative, modding_guide_name) == 0) break;
#endif
    }
    if (!generated) {
        if (entry == files->count || files->items[entry].size > MODDING_GUIDE_MAX) return 1;
        if (!load_modding_guide(guide, root, error, error_size)) return 0;
        if (!guide->has_section) return 1;
        if (!open_modding_guide(guide)) goto failed;
    }
    if (generated) fprintf(guide->output, "\n%s\n", modding_guide_end);
    size_t suffix_size = guide->original_size - guide->suffix_offset;
    int ok = suffix_size == 0 ||
        fwrite(guide->original + guide->suffix_offset, 1, suffix_size, guide->output) == suffix_size;
    if (fclose(guide->output) != 0) ok = 0;
    guide->output = NULL;
    if (!ok || !get_file_size(guide->temporary, &size) || size > MODDING_GUIDE_MAX ||
        !zsharp_sha256_file(guide->temporary, digest)) goto failed;
    guide->remove_empty = !generated && size == 0;
    if (guide->original != NULL && size == guide->original_size) {
        zsharp_sha256_bytes(guide->original, guide->original_size, original_digest);
        if (memcmp(digest, original_digest, sizeof(digest)) == 0) {
            remove_temporary(guide->temporary);
            free(guide->temporary);
            guide->temporary = NULL;
        }
    }
    int excluded = package_rule_matches(rules, modding_guide_name, 0);
    if (excluded < 0) goto failed;
    if (excluded || guide->remove_empty) {
        if (entry != files->count) {
            free(files->items[entry].relative);
            free(files->items[entry].absolute);
            files->count--;
            memmove(&files->items[entry], &files->items[entry + 1],
                    (files->count - entry) * sizeof(*files->items));
            *changed = 1;
        }
        return 1;
    }
    if (entry != files->count && strcmp(files->items[entry].relative, modding_guide_name) == 0 &&
        size == files->items[entry].size && memcmp(digest, files->items[entry].hash, sizeof(digest)) == 0)
        return 1;
    char *name = copy_text(modding_guide_name);
    char *path = copy_text(guide->temporary != NULL ? guide->temporary : guide->path);
    if (name == NULL || path == NULL) {
        free(name);
        free(path);
        goto failed;
    }
    if (entry == files->count) {
        if (!file_list_append(files, name, path, error, error_size)) {
            free(name);
            free(path);
            return 0;
        }
    } else {
        PackageFile *item = &files->items[entry];
        free(item->relative);
        free(item->absolute);
        item->relative = name;
        item->absolute = path;
        item->size = size;
        memcpy(item->hash, digest, sizeof(digest));
    }
    *changed = 1;
    return 1;
failed:
    package_error(error, error_size, "could not finish '%s'", modding_guide_name);
    return 0;
}

static int publish_modding_guide(ModdingGuide *guide, const char *root, char *error, size_t error_size) {
    int exists;
    if (guide->temporary == NULL) return 1;
    if (!source_cache_path(root, guide->path, 0, &exists, error, error_size)) return 0;
    if (exists == (guide->original != NULL)) {
        unsigned char digest[ZSHARP_SHA256_SIZE], original_digest[ZSHARP_SHA256_SIZE];
        if (!exists) return source_cache_replace(guide->temporary, guide->path, error, error_size);
        zsharp_sha256_bytes(guide->original, guide->original_size, original_digest);
        if (zsharp_sha256_file(guide->path, digest) &&
            memcmp(digest, original_digest, sizeof(digest)) == 0) {
            if (guide->remove_empty) {
                if (remove_package_file(guide->path)) return 1;
                package_error(error, error_size, "could not remove the generated guide '%s'", guide->path);
                return 0;
            }
            return source_cache_replace(guide->temporary, guide->path, error, error_size);
        }
    }
    package_error(error, error_size, "'%s' changed while packaging", guide->path);
    return 0;
}

static void free_modding_guide(ModdingGuide *guide) {
    if (guide->output != NULL) fclose(guide->output);
    if (guide->temporary != NULL) remove_temporary(guide->temporary);
    free(guide->temporary);
    free(guide->path);
    free(guide->original);
}

int zsharp_mod_definition_valid(const ZSharpProgram *program, char *error, size_t error_size) {
    const ZSharpRoom *room;
    size_t public_brains = 0;
    int imports_mod = 0;
    if (program->script_type != ZSCRIPT_MOD_DEFINITION || program->has_window ||
        program->room_count != 1) {
        package_error(error, error_size, "a .zsmod definition must declare one Mod room");
        return 0;
    }
    room = &program->rooms[0];
    if (!room->is_mod || (room->parent_name && *room->parent_name) || room->is_horde ||
        room->visibility != ZVISIBILITY_NOTICED) {
        package_error(error, error_size, "a .zsmod definition requires a top-level noticed room[Mod]");
        return 0;
    }
    for (size_t i = 0; i < room->import_count; ++i)
        if (strcmp(room->imports[i].path, "ZSharp.Mod") == 0) imports_mod = 1;
    if (!imports_mod) {
        package_error(error, error_size, "a .zsmod definition requires import ZSharp.Mod()");
        return 0;
    }
    if (zsharp_program_uses_mod_feed(program)) {
        package_error(error, error_size, "Mod.feed belongs in a .zmod submission, not a .zsmod definition");
        return 0;
    }
    for (size_t i = 0; i < room->function_count; ++i) {
        const ZSharpFunction *function = &room->functions[i];
        if (mod_handler_is_public(function)) ++public_brains;
    }
    if (!public_brains) {
        package_error(error, error_size, "a .zsmod definition requires a noticed brain");
        return 0;
    }
    return 1;
}

static int mod_paths_allowed(const ZSharpModFeed *grouped, char *error, size_t error_size) {
    for (size_t i = 0; i < grouped->path_count; ++i) {
        const char *path = grouped->paths[i];
        if (!ends_with(path, ZSHARP_SOURCE_EXTENSION) || !addon_path_allowed(path, 0)) {
            package_error(error, error_size, "Mod.feed script '%s' must be a project-relative .zsharp path", path);
            return 0;
        }
    }
    return 1;
}

static int mod_paths_packaged(const ZSharpModFeed *grouped, const PackageFileList *files,
                              char *error, size_t error_size) {
    if (!mod_paths_allowed(grouped, error, error_size)) return 0;
    for (size_t i = 0; i < grouped->path_count; ++i) {
        size_t j = 0;
        while (j < files->count && strcmp(files->items[j].relative, grouped->paths[i])) ++j;
        if (j == files->count) {
            package_error(error, error_size, "Mod.feed script '%s' is unavailable in the mod package", grouped->paths[i]);
            return 0;
        }
    }
    return 1;
}

/* Add-on sources are untrusted. Use the built-in parser directly so
 * project-native syntax providers are never loaded by an add-on build. */
static int parse_addon_source(const PackageFile *item, ZSharpProgram *program,
                              ZSharpDiagnostic *diagnostic, char *error, size_t error_size) {
    FILE *file;
    char *source;
    unsigned char hash[ZSHARP_SHA256_SIZE];
    int ok;
    const char *stem = strrchr(item->relative, '/');
    char name[256];
    size_t length;
    memset(diagnostic, 0, sizeof(*diagnostic));
    stem = stem == NULL ? item->relative : stem + 1;
    length = strlen(stem) - strlen(ZSHARP_SOURCE_EXTENSION);
    if (item->size > PACKAGE_MAX_TEXT || length == 0 || length >= sizeof(name)) {
        package_error(error, error_size, "invalid or oversized add-on script '%s'", item->relative);
        return 0;
    }
    memcpy(name, stem, length);
    name[length] = '\0';
    source = malloc((size_t)item->size + 1);
    if (source == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    file = source_cache_open(item->absolute);
    ok = file != NULL &&
        fread(source, 1, (size_t)item->size, file) == (size_t)item->size &&
        fgetc(file) == EOF && !ferror(file);
    if (file != NULL) fclose(file);
    if (ok) {
        source[item->size] = '\0';
        zsharp_sha256_bytes(source, (size_t)item->size, hash);
        ok = memcmp(hash, item->hash, sizeof(hash)) == 0 &&
             memchr(source, '\0', (size_t)item->size) == NULL;
    }
    if (ok) ok = zsharp_parse_source(source, name, program, diagnostic);
    else package_error(error, error_size, "could not verify add-on script '%s'", item->relative);
    free(source);
    return ok;
}

static int validate_sources(PackageFileList *files,
                            const ZSharpSettings *settings,
                            const char *root, int force_game,
                            PackageSourceCache *cache, const char *module_output,
                            const char **game_startup, ZSharpPackageKind kind,
                            const char *addon_target, ModdingGuide *guide,
                            ZSharpValidationContext *validation, char *error,
                            size_t error_size) {
    size_t index, source_count = files->count;
    unsigned target = cache->scope->rules->target;
    int addon = is_addon(kind);
    for (index = 0; index < source_count; index++) {
        ZSharpProgram program;
        ZSharpDiagnostic diagnostic;
        ZSharpScriptType script_type;
        const char *relative = files->items[index].relative;
        const char *absolute = files->items[index].absolute;
        char parse_error[512] = {0};
        int definition = addon_ends_with(relative, ZSHARP_MOD_DEFINITION_EXTENSION);
        if (strncmp(relative, ".zpip/", 6) == 0) continue;
        if (!definition && !ends_with(relative, ZSHARP_SOURCE_EXTENSION))
            continue;
        if (definition) {
            size_t name_length = strlen(relative) - strlen(ZSHARP_MOD_DEFINITION_EXTENSION);
            if (kind != ZSHARP_PACKAGE_GAME || settings->zsharp_version[0] < 2 ||
                ZSHARP_VERSION_MAJOR < 2 || !ends_with(relative, ZSHARP_MOD_DEFINITION_EXTENSION) ||
                !mod_definition_name(relative, name_length) || files->items[index].size > PACKAGE_MAX_TEXT) {
                package_error(error, error_size,
                    "%s: a Z# 2 game needs a root-level .zsmod definition named with an identifier (at most 1 MiB)",
                    relative);
                return 0;
            }
            if (!mod_definition_name(settings->project_id, strlen(settings->project_id))) {
                package_error(error, error_size,
                              "%s: the game PID must be an identifier usable in a Z# import", relative);
                return 0;
            }
        }
        int parsed = addon
            ? parse_addon_source(&files->items[index], &program, &diagnostic,
                                 parse_error, sizeof(parse_error))
            : parse_package_source(cache, absolute, files->items[index].hash,
                                   &program, &diagnostic, parse_error, sizeof(parse_error));
        if (!parsed) {
            if (diagnostic.message[0] != '\0')
                package_error(error, error_size, "%s:%u:%u: %s",
                              relative, diagnostic.line,
                              diagnostic.column, diagnostic.message);
            else package_error(error, error_size, "%s", parse_error);
            return 0;
        }
        if (definition != (program.script_type == ZSCRIPT_MOD_DEFINITION)) {
            package_error(error, error_size, "%s: use 'zsharp = type.script:mod' only with .zsmod definitions",
                          relative);
            zsharp_program_free(&program);
            return 0;
        }
        if (definition && !zsharp_mod_definition_valid(&program, parse_error, sizeof(parse_error))) {
            package_error(error, error_size, "%s: %s", relative, parse_error);
            zsharp_program_free(&program);
            return 0;
        }
        if (addon) {
            int allowed = program.script_type == ZSCRIPT_NORMAL && !program.has_window &&
                zsharp_bytecode_check_player_features(&program, 0, parse_error, sizeof(parse_error));
            for (size_t r = 0; allowed && r < program.room_count; ++r) {
                const ZSharpRoom *room = &program.rooms[r];
                for (size_t i = 0; i < room->import_count; ++i)
                    if (strchr(room->imports[i].path, ':') != NULL) allowed = 0;
            }
            if (!allowed) {
                package_error(error, error_size, "%s: add-on scripts must be ordinary Z# modules without foreign code or windows",
                              relative);
                zsharp_program_free(&program);
                return 0;
            }
            if (zsharp_program_uses_mod_feed(&program)) {
                ZSharpModFeed grouped;
                if (kind != ZSHARP_PACKAGE_MOD ||
                    !zsharp_mod_submission(&program, addon_target, &grouped, NULL, NULL,
                                           parse_error, sizeof(parse_error)) ||
                    !mod_paths_packaged(&grouped, files, parse_error, sizeof(parse_error))) {
                    package_error(error, error_size, "%s: %s", relative,
                                  kind == ZSHARP_PACKAGE_MOD ? parse_error : "Mod submissions require a .zmod package");
                    zsharp_program_free(&program);
                    return 0;
                }
            }
        } else if (!definition) {
            for (size_t r = 0; r < program.room_count; ++r) {
                if (!program.rooms[r].is_mod) continue;
                package_error(error, error_size, "%s: Mod submissions require a .zmod package", relative);
                zsharp_program_free(&program);
                return 0;
            }
        }
        if (target == ZSHARP_BUILD_ANDROID &&
            !zsharp_bytecode_check_player_features(&program, 0, parse_error, sizeof(parse_error))) {
            package_error(error, error_size, "%s Android build: %s Exclude the script with .zattributes.",
                          relative, parse_error);
            zsharp_program_free(&program);
            return 0;
        }
        if (strncmp(relative, "Dependencies/", 13) == 0) {
            ZSharpSettings dependency_settings;
            char *dependency_root = zsharp_project_find_root(absolute, error, error_size);
            int valid = dependency_root && zsharp_settings_load(dependency_root, &dependency_settings, &diagnostic, error, error_size);
            if (valid) {
                valid = zsharp_project_validate(&program, &dependency_settings, dependency_root, error, error_size);
                if (valid && target == ZSHARP_BUILD_SXR)
                    valid = validate_quest_native_modules(files, root, dependency_root, &program, error, error_size);
                if (valid && module_output != NULL)
                    valid = append_module_bytecode(files, &program, dependency_settings.project_id,
                                                   relative, module_output, error, error_size);
                zsharp_settings_free(&dependency_settings);
            }
            free(dependency_root);
            zsharp_program_free(&program);
            if (!valid) return 0;
            continue;
        }
        script_type = program.script_type;
        if (force_game && script_type == ZSCRIPT_NORMAL) {
            if (game_startup != NULL &&
                (*game_startup == NULL || strcmp(relative, *game_startup) < 0))
                *game_startup = relative;
            program.script_type = ZSCRIPT_GAME;
        }
        if (!zsharp_project_validate_with_context(&program, settings, root, validation, error, error_size) ||
            (target == ZSHARP_BUILD_SXR && !validate_quest_native_modules(files, root, root, &program,
                                                                        error, error_size))) {
            zsharp_program_free(&program);
            return 0;
        }
        program.script_type = script_type;
        if (definition && guide != NULL &&
            !append_modding_definition(guide, root, settings->project_id, relative,
                                       &program, error, error_size)) {
            zsharp_program_free(&program);
            return 0;
        }
        if (module_output != NULL &&
            !append_module_bytecode(files, &program, settings->project_id, relative,
                                    module_output, error, error_size)) {
            zsharp_program_free(&program);
            return 0;
        }
        zsharp_program_free(&program);
    }
    return 1;
}

static int validate_game_package(const char *root, const char *startup_relative,
                                 const PackageFileList *files,
                                 ZSharpValidationContext *validation,
                                 char *error, size_t error_size) {
    if (startup_relative == NULL) {
        package_error(error, error_size,
                      "game packages require at least one zsharp = type.script file");
        return 0;
    }
    if (!zsharp_project_validation_game(validation, root, error, error_size)) return 0;
    for (size_t index = 0; index < validation->game->object_count; index++) {
        const ZSharpPlacementScript *attachment = validation->game->objects[index].script;
        if (attachment == NULL) continue;
        for (size_t source = 0; source < attachment->source_count; source++) {
            const char *path = attachment->sources[source].relative_script;
            size_t file;
            for (file = 0; file < files->count; file++)
                if (!strcmp(files->items[file].relative, path)) break;
            if (file == files->count) {
                package_error(error, error_size, "placement script '%s' is excluded from the game package", path);
                return 0;
            }
        }
    }
    return 1;
}

static int append_startup_bytecode(PackageFileList *files,
                                   const ZSharpSettings *settings,
                                   const char *root,
                                   const char *startup_relative,
                                   int force_game,
                                   PackageSourceCache *cache,
                                   ZSharpValidationContext *validation,
                                   const char *output_path, char *error,
                                   size_t error_size) {
    ZSharpProgram program;
    ZSharpDiagnostic diagnostic;
    const unsigned char *source_hash = NULL;
    char *startup = NULL;
    int ok = 0;
    startup = join_path(root, startup_relative);
    if (startup == NULL) goto memory_error;
    for (size_t index = 0; index < files->count; index++) {
        if (strcmp(files->items[index].relative, startup_relative) == 0) {
            source_hash = files->items[index].hash;
            break;
        }
    }
    if (!parse_package_source(cache, startup, source_hash, &program, &diagnostic,
                               error, error_size)) {
        if (diagnostic.message[0] != '\0')
            package_error(error, error_size, "%s:%u:%u: %s",
                          startup_relative, diagnostic.line,
                          diagnostic.column, diagnostic.message);
        goto done;
    }
    if (force_game) program.script_type = ZSCRIPT_GAME;
    else if (!zsharp_project_validate_with_context(&program, settings, root, validation, error,
                                                   error_size)) {
        zsharp_program_free(&program);
        goto done;
    }
    if (output_path == NULL) {
        zsharp_program_free(&program);
        ok = 1;
        goto done;
    }
    /* Console scripts resolve calls to their own private brains by file stem.
     * Console.Startup already supplies their full project-relative path. */
    if (!settings->console_startup) {
        free(program.source_name);
        program.source_name = copy_text(startup_relative);
        if (program.source_name == NULL) {
            zsharp_program_free(&program);
            goto memory_error;
        }
    }
    ok = append_program_bytecode(files, &program, settings->project_id,
                                 ZSHARP_PACKAGE_STARTUP_BYTECODE, output_path, error, error_size);
    zsharp_program_free(&program);
    goto done;
memory_error:
    package_error(error, error_size, "out of memory");
done:
    free(startup);
    return ok;
}

void zsharp_package_info_free(ZSharpPackageInfo *info) {
    if (info == NULL) return;
    free(info->project_id);
    free(info->project_name);
    free(info->target_game_id);
    memset(info, 0, sizeof(*info));
}

static int read_header(FILE *file, ZSharpPackageInfo *info, char *error,
                       size_t error_size) {
    unsigned char magic[PACKAGE_MAGIC_SIZE];
    uint32_t format;
    uint32_t kind;
    size_t index;
    memset(info, 0, sizeof(*info));
    if (fread(magic, 1, sizeof(magic), file) != sizeof(magic) ||
        memcmp(magic, PACKAGE_MAGIC, sizeof(magic)) != 0 ||
        !read_u32(file, &format) || format != PACKAGE_FORMAT ||
        !read_u32(file, &kind) ||
        (kind != ZSHARP_PACKAGE_APP && kind != ZSHARP_PACKAGE_GAME &&
         !is_addon((ZSharpPackageKind)kind))) {
        package_error(error, error_size, "not a supported Z# package");
        return 0;
    }
    info->kind = (ZSharpPackageKind)kind;
    for (index = 0; index < 4; index++) {
        if (!read_u32(file, &info->version[index])) goto truncated;
    }
    info->project_id = read_text(file);
    info->project_name = read_text(file);
    if (info->project_id == NULL || info->project_name == NULL ||
        !read_u32(file, &info->file_count) ||
        info->file_count == 0 || info->file_count > PACKAGE_MAX_FILES) {
        goto truncated;
    }
    return 1;
truncated:
    zsharp_package_info_free(info);
    package_error(error, error_size, "Z# package header is truncated or invalid");
    return 0;
}

static uint16_t zip_u16(const unsigned char *bytes) {
    return (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
}

static uint32_t zip_u32(const unsigned char *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int zip_eocd(FILE *file, uint16_t *entry_count,
                    uint32_t *central_offset, char *error,
                    size_t error_size) {
    long file_size;
    size_t search_size;
    unsigned char *tail;
    size_t position;
    size_t comment_length = strlen(SOURCE_ZIP_COMMENT);
    if (fseek(file, 0, SEEK_END) != 0 || (file_size = ftell(file)) < 22) {
        package_error(error, error_size,
                      "unbytecoded package has no ZIP directory");
        return 0;
    }
    search_size = (size_t)file_size;
    if (search_size > 22u + UINT16_MAX) search_size = 22u + UINT16_MAX;
    tail = (unsigned char *)malloc(search_size);
    if (tail == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    if (fseek(file, file_size - (long)search_size, SEEK_SET) != 0 ||
        fread(tail, 1, search_size, file) != search_size) {
        free(tail);
        package_error(error, error_size,
                      "could not read the unbytecoded package directory");
        return 0;
    }
    position = search_size - 22;
    for (;;) {
        if (zip_u32(tail + position) == 0x06054b50u) {
            uint16_t comment_size = zip_u16(tail + position + 20);
            uint16_t entries = zip_u16(tail + position + 10);
            uint32_t central_size = zip_u32(tail + position + 12);
            uint32_t offset = zip_u32(tail + position + 16);
            uint64_t eocd_absolute = (uint64_t)file_size - search_size +
                                     position;
            if (zip_u16(tail + position + 4) == 0 &&
                zip_u16(tail + position + 6) == 0 &&
                zip_u16(tail + position + 8) == entries && entries > 0 &&
                position + 22u + comment_size == search_size &&
                comment_size == comment_length &&
                memcmp(tail + position + 22, SOURCE_ZIP_COMMENT,
                       comment_length) == 0 &&
                (uint64_t)offset + central_size == eocd_absolute) {
                *entry_count = entries;
                *central_offset = offset;
                free(tail);
                return 1;
            }
        }
        if (position == 0) break;
        position--;
    }
    free(tail);
    package_error(error, error_size,
                  "not a Z# unbytecoded source package");
    return 0;
}

static int zip_local_header(FILE *file, char **relative, uint32_t *size,
                            uint32_t *crc, char *error,
                            size_t error_size) {
    uint32_t signature;
    uint16_t version;
    uint16_t flags;
    uint16_t method;
    uint16_t ignored;
    uint32_t compressed_size;
    uint16_t name_length;
    uint16_t extra_length;
    char *name;
    if (!read_u32(file, &signature) || signature != 0x04034b50u ||
        !read_u16(file, &version) || !read_u16(file, &flags) ||
        !read_u16(file, &method) || !read_u16(file, &ignored) ||
        !read_u16(file, &ignored) || !read_u32(file, crc) ||
        !read_u32(file, &compressed_size) || !read_u32(file, size) ||
        !read_u16(file, &name_length) || !read_u16(file, &extra_length)) {
        package_error(error, error_size,
                      "unbytecoded package has a truncated ZIP entry");
        return 0;
    }
    if (version > 20 || (flags & ~0x0800u) != 0 || method != 0 ||
        compressed_size != *size || name_length == 0 ||
        *size > (uint32_t)LONG_MAX) {
        package_error(error, error_size,
                      "unbytecoded package uses unsupported ZIP features");
        return 0;
    }
    name = (char *)malloc((size_t)name_length + 1);
    if (name == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    if (fread(name, 1, name_length, file) != name_length ||
        fseek(file, extra_length, SEEK_CUR) != 0) {
        free(name);
        package_error(error, error_size,
                      "unbytecoded package has a truncated ZIP entry");
        return 0;
    }
    name[name_length] = '\0';
    if (memchr(name, '\0', name_length) != NULL || !safe_relative_path(name) || name[name_length - 1] == '/') {
        free(name);
        package_error(error, error_size,
                      "unbytecoded package contains an unsafe ZIP path");
        return 0;
    }
    *relative = name;
    return 1;
}

static ZSharpPackageKind package_kind(const char *path) {
    if (ends_with(path, ".zapp")) return ZSHARP_PACKAGE_APP;
    if (ends_with(path, ".zgame")) return ZSHARP_PACKAGE_GAME;
    if (ends_with(path, ".zpackage")) return ZSHARP_PACKAGE_PACK;
    if (addon_ends_with(path, ".zmod")) return ZSHARP_PACKAGE_MOD;
    if (addon_ends_with(path, ".zdlc")) return ZSHARP_PACKAGE_DLC;
    return 0;
}

static int read_addon_stream(FILE *file, ZSharpPackageInfo *info,
                             const char *requested, char **asset,
                             const ZSharpModFeed *grouped,
                             char *error, size_t error_size) {
    char *prior = NULL, *relative = NULL, *text = NULL;
    uint64_t total = 0;
    int have_settings = 0, ok = 0;
    int found_paths[ZSHARP_MOD_FEED_LIMIT] = {0};
    if (!safe_addon_id(info->project_id) || info->file_count < 2) {
        package_error(error, error_size, "invalid game add-on header");
        return 0;
    }
    for (uint32_t index = 0; index < info->file_count; ++index) {
        uint64_t size;
        unsigned char expected[ZSHARP_SHA256_SIZE];
        int manifest = index == 0, settings, wanted;
        relative = read_text(file);
        if (!relative || !addon_path_allowed(relative, 1) ||
            (manifest ? strcmp(relative, ZSHARP_PACKAGE_ADDON_MANIFEST) != 0
                      : addon_path_compare(prior, relative) >= 0) ||
            !read_u64(file, &size) || size > PACKAGE_MAX_TOTAL - total ||
            fread(expected, 1, sizeof(expected), file) != sizeof(expected)) {
            package_error(error, error_size, "game add-on has an invalid or duplicate entry");
            goto done;
        }
        total += size;
        settings = strcmp(relative, ZSHARP_SETTINGS_FILE) == 0;
        wanted = requested && strcmp(relative, requested) == 0;
        if (grouped && ends_with(relative, ZSHARP_SOURCE_EXTENSION)) {
            for (size_t i = 0; i < grouped->path_count; ++i)
                if (strcmp(relative, grouped->paths[i]) == 0) found_paths[i] = 1;
        }
        if (manifest || settings || wanted) {
            unsigned char actual[ZSHARP_SHA256_SIZE];
            if (size > (manifest ? ADDON_MAX_MANIFEST : PACKAGE_MAX_TEXT)) {
                package_error(error, error_size, "game add-on text entry '%s' is too large", relative);
                goto done;
            }
            text = malloc((size_t)size + 1);
            if (!text) {
                package_error(error, error_size, "out of memory");
                goto done;
            }
            if (fread(text, 1, (size_t)size, file) != size) {
                package_error(error, error_size, "game add-on entry '%s' is truncated", relative);
                goto done;
            }
            text[(size_t)size] = '\0';
            zsharp_sha256_bytes(text, (size_t)size, actual);
            if (memcmp(expected, actual, sizeof(actual)) != 0 || memchr(text, '\0', (size_t)size)) {
                package_error(error, error_size, "game add-on text entry '%s' failed integrity or text validation", relative);
                goto done;
            }
            if (manifest) {
                info->target_game_id = parse_addon_manifest(text, (size_t)size, info->project_id, error, error_size);
                if (!info->target_game_id) goto done;
            } else if (settings) {
                ZSharpSettings project;
                ZSharpDiagnostic diagnostic = {0};
                int matches;
                if (!zsharp_settings_parse_source(text, &project, &diagnostic, error, error_size)) {
                    package_error(error, error_size, "game add-on settings are invalid: %s", diagnostic.message);
                    goto done;
                }
                matches = validate_addon_settings(&project, error, error_size) &&
                          strcmp(project.project_id, info->project_id) == 0 &&
                          strcmp(project.project_name, info->project_name) == 0 &&
                          memcmp(project.version, info->version, sizeof(info->version)) == 0;
                zsharp_settings_free(&project);
                if (!matches) {
                    if (error != NULL && error_size > 0 && error[0] == '\0')
                        package_error(error, error_size, "game add-on settings do not match its package header");
                    goto done;
                }
                have_settings = 1;
            } else {
                *asset = text;
                text = NULL;
            }
            free(text);
            text = NULL;
        } else {
            ZSharpSha256 hash;
            unsigned char buffer[64 * 1024];
            unsigned char actual[ZSHARP_SHA256_SIZE];
            zsharp_sha256_init(&hash);
            while (size > 0) {
                size_t count = size < sizeof(buffer) ? (size_t)size : sizeof(buffer);
                if (fread(buffer, 1, count, file) != count) {
                    package_error(error, error_size, "game add-on entry '%s' is truncated", relative);
                    goto done;
                }
                zsharp_sha256_update(&hash, buffer, count);
                size -= count;
            }
            zsharp_sha256_final(&hash, actual);
            if (memcmp(expected, actual, sizeof(actual)) != 0) {
                package_error(error, error_size, "game add-on entry '%s' failed integrity verification", relative);
                goto done;
            }
        }
        free(prior);
        prior = relative;
        relative = NULL;
    }
    if (!have_settings || fgetc(file) != EOF || ferror(file)) {
        package_error(error, error_size, "game add-on is missing settings or has trailing data");
    } else if (requested && !*asset) {
        package_error(error, error_size, "add-on entry '%s' is unavailable", requested);
    } else {
        for (size_t i = 0; grouped && i < grouped->path_count; ++i) {
            if (found_paths[i]) continue;
            package_error(error, error_size, "Mod.feed script '%s' is unavailable in the mod package",
                          grouped->paths[i]);
            goto done;
        }
        ok = 1;
    }
done:
    free(text);
    free(relative);
    free(prior);
    if (!ok && asset != NULL) {
        free(*asset);
        *asset = NULL;
    }
    return ok;
}

static int read_package_kind_matches(const char *path, ZSharpPackageKind kind,
                                     char *error, size_t error_size) {
    ZSharpPackageKind expected = package_kind(path);
    if ((is_addon(kind) || is_addon(expected)) && expected != kind) {
        package_error(error, error_size, "game add-on extension does not match the package type");
        return 0;
    }
    return 1;
}

static int read_source_zip_info(FILE *file, const char *package_path,
                                ZSharpPackageInfo *info, char *error,
                                size_t error_size) {
    uint16_t entry_count;
    uint32_t central_offset;
    uint16_t index;
    int settings_found = 0;
    ZSharpSettings settings;
    ZSharpPackageKind kind = package_kind(package_path);
    memset(info, 0, sizeof(*info));
    zsharp_settings_init(&settings);
    if (kind == 0 ||
        !zip_eocd(file, &entry_count, &central_offset, error, error_size) ||
        fseek(file, 0, SEEK_SET) != 0) return 0;
    for (index = 0; index < entry_count; index++) {
        char *relative = NULL;
        uint32_t size;
        uint32_t expected_crc;
        if (!zip_local_header(file, &relative, &size, &expected_crc, error,
                              error_size)) goto failed;
        if (strcmp(relative, ZSHARP_SETTINGS_FILE) == 0) {
            char *source;
            ZSharpDiagnostic diagnostic;
            uint32_t actual_crc;
            if (settings_found || size > PACKAGE_MAX_TEXT) {
                free(relative);
                package_error(error, error_size,
                              "unbytecoded package has invalid project settings");
                goto failed;
            }
            source = (char *)malloc((size_t)size + 1);
            if (source == NULL) {
                free(relative);
                package_error(error, error_size, "out of memory");
                goto failed;
            }
            if (fread(source, 1, size, file) != size) {
                free(source);
                free(relative);
                package_error(error, error_size,
                              "unbytecoded package data is truncated");
                goto failed;
            }
            source[size] = '\0';
            actual_crc = zsharp_crc32_update(0, (const unsigned char *)source, size);
            if (actual_crc != expected_crc ||
                !zsharp_settings_parse_source(source, &settings, &diagnostic,
                                              error, error_size)) {
                if (actual_crc == expected_crc &&
                    diagnostic.message[0] != '\0')
                    package_error(error, error_size,
                                  "packaged project.zsettings:%u:%u: %s",
                                  diagnostic.line, diagnostic.column,
                                  diagnostic.message);
                free(source);
                free(relative);
                goto failed;
            }
            free(source);
            settings_found = 1;
        } else if (fseek(file, (long)size, SEEK_CUR) != 0) {
            free(relative);
            package_error(error, error_size,
                          "unbytecoded package data is truncated");
            goto failed;
        }
        free(relative);
    }
    if (!settings_found || ftell(file) != (long)central_offset) {
        package_error(error, error_size,
                      "unbytecoded package directory does not match its files");
        goto failed;
    }
    info->project_id = copy_text(settings.project_id);
    info->project_name = copy_text(settings.project_name);
    info->kind = kind;
    memcpy(info->version, settings.version, sizeof(info->version));
    info->file_count = entry_count;
    info->source_package = 1;
    zsharp_settings_free(&settings);
    if (info->project_id == NULL || info->project_name == NULL) {
        zsharp_package_info_free(info);
        package_error(error, error_size, "out of memory");
        return 0;
    }
    return 1;
failed:
    zsharp_settings_free(&settings);
    zsharp_package_info_free(info);
    return 0;
}

int zsharp_package_read_info(const char *package_path, ZSharpPackageInfo *info,
                             char *error, size_t error_size) {
    FILE *file = fopen(package_path, "rb");
    unsigned char prefix[4];
    int ok;
    memset(info, 0, sizeof(*info));
    if (file == NULL) {
        package_error(error, error_size, "could not open '%s'", package_path);
        return 0;
    }
    if (fread(prefix, 1, sizeof(prefix), file) != sizeof(prefix) ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        package_error(error, error_size, "package header is truncated");
        return 0;
    }
    if (zip_u32(prefix) == 0x04034b50u) {
        if (is_addon(package_kind(package_path))) {
            package_error(error, error_size, "game add-ons must be compiled packages");
            ok = 0;
        } else ok = read_source_zip_info(file, package_path, info, error, error_size);
    } else {
        ok = read_header(file, info, error, error_size) &&
             read_package_kind_matches(package_path, info->kind, error, error_size);
        if (ok && is_addon(info->kind))
            ok = read_addon_stream(file, info, NULL, NULL, NULL, error, error_size);
    }
    fclose(file);
    if (!ok) zsharp_package_info_free(info);
    return ok;
}

static int read_addon_text(const char *archive, const char *expected_game_id,
    const char *expected_addon_id, ZSharpPackageKind kind, const char *relative,
    char **contents, const ZSharpModFeed *grouped, char *error, size_t error_size) {
    ZSharpPackageInfo info = {0};
    FILE *file;
    int ok = 0;
    *contents = NULL;
    file = fopen(archive, "rb");
    if (file == NULL) {
        package_error(error, error_size, "could not open installed add-on");
        return 0;
    }
    if (read_header(file, &info, error, error_size) &&
        read_package_kind_matches(archive, info.kind, error, error_size)) {
        if (info.kind != kind) {
            package_error(error, error_size, "installed add-on does not match the requested package kind");
        } else if (read_addon_stream(file, &info, relative, contents, grouped, error, error_size)) {
            ok = strcmp(info.target_game_id, expected_game_id) == 0 &&
                 strcmp(info.project_id, expected_addon_id) == 0;
            if (!ok) {
                free(*contents);
                *contents = NULL;
                package_error(error, error_size, "installed add-on does not match the requested game and add-on IDs");
            }
        }
    }
    fclose(file);
    zsharp_package_info_free(&info);
    return ok;
}

int zsharp_package_read_addon_text(const char *archive, const char *expected_game_id,
    const char *expected_addon_id, const char *relative,
    char **contents, char *error, size_t error_size) {
    *contents = NULL;
    if (!addon_path_allowed(relative, 0) || addon_ends_with(relative, ZSHARP_SOURCE_EXTENSION) ||
        addon_ends_with(relative, ".zsettings") || !strcmp(relative, ZSHARP_PACKAGE_ADDON_MANIFEST)) {
        package_error(error, error_size, "DLC.readText requires a public asset path");
        return 0;
    }
    return read_addon_text(archive, expected_game_id, expected_addon_id, ZSHARP_PACKAGE_DLC,
                           relative, contents, NULL, error, error_size);
}

int zsharp_package_read_mod_module(const char *archive, const char *game_id,
    const char *addon_id, const char *module, char **source, char *error,
    size_t error_size) {
    *source = NULL;
    if (!module || !ends_with(module, ZSHARP_SOURCE_EXTENSION) || !addon_path_allowed(module, 0)) {
        package_error(error, error_size, "Mod.run requires an explicit project-relative .zsharp module path");
        return 0;
    }
    return read_addon_text(archive, game_id, addon_id, ZSHARP_PACKAGE_MOD, module,
                           source, NULL, error, error_size);
}

int zsharp_package_check_mod_paths(const char *archive, const char *game_id,
    const char *addon_id, const char *module, const char *expected_source,
    const ZSharpModFeed *grouped, char *error, size_t error_size) {
    char *source = NULL;
    if (!mod_paths_allowed(grouped, error, error_size) ||
        !read_addon_text(archive, game_id, addon_id, ZSHARP_PACKAGE_MOD, module,
                         &source, grouped, error, error_size)) return 0;
    int matches = strcmp(source, expected_source) == 0;
    free(source);
    if (!matches)
        package_error(error, error_size, "installed mod changed while reading Mod.feed");
    return matches;
}

static int package_startup_valid(const ZSharpSettings *settings, ZSharpPackageKind kind,
                                 unsigned target, char *error, size_t error_size) {
    if (settings->console_startup && (kind != ZSHARP_PACKAGE_APP || target != 0)) {
        package_error(error, error_size, "Console requires a desktop app package");
        return 0;
    }
    if (settings->console_startup && !safe_relative_path(settings->console_startup)) {
        package_error(error, error_size, "Console Startup requires a safe relative script path");
        return 0;
    }
    if (kind == ZSHARP_PACKAGE_APP && !settings->console_startup &&
        !settings->window_startup && !settings->native_target_count) {
        package_error(error, error_size,
                      "app packages require a Window Startup, Console Startup or Native target");
        return 0;
    }
    return 1;
}

static int create_bytecoded_package(const char *project_path, const char *output_path,
                                     BytecodedBuild build, char *error, size_t error_size) {
    ZSharpPackageKind kind = build.kind;
    char *root = NULL;
    char *temporary = NULL;
    char *stamp_path = NULL, *addon_target = NULL;
    const char *startup_relative = NULL;
    PackageFileList files = {0};
    ModdingGuide guide = {0};
    ZSharpValidationContext validation = {0};
    PackageSourceCache cache = {0};
    PackageRules rules = {.target = build.target};
    PackageFileScope scope = {NULL, &rules};
    ZSharpProjectFileFilter project_filter = {&scope, source_excluded_for_target};
    const ZSharpProjectFileFilter *previous_filter;
    PackageStamp stamp;
    ZSharpSourceCache cache_scope = { &cache, parse_package_import };
    const ZSharpSourceCache *previous_cache;
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic;
    FILE *output = NULL;
    uint64_t total = 0;
    size_t index;
    int ok = 0, reuse, record_stamp, guide_changed = 0, addon = is_addon(kind);
    if (kind == 0 || kind == ZSHARP_PACKAGE_PACK) {
        package_error(error, error_size,
                      "package output must end in .zapp, .zgame, .zmod, or .zdlc");
        return 0;
    }
    root = zsharp_project_find_root(project_path, error, error_size);
    if (root == NULL) return 0;
    if (!zsharp_settings_load(root, &settings, &diagnostic, error, error_size)) {
        if (diagnostic.message[0] != '\0')
            package_error(error, error_size, "project.zsettings:%u:%u: %s",
                          diagnostic.line, diagnostic.column,
                          diagnostic.message);
        free(root);
        return 0;
    }
    if ((addon && !validate_addon_settings(&settings, error, error_size)) ||
        !package_startup_valid(&settings, kind, build.target, error, error_size) ||
        (!settings.console_startup && !zsharp_project_validate_settings(&settings, root, error,
                                                                        error_size))) {
        zsharp_settings_free(&settings);
        free(root);
        return 0;
    }
    prepare_package_source_cache(&cache, root);
    scope.root = root;
    cache.scope = &scope;
    previous_cache = zsharp_project_use_source_cache(&cache_scope);
    previous_filter = zsharp_project_use_file_filter(&project_filter);
    if (!package_rules_load(&rules, root, &settings, error, error_size) ||
        (!addon && !prepare_package_dependencies(root, &rules, error, error_size)) ||
        !collect_package_files(root, &settings, &rules, &files, error, error_size))
        goto done;
    if (addon) {
        char manifest[ADDON_MAX_MANIFEST + 1];
        size_t length;
        int valid;
        FILE *source;
        qsort(files.items, files.count, sizeof(*files.items), compare_addon_files);
        if (!require_packaged_file(&files, ZSHARP_PACKAGE_ADDON_MANIFEST, error, error_size))
            goto done;
        for (index = 0; index < files.count; ++index) {
            const char *relative = files.items[index].relative;
            if (!addon_path_allowed(relative, 0) ||
                (index && compare_addon_files(&files.items[index - 1], &files.items[index]) == 0)) {
                package_error(error, error_size, "invalid or duplicate add-on path '%s'", relative);
                goto done;
            }
        }
        source = source_cache_open(files.items[0].absolute);
        if (!source) {
            package_error(error, error_size, "could not read %s", ZSHARP_PACKAGE_ADDON_MANIFEST);
            goto done;
        }
        length = fread(manifest, 1, sizeof(manifest), source);
        valid = !ferror(source) && length <= ADDON_MAX_MANIFEST;
        fclose(source);
        if (!valid) {
            package_error(error, error_size, "%s is too large or unreadable", ZSHARP_PACKAGE_ADDON_MANIFEST);
            goto done;
        }
        addon_target = parse_addon_manifest(manifest, length, settings.project_id, error, error_size);
        if (!addon_target) goto done;
        cache.addon_files = &files;
    }
    if (build.quest_payload != NULL &&
        !append_game_variant(&files, ZSHARP_PACKAGE_QUEST_VARIANT, build.quest_payload,
                             &settings, error, error_size)) goto done;
    if (build.android_payload != NULL &&
        !append_game_variant(&files, ZSHARP_PACKAGE_ANDROID_VARIANT, build.android_payload,
                             &settings, error, error_size)) goto done;
    if (kind == ZSHARP_PACKAGE_APP && settings.native_target_count == 0)
        startup_relative = settings.console_startup ? settings.console_startup : settings.window_startup;
    qsort(files.items, files.count, sizeof(*files.items), compare_files);
    if (!build.transient && !addon)
        stamp_path = package_stamp_path(&cache, output_path, &files, kind,
                                        startup_relative, &stamp);
    reuse = package_stamp_matches(stamp_path, output_path, &stamp);
    if (!validate_sources(&files, &settings, root, kind == ZSHARP_PACKAGE_GAME,
                          &cache, !reuse && (startup_relative != NULL ||
                                             kind == ZSHARP_PACKAGE_GAME || addon) ? output_path : NULL,
                          kind == ZSHARP_PACKAGE_GAME ? &startup_relative : NULL,
                          kind, addon_target, &guide, &validation, error, error_size))
        goto done;
    if (kind == ZSHARP_PACKAGE_GAME &&
        !validate_game_package(root, startup_relative, &files, &validation, error, error_size))
        goto done;
    if (kind == ZSHARP_PACKAGE_GAME &&
        !finish_modding_guide(&guide, root, &rules, &files, &guide_changed, error, error_size))
        goto done;
    if (startup_relative != NULL &&
        (!reuse || kind != ZSHARP_PACKAGE_GAME) &&
        !append_startup_bytecode(&files, &settings, root, startup_relative,
                                 kind == ZSHARP_PACKAGE_GAME, &cache, &validation,
                                 reuse ? NULL : output_path,
                                 error, error_size))
        goto done;
    if (reuse && !cache.has_dynamic_syntax && !guide_changed) {
        ok = build.transient || publish_modding_guide(&guide, root, error, error_size);
        goto done;
    }
    if (reuse) {
        if ((startup_relative != NULL &&
             !validate_sources(&files, &settings, root, kind == ZSHARP_PACKAGE_GAME,
                               &cache, output_path, NULL, kind, NULL, NULL,
                               &validation, error, error_size)) ||
            (startup_relative != NULL &&
             !append_startup_bytecode(&files, &settings, root, startup_relative,
                                      kind == ZSHARP_PACKAGE_GAME, &cache, &validation,
                                      output_path, error, error_size)))
            goto done;
    }
    qsort(files.items, files.count, sizeof(*files.items),
          addon ? compare_addon_files : compare_files);
    if (guide_changed && !build.transient && !addon) {
        free(stamp_path);
        stamp_path = package_stamp_path(&cache, output_path, &files, kind, NULL, &stamp);
    }
    for (index = 0; index < files.count; index++) {
        if (UINT64_MAX - total < files.items[index].size ||
            (total += files.items[index].size) > PACKAGE_MAX_TOTAL) {
            package_error(error, error_size, "package contents exceed 32 GiB");
            goto done;
        }
    }
    output = source_cache_temporary(output_path, &temporary);
    if (output == NULL) {
        package_error(error, error_size, "could not stage '%s'", output_path);
        goto done;
    }
    if (fwrite(PACKAGE_MAGIC, 1, PACKAGE_MAGIC_SIZE, output) !=
            PACKAGE_MAGIC_SIZE ||
        !write_u32(output, PACKAGE_FORMAT) || !write_u32(output, kind))
        goto write_failed;
    for (index = 0; index < 4; index++)
        if (!write_u32(output, settings.version[index])) goto write_failed;
    if (!write_text(output, settings.project_id) ||
        !write_text(output, settings.project_name) ||
        !write_u32(output, (uint32_t)files.count)) goto write_failed;
    for (index = 0; index < files.count; index++) {
        PackageFile *item = &files.items[index];
        if (!write_text(output, item->relative) ||
            !write_u64(output, item->size) ||
            fwrite(item->hash, 1, sizeof(item->hash), output) !=
                sizeof(item->hash)) goto write_failed;
        if (!copy_package_file(item, output, 0)) {
            package_error(error, error_size,
                          "could not copy '%s' with its expected digest; check for concurrent edits",
                          item->relative);
            goto done;
        }
    }
    if (fclose(output) != 0) {
        output = NULL;
        goto write_failed_closed;
    }
    output = NULL;
    record_stamp = stamp_path != NULL && !cache.has_dynamic_syntax &&
                   zsharp_sha256_file(temporary, stamp.output);
    if (!source_cache_replace(temporary, output_path, error, error_size))
        goto done;
    if (!build.transient && !publish_modding_guide(&guide, root, error, error_size))
        goto done;
    if (record_stamp) save_package_stamp(&cache, stamp_path, &stamp);
    ok = 1;
    goto done;
write_failed:
    fclose(output);
    output = NULL;
write_failed_closed:
    package_error(error, error_size, "could not write '%s'", output_path);
done:
    if (output != NULL) fclose(output);
    if (!ok && temporary != NULL) remove_temporary(temporary);
    free(temporary);
    free(stamp_path);
    free(addon_target);
    if (getenv("ZSHARP_PACKAGE_PROFILE") != NULL)
        fprintf(stderr, "package validation: game model loads=%zu, placements=%zu\n",
                validation.game_model_loads, validation.game == NULL ? 0 : validation.game->object_count);
    finish_package_source_cache(&cache, previous_cache);
    zsharp_project_use_file_filter(previous_filter);
    package_rules_free(&rules);
    zsharp_project_validation_free(&validation);
    file_list_free(&files);
    free_modding_guide(&guide);
    zsharp_settings_free(&settings);
    free(root);
    return ok;
}

int zsharp_package_create(const char *project_path, const char *output_path,
                          char *error, size_t error_size) {
    BytecodedBuild build = {.kind = package_kind(output_path)};
    return create_bytecoded_package(project_path, output_path, build, error, error_size);
}

static int stage_game_variant(const char *root, const char *output_path, unsigned target,
                              char **path, char *error, size_t error_size) {
    FILE *reservation = source_cache_temporary(output_path, path);
    if (reservation == NULL) {
        package_error(error, error_size, "could not stage a mobile game build");
        return 0;
    }
    if (fclose(reservation) != 0) {
        package_error(error, error_size, "could not close the mobile game staging file");
        return 0;
    }
    BytecodedBuild build = {.kind = ZSHARP_PACKAGE_GAME, .target = target, .transient = 1};
    return create_bytecoded_package(root, *path, build, error, error_size);
}

static int create_universal_game(const char *root, const char *output_path,
                                 char *error, size_t error_size) {
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic;
    if (!zsharp_settings_load(root, &settings, &diagnostic, error, error_size)) {
        if (diagnostic.message[0] != '\0')
            package_error(error, error_size, "project.zsettings:%u:%u: %s", diagnostic.line,
                          diagnostic.column, diagnostic.message);
        return 0;
    }
    int quest = settings.xr_allowed;
    int android = (settings.allowed_devices & ZSHARP_DEVICE_ANDROID) != 0;
    zsharp_settings_free(&settings);
    if (!quest && !android) {
        package_error(error, error_size, "universal packages require XR: true or Android: true in AllowedDevices");
        return 0;
    }
    char *quest_path = NULL;
    char *android_path = NULL;
    int ok = (!quest || stage_game_variant(root, output_path, ZSHARP_BUILD_SXR, &quest_path, error, error_size)) &&
             (!android || stage_game_variant(root, output_path, ZSHARP_BUILD_ANDROID, &android_path, error, error_size));
    BytecodedBuild desktop = {.kind = ZSHARP_PACKAGE_GAME, .quest_payload = quest_path,
                             .android_payload = android_path};
    if (ok) ok = create_bytecoded_package(root, output_path, desktop, error, error_size);
    if (quest_path != NULL) remove_temporary(quest_path);
    if (android_path != NULL) remove_temporary(android_path);
    free(quest_path);
    free(android_path);
    return ok;
}

static int write_zip_local_header(FILE *output, const PackageFile *item) {
    size_t name_length = strlen(item->relative);
    return name_length <= UINT16_MAX &&
           write_u32(output, 0x04034b50u) && write_u16(output, 20) &&
           write_u16(output, 0x0800u) && write_u16(output, 0) &&
           write_u16(output, 0x6000u) && write_u16(output, 0x5d19u) &&
           write_u32(output, item->zip_crc) &&
           write_u32(output, (uint32_t)item->size) &&
           write_u32(output, (uint32_t)item->size) &&
           write_u16(output, (uint16_t)name_length) &&
           write_u16(output, 0) &&
           fwrite(item->relative, 1, name_length, output) == name_length;
}

static int write_zip_central_header(FILE *output, const PackageFile *item) {
    size_t name_length = strlen(item->relative);
    return name_length <= UINT16_MAX &&
           write_u32(output, 0x02014b50u) && write_u16(output, 20) &&
           write_u16(output, 20) && write_u16(output, 0x0800u) &&
           write_u16(output, 0) && write_u16(output, 0x6000u) &&
           write_u16(output, 0x5d19u) && write_u32(output, item->zip_crc) &&
           write_u32(output, (uint32_t)item->size) &&
           write_u32(output, (uint32_t)item->size) &&
           write_u16(output, (uint16_t)name_length) &&
           write_u16(output, 0) && write_u16(output, 0) &&
           write_u16(output, 0) && write_u16(output, 0) &&
           write_u32(output, 0) && write_u32(output, item->zip_offset) &&
           fwrite(item->relative, 1, name_length, output) == name_length;
}

static int create_source_zip(const char *project_path,
                             const char *output_path, unsigned build_target, int kernel_library, char *error,
                             size_t error_size) {
    ZSharpPackageKind kind = package_kind(output_path);
    char *root = NULL;
    char *temporary = NULL;
    const char *game_startup = NULL;
    PackageFileList files = {0};
    ModdingGuide guide = {0};
    ZSharpValidationContext validation = {0};
    PackageSourceCache cache = {0};
    PackageRules rules = {.target = build_target == ZSHARP_BUILD_UNIVERSAL ? 0 : build_target,
                          .source_dependency = kind == ZSHARP_PACKAGE_PACK,
                          .kernel_library = kernel_library,
                          .universal_source = build_target == ZSHARP_BUILD_UNIVERSAL};
    PackageFileScope scope = {NULL, &rules};
    ZSharpProjectFileFilter project_filter = {&scope, source_excluded_for_target};
    const ZSharpProjectFileFilter *previous_filter;
    ZSharpSourceCache cache_scope = { &cache, parse_package_import };
    const ZSharpSourceCache *previous_cache;
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic;
    FILE *output = NULL;
    size_t index;
    long central_offset;
    long central_end;
    size_t comment_length = strlen(SOURCE_ZIP_COMMENT);
    int ok = 0, guide_changed = 0;
    root = zsharp_project_find_root(project_path, error, error_size);
    if (root == NULL) return 0;
    if (!zsharp_settings_load(root, &settings, &diagnostic, error,
                              error_size)) {
        if (diagnostic.message[0] != '\0')
            package_error(error, error_size, "project.zsettings:%u:%u: %s",
                          diagnostic.line, diagnostic.column,
                          diagnostic.message);
        free(root);
        return 0;
    }
    if (!kernel_library) prepare_package_source_cache(&cache, root);
    scope.root = root;
    cache.scope = &scope;
    previous_cache = zsharp_project_use_source_cache(&cache_scope);
    previous_filter = zsharp_project_use_file_filter(&project_filter);
    if (!kernel_library && (!package_startup_valid(&settings, kind, build_target, error, error_size) ||
        (!settings.console_startup && !zsharp_project_validate_settings(&settings, root, error,
                                                                        error_size)))) {
        goto done;
    }
    if (!package_rules_load(&rules, root, &settings, error, error_size) ||
        (!kernel_library && !prepare_package_dependencies(root, &rules, error, error_size)) ||
        !collect_package_files(root, &settings, &rules, &files, error, error_size))
        goto done;
    if (kernel_library) {
        for (index = 0; index < files.count; ++index) {
            if (addon_ends_with(files.items[index].relative, ".zkern")) {
                package_error(error, error_size, "kernel source libraries must not contain Kernel.zkern descriptors");
                goto done;
            }
        }
        qsort(files.items, files.count, sizeof(*files.items), compare_kernel_files);
        for (index = 1; index < files.count; ++index) {
            if (!compare_kernel_files(&files.items[index - 1], &files.items[index])) {
                package_error(error, error_size, "duplicate kernel source package path '%s'", files.items[index].relative);
                goto done;
            }
        }
    } else {
        qsort(files.items, files.count, sizeof(*files.items), compare_files);
        if (!validate_sources(&files, &settings, root, kind == ZSHARP_PACKAGE_GAME,
                              &cache, NULL, &game_startup, kind, NULL, &guide, &validation, error, error_size))
            goto done;
        if (kind == ZSHARP_PACKAGE_GAME &&
            !validate_game_package(root, game_startup, &files, &validation, error, error_size))
            goto done;
        if (kind == ZSHARP_PACKAGE_GAME &&
            !finish_modding_guide(&guide, root, &rules, &files, &guide_changed, error, error_size))
            goto done;
    }
    if (files.count == 0 || files.count > UINT16_MAX) {
        package_error(error, error_size,
                      "unbytecoded packages support at most %u files",
                      UINT16_MAX);
        goto done;
    }
    qsort(files.items, files.count, sizeof(*files.items), compare_files);
    for (index = 0; index < files.count; index++) {
        if (files.items[index].size > UINT32_MAX ||
            strlen(files.items[index].relative) > UINT16_MAX ||
            !crc32_file(files.items[index].absolute,
                        &files.items[index].zip_crc)) {
            package_error(error, error_size,
                          "could not add '%s' to the unbytecoded package",
                          files.items[index].relative);
            goto done;
        }
    }
    output = source_cache_temporary(output_path, &temporary);
    if (output == NULL) {
        package_error(error, error_size, "could not stage '%s'", output_path);
        goto done;
    }
    for (index = 0; index < files.count; index++) {
        long offset = ftell(output);
        if (offset < 0 || (uint64_t)offset > UINT32_MAX) goto zip_too_large;
        files.items[index].zip_offset = (uint32_t)offset;
        if (!write_zip_local_header(output, &files.items[index])) goto write_failed;
        if (!copy_package_file(&files.items[index], output, 1)) {
            package_error(error, error_size,
                          "could not copy '%s' with its expected CRC; check for concurrent edits",
                          files.items[index].relative);
            goto done;
        }
    }
    central_offset = ftell(output);
    if (central_offset < 0 || (uint64_t)central_offset > UINT32_MAX)
        goto zip_too_large;
    for (index = 0; index < files.count; index++)
        if (!write_zip_central_header(output, &files.items[index]))
            goto write_failed;
    central_end = ftell(output);
    if (central_end < central_offset ||
        (uint64_t)(central_end - central_offset) > UINT32_MAX ||
        comment_length > UINT16_MAX)
        goto zip_too_large;
    if (!write_u32(output, 0x06054b50u) || write_u16(output, 0) == 0 ||
        write_u16(output, 0) == 0 ||
        !write_u16(output, (uint16_t)files.count) ||
        !write_u16(output, (uint16_t)files.count) ||
        !write_u32(output, (uint32_t)(central_end - central_offset)) ||
        !write_u32(output, (uint32_t)central_offset) ||
        !write_u16(output, (uint16_t)comment_length) ||
        fwrite(SOURCE_ZIP_COMMENT, 1, comment_length, output) != comment_length)
        goto write_failed;
    if (fclose(output) != 0) {
        output = NULL;
        goto write_failed_closed;
    }
    output = NULL;
    if (!source_cache_replace(temporary, output_path, error, error_size))
        goto done;
    if (!publish_modding_guide(&guide, root, error, error_size)) goto done;
    ok = 1;
    goto done;
zip_too_large:
    package_error(error, error_size,
                  "unbytecoded packages cannot exceed the classic ZIP limit");
    goto done;
write_failed:
    fclose(output);
    output = NULL;
write_failed_closed:
    package_error(error, error_size, "could not write '%s'", output_path);
done:
    if (output != NULL) fclose(output);
    if (!ok && temporary != NULL) remove_temporary(temporary);
    free(temporary);
    if (getenv("ZSHARP_PACKAGE_PROFILE") != NULL)
        fprintf(stderr, "package validation: game model loads=%zu, placements=%zu\n",
                validation.game_model_loads, validation.game == NULL ? 0 : validation.game->object_count);
    finish_package_source_cache(&cache, previous_cache);
    zsharp_project_use_file_filter(previous_filter);
    package_rules_free(&rules);
    zsharp_project_validation_free(&validation);
    file_list_free(&files);
    free_modding_guide(&guide);
    zsharp_settings_free(&settings);
    free(root);
    return ok;
}

int zsharp_package_create_kernel_source(const char *project_path,
    const char *output_path, char *error, size_t error_size) {
    if (!ends_with(output_path, ".zpackage")) {
        package_error(error, error_size, "kernel source package output must end in .zpackage");
        return 0;
    }
    return create_source_zip(project_path, output_path, 0, 1, error, error_size);
}

static int valid_package_name(const char *name, char *error,
                              size_t error_size) {
    const unsigned char *cursor = (const unsigned char *)name;
    size_t length;
    if (name == NULL || name[0] == '\0' || strcmp(name, ".") == 0 ||
        strcmp(name, "..") == 0) {
        package_error(error, error_size, "package filename cannot be empty");
        return 0;
    }
    for (; *cursor != '\0'; cursor++) {
        if (*cursor < 32 || strchr("/\\:*?\"<>|", (int)*cursor) != NULL) {
            package_error(error, error_size,
                          "package filename '%s' contains an invalid character",
                          name);
            return 0;
        }
    }
    length = strlen(name);
    if (name[length - 1] == ' ' || name[length - 1] == '.') {
        package_error(error, error_size,
                      "package filename cannot end with a space or period");
        return 0;
    }
    if (ends_with(name, ".zapp") || ends_with(name, ".zgame") || ends_with(name, ".zpackage")) {
        package_error(error, error_size,
                      "use the filename without .zapp or .zgame (or .zpackage)");
        return 0;
    }
    if (addon_ends_with(name, ".zmod") || addon_ends_with(name, ".zdlc")) {
        package_error(error, error_size, "use the filename without .zmod or .zdlc");
        return 0;
    }
    return 1;
}

int zsharp_package_create_named(const char *project_path,
                                ZSharpPackageKind kind,
                                const char *package_name,
                                unsigned build_target,
                                char **output_path, char *error,
                                size_t error_size) {
    const char *extension;
    char *root = NULL;
    char *packages = NULL;
    char *filename = NULL;
    char *destination = NULL;
    size_t filename_length;
    int ok = 0;
    if (output_path != NULL) *output_path = NULL;
    if (kind != ZSHARP_PACKAGE_APP && kind != ZSHARP_PACKAGE_GAME &&
        kind != ZSHARP_PACKAGE_PACK && !is_addon(kind)) {
        package_error(error, error_size, "package type must be app, game, pack, mod, or dlc");
        return 0;
    }
    if (is_addon(kind) && build_target != 0) {
        package_error(error, error_size, "game add-ons do not accept a platform build target");
        return 0;
    }
    if (build_target == ZSHARP_BUILD_UNIVERSAL && kind != ZSHARP_PACKAGE_GAME) {
        package_error(error, error_size, "the universal target is available for game packages");
        return 0;
    }
    if (!valid_package_name(package_name, error, error_size)) return 0;
    root = zsharp_project_find_root(project_path, error, error_size);
    if (root == NULL) return 0;
    packages = join_path(root, "Packages");
    if (packages == NULL ||
        !make_directories(packages, error, error_size)) goto done;
    extension = kind == ZSHARP_PACKAGE_APP ? ".zapp" : kind == ZSHARP_PACKAGE_GAME ? ".zgame" :
                kind == ZSHARP_PACKAGE_PACK ? ".zpackage" : kind == ZSHARP_PACKAGE_MOD ? ".zmod" : ".zdlc";
    filename_length = strlen(package_name) + strlen(extension);
    filename = (char *)malloc(filename_length + 1);
    if (filename == NULL) {
        package_error(error, error_size, "out of memory");
        goto done;
    }
    snprintf(filename, filename_length + 1, "%s%s", package_name, extension);
    destination = join_path(packages, filename);
    if (destination == NULL) {
        package_error(error, error_size, "out of memory");
        goto done;
    }
    BytecodedBuild build = {.kind = kind, .target = build_target};
    if (kind == ZSHARP_PACKAGE_PACK)
        ok = create_source_zip(root, destination, 0, 0, error, error_size);
    else if (build_target == ZSHARP_BUILD_UNIVERSAL)
        ok = create_universal_game(root, destination, error, error_size);
    else ok = create_bytecoded_package(root, destination, build, error, error_size);
    if (!ok) goto done;
    if (output_path != NULL) {
        *output_path = destination;
        destination = NULL;
    }
    ok = 1;
done:
    free(root);
    free(packages);
    free(filename);
    free(destination);
    return ok;
}

int zsharp_package_create_unbytecoded_named(
    const char *project_path, ZSharpPackageKind kind,
    const char *package_name, unsigned build_target,
    char **output_path, char *error,
    size_t error_size) {
    const char *extension;
    static const char suffix[] = "-unbytecoded";
    char *root = NULL;
    char *packages = NULL;
    char *filename = NULL;
    char *destination = NULL;
    size_t filename_length;
    int ok = 0;
    if (output_path != NULL) *output_path = NULL;
    if (build_target == ZSHARP_BUILD_UNIVERSAL && kind != ZSHARP_PACKAGE_GAME) {
        package_error(error, error_size, "the universal target is available for game packages");
        return 0;
    }
    if (kind != ZSHARP_PACKAGE_APP && kind != ZSHARP_PACKAGE_GAME) {
        package_error(error, error_size, "package type must be app or game");
        return 0;
    }
    if (!valid_package_name(package_name, error, error_size)) return 0;
    root = zsharp_project_find_root(project_path, error, error_size);
    if (root == NULL) return 0;
    packages = join_path(root, "Packages");
    if (packages == NULL ||
        !make_directories(packages, error, error_size)) goto done;
    extension = kind == ZSHARP_PACKAGE_APP ? ".zapp" : ".zgame";
    filename_length = strlen(package_name) + sizeof(suffix) - 1 +
                      strlen(extension);
    filename = (char *)malloc(filename_length + 1);
    if (filename == NULL) {
        package_error(error, error_size, "out of memory");
        goto done;
    }
    snprintf(filename, filename_length + 1, "%s%s%s", package_name, suffix,
             extension);
    destination = join_path(packages, filename);
    if (destination == NULL) {
        package_error(error, error_size, "out of memory");
        goto done;
    }
    if (!create_source_zip(root, destination, build_target, 0, error, error_size)) goto done;
    if (output_path != NULL) {
        *output_path = destination;
        destination = NULL;
    }
    ok = 1;
done:
    free(root);
    free(packages);
    free(filename);
    free(destination);
    return ok;
}

static int safe_project_id(const char *id) {
    const unsigned char *cursor = (const unsigned char *)id;
    if (*cursor == '\0') return 0;
    for (; *cursor != '\0'; cursor++) {
        if (!((*cursor >= 'a' && *cursor <= 'z') ||
              (*cursor >= '0' && *cursor <= '9') || *cursor == '_')) return 0;
    }
    return 1;
}

static int safe_relative_path(const char *path) {
    const char *segment = path;
    const char *cursor;
    if (path[0] == '\0' || path[0] == '/' || path[0] == '\\' ||
        strpbrk(path, ":\\*?\"<>|") != NULL) return 0;
    for (cursor = path;; cursor++) {
        if (*cursor != '\0' && (unsigned char)*cursor < 32) return 0;
        if (*cursor == '/' || *cursor == '\0') {
            size_t length = (size_t)(cursor - segment);
            char device[10] = {0};
            size_t device_length = 0, index;
            if (length == 0 || (length == 1 && segment[0] == '.') ||
                (length == 2 && segment[0] == '.' && segment[1] == '.') ||
                segment[length - 1] == '.' || segment[length - 1] == ' ')
                return 0;
            while (device_length < length && segment[device_length] != '.') device_length++;
            if (device_length < sizeof(device)) {
                for (index = 0; index < device_length; index++) {
                    char c = segment[index];
                    device[index] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
                }
                if (strcmp(device, "CON") == 0 || strcmp(device, "PRN") == 0 ||
                    strcmp(device, "AUX") == 0 || strcmp(device, "NUL") == 0 ||
                    strcmp(device, "CONIN$") == 0 || strcmp(device, "CONOUT$") == 0 ||
                    (device_length == 4 && (memcmp(device, "COM", 3) == 0 || memcmp(device, "LPT", 3) == 0) &&
                     device[3] >= '1' && device[3] <= '9')) return 0;
            }
            if (*cursor == '\0') return 1;
            segment = cursor + 1;
        }
    }
}

char *zsharp_package_startup_source(const char *root, const char *bytecode_path) {
    char *relative = zsharp_bytecode_source_name(bytecode_path);
    char *result = NULL;
    if (relative != NULL && safe_relative_path(relative) &&
        ends_with(relative, ZSHARP_SOURCE_EXTENSION))
        result = join_path(root, relative);
    free(relative);
    return result;
}

static char *cache_base(char *error, size_t error_size) {
    const char *base = getenv("ZSHARP_PACKAGE_CACHE");
    char *first;
    char *result;
    if (base != NULL && base[0] != '\0') {
        result = copy_text(base);
        if (result == NULL) package_error(error, error_size, "out of memory");
        return result;
    }
#ifdef _WIN32
    base = getenv("LOCALAPPDATA");
    if (base == NULL || base[0] == '\0') base = getenv("TEMP");
    if (base == NULL || base[0] == '\0') {
        package_error(error, error_size, "LOCALAPPDATA is not available");
        return NULL;
    }
    first = join_path(base, "ZombieOS");
    result = first == NULL ? NULL : join_path(first, "ZSharp\\packages");
#elif defined(__APPLE__)
    base = getenv("HOME");
    if (base == NULL || base[0] == '\0') {
        package_error(error, error_size, "HOME is not available");
        return NULL;
    }
    first = join_path(base, "Library/Caches");
    result = first == NULL ? NULL : join_path(first, "zsharp/packages");
#else
    base = getenv("XDG_CACHE_HOME");
    if (base != NULL && base[0] != '\0') {
        first = copy_text(base);
    } else {
        base = getenv("HOME");
        if (base == NULL || base[0] == '\0') {
            package_error(error, error_size, "HOME is not available");
            return NULL;
        }
        first = join_path(base, ".cache");
    }
    result = first == NULL ? NULL : join_path(first, "zsharp/packages");
#endif
    free(first);
    if (result == NULL) package_error(error, error_size, "out of memory");
    return result;
}

static int make_directory(const char *path) {
#ifdef _WIN32
    if (package_create_directory(path)) return 1;
    return GetLastError() == ERROR_ALREADY_EXISTS;
#else
    if (mkdir(path, 0700) == 0) return 1;
    return errno == EEXIST;
#endif
}

static int make_directories(const char *path, char *error,
                            size_t error_size) {
    char *copy = copy_text(path);
    char *cursor;
    if (copy == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    for (cursor = copy + 1; *cursor != '\0'; cursor++) {
        if (*cursor == '/' || *cursor == '\\') {
#ifdef _WIN32
            if (cursor == copy + 2 && copy[1] == ':') continue;
#endif
            *cursor = '\0';
            if (!make_directory(copy)) {
                package_error(error, error_size,
                              "could not create package cache '%s'", copy);
                free(copy);
                return 0;
            }
            *cursor = '/';
        }
    }
    if (!make_directory(copy)) {
        package_error(error, error_size,
                      "could not create package cache '%s'", copy);
        free(copy);
        return 0;
    }
    free(copy);
    return 1;
}

static int make_parent_directories(const char *path, char *error,
                                   size_t error_size) {
    char *copy = copy_text(path);
    char *last = NULL;
    char *cursor;
    int ok;
    if (copy == NULL) return 0;
    for (cursor = copy; *cursor != '\0'; cursor++)
        if (*cursor == '/' || *cursor == '\\') last = cursor;
    if (last == NULL) {
        free(copy);
        return 1;
    }
    *last = '\0';
    ok = make_directories(copy, error, error_size);
    free(copy);
    return ok;
}

/* Keep small package reads on a few stack pages. Large reads use bounded
 * temporary storage and can continue in smaller chunks if allocation fails. */
static unsigned char *larger_read_buffer(uint64_t size, size_t buffer_count,
                                         size_t *capacity) {
    size_t wanted;
    unsigned char *buffer;
    if (size <= *capacity) return NULL;
    wanted = size > PACKAGE_STREAM_READ ? PACKAGE_STREAM_READ : (size_t)size;
    buffer = (unsigned char *)malloc(wanted * buffer_count);
    if (buffer != NULL) *capacity = wanted;
    return buffer;
}

static int hash_open_package(FILE *file, unsigned char digest[ZSHARP_SHA256_SIZE]) {
    fpos_t position;
    ZSharpSha256 hash;
    unsigned char inline_buffer[2 * PACKAGE_INLINE_READ];
    unsigned char *large = NULL;
    unsigned char *buffer = inline_buffer;
    size_t capacity = sizeof(inline_buffer);
    size_t count;
    int ok;
    if (fgetpos(file, &position) != 0 || fseek(file, 0, SEEK_SET) != 0) return 0;
    zsharp_sha256_init(&hash);
    count = fread(inline_buffer, 1, sizeof(inline_buffer), file);
    zsharp_sha256_update(&hash, inline_buffer, count);
    if (count == sizeof(inline_buffer)) {
        large = larger_read_buffer(PACKAGE_STREAM_READ, 1, &capacity);
        if (large != NULL) buffer = large;
        while ((count = fread(buffer, 1, capacity, file)) != 0)
            zsharp_sha256_update(&hash, buffer, count);
    }
    free(large);
    ok = !ferror(file);
    if (fsetpos(file, &position) != 0 || !ok) return 0;
    zsharp_sha256_final(&hash, digest);
    return 1;
}

static char *package_cache_root(const char *package_path, FILE *file,
                                char *archive_hash,
                                const ZSharpPackageInfo *info, char *error,
                                size_t error_size) {
    unsigned char package_hash[ZSHARP_SHA256_SIZE];
    char hash_hex[ZSHARP_SHA256_SIZE * 2 + 1];
    char version[64];
    char *base;
    char *pid;
    char *version_path;
    char *result;
    if (!safe_project_id(info->project_id)) {
        package_error(error, error_size, "package PID is invalid");
        return NULL;
    }
    if (!(file != NULL ? hash_open_package(file, package_hash)
                        : zsharp_sha256_file(package_path, package_hash))) {
        package_error(error, error_size, "could not hash '%s'", package_path);
        return NULL;
    }
    zsharp_hash_hex(package_hash, hash_hex);
    if (archive_hash != NULL) memcpy(archive_hash, hash_hex, sizeof(hash_hex));
    snprintf(version, sizeof(version), "%u.%u.%u.%u", info->version[0],
             info->version[1], info->version[2], info->version[3]);
    base = cache_base(error, error_size);
    pid = base == NULL ? NULL : join_path(base, info->project_id);
    version_path = pid == NULL ? NULL : join_path(pid, version);
    result = version_path == NULL ? NULL : join_path(version_path, hash_hex);
    free(base);
    free(pid);
    free(version_path);
    if (result == NULL) package_error(error, error_size, "out of memory");
    return result;
}

static int verify_compiled_entry(FILE *package, FILE *cached, FILE *output,
                                const char *target, uint64_t size,
                                const unsigned char expected[ZSHARP_SHA256_SIZE],
                                int verify_hash, int *matches, char *error, size_t error_size) {
    unsigned char inline_buffer[2 * PACKAGE_INLINE_READ];
    size_t capacity = PACKAGE_INLINE_READ;
    unsigned char *large = larger_read_buffer(size, cached != NULL ? 2 : 1, &capacity);
    unsigned char *buffer = large == NULL ? inline_buffer : large;
    unsigned char *cached_buffer = buffer + capacity;
    uint64_t remaining = size;
    unsigned char actual[ZSHARP_SHA256_SIZE];
    ZSharpSha256 hash;
    int same = cached != NULL;
    int ok = 0;
    if (verify_hash) zsharp_sha256_init(&hash);
    while (remaining > 0) {
        size_t wanted = remaining > capacity ? capacity : (size_t)remaining;
        if (fread(buffer, 1, wanted, package) != wanted ||
            (output != NULL && fwrite(buffer, 1, wanted, output) != wanted)) {
            package_error(error, error_size, "could not read or extract package entry '%s'", target);
            goto done;
        }
        if (same && (fread(cached_buffer, 1, wanted, cached) != wanted ||
                     memcmp(buffer, cached_buffer, wanted) != 0)) same = 0;
        if (verify_hash) zsharp_sha256_update(&hash, buffer, wanted);
        remaining -= wanted;
    }
    if (verify_hash) {
        zsharp_sha256_final(&hash, actual);
        if (memcmp(actual, expected, ZSHARP_SHA256_SIZE) != 0) {
            package_error(error, error_size,
                          "package entry '%s' failed SHA-256 verification", target);
            goto done;
        }
    }
    if (same && (fgetc(cached) != EOF || ferror(cached))) same = 0;
    if (matches != NULL) *matches = same;
    ok = 1;
done:
    free(large);
    return ok;
}

static int write_entry(FILE *package, const char *base, const char *target, uint64_t size,
                       const unsigned char expected[ZSHARP_SHA256_SIZE],
                       int verified_archive, char *error, size_t error_size) {
    FILE *cached, *output;
    char *temporary = NULL;
    int ok, matches = 0;
    if (!source_cache_path(base, target, 0, NULL, error, error_size)) return 0;
    cached = source_cache_open(target);
    if (cached != NULL) {
        fpos_t position;
        ok = fgetpos(package, &position) == 0;
        if (ok)
            ok = verify_compiled_entry(package, cached, NULL, target, size, expected,
                                       !verified_archive, &matches, error, error_size);
        else package_error(error, error_size, "could not locate package entry '%s'", target);
        if (fclose(cached) != 0) matches = 0;
        if (!ok) return 0;
        if (matches) return zsharp_package_enable_go_companion(target, error, error_size);
        if (fsetpos(package, &position) != 0) {
            package_error(error, error_size, "could not reread package entry '%s'", target);
            return 0;
        }
    }
    output = source_cache_temporary(target, &temporary);
    if (output == NULL) {
        package_error(error, error_size, "could not extract '%s'", target);
        return 0;
    }
    ok = verify_compiled_entry(package, NULL, output, target, size, expected,
                               1, NULL, error, error_size);
    if (fclose(output) != 0) {
        package_error(error, error_size, "could not finish extracting '%s'", target);
        ok = 0;
    }
    if (ok) ok = source_cache_path(base, target, 0, NULL, error, error_size) &&
                 source_cache_replace(temporary, target, error, error_size);
    if (!ok) remove_temporary(temporary);
    free(temporary);
    return ok && zsharp_package_enable_go_companion(target, error, error_size);
}

static int verify_zip_entry(FILE *package, FILE *cached, FILE *output,
                            const char *target, uint32_t size,
                            uint32_t expected_crc, int *matches,
                            char *error, size_t error_size) {
    unsigned char inline_buffer[2 * PACKAGE_INLINE_READ];
    size_t capacity = PACKAGE_INLINE_READ;
    unsigned char *large = larger_read_buffer(size, cached != NULL ? 2 : 1, &capacity);
    unsigned char *buffer = large == NULL ? inline_buffer : large;
    unsigned char *cached_buffer = buffer + capacity;
    uint32_t remaining = size;
    uint32_t actual_crc = 0;
    int same = cached != NULL;
    int ok = 0;
    while (remaining > 0) {
        size_t wanted = remaining > capacity ? capacity : (size_t)remaining;
        if (fread(buffer, 1, wanted, package) != wanted ||
            (output != NULL && fwrite(buffer, 1, wanted, output) != wanted)) {
            package_error(error, error_size,
                          "unbytecoded package data is truncated");
            goto done;
        }
        if (same && (fread(cached_buffer, 1, wanted, cached) != wanted ||
                     memcmp(buffer, cached_buffer, wanted) != 0)) same = 0;
        actual_crc = zsharp_crc32_update(actual_crc, buffer, wanted);
        remaining -= (uint32_t)wanted;
    }
    if (same && (fgetc(cached) != EOF || ferror(cached))) same = 0;
    if (actual_crc != expected_crc) {
        package_error(error, error_size,
                      "package entry '%s' failed ZIP CRC verification", target);
        goto done;
    }
    if (matches != NULL) *matches = same;
    ok = 1;
done:
    free(large);
    return ok;
}

/* Dependency staging paths include a full archive digest. A short project
   name can still yield a nested path beyond the legacy Win32 limit. */
static FILE *dependency_output(const char *target) {
#ifdef _WIN32
    wchar_t *wide = package_windows_path(target);
    FILE *file = wide ? _wfopen(wide, L"wb") : NULL;
    free(wide);
    return file;
#else
    return fopen(target, "wb");
#endif
}

static int write_zip_entry(FILE *package, const char *target, uint32_t size,
                           uint32_t expected_crc, char *error,
                           size_t error_size) {
    FILE *output;
    int ok;
    if (!make_parent_directories(target, error, error_size)) return 0;
    output = dependency_output(target);
    if (output == NULL) {
        package_error(error, error_size, "could not extract '%s'", target);
        return 0;
    }
    ok = verify_zip_entry(package, NULL, output, target, size, expected_crc,
                          NULL, error, error_size);
    if (fclose(output) != 0) {
        package_error(error, error_size, "could not finish extracting '%s'", target);
        ok = 0;
    }
    if (!ok) return 0;
    return zsharp_package_enable_go_companion(target, error, error_size);
}

/* The configured cache base is user-controlled and may legitimately resolve
 * through HOME/XDG symlinks. Below it, package-owned paths must never redirect
 * reads or replacement writes through symlinks/reparse points. */
static int source_cache_path(const char *base, const char *path, int directory,
                              int *exists, char *error, size_t error_size) {
    size_t base_length = strlen(base);
    char *copy = copy_text(path), *cursor;
    int ok = 1;
    if (exists != NULL) *exists = 0;
    if (copy == NULL) {
        package_error(error, error_size, "out of memory");
        return 0;
    }
    if (strncmp(base, path, base_length) != 0 || strlen(path) <= base_length) {
        free(copy);
        package_error(error, error_size, "invalid package cache path");
        return 0;
    }
    for (cursor = copy + base_length; ; cursor++) {
        int leaf, wanted_directory, present;
        char saved;
        if (*cursor != '\0' && *cursor != '/' && *cursor != '\\') continue;
        if (cursor == copy + base_length) continue;
        leaf = *cursor == '\0';
        wanted_directory = !leaf || directory;
        saved = *cursor;
        *cursor = '\0';
#ifdef _WIN32
        {
            DWORD attributes = package_file_attributes(copy);
            present = attributes != INVALID_FILE_ATTRIBUTES;
            if (!present && wanted_directory &&
                (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND)) {
                if (package_create_directory(copy) || GetLastError() == ERROR_ALREADY_EXISTS)
                    attributes = package_file_attributes(copy);
                present = attributes != INVALID_FILE_ATTRIBUTES;
            }
            if ((present && ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                 (attributes & FILE_ATTRIBUTE_DEVICE) ||
                 !!(attributes & FILE_ATTRIBUTE_DIRECTORY) != wanted_directory)) ||
                (!present && (wanted_directory ||
                 (GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND))))
                ok = 0;
        }
#else
        {
            struct stat status;
            present = lstat(copy, &status) == 0;
            if (!present && errno == ENOENT && wanted_directory) {
                if (mkdir(copy, 0700) == 0 || errno == EEXIST)
                    present = lstat(copy, &status) == 0;
            }
            if ((present && (S_ISLNK(status.st_mode) ||
                 (wanted_directory ? !S_ISDIR(status.st_mode) : !S_ISREG(status.st_mode)))) ||
                (!present && (wanted_directory || errno != ENOENT))) ok = 0;
        }
#endif
        if (ok && leaf && exists != NULL) *exists = present;
        if (!ok) package_error(error, error_size, "unsafe or unavailable package cache path '%s'", copy);
        *cursor = saved;
        if (!ok || leaf) break;
    }
    free(copy);
    return ok;
}

static FILE *source_cache_open(const char *path) {
    FILE *file;
    int descriptor;
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION information;
    wchar_t *wide = package_windows_path(path);
    if (wide == NULL) return NULL;
    HANDLE handle = CreateFileW(wide, GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    free(wide);
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    if (!GetFileInformationByHandle(handle, &information) ||
        (information.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT |
          FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE))) {
        CloseHandle(handle);
        return NULL;
    }
    descriptor = _open_osfhandle((intptr_t)handle, _O_RDONLY | _O_BINARY);
    if (descriptor < 0) { CloseHandle(handle); return NULL; }
    file = _fdopen(descriptor, "rb");
    if (file == NULL) _close(descriptor);
#else
    struct stat status;
    descriptor = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (descriptor < 0) return NULL;
    if (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode)) {
        close(descriptor);
        return NULL;
    }
    file = fdopen(descriptor, "rb");
    if (file == NULL) close(descriptor);
#endif
    return file;
}

static FILE *source_cache_temporary(const char *target, char **path) {
    size_t capacity = strlen(target) + 64;
    FILE *file = NULL;
    int descriptor = -1;
    *path = (char *)malloc(capacity);
    if (*path == NULL) return NULL;
#ifdef _WIN32
    const char *name = target;
    for (const char *cursor = target; *cursor != '\0'; cursor++)
        if (*cursor == '/' || *cursor == '\\') name = cursor + 1;
    size_t directory_length = (size_t)(name - target);
    memcpy(*path, target, directory_length);
    for (unsigned attempt = 0; attempt < 100; attempt++) {
        snprintf(*path + directory_length, capacity - directory_length, ".zsharp-tmp-%lu-%u",
                 (unsigned long)GetCurrentProcessId(), attempt);
        wchar_t *wide = package_windows_path(*path);
        if (wide == NULL) break;
        HANDLE handle = CreateFileW(wide, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD failure = GetLastError();
        free(wide);
        if (handle != INVALID_HANDLE_VALUE) {
            descriptor = _open_osfhandle((intptr_t)handle, _O_WRONLY | _O_BINARY | _O_NOINHERIT);
            if (descriptor < 0) {
                CloseHandle(handle);
                remove_temporary(*path);
            }
            break;
        }
        if (failure != ERROR_FILE_EXISTS && failure != ERROR_ALREADY_EXISTS) break;
    }
    if (descriptor >= 0) file = _fdopen(descriptor, "wb");
    if (descriptor >= 0 && file == NULL) _close(descriptor);
#else
    snprintf(*path, capacity, "%s.zsharp-tmp-XXXXXX", target);
    descriptor = mkstemp(*path);
    if (descriptor >= 0) file = fdopen(descriptor, "wb");
    if (descriptor >= 0 && file == NULL) close(descriptor);
#endif
    if (file == NULL) {
        if (descriptor >= 0) remove_temporary(*path);
        free(*path);
        *path = NULL;
    }
    return file;
}

static int source_cache_replace(const char *temporary, const char *target,
                                 char *error, size_t error_size) {
#ifdef _WIN32
    wchar_t *from = package_windows_path(temporary);
    wchar_t *to = package_windows_path(target);
    int ok = from != NULL && to != NULL && MoveFileExW(from, to,
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    free(from);
    free(to);
#else
    int ok = rename(temporary, target) == 0;
#endif
    if (!ok) package_error(error, error_size, "could not replace '%s'", target);
    return ok;
}

static int source_cache_write(FILE *package, const char *base, const char *target,
                               uint32_t size, uint32_t expected_crc,
                               char *error, size_t error_size) {
    char *temporary = NULL;
    FILE *output = source_cache_temporary(target, &temporary);
    int ok;
    if (output == NULL) {
        package_error(error, error_size, "could not stage cached package file '%s'", target);
        return 0;
    }
    ok = verify_zip_entry(package, NULL, output, target, size, expected_crc,
                          NULL, error, error_size);
    if (fclose(output) != 0) {
        package_error(error, error_size, "could not finish extracting '%s'", target);
        ok = 0;
    }
    if (ok) ok = source_cache_path(base, target, 0, NULL, error, error_size) &&
                 source_cache_replace(temporary, target, error, error_size);
    if (!ok) remove_temporary(temporary);
    free(temporary);
    return ok && zsharp_package_enable_go_companion(target, error, error_size);
}

static int source_cache_reserved_path(const char *relative) {
    static const char marker[] = ".zsharp-package-complete";
    size_t index;
    for (index = 0; index < sizeof(marker) - 1; index++) {
        unsigned char character = (unsigned char)relative[index];
        if (character >= 'A' && character <= 'Z') character += 'a' - 'A';
        if (character != (unsigned char)marker[index]) return 0;
    }
    return relative[index] == '\0' || relative[index] == '/';
}

static int complete_marker_valid(const char *marker, const char *expected) {
    char contents[96];
    size_t length = strlen(expected);
    FILE *complete = source_cache_open(marker);
    int ok;
    if (complete == NULL) return 0;
    ok = length <= sizeof(contents) && fread(contents, 1, length, complete) == length &&
         memcmp(contents, expected, length) == 0 &&
         fgetc(complete) == EOF && !ferror(complete);
    return fclose(complete) == 0 && ok;
}

static int complete_cache(const char *base, const char *marker, const char *contents, char *error,
                          size_t error_size) {
    char *temporary = NULL;
    FILE *complete = source_cache_temporary(marker, &temporary);
    int ok = complete != NULL;
    if (ok && fputs(contents, complete) < 0) ok = 0;
    if (complete != NULL && fclose(complete) != 0) ok = 0;
    if (ok) ok = source_cache_path(base, marker, 0, NULL, error, error_size) &&
                 source_cache_replace(temporary, marker, error, error_size);
    if (!ok) {
        if (temporary != NULL) remove_temporary(temporary);
        package_error(error, error_size, "could not finish installing the package cache");
    }
    free(temporary);
    return ok;
}

static int extract_source_zip(const char *package_path, char **project_root,
                              ZSharpPackageInfo *info, int *new_install,
                              char *error, size_t error_size) {
    FILE *package = NULL;
    char *base = NULL;
    char *root = NULL;
    char *marker = NULL;
    uint16_t entry_count;
    uint32_t central_offset;
    uint16_t index;
    int marker_existed = 0;
    int marker_valid = 0;
    int cache_changed = 0;
    int ok = 0;
    if (!zsharp_package_read_info(package_path, info, error, error_size))
        return 0;
    package = fopen(package_path, "rb");
    if (package == NULL ||
        !zip_eocd(package, &entry_count, &central_offset, error, error_size) ||
        entry_count != info->file_count || fseek(package, 0, SEEK_SET) != 0)
        goto done;
    root = package_cache_root(package_path, package, NULL, info, error, error_size);
    base = cache_base(error, error_size);
    marker = root == NULL ? NULL : join_path(root,
                                             ".zsharp-package-complete");
    if (base == NULL || root == NULL || marker == NULL) goto done;
    if (!make_directories(base, error, error_size) ||
        !source_cache_path(base, root, 1, NULL, error, error_size) ||
        !source_cache_path(base, marker, 0, &marker_existed, error, error_size)) goto done;
    marker_valid = complete_marker_valid(marker, "verified\n");
    for (index = 0; index < entry_count; index++) {
        char *relative = NULL;
        char *target;
        FILE *cached;
        long data_offset;
        int matches = 0;
        uint32_t size;
        uint32_t expected_crc;
        if (!zip_local_header(package, &relative, &size, &expected_crc, error,
                              error_size)) goto done;
        if (source_cache_reserved_path(relative)) {
            free(relative);
            package_error(error, error_size, "source package contains a reserved cache marker");
            goto done;
        }
        target = join_path(root, relative);
        free(relative);
        if (target == NULL) {
            package_error(error, error_size, "out of memory");
            goto done;
        }
        if (!source_cache_path(base, target, 0, NULL, error, error_size) ||
            (data_offset = ftell(package)) < 0) {
            free(target);
            goto done;
        }
        cached = source_cache_open(target);
        if (cached != NULL) {
            int verified = verify_zip_entry(package, cached, NULL, target, size,
                                             expected_crc, &matches, error, error_size);
            if (fclose(cached) != 0) matches = 0;
            if (!verified || (!matches && fseek(package, data_offset, SEEK_SET) != 0)) {
                free(target);
                goto done;
            }
        }
        if (!matches) {
            if (!source_cache_write(package, base, target, size, expected_crc,
                                     error, error_size)) {
                free(target);
                goto done;
            }
            cache_changed = 1;
        }
#ifndef _WIN32
        else if (ends_with(target, ".zgo")) {
            struct stat status;
            if (lstat(target, &status) != 0 ||
                (!(status.st_mode & S_IXUSR) &&
                 !zsharp_package_enable_go_companion(target, error, error_size))) {
                free(target);
                goto done;
            }
        }
#endif
        free(target);
    }
    if (ftell(package) != (long)central_offset) {
        package_error(error, error_size,
                      "unbytecoded package directory does not match its files");
        goto done;
    }
    {
        ZSharpSettings settings;
        ZSharpDiagnostic diagnostic;
        if (!zsharp_settings_load(root, &settings, &diagnostic, error,
                                  error_size)) {
            if (diagnostic.message[0] != '\0')
                package_error(error, error_size,
                              "packaged project.zsettings:%u:%u: %s",
                              diagnostic.line, diagnostic.column,
                              diagnostic.message);
            goto done;
        }
        if (strcmp(settings.project_id, info->project_id) != 0 ||
            memcmp(settings.version, info->version,
                   sizeof(info->version)) != 0 ||
            !package_startup_valid(&settings, info->kind, 0, error, error_size) ||
            !zsharp_project_validate_settings(&settings, root, error,
                                              error_size)) {
            if (error[0] == '\0')
                package_error(error, error_size,
                              "package metadata does not match project settings");
            zsharp_settings_free(&settings);
            goto done;
        }
        zsharp_settings_free(&settings);
    }
    if ((!marker_valid || cache_changed) &&
        !complete_cache(base, marker, "verified\n", error, error_size)) goto done;
    *project_root = root;
    if (new_install != NULL) *new_install = !marker_existed;
    root = NULL;
    ok = 1;
done:
    if (package != NULL) fclose(package);
    free(base);
    free(marker);
    free(root);
    if (!ok) zsharp_package_info_free(info);
    return ok;
}

/* Dependencies are installed transactionally below their owning project.
 * Metadata is inspected before any dependency native code can be loaded. */
static int dependency_directory_safe(const char *path, char *error, size_t error_size) {
#ifdef _WIN32
    DWORD attributes = package_file_attributes(path);
    if (attributes != INVALID_FILE_ATTRIBUTES &&
        ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(attributes & FILE_ATTRIBUTE_DIRECTORY))) {
#else
    struct stat status;
    if (lstat(path, &status) == 0 && (!S_ISDIR(status.st_mode) || S_ISLNK(status.st_mode))) {
#endif
        package_error(error, error_size, "dependency directory is not a real directory: '%s'", path);
        return 0;
    }
    return 1;
}

static int dependency_matches(const ZSharpPackageInfo *info, const ZSharpDependency *dependency) {
    return info->kind == ZSHARP_PACKAGE_PACK &&
        strcmp(info->project_id, dependency->project_id) == 0 &&
        memcmp(info->version, dependency->version, sizeof(info->version)) == 0;
}

static int dependency_archive_candidate(const char *directory, const char *name,
    const ZSharpDependency *dependency, char **selected, char *error, size_t error_size) {
    ZSharpPackageInfo info = {0};
    char *path;
    int matches;
    if (!ends_with(name, ".zpackage")) return 1;
    path = join_path(directory, name);
    if (!path) { package_error(error, error_size, "out of memory"); return 0; }
#ifdef _WIN32
    if (package_file_attributes(path) & FILE_ATTRIBUTE_REPARSE_POINT) {
#else
    { struct stat status; if (lstat(path, &status) != 0 || !S_ISREG(status.st_mode)) {
#endif
        package_error(error, error_size, "unsafe dependency archive '%s'", path);
        free(path); return 0;
    }
#ifndef _WIN32
    }
#endif
    if (!zsharp_package_read_info(path, &info, error, error_size)) {
        free(path); return 0;
    }
    if (info.kind != ZSHARP_PACKAGE_PACK) {
        package_error(error, error_size, "dependency archive '%s' is not a source .zpackage", path);
        zsharp_package_info_free(&info); free(path); return 0;
    }
    matches = dependency_matches(&info, dependency);
    zsharp_package_info_free(&info);
    if (matches && *selected != NULL) {
        package_error(error, error_size, "multiple .zpackage files match dependency '%s'", dependency->project_id);
        free(path); return 0;
    }
    if (matches) *selected = path; else free(path);
    return 1;
}

static int find_dependency_archive(const char *directory, const ZSharpDependency *dependency,
    char **selected, char *error, size_t error_size) {
    int ok = 1;
    *selected = NULL;
#ifdef _WIN32
    char *pattern = join_path(directory, "*");
    WIN32_FIND_DATAA entry;
    HANDLE search;
    if (!pattern) return 0;
    search = FindFirstFileA(pattern, &entry);
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return 1;
        package_error(error, error_size, "could not scan dependency folder '%s'", directory); return 0;
    }
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            !dependency_archive_candidate(directory, entry.cFileName, dependency, selected, error, error_size)) {
            ok = 0; break;
        }
    } while (FindNextFileA(search, &entry));
    FindClose(search);
#else
    DIR *search = opendir(directory);
    struct dirent *entry;
    if (!search) {
        if (errno == ENOENT) return 1;
        package_error(error, error_size, "could not scan dependency folder '%s'", directory); return 0;
    }
    while ((entry = readdir(search)) != NULL)
        if (!dependency_archive_candidate(directory, entry->d_name, dependency, selected, error, error_size)) {
            ok = 0; break;
        }
    closedir(search);
#endif
    return ok;
}

static int dependency_root_matches(const char *root, const ZSharpDependency *dependency,
    char *error, size_t error_size) {
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic;
    int ok;
    if (!zsharp_settings_load(root, &settings, &diagnostic, error, error_size)) return 0;
    ok = strcmp(settings.project_id, dependency->project_id) == 0 &&
        memcmp(settings.version, dependency->version, sizeof(settings.version)) == 0;
    zsharp_settings_free(&settings);
    if (!ok) package_error(error, error_size, "installed dependency '%s' has incorrect PID/version", dependency->project_id);
    return ok;
}

static int compare_dependency_names(const void *a, const void *b) {
#ifdef _WIN32
    return _stricmp(*(const char *const *)a, *(const char *const *)b);
#else
    return strcmp(*(const char *const *)a, *(const char *const *)b);
#endif
}

static int compare_kernel_dependency_names(const void *a, const void *b) {
    return addon_fold_compare(*(const char *const *)a, *(const char *const *)b);
}

typedef struct DependencyLock {
#ifdef _WIN32
    HANDLE handle;
#else
    int descriptor;
#endif
} DependencyLock;

static int dependency_lock_acquire(const char *directory, const char *id, const char *version,
    DependencyLock *lock, char *error, size_t error_size) {
    char name[256];
    char *path;
    int ok = 0;
    snprintf(name, sizeof(name), ".zsharp-dependency-lock-%s-%s", id, version);
    path = join_path(directory, name);
    if (!path || !make_directories(directory, error, error_size)) { free(path); return 0; }
#ifdef _WIN32
    wchar_t *wide = package_windows_path(path);
    lock->handle = !wide ? INVALID_HANDLE_VALUE :
        CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    free(wide);
    if (lock->handle != INVALID_HANDLE_VALUE) {
        BY_HANDLE_FILE_INFORMATION information;
        OVERLAPPED overlapped = {0};
        if (GetFileInformationByHandle(lock->handle, &information) &&
            !(information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            ok = LockFileEx(lock->handle, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &overlapped) != 0;
        if (!ok) { CloseHandle(lock->handle); lock->handle = INVALID_HANDLE_VALUE; }
    }
#else
    lock->descriptor = open(path, O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
    if (lock->descriptor >= 0) {
        struct flock request = {0};
        request.l_type = F_WRLCK; request.l_whence = SEEK_SET; request.l_len = 1;
        do { ok = fcntl(lock->descriptor, F_SETLKW, &request) == 0; } while (!ok && errno == EINTR);
        if (!ok) { close(lock->descriptor); lock->descriptor = -1; }
    }
#endif
    if (!ok) package_error(error, error_size, "could not lock dependency '%s'", id);
    free(path);
    return ok;
}

static void dependency_lock_release(DependencyLock *lock) {
#ifdef _WIN32
    if (lock->handle != INVALID_HANDLE_VALUE) {
        OVERLAPPED overlapped = {0};
        UnlockFileEx(lock->handle, 0, 1, 0, &overlapped);
        CloseHandle(lock->handle);
    }
#else
    if (lock->descriptor >= 0) close(lock->descriptor);
#endif
}

static int verify_dependency_cache(const char *archive, const char *destination,
    char *error, size_t error_size) {
    FILE *package = source_cache_open(archive);
    char **names = NULL;
    uint16_t count = 0, index;
    uint32_t central_offset;
    PackageFileList files = {0};
    PackageRules rules = {.kernel_library = 1};
    int ok = 0;
    if (!package || !zip_eocd(package, &count, &central_offset, error, error_size) ||
        fseek(package, 0, SEEK_SET)) goto done;
    names = calloc(count, sizeof(*names));
    if (!names) goto done;
    for (index = 0; index < count; ++index) {
        uint32_t size, crc;
        char *target;
        FILE *cached;
        int matches = 0, verified;
        if (!zip_local_header(package, &names[index], &size, &crc, error, error_size)) goto done;
        target = join_path(destination, names[index]);
        if (!target) goto done;
        if (!source_cache_path(destination, target, 0, NULL, error, error_size)) { free(target); goto done; }
        cached = source_cache_open(target);
        verified = verify_zip_entry(package, cached, NULL, target, size, crc, &matches, error, error_size);
        if (cached && fclose(cached)) matches = 0;
        free(target);
        if (!verified) goto done;
        if (!matches) {
            package_error(error, error_size, "cached dependency file '%s' is missing or corrupted; move the dependency directory aside to restore it", names[index]);
            goto done;
        }
    }
    if (ftell(package) != (long)central_offset) goto done;
    /* No unrecorded source may become part of the kernel merely because it was
     * added to a verified download. Nested declared dependencies are independent. */
    qsort(names, count, sizeof(*names), compare_kernel_dependency_names);
    if (!collect_files(destination, "", &rules, &files, error, error_size)) goto done;
    for (size_t item = 0; item < files.count; ++item) {
        const char *relative = files.items[item].relative;
        char **entry = bsearch(&relative, names, count, sizeof(*names), compare_kernel_dependency_names);
        if (!entry || strcmp(*entry, relative)) {
            package_error(error, error_size, "cached dependency contains unverified file '%s'", relative); goto done;
        }
    }
    ok = 1;
done:
    if (package) fclose(package);
    if (names) { for (index = 0; index < count; ++index) free(names[index]); free(names); }
    file_list_free(&files);
    return ok;
}

static int install_dependency_archive(const char *archive, const char *destination,
    const ZSharpDependency *dependency, int verify_cache, char *error, size_t error_size) {
    ZSharpPackageInfo info = {0};
    unsigned char digest[ZSHARP_SHA256_SIZE];
    char hex[ZSHARP_SHA256_SIZE * 2 + 1], existing[66] = {0};
    char *marker = NULL, *stage = NULL;
    FILE *file = NULL, *complete = NULL;
    char **names = NULL;
    uint16_t count = 0, index;
    uint32_t central_offset;
    int ok = 0;
    unsigned attempt;
    int stage_created = 0;
    if (!zsharp_package_read_info(archive, &info, error, error_size)) return 0;
    if (!dependency_matches(&info, dependency)) {
        package_error(error, error_size, "downloaded package does not match dependency '%s' and its requested release", dependency->project_id);
        goto done;
    }
    if (!zsharp_sha256_file(archive, digest)) goto done;
    zsharp_hash_hex(digest, hex);
    marker = join_path(destination, ".zsharp-dependency-complete");
    if (!marker) goto done;
    complete = source_cache_open(marker);
    if (complete) {
        size_t bytes = fread(existing, 1, 64, complete);
        int trailing = verify_cache && (fgetc(complete) != EOF || ferror(complete));
        fclose(complete); complete = NULL;
        if (bytes != 64 || trailing || strcmp(existing, hex) != 0) {
            package_error(error, error_size, "dependency '%s' release already installed from different contents; move its installed directory aside before replacing it", dependency->project_id);
            goto done;
        }
        ok = dependency_root_matches(destination, dependency, error, error_size) &&
             (!verify_cache || verify_dependency_cache(archive, destination, error, error_size));
        goto done;
    }
    stage = (char *)malloc(strlen(destination) + 112);
    if (!stage) goto done;
    for (attempt = 0; attempt < 100; attempt++) {
#ifdef _WIN32
        snprintf(stage, strlen(destination) + 112, "%s.install-%s-%lu-%u", destination, hex, (unsigned long)GetCurrentProcessId(), attempt);
        if (package_create_directory(stage)) break;
        if (GetLastError() != ERROR_ALREADY_EXISTS) goto done;
#else
        snprintf(stage, strlen(destination) + 112, "%s.install-%s-%lu-%u", destination, hex, (unsigned long)getpid(), attempt);
        if (mkdir(stage, 0700) == 0) break;
        if (errno != EEXIST) goto done;
#endif
    }
    if (attempt == 100) goto done;
    stage_created = 1;
    file = fopen(archive, "rb");
    if (!file || !zip_eocd(file, &count, &central_offset, error, error_size) ||
        fseek(file, 0, SEEK_SET) != 0) goto done;
    names = (char **)calloc(count, sizeof(*names));
    if (!names) goto done;
    for (index = 0; index < count; index++) {
        uint32_t size, crc;
        char *target;
        if (!zip_local_header(file, &names[index], &size, &crc, error, error_size)) goto done;
        if (ends_with(names[index], ".zbc") || ends_with(names[index], ".zpackage") ||
            strcmp(names[index], ".zsharp-dependency-complete") == 0) {
            package_error(error, error_size, "source dependency contains forbidden entry '%s'", names[index]); goto done;
        }
        target = join_path(stage, names[index]);
        if (!target) goto done;
        ok = write_zip_entry(file, target, size, crc, error, error_size);
        free(target);
        if (!ok) goto done;
        ok = 0;
    }
    int (*compare)(const void *, const void *) = verify_cache ? compare_kernel_dependency_names : compare_dependency_names;
    qsort(names, count, sizeof(*names), compare);
    for (index = 1; index < count; index++)
        if (compare(&names[index - 1], &names[index]) == 0) {
            package_error(error, error_size, "duplicate dependency archive entry '%s'", names[index]); goto done;
        }
    if (ftell(file) != (long)central_offset || !dependency_root_matches(stage, dependency, error, error_size)) goto done;
    fclose(file); file = NULL;
    {
        char *stage_marker = join_path(stage, ".zsharp-dependency-complete");
        complete = stage_marker ? dependency_output(stage_marker) : NULL;
        free(stage_marker);
        if (!complete) goto done;
        ok = fputs(hex, complete) >= 0;
        if (fclose(complete) != 0) ok = 0;
        complete = NULL;
        if (!ok) goto done;
        ok = 0;
    }
#ifdef _WIN32
    wchar_t *from = package_windows_path(stage);
    wchar_t *to = package_windows_path(destination);
    ok = from && to && MoveFileExW(from, to, MOVEFILE_WRITE_THROUGH) != 0;
    free(from);
    free(to);
#else
    ok = rename(stage, destination) == 0;
#endif
    if (!ok) package_error(error, error_size, "could not finalize dependency directory '%s' (it may already exist)", destination);
done:
    if (complete) fclose(complete);
    if (file) fclose(file);
    if (!ok && stage_created) {
        char cleanup_error[256] = {0};
        remove_tree(stage, cleanup_error, sizeof(cleanup_error));
    }
    if (names) { for (index = 0; index < count; index++) free(names[index]); free(names); }
    free(stage); free(marker);
    zsharp_package_info_free(&info);
    if (!ok && error[0] == '\0') package_error(error, error_size, "could not install dependency '%s'", dependency->project_id);
    return ok;
}

static int prepare_dependencies(const char *root, const char *const *providers, size_t provider_count,
    const char **stack, unsigned depth, unsigned *visits, const PackageFileScope *scope,
    int kernel_mode, const char *store_url,
    char *error, size_t error_size) {
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic;
    char *directory = NULL;
    size_t index;
    int ok = 0;
    if (depth >= 32 || ++*visits > 512) {
        package_error(error, error_size, "dependency graph exceeds 32 levels or 512 projects"); return 0;
    }
    if (!zsharp_settings_load(root, &settings, &diagnostic, error, error_size)) {
        if (diagnostic.message[0]) package_error(error, error_size, "project.zsettings:%u:%u: %s", diagnostic.line, diagnostic.column, diagnostic.message);
        return 0;
    }
    for (index = 0; index < depth; index++) {
        if (strcmp(stack[index], settings.project_id) == 0) {
            package_error(error, error_size, "cyclic dependency involving '%s'", settings.project_id); goto done;
        }
    }
    stack[depth] = settings.project_id;
    directory = join_path(root, "Dependencies");
    if (!directory || !dependency_directory_safe(directory, error, error_size)) goto done;
    for (index = 0; index < settings.dependency_count; index++) {
        const ZSharpDependency *dependency = &settings.dependencies[index];
        char version[64], filename[256], url[512];
        char *parent = NULL, *destination = NULL, *archive = NULL, *temporary = NULL, *marker = NULL;
        size_t provider;
        int installed = 0, step_ok = 0;
        DependencyLock lock;
        int locked = 0;
#ifdef _WIN32
        lock.handle = INVALID_HANDLE_VALUE;
#else
        lock.descriptor = -1;
#endif
        if (!kernel_mode && (strcmp(dependency->project_id, "zsharpwindow") == 0 || strcmp(dependency->project_id, "zsharpgame") == 0 ||
            strcmp(dependency->project_id, "zsharpheadless") == 0 ||
            strcmp(dependency->project_id, "zsharp") == 0 || strcmp(dependency->project_id, "zos") == 0)) continue;
        for (provider = 0; provider < provider_count; provider++)
            if (strcmp(providers[provider], dependency->project_id) == 0) break;
        if (provider != provider_count) continue;
        if (!safe_project_id(dependency->project_id) || strlen(dependency->project_id) > 128) {
            package_error(error, error_size, "invalid dependency project ID"); goto done;
        }
        if (kernel_mode) {
            size_t ancestor;
            for (ancestor = 0; ancestor <= depth; ++ancestor) {
                if (!strcmp(stack[ancestor], dependency->project_id)) {
                    package_error(error, error_size, "cyclic dependency involving '%s'", dependency->project_id);
                    goto done;
                }
            }
        }
        snprintf(version, sizeof(version), "%u.%u.%u.%u", dependency->version[0], dependency->version[1], dependency->version[2], dependency->version[3]);
        parent = join_path(directory, dependency->project_id);
        destination = parent ? join_path(parent, version) : NULL;
        if (!destination) {
            package_error(error, error_size, "out of memory");
            goto dependency_done;
        }
        if (scope != NULL) {
            int excluded = source_excluded_for_target((void *)scope, destination, 1);
            if (excluded < 0) {
                package_error(error, error_size, "out of memory applying package exclusions");
                goto dependency_done;
            }
            if (excluded > 0) {
                step_ok = 1;
                goto dependency_done;
            }
        }
        if (!dependency_lock_acquire(directory, dependency->project_id, version, &lock, error, error_size)) goto dependency_done;
        locked = 1;
        if (!dependency_directory_safe(parent, error, error_size) ||
            !dependency_directory_safe(destination, error, error_size)) goto dependency_done;
        marker = join_path(destination, ".zsharp-dependency-complete");
        if (!marker) {
            package_error(error, error_size, "out of memory locating the dependency marker");
            goto dependency_done;
        }
        /* The marker can cross MAX_PATH before the installed source does.
           Never fetch an already bundled dependency just because its marker
           needs the same extended path handling as the package cache. */
        if (kernel_mode) {
            if (!source_cache_path(destination, marker, 0, &installed, error, error_size)) goto dependency_done;
            if (!installed) {
                /* A directory without an installation receipt is an editable library. */
                char *local_settings = join_path(destination, "project.zsettings");
                int editable = 0;
                int valid = local_settings &&
                    source_cache_path(destination, local_settings, 0, &editable, error, error_size);
                free(local_settings);
                if (!valid) goto dependency_done;
                if (editable) {
                    if (!dependency_root_matches(destination, dependency, error, error_size)) goto dependency_done;
                    step_ok = prepare_dependencies(destination, providers, provider_count, stack, depth + 1, visits,
                                                   scope, kernel_mode, store_url, error, error_size);
                    goto dependency_done;
                }
            }
        } else {
            FILE *probe = source_cache_open(marker);
            if (probe) {
                installed = 1;
                fclose(probe);
            }
        }
        if (!find_dependency_archive(directory, dependency, &archive, error, error_size)) goto dependency_done;
        if (!kernel_mode && archive == NULL && installed) {
            /* A packaged application contains installed sources, not duplicate archives. */
            if (!dependency_root_matches(destination, dependency, error, error_size)) goto dependency_done;
        } else {
            if (!make_directories(parent, error, error_size)) goto dependency_done;
            if (archive == NULL) {
                snprintf(filename, sizeof(filename), "%s-%s.zpackage", dependency->project_id, version);
                archive = join_path(directory, filename);
                if (!archive) goto dependency_done;
                temporary = (char *)malloc(strlen(archive) + 5);
                if (!temporary) goto dependency_done;
                sprintf(temporary, "%s.tmp", archive);
                if (snprintf(url, sizeof(url), "%s%caction=download&project=%s&release=%s",
                    store_url ? store_url : "https://zos-store-api.zos-store-api.workers.dev/",
                    store_url && strchr(store_url, '?') ? '&' : '?', dependency->project_id, version) >= (int)sizeof(url)) {
                    package_error(error, error_size, "dependency Store URL is too long"); goto dependency_done;
                }
                fprintf(stderr, "downloading dependency %s:%s\n", dependency->project_id, version);
                if (!zsharp_update_download_component(url, temporary, (size_t)1024 * 1024 * 1024, error, error_size)) goto dependency_done;
                /* The reader selects the source format from its final extension. */
                {
                    char *validated = (char *)malloc(strlen(archive) + 32);
                    if (!validated) goto dependency_done;
                    sprintf(validated, "%s.download.zpackage", archive);
                    if (rename(temporary, validated) != 0) { free(validated); goto dependency_done; }
                    if (!install_dependency_archive(validated, destination, dependency, kernel_mode, error, error_size)) {
                        remove(validated); free(validated); goto dependency_done;
                    }
                    if (rename(validated, archive) != 0) {
                        package_error(error, error_size, "could not finalize downloaded dependency '%s'", archive);
                        remove(validated);
                        free(validated); goto dependency_done;
                    }
                    free(validated);
                }
            } else if (!install_dependency_archive(archive, destination, dependency, kernel_mode, error, error_size)) goto dependency_done;
        }
        step_ok = prepare_dependencies(destination, providers, provider_count, stack, depth + 1, visits, scope, kernel_mode, store_url, error, error_size);
dependency_done:
        if (locked) dependency_lock_release(&lock);
        if (temporary) remove(temporary);
        free(parent); free(destination); free(archive); free(temporary); free(marker);
        if (!step_ok) goto done;
    }
    ok = 1;
done:
    free(directory);
    zsharp_settings_free(&settings);
    return ok;
}

int zsharp_package_prepare_dependencies(const char *root,
    const char *const *providers, size_t provider_count, char *error, size_t error_size) {
    const char *stack[32];
    unsigned visits = 0;
    return prepare_dependencies(root, providers, provider_count, stack, 0, &visits, NULL, 0, NULL, error, error_size);
}

static int prepare_package_dependencies(const char *root, const PackageRules *rules,
                                        char *error, size_t error_size) {
    const char *stack[32];
    unsigned visits = 0;
    const PackageFileScope scope = {root, rules};
    return prepare_dependencies(root, NULL, 0, stack, 0, &visits, &scope, 0, NULL, error, error_size);
}

int zsharp_package_prepare_kernel_dependencies(const char *root, const char *store_url,
    char *error, size_t error_size) {
    const char *stack[32];
    unsigned visits = 0;
    if (store_url && (strncmp(store_url, "https://", 8) || strlen(store_url) > 300 ||
        strpbrk(store_url, "\r\n#"))) {
        package_error(error, error_size, "dependency Store URL must be an HTTPS URL without fragments");
        return 0;
    }
    return prepare_dependencies(root, NULL, 0, stack, 0, &visits, NULL, 1, store_url, error, error_size);
}

int zsharp_package_extract(const char *package_path, char **project_root,
                           ZSharpPackageInfo *info, int *new_install,
                           char *error,
                           size_t error_size) {
    FILE *package = fopen(package_path, "rb");
    char *base = NULL;
    char *root = NULL;
    char *marker = NULL;
    uint64_t total = 0;
    uint32_t index;
    int ok = 0;
    int marker_existed = 0;
    int verified_archive;
    char archive_hash[ZSHARP_SHA256_SIZE * 2 + 1];
    char marker_contents[sizeof(archive_hash) + sizeof("verified sha256 \n")];
    unsigned char prefix[4];
    if (project_root != NULL) *project_root = NULL;
    if (new_install != NULL) *new_install = 0;
    memset(info, 0, sizeof(*info));
    if (package == NULL) {
        package_error(error, error_size, "could not open '%s'", package_path);
        return 0;
    }
    if (fread(prefix, 1, sizeof(prefix), package) != sizeof(prefix) ||
        fseek(package, 0, SEEK_SET) != 0) {
        fclose(package);
        package_error(error, error_size, "package header is truncated");
        return 0;
    }
    if (zip_u32(prefix) == 0x04034b50u) {
        if (is_addon(package_kind(package_path))) {
            package_error(error, error_size, "game add-ons must be compiled packages");
            goto done;
        }
        fclose(package);
        return extract_source_zip(package_path, project_root, info,
                                  new_install, error, error_size);
    }
    if (!read_header(package, info, error, error_size) ||
        !read_package_kind_matches(package_path, info->kind, error, error_size)) goto done;
    if (is_addon(info->kind)) {
        fpos_t entries;
        if (fgetpos(package, &entries) != 0 ||
            !read_addon_stream(package, info, NULL, NULL, NULL, error, error_size) ||
            fsetpos(package, &entries) != 0) goto done;
    }
    root = package_cache_root(package_path, package, archive_hash, info, error, error_size);
    base = cache_base(error, error_size);
    marker = root == NULL ? NULL : join_path(root, ".zsharp-package-complete");
    if (base == NULL || root == NULL || marker == NULL ||
        !make_directories(base, error, error_size) ||
        !source_cache_path(base, root, 1, NULL, error, error_size) ||
        !source_cache_path(base, marker, 0, &marker_existed, error, error_size)) goto done;
    snprintf(marker_contents, sizeof(marker_contents), "verified sha256 %s\n", archive_hash);
    /* The marker binds earlier entry verification to these exact archive bytes.
     * Still compare every cached file to the archive and verify any repair. */
    verified_archive = marker_existed && complete_marker_valid(marker, marker_contents);
    for (index = 0; index < info->file_count; index++) {
        char *relative = read_text(package);
        char *target;
        uint64_t size;
        unsigned char expected[ZSHARP_SHA256_SIZE];
        if (relative == NULL || !safe_relative_path(relative) ||
            source_cache_reserved_path(relative) ||
            !read_u64(package, &size) ||
            fread(expected, 1, sizeof(expected), package) != sizeof(expected) ||
            UINT64_MAX - total < size || (total += size) > PACKAGE_MAX_TOTAL) {
            free(relative);
            package_error(error, error_size,
                          "package contains an invalid or unsafe entry");
            goto done;
        }
        target = join_path(root, relative);
        free(relative);
        if (target == NULL) {
            package_error(error, error_size, "out of memory");
            goto done;
        }
        if (!write_entry(package, base, target, size, expected, verified_archive, error, error_size)) {
            free(target);
            goto done;
        }
        free(target);
    }
    {
        ZSharpSettings settings;
        ZSharpDiagnostic diagnostic;
        if (!zsharp_settings_load(root, &settings, &diagnostic, error,
                                  error_size)) {
            if (diagnostic.message[0] != '\0')
                package_error(error, error_size,
                              "packaged project.zsettings:%u:%u: %s",
                              diagnostic.line, diagnostic.column,
                              diagnostic.message);
            goto done;
        }
        if (strcmp(settings.project_id, info->project_id) != 0 ||
            memcmp(settings.version, info->version,
                   sizeof(info->version)) != 0 ||
            !package_startup_valid(&settings, info->kind, 0, error, error_size) ||
            !zsharp_project_validate_settings(&settings, root, error,
                                              error_size)) {
            if (error[0] == '\0')
                package_error(error, error_size,
                              "package metadata does not match project settings");
            zsharp_settings_free(&settings);
            goto done;
        }
        zsharp_settings_free(&settings);
    }
    if (!verified_archive &&
        !complete_cache(base, marker, marker_contents, error, error_size)) goto done;
    *project_root = root;
    if (new_install != NULL) *new_install = !marker_existed;
    root = NULL;
    ok = 1;
done:
    fclose(package);
    free(base);
    free(marker);
    free(root);
    if (!ok) zsharp_package_info_free(info);
    return ok;
}

#ifdef _WIN32
static int remove_windows_tree(const wchar_t *directory) {
    WIN32_FIND_DATAW entry;
    size_t length = wcslen(directory);
    wchar_t *path = malloc((length + MAX_PATH + 2) * sizeof(*path));
    HANDLE search;
    int ok = 1;
    if (path == NULL) return 0;
    DWORD attributes = GetFileAttributesW(directory);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        free(path);
        return 0;
    }
    if (attributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        free(path);
        return RemoveDirectoryW(directory) != 0;
    }
    wmemcpy(path, directory, length);
    path[length++] = L'\\';
    wcscpy(path + length, L"*");
    search = FindFirstFileW(path, &entry);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(entry.cFileName, L".") == 0 ||
                wcscmp(entry.cFileName, L"..") == 0) continue;
            wcscpy(path + length, entry.cFileName);
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0)
                ok = remove_windows_tree(path);
            else if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                ok = RemoveDirectoryW(path) != 0;
            else
                ok = DeleteFileW(path) != 0;
        } while (ok && FindNextFileW(search, &entry));
        if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = 0;
        FindClose(search);
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        ok = 0;
    }
    free(path);
    return ok && RemoveDirectoryW(directory) != 0;
}

static int remove_tree(const char *directory, char *error, size_t error_size) {
    wchar_t *wide = package_windows_path(directory);
    int ok = wide != NULL && remove_windows_tree(wide);
    free(wide);
    if (!ok) package_error(error, error_size,
                           "could not completely remove '%s'", directory);
    return ok;
}
#else
static int remove_tree(const char *directory, char *error,
                       size_t error_size) {
    DIR *stream = opendir(directory);
    struct dirent *entry;
    int ok = 1;
    if (stream == NULL) return errno == ENOENT;
    while (ok && (entry = readdir(stream)) != NULL) {
        char *path;
        struct stat status;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        path = join_path(directory, entry->d_name);
        if (path == NULL) { ok = 0; break; }
        if (lstat(path, &status) != 0) ok = errno == ENOENT;
        else if (S_ISDIR(status.st_mode)) ok = remove_tree(path, error, error_size);
        else ok = unlink(path) == 0;
        free(path);
    }
    closedir(stream);
    if (ok) ok = rmdir(directory) == 0;
    if (!ok) package_error(error, error_size,
                           "could not completely remove '%s'", directory);
    return ok;
}
#endif

int zsharp_package_uninstall(const char *package_path, int delete_package,
                             char *error, size_t error_size) {
    ZSharpPackageInfo info;
    char *root;
    int ok = 1;
    if (!zsharp_package_read_info(package_path, &info, error, error_size))
        return 0;
    root = package_cache_root(package_path, NULL, NULL, &info, error, error_size);
    zsharp_package_info_free(&info);
    if (root == NULL) return 0;
#ifdef _WIN32
    if (package_file_attributes(root) != INVALID_FILE_ATTRIBUTES)
        ok = remove_tree(root, error, error_size);
#else
    {
        struct stat status;
        if (lstat(root, &status) == 0) ok = remove_tree(root, error, error_size);
    }
#endif
    free(root);
    if (ok && delete_package && remove(package_path) != 0) {
        package_error(error, error_size, "could not delete '%s'", package_path);
        ok = 0;
    }
    return ok;
}
