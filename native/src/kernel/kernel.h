#ifndef ZSHARP_KERNEL_H
#define ZSHARP_KERNEL_H

#include "language/parser.h"

#include <stddef.h>

/* Executable type.script sources are borrowed for the duration of compilation.
 * Kernel.zkern is entry-file configuration, not one of these source modules.
 * Module names are local dotted paths. A package's relative calls stay in that
 * package; declared direct dependencies use PID.Module:Room:Function targets. */
typedef struct ZSharpKernelSource {
    const char *source;
    const char *source_name;
    const char *module_name;
    const char *package_id;     /* NULL/empty is the root project. */
    const char *dependency_ids; /* Comma-separated direct PIDs; NULL/empty none. */
} ZSharpKernelSource;

#define ZSHARP_KERNEL_DEFAULT_ENTRY "Main:Kernel:Start"

/* Compile executable type.script sources under the explicit freestanding
 * kernel target. Kernel.zkern selection is performed by the package layer.
 * This parses/type-checks and returns owned C source, never executing a VM or
 * invoking tools. The caller frees *c_source. A non-NULL entry is resolved only
 * in root-project sources. NULL entry validates/emits a source library without
 * generating zsharp_kernel_main; callers choose the default explicitly.
 * For multiple sources, diagnostics include the source name in their message. */
int zsharp_kernel_emit_c(const ZSharpKernelSource *sources, size_t source_count,
                         const char *entry, char **c_source,
                         ZSharpDiagnostic *diagnostic);

#endif
