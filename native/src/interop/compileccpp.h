#ifndef ZSHARP_COMPILECCPP_H
#define ZSHARP_COMPILECCPP_H

#include <stddef.h>

/* Build C, C++, and Kotlin modules listed by project-relative path.
 * The standalone Quest target builds Android ARM64 C modules only. */
int zsharp_compile_ccpp(const char *project_path, const char *source_list,
                        unsigned target, char *error, size_t error_size);

/* Run a compiler with inherited standard streams, without a command shell.
 * Returns 1 on success, 0 on execution failure, or -1 if absent. */
int zsharp_compile_ccpp_run(const char *const *argv, char *error, size_t error_size);
int zsharp_compile_ccpp_run_in(const char *const *argv, const char *directory,
                              char *error, size_t error_size);

/* A CLI helper reports its own errors. Preserve its exit status, and return
 * -1 (missing) or -2 (launch/wait failure) if the tool could not run. */
int zsharp_run_tool(const char *const *argv, const char *directory,
                    char *error, size_t error_size);

#endif
