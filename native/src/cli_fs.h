#ifndef ZSHARP_CLI_FS_H
#define ZSHARP_CLI_FS_H

#include <stddef.h>

/* The launcher owns the returned UTF-8 cwd for the lifetime of the run. */
char *zsharp_cli_cwd(char *error, size_t error_size);

/* All paths use the caller's saved cwd. The caller owns any returned text.
 * Returns 0 with a diagnostic for a catchable error. */
int zsharp_cli_fs(const char *operation, const char *cwd, const char *a, const char *b,
                  char **text, int *status, char *error, size_t error_size);

#endif
