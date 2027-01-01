#ifndef ZSHARP_PLAYER_RUNTIME_H
#define ZSHARP_PLAYER_RUNTIME_H

#include "language/bytecode.h"
#include "projects/package.h"

#include <stddef.h>

int zsharp_player_launch(const char *root, const char *id, const char *version,
                         ZSharpPackageKind kind, int source_package,
                         char *error, size_t error_size);
int zsharp_player_read_module(const char *source_path, ZSharpProgram *program,
                              char *error, size_t error_size);
int zsharp_player_can_call_foreign(const char *operand);
#ifdef ZSHARP_ANDROID_OPENXR
/* Resolve a compiled Android native module in the active package. Caller frees it. */
char *zsharp_player_quest_native_module(const char *owner_root, const char *local_module,
                                       const char *language, char *error, size_t error_size);
#endif
void zsharp_player_report_ready(void);

#endif
