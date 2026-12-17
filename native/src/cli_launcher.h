#ifndef ZSHARP_CLI_LAUNCHER_H
#define ZSHARP_CLI_LAUNCHER_H

#include <stddef.h>

int zsharp_cli_install(const char *command, const char *pid, const char *package_path,
                       char *error, size_t error_size);
int zsharp_cli_uninstall(const char *command, const char *pid, const char *package_path,
                         char *error, size_t error_size);

/* Returns -1 for ordinary tool invocations. A launch callback borrows its
 * arguments and the location of the managed .zapp for the duration of the call. */
int zsharp_cli_launcher(int argc, char **argv,
    int (*launch)(const char *package_path, const char *pid, const char *command,
                  int count, const char *const *args));

#ifdef _WIN32
/* Decode the last count arguments as UTF-8. Caller frees each string and array. */
int zsharp_cli_windows_args(int count, char ***result, char *error, size_t size);
#endif

#endif
