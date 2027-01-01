#ifndef ZSHARP_VM_H
#define ZSHARP_VM_H

#include "language/bytecode.h"
#include "zsharp_provider.h"

#include <stddef.h>

/* Resolve the same interpreter and installed helper tree used by Python imports. */
int zsharp_vm_pip_paths(char *python, size_t python_size, char *helper,
                        size_t helper_size, char *error, size_t error_size);

int zsharp_vm_run(ZSharpProgram *program, const char *project_root,
                  char *error, size_t error_size);

/* Borrow argv and cwd for one synchronous console execution. CLI.exit
 * updates the process status without terminating an embedding host. */
typedef struct ZSharpConsole {
    int argc;
    const char *const *argv;
    const char *cwd;
    int exit_code;
    unsigned exit_requests;
} ZSharpConsole;

int zsharp_vm_run_console(ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    ZSharpConsole *console, char *error, size_t error_size);

int zsharp_vm_run_with_providers(
    ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    char *error, size_t error_size);

int zsharp_vm_run_headless_with_providers(
    ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    char *error, size_t error_size);

/* Invoke one noticed brain/function in a noticed room, without automatic
 * Start/Shutdown or a window/game event loop. Room initializers still run.
 * args_json is a tagged interop JSON array; result_json receives one allocated
 * tagged JSON value (free() it). Live object handles cannot cross this one-shot
 * boundary. The caller owns program and must not run it concurrently. */
int zsharp_vm_call_with_providers(
    ZSharpProgram *program, const char *project_root,
    const ZSharpProviderBinding *providers, size_t provider_count,
    const char *room_name, const char *function_name, const char *args_json,
    char **result_json, char *error, size_t error_size);

#endif
