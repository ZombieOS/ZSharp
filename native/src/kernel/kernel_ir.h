#ifndef ZSHARP_KERNEL_IR_H
#define ZSHARP_KERNEL_IR_H

#include "kernel.h"

#include <stdint.h>

/* Freestanding type.script code lowers to this typed, structured IR rather
 * than hosted VM bytecode. Kernel.zkern only selects the entry file outside
 * this IR. Syntax nodes own strings/children; source descriptors are borrowed. */
typedef enum ZKType {
    ZK_TYPE_INVALID = 0,
    ZK_TYPE_VOID,
    ZK_TYPE_U8,
    ZK_TYPE_U16,
    ZK_TYPE_U32,
    ZK_TYPE_U64,
    ZK_TYPE_I8,
    ZK_TYPE_I16,
    ZK_TYPE_I32,
    ZK_TYPE_I64,
    ZK_TYPE_USIZE,
    ZK_TYPE_ISIZE,
    ZK_TYPE_STATUS,
    ZK_TYPE_STRING
} ZKType;

typedef struct ZKLocation {
    size_t source_index;
    unsigned line;
    unsigned column;
} ZKLocation;

typedef enum ZKExprKind {
    ZK_EXPR_INTEGER,
    ZK_EXPR_STATUS,
    ZK_EXPR_STRING,
    ZK_EXPR_NAME,
    ZK_EXPR_UNARY,
    ZK_EXPR_BINARY,
    ZK_EXPR_CALL,
    ZK_EXPR_CALLBACK,
    ZK_EXPR_CAST
} ZKExprKind;

typedef enum ZKReferenceKind {
    ZK_REF_NONE,
    ZK_REF_LOCAL,
    ZK_REF_GLOBAL,
    ZK_REF_FUNCTION,
    ZK_REF_INTRINSIC
} ZKReferenceKind;

typedef struct ZKExpr {
    ZKExprKind kind;
    ZKLocation location;
    /* Integer spelling, decoded string, identifier, operator, or call target.
     * Calls use "Module:Room:Function" or an exact dotted Kernel intrinsic.
     * Boolean/status text is "alive"/"dead". */
    char *text;
    struct ZKExpr *left;
    struct ZKExpr *right;
    struct ZKExpr **arguments;
    size_t argument_count;
    ZKType cast_type;
    /* Filled by semantic analysis, not the parser. */
    ZKType type;
    ZKReferenceKind reference_kind;
    size_t reference_index;
    int is_constant;
    uint64_t constant_bits;
} ZKExpr;

typedef enum ZKStmtKind {
    ZK_STMT_DECLARE,
    ZK_STMT_ASSIGN,
    ZK_STMT_EXPRESSION,
    ZK_STMT_IF,
    ZK_STMT_LOOP,
    ZK_STMT_RETURN,
    ZK_STMT_BREAK,
    ZK_STMT_CONTINUE,
    ZK_STMT_BLOCK
} ZKStmtKind;

typedef struct ZKStmt {
    ZKStmtKind kind;
    ZKLocation location;
    /* Declaration type/name; all locals have one scalar value. */
    ZKType declared_type;
    char *name;
    /* Initializer/RHS/call/condition/return value. A NULL loop condition means
     * forever. Assignment target is a NAME expression. */
    ZKExpr *expression;
    ZKExpr *target;
    struct ZKStmt *body;
    struct ZKStmt *else_body;
    int has_else; /* An explicitly empty else() still has_else=1. */
    struct ZKStmt *next;
    /* Filled by semantic analysis. Parameters use the first local indexes. */
    size_t local_index;
} ZKStmt;

typedef enum ZKParameterKind {
    ZK_VALUE, ZK_BUFFER, ZK_OUT, ZK_CALLBACK
} ZKParameterKind;

typedef struct ZKParameter {
    ZKLocation location;
    ZKType type;
    char *name;
    ZKParameterKind kind;
    ZKType pointee;
    char *callback;
    size_t callback_index;
} ZKParameter;

typedef struct ZKRoom {
    ZKLocation location;
    char *name;
    int is_public;
} ZKRoom;

typedef struct ZKFunction {
    ZKLocation location;
    size_t room_index;
    char *name;
    int is_public;
    char *symbol;
    int imported;
    ZKType return_type;
    ZKParameter *parameters;
    size_t parameter_count;
    ZKStmt *body;
} ZKFunction;

typedef struct ZKGlobal {
    ZKLocation location;
    size_t room_index;
    char *name;
    int is_public;
    ZKType type;
    ZKExpr *initializer; /* NULL initializes to zero. */
} ZKGlobal;

typedef struct ZKField {
    ZKLocation location;
    char *name;
    ZKType type;
    size_t count, offset;
    int has_offset;
} ZKField;

typedef struct ZKRecord {
    ZKLocation location;
    char *name;
    size_t room_index, size, alignment;
    int packed;
    ZKField *fields;
    size_t field_count;
} ZKRecord;

/* Static arrays own zero-initialized storage. Views borrow an address and
 * never allocate or change the lifetime of that storage. */
typedef struct ZKStorage {
    ZKLocation location;
    char *name, *element;
    size_t room_index, count, stride, alignment;
} ZKStorage;

typedef struct ZKProgram {
    const ZSharpKernelSource *sources;
    size_t source_count;
    ZKRoom *rooms;
    size_t room_count;
    ZKFunction *functions;
    size_t function_count;
    ZKGlobal *globals;
    size_t global_count;
    ZKRecord *records;
    size_t record_count;
    ZKStorage *storage;
    size_t storage_count;
} ZKProgram;

#define ZK_MAX_NESTING 128u
#define ZK_MAX_SOURCES 128u
#define ZK_MAX_DECLARATIONS 65536u

/* Parser owns allocation/cleanup of the syntax IR, including partial parses.
 * Callers zero-init a program and free it after either success or failure. */
int zsharp_kernel_parse(const ZSharpKernelSource *sources, size_t source_count,
                         ZKProgram *program, ZSharpDiagnostic *diagnostic);
void zsharp_kernel_program_free(ZKProgram *program);

#endif
