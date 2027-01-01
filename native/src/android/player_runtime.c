#include "player_runtime.h"

#include "projects/package.h"
#include "projects/project.h"
#include "projects/settings.h"
#include "projects/zattributes.h"
#include "vm/vm.h"
#include "zsharp.h"
#ifdef ZSHARP_ANDROID_OPENXR
#include "quest_c_module.h"
#include <sys/stat.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The SDL activity owns one launch per player process. All callback threads
 * join before zsharp_vm_run returns, so they share this immutable root. */
static const char *player_root;
#ifndef ZSHARP_ANDROID_OPENXR
static ZSharpAttributes *source_attributes;
#endif

int zsharp_player_can_call_foreign(const char *operand) {
#ifdef ZSHARP_ANDROID_OPENXR
    return operand != NULL && (strcmp(operand, "@c") == 0 || strcmp(operand, "@cpp") == 0);
#else
    (void)operand;
    return 0;
#endif
}

#ifdef ZSHARP_ANDROID_OPENXR
char *zsharp_player_quest_native_module(const char *owner_root, const char *local_module,
                                       const char *language, char *error, size_t error_size) {
    char candidate[4096];
    char *root;
    char *module;
    struct stat status;
    size_t root_len;
    const char *label = language != NULL && strcmp(language, "cpp") == 0 ? "C++" : "C";
    if (player_root == NULL || owner_root == NULL ||
        !zsharp_quest_native_module_path(candidate, sizeof(candidate), owner_root, local_module, language)) {
        snprintf(error, error_size, "Invalid packaged %s module path.", label);
        return NULL;
    }
    module = realpath(candidate, NULL);
    if (module == NULL) {
        snprintf(error, error_size, "Missing Quest %s module '%s'. Include its Android ARM64 library in the package.",
                 label, local_module);
        return NULL;
    }
    root = realpath(player_root, NULL);
    root_len = root == NULL ? 0 : strlen(root);
    if (root_len == 0 || strncmp(module, root, root_len) != 0 ||
        module[root_len] != '/' || stat(module, &status) != 0 || !S_ISREG(status.st_mode)) {
        snprintf(error, error_size, "Quest %s module '%s' is outside the package or is not a file.",
                 label, local_module);
        free(module);
        module = NULL;
    }
    free(root);
    return module;
}
#endif

static char *root_file(const char *root, const char *prefix,
                       const char *relative, const char *suffix) {
    size_t size = strlen(root) + strlen(prefix) + strlen(relative) +
                  strlen(suffix) + 2;
    char *path = malloc(size);
    if (path != NULL)
        snprintf(path, size, "%s/%s%s%s", root, prefix, relative, suffix);
    return path;
}

static int player_read_bytecode(const char *path, ZSharpProgram *program,
                                char *error, size_t error_size) {
    if (!zsharp_bytecode_read(path, program, error, error_size)) return 0;
    if (zsharp_bytecode_check_player_features(program, zsharp_player_can_call_foreign("@c"),
                                              error, error_size)) return 1;
    zsharp_program_free(program);
    return 0;
}

#ifndef ZSHARP_ANDROID_OPENXR
/* The phone only interprets plain Z# in a freshly extracted project. Never
 * run desktop syntax providers, look for a compiler or write a cache here. */
static int source_excluded(void *data, const char *path, int directory) {
    const ZSharpAttributes *attributes = data;
    size_t length = strlen(player_root);
    if (strncmp(player_root, path, length) || path[length] != '/') return 1;
    return zsharp_attributes_excludes(attributes, path + length + 1, directory, ZSHARP_BUILD_ANDROID);
}

static int read_source_module(const char *path, const char *relative, ZSharpProgram *program,
                              char *error, size_t error_size) {
    const size_t suffix = sizeof(ZSHARP_SOURCE_EXTENSION) - 1;
    const char *base = strrchr(relative, '/');
    base = base ? base + 1 : relative;
    size_t length = strlen(base);
    if (length <= suffix || strcmp(base + length - suffix, ZSHARP_SOURCE_EXTENSION)) {
        snprintf(error, error_size, "Expected a .zsharp script.");
        return 0;
    }
    char *canonical = realpath(path, NULL);
    if (!canonical || strcmp(path, canonical)) {
        free(canonical);
        snprintf(error, error_size, "Missing or invalid packaged script '%s'.", relative);
        return 0;
    }
    /* Explicit startup and placement paths may bypass directory discovery. */
    int excluded = source_excluded(source_attributes, canonical, 0);
    for (char *p = canonical + strlen(player_root) + 1; !excluded && *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        excluded = source_excluded(source_attributes, canonical, 1);
        *p = '/';
    }
    free(canonical);
    if (excluded) {
        snprintf(error, error_size, "Script '%s' is excluded from the Android build.", relative);
        return 0;
    }
    FILE *file = fopen(path, "rb");
    long size;
    if (!file || fseek(file, 0, SEEK_END) || (size = ftell(file)) < 0 ||
        size > 16 * 1024 * 1024 || fseek(file, 0, SEEK_SET)) {
        if (file) fclose(file);
        snprintf(error, error_size, "Cannot read '%s' (maximum script size 16 MiB).", relative);
        return 0;
    }
    char *text = malloc((size_t)size + 1);
    int valid = text && fread(text, 1, (size_t)size, file) == (size_t)size &&
                !memchr(text, '\0', (size_t)size);
    fclose(file);
    if (!valid) {
        free(text);
        snprintf(error, error_size, "Cannot read '%s' as Z# source.", relative);
        return 0;
    }
    text[size] = '\0';
    char *stem = zsharp_copy_text(base, length - suffix);
    ZSharpDiagnostic diagnostic = {0};
    int ok = stem && zsharp_parse_source(text, stem, program, &diagnostic);
    free(text);
    free(stem);
    if (!ok) {
        snprintf(error, error_size, "%s:%u:%u: %s", relative, diagnostic.line, diagnostic.column,
                 diagnostic.message[0] ? diagnostic.message : "Out of memory.");
        return 0;
    }
    if (!zsharp_bytecode_check_player_features(program, 0, error, error_size)) goto failed;
    char *owner = zsharp_project_find_root(path, error, error_size);
    if (!owner) goto failed;
    ZSharpSettings settings;
    ok = zsharp_settings_load(owner, &settings, &diagnostic, error, error_size);
    free(owner);
    if (!ok) {
        if (diagnostic.message[0])
            snprintf(error, error_size, "%s: invalid project.zsettings: %s", relative, diagnostic.message);
        goto failed;
    }
    program->project_id = zsharp_copy_text(settings.project_id, strlen(settings.project_id));
    program->source_path = zsharp_copy_text(relative, strlen(relative));
    zsharp_settings_free(&settings);
    if (program->project_id && program->source_path) return 1;
    snprintf(error, error_size, "Out of memory.");
failed:
    zsharp_program_free(program);
    return 0;
}
#endif

int zsharp_player_read_module(const char *source_path, ZSharpProgram *program,
                              char *error, size_t error_size) {
    const char *relative;
    char *bytecode;
    size_t root_size;
    int ok;
    zsharp_program_init(program);
    if (player_root == NULL) {
        snprintf(error, error_size, "No package is running.");
        return 0;
    }
    root_size = strlen(player_root);
    if (strncmp(source_path, player_root, root_size) != 0 ||
        source_path[root_size] != '/') {
        snprintf(error, error_size, "A module path is outside the package directory.");
        return 0;
    }
    relative = source_path + root_size + 1;
    if (relative[0] == '\0' || strpbrk(relative, ":\\") != NULL ||
        strstr(relative, "/../") != NULL || strncmp(relative, "../", 3) == 0) {
        snprintf(error, error_size, "Invalid packaged module path.");
        return 0;
    }
#ifndef ZSHARP_ANDROID_OPENXR
    if (source_attributes) return read_source_module(source_path, relative, program, error, error_size);
#endif
    bytecode = root_file(player_root, ZSHARP_PACKAGE_MODULE_DIRECTORY "/",
                         relative, ".zbc");
    if (bytecode == NULL) {
        snprintf(error, error_size, "Out of memory.");
        return 0;
    }
    ok = player_read_bytecode(bytecode, program, error, error_size);
    free(bytecode);
    if (ok) {
        const char *name = strrchr(relative, '/');
        const char *dot;
        ZSharpSettings settings;
        ZSharpDiagnostic diagnostic = {0};
        char *root = zsharp_project_find_root(source_path, error, error_size);
        name = name == NULL ? relative : name + 1;
        dot = strrchr(name, '.');
        ok = root != NULL &&
             zsharp_settings_load(root, &settings, &diagnostic, error, error_size);
        free(root);
        if (ok) {
            ok = program->source_name != NULL && dot != NULL &&
                 strlen(program->source_name) == (size_t)(dot - name) &&
                 strncmp(program->source_name, name, (size_t)(dot - name)) == 0 &&
                 program->project_id != NULL &&
                 strcmp(program->project_id, settings.project_id) == 0;
            zsharp_settings_free(&settings);
            if (!ok) snprintf(error, error_size, "Bytecode does not belong to module '%s'.", relative);
        }
        if (!ok) zsharp_program_free(program);
    }
    return ok;
}

static int runtime_supports(const uint32_t required[4]) {
    const uint32_t installed[4] = {ZSHARP_VERSION_MAJOR, ZSHARP_VERSION_MINOR,
                                   ZSHARP_VERSION_PATCH, ZSHARP_VERSION_REVISION};
    for (size_t i = 0; i < 4; ++i) {
        if (installed[i] != required[i]) return installed[i] > required[i];
    }
    return 1;
}

#ifndef ZSHARP_ANDROID_OPENXR
static int read_source_startup(const ZSharpSettings *settings, ZSharpPackageKind kind,
                               ZSharpProgram *startup, char *error, size_t error_size) {
    if (kind == ZSHARP_PACKAGE_APP) {
        if (!settings->window_startup || settings->console_startup || settings->window_also_open_count) {
            snprintf(error, error_size, "A phone app needs one Window Startup script.");
            return 0;
        }
        char *path = root_file(player_root, "", settings->window_startup, "");
        if (!path) {
            snprintf(error, error_size, "Out of memory.");
            return 0;
        }
        int ok = zsharp_player_read_module(path, startup, error, error_size);
        free(path);
        return ok;
    }
    if (kind != ZSHARP_PACKAGE_GAME || !settings->game_start_scene) {
        snprintf(error, error_size, "A phone game needs a Window StartScene.");
        return 0;
    }
    /* Match the desktop packager: the lexicographically first normal script
     * starts a game. Modules remain normal scripts when loaded by callbacks. */
    ZSharpSourceList files;
    if (!zsharp_project_list_sources(player_root, &files, error, error_size)) return 0;
    int found = 0;
    for (size_t index = 0; index < files.count; ++index) {
        if (!zsharp_player_read_module(files.items[index], startup, error, error_size)) {
            zsharp_project_source_list_free(&files);
            return 0;
        }
        if (startup->script_type == ZSCRIPT_NORMAL) {
            startup->script_type = ZSCRIPT_GAME;
            found = 1;
            break;
        }
        zsharp_program_free(startup);
    }
    zsharp_project_source_list_free(&files);
    if (!found) snprintf(error, error_size, "Game has no Z# startup script for Android.");
    return found;
}
#endif

int zsharp_player_launch(const char *root, const char *id, const char *version,
                         ZSharpPackageKind kind, int source_package,
                         char *error, size_t error_size) {
    ZSharpSettings settings;
    ZSharpDiagnostic diagnostic = {0};
    ZSharpProgram startup;
    char actual_version[64];
    char *startup_path;
    int ok = 0;
#ifndef ZSHARP_ANDROID_OPENXR
    ZSharpAttributes attributes = {0};
    ZSharpProjectFileFilter filter = {&attributes, source_excluded};
    const ZSharpProjectFileFilter *previous_filter = NULL;
    char *canonical_root = NULL;
#else
    if (source_package) {
        snprintf(error, error_size, "Quest requires a bytecoded package.");
        return 0;
    }
#endif
    if (!zsharp_settings_load(root, &settings, &diagnostic, error, error_size)) {
        if (diagnostic.message[0] != '\0')
            snprintf(error, error_size, "Invalid project.zsettings at %u:%u: %s",
                     diagnostic.line, diagnostic.column, diagnostic.message);
        return 0;
    }
    snprintf(actual_version, sizeof(actual_version), "%u.%u.%u.%u",
             settings.version[0], settings.version[1], settings.version[2],
             settings.version[3]);
    if (strcmp(settings.project_id, id) != 0 || strcmp(actual_version, version) != 0) {
        snprintf(error, error_size, "Package metadata does not match project.zsettings.");
        goto done;
    }
    if (!runtime_supports(settings.zsharp_version)) {
        snprintf(error, error_size, "This package needs Z# %u.%u.%u.%u. Update the player.",
                 settings.zsharp_version[0], settings.zsharp_version[1],
                 settings.zsharp_version[2], settings.zsharp_version[3]);
        goto done;
    }
    if (!zsharp_settings_host_allowed(&settings, error, error_size)) goto done;
    if (settings.native_target_count != 0) {
        snprintf(error, error_size, "This package requires a native desktop executable.");
        goto done;
    }
#ifdef ZSHARP_ANDROID_OPENXR
    if (!settings.xr_allowed) {
        snprintf(error, error_size, "This package needs XR: true in AllowedDevices.");
        goto done;
    }
#else
    if (settings.xr_required) {
        snprintf(error, error_size, "This package requires the standalone VR player.");
        goto done;
    }
    if (source_package) {
        canonical_root = realpath(root, NULL);
        if (!canonical_root) {
            snprintf(error, error_size, "Could not open the source package directory.");
            goto done;
        }
        root = canonical_root;
        if (!zsharp_attributes_load(root, &attributes, error, error_size)) goto done;
        player_root = root;
        source_attributes = &attributes;
        previous_filter = zsharp_project_use_file_filter(&filter);
        ok = read_source_startup(&settings, kind, &startup, error, error_size);
    } else
#endif
    {
        startup_path = root_file(root, "", ZSHARP_PACKAGE_STARTUP_BYTECODE, "");
        if (startup_path == NULL) {
            snprintf(error, error_size, "Out of memory.");
            goto done;
        }
        ok = player_read_bytecode(startup_path, &startup, error, error_size);
        free(startup_path);
    }
    if (!ok) goto done;
    if (startup.project_id == NULL || strcmp(startup.project_id, id) != 0 ||
        (kind == ZSHARP_PACKAGE_APP
            ? startup.script_type != ZSCRIPT_WINDOW || !startup.has_window
            : kind != ZSHARP_PACKAGE_GAME ||
              (startup.script_type != ZSCRIPT_GAME && startup.script_type != ZSCRIPT_LEGACY_GAME))) {
        snprintf(error, error_size, "The startup script does not match this package.");
        ok = 0;
    } else {
        player_root = root;
        ok = zsharp_vm_run(&startup, root, error, error_size);
    }
    zsharp_program_free(&startup);
done:
    player_root = NULL;
#ifndef ZSHARP_ANDROID_OPENXR
    if (source_attributes) {
        zsharp_project_use_file_filter(previous_filter);
        source_attributes = NULL;
        zsharp_attributes_free(&attributes);
    }
    free(canonical_root);
#endif
    zsharp_settings_free(&settings);
    return ok;
}
