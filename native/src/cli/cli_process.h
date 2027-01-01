#ifndef ZSHARP_CLI_PROCESS_H
#define ZSHARP_CLI_PROCESS_H
#include <stddef.h>

/* No shell or process-wide changes. A normal nonzero exit is still a result. */
int zsharp_cli_process(const char *cwd, const char *tool, char *const *args, size_t count,
                       char *const *overrides, size_t override_count, unsigned long *code,
                       char *error, size_t error_size);
#ifdef _WIN32
wchar_t *zsharp_windows_command(const char *const *argv);
#endif
#endif
