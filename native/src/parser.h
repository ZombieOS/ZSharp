#ifndef ZSHARP_PARSER_H
#define ZSHARP_PARSER_H

#include "bytecode.h"

#include <stddef.h>

typedef struct ZSharpDiagnostic {
    unsigned line;
    unsigned column;
    char message[256];
} ZSharpDiagnostic;

typedef struct ZSharpCustomSyntaxRule {
    char *pattern;
    char *function;
    char *module;
    int is_block;
    int is_expression;
    int declaration_kind;
} ZSharpCustomSyntaxRule;

/* A load attaches only the saved instructions and named outcomes. A miss
   leaves the parsed signature intact. Cache callbacks consume keys during
   the call and may ignore storage failures. */
typedef struct ZSharpFunctionCache {
    void *data;
    int (*load)(void *data, const char *key, ZSharpFunction *function);
    void (*store)(void *data, const char *key, const ZSharpFunction *function);
} ZSharpFunctionCache;

int zsharp_parse_source_with_syntax(
    const char *source, const char *source_name, ZSharpProgram *program,
    ZSharpDiagnostic *diagnostic, const ZSharpCustomSyntaxRule *rules,
    size_t rule_count);

int zsharp_parse_source(const char *source, const char *source_name,
                        ZSharpProgram *program, ZSharpDiagnostic *diagnostic);

int zsharp_parse_source_with_function_cache(
    const char *source, const char *source_name, ZSharpProgram *program,
    ZSharpDiagnostic *diagnostic, const ZSharpFunctionCache *cache);

#endif
