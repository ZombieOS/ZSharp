#ifndef ZSHARP_CLI_LIST_H
#define ZSHARP_CLI_LIST_H

#include <stddef.h>

/* Pass a normalized Path.absolute result. Free each UTF-8 name and the
 * array on success. An empty directory returns NULL and a count of zero. */
int zsharp_cli_list(const char *absolute_path, char ***names, size_t *count,
                    char *error, size_t error_size);

#endif
