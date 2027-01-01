#ifndef ZSHARP_GAME_ADDONS_H
#define ZSHARP_GAME_ADDONS_H

#include "projects/package.h"

int zsharp_addon_installed(const char *game_id, const char *addon_id);
int zsharp_addon_install(const char *archive, ZSharpPackageInfo *info,
    char *error, size_t error_size);
int zsharp_addon_read_dlc_text(const char *game_id, const char *addon_id,
    const char *relative, char **text, char *error, size_t error_size);
int zsharp_addon_read_mod_module(const char *game_id, const char *addon_id,
    const char *module, char **source, char **archive, char *error, size_t error_size);
int zsharp_addon_command(int argc, char **argv);

#endif
