#ifndef ZSHARP_CLI_FS_H
#define ZSHARP_CLI_FS_H

#include <stddef.h>
#include <stdio.h>

/* Existing regular files only. Use an absolute, normalized path. */
FILE *zsharp_cli_open_binary(const char *path, int append);
typedef int (*ZSharpFileWriter)(FILE *output, void *context);
int zsharp_cli_replace(const char *path, ZSharpFileWriter writer, void *context);
int zsharp_cli_store_zip(const char *cwd, const char *output, char *const *files, size_t count,
                         char *error, size_t error_size);

/* Shared UTF-8 and Windows extended-path handling for native CLI operations. */
int zsharp_cli_valid_text(const char *s, size_t length);
#ifdef _WIN32
wchar_t *zsharp_cli_wide_path(const char *absolute_path);
#endif

/* The launcher owns the returned UTF-8 cwd for the lifetime of the run. */
char *zsharp_cli_cwd(char *error, size_t error_size);

/* All paths use the caller's saved cwd. The caller owns any returned text.
 * Returns 0 with a diagnostic for a catchable error. */
int zsharp_cli_fs(const char *operation, const char *cwd, const char *a, const char *b,
                  char **text, int *status, char *error, size_t error_size);
int zsharp_cli_read_hex(const char *cwd, const char *path, size_t offset, size_t count,
                        char **text, char *error, size_t error_size);

#endif
