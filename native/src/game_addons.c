#define _CRT_SECURE_NO_WARNINGS

#include "game_addons.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define ADDON_PATH 4096
#define ADDON_MAX_BYTES (UINT64_C(32) * 1024 * 1024 * 1024)

static int failure(char *error, size_t size, const char *message) {
    snprintf(error, size, "%s", message);
    return 0;
}

static const char *kind_name(ZSharpPackageKind kind) {
    return kind == ZSHARP_PACKAGE_MOD ? "mod" : kind == ZSHARP_PACKAGE_DLC ? "dlc" : NULL;
}

static const char *kind_extension(ZSharpPackageKind kind) {
    return kind == ZSHARP_PACKAGE_MOD ? ".zmod" : ".zdlc";
}

static int usable_id(const char *id) {
    static const char *const devices[] = {"con", "prn", "aux", "nul"};
    size_t length;
    if (!id || !(length = strlen(id)) || length > 128 ||
        id[strspn(id, "abcdefghijklmnopqrstuvwxyz_0123456789")]) return 0;
    for (size_t i = 0; i < sizeof(devices) / sizeof(*devices); ++i)
        if (!strcmp(id, devices[i])) return 0;
    return !(length == 4 && (!strncmp(id, "com", 3) || !strncmp(id, "lpt", 3)) &&
             id[3] >= '1' && id[3] <= '9');
}

static int addon_home(char path[ADDON_PATH], int legacy) {
    const char *root = getenv("ZSHARP_ADDON_HOME");
    const char *suffix = "";
    int length;
    if (!root || !*root) {
#ifdef _WIN32
        root = getenv("LOCALAPPDATA");
        suffix = legacy ? "/ZombieOS/ZSharp/addons" : "/ZombieOS/ZSharp/GameData";
#elif defined(__APPLE__)
        root = getenv("HOME");
        suffix = legacy ? "/Library/Application Support/ZSharp/addons"
                        : "/Library/Application Support/ZSharp/GameData";
#else
        root = getenv("XDG_DATA_HOME");
        suffix = legacy ? "/zsharp/addons" : "/zsharp/GameData";
        if (!root || !*root) {
            root = getenv("HOME");
            suffix = legacy ? "/.local/share/zsharp/addons" : "/.local/share/zsharp/GameData";
        }
#endif
    }
    if (!root || !*root) return 0;
    length = snprintf(path, ADDON_PATH, "%s%s", root, suffix);
#ifdef _WIN32
    for (char *cursor = path; *cursor; ++cursor) if (*cursor == '\\') *cursor = '/';
#endif
    return length > 0 && length < ADDON_PATH;
}

static int append_path(char path[ADDON_PATH], const char *part, const char *extension) {
    size_t length = strlen(path);
    int written = snprintf(path + length, ADDON_PATH - length, "%s%s%s",
        length && path[length - 1] == '/' ? "" : "/", part, extension);
    return written > 0 && (size_t)written < ADDON_PATH - length;
}

/* True for an actual directory or regular file, excluding reparse points. */
static int named_path(const char *path, int directory) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT) &&
           !!(attr & FILE_ATTRIBUTE_DIRECTORY) == directory;
#else
    struct stat status;
    return lstat(path, &status) == 0 && (directory ? S_ISDIR(status.st_mode) : S_ISREG(status.st_mode));
#endif
}

static int ensure_directory(const char *path) {
#ifdef _WIN32
    if (CreateDirectoryA(path, NULL)) return 1;
    return GetLastError() == ERROR_ALREADY_EXISTS && named_path(path, 1);
#else
    if (mkdir(path, 0700) == 0) return 1;
    return errno == EEXIST && named_path(path, 1);
#endif
}

static int ensure_home(char path[ADDON_PATH]) {
    char *first = path;
#ifdef _WIN32
    if (first[0] && first[1] == ':') first += 2;
    if (first[0] == '/' && first[1] == '/') {
        first = strchr(first + 2, '/');
        if (!first || !(first = strchr(first + 1, '/'))) return 0;
    }
#endif
    if (*first == '/') ++first;
    for (char *p = first; *p; ++p) {
        if (*p == '/' && p > first && p[-1] != '/') {
            int exists;
            *p = 0;
            exists = ensure_directory(path);
            *p = '/';
            if (!exists) return 0;
        }
    }
    return ensure_directory(path);
}

static int addon_directory(char path[ADDON_PATH], const char *game_id, ZSharpPackageKind kind,
                           int create, int legacy) {
    const char *name = kind == ZSHARP_PACKAGE_MOD && !legacy ? "mods" : kind_name(kind);
    const char *override = getenv("ZSHARP_ADDON_HOME");
    if (!usable_id(game_id) || !name ||
        (legacy && kind == ZSHARP_PACKAGE_DLC && override && *override) ||
        !addon_home(path, legacy)) return 0;
    if (!(create ? ensure_home(path) : named_path(path, 1)) ||
        !append_path(path, game_id, "") ||
        !(create ? ensure_directory(path) : named_path(path, 1)) ||
        !append_path(path, name, "")) return 0;
    return create ? ensure_directory(path) : named_path(path, 1);
}

static int addon_extension(const char *name, ZSharpPackageKind kind) {
    size_t length = strlen(name);
    const char *extension = kind_extension(kind);
    if (length <= 5 || name[0] == '.') return 0;
    name += length - 5;
    for (; *name; ++name, ++extension) {
        char c = *name >= 'A' && *name <= 'Z' ? (char)(*name + 'a' - 'A') : *name;
        if (c != *extension) return 0;
    }
    return 1;
}

static int installed_info(const char *path, const char *game_id, const char *addon_id,
                          ZSharpPackageKind kind, ZSharpPackageInfo *info) {
    char ignored[256] = {0};
    if (!named_path(path, 0) || !zsharp_package_read_info(path, info, ignored, sizeof(ignored))) return 0;
    if (info->kind == kind && info->target_game_id &&
        !strcmp(info->target_game_id, game_id) &&
        (!addon_id || !strcmp(info->project_id, addon_id))) return 1;
    zsharp_package_info_free(info);
    return 0;
}

typedef int (*AddonVisitor)(const char *path, void *context);

static int visit_archives(const char *directory, ZSharpPackageKind kind,
                          AddonVisitor visitor, void *context) {
    char path[ADDON_PATH];
    size_t length = strlen(directory);
    int ok = 1;
    memcpy(path, directory, length + 1);
#ifdef _WIN32
    WIN32_FIND_DATAA file;
    HANDLE search;
    if (!append_path(path, "*", "")) return 0;
    search = FindFirstFileA(path, &file);
    if (search == INVALID_HANDLE_VALUE) return 1;
    do {
        path[length] = 0;
        if (addon_extension(file.cFileName, kind) && append_path(path, file.cFileName, "") &&
            !visitor(path, context)) { ok = 0; break; }
    } while (FindNextFileA(search, &file));
    FindClose(search);
#else
    DIR *stream = opendir(directory);
    struct dirent *entry;
    if (!stream) return 1;
    while ((entry = readdir(stream)) != NULL) {
        path[length] = 0;
        if (addon_extension(entry->d_name, kind) && append_path(path, entry->d_name, "") &&
            !visitor(path, context)) { ok = 0; break; }
    }
    closedir(stream);
#endif
    return ok;
}

typedef struct {
    const char *game_id;
    const char *addon_id;
    ZSharpPackageKind kind;
    char *path;
    const char *checked_path;
} AddonSearch;

static int find_archive(const char *path, void *context) {
    AddonSearch *search = context;
    ZSharpPackageInfo info;
    if (strcmp(path, search->checked_path) && (!*search->path || strcmp(path, search->path) < 0) &&
        installed_info(path, search->game_id, search->addon_id, search->kind, &info)) {
        strcpy(search->path, path);
        zsharp_package_info_free(&info);
    }
    return 1;
}

static int find_addon(char path[ADDON_PATH], const char *game_id, const char *addon_id,
                      ZSharpPackageKind kind) {
    if (!usable_id(addon_id)) return 0;
    *path = 0;
    for (int legacy = 0; legacy <= 1; ++legacy) {
        char directory[ADDON_PATH], canonical[ADDON_PATH];
        ZSharpPackageInfo info;
        if (!addon_directory(directory, game_id, kind, 0, legacy)) continue;
        strcpy(canonical, directory);
        if (append_path(canonical, addon_id, kind_extension(kind)) &&
            installed_info(canonical, game_id, addon_id, kind, &info)) {
            strcpy(path, canonical);
            zsharp_package_info_free(&info);
            return 1;
        }
        AddonSearch search = {game_id, addon_id, kind, path, canonical};
        if (!visit_archives(directory, kind, find_archive, &search)) return 0;
        if (*path) return 1;
    }
    return 0;
}

int zsharp_addon_installed(const char *game_id, const char *addon_id) {
    char path[ADDON_PATH];
    return find_addon(path, game_id, addon_id, ZSHARP_PACKAGE_DLC);
}

int zsharp_addon_read_dlc_text(const char *game_id, const char *addon_id,
    const char *relative, char **text, char *error, size_t size) {
    char path[ADDON_PATH];
    *text = NULL;
    if (!find_addon(path, game_id, addon_id, ZSHARP_PACKAGE_DLC))
        return failure(error, size, "DLC is not installed for this project");
    return zsharp_package_read_addon_text(path, game_id, addon_id, relative, text, error, size);
}

int zsharp_addon_read_mod_module(const char *game_id, const char *addon_id,
    const char *module, char **source, char **archive, char *error, size_t size) {
    char path[ADDON_PATH];
    *source = NULL;
    *archive = NULL;
    if (!find_addon(path, game_id, addon_id, ZSHARP_PACKAGE_MOD))
        return failure(error, size, "mod is not installed for this project");
    if (!zsharp_package_read_mod_module(path, game_id, addon_id, module, source, error, size))
        return 0;
    *archive = malloc(strlen(path) + 1);
    if (!*archive) {
        free(*source);
        *source = NULL;
        return failure(error, size, "out of memory reading mod");
    }
    strcpy(*archive, path);
    return 1;
}

static FILE *open_staging(char temporary[ADDON_PATH], const char *directory,
                          const char *extension) {
    static atomic_uint sequence;
    unsigned long pid =
#ifdef _WIN32
        (unsigned long)GetCurrentProcessId();
#else
        (unsigned long)getpid();
#endif
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        int length = snprintf(temporary, ADDON_PATH, "%s/.install-%lu-%llu-%u%s",
            directory, pid, (unsigned long long)time(NULL), atomic_fetch_add(&sequence, 1), extension);
        int descriptor;
        FILE *file;
        if (length < 0 || length >= ADDON_PATH) return NULL;
#ifdef _WIN32
        descriptor = _open(temporary, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, 0600);
        if (descriptor < 0) { if (errno == EEXIST) continue; return NULL; }
        file = _fdopen(descriptor, "wb");
        if (file) return file;
        _close(descriptor);
#else
        descriptor = open(temporary, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (descriptor < 0) { if (errno == EEXIST) continue; return NULL; }
        file = fdopen(descriptor, "wb");
        if (file) return file;
        close(descriptor);
#endif
        remove(temporary);
        return NULL;
    }
    return NULL;
}

static int replace_archive(const char *staging, const char *destination) {
#ifdef _WIN32
    return MoveFileExA(staging, destination, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return rename(staging, destination) == 0;
#endif
}

static int copy_archive(const char *path, FILE *target) {
    unsigned char buffer[65536];
    uint64_t total = 0;
    size_t read;
    FILE *source = fopen(path, "rb");
    int ok;
    if (!source) return 0;
    while ((read = fread(buffer, 1, sizeof(buffer), source)) != 0) {
        if ((total += read) > ADDON_MAX_BYTES || fwrite(buffer, 1, read, target) != read) break;
    }
    ok = read == 0 && !ferror(source) && fflush(target) == 0;
    fclose(source);
    return ok;
}

static void print_addon(const ZSharpPackageInfo *info, int include_game) {
    printf("%s %s %lu.%lu.%lu.%lu", kind_name(info->kind), info->project_id,
        (unsigned long)info->version[0], (unsigned long)info->version[1],
        (unsigned long)info->version[2], (unsigned long)info->version[3]);
    if (include_game) printf(" for %s", info->target_game_id);
    putchar('\n');
}

static int install_addon(const char *archive, ZSharpPackageInfo *info, char *error, size_t size) {
    char path[ADDON_PATH], temp[ADDON_PATH];
    ZSharpPackageInfo verified = {0};
    FILE *stream;
    int ok;
    if (!addon_directory(path, info->target_game_id, info->kind, 1, 0))
        return failure(error, size, "could not create add-on install directory");
    stream = open_staging(temp, path, kind_extension(info->kind));
    if (!stream) return failure(error, size, "could not stage add-on archive");
    ok = copy_archive(archive, stream);
    if (fclose(stream) != 0) ok = 0;
    if (!ok) failure(error, size, "could not copy add-on archive");
    else if (zsharp_package_read_info(temp, &verified, error, size)) {
        ok = verified.kind == info->kind && verified.target_game_id &&
             !strcmp(verified.target_game_id, info->target_game_id) &&
             !strcmp(verified.project_id, info->project_id) &&
             !memcmp(verified.version, info->version, sizeof(info->version));
        if (!ok) failure(error, size, "add-on metadata changed during install");
        else if (!append_path(path, verified.project_id, kind_extension(verified.kind)) ||
                 !replace_archive(temp, path)) ok = failure(error, size, "could not install add-on archive");
    } else ok = 0;
    zsharp_package_info_free(&verified);
    if (!ok) remove(temp);
    return ok;
}

int zsharp_addon_install(const char *archive, ZSharpPackageInfo *info,
    char *error, size_t error_size) {
    if (!zsharp_package_read_info(archive, info, error, error_size)) return 0;
    if (!kind_name(info->kind) || !usable_id(info->project_id) || !usable_id(info->target_game_id))
        return failure(error, error_size, "expected a .zmod or .zdlc package with valid IDs");
    return install_addon(archive, info, error, error_size);
}

typedef struct {
    char id[129];
    uint32_t version[4];
    char *filename;
    int priority;
} ListedAddon;

typedef struct {
    const char *game_id;
    ZSharpPackageKind kind;
    ListedAddon *items;
    size_t count;
    size_t capacity;
    int legacy;
} AddonList;

static int list_file(const char *path, void *context) {
    AddonList *list = context;
    ZSharpPackageInfo info;
    ListedAddon *entry;
    const char *filename = strrchr(path, '/') + 1;
    int priority;
    size_t index = 0, id_length;
    if (!installed_info(path, list->game_id, NULL, list->kind, &info)) return 1;
    id_length = strlen(info.project_id);
    priority = list->legacy * 2 +
        (strncmp(filename, info.project_id, id_length) || strcmp(filename + id_length, kind_extension(list->kind)));
    while (index < list->count && strcmp(list->items[index].id, info.project_id)) ++index;
    if (index < list->count) {
        entry = &list->items[index];
        if (entry->priority < priority || (entry->priority == priority && strcmp(entry->filename, filename) <= 0)) {
            zsharp_package_info_free(&info);
            return 1;
        }
    } else if (list->count == list->capacity) {
        size_t capacity = list->capacity ? list->capacity * 2 : 16;
        ListedAddon *items = realloc(list->items, capacity * sizeof(*list->items));
        if (!items) { zsharp_package_info_free(&info); return 0; }
        list->items = items;
        list->capacity = capacity;
    }
    char *name = malloc(strlen(filename) + 1);
    if (!name) { zsharp_package_info_free(&info); return 0; }
    strcpy(name, filename);
    entry = &list->items[index];
    if (index < list->count) free(entry->filename);
    else ++list->count;
    strcpy(entry->id, info.project_id);
    memcpy(entry->version, info.version, sizeof(entry->version));
    entry->filename = name;
    entry->priority = priority;
    zsharp_package_info_free(&info);
    return 1;
}

static int list_addons(const char *game_id, ZSharpPackageKind kind) {
    AddonList list = {.game_id = game_id, .kind = kind};
    char directory[ADDON_PATH];
    int ok = 1;
    for (int legacy = 0; ok && legacy <= 1; ++legacy) {
        list.legacy = legacy;
        if (addon_directory(directory, game_id, kind, 0, legacy))
            ok = visit_archives(directory, kind, list_file, &list);
    }
    for (size_t i = 0; i < list.count; ++i) {
        ListedAddon *entry = &list.items[i];
        if (ok) {
            printf("%s %s %lu.%lu.%lu.%lu\n", kind_name(kind), entry->id,
                (unsigned long)entry->version[0], (unsigned long)entry->version[1],
                (unsigned long)entry->version[2], (unsigned long)entry->version[3]);
        }
        free(entry->filename);
    }
    free(list.items);
    return ok;
}

int zsharp_addon_command(int argc, char **argv) {
    char error[512] = {0};
    if (argc == 2 && (!strcmp(argv[0], "install") || !strcmp(argv[0], "inspect"))) {
        ZSharpPackageInfo info = {0};
        int ok = !strcmp(argv[0], "install")
            ? zsharp_addon_install(argv[1], &info, error, sizeof(error))
            : zsharp_package_read_info(argv[1], &info, error, sizeof(error));
        if (ok && (!kind_name(info.kind) || !usable_id(info.project_id) || !usable_id(info.target_game_id)))
            ok = failure(error, sizeof(error), "expected a .zmod or .zdlc package with valid IDs");
        if (ok) print_addon(&info, 1);
        zsharp_package_info_free(&info);
        if (ok) return 0;
    } else if (argc == 2 && !strcmp(argv[0], "list") && usable_id(argv[1])) {
        if (list_addons(argv[1], ZSHARP_PACKAGE_DLC) && list_addons(argv[1], ZSHARP_PACKAGE_MOD)) return 0;
        failure(error, sizeof(error), "could not list add-ons");
    } else if (argc == 4 && !strcmp(argv[0], "remove")) {
        char path[ADDON_PATH];
        ZSharpPackageKind kind = !strcmp(argv[2], "mod") ? ZSHARP_PACKAGE_MOD :
                                 !strcmp(argv[2], "dlc") ? ZSHARP_PACKAGE_DLC : 0;
        int removed = 0, ok = 1;
        for (int legacy = 0; usable_id(argv[3]) && legacy <= 1; ++legacy) {
            if (!addon_directory(path, argv[1], kind, 0, legacy) ||
                !append_path(path, argv[3], kind_extension(kind)) || !named_path(path, 0)) continue;
            if (remove(path) != 0) ok = 0;
            else removed = 1;
        }
        if (ok && removed) return 0;
        failure(error, sizeof(error), "could not remove a PID-named add-on; delete manually named files from GameData");
    } else {
        fputs("usage: zsharp addon <install|inspect> <file.zmod|file.zdlc>\n"
              "       zsharp addon list <game-pid>\n"
              "       zsharp addon remove <game-pid> <mod|dlc> <addon-pid>\n", stderr);
        return 2;
    }
    fprintf(stderr, "add-on error: %s\n", *error ? error : "could not read add-on");
    return 1;
}
