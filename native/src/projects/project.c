#define _CRT_SECURE_NO_WARNINGS

#include "project.h"
#include "language/system_ops.h"
#include "game/achievement.h"

#include "window/window_style.h"

#include "game/game_model.h"
#include "xr/xr_input.h"
#include "game/gamepad_input.h"
#include "interop/c_syntax.h"
#include "interop/rype_module.h"
#include "zsharp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

typedef struct SearchState {
    const char *file_name;
    char *match;
    int failed;
    int excluded_match;
    char *error;
    size_t error_size;
} SearchState;

static void set_error(char *error, size_t error_size, const char *message);

#if defined(ZSHARP_PLAYER_ONLY) && !defined(ZSHARP_ANDROID_OPENXR)
/* One private package per SDL player process. All its callback threads
 * must see the same Android exclusions, even during module discovery. */
static const ZSharpProjectFileFilter *active_file_filter;
#else
static thread_local const ZSharpProjectFileFilter *active_file_filter;
#endif

const ZSharpProjectFileFilter *zsharp_project_use_file_filter(const ZSharpProjectFileFilter *filter) {
    const ZSharpProjectFileFilter *previous = active_file_filter;
    active_file_filter = filter;
    return previous;
}

static int project_file_excluded(const char *path, int directory, char *error,
                                 size_t error_size) {
    if (active_file_filter == NULL) return 0;
    int excluded = active_file_filter->excludes(active_file_filter->data, path, directory);
    if (excluded < 0) set_error(error, error_size, "out of memory applying the package file filter");
    return excluded;
}

static int python_dependency_directory(const char *name) {
    return strcmp(name, ".zpip") == 0 || strcmp(name, ".zpip.install-lock") == 0;
}

static int ignored_project_directory(const char *name) {
    return python_dependency_directory(name) ||
           strcmp(name, ".git") == 0 || strcmp(name, ".gradle") == 0 ||
           strcmp(name, ".idea") == 0 || strcmp(name, ".vscode") == 0 ||
           strcmp(name, ".ztemp") == 0 || strcmp(name, ".zsharp-bytecode") == 0 ||
           strcmp(name, ".zsharp-targets") == 0 ||
           strcmp(name, "build") == 0 || strcmp(name, "target") == 0 ||
           strcmp(name, "Packages") == 0 || strcmp(name, "Dependencies") == 0 || strcmp(name, "node_modules") == 0;
}

char *zsharp_project_dependency_root(const char *root, const char *id, char *error, size_t error_size) {
    ZSharpSettings owner, installed;
    ZSharpDiagnostic diagnostic;
    const ZSharpDependency *dependency;
    char *path = NULL;
    size_t capacity;
    if (!zsharp_settings_load(root, &owner, &diagnostic, error, error_size)) return NULL;
    if (strcmp(id, owner.project_id) == 0) {
        zsharp_settings_free(&owner);
        return zsharp_copy_text(root, strlen(root));
    }
    dependency = zsharp_settings_find_dependency(&owner, id);
    if (!dependency) {
        snprintf(error, error_size, "project '%s' is not listed in Dependencies", id);
        zsharp_settings_free(&owner); return NULL;
    }
    capacity = strlen(root) + strlen(id) + 96;
    path = (char *)malloc(capacity);
    if (path) snprintf(path, capacity, "%s/Dependencies/%s/%u.%u.%u.%u", root, id,
        dependency->version[0], dependency->version[1], dependency->version[2], dependency->version[3]);
    if (!path || !zsharp_settings_load(path, &installed, &diagnostic, error, error_size)) {
        free(path); path = NULL;
    } else {
        if (strcmp(installed.project_id, id) != 0 || memcmp(installed.version, dependency->version, sizeof(installed.version)) != 0) {
            snprintf(error, error_size, "installed dependency '%s' does not match its declared PID/version", id);
            free(path); path = NULL;
        }
        zsharp_settings_free(&installed);
    }
    zsharp_settings_free(&owner);
    return path;
}

int zsharp_project_foreign_root(const char *root, const char *module,
    char **resolved_root, const char **local_module, char *error, size_t error_size) {
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic;
    const char *dot = strchr(module, '.');
    char id[256];
    *resolved_root = NULL; *local_module = module;
    if (!zsharp_settings_load(root, &settings, &diagnostic, error, error_size)) return 0;
    if (dot && (size_t)(dot - module) < sizeof(id)) {
        memcpy(id, module, (size_t)(dot - module)); id[dot - module] = '\0';
        if (strcmp(id, settings.project_id) == 0) *local_module = dot + 1;
        else if (zsharp_settings_find_dependency(&settings, id)) {
            zsharp_settings_free(&settings);
            *resolved_root = zsharp_project_dependency_root(root, id, error, error_size);
            *local_module = dot + 1;
            return *resolved_root != NULL;
        }
    }
    zsharp_settings_free(&settings);
    *resolved_root = zsharp_copy_text(root, strlen(root));
    if (!*resolved_root) snprintf(error, error_size, "out of memory");
    return *resolved_root != NULL;
}

static int has_extension(const char *name, const char *extension) {
    size_t name_length = strlen(name);
    size_t extension_length = strlen(extension);
    return name_length > extension_length &&
           memcmp(name + name_length - extension_length,
                  extension, extension_length) == 0;
}

static int search_extension_matches(const char *name,const char *extension) {
    size_t n=strlen(name),e=strlen(extension),i;
    if(n<e)return 0;
    for(i=0;i<e;i++) {
        unsigned char a=(unsigned char)name[n-e+i],b=(unsigned char)extension[i];
        if(a>='A'&&a<='Z')a+=(unsigned char)('a'-'A');
        if(b>='A'&&b<='Z')b+=(unsigned char)('a'-'A');
        if(a!=b)return 0;
    }
    return 1;
}

static int append_source_path(ZSharpSourceList *sources, char *path,
                              char *error, size_t error_size) {
    char **resized = (char **)realloc(
        sources->items, (sources->count + 1) * sizeof(*sources->items));
    if (resized == NULL) {
        free(path);
        set_error(error, error_size, "out of memory");
        return 0;
    }
    sources->items = resized;
    sources->items[sources->count++] = path;
    return 1;
}

static int compare_source_paths(const void *left, const void *right) {
    const char *const *a = (const char *const *)left;
    const char *const *b = (const char *const *)right;
    return strcmp(*a, *b);
}

static void set_error(char *error, size_t error_size, const char *message) {
    if (error != NULL && error_size > 0) {
        snprintf(error, error_size, "%s", message);
    }
}

static char *join_path(const char *directory, const char *name) {
    size_t directory_length = strlen(directory);
    size_t name_length = strlen(name);
    int needs_separator = directory_length > 0 &&
                          directory[directory_length - 1] != '/' &&
                          directory[directory_length - 1] != '\\';
    char *path = (char *)malloc(directory_length + (size_t)needs_separator +
                               name_length + 1);
    if (path == NULL) {
        return NULL;
    }
    memcpy(path, directory, directory_length);
    if (needs_separator) {
#ifdef _WIN32
        path[directory_length++] = '\\';
#else
        path[directory_length++] = '/';
#endif
    }
    memcpy(path + directory_length, name, name_length);
    path[directory_length + name_length] = '\0';
    return path;
}

static int source_name_matches(const char *entry_name, const char *file_name) {
    size_t entry_length = strlen(entry_name);
    size_t name_length = strlen(file_name);
    size_t extension_length = strlen(ZSHARP_SOURCE_EXTENSION);
    return entry_length == name_length + extension_length &&
           memcmp(entry_name, file_name, name_length) == 0 &&
           memcmp(entry_name + name_length, ZSHARP_SOURCE_EXTENSION,
                  extension_length) == 0;
}

static void accept_match(SearchState *state, char *path) {
    if (state->match != NULL) {
        if (state->error != NULL && state->error_size > 0) {
            snprintf(state->error, state->error_size,
                     "Z# file '%s' is ambiguous; found both '%s' "
                     "and '%s'",
                     state->file_name, state->match, path);
        }
        free(path);
        state->failed = 1;
        return;
    }
    state->match = path;
}

static int exclude_from_search(SearchState *state, const char *path, int directory) {
    int excluded = project_file_excluded(path, directory, state->error, state->error_size);
    if (excluded < 0) state->failed = 1;
    else if (excluded > 0 && !directory) state->excluded_match = 1;
    return excluded != 0;
}

#ifdef _WIN32
static void search_directory(const char *directory, SearchState *state) {
    WIN32_FIND_DATAA entry;
    char *pattern;
    HANDLE search;
    if (state->failed) {
        return;
    }
    pattern = join_path(directory, "*");
    if (pattern == NULL) {
        set_error(state->error, state->error_size, "out of memory");
        state->failed = 1;
        return;
    }
    search = FindFirstFileA(pattern, &entry);
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        if (code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND &&
            code != ERROR_ACCESS_DENIED) {
            set_error(state->error, state->error_size,
                      "could not search the Z# project directory");
            state->failed = 1;
        }
        return;
    }
    do {
        char *path;
        if (strcmp(entry.cFileName, ".") == 0 ||
            strcmp(entry.cFileName, "..") == 0) {
            continue;
        }
        path = join_path(directory, entry.cFileName);
        if (path == NULL) {
            set_error(state->error, state->error_size, "out of memory");
            state->failed = 1;
            break;
        }
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            if (strcmp(entry.cFileName, "Dependencies") != 0 &&
                !python_dependency_directory(entry.cFileName) &&
                (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
                !exclude_from_search(state, path, 1)) {
                search_directory(path, state);
            }
            free(path);
        } else if (source_name_matches(entry.cFileName, state->file_name) &&
                   !exclude_from_search(state, path, 0)) {
            accept_match(state, path);
        } else {
            free(path);
        }
    } while (!state->failed && FindNextFileA(search, &entry));
    FindClose(search);
}
#else
static void search_directory(const char *directory, SearchState *state) {
    DIR *stream;
    struct dirent *entry;
    if (state->failed) {
        return;
    }
    stream = opendir(directory);
    if (stream == NULL) {
        if (errno != EACCES && errno != ENOENT) {
            set_error(state->error, state->error_size,
                      "could not search the Z# project directory");
            state->failed = 1;
        }
        return;
    }
    while (!state->failed && (entry = readdir(stream)) != NULL) {
        char *path;
        struct stat status;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        path = join_path(directory, entry->d_name);
        if (path == NULL) {
            set_error(state->error, state->error_size, "out of memory");
            state->failed = 1;
            break;
        }
        if (lstat(path, &status) != 0) {
            free(path);
            continue;
        }
        if (S_ISDIR(status.st_mode)) {
            if (strcmp(entry->d_name, "Dependencies") != 0 &&
                !python_dependency_directory(entry->d_name) &&
                !exclude_from_search(state, path, 1)) search_directory(path, state);
            free(path);
        } else if (S_ISREG(status.st_mode) &&
                   source_name_matches(entry->d_name, state->file_name) &&
                   !exclude_from_search(state, path, 0)) {
            accept_match(state, path);
        } else {
            free(path);
        }
    }
    closedir(stream);
}
#endif

char *zsharp_project_current_directory(char *error, size_t error_size) {
#ifdef _WIN32
    DWORD required = GetCurrentDirectoryA(0, NULL);
    char *directory;
    if (required == 0) {
        set_error(error, error_size, "could not determine the project directory");
        return NULL;
    }
    directory = (char *)malloc(required);
    if (directory == NULL) {
        set_error(error, error_size, "out of memory");
        return NULL;
    }
    if (GetCurrentDirectoryA(required, directory) == 0) {
        free(directory);
        set_error(error, error_size, "could not determine the project directory");
        return NULL;
    }
    return directory;
#else
    size_t size = 256;
    for (;;) {
        char *directory = (char *)malloc(size);
        if (directory == NULL) {
            set_error(error, error_size, "out of memory");
            return NULL;
        }
        if (getcwd(directory, size) != NULL) {
            return directory;
        }
        free(directory);
        if (errno != ERANGE || size > ((size_t)1 << 20)) {
            set_error(error, error_size,
                      "could not determine the project directory");
            return NULL;
        }
        size *= 2;
    }
#endif
}

static int path_is_directory(const char *path) {
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat status;
    return stat(path, &status) == 0 && S_ISDIR(status.st_mode);
#endif
}

static int path_is_file(const char *path) {
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
    struct stat status;
    return stat(path, &status) == 0 && S_ISREG(status.st_mode);
#endif
}

static char *absolute_path(const char *path, char *error, size_t error_size) {
#ifdef _WIN32
    DWORD required = GetFullPathNameA(path, 0, NULL, NULL);
    char *result;
    if (required == 0) {
        set_error(error, error_size, "could not resolve the project path");
        return NULL;
    }
    result = (char *)malloc(required);
    if (result == NULL) {
        set_error(error, error_size, "out of memory");
        return NULL;
    }
    if (GetFullPathNameA(path, required, result, NULL) == 0) {
        free(result);
        set_error(error, error_size, "could not resolve the project path");
        return NULL;
    }
    return result;
#else
    char *result = realpath(path, NULL);
    if (result == NULL) {
        if (error != NULL && error_size > 0) {
            snprintf(error, error_size, "could not resolve '%s': %s", path,
                     strerror(errno));
        }
    }
    return result;
#endif
}

static void trim_to_parent(char *path) {
    size_t length = strlen(path);
    while (length > 1 && (path[length - 1] == '/' ||
                           path[length - 1] == '\\')) {
#ifdef _WIN32
        if (length == 3 && path[1] == ':') break;
#endif
        path[--length] = '\0';
    }
    while (length > 0 && path[length - 1] != '/' &&
           path[length - 1] != '\\') {
        length--;
    }
    if (length == 0) {
        path[0] = '.';
        path[1] = '\0';
        return;
    }
#ifdef _WIN32
    if (length == 3 && path[1] == ':') {
        path[length] = '\0';
        return;
    }
#endif
    if (length == 1) {
        path[1] = '\0';
        return;
    }
    path[length - 1] = '\0';
}

char *zsharp_project_find_root(const char *start_path, char *error,
                               size_t error_size) {
    char *cursor;
    if (start_path == NULL || start_path[0] == '\0') {
        cursor = zsharp_project_current_directory(error, error_size);
    } else {
        cursor = absolute_path(start_path, error, error_size);
    }
    if (cursor == NULL) return NULL;
    if (!path_is_directory(cursor)) trim_to_parent(cursor);
    for (;;) {
        char *settings_path = join_path(cursor, ZSHARP_SETTINGS_FILE);
        char *before;
        if (settings_path == NULL) {
            free(cursor);
            set_error(error, error_size, "out of memory");
            return NULL;
        }
        if (path_is_file(settings_path)) {
            free(settings_path);
            return cursor;
        }
        free(settings_path);
        before = zsharp_copy_text(cursor, strlen(cursor));
        if (before == NULL) {
            free(cursor);
            set_error(error, error_size, "out of memory");
            return NULL;
        }
        trim_to_parent(cursor);
        if (strcmp(before, cursor) == 0) {
            if (error != NULL && error_size > 0) {
                snprintf(error, error_size,
                         "could not find %s at or above '%s'",
                         ZSHARP_SETTINGS_FILE, start_path == NULL ? "." : start_path);
            }
            free(before);
            free(cursor);
            return NULL;
        }
        free(before);
    }
}

int zsharp_project_find_source(const char *project_root, const char *file_name,
                               char **source_path, char *error,
                               size_t error_size) {
    SearchState state;
    memset(&state, 0, sizeof(state));
    state.file_name = file_name;
    state.error = error;
    state.error_size = error_size;
    search_directory(project_root, &state);
    if (state.failed) {
        free(state.match);
        return 0;
    }
    if (state.match == NULL) {
        if (error != NULL && error_size > 0) {
            if (state.excluded_match) {
                snprintf(error, error_size,
                         "Z# file '%s%s' is excluded from the selected package target",
                         file_name, ZSHARP_SOURCE_EXTENSION);
            } else {
                snprintf(error, error_size,
                         "could not find Z# file '%s%s' anywhere under '%s'",
                         file_name, ZSHARP_SOURCE_EXTENSION, project_root);
            }
        }
        return 0;
    }
    *source_path = state.match;
    return 1;
}

#ifdef _WIN32
static int list_source_directory(const char *directory,
                                 ZSharpSourceList *sources,
                                 const char *extension,
                                 unsigned search_depth,
                                 char *error, size_t error_size) {
    WIN32_FIND_DATAA entry;
    char *pattern = join_path(directory, "*");
    HANDLE search;
    int ok = 1;
    if(search_depth>256){set_error(error,error_size,"File.searchExtension directory nesting exceeds 256");return 0;}
    if (pattern == NULL) {
        set_error(error, error_size, "out of memory");
        return 0;
    }
    search = FindFirstFileA(pattern, &entry);
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ||
            code == ERROR_ACCESS_DENIED) return 1;
        set_error(error, error_size,
                  "could not enumerate the Z# project directory");
        return 0;
    }
    do {
        char *path;
        int excluded;
        int is_directory = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if ((search_depth && (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) ||
            strcmp(entry.cFileName, ".") == 0 ||
            strcmp(entry.cFileName, "..") == 0) continue;
        path = join_path(directory, entry.cFileName);
        if (path == NULL) {
            set_error(error, error_size, "out of memory");
            ok = 0;
            break;
        }
        if (!search_depth && (excluded = project_file_excluded(path, is_directory, error, error_size)) != 0) {
            free(path);
            ok = excluded > 0;
            continue;
        }
        if (is_directory) {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0 &&
                (search_depth || !ignored_project_directory(entry.cFileName))) {
                ok = list_source_directory(path, sources, extension, search_depth?search_depth+1:0, error,
                                           error_size);
            }
            free(path);
        } else if (search_depth ? search_extension_matches(entry.cFileName,extension) : has_extension(entry.cFileName, extension)) {
            ok = append_source_path(sources, path, error, error_size);
        } else {
            free(path);
        }
    } while (ok && FindNextFileA(search, &entry));
    FindClose(search);
    return ok;
}
#else
static int list_source_directory(const char *directory,
                                 ZSharpSourceList *sources,
                                 const char *extension,
                                 unsigned search_depth,
                                 char *error, size_t error_size) {
    DIR *stream = opendir(directory);
    struct dirent *entry;
    int ok = 1;
    if(search_depth>256){if(stream)closedir(stream);set_error(error,error_size,"File.searchExtension directory nesting exceeds 256");return 0;}
    if (stream == NULL) {
        if (errno == EACCES || errno == ENOENT) return 1;
        set_error(error, error_size,
                  "could not enumerate the Z# project directory");
        return 0;
    }
    while (ok && (entry = readdir(stream)) != NULL) {
        char *path;
        struct stat status;
        int excluded;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) continue;
        path = join_path(directory, entry->d_name);
        if (path == NULL) {
            set_error(error, error_size, "out of memory");
            ok = 0;
            break;
        }
        if (lstat(path, &status) != 0) {
            free(path);
            continue;
        }
        if (!search_depth && (excluded = project_file_excluded(path, S_ISDIR(status.st_mode), error, error_size)) != 0) {
            free(path);
            ok = excluded > 0;
            continue;
        }
        if (S_ISDIR(status.st_mode)) {
            if (search_depth || !ignored_project_directory(entry->d_name))
                ok = list_source_directory(path, sources, extension, search_depth?search_depth+1:0, error,
                                           error_size);
            free(path);
        } else if (S_ISREG(status.st_mode) &&
                   (search_depth ? search_extension_matches(entry->d_name,extension) : has_extension(entry->d_name, extension))) {
            ok = append_source_path(sources, path, error, error_size);
        } else {
            free(path);
        }
    }
    closedir(stream);
    return ok;
}
#endif

int zsharp_project_list_sources(const char *project_root,
                                ZSharpSourceList *sources,
                                char *error, size_t error_size) {
    return zsharp_project_list_files(project_root, ZSHARP_SOURCE_EXTENSION,
                                     sources, error, error_size);
}

int zsharp_project_list_files(const char *project_root, const char *extension,
                              ZSharpSourceList *sources,
                              char *error, size_t error_size) {
    memset(sources, 0, sizeof(*sources));
    if (extension == NULL || extension[0] != '.') {
        set_error(error, error_size, "project file extension must start with '.'");
        return 0;
    }
    if (!list_source_directory(project_root, sources, extension, 0, error,
                               error_size)) {
        zsharp_project_source_list_free(sources);
        return 0;
    }
    if (sources->count > 1)
        qsort(sources->items, sources->count, sizeof(*sources->items),
              compare_source_paths);
    return 1;
}

int zsharp_project_search_files(const char *project_root, const char *extension,
                               ZSharpSourceList *sources, char *error, size_t error_size) {
    memset(sources,0,sizeof(*sources));
    if(!extension || extension[0]!='.' || !extension[1] ||
       strpbrk(extension,"/\\:*?[]") || strstr(extension,"..")) {
        set_error(error,error_size,"File.searchExtension requires an extension such as '.png'");return 0;
    }
    if(!list_source_directory(project_root,sources,extension,1,error,error_size)) {
        zsharp_project_source_list_free(sources);return 0;
    }
    qsort(sources->items,sources->count,sizeof(*sources->items),compare_source_paths);
    return 1;
}

void zsharp_project_source_list_free(ZSharpSourceList *sources) {
    size_t index;
    if (sources == NULL) return;
    for (index = 0; index < sources->count; index++) free(sources->items[index]);
    free(sources->items);
    memset(sources, 0, sizeof(*sources));
}

static char *read_source(const char *path, size_t *length) {
    FILE *file = fopen(path, "rb");
    long size;
    char *source;
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    source = (char *)malloc((size_t)size + 1);
    if (source == NULL) {
        fclose(file);
        return NULL;
    }
    if (size > 0 && fread(source, 1, (size_t)size, file) != (size_t)size) {
        free(source);
        fclose(file);
        return NULL;
    }
    source[size] = '\0';
    fclose(file);
    *length = (size_t)size;
    return source;
}

static char *source_stem(const char *path) {
    const char *name = path;
    const char *cursor;
    const char *dot;
    for (cursor = path; *cursor != '\0'; cursor++) {
        if (*cursor == '/' || *cursor == '\\') {
            name = cursor + 1;
        }
    }
    dot = strrchr(name, '.');
    if (dot == NULL) {
        dot = name + strlen(name);
    }
    return zsharp_copy_text(name, (size_t)(dot - name));
}

static char *source_display_path(const char *path, const char *root) {
    char *absolute = root == NULL ? NULL : absolute_path(path, NULL, 0);
    size_t root_size = root == NULL ? 0 : strlen(root);
    const char *start = path;
    char *display;
    while (*start != '\0') {
        if (*start == '/' || *start == '\\') path = start + 1;
        ++start;
    }
    if (absolute != NULL && root_size > 0 && strlen(absolute) > root_size &&
        strncmp(absolute, root, root_size) == 0) {
        if (absolute[root_size] == '/' || absolute[root_size] == '\\')
            path = absolute + root_size + 1;
        else if (root[root_size - 1] == '/' || root[root_size - 1] == '\\')
            path = absolute + root_size;
    }
    display = zsharp_copy_text(path, strlen(path));
    if (display != NULL)
        for (unsigned char *cursor = (unsigned char *)display; *cursor; ++cursor) {
#ifdef _WIN32
            if (*cursor == '\\') *cursor = '/';
#endif
            if (*cursor < ' ' || *cursor == 127 || *cursor == ':') *cursor = '?';
        }
    free(absolute);
    return display;
}

static thread_local const ZSharpSourceCache *active_source_cache;

const ZSharpSourceCache *zsharp_project_use_source_cache(const ZSharpSourceCache *cache) {
    const ZSharpSourceCache *previous = active_source_cache;
    active_source_cache = cache;
    return previous;
}

int zsharp_project_parse_file(const char *path, ZSharpProgram *program,
                              ZSharpDiagnostic *diagnostic, char *error,
                              size_t error_size) {
    if (active_source_cache != NULL)
        return active_source_cache->parse(active_source_cache->data, path,
                                          program, diagnostic, error, error_size);
    return zsharp_project_parse_uncached(path, program, diagnostic, error,
                                         error_size, NULL, NULL, NULL);
}

int zsharp_project_parse_uncached(const char *path, ZSharpProgram *program,
                                  ZSharpDiagnostic *diagnostic, char *error,
                                  size_t error_size, const unsigned char *expected_hash,
                                  int *cacheable, const ZSharpFunctionCache *functions) {
    size_t source_length = 0;
    char *source = read_source(path, &source_length);
    char *stem;
    char *project_root = NULL;
    ZSharpSettings settings;
    ZSharpCustomSyntaxRule *syntax_rules = NULL;
    size_t syntax_rule_count = 0;
    char syntax_error[512] = {0};
    ZSharpDiagnostic settings_diagnostic;
    int ok, can_cache = 0;
    if (cacheable != NULL) *cacheable = 0;
    memset(diagnostic, 0, sizeof(*diagnostic));
    if (source == NULL) {
        if (error != NULL && error_size > 0) {
            snprintf(error, error_size, "could not read '%s'", path);
        }
        return 0;
    }
    if (expected_hash != NULL) {
        unsigned char hash[ZSHARP_SHA256_SIZE];
        zsharp_sha256_bytes(source, source_length, hash);
        if (memcmp(hash, expected_hash, sizeof(hash)) != 0) {
            if (error != NULL && error_size > 0)
                snprintf(error, error_size, "'%s' changed during packaging; retry the build", path);
            free(source);
            return 0;
        }
    }
    stem = source_stem(path);
    if (stem == NULL) {
        free(source);
        set_error(error, error_size, "out of memory");
        return 0;
    }
    project_root = zsharp_project_find_root(path, syntax_error,
                                            sizeof(syntax_error));
    if (project_root != NULL &&
        zsharp_settings_load(project_root, &settings,
                             &settings_diagnostic, syntax_error,
                             sizeof(syntax_error))) {
        int uses_modules = 0;
        if (!zsharp_c_syntax_collect(source, project_root, settings.project_id,
                                     &syntax_rules, &syntax_rule_count,
                                     &uses_modules, syntax_error, sizeof(syntax_error))) {
            if (error != NULL && error_size > 0)
                snprintf(error, error_size, "%s", syntax_error);
            zsharp_settings_free(&settings);
            free(project_root);
            free(stem);
            free(source);
            return 0;
        }
        can_cache = !uses_modules;
        zsharp_settings_free(&settings);
    }
    if (cacheable != NULL) *cacheable = can_cache;
    if (can_cache && functions != NULL)
        ok = zsharp_parse_source_with_function_cache(source, stem, program, diagnostic, functions);
    else
        ok = zsharp_parse_source_with_syntax(source, stem, program, diagnostic,
                                             syntax_rules, syntax_rule_count);
    if (ok) {
        program->source_path = source_display_path(path, project_root);
        if (program->source_path == NULL) {
            zsharp_program_free(program);
            set_error(error, error_size, "out of memory");
            ok = 0;
        }
    }
    free(project_root);
    zsharp_c_syntax_free(syntax_rules, syntax_rule_count);
    free(stem);
    free(source);
    return ok;
}

static const ZSharpRoom *model_find_room(const ZSharpProgram *program,
                                         const char *name) {
    size_t index;
    for (index = 0; index < program->room_count; index++) {
        const ZSharpRoom *room = &program->rooms[index];
        if (strcmp(room->name, name) == 0 ||
            (room->qualified_name != NULL &&
             strcmp(room->qualified_name, name) == 0)) {
            return room;
        }
    }
    return NULL;
}

static const ZSharpVariable *model_find_variable(const ZSharpRoom *room,
                                                  const char *name) {
    size_t index;
    for (index = 0; index < room->variable_count; index++) {
        if (strcmp(room->variables[index].name, name) == 0) {
            return &room->variables[index];
        }
    }
    return NULL;
}

static const ZSharpJsonSchema *model_find_json_schema(
    const ZSharpRoom *room, const char *name) {
    size_t index;
    for (index = 0; index < room->json_schema_count; index++) {
        if (strcmp(room->json_schemas[index].name, name) == 0)
            return &room->json_schemas[index];
    }
    return NULL;
}

static const ZSharpFunction *model_find_function(const ZSharpRoom *room,
                                                  const char *name) {
    size_t index;
    for (index = 0; index < room->function_count; index++) {
        if (strcmp(room->functions[index].name, name) == 0) {
            return &room->functions[index];
        }
    }
    return NULL;
}

static int model_room_visible(const ZSharpRoom *target,
                              const ZSharpRoom *caller, int cross_file) {
    if (target == caller) return 1;
    if (cross_file) return target->visibility == ZVISIBILITY_NOTICED;
    if (target->visibility != ZVISIBILITY_SILENT) return 1;
    return target->parent_name != NULL && target->parent_name[0] != '\0' &&
           caller->qualified_name != NULL &&
           strcmp(target->parent_name, caller->qualified_name) == 0;
}

static int split_model_path(const char *path, char **storage, char **parts,
                            size_t maximum, size_t *count_output) {
    char *copy = zsharp_copy_text(path, strlen(path));
    char *cursor;
    size_t count = 1;
    if (copy == NULL) return 0;
    parts[0] = copy;
    for (cursor = copy; *cursor != '\0'; cursor++) {
        if (*cursor == '.') {
            *cursor = '\0';
            if (count == maximum || cursor[1] == '\0') {
                free(copy);
                return 0;
            }
            parts[count++] = cursor + 1;
        }
    }
    *storage = copy;
    *count_output = count;
    return 1;
}

static int import_matches_project_file(const ZSharpRoom *room,
                                       const char *project,
                                       const char *file) {
    size_t index;
    size_t project_length = strlen(project);
    size_t file_length = strlen(file);
    for (index = 0; index < room->import_count; index++) {
        const char *path = room->imports[index].path;
        size_t length = strlen(path);
        if (length >= project_length + 2 &&
            strncmp(path, project, project_length) == 0 &&
            path[project_length] == '.' && path[length - 2] == '.' &&
            path[length - 1] == '*') {
            return 1;
        }
        if (strncmp(path, project, project_length) == 0 &&
            path[project_length] == '.' && length > file_length &&
            path[length - file_length - 1] == '.' &&
            strcmp(path + length - file_length, file) == 0) {
            return 1;
        }
    }
    return 0;
}

static int require_file_import(const ZSharpProgram *program,
                               const ZSharpSettings *settings,
                               const ZSharpRoom *room, const char *file,
                               char *error, size_t error_size) {
    if (strcmp(file, program->source_name) == 0 ||
        import_matches_project_file(room, settings->project_id, file)) {
        return 1;
    }
    snprintf(error, error_size,
             "room '%s' uses file '%s' without importing it",
             room->qualified_name, file);
    return 0;
}

static int require_project_import(const ZSharpRoom *room,
                                  const ZSharpSettings *settings,
                                  const char *project, const char *file,
                                  char *error, size_t error_size) {
    if (strcmp(project, settings->project_id) != 0 &&
        zsharp_settings_find_dependency(settings, project) == NULL) {
        snprintf(error, error_size,
                 "project '%s' is not listed in Dependencies", project);
        return 0;
    }
    if (import_matches_project_file(room, project, file)) return 1;
    snprintf(error, error_size,
             "room '%s' uses '%s.%s' without importing that file",
             room->qualified_name, project, file);
    return 0;
}

static int require_game_scene_import(const ZSharpRoom *room,
                                     const ZSharpSettings *settings,
                                     char *error, size_t error_size) {
    size_t index;
    char exact[512];
    char wildcard[512];
    snprintf(exact, sizeof(exact), "%s.game.scene", settings->project_id);
    snprintf(wildcard, sizeof(wildcard), "%s.game.*", settings->project_id);
    for (index = 0; index < room->import_count; index++) {
        if (strcmp(room->imports[index].path, exact) == 0 ||
            strcmp(room->imports[index].path, wildcard) == 0) return 1;
    }
    snprintf(error, error_size,
             "room '%s' uses Game.scene without importing %s.game.scene()",
             room->qualified_name, settings->project_id);
    return 0;
}

static int validate_variable_access(const ZSharpProgram *target_program,
                                    const ZSharpRoom *caller,
                                    const char *room_name,
                                    const char *variable_name, int cross_file,
                                    const ZSharpVariable **variable_output,
                                    char *error, size_t error_size) {
    const ZSharpRoom *target_room = model_find_room(target_program, room_name);
    const ZSharpVariable *variable;
    if (target_room == NULL) {
        snprintf(error, error_size, "file '%s' has no room named '%s'",
                 target_program->source_name, room_name);
        return 0;
    }
    if (!model_room_visible(target_room, caller, cross_file)) {
        snprintf(error, error_size, "room '%s.%s' is not visible to '%s'",
                 target_program->source_name, room_name,
                 caller->qualified_name);
        return 0;
    }
    variable = model_find_variable(target_room, variable_name);
    if (variable == NULL) {
        snprintf(error, error_size, "room '%s.%s' has no value named '%s'",
                 target_program->source_name, room_name, variable_name);
        return 0;
    }
    if (target_room != caller && !variable->is_public) {
        snprintf(error, error_size,
                 "value '%s.%s' is silent outside its room", room_name,
                 variable_name);
        return 0;
    }
    if (variable_output != NULL) *variable_output = variable;
    return 1;
}

static int load_model_file(const char *project_root, const char *file,
                           ZSharpProgram *target, char **source_path,
                           char *error, size_t error_size) {
    ZSharpDiagnostic diagnostic;
    char load_error[512] = {0};
    if (!zsharp_project_find_source(project_root, file, source_path, error,
                                    error_size)) {
        return 0;
    }
    if (!zsharp_project_parse_file(*source_path, target, &diagnostic,
                                   load_error, sizeof(load_error))) {
        if (diagnostic.message[0] != '\0') {
            snprintf(error, error_size, "%s:%u:%u: %s", *source_path,
                     diagnostic.line, diagnostic.column, diagnostic.message);
        } else {
            snprintf(error, error_size, "%s", load_error);
        }
        free(*source_path);
        *source_path = NULL;
        return 0;
    }
    return 1;
}

static int validate_file_variable(const ZSharpProgram *program,
                                  const ZSharpSettings *settings,
                                  const ZSharpRoom *room,
                                  const char *project_root,
                                  const char *file, const char *target_room,
                                  const char *variable, char *error,
                                  size_t error_size) {
    ZSharpProgram target;
    char *source_path = NULL;
    int ok;
    if (!require_file_import(program, settings, room, file, error,
                             error_size)) return 0;
    if (strcmp(file, program->source_name) == 0) {
        return validate_variable_access(program, room, target_room, variable,
                                        0, NULL, error, error_size);
    }
    if (!load_model_file(project_root, file, &target, &source_path, error,
                         error_size)) {
        return 0;
    }
    ok = validate_variable_access(&target, room, target_room, variable, 1,
                                  NULL, error, error_size);
    zsharp_program_free(&target);
    free(source_path);
    return ok;
}

static int validate_object_member(const ZSharpProgram *target_program,
                                  const ZSharpRoom *caller,
                                  const char *holder_room,
                                  const char *object_name, int cross_file,
                                  const char *member_name, int is_method,
                                  char *error, size_t error_size) {
    const ZSharpVariable *object_variable = NULL;
    const ZSharpRoom *class_room;
    if (!validate_variable_access(target_program, caller, holder_room,
                                  object_name, cross_file, &object_variable,
                                  error, error_size)) {
        return 0;
    }
    if (object_variable->type != ZVALUE_OBJECT) {
        snprintf(error, error_size, "value '%s.%s' is not an object",
                 holder_room, object_name);
        return 0;
    }
    class_room = model_find_room(target_program, object_variable->object_type);
    if (class_room == NULL) {
        snprintf(error, error_size, "object type '%s' does not exist",
                 object_variable->object_type);
        return 0;
    }
    if (is_method) {
        const ZSharpFunction *method =
            model_find_function(class_room, member_name);
        if (method == NULL) {
            snprintf(error, error_size,
                     "room '%s' has no method named '%s'", class_room->name,
                     member_name);
            return 0;
        }
        if (method->is_horde) {
            snprintf(error, error_size,
                     "horde function '%s.%s' must be called with "
                     "Function.call", class_room->name, member_name);
            return 0;
        }
        if (!method->is_public && class_room != caller) {
            snprintf(error, error_size,
                     "method '%s.%s' is silent outside its room",
                     class_room->name, member_name);
            return 0;
        }
    } else {
        const ZSharpVariable *field =
            model_find_variable(class_room, member_name);
        if (field == NULL) {
            snprintf(error, error_size, "room '%s' has no field named '%s'",
                     class_room->name, member_name);
            return 0;
        }
        if (field->is_horde) {
            snprintf(error, error_size,
                     "horde field '%s.%s' must be accessed through its room",
                     class_room->name, member_name);
            return 0;
        }
        if (!field->is_public && class_room != caller) {
            snprintf(error, error_size,
                     "field '%s.%s' is silent outside its room",
                     class_room->name, member_name);
            return 0;
        }
    }
    return 1;
}

static int validate_file_object_member(
    const ZSharpProgram *program, const ZSharpSettings *settings,
    const ZSharpRoom *caller,
    const char *project_root, const char *file, const char *holder_room,
    const char *object_name, const char *member_name, int is_method,
    char *error, size_t error_size) {
    ZSharpProgram target;
    char *source_path = NULL;
    int ok;
    if (!require_file_import(program, settings, caller, file, error,
                             error_size)) {
        return 0;
    }
    if (strcmp(file, program->source_name) == 0) {
        return validate_object_member(program, caller, holder_room,
                                      object_name, 0, member_name, is_method,
                                      error, error_size);
    }
    if (!load_model_file(project_root, file, &target, &source_path, error,
                         error_size)) {
        return 0;
    }
    ok = validate_object_member(&target, caller, holder_room, object_name, 1,
                                member_name, is_method, error, error_size);
    zsharp_program_free(&target);
    free(source_path);
    return ok;
}

static const ZSharpJsonSchema *model_find_json_variable(
    const ZSharpRoom *room, const char *name) {
    const ZSharpVariable *variable = model_find_variable(room, name);
    if (variable == NULL || variable->object_type == NULL ||
        strncmp(variable->object_type, "$json:", 6) != 0) return NULL;
    return model_find_json_schema(room, variable->object_type + 6);
}

static int validate_json_fields(const ZSharpJsonSchema *schema, char **parts,
                                size_t count, const char *last, int write,
                                char *error, size_t error_size) {
    const ZSharpJsonField *fields = schema->fields;
    size_t field_count = schema->field_count;
    size_t member;
    for (member = 0; member < count + (last != NULL); member++) {
        const char *name = member < count ? parts[member] : last;
        const ZSharpJsonField *field = NULL;
        size_t index;
        for (index = 0; index < field_count; index++) {
            if (strcmp(fields[index].name, name) == 0) {
                field = &fields[index];
                break;
            }
        }
        if (field == NULL) {
            snprintf(error, error_size, "JSON schema '%s' has no field named '%s' here",
                     schema->name, name);
            return 0;
        }
        if (write && member + 1 == count + (last != NULL) &&
            field->type == ZVALUE_OBJECT) {
            snprintf(error, error_size,
                     "JSON object fields cannot be replaced; assign a nested field");
            return 0;
        }
        fields = field->fields;
        field_count = field->field_count;
    }
    return 1;
}

static int validate_json_value_path(
    const ZSharpProgram *program, const ZSharpSettings *settings,
    const ZSharpRoom *room, const char *project_root, char **parts, size_t count,
    const char *last, int write, int local_shadow, char *error,
    size_t error_size) {
    const ZSharpJsonSchema *schema;
    const ZSharpRoom *holder;
    ZSharpProgram module;
    const ZSharpProgram *target = program;
    char *source_path = NULL;
    size_t holder_index = 0;
    int cross_file = 0;
    int result = 0;

    schema = local_shadow ? NULL : model_find_json_variable(room, parts[0]);
    if (schema != NULL)
        return validate_json_fields(schema, parts + 1, count - 1, last, write,
                                    error, error_size) ? 1 : -1;
    if (count < 2 || (count == 2 && last == NULL)) return 0;
    holder = model_find_room(program, parts[0]);
    schema = holder != NULL ? model_find_json_variable(holder, parts[1]) : NULL;
    if (schema == NULL && count >= 3 && (count > 3 || last != NULL)) {
        holder_index = 1;
        cross_file = strcmp(parts[0], program->source_name) != 0;
        if (cross_file) {
            char file_error[512];
            if (holder != NULL || import_matches_project_file(room, parts[0], parts[1]) ||
                !import_matches_project_file(room, settings->project_id, parts[0]) ||
                !load_model_file(project_root, parts[0], &module, &source_path,
                                 file_error, sizeof(file_error))) return 0;
            target = &module;
        }
        holder = model_find_room(target, parts[1]);
        schema = holder != NULL ? model_find_json_variable(holder, parts[2]) : NULL;
    }
    if (schema != NULL) {
        result = validate_variable_access(target, room, parts[holder_index],
                                          parts[holder_index + 1], cross_file,
                                          NULL, error, error_size) &&
                 validate_json_fields(schema, parts + holder_index + 2,
                                      count - holder_index - 2, last, write,
                                      error, error_size) ? 1 : -1;
    }
    if (target == &module) {
        zsharp_program_free(&module);
        free(source_path);
    }
    return result;
}

static int is_window_input_read_name(const char *name) {
    return strcmp(name, "contents") == 0 ||
           strcmp(name, "selected") == 0 ||
           strcmp(name, "totalcharacters") == 0 ||
           strcmp(name, "currentcolumn") == 0 ||
           strcmp(name, "totallines") == 0 ||
           strcmp(name, "currentline") == 0;
}

static int validate_window_input_read(
    const ZSharpProgram *program, const ZSharpSettings *settings,
    const ZSharpRoom *room, const char *project_root, char **parts,
    size_t count, char *error, size_t error_size) {
    ZSharpProgram target;
    ZSharpDiagnostic diagnostic;
    char parse_error[512] = {0};
    char *source_path = NULL;
    const char *element_name = parts[count - 2];
    const char *field_name = parts[count - 1];
    size_t element_index;
    int loaded = 0;
    (void)program;
    memset(&target, 0, sizeof(target));
    memset(&diagnostic, 0, sizeof(diagnostic));
    if (count == 3) {
        if (!require_file_import(program, settings, room, parts[0], error,
                                 error_size)) return 0;
        if (!load_model_file(project_root, parts[0], &target, &source_path,
                             error, error_size)) return 0;
        loaded = 1;
    } else if (count == 2 && settings->has_window &&
               settings->window_startup != NULL) {
        source_path = join_path(project_root, settings->window_startup);
        if (source_path == NULL) {
            snprintf(error, error_size, "out of memory");
            return 0;
        }
        if (!zsharp_project_parse_file(source_path, &target, &diagnostic,
                                       parse_error, sizeof(parse_error))) {
            snprintf(error, error_size, "could not validate active window: %s",
                     diagnostic.message[0] == '\0' ? parse_error
                                                     : diagnostic.message);
            free(source_path);
            return 0;
        }
        loaded = 1;
    }
    if (!loaded || target.script_type != ZSCRIPT_WINDOW) {
        snprintf(error, error_size,
                 "text input values can only be read by a window project");
        if (loaded) zsharp_program_free(&target);
        free(source_path);
        return 0;
    }
    for (element_index = 0; element_index < target.window.element_count;
         element_index++) {
        const ZSharpUIElement *element = &target.window.elements[element_index];
        if (strcmp(element->name, element_name) != 0) continue;
        if (element->type == ZUI_DROPDOWN &&
            strcmp(field_name, "selected") == 0) {
            zsharp_program_free(&target);
            free(source_path);
            return 1;
        } else if (element->type != ZUI_TEXT_INPUT) {
            snprintf(error, error_size,
                     "UI element '%s' is not a textInput or dropdown",
                     element_name);
        } else if (strcmp(field_name, "contents") != 0) {
            const ZSharpUIProperty *type = NULL;
            size_t property_index;
            for (property_index = 0;
                 property_index < element->property_count; property_index++) {
                if (strcmp(element->properties[property_index].name,
                           "type") == 0) {
                    type = &element->properties[property_index];
                    break;
                }
            }
            if (type == NULL || type->text_value == NULL ||
                strcmp(type->text_value, "text") != 0) {
                snprintf(error, error_size,
                         "%s is only available on text textInputs",
                         field_name);
            } else {
                zsharp_program_free(&target);
                free(source_path);
                return 1;
            }
        } else {
            zsharp_program_free(&target);
            free(source_path);
            return 1;
        }
        zsharp_program_free(&target);
        free(source_path);
        return 0;
    }
    snprintf(error, error_size,
             "window has no textInput or dropdown named '%s'",
             element_name);
    zsharp_program_free(&target);
    free(source_path);
    return 0;
}

static int validate_file_function(const ZSharpProgram *program,
                                  const ZSharpSettings *settings,
                                  const ZSharpRoom *caller,
                                  const char *project_root,
                                  const char *file, const char *room_name,
                                   const char *function_name,
                                   uint32_t argument_count,
                                   int requires_value,
                                   const char *outcome_name, char *error,
                                   size_t error_size) {
    ZSharpProgram target;
    char *source_path = NULL;
    const ZSharpRoom *target_room;
    const ZSharpFunction *function;
    size_t outcome_index;
    int has_outcome = 0;
    int selects_outcome = outcome_name != NULL && outcome_name[0] != '\0';
    int cross_file = strcmp(file, program->source_name) != 0;
    int ok = 0;
    if (!require_file_import(program, settings, caller, file, error,
                             error_size)) {
        return 0;
    }
    if (!cross_file) {
        target_room = model_find_room(program, room_name);
    } else {
        if (!load_model_file(project_root, file, &target, &source_path, error,
                             error_size)) {
            return 0;
        }
        target_room = model_find_room(&target, room_name);
    }
    function = target_room == NULL
        ? NULL
        : model_find_function(target_room, function_name);
    if (target_room == NULL || function == NULL) {
        snprintf(error, error_size,
                 "Function.call could not resolve '%s.%s.%s'", file,
                 room_name, function_name);
    } else if (!model_room_visible(target_room, caller, cross_file) ||
               (!function->is_public && target_room != caller)) {
        snprintf(error, error_size,
                 "Function.call target '%s.%s' is not visible", room_name,
                 function_name);
    } else if (argument_count != UINT32_MAX &&
               function->parameter_count != argument_count) {
        snprintf(error, error_size,
                 "function '%s.%s' expects %zu argument(s), but received %u",
                 room_name, function_name, function->parameter_count,
                 argument_count);
    } else if (selects_outcome &&
               function->return_type != ZRETURN_VOID) {
        snprintf(error, error_size,
                 "only a brain can select named outcome '%s'", outcome_name);
    } else {
        for (outcome_index = 0; outcome_index < function->outcome_count;
             outcome_index++) {
            if (strcmp(function->outcome_names[outcome_index],
                       selects_outcome ? outcome_name : "") == 0) {
                has_outcome = 1;
                break;
            }
        }
        if (selects_outcome && !has_outcome) {
            snprintf(error, error_size,
                     "brain '%s.%s' has no named if '%s'", room_name,
                     function_name, outcome_name);
        } else if (requires_value && function->return_type == ZRETURN_VOID &&
                   !selects_outcome) {
        snprintf(error, error_size,
                     "brain '%s.%s' requires a named if selector",
                     room_name, function_name);
        } else {
            ok = 1;
        }
    }
    if (cross_file) {
        zsharp_program_free(&target);
        free(source_path);
    }
    return ok;
}

static int function_has_prior_local(const ZSharpFunction *function,
                                    size_t instruction_index,
                                    const char *name);
static int function_has_dynamic_object(const ZSharpFunction *function,
                                       size_t instruction_index,
                                       const char *name);
static int project_version_before(const ZSharpSettings *settings,
                                  unsigned major, unsigned minor,
                                  unsigned patch, unsigned revision);

static int validate_foreign_call(const ZSharpProgram *program,
                                const ZSharpSettings *settings,
                                const ZSharpRoom *room,
                                const ZSharpInstruction *instruction,
                                const char *project_root,
                                const char *language, const char *label,
                                const char *extension, unsigned min_patch,
                                char *error,
                                size_t error_size) {
    char qualified[1024];
    char relative[1024];
    char absolute[2048];
    char *resolved_root = NULL;
    const char *module = instruction->call_file;
    const char *local_module = module;
    size_t project_length = strlen(settings->project_id);
    size_t index;
    int imported = 0;
    int rype = strcmp(language, "ryp") == 0;
    int modern_bridge = strcmp(language, "cs") == 0 ||
                        strcmp(language, "java") == 0 ||
                        strcmp(language, "go") == 0 ||
                        strcmp(language, "rb") == 0;
    FILE *file;
    if (rype && (ZSHARP_VERSION_MAJOR < 2 || project_version_before(settings, 2, 0, 0, 0))) {
        snprintf(error, error_size, "RYPE imports require ZSharp: [2.0.0.0]: or newer");
        return 0;
    }
    if (modern_bridge && project_version_before(settings, 1, 4, 0, 0)) {
        snprintf(error, error_size,
                 "%s imports require ZSharp: [1.4.0.0]: or newer", label);
        return 0;
    }
    if (!modern_bridge && !rype && project_version_before(settings, 1, 1, min_patch, 0)) {
        snprintf(error, error_size,
                 "%s imports require ZSharp: [1.1.%u.0]: or newer",
                 label, min_patch);
        return 0;
    }
    if (strncmp(module, settings->project_id, project_length) == 0 &&
        module[project_length] == '.') {
        local_module = module + project_length + 1;
        snprintf(qualified, sizeof(qualified), "%s:%s", language, module);
    } else {
        const char *dot = strchr(module, '.');
        char id[256];
        int dependency_module = 0;
        if (dot && (size_t)(dot - module) < sizeof(id)) {
            memcpy(id, module, (size_t)(dot - module)); id[dot - module] = '\0';
            dependency_module = zsharp_settings_find_dependency(settings, id) != NULL;
        }
        if (dependency_module) snprintf(qualified, sizeof(qualified), "%s:%s", language, module);
        else snprintf(qualified, sizeof(qualified), "%s:%s.%s", language, settings->project_id, module);
    }
    for (index = 0; index < room->import_count; index++) {
        const char *candidate = room->imports[index].path;
        size_t length = strlen(candidate);
        if (strcmp(candidate, qualified) == 0 ||
            (length >= 2 && candidate[length - 2] == '.' &&
             candidate[length - 1] == '*' &&
             strncmp(candidate, qualified, length - 1) == 0)) {
            imported = 1;
            break;
        }
    }
    if (!imported) {
        snprintf(error, error_size,
                 "%s call '%s:%s' requires import %s()", label,
                 module, instruction->call_function, qualified);
        return 0;
    }
    if (!zsharp_project_foreign_root(project_root, module, &resolved_root, &local_module, error, error_size)) return 0;
    if (rype && (!zsharp_ryp_valid_name(local_module, 1) ||
                 !zsharp_ryp_valid_name(instruction->call_function, 0) ||
                 (instruction->call_room && *instruction->call_room))) {
        snprintf(error, error_size, "invalid RYPE function target");
        free(resolved_root);
        return 0;
    }
    if (strchr(local_module, '/') != NULL || strchr(local_module, '\\') != NULL ||
        strstr(local_module, "..") != NULL) {
        snprintf(error, error_size, "invalid %s module path '%s'", label, module);
        free(resolved_root);
        return 0;
    }
    if (snprintf(relative, sizeof(relative), "%s", local_module) >= (int)sizeof(relative)) {
        snprintf(error, error_size, "%s module path is too long", label);
        free(resolved_root);
        return 0;
    }
    for (index = 0; relative[index] != '\0'; index++)
        if (relative[index] == '.') relative[index] =
#ifdef _WIN32
            '\\';
#else
            '/';
#endif
    if (snprintf(absolute, sizeof(absolute), "%s%c%s.%s", resolved_root,
#ifdef _WIN32
             '\\',
#else
             '/',
#endif
             relative, extension) >= (int)sizeof(absolute)) {
        snprintf(error, error_size, "%s module path is too long", label);
        free(resolved_root);
        return 0;
    }
    file = fopen(absolute, "rb");
    if (file == NULL && rype) {
        /* A packaged native module does not need its source at runtime. */
        size_t base = strlen(absolute) - strlen(extension) - 1;
        if (base + sizeof(ZSHARP_RYPE_MODULE_SUFFIX) > sizeof(absolute)) {
            snprintf(error, error_size, "RYPE module path is too long");
            free(resolved_root);
            return 0;
        }
        strcpy(absolute + base, ZSHARP_RYPE_MODULE_SUFFIX);
        file = fopen(absolute, "rb");
        if (file == NULL) {
            snprintf(error, error_size, "RYPE module '%s' was not found at '%s.ryp' or '%s%s'",
                     module, relative, relative, ZSHARP_RYPE_MODULE_SUFFIX);
            free(resolved_root);
            return 0;
        }
    }
    if (file == NULL && strcmp(language, "cpp") == 0) {
        const char *fallbacks[] = {"cc", "cxx"};
        for (size_t variant = 0; file == NULL && variant < 2; variant++) {
            size_t base = strlen(absolute) - strlen(extension);
            if (base + strlen(fallbacks[variant]) + 1 <= sizeof(absolute)) {
                strcpy(absolute + base, fallbacks[variant]);
                file = fopen(absolute, "rb");
                if (file == NULL) strcpy(absolute + base, extension);
            }
        }
    }
    if (file == NULL && modern_bridge && strcmp(language, "rb") != 0) {
        const char *companion = strcmp(language, "cs") == 0 ? "zcs.dll" :
                                strcmp(language, "java") == 0 ? "zjava.jar" :
#ifdef _WIN32
                                "zgo.exe";
#else
                                "zgo";
#endif
        if (snprintf(absolute, sizeof(absolute), "%s/%s.%s", resolved_root,
                     relative, companion) >= (int)sizeof(absolute)) {
            snprintf(error, error_size, "%s module path is too long", label);
            free(resolved_root);
            return 0;
        }
        file = fopen(absolute, "rb");
    }
    free(resolved_root);
    if (file == NULL) {
        snprintf(error, error_size,
                 "%s module '%s' was not found at '%s'", label, module,
                 absolute);
        return 0;
    }
    fclose(file);
    (void)program;
    return 1;
}

int zsharp_project_authorize_call(const ZSharpProgram *program,
                                 const ZSharpSettings *settings,
                                 const ZSharpRoom *room,
                                 const ZSharpInstruction *target,
                                 char *error, size_t error_size) {
    if (target->operand != NULL && target->operand[0] == '@') {
        char qualified[8192];
        if (!strcmp(target->operand, "@ryp") &&
            (ZSHARP_VERSION_MAJOR < 2 || project_version_before(settings, 2, 0, 0, 0))) {
            snprintf(error, error_size, "RYPE callbacks require ZSharp: [2.0.0.0]: or newer");
            return 0;
        }
        const char *module = target->call_file;
        size_t length = strlen(settings->project_id), i;
        const char *dot = strchr(module, '.');
        char id[256];
        int dependency_module = 0;
        if (dot && (size_t)(dot - module) < sizeof(id)) {
            memcpy(id, module, (size_t)(dot - module)); id[dot - module] = '\0';
            dependency_module = zsharp_settings_find_dependency(settings, id) != NULL;
        }
        if (dependency_module || (strncmp(module, settings->project_id, length) == 0 && module[length] == '.'))
            snprintf(qualified, sizeof(qualified), "%s:%s", target->operand + 1, module);
        else
            snprintf(qualified, sizeof(qualified), "%s:%s.%s", target->operand + 1, settings->project_id, module);
        for (i = 0; i < room->import_count; i++) {
            const char *candidate = room->imports[i].path;
            size_t n = strlen(candidate);
            if (strcmp(candidate, qualified) == 0 ||
                (n >= 2 && candidate[n - 2] == '.' && candidate[n - 1] == '*' &&
                 strncmp(candidate, qualified, n - 1) == 0)) return 1;
        }
        snprintf(error, error_size, "callback requires import %s() in room '%s'", qualified, room->name);
        return 0;
    }
    if (target->operand != NULL && target->operand[0] != 0)
        return require_project_import(room, settings, target->operand, target->call_file, error, error_size);
    return require_file_import(program, settings, room, target->call_file, error, error_size);
}

int zsharp_project_validate_placement_scripts(const ZSharpPlacementScript *attachment,
                           ZSharpProgram *const *programs, char *error, size_t error_size) {
    size_t source_index, attr_index;
    size_t *owners = calloc(attachment->attr_count ? attachment->attr_count : 1, sizeof(*owners));
    int ok = 0;
    if (owners == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    for (source_index = 0; source_index < attachment->source_count; source_index++) {
        const ZSharpProgram *program = programs[source_index];
        const char *path = attachment->sources[source_index].relative_script;
        size_t room_index;
        int has_start = 0;
        if (program->script_type != ZSCRIPT_NORMAL) {
            snprintf(error, error_size, "placement script '%s' must use zsharp = type.script", path);
            goto done;
        }
        for (room_index = 0; room_index < program->room_count; room_index++) {
            const ZSharpRoom *room = &program->rooms[room_index];
            size_t field, function_index;
            if (room->attribute_field_count == 0) continue;
            for (function_index = 0; function_index < room->function_count; function_index++) {
                const ZSharpFunction *function = &room->functions[function_index];
                if (!strcmp(function->name, "Start") && !function->disable_auto_run &&
                    function->parameter_count == 0) has_start = 1;
            }
            for (field = 0; field < room->attribute_field_count; field++) {
                const char *name = room->attribute_fields[field];
                for (attr_index = 0; attr_index < attachment->attr_count; attr_index++)
                    if (!strcmp(name, attachment->attrs[attr_index].name)) break;
                if (attr_index == attachment->attr_count) {
                    snprintf(error, error_size, "placement script '%s' is missing attribute '%s'", path, name);
                    goto done;
                }
                if (owners[attr_index] != 0) {
                    snprintf(error, error_size, "duplicate placement attribute '%s' declared in '%s' and '%s'",
                             name, attachment->sources[owners[attr_index] - 1].relative_script, path);
                    goto done;
                }
                owners[attr_index] = source_index + 1;
            }
        }
        if (!has_start) {
            snprintf(error, error_size, "placement script '%s' requires noticed Attr[...] and a Start[] brain in the same room", path);
            goto done;
        }
    }
    for (attr_index = 0; attr_index < attachment->attr_count; attr_index++) {
        if (owners[attr_index] == 0) {
            snprintf(error, error_size, "placement has an undeclared attribute '%s'", attachment->attrs[attr_index].name);
            goto done;
        }
    }
    ok = 1;
done:
    free(owners);
    return ok;
}

static int validate_placement_sources(const ZSharpPlacementScript *attachment,
                                      char *error, size_t error_size) {
    ZSharpProgram *storage = calloc(attachment->source_count, sizeof(*storage));
    ZSharpProgram **programs = calloc(attachment->source_count, sizeof(*programs));
    size_t index;
    int ok = 0;
    if (storage == NULL || programs == NULL) {
        snprintf(error, error_size, "out of memory");
        goto done;
    }
    for (index = 0; index < attachment->source_count; index++) {
        const ZSharpPlacementSource *source = &attachment->sources[index];
        ZSharpDiagnostic diagnostic = {0};
        programs[index] = &storage[index];
        if (!zsharp_project_parse_file(source->script, programs[index], &diagnostic, error, error_size)) {
            if (diagnostic.message[0])
                snprintf(error, error_size, "%s:%u:%u: %s", source->relative_script,
                         diagnostic.line, diagnostic.column, diagnostic.message);
            goto done;
        }
    }
    ok = zsharp_project_validate_placement_scripts(attachment, programs, error, error_size);
done:
    if (storage != NULL)
        for (index = 0; index < attachment->source_count; index++) zsharp_program_free(&storage[index]);
    free(programs);
    free(storage);
    return ok;
}

int zsharp_project_validation_game(ZSharpValidationContext *context,
                                  const char *project_root,
                                  char *error, size_t error_size) {
    size_t index;
    if (context->game != NULL) {
        if (strcmp(context->game->project_root, project_root) != 0) {
            snprintf(error, error_size, "validation context cannot be reused for another project");
            return 0;
        }
        return 1;
    }
    context->game = (ZSharpGameModel *)calloc(1, sizeof(*context->game));
    if (context->game == NULL) {
        snprintf(error, error_size, "out of memory"); return 0;
    }
    context->game_model_loads++;
    if (!zsharp_game_model_load(project_root, context->game, error, error_size)) {
        free(context->game); context->game = NULL; return 0;
    }
    for (index = 0; index < context->game->object_count; index++) {
        const ZSharpPlacementScript *attachment = context->game->objects[index].script;
        if (attachment != NULL && !validate_placement_sources(attachment, error, error_size)) goto invalid;
    }
    context->game->validation_mode = 1;
    return 1;
invalid:
    zsharp_game_model_free(context->game);
    free(context->game);
    context->game = NULL;
    return 0;
}

void zsharp_project_validation_free(ZSharpValidationContext *context) {
    if (context->game != NULL) {
        zsharp_game_model_free(context->game);
        free(context->game);
    }
    memset(context, 0, sizeof(*context));
}

static int validate_instruction(const ZSharpProgram *program,
                                const ZSharpSettings *settings,
                                const ZSharpRoom *room,
                                const ZSharpFunction *function,
                                size_t instruction_index,
                                const ZSharpInstruction *instruction,
                                const char *project_root,
                                ZSharpValidationContext *context, char *error,
                                size_t error_size) {
    char *storage = NULL;
    char *parts[ZSHARP_JSON_PATH_MAX_PARTS] = {0};
    size_t count = 0;
    int ok = 1;
    if (instruction->op == ZOP_SCENE_WATCH || instruction->op == ZOP_SCENE_WAIT) {
        if (settings->game_start_scene == NULL && program->script_type != ZSCRIPT_GAME &&
            program->script_type != ZSCRIPT_LEGACY_GAME) {
            snprintf(error, error_size, "OnSceneChange is available only in games");
            return 0;
        }
        if (project_version_before(settings, 1, 5, 0, 0)) {
            snprintf(error, error_size, "OnSceneChange requires ZSharp: [1.5.0.0]: or newer");
            return 0;
        }
        return 1;
    }
    if (room != NULL && room->attribute_field_count != 0 && instruction->operand != NULL &&
        !strncmp(instruction->operand, "Self.", 5) &&
        (instruction->op == ZOP_LOAD_PATH || instruction->op == ZOP_STORE_PATH ||
         instruction->op == ZOP_UI_SET || instruction->op == ZOP_UI_SET_VALUE)) {
        if (!zsharp_game_model_owns_object_property(instruction->operand + 5,
                                                   instruction->op != ZOP_LOAD_PATH)) {
            snprintf(error, error_size, "unknown or read-only placement property '%s'", instruction->operand);
            return 0;
        }
        return 1;
    }
    /* Browser element paths are resolved against the page by bZVM. */
    if (room && instruction->operand && !strncmp(instruction->operand, "Browser.", 8) &&
        (instruction->op == ZOP_LOAD_PATH || instruction->op == ZOP_UI_SET_VALUE)) {
        for (size_t i = 0; i < room->import_count; ++i)
            if (!strcmp(room->imports[i].path, "ZSharp.Browser")) return 1;
    }
    /* A generic local/parameter carries a runtime value or retained foreign
     * instance rather than the name of a room in this source file. Resolve its
     * members in the owning runtime; do not mistake it for a file import. */
    if (instruction->operand &&
        (instruction->op == ZOP_LOAD_PATH || instruction->op == ZOP_STORE_PATH ||
         instruction->op == ZOP_SET_MEMBER_PATH || instruction->op == ZOP_CALL_METHOD_PATH)) {
        const char *dot = strchr(instruction->operand, '.');
        char receiver[256];
        if (dot && (size_t)(dot - instruction->operand) < sizeof(receiver)) {
            memcpy(receiver, instruction->operand, (size_t)(dot - instruction->operand));
            receiver[dot - instruction->operand] = '\0';
            if (function_has_dynamic_object(function, instruction_index, receiver)) return 1;
        } else if (!dot && instruction->op == ZOP_CALL_METHOD_PATH &&
                   function_has_dynamic_object(function, instruction_index, instruction->operand)) {
            return 1;
        }
    }
    if (instruction->op == ZOP_DLC_INSTALLED || instruction->op == ZOP_DLC_READ_TEXT) {
        for (size_t i = 0; i < room->import_count; ++i)
            if (!strcmp(room->imports[i].path, "ZSharp.DLC")) return 1;
        snprintf(error, error_size, "DLC operations require import ZSharp.DLC()");
        return 0;
    }
    if (instruction->op == ZOP_MULTIPLAYER) {
        size_t index;
        if (project_version_before(settings, 1, 5, 0, 0)) {
            snprintf(error, error_size,
                     "Multiplayer requires ZSharp: [1.5.0.0]: or newer");
            return 0;
        }
        for (index = 0; index < room->import_count; index++)
            if (strcmp(room->imports[index].path, "ZSharp.Multiplayer") == 0) return 1;
        snprintf(error, error_size, "Multiplayer requires import ZSharp.Multiplayer()");
        return 0;
    }
    if (instruction->op == ZOP_JSON_PARSE || instruction->op == ZOP_JSON_STRINGIFY ||
        (instruction->op == ZOP_JSON_LOAD && !*instruction->operand)) {
        size_t index;
        const char *schema = instruction->op == ZOP_JSON_PARSE
            ? instruction->operand : "";
        if (*schema == '?') schema++;
        for (index = 0; index < room->import_count; index++) {
            if (strcmp(room->imports[index].path, "ZSharp.JSON") == 0) break;
        }
        if (index == room->import_count) {
            snprintf(error, error_size, "JSON operation requires import ZSharp.JSON()");
            return 0;
        }
        if (*schema && model_find_json_schema(room, schema) == NULL) {
            snprintf(error, error_size, "room '%s' has no JSON schema named '%s'",
                     room->name, schema);
            return 0;
        }
        return 1;
    }
    if (instruction->op == ZOP_SYSTEM) {
        const ZSharpSystemOperation *operation =
            zsharp_system_operation(instruction->operand);
        size_t i;
        char expected[64];
        if (operation == NULL ||
            instruction->argument_count < operation->minimum_arguments ||
            instruction->argument_count > operation->maximum_arguments) {
            snprintf(error, error_size, "unknown desktop API operation or invalid arguments");
            return 0;
        }
        if ((!strcmp(operation->family, "Window") || !strcmp(operation->family, "Timer") ||
             !strcmp(operation->family, "Hardware") ||
             (!strcmp(operation->family, "Desktop") && !operation->maximum_arguments)) &&
            project_version_before(settings, 2, 0, 0, 0)) {
            snprintf(error, error_size, "%s requires ZSharp: [2.0.0.0]: or newer", operation->name);
            return 0;
        }
        snprintf(expected, sizeof(expected), "ZSharp.%s", operation->family);
        for (i = 0; i < room->import_count; i++)
            if (strcmp(room->imports[i].path, expected) == 0) return 1;
        snprintf(error, error_size, "%s requires import %s()",
                 operation->name, expected);
        return 0;
    }
    if (instruction->op == ZOP_APPLICATION_QUIT_MODE) {
        size_t import_index;
        for (import_index = 0; import_index < room->import_count; import_index++)
            if (strcmp(room->imports[import_index].path,
                       "ZSharp.Application") == 0) return 1;
        snprintf(error, error_size,
                 "Application.Quit(mode) requires import ZSharp.Application()");
        return 0;
    }
    if (instruction->operand && !strncmp(instruction->operand,"Gamepad.",8) &&
        (instruction->op==ZOP_LOAD_PATH || instruction->op==ZOP_STORE_PATH ||
         instruction->op==ZOP_UI_SET || instruction->op==ZOP_UI_SET_VALUE)) {
        size_t i;int imported=0,writing=instruction->op!=ZOP_LOAD_PATH;
        for(i=0;i<room->import_count;i++)
            if(!strcmp(room->imports[i].path,"ZSharp.Gamepad"))imported=1;
        if(!imported){snprintf(error,error_size,"Gamepad requires import ZSharp.Gamepad()");return 0;}
        if(project_version_before(settings,1,3,0,0)){
            snprintf(error,error_size,"Gamepad requires ZSharp: [1.3.0.0]: or newer");return 0;
        }
        if(!settings->game_start_scene){snprintf(error,error_size,"Gamepad is available only in games");return 0;}
        if(!zsharp_gamepad_property(instruction->operand,writing)){
            snprintf(error,error_size,"unknown or read-only Gamepad property '%s'",instruction->operand);return 0;
        }
        return 1;
    }
    if (instruction->operand && !strncmp(instruction->operand,"XR.",3) &&
        (instruction->op==ZOP_LOAD_PATH || instruction->op==ZOP_STORE_PATH ||
         instruction->op==ZOP_UI_SET || instruction->op==ZOP_UI_SET_VALUE)) {
        size_t i;int imported=0,writing=instruction->op!=ZOP_LOAD_PATH;
        for(i=0;i<room->import_count;i++)if(!strcmp(room->imports[i].path,"ZSharp.XR"))imported=1;
        if(!imported){snprintf(error,error_size,"XR requires import ZSharp.XR()");return 0;}
        if(project_version_before(settings,1,3,0,0)){snprintf(error,error_size,"XR requires ZSharp: [1.3.0.0]: or newer");return 0;}
        if(!settings->game_start_scene){snprintf(error,error_size,"XR is available only in games");return 0;}
        if(!zsharp_xr_property(instruction->operand,writing)){snprintf(error,error_size,"unknown or read-only XR property '%s'",instruction->operand);return 0;}
        return 1;
    }
    if (instruction->op == ZOP_PUSH_FUNCTION) {
        ZSharpInstruction target = {0};
        char target_storage[8192];
        target.op = ZOP_CALL_QUALIFIED;
        target.argument_count = UINT32_MAX; /* Binding is not invocation. */
        if (!zsharp_call_target_decode(instruction->operand, &target,
                target_storage, sizeof(target_storage), error, error_size)) return 0;
        return validate_instruction(program, settings, room, function,
            instruction_index, &target, project_root, context, error, error_size);
    }
    if ((program->script_type == ZSCRIPT_GAME ||
         program->script_type == ZSCRIPT_LEGACY_GAME) &&
        instruction->op == ZOP_UI_SET && instruction->operand != NULL &&
        strncmp(instruction->operand, "ZSharp.Achievement.Award.", 25) == 0) {
        ZSharpAchievement achievement;
        size_t import_index;
        int imported = 0;
        for (import_index = 0; import_index < room->import_count; import_index++)
            if (strcmp(room->imports[import_index].path,
                       "ZSharp.Achievements") == 0) imported = 1;
        if (!imported) {
            snprintf(error, error_size,
                     "room '%s' awards an achievement without importing ZSharp.Achievements()",
                     room->qualified_name);
            return 0;
        }
        ok = zsharp_achievement_find(project_root, instruction->operand + 25,
                                     &achievement, error, error_size);
        if (ok) zsharp_achievement_free(&achievement);
        return ok;
    }
    if ((program->script_type == ZSCRIPT_GAME ||
         program->script_type == ZSCRIPT_LEGACY_GAME ||
         settings->game_start_scene != NULL) &&
        (instruction->op == ZOP_UI_SET ||
         instruction->op == ZOP_UI_SET_VALUE ||
         instruction->op == ZOP_LOAD_PATH ||
         instruction->op == ZOP_STORE_PATH)) {
        ZSharpGameModel *game;
        const char *path = instruction->operand;
        if (!zsharp_project_validation_game(context, project_root, error, error_size)) return 0;
        game = context->game;
        if(path && !zsharp_game_model_validate_instance_path(game,path,error,error_size)) {
            return 0;
        }
        if (path != NULL && zsharp_game_model_owns_property(game, path)) {
            if (instruction->op == ZOP_UI_SET &&
                zsharp_game_animation_has_command(game, path)) {
                const char *separator = strchr(path, '.');
                char animation_file[256];
                size_t length = separator == NULL ? 0 :
                    (size_t)(separator - path);
                if (length == 0 || length >= sizeof(animation_file)) {
                    snprintf(error, error_size,
                             "invalid animation clip command '%s'", path);
                    return 0;
                }
                memcpy(animation_file, path, length);
                animation_file[length] = '\0';
                if (!require_file_import(program, settings, room,
                                         animation_file, error, error_size)) {
                    return 0;
                }
            }
            if (strcmp(path, "Game.scene") == 0 &&
                !require_game_scene_import(room, settings, error,
                                           error_size)) {
                return 0;
            }
            return 1;
        }
        if (instruction->op == ZOP_UI_SET ||
            instruction->op == ZOP_UI_SET_VALUE ||
            instruction->op == ZOP_STORE_PATH) {
            snprintf(error, error_size, "unknown game property '%s'",
                     path == NULL ? "" : path);
            return 0;
        }
    }
    if (instruction->op == ZOP_CALL_QUALIFIED ||
        instruction->op == ZOP_CALL_QUALIFIED_VALUE) {
        if (instruction->operand != NULL && strcmp(instruction->operand, "@callback") == 0)
            return 1; /* The LOAD_NAME and runtime resolver validate this target. */
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@py") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "py", "Python", "py",
                                         0, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@js") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "js", "JavaScript",
                                         "js", 1, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@lua") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "lua", "Lua",
                                         "lua", 2, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@cpp") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "cpp", "C++",
                                         "cpp", 3, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@ryp") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "ryp", "RYPE", "ryp",
                                         0, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@rust") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "rust", "Rust",
                                         "rs", 4, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@c") == 0) {
            if (project_version_before(settings, 1, 2, 0, 0)) {
                snprintf(error, error_size,
                         "C imports require ZSharp: [1.2.0.0]: or newer");
                return 0;
            }
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "c", "C",
                                         "c", 0, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@kt") == 0) {
            if (project_version_before(settings, 1, 2, 0, 0)) {
                snprintf(error, error_size,
                         "Kotlin imports require ZSharp: [1.2.0.0]: or newer");
                return 0;
            }
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "kt", "Kotlin",
                                         "kt", 0, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@cs") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "cs", "C#", "cs",
                                         0, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@java") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "java", "Java", "java",
                                         0, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@go") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "go", "Go", "go",
                                         0, error, error_size);
        }
        if (instruction->operand != NULL &&
            strcmp(instruction->operand, "@rb") == 0) {
            return validate_foreign_call(program, settings, room, instruction,
                                         project_root, "rb", "Ruby", "rb",
                                         0, error, error_size);
        }
        if (instruction->operand != NULL && instruction->operand[0] != '\0') {
            char lookup_error[512] = {0};
            char *dependency_root;
            ZSharpSettings scope = *settings;
            ZSharpProgram caller_program = *program;
            int valid;
            if (!require_project_import(room, settings, instruction->operand, instruction->call_file, error, error_size)) return 0;
            dependency_root = zsharp_project_dependency_root(project_root, instruction->operand, lookup_error, sizeof(lookup_error));
            if (!dependency_root) return 1; /* Legacy native provider: validated at runtime. */
            scope.project_id = instruction->operand;
            caller_program.source_name = ""; /* Same filename in another project is still external. */
            valid = validate_file_function(&caller_program, &scope, room, dependency_root,
                instruction->call_file, instruction->call_room, instruction->call_function,
                instruction->argument_count, instruction->op == ZOP_CALL_QUALIFIED_VALUE,
                instruction->call_outcome, error, error_size);
            free(dependency_root);
            return valid;
        }
        return validate_file_function(
            program, settings, room, project_root, instruction->call_file,
            instruction->call_room, instruction->call_function,
            instruction->argument_count,
            instruction->op == ZOP_CALL_QUALIFIED_VALUE,
            instruction->call_outcome, error, error_size);
    }
    if (instruction->op != ZOP_LOAD_PATH &&
        instruction->op != ZOP_STORE_PATH &&
        instruction->op != ZOP_SET_MEMBER_PATH &&
        instruction->op != ZOP_CALL_METHOD_PATH) {
        return 1;
    }
    if (!split_model_path(instruction->operand, &storage, parts,
                          ZSHARP_JSON_PATH_MAX_PARTS, &count)) {
        snprintf(error, error_size, "invalid qualified path '%s'",
                 instruction->operand);
        return 0;
    }
    if (instruction->op != ZOP_CALL_METHOD_PATH) {
        int json = validate_json_value_path(
            program, settings, room, project_root, parts, count,
            instruction->op == ZOP_SET_MEMBER_PATH ? instruction->call_function : NULL,
            instruction->op != ZOP_LOAD_PATH,
            function_has_prior_local(function, instruction_index, parts[0]),
            error, error_size);
        if (json != 0) {
            free(storage);
            return json > 0;
        }
    }
    if (count > 5) {
        snprintf(error, error_size, "invalid qualified path '%s'",
                 instruction->operand);
        free(storage);
        return 0;
    }
    if (instruction->op == ZOP_LOAD_PATH &&
        ((count == 2 && model_find_variable(room, parts[0]) == NULL) ||
         (count == 3 && model_find_room(program, parts[0]) == NULL)) &&
        is_window_input_read_name(parts[count - 1])) {
        ok = validate_window_input_read(program, settings, room, project_root,
                                        parts, count, error, error_size);
        free(storage);
        return ok;
    }
    if (instruction->op == ZOP_SET_MEMBER_PATH ||
        instruction->op == ZOP_CALL_METHOD_PATH) {
        int is_method = instruction->op == ZOP_CALL_METHOD_PATH;
        if (count == 2) {
            ok = validate_object_member(
                program, room, parts[0], parts[1], 0,
                instruction->call_function, is_method, error, error_size);
        } else if (count == 3) {
            ok = validate_file_object_member(
                program, settings, room, project_root, parts[0], parts[1], parts[2],
                instruction->call_function, is_method, error, error_size);
        } else if (count == 4) {
            ok = require_project_import(room, settings, parts[0], parts[1], error,
                                        error_size);
        }
        free(storage);
        return ok;
    }
    if (count == 2) {
        const ZSharpVariable *base = model_find_variable(room, parts[0]);
        if (function_has_prior_local(function, instruction_index,
                                     parts[0])) {
            ok = 1;
        } else if (base != NULL && base->type == ZVALUE_OBJECT) {
            const ZSharpRoom *class_room =
                model_find_room(program, base->object_type);
            const ZSharpVariable *field = class_room == NULL ? NULL :
                model_find_variable(class_room, parts[1]);
            if (field == NULL) {
                snprintf(error, error_size,
                         "object '%s' has no field named '%s'", parts[0],
                         parts[1]);
                ok = 0;
            }
        } else {
            ok = validate_variable_access(program, room, parts[0], parts[1], 0,
                                          NULL, error, error_size);
        }
    } else if (count == 3) {
        if (model_find_room(program, parts[0]) != NULL) {
            ok = validate_object_member(program, room, parts[0], parts[1], 0,
                                        parts[2], 0, error, error_size);
        } else {
            ok = validate_file_variable(program, settings, room, project_root, parts[0],
                                        parts[1], parts[2], error, error_size);
        }
    } else if (count == 4) {
        if (import_matches_project_file(room, parts[0], parts[1])) {
            ok = 1;
        } else {
            ok = validate_file_object_member(
                program, settings, room, project_root, parts[0], parts[1], parts[2],
                parts[3], 0, error, error_size);
        }
    } else if (count == 5) {
        ok = require_project_import(room, settings, parts[0], parts[1], error,
                                    error_size);
    }
    free(storage);
    return ok;
}

static int function_knows_name(const ZSharpRoom *room,
                               const ZSharpFunction *function,
                               size_t instruction_index, const char *name) {
    size_t index;
    if (model_find_variable(room, name) != NULL) return 1;
    for (index = 0; index < function->parameter_count; index++) {
        if (strcmp(function->parameters[index].name, name) == 0) return 1;
    }
    for (index = 0; index < instruction_index; index++) {
        const ZSharpInstruction *instruction =
            &function->instructions[index];
        if (instruction->op == ZOP_TRY && instruction->index_operand &&
            instruction->index_operand < instruction_index &&
            instruction_index < (instruction->argument_count ? instruction->argument_count :
                                 (size_t)instruction->number_operand) &&
            function->instructions[instruction->index_operand].op == ZOP_TRY_CATCH &&
            !strcmp(function->instructions[instruction->index_operand].operand, name)) return 1;
        if ((instruction->op == ZOP_STORE_LOCAL ||
             instruction->op == ZOP_STORE_LOCAL_TEXT ||
             instruction->op == ZOP_STORE_LOCAL_FUNCTION ||
             instruction->op == ZOP_STORE_LOCAL_VALUE || instruction->op == ZOP_STORE_LOCAL_TEXT_ARRAY ||
             instruction->op == ZOP_STORE_LOCAL_STATUS) &&
            strcmp(instruction->operand, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static int function_has_prior_local(const ZSharpFunction *function,
                                    size_t instruction_index,
                                    const char *name) {
    size_t index;
    for (index = 0; index < instruction_index; index++) {
        const ZSharpInstruction *instruction = &function->instructions[index];
        if ((instruction->op == ZOP_STORE_LOCAL ||
             instruction->op == ZOP_STORE_LOCAL_TEXT ||
             instruction->op == ZOP_STORE_LOCAL_FUNCTION ||
             instruction->op == ZOP_STORE_LOCAL_VALUE || instruction->op == ZOP_STORE_LOCAL_TEXT_ARRAY ||
             instruction->op == ZOP_STORE_LOCAL_STATUS) &&
            strcmp(instruction->operand, name) == 0) return 1;
    }
    return 0;
}

static int function_has_dynamic_object(const ZSharpFunction *function,
                                       size_t instruction_index,
                                       const char *name) {
    size_t index;
    for (index = 0; index < function->parameter_count; ++index) {
        const ZSharpParameter *parameter = &function->parameters[index];
        if (parameter->type == ZVALUE_OBJECT && parameter->object_type &&
            strcmp(parameter->object_type, "object") == 0 &&
            strcmp(parameter->name, name) == 0) return 1;
    }
    for (index = 0; index < instruction_index; ++index) {
        const ZSharpInstruction *instruction = &function->instructions[index];
        if (instruction->op == ZOP_STORE_LOCAL_VALUE &&
            strcmp(instruction->operand, name) == 0) return 1;
    }
    return 0;
}

static int project_version_before(const ZSharpSettings *settings,
                                  uint32_t major, uint32_t minor,
                                  uint32_t patch, uint32_t revision) {
    const uint32_t required[4] = {major, minor, patch, revision};
    size_t index;
    for (index = 0; index < 4; index++) {
        if (settings->zsharp_version[index] < required[index]) return 1;
        if (settings->zsharp_version[index] > required[index]) return 0;
    }
    return 0;
}

static int validate_feature_version(const ZSharpSettings *settings,
                                    const ZSharpFunction *function,
                                    size_t instruction_index, char *error,
                                    size_t error_size) {
    const ZSharpInstruction *instruction =
        &function->instructions[instruction_index];
    if ((instruction->op == ZOP_MOD_FEED || instruction->op == ZOP_MOD_FEED_GROUPED ||
         instruction->op == ZOP_MOD_RUN) &&
        project_version_before(settings, 2, 0, 0, 0)) {
        snprintf(error, error_size, "mod definitions and feeds require ZSharp: [2.0.0.0]: or newer");
        return 0;
    }
    if ((instruction->op == ZOP_DLC_INSTALLED || instruction->op == ZOP_DLC_READ_TEXT) &&
        project_version_before(settings, 2, 0, 0, 0)) {
        snprintf(error, error_size, "DLC operations require ZSharp: [2.0.0.0]: or newer");
        return 0;
    }
    if ((instruction->op == ZOP_WEB ||
         (instruction->op >= ZOP_TRY && instruction->op <= ZOP_THROW)) &&
        project_version_before(settings, 2, 0, 0, 0)) {
        snprintf(error, error_size,
                 "native web APIs and structured exceptions require ZSharp: [2.0.0.0]: or newer");
        return 0;
    }
    if (((instruction->op == ZOP_CALL_QUALIFIED_VALUE && instruction->call_room &&
          strcmp(instruction->call_room, "$new") == 0) ||
         (instruction->op == ZOP_STORE_LOCAL_VALUE && instruction->call_room &&
          strcmp(instruction->call_room, "$object") == 0) ||
         (instruction->op == ZOP_CALL_METHOD && instruction->operand &&
          strcmp(instruction->operand, "$foreign.release") == 0)) &&
        project_version_before(settings, 1, 4, 0, 0)) {
        snprintf(error, error_size,
                 "foreign objects and generic object locals require ZSharp: [1.4.0.0]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_SYSTEM &&
        project_version_before(settings, 1, 4, 0, 0)) {
        snprintf(error, error_size,
                 "Speech, Microphone, Speaker and Desktop require ZSharp: [1.4.0.0]: or newer");
        return 0;
    }
    if((instruction->op==ZOP_FILE_SEARCH_EXTENSION || instruction->op==ZOP_STORE_LOCAL_TEXT_ARRAY) && project_version_before(settings,1,2,1,0)) {
        snprintf(error,error_size,"File.searchExtension requires ZSharp: [1.2.1.0]: or newer");return 0;
    }
    if ((instruction->op == ZOP_PUSH_FUNCTION ||
         instruction->op == ZOP_STORE_LOCAL_FUNCTION ||
         ((instruction->op == ZOP_CALL_QUALIFIED || instruction->op == ZOP_CALL_QUALIFIED_VALUE) &&
          instruction->operand != NULL && strcmp(instruction->operand, "@callback") == 0)) &&
        project_version_before(settings, 1, 2, 1, 0)) {
        snprintf(error, error_size, "function references and callbacks require ZSharp: [1.2.1.0]: or newer");
        return 0;
    }
    int requires_1023 = instruction->op == ZOP_UI_SET_VALUE ||
                        instruction->op == ZOP_RANDOM ||
                        ((instruction->op == ZOP_STORE_GLOBAL ||
                          instruction->op == ZOP_STORE_FIELD) &&
                         function_has_prior_local(function, instruction_index,
                                                  instruction->operand)) ||
                        ((instruction->op == ZOP_UI_SET ||
                          instruction->op == ZOP_UI_SET_VALUE) &&
                         instruction->operand != NULL &&
                         strstr(instruction->operand, ".texture") != NULL);
    if (requires_1023 && project_version_before(settings, 1, 0, 2, 3)) {
        snprintf(error, error_size,
                 "this syntax requires ZSharp: [1.0.2.3]: or newer; the project declares %u.%u.%u.%u",
                 settings->zsharp_version[0], settings->zsharp_version[1],
                 settings->zsharp_version[2], settings->zsharp_version[3]);
        return 0;
    }
    if ((instruction->op == ZOP_JSON_LOAD ||
         instruction->op == ZOP_JSON_PARSE ||
         instruction->op == ZOP_STORE_LOCAL_VALUE) &&
        project_version_before(settings, 1, 0, 2, 4)) {
        snprintf(error, error_size,
                 "this syntax requires ZSharp: [1.0.2.4]: or newer; the project declares %u.%u.%u.%u",
                 settings->zsharp_version[0], settings->zsharp_version[1],
                 settings->zsharp_version[2], settings->zsharp_version[3]);
        return 0;
    }
    if ((instruction->op == ZOP_FILE_READ ||
         instruction->op == ZOP_FILE_EXISTS ||
         instruction->op == ZOP_FILE_WRITE ||
         instruction->op == ZOP_FILE_APPEND) &&
        project_version_before(settings, 1, 1, 2, 0)) {
        snprintf(error, error_size,
                 "File I/O requires ZSharp: [1.1.2.0]: or newer; the project declares %u.%u.%u.%u",
                 settings->zsharp_version[0], settings->zsharp_version[1],
                 settings->zsharp_version[2], settings->zsharp_version[3]);
        return 0;
    }
    if ((instruction->op == ZOP_TIME || instruction->op == ZOP_NETWORK) && project_version_before(settings, 1, 3, 0, 0)) {
        snprintf(error, error_size, "Time/networking requires ZSharp: [1.3.0.0]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_REGEX && project_version_before(settings, 1, 2, 1, 0)) {
        snprintf(error, error_size, "Regex requires ZSharp: [1.2.1.0]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_MATH && instruction->number_operand == 10 &&
        project_version_before(settings, 1, 2, 1, 0)) {
        snprintf(error, error_size, "Math.pow requires ZSharp: [1.2.1.0]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_MATH &&
        project_version_before(settings, 1, 1, 2, 2)) {
        snprintf(error, error_size,
                 "native Math functions require ZSharp: [1.1.2.2]: or newer; the project declares %u.%u.%u.%u",
                 settings->zsharp_version[0], settings->zsharp_version[1],
                 settings->zsharp_version[2], settings->zsharp_version[3]);
        return 0;
    }
    if (instruction->op == ZOP_PRINT_UPDATE &&
        project_version_before(settings, 1, 2, 0, 1)) {
        snprintf(error, error_size,
                 "Print(...).update requires ZSharp: [1.2.0.1]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_APPLICATION_QUIT_MODE &&
        project_version_before(settings, 1, 4, 0, 0)) {
        snprintf(error, error_size,
                 "Application.Quit(mode) requires ZSharp: [1.4.0.0]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_STORE_LOCAL_STATUS &&
        project_version_before(settings, 1, 4, 0, 0)) {
        snprintf(error, error_size,
                 "local status declarations require ZSharp: [1.4.0.0]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_APPLICATION_QUIT &&
        project_version_before(settings, 1, 2, 1, 0)) {
        snprintf(error, error_size,
                 "Application.Quit requires ZSharp: [1.2.1.0]: or newer");
        return 0;
    }
    if (instruction->op == ZOP_UI_SET &&
        instruction->operand != NULL &&
        (strstr(instruction->operand, ".playClip.") != NULL ||
         strstr(instruction->operand, ".pauseClip.") != NULL ||
         strstr(instruction->operand, ".stopClip.") != NULL) &&
        project_version_before(settings, 1, 2, 0, 0)) {
        snprintf(error, error_size,
                 "animation clips require ZSharp: [1.2.0.0]: or newer");
        return 0;
    }
    return 1;
}

static int program_has_method(const ZSharpProgram *program,
                              const char *name) {
    size_t room_index;
    for (room_index = 0; room_index < program->room_count; room_index++) {
        if (model_find_function(&program->rooms[room_index], name) != NULL) {
            return 1;
        }
    }
    return 0;
}

static int validate_simple_name(const ZSharpProgram *program,
                                const ZSharpRoom *room,
                                const ZSharpFunction *function,
                                size_t instruction_index, char *error,
                                size_t error_size) {
    const ZSharpInstruction *instruction =
        &function->instructions[instruction_index];
    if (instruction->op == ZOP_LOAD_NAME ||
        instruction->op == ZOP_STORE_NAME) {
        if (!function_knows_name(room, function, instruction_index,
                                 instruction->operand)) {
            snprintf(error, error_size,
                     "brain '%s.%s' has no value named '%s'",
                     room->qualified_name, function->name,
                     instruction->operand);
            return 0;
        }
        if (function->is_horde) {
            const ZSharpVariable *variable =
                model_find_variable(room, instruction->operand);
            if (variable != NULL && !variable->is_horde) {
                snprintf(error, error_size,
                         "horde function '%s.%s' cannot access instance "
                         "field '%s'",
                         room->qualified_name, function->name,
                         instruction->operand);
                return 0;
            }
        }
    } else if (instruction->op == ZOP_STORE_GLOBAL ||
               instruction->op == ZOP_STORE_FIELD) {
        if (!function_knows_name(room, function, instruction_index,
                                 instruction->operand)) {
            snprintf(error, error_size,
                     "brain '%s.%s' has no local or room field named '%s'",
                     room->qualified_name, function->name,
                     instruction->operand);
            return 0;
        }
    } else if (instruction->op == ZOP_CALL_METHOD &&
               strcmp(instruction->operand, "$foreign.release") != 0 &&
               !(instruction->call_file && function_has_dynamic_object(
                   function, instruction_index, instruction->call_file)) &&
               !program_has_method(program, instruction->operand)) {
        snprintf(error, error_size,
                 "no room in file '%s' has a method named '%s'",
                 program->source_name, instruction->operand);
        return 0;
    }
    return 1;
}

static int window_has_import(const ZSharpWindow *window, const char *path) {
    size_t index;
    for (index = 0; index < window->import_count; index++) {
        const char *candidate = window->imports[index].path;
        size_t length = strlen(candidate);
        if (strcmp(candidate, path) == 0) return 1;
        if (length >= 2 && candidate[length - 2] == '.' &&
            candidate[length - 1] == '*' &&
            strncmp(candidate, path, length - 1) == 0 &&
            path[length - 1] != '\0') {
            return 1;
        }
    }
    return 0;
}

static int split_callback_path(const char *path, char **storage,
                               char **parts, size_t *count_output) {
    char *copy = zsharp_copy_text(path, strlen(path));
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
    if (count < 3) {
        free(copy);
        return 0;
    }
    *storage = copy;
    *count_output = count;
    return 1;
}

static int validate_window_callback(const ZSharpProgram *program,
                                    const ZSharpSettings *settings,
                                    const ZSharpRoom *caller,
                                    const char *project_root,
                                    const char *path, char *error,
                                    size_t error_size) {
    char *storage = NULL;
    char *parts[4] = {0};
    size_t count = 0;
    int ok;
    if (path == NULL || path[0] == '\0') return 1;
    if (!split_callback_path(path, &storage, parts, &count)) {
        snprintf(error, error_size, "invalid window callback '%s'", path);
        return 0;
    }
    if (count == 3) {
        ok = validate_file_function(program, settings, caller, project_root,
                                    parts[0], parts[1], parts[2], 0, 0, NULL,
                                    error, error_size);
    } else if (strcmp(parts[0], settings->project_id) == 0) {
        ok = validate_file_function(program, settings, caller, project_root,
                                    parts[1], parts[2], parts[3], 0, 0, NULL,
                                    error, error_size);
    } else {
        ok = require_project_import(caller, settings, parts[0], parts[1],
                                    error, error_size);
    }
    free(storage);
    return ok;
}

static int validate_window_program(const ZSharpProgram *program,
                                   const ZSharpSettings *settings,
                                   const char *project_root, char *error,
                                   size_t error_size) {
    const ZSharpWindow *window = &program->window;
    ZSharpRoom caller;
    size_t element_index;
    if (!program->has_window || window->name == NULL) {
        snprintf(error, error_size,
                 "window script does not contain a Window");
        return 0;
    }
    if (zsharp_settings_find_dependency(settings, "zsharpwindow") == NULL) {
        snprintf(error, error_size,
                 "window scripts require zsharpwindow in Dependencies");
        return 0;
    }
    if (!settings->has_window) {
        snprintf(error, error_size,
                 "window scripts require the Window settings section");
        return 0;
    }
    memset(&caller, 0, sizeof(caller));
    caller.qualified_name = window->name;
    caller.imports = window->imports;
    caller.import_count = window->import_count;
    for (element_index = 0; element_index < window->element_count;
         element_index++) {
        const ZSharpUIElement *element = &window->elements[element_index];
        const char *required_import =
            element->type == ZUI_DESIGN ? "ZSharp.Window.Design" :
            element->type == ZUI_CONTAINER ? "ZSharp.Window.Container" :
            element->type == ZUI_TEXT ? "ZSharp.Window.Text" :
            element->type == ZUI_BUTTON ? "ZSharp.Window.Button" :
            element->type == ZUI_IMAGE ? "ZSharp.Window.Image" :
            element->type == ZUI_DROPDOWN ? "ZSharp.Window.Dropdown" :
            "ZSharp.Window.TextInput";
        size_t property_index;
        if (!window_has_import(window, required_import) &&
            !(element->type == ZUI_CONTAINER && window_has_import(window, "ZSharp.Window.TextInput"))) {
            snprintf(error, error_size,
                     "window element '%s' requires import %s()",
                     element->name, required_import);
            return 0;
        }
        if (element->type == ZUI_DROPDOWN &&
            project_version_before(settings, 1, 1, 1, 0)) {
            snprintf(error, error_size,
                     "dropdown elements require ZSharp: [1.1.1.0]: or newer");
            return 0;
        }
        for (property_index = 0;
             property_index < element->property_count; property_index++) {
            const ZSharpUIProperty *property =
                &element->properties[property_index];
            if ((!strcmp(property->name, "titleBar") || !strcmp(property->name, "draggable") ||
                 !strcmp(property->name, "edge") || !strcmp(property->name, "monitor") ||
                 !strcmp(property->name, "alwaysOnTop") || !strcmp(property->name, "noActivate") ||
                 !strcmp(property->name, "showInTaskbar") || !strcmp(property->name, "showInAltTab") ||
                 !strcmp(property->name, "reserveWorkArea") ||
                 !strcmp(property->name, "windowControl")) &&
                project_version_before(settings, 2, 0, 0, 0)) {
                snprintf(error, error_size, "window property '%s' requires ZSharp: [2.0.0.0]: or newer",
                         property->name);
                return 0;
            }
            if ((strcmp(property->name, "fontSize") == 0 ||
                 strcmp(property->name, "maxLength") == 0 ||
                 strcmp(property->name, "textAlign") == 0 ||
                 strcmp(property->name, "textTransform") == 0 ||
                 strcmp(property->name, "allowedCharacters") == 0) &&
                project_version_before(settings, 1, 0, 2, 5)) {
                snprintf(error, error_size,
                         "window property '%s' requires ZSharp: [1.0.2.5]: or newer",
                         property->name);
                return 0;
            }
            if (property->type == ZUI_PROPERTY_CALLBACK &&
                !validate_window_callback(program, settings, &caller,
                                          project_root,
                                          property->text_value, error,
                                          error_size)) {
                return 0;
            }
        }
    }
    return 1;
}

static int validate_bridge_import_versions(const ZSharpImport *imports,
                                           size_t count,
                                           const ZSharpSettings *settings,
                                           char *error, size_t error_size) {
    size_t index;
    if (ZSHARP_VERSION_MAJOR >= 2 && !project_version_before(settings, 2, 0, 0, 0)) return 1;
    for (index = 0; index < count; index++) {
        const char *path = imports[index].path;
        if (strncmp(path, "ryp:", 4) == 0 || !strcmp(path, "ZSharp.JavaScript")) {
            snprintf(error, error_size,
                     "import %s() requires ZSharp: [2.0.0.0]: or newer", path);
            return 0;
        }
        if (project_version_before(settings, 1, 4, 0, 0) &&
            (strncmp(path, "cs:", 3) == 0 || strncmp(path, "java:", 5) == 0 ||
             strncmp(path, "go:", 3) == 0 || strncmp(path, "rb:", 3) == 0)) {
            snprintf(error, error_size,
                     "import %s() requires ZSharp: [1.4.0.0]: or newer", path);
            return 0;
        }
    }
    return 1;
}

int zsharp_project_validate(const ZSharpProgram *program,
                            const ZSharpSettings *settings,
                            const char *project_root, char *error,
                            size_t error_size) {
    ZSharpValidationContext context = {0};
    int ok = zsharp_project_validate_with_context(program, settings, project_root,
                                                 &context, error, error_size);
    zsharp_project_validation_free(&context);
    return ok;
}

int zsharp_project_validate_with_context(const ZSharpProgram *program,
                            const ZSharpSettings *settings,
                            const char *project_root,
                            ZSharpValidationContext *context, char *error,
                            size_t error_size) {
    size_t room_index;
    /* Frontend classification is file-wide, even for imports in separate rooms. */
    int cli = 0, browser = 0, desktop_api = 0, rype = 0;
    for (room_index = 0; room_index < program->room_count; room_index++) {
        const ZSharpRoom *room = &program->rooms[room_index];
        for (size_t i = 0; i < room->import_count; i++) {
            const char *path = room->imports[i].path;
            if (!strcmp(path, "ZSharp.CLI")) cli = 1;
            else if (!strcmp(path, "ZSharp.Browser") || !strcmp(path, "ZSharp.JavaScript")) browser = 1;
            else if (!strncmp(path, "ryp:", 4)) rype = 1;
            else if (!strcmp(path, "ZSharp.Hardware") || !strcmp(path, "ZSharp.Timer") ||
                     !strcmp(path, "ZSharp.Desktop") || !strcmp(path, "ZSharp.Window")) desktop_api = 1;
        }
    }
    if (browser && rype) {
        snprintf(error, error_size, "RYPE imports are unavailable to browser scripts");
        return 0;
    }
    if (browser && desktop_api) {
        snprintf(error, error_size, "native desktop APIs are unavailable to browser scripts");
        return 0;
    }
    if (cli && (browser || program->script_type != ZSCRIPT_NORMAL)) {
        snprintf(error, error_size, "ZSharp.CLI requires a native console script and is unavailable to browser scripts");
        return 0;
    }
    if (cli && project_version_before(settings, 2, 0, 0, 0)) {
        snprintf(error, error_size, "ZSharp.CLI requires ZSharp: [2.0.0.0]: or newer");
        return 0;
    }
    if (program->script_type == ZSCRIPT_MOD_DEFINITION &&
        project_version_before(settings, 2, 0, 0, 0)) {
        snprintf(error, error_size, "mod definitions require ZSharp: [2.0.0.0]: or newer");
        return 0;
    }
    if (program->script_type == ZSCRIPT_WINDOW) {
        return validate_bridge_import_versions(program->window.imports,
                                                program->window.import_count,
                                                settings, error, error_size) &&
               validate_window_program(program, settings, project_root, error,
                                       error_size) &&
               zsharp_window_styles_validate(program, project_root, error,
                                              error_size);
    }
    if (program->script_type == ZSCRIPT_GAME ||
        program->script_type == ZSCRIPT_LEGACY_GAME) {
        const ZSharpDependency *game_dependency =
            zsharp_settings_find_dependency(settings, "zsharpgame");
        static const uint32_t required[ZSHARP_VERSION_PART_COUNT] =
            {1u, 0u, 0u, 1u};
        size_t version_index;
        int comparison = 0;
        if (game_dependency != NULL) {
            for (version_index = 0;
                 version_index < ZSHARP_VERSION_PART_COUNT; version_index++) {
                if (game_dependency->version[version_index] ==
                    required[version_index]) continue;
                comparison = game_dependency->version[version_index] >
                             required[version_index] ? 1 : -1;
                break;
            }
        }
        if (game_dependency == NULL || comparison < 0) {
            snprintf(error, error_size,
                     "game scripts require zsharpgame:1.0.0.1 or newer in "
                     "Dependencies");
            return 0;
        }
    }
    for (room_index = 0; room_index < program->room_count; room_index++) {
        const ZSharpRoom *room = &program->rooms[room_index];
        size_t variable_index;
        size_t function_index;
        if (room->is_mod && project_version_before(settings, 2, 0, 0, 0)) {
            snprintf(error, error_size, "room[Mod] requires ZSharp: [2.0.0.0]: or newer");
            return 0;
        }
        if (room->attribute_field_count != 0) {
            if (settings->game_start_scene == NULL || project_version_before(settings, 1, 5, 0, 0)) {
                snprintf(error, error_size, "noticed Attr[...] requires a game project with ZSharp: [1.5.0.0]: or newer");
                return 0;
            }
            if (!zsharp_settings_has_placement_scripts(settings)) {
                snprintf(error, error_size, "noticed Attr[...] requires zsharpgame:" ZSHARP_GAME_DEPENDENCY_VERSION " or newer");
                return 0;
            }
            if (!zsharp_project_validation_game(context, project_root, error, error_size)) return 0;
        }
        if (!validate_bridge_import_versions(room->imports, room->import_count,
                                             settings, error, error_size)) return 0;
        if (room->json_schema_count > 0 &&
            project_version_before(settings, 1, 0, 2, 4)) {
            snprintf(error, error_size,
                     "custom JSON requires ZSharp: [1.0.2.4]: or newer; the project declares %u.%u.%u.%u",
                     settings->zsharp_version[0], settings->zsharp_version[1],
                     settings->zsharp_version[2], settings->zsharp_version[3]);
            return 0;
        }
        for (variable_index = 0; variable_index < room->variable_count;
             variable_index++) {
            const ZSharpVariable *variable = &room->variables[variable_index];
            const ZSharpRoom *object_room;
            if (variable->type == ZVALUE_FUNCTION) {
                ZSharpInstruction reference = {0};
                if (project_version_before(settings, 1, 2, 1, 0)) {
                    snprintf(error, error_size, "function references require ZSharp: [1.2.1.0]: or newer");
                    return 0;
                }
                reference.op = ZOP_PUSH_FUNCTION;
                reference.operand = variable->text_value;
                if (!validate_instruction(program, settings, room, NULL, 0, &reference,
                        project_root, context, error, error_size)) return 0;
                continue;
            }
            if (variable->type != ZVALUE_OBJECT &&
                variable->type != ZVALUE_OBJECT_ARRAY) continue;
            if (variable->type == ZVALUE_OBJECT &&
                variable->object_type != NULL &&
                strncmp(variable->object_type, "$json:", 6) == 0) {
                if (model_find_json_schema(room,
                                           variable->object_type + 6) == NULL) {
                    snprintf(error, error_size,
                             "JSON variable '%s' uses unknown schema '%s'",
                             variable->name, variable->object_type + 6);
                    return 0;
                }
                continue;
            }
            object_room = model_find_room(
                program, variable->type == ZVALUE_OBJECT
                             ? variable->object_type
                             : variable->array_object_type);
            if (object_room != NULL && object_room->is_horde) {
                snprintf(error, error_size,
                         "horde room '%s' cannot be created with new",
                         object_room->name);
                return 0;
            }
        }
        for (function_index = 0; function_index < room->function_count;
             function_index++) {
            const ZSharpFunction *function = &room->functions[function_index];
            size_t instruction_index;
            for (instruction_index = 0; instruction_index < function->parameter_count; instruction_index++) {
                if (function->parameters[instruction_index].type == ZVALUE_FUNCTION &&
                    project_version_before(settings, 1, 2, 1, 0)) {
                    snprintf(error, error_size, "function parameters require ZSharp: [1.2.1.0]: or newer");
                    return 0;
                }
            }
            for (instruction_index = 0;
                 instruction_index < function->instruction_count;
                 instruction_index++) {
                if (!validate_feature_version(
                        settings, function, instruction_index, error,
                        error_size) ||
                    !validate_simple_name(
                        program, room, function, instruction_index, error,
                        error_size) ||
                    !validate_instruction(
                        program, settings, room, function, instruction_index,
                        &function->instructions[instruction_index],
                        project_root, context, error, error_size)) {
                    return 0;
                }
            }
        }
    }
    return 1;
}

int zsharp_project_validate_settings(const ZSharpSettings *settings,
                                     const char *project_root, char *error,
                                     size_t error_size) {
    const char *names[] = {"Window Startup", "Window Uninstall", "Console Startup"};
    const char *paths[] = {settings->window_startup, settings->window_uninstall,
                           settings->console_startup};
    size_t index;
    const ZSharpDependency *game_dependency =
        zsharp_settings_find_dependency(settings, "zsharpgame");
    const ZSharpDependency *window_dependency =
        zsharp_settings_find_dependency(settings, "zsharpwindow");
    if (settings->icon != NULL) {
        char *icon_path = join_path(project_root, settings->icon);
        int valid = icon_path != NULL && path_is_file(icon_path);
        free(icon_path);
        if (!valid) {
            snprintf(error, error_size,
                     "project Icon '%s' could not be loaded",
                     settings->icon);
            return 0;
        }
    }
    if (settings->game_start_scene != NULL) {
        char *scene_path = join_path(project_root, settings->game_start_scene);
        size_t length = strlen(settings->game_start_scene);
        int valid = game_dependency != NULL && scene_path != NULL &&
                    path_is_file(scene_path) &&
                    length > strlen(ZSHARP_SCENE_EXTENSION) &&
                    strcmp(settings->game_start_scene + length -
                               strlen(ZSHARP_SCENE_EXTENSION),
                           ZSHARP_SCENE_EXTENSION) == 0;
        free(scene_path);
        if (!valid) {
            snprintf(error, error_size,
                     "Window StartScene '%s' requires zsharpgame and an existing .zscene file",
                     settings->game_start_scene);
            return 0;
        }
    }
    for (index = 0; index < settings->splash_count; index++) {
        char *splash_path = join_path(project_root, settings->splashes[index].path);
        int valid = game_dependency != NULL && splash_path != NULL &&
                    path_is_file(splash_path);
        free(splash_path);
        if (!valid) {
            snprintf(error, error_size,
                     "Splash image '%s' requires zsharpgame and an existing project file",
                     settings->splashes[index].path);
            return 0;
        }
    }
    for (index = 0; index < settings->native_target_count; index++) {
        char *native_path = join_path(
            project_root, settings->native_targets[index].start);
        int valid = native_path != NULL && path_is_file(native_path);
        free(native_path);
        if (!valid) {
            snprintf(error, error_size,
                     "Native start '%s' for %s is not an existing project file",
                     settings->native_targets[index].start,
                     settings->native_targets[index].platform);
            return 0;
        }
    }
    const size_t main_count = sizeof(paths) / sizeof(*paths);
    for (index = 0; index < main_count + settings->window_also_open_count; index++) {
        const char *path = index < main_count ? paths[index] : settings->window_also_open[index - main_count];
        const char *label = index < main_count ? names[index] : "Window AlsoOpen";
        if (path == NULL) continue;
        const int console = path == settings->console_startup;
        if (!console && window_dependency == NULL) {
            snprintf(error, error_size,
                     "%s requires zsharpwindow in Dependencies",
                     label);
            return 0;
        }
        char *full_path = join_path(project_root, path);
        ZSharpProgram program;
        ZSharpDiagnostic diagnostic;
        char parse_error[512] = {0};
        int ok;
        if (full_path == NULL) {
            set_error(error, error_size, "out of memory");
            return 0;
        }
        ok = zsharp_project_parse_file(full_path, &program, &diagnostic,
                                       parse_error, sizeof(parse_error));
        if (!ok) {
            if (diagnostic.message[0] != '\0') {
                snprintf(error, error_size,
                         "%s '%s' is invalid at %u:%u: %s",
                         label, path, diagnostic.line,
                         diagnostic.column, diagnostic.message);
            } else {
                snprintf(error, error_size,
                         "%s '%s' could not be loaded: %s",
                         label, path, parse_error);
            }
            free(full_path);
            return 0;
        }
        if (program.script_type != (console ? ZSCRIPT_NORMAL : ZSCRIPT_WINDOW) ||
            (console && program.has_window)) {
            snprintf(error, error_size,
                     "%s '%s' must use zsharp = type.script%s",
                     label, path, console ? "" : ":window");
            zsharp_program_free(&program);
            free(full_path);
            return 0;
        }
        ok = zsharp_project_validate(&program, settings, project_root, error,
                                     error_size);
        zsharp_program_free(&program);
        free(full_path);
        if (!ok) return 0;
    }
    return 1;
}
