#ifndef ZSHARP_PACKAGE_H
#define ZSHARP_PACKAGE_H

#include <stddef.h>
#include <stdint.h>

struct ZSharpProgram;
struct ZSharpModFeed;

#define ZSHARP_PACKAGE_STARTUP_BYTECODE ".zsharp-bytecode/startup.zbc"
#define ZSHARP_PACKAGE_MODULE_DIRECTORY ".zsharp-bytecode/modules"
#define ZSHARP_PACKAGE_QUEST_VARIANT ".zsharp-targets/SXR.zgame"
#define ZSHARP_PACKAGE_ANDROID_VARIANT ".zsharp-targets/Android.zgame"
#define ZSHARP_PACKAGE_ADDON_MANIFEST "game-addon.txt"
#define ZSHARP_MOD_DEFINITION_EXTENSION ".zsmod"

/* Returns an allocated path under root for the verified compiled startup. */
char *zsharp_package_startup_source(const char *root, const char *bytecode_path);

typedef enum ZSharpPackageKind {
    ZSHARP_PACKAGE_APP = 1,
    ZSHARP_PACKAGE_GAME = 2,
    ZSHARP_PACKAGE_PACK = 3,
    ZSHARP_PACKAGE_MOD = 4,
    ZSHARP_PACKAGE_DLC = 5
} ZSharpPackageKind;

typedef struct ZSharpPackageInfo {
    ZSharpPackageKind kind;
    char *project_id;
    char *project_name;
    char *target_game_id;
    uint32_t version[4];
    uint32_t file_count;
    int source_package;
} ZSharpPackageInfo;

void zsharp_package_info_free(ZSharpPackageInfo *info);

/* Resolve source dependencies before parsing user code. Provider IDs supplied
 * by the CLI retain their existing native-provider behavior. */
int zsharp_package_prepare_dependencies(const char *project_root,
    const char *const *provider_ids, size_t provider_count,
    char *error, size_t error_size);

/* Kernel builds accept editable exact-version source directories, otherwise
 * install ZIP-compatible source packages through the same Store transport. */
int zsharp_package_prepare_kernel_dependencies(const char *project_root, const char *store_url,
    char *error, size_t error_size);
/* Internal writer: caller first validates freestanding settings and sources. */
int zsharp_package_create_kernel_source(const char *project_path, const char *output_path,
    char *error, size_t error_size);

int zsharp_package_read_info(const char *package_path, ZSharpPackageInfo *info,
                             char *error, size_t error_size);

int zsharp_package_create(const char *project_path, const char *output_path,
                          char *error, size_t error_size);

/* Creates the named package under Packages/ below the project root and
 * returns the allocated absolute output path through output_path. */
int zsharp_package_create_named(const char *project_path,
                                ZSharpPackageKind kind,
                                const char *package_name,
                                unsigned build_target,
                                char **output_path, char *error,
                                size_t error_size);

/* Creates the ZIP-compatible source companion used by --unbytecode. */
int zsharp_package_create_unbytecoded_named(
    const char *project_path, ZSharpPackageKind kind,
    const char *package_name, unsigned build_target,
    char **output_path, char *error,
    size_t error_size);

int zsharp_package_extract(const char *package_path, char **project_root,
                           ZSharpPackageInfo *info, int *new_install,
                           char *error,
                           size_t error_size);

/* Reads a verified, NUL-free DLC text asset of at most 1 MiB.
 * The caller owns the returned text. */
int zsharp_package_read_addon_text(const char *archive, const char *expected_game_id,
    const char *expected_addon_id, const char *relative,
    char **contents, char *error, size_t error_size);

/* Validates the exported room and brains of a game-owned definition. */
int zsharp_mod_definition_valid(const struct ZSharpProgram *program,
    char *error, size_t error_size);

/* Reads a verified mod module without extracting or starting the archive. */
int zsharp_package_read_mod_module(const char *archive, const char *game_id,
    const char *addon_id, const char *module, char **source, char *error,
    size_t error_size);

/* Confirms the grouped feed's module and declared script paths in one scan. */
int zsharp_package_check_mod_paths(const char *archive, const char *game_id,
    const char *addon_id, const char *module, const char *expected_source,
    const struct ZSharpModFeed *grouped, char *error, size_t error_size);

int zsharp_package_uninstall(const char *package_path, int delete_package,
                             char *error, size_t error_size);

#endif
