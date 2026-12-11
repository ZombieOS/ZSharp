#ifndef ZSHARP_COMPILEKOTLIN_H
#define ZSHARP_COMPILEKOTLIN_H

#include <stddef.h>

/* Compile one Kotlin/Native source to the host library requested by compileccpp. */
int zsharp_compile_kotlin(const char *source_path, const char *output_path,
                          char *error, size_t error_size);

#endif
