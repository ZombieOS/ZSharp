#define _POSIX_C_SOURCE 200809L
#include "loader.h"
#include "RzLed.native.h"
#include "language/bytecode.h"
#ifndef RZVM_BYTECODE_ONLY
#include "language/parser.h"
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

enum { MAX_INSTRUCTIONS = 256, MAX_FILE = 65536 };

static int reject(const char *why) {
    fprintf(stderr, "rZVM: %s\n", why);
    return 0;
}

static int natural(const char *s, uint32_t *result) {
    if (!s || !*s) return 0;
    uint32_t n = 0;
    for (; *s; ++s) {
        unsigned d = (unsigned)(*s - '0');
        if (d > 9 || n > (INT32_MAX - d) / 10) return 0;
        n = n * 10 + d;
    }
    *result = n;
    return 1;
}

static int encode(const ZSharpInstruction *in, const char *counter,
                  size_t count, uint8_t *record) {
    uint32_t arg = 0;
    switch (in->op) {
    case ZOP_PUSH_NUMBER:
    case ZOP_DELAY:
        if (!natural(in->operand, &arg)) return 0;
        break;
    case ZOP_PUSH_STATUS:
        if (in->number_operand != 0 && in->number_operand != 1) return 0;
        arg = (uint32_t)in->number_operand;
        break;
    case ZOP_LOAD_NAME:
    case ZOP_STORE_GLOBAL:
        if (!counter || strcmp(in->operand, counter)) return 0;
        break;
    case ZOP_ADD:
    case ZOP_GREATER_EQUAL:
        break;
    case ZOP_JUMP:
    case ZOP_JUMP_IF_FALSE:
        arg = in->index_operand;
        if (arg > count) return 0;
        break;
    case ZOP_CALL_METHOD_PATH:
        if (in->index_operand != 4 || strcmp(in->operand, "rzvm.GPIO.Pins.LED")) return 0;
        arg = in->argument_count;
        if (!((arg == 2 && !strcmp(in->call_function, "Write")) ||
              (arg == 1 && !strcmp(in->call_function, "Toggle")))) return 0;
        break;
    default:
        return 0;
    }
    record[0] = (uint8_t)in->op;
    for (unsigned i = 0; i < 4; ++i) record[1+i] = (uint8_t)(arg >> (8*i));
    return 1;
}

static int plan(const ZSharpProgram *prog, RzSchedule *out) {
    if (prog->script_type != ZSCRIPT_NORMAL || prog->has_window || prog->room_count != 1)
        return reject("use one room in a type.script file");
    const ZSharpRoom *room = prog->rooms;
    if (room->is_horde || room->is_mod || (room->parent_name && *room->parent_name) ||
        room->attribute_field_count || room->json_schema_count ||
        room->import_count != 1 || room->imports[0].part_count != 2 ||
        strcmp(room->imports[0].path, "rzvm.GPIO"))
        return reject("use only import rzvm.GPIO(): in a plain room");
    if (room->function_count != 1) return reject("expected one Start[] brain");
    const ZSharpFunction *fn = room->functions;
    if (!fn->is_public || fn->disable_auto_run || fn->is_horde || fn->parameter_count ||
        fn->outcome_count || fn->return_type != ZRETURN_VOID || strcmp(fn->name, "Start"))
        return reject("expected noticed brain Start[]");
    const char *name = NULL;
    uint32_t initial = 0;
    if (room->variable_count) {
        const ZSharpVariable *v = room->variables;
        if (room->variable_count != 1 || v->is_horde || v->type != ZVALUE_NUMBER ||
            !natural(v->number_text, &initial)) return reject("only one nonnegative integer counter is supported");
        name = v->name;
    }
    uint8_t code[5 * MAX_INSTRUCTIONS];
    size_t count = fn->instruction_count;
    if (!count || count > MAX_INSTRUCTIONS) return reject("expected 1 to 256 instructions");
    for (size_t i = 0; i < count; ++i) {
        if (!encode(fn->instructions+i, name, count, code+5*i)) {
            uint32_t line = fn->source_line;
            for (size_t j = 0; j < fn->location_count && fn->locations[j].instruction <= i; ++j)
                line = fn->locations[j].line;
            fprintf(stderr, "rZVM: unsupported LED instruction %zu (op %d, line %u)\n",
                    i+1, (int)fn->instructions[i].op, line);
            return 0;
        }
    }
    int64_t bytes;
    int status = rype_native_Schedule(code, 5*count, initial,
                                      out->events, sizeof(out->events), &bytes);
    if (status != RYPE_NATIVE_OK) return reject("RYPE could not evaluate the LED program");
    switch (bytes) {
    case -2: return reject("loop or schedule exceeds the preview budget (32768 steps, 512 events)");
    case -3: return reject("expected GPIO17 Toggle[17] or Write[17, alive/dead] and valid arguments");
    case -4: return reject("counter overflow");
    case -5: return reject("this preview only supports BCM GPIO17 (physical pin 11)");
    case -6: return reject("waits must be positive whole milliseconds, totaling at most 60 seconds");
    }
    if (bytes <= 0 || (uint64_t)bytes > sizeof(out->events) || bytes % 3)
        return reject("invalid LED schedule");
    out->bytes = (size_t)bytes;
    return 1;
}

#ifndef RZVM_BYTECODE_ONLY
static int load_source(const char *path, ZSharpProgram *prog) {
    FILE *f = fopen(path, "rb");
    if (!f) return reject("cannot read source file");
    char *src = malloc(MAX_FILE + 1);
    if (!src) { fclose(f); return reject("out of memory"); }
    size_t n = fread(src, 1, MAX_FILE+1, f);
    int bad = ferror(f) || n > MAX_FILE || memchr(src, 0, n);
    fclose(f);
    if (bad) { free(src); return reject("invalid or oversized Z# source"); }
    src[n] = 0;
    ZSharpDiagnostic diag;
    int ok = zsharp_parse_source(src, path, prog, &diag);
    free(src);
    if (!ok) fprintf(stderr, "%s:%u:%u: %s\n", path, diag.line, diag.column, diag.message);
    return ok;
}
#endif

int rz_load(const char *path, RzSchedule *out) {
    struct stat st;
    if (stat(path,&st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > MAX_FILE)
        return reject("provide a readable, nonempty regular file up to 64 KiB");
    const char *ext = strrchr(path, '.');
    ZSharpProgram prog;
    if (ext && !strcmp(ext, ".zbc")) {
        char error[256] = {0};
        if (!zsharp_bytecode_read(path, &prog, error, sizeof(error))) return reject(error);
#ifndef RZVM_BYTECODE_ONLY
    } else if (ext && !strcmp(ext, ".zsharp")) {
        if (!load_source(path, &prog)) return 0;
    } else return reject("expected .zsharp or .zbc");
#else
    } else return reject("bytecode-only player expects .zbc");
#endif
    int ok = plan(&prog, out);
    zsharp_program_free(&prog);
    return ok;
}
