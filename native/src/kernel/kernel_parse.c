#include "kernel_ir.h"
#include "language/lexer.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Executable type.script sources selected by Kernel.zkern have their own
 * freestanding typed IR. The hosted parser and bytecode keep their existing
 * decimal-number and object semantics. This parser does not read .zkern. */
typedef struct ZKParser {
    ZKProgram *program;
    ZSharpDiagnostic *diagnostic;
    ZSharpLexer lexer;
    ZSharpToken token;
    size_t source_index, node_count;
    unsigned depth;
    int failed;
} ZKParser;

static ZKLocation location(ZKParser *p) {
    return (ZKLocation){p->source_index, p->token.line, p->token.column};
}

static int fail(ZKParser *p, ZKLocation at, const char *format, ...) {
    if (!p->failed && p->diagnostic != NULL) {
        char message[256];
        const char *source = p->program->sources[at.source_index].source_name;
        va_list arguments;
        if (source == NULL) source = "<kernel>";
        if (strlen(source) > 90) source += strlen(source) - 90;
        va_start(arguments, format);
        vsnprintf(message, sizeof(message), format, arguments);
        va_end(arguments);
        p->diagnostic->line = at.line;
        p->diagnostic->column = at.column;
        snprintf(p->diagnostic->message, sizeof(p->diagnostic->message),
                 "%.90s: %.160s", source, message);
    }
    p->failed = 1;
    return 0;
}

static void next(ZKParser *p) {
    if (p->failed) return;
    p->token = zsharp_lexer_next(&p->lexer);
    /* The shared lexer intentionally has decimal-only number tokens. Extend
     * a contiguous hex spelling here, without changing hosted syntax. */
    if (p->token.type == ZTOKEN_NUMBER && p->token.length == 1 &&
        p->token.start[0] == '0' &&
        (*p->lexer.current == 'x' || *p->lexer.current == 'X')) {
        const char *start = p->lexer.current;
        p->lexer.current++;
        while (isalnum((unsigned char)*p->lexer.current) || *p->lexer.current == '_')
            p->lexer.current++;
        p->token.length += (size_t)(p->lexer.current - start);
        p->lexer.column += (unsigned)(p->lexer.current - start);
    }
    if (p->token.type == ZTOKEN_ERROR)
        fail(p, location(p), "invalid kernel source token or unterminated literal text");
}

static int word(ZKParser *p, const char *text) {
    return zsharp_token_equals(&p->token, text);
}
static int take_word(ZKParser *p, const char *text) {
    if (!word(p, text)) return 0;
    next(p);
    return 1;
}
static int take(ZKParser *p, ZSharpTokenType type) {
    if (p->token.type != type) return 0;
    next(p);
    return 1;
}
static int need(ZKParser *p, ZSharpTokenType type, const char *description) {
    return take(p, type) || fail(p, location(p), "expected %s", description);
}
static int need_word(ZKParser *p, const char *text) {
    return take_word(p, text) || fail(p, location(p), "expected '%s' in kernel source", text);
}
static char *copy(ZKParser *p, const char *start, size_t length) {
    char *result = (char *)malloc(length + 1);
    if (result == NULL) { fail(p, location(p), "out of memory parsing kernel source"); return NULL; }
    memcpy(result, start, length);
    result[length] = 0;
    return result;
}
static char *name(ZKParser *p) {
    char *result;
    if (p->token.type != ZTOKEN_IDENTIFIER) {
        fail(p, location(p), "expected a kernel identifier");
        return NULL;
    }
    result = copy(p, p->token.start, p->token.length);
    next(p);
    return result;
}
static int enter(ZKParser *p) {
    if (p->depth >= ZK_MAX_NESTING)
        return fail(p, location(p), "kernel syntax nesting exceeds %u", ZK_MAX_NESTING);
    p->depth++;
    return 1;
}
static void *append(ZKParser *p, void **items, size_t *count, size_t size) {
    void *resized;
    if (*count >= ZK_MAX_DECLARATIONS) {
        fail(p, location(p), "too many kernel declarations or arguments");
        return NULL;
    }
    resized = realloc(*items, (*count + 1) * size);
    if (resized == NULL) { fail(p, location(p), "out of memory parsing kernel source"); return NULL; }
    *items = resized;
    resized = (char *)resized + (*count)++ * size;
    memset(resized, 0, size);
    return resized;
}
static ZKType token_type(ZKParser *p) {
    static const char *const names[] = {
        "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "usize", "isize", "status"
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (word(p, names[i])) return (ZKType)(ZK_TYPE_U8 + i);
    return ZK_TYPE_INVALID;
}
static ZKExpr *expression(ZKParser *p);
static void free_expr(ZKExpr *expression);
static void free_statements(ZKStmt *statement);

static ZKExpr *expr(ZKParser *p, ZKExprKind kind, ZKLocation at) {
    ZKExpr *result;
    if (++p->node_count > ZK_MAX_DECLARATIONS * 16u) {
        fail(p, at, "kernel source has too many syntax nodes"); return NULL;
    }
    result = (ZKExpr *)calloc(1, sizeof(*result));
    if (result == NULL) { fail(p, at, "out of memory parsing kernel source"); return NULL; }
    result->kind = kind;
    result->location = at;
    return result;
}

static char *string_value(ZKParser *p) {
    ZSharpToken token = p->token;
    size_t start = 1, end = token.length - 1, used = 0;
    char *result;
    if (token.length >= 6 && token.start[0] == '\'') { start = 3; end = token.length - 3; }
    result = (char *)malloc(token.length + 1);
    if (result == NULL) { fail(p, location(p), "out of memory parsing literal text"); return NULL; }
    for (size_t i = start; i < end; i++) {
        unsigned char c = (unsigned char)token.start[i];
        if (c == '\\') {
            if (++i >= end) { fail(p, location(p), "unfinished kernel text escape"); break; }
            c = (unsigned char)token.start[i];
            if (c == 'n') c = '\n';
            else if (c == 'r') c = '\r';
            else if (c == 't') c = '\t';
            else if (c != '\\' && c != '"') {
                fail(p, location(p), "unsupported kernel text escape (NUL is not allowed)"); break;
            }
        }
        if (c == 0) { fail(p, location(p), "NUL is not allowed in kernel literal text"); break; }
        result[used++] = (char)c;
    }
    if (p->failed) { free(result); return NULL; }
    result[used] = 0;
    next(p);
    return result;
}

static int arguments(ZKParser *p, ZKExpr *call, ZSharpTokenType close) {
    if (p->token.type != close) do {
        ZKExpr **slot;
        ZKExpr *argument;
        if (!call->argument_count && call->text && (!strncmp(call->text, "Kernel.layout.", 14) ||
                !strcmp(call->text, "Kernel.slice.view"))) {
            /* Type names in layout queries aren't scalar casts or expressions. */
            argument = expr(p, ZK_EXPR_NAME, location(p));
            if (!argument) return 0;
            argument->text = name(p);
            if (!strcmp(call->text, "Kernel.layout.offsetOf") && need(p, ZTOKEN_DOT, "'.' in Record.Field")) {
                argument->left = expr(p, ZK_EXPR_NAME, location(p));
                if (argument->left) argument->left->text = name(p);
            }
            if (p->failed) { free_expr(argument); return 0; }
        } else argument = expression(p);
        if (argument == NULL) return 0;
        slot = (ZKExpr **)append(p, (void **)&call->arguments, &call->argument_count, sizeof(*slot));
        if (slot == NULL) { free_expr(argument); return 0; }
        *slot = argument;
    } while (!p->failed && take(p, ZTOKEN_COMMA));
    return need(p, close, close == ZTOKEN_RIGHT_BRACKET ? "']' after call arguments" : "')' after call arguments");
}

/* Callbacks name a Z# function in this module. A declaration may refer to a
 * later room, so lookup and signature checking happen after parsing. */
static char *callback_target(ZKParser *p) {
    char *room = name(p), *function = NULL, *target = NULL;
    if (room && need(p, ZTOKEN_COLON, "':' in Room:Function callback target"))
        function = name(p);
    if (function) {
        size_t length = strlen(room) + strlen(function) + 2;
        target = malloc(length);
        if (target) snprintf(target, length, "%s:%s", room, function);
        else fail(p, location(p), "out of memory parsing callback");
    }
    free(room);
    free(function);
    return target;
}

static ZKExpr *primary(ZKParser *p) {
    ZKLocation at = location(p);
    ZKExpr *result = NULL;
    ZKType type = token_type(p);
    if (take(p, ZTOKEN_LEFT_PAREN)) {
        result = expression(p);
        if (!need(p, ZTOKEN_RIGHT_PAREN, "')' after expression")) { free_expr(result); return NULL; }
        return result;
    }
    if (p->token.type == ZTOKEN_NUMBER || p->token.type == ZTOKEN_STRING ||
        word(p, "alive") || word(p, "dead")) {
        ZKExprKind kind = p->token.type == ZTOKEN_NUMBER ? ZK_EXPR_INTEGER :
            p->token.type == ZTOKEN_STRING ? ZK_EXPR_STRING : ZK_EXPR_STATUS;
        result = expr(p, kind, at);
        if (result == NULL) return NULL;
        if (kind == ZK_EXPR_STRING) result->text = string_value(p);
        else { result->text = copy(p, p->token.start, p->token.length); next(p); }
    } else if (type != ZK_TYPE_INVALID) {
        next(p);
        result = expr(p, ZK_EXPR_CAST, at);
        if (result == NULL) return NULL;
        result->cast_type = type;
        if (need(p, ZTOKEN_LEFT_PAREN, "'(' after explicit scalar cast"))
            result->left = expression(p);
        need(p, ZTOKEN_RIGHT_PAREN, "')' after explicit scalar cast");
    } else if (take_word(p, "Function")) {
        char *parts[3] = {0};
        result = expr(p, ZK_EXPR_CALL, at);
        if (result == NULL) return NULL;
        if (!need(p, ZTOKEN_DOT, "'.' after Function")) { free_expr(result); return NULL; }
        if (take_word(p, "address")) {
            result->kind = ZK_EXPR_CALLBACK;
            if (need(p, ZTOKEN_LEFT_PAREN, "'(' before callback target"))
                result->text = callback_target(p);
            need(p, ZTOKEN_RIGHT_PAREN, "')' after Function.address");
        } else if (take_word(p, "invoke")) {
            if (need(p, ZTOKEN_LEFT_PAREN, "'(' before indirect call signature"))
                result->text = callback_target(p);
            if (need(p, ZTOKEN_COMMA, "',' before function pointer"))
                result->left = expression(p);
            if (need(p, ZTOKEN_LEFT_BRACKET, "'[' before indirect call arguments"))
                arguments(p, result, ZTOKEN_RIGHT_BRACKET);
            need(p, ZTOKEN_RIGHT_PAREN, "')' after Function.invoke");
        } else if (need_word(p, "call") &&
            need(p, ZTOKEN_LEFT_PAREN, "'(' before kernel call target")) {
            for (size_t i = 0; i < 3 && !p->failed; i++) {
                parts[i] = name(p);
                /* Modules use project-relative dotted paths, e.g.
                 * Drivers.Serial:UART:Write; room/function names stay flat. */
                if (i == 0) while (take(p, ZTOKEN_DOT) && !p->failed) {
                    char *part = name(p), *joined;
                    size_t length;
                    if (part == NULL) break;
                    length = strlen(parts[0]) + strlen(part) + 2;
                    joined = (char *)malloc(length);
                    if (joined == NULL) fail(p, at, "out of memory parsing module name");
                    else { snprintf(joined, length, "%s.%s", parts[0], part); free(parts[0]); parts[0] = joined; }
                    free(part);
                }
                if (i < 2) need(p, ZTOKEN_COLON, "':' in Module:Room:Function call target");
            }
            if (!p->failed) {
                size_t length = strlen(parts[0]) + strlen(parts[1]) + strlen(parts[2]) + 3;
                result->text = (char *)malloc(length);
                if (result->text == NULL) fail(p, at, "out of memory parsing call target");
                else snprintf(result->text, length, "%s:%s:%s", parts[0], parts[1], parts[2]);
            }
            if (take(p, ZTOKEN_LEFT_BRACKET)) arguments(p, result, ZTOKEN_RIGHT_BRACKET);
            need(p, ZTOKEN_RIGHT_PAREN, "')' after Function.call");
        }
        for (size_t i = 0; i < 3; i++) free(parts[i]);
    } else if (p->token.type == ZTOKEN_IDENTIFIER) {
        char *identifier = name(p);
        result = expr(p, ZK_EXPR_NAME, at);
        if (result == NULL) { free(identifier); return NULL; }
        result->text = identifier;
        while (take(p, ZTOKEN_DOT) && !p->failed) {
            char *part = name(p), *joined;
            size_t length;
            if (part == NULL) break;
            length = strlen(result->text) + strlen(part) + 2;
            joined = (char *)malloc(length);
            if (joined == NULL) fail(p, at, "out of memory parsing intrinsic name");
            else { snprintf(joined, length, "%s.%s", result->text, part); free(result->text); result->text = joined; }
            free(part);
        }
        if (take(p, ZTOKEN_LEFT_PAREN)) {
            result->kind = ZK_EXPR_CALL;
            arguments(p, result, ZTOKEN_RIGHT_PAREN);
        } else if (result->text != NULL && strchr(result->text, '.') != NULL)
            fail(p, at, "kernel intrinsic requires '(arguments)'; objects and host APIs are unsupported");
    } else fail(p, at, "expected a fixed-width kernel expression; hosted values are unsupported");
    if (p->failed) { free_expr(result); return NULL; }
    return result;
}

static ZKExpr *unary(ZKParser *p) {
    ZKExpr *result;
    ZKLocation at = location(p);
    if (!enter(p)) return NULL;
    if (p->token.type == ZTOKEN_MINUS || p->token.type == ZTOKEN_PLUS || word(p, "not")) {
        result = expr(p, ZK_EXPR_UNARY, at);
        if (result != NULL) {
            result->text = copy(p, p->token.start, p->token.length);
            next(p);
            result->left = unary(p);
        }
    } else result = primary(p);
    p->depth--;
    if (p->failed) { free_expr(result); return NULL; }
    return result;
}

static int precedence(ZKParser *p) {
    if (word(p, "or")) return 1;
    if (word(p, "and")) return 2;
    switch (p->token.type) {
        case ZTOKEN_EQUAL_EQUAL: case ZTOKEN_BANG_EQUAL: return 3;
        case ZTOKEN_LESS: case ZTOKEN_LESS_EQUAL: case ZTOKEN_GREATER: case ZTOKEN_GREATER_EQUAL: return 4;
        case ZTOKEN_PLUS: case ZTOKEN_MINUS: return 5;
        case ZTOKEN_STAR: case ZTOKEN_SLASH: case ZTOKEN_PERCENT: return 6;
        default: return 0;
    }
}
static ZKExpr *binary(ZKParser *p, int minimum) {
    ZKExpr *left = unary(p);
    int priority;
    while (!p->failed && (priority = precedence(p)) >= minimum) {
        ZKExpr *operation = expr(p, ZK_EXPR_BINARY, location(p));
        if (operation == NULL) break;
        operation->text = copy(p, p->token.start, p->token.length);
        operation->left = left;
        next(p);
        operation->right = binary(p, priority + 1);
        left = operation;
    }
    if (p->failed) { free_expr(left); return NULL; }
    return left;
}
static ZKExpr *expression(ZKParser *p) { return binary(p, 1); }

static ZKStmt *block(ZKParser *p);
static ZKStmt *statement(ZKParser *p) {
    ZKStmt *result = (ZKStmt *)calloc(1, sizeof(*result));
    ZKType type = token_type(p);
    if (result == NULL) { fail(p, location(p), "out of memory parsing kernel statement"); return NULL; }
    if (++p->node_count > ZK_MAX_DECLARATIONS * 16u) {
        free(result); fail(p, location(p), "kernel source has too many syntax nodes"); return NULL;
    }
    result->location = location(p);
    if (type != ZK_TYPE_INVALID) {
        next(p);
        result->kind = ZK_STMT_DECLARE;
        result->declared_type = type;
        result->name = name(p);
        if (take(p, ZTOKEN_EQUAL)) result->expression = expression(p);
        need(p, ZTOKEN_COLON, "':' after scalar declaration");
    } else if (take_word(p, "if")) {
        result->kind = ZK_STMT_IF;
        if (need(p, ZTOKEN_LEFT_BRACKET, "'[' after if")) result->expression = expression(p);
        need(p, ZTOKEN_RIGHT_BRACKET, "']' after condition");
        result->body = block(p);
        if (take_word(p, "else")) {
            result->has_else = 1;
            if (word(p, "if")) {
                if (enter(p)) { result->else_body = statement(p); p->depth--; }
            } else result->else_body = block(p);
        }
    } else if (take_word(p, "loop")) {
        if (take(p, ZTOKEN_DOT)) {
            result->kind = ZK_STMT_BREAK;
            need_word(p, "end");
            need(p, ZTOKEN_COLON, "':' after loop.end");
        } else {
            result->kind = ZK_STMT_LOOP;
            result->body = block(p);
        }
    } else if (take_word(p, "continue")) {
        result->kind = ZK_STMT_CONTINUE;
        need(p, ZTOKEN_COLON, "':' after continue");
    } else if (take_word(p, "feed")) {
        result->kind = ZK_STMT_RETURN;
        if (take(p, ZTOKEN_LEFT_PAREN)) {
            result->expression = expression(p);
            need(p, ZTOKEN_RIGHT_PAREN, "')' after feed value");
        }
        need(p, ZTOKEN_COLON, "':' after feed");
    } else if (p->token.type == ZTOKEN_LEFT_PAREN) {
        result->kind = ZK_STMT_BLOCK;
        result->body = block(p);
    } else if (word(p, "number") || word(p, "text") || word(p, "object") ||
               word(p, "JSON") || word(p, "import") || word(p, "horde") ||
               word(p, "Print") || word(p, "wait") || word(p, "delay")) {
        fail(p, location(p), "'%.*s' is unsupported in the freestanding kernel profile; use fixed-width types and Kernel intrinsics",
             (int)p->token.length, p->token.start);
    } else {
        ZKExpr *value = expression(p);
        if (take(p, ZTOKEN_EQUAL)) {
            result->kind = ZK_STMT_ASSIGN;
            result->target = value;
            result->expression = expression(p);
        } else {
            result->kind = ZK_STMT_EXPRESSION;
            result->expression = value;
        }
        need(p, ZTOKEN_COLON, "':' after kernel statement");
    }
    if (p->failed) { free_statements(result); return NULL; }
    return result;
}
static ZKStmt *block(ZKParser *p) {
    ZKStmt *head = NULL, **tail = &head;
    if (p->failed || !enter(p)) return NULL;
    if (need(p, ZTOKEN_LEFT_PAREN, "'(' before kernel block")) {
        while (!p->failed && p->token.type != ZTOKEN_RIGHT_PAREN && p->token.type != ZTOKEN_EOF) {
            ZKStmt *item = statement(p);
            if (item == NULL) break;
            *tail = item;
            tail = &item->next;
        }
        need(p, ZTOKEN_RIGHT_PAREN, "')' after kernel block");
    }
    p->depth--;
    if (p->failed) { free_statements(head); return NULL; }
    return head;
}

static int visibility(ZKParser *p, int fallback) {
    if (take_word(p, "noticed")) return 1;
    if (take_word(p, "silent")) return 0;
    return fallback;
}
static size_t layout_number(ZKParser *p, int allow_zero) {
    ZSharpToken token = p->token;
    char *end;
    int hex = token.length > 2 && token.start[0] == '0' &&
        (token.start[1] == 'x' || token.start[1] == 'X');
    if (!need(p, ZTOKEN_NUMBER, "an integer layout constant")) return 0;
    unsigned long long value = strtoull(token.start, &end, hex ? 16 : 10);
    if (end != token.start + token.length || value > UINT32_MAX || (!value && !allow_zero)) {
        fail(p, location(p), "invalid or oversized kernel layout constant");
        return 0;
    }
    return (size_t)value;
}

static void record_declaration(ZKParser *p, size_t room, ZKLocation at) {
    ZKRecord *r = append(p, (void **)&p->program->records, &p->program->record_count, sizeof(*r));
    if (!r) return;
    r->room_index = room;
    r->location = at;
    r->name = name(p);
    if (!need(p, ZTOKEN_LEFT_BRACKET, "'[' after record name")) return;
    if (p->token.type != ZTOKEN_RIGHT_BRACKET) do {
        if (!r->packed && take_word(p, "packed")) r->packed = 1;
        else if (!r->alignment && take_word(p, "align")) {
            if (need(p, ZTOKEN_EQUAL, "'=' after align")) r->alignment = layout_number(p, 0);
        } else if (!r->size && take_word(p, "size")) {
            if (need(p, ZTOKEN_EQUAL, "'=' after size")) r->size = layout_number(p, 0);
        } else { fail(p, location(p), "unknown or repeated record option"); return; }
    } while (!p->failed && take(p, ZTOKEN_COMMA));
    if (!need(p, ZTOKEN_RIGHT_BRACKET, "']' after record options") ||
        !need(p, ZTOKEN_LEFT_PAREN, "'(' before record fields")) return;
    while (!p->failed && p->token.type != ZTOKEN_RIGHT_PAREN) {
        ZKField *field = append(p, (void **)&r->fields, &r->field_count, sizeof(*field));
        if (!field) return;
        field->location = location(p);
        field->type = token_type(p);
        if (field->type == ZK_TYPE_INVALID) {
            fail(p, field->location, "record field needs a fixed-width scalar type"); return;
        }
        next(p);
        field->name = name(p);
        field->count = 1;
        if (take(p, ZTOKEN_LEFT_BRACKET)) {
            field->count = layout_number(p, 0);
            if (!need(p, ZTOKEN_RIGHT_BRACKET, "']' after fixed array length")) return;
        }
        if (take_word(p, "at")) {
            field->has_offset = 1;
            field->offset = layout_number(p, 1);
        }
        if (!need(p, ZTOKEN_COLON, "':' after kernel record field")) return;
    }
    need(p, ZTOKEN_RIGHT_PAREN, "')' after kernel record fields");
}

static void storage_declaration(ZKParser *p, size_t room, ZKLocation at) {
    ZKStorage *s = append(p, (void **)&p->program->storage, &p->program->storage_count, sizeof(*s));
    if (!s) return;
    s->room_index = room;
    s->location = at;
    s->name = name(p);
    if (!need(p, ZTOKEN_LEFT_BRACKET, "'[' after storage name")) return;
    s->element = name(p);
    if (!need(p, ZTOKEN_COMMA, "',' before storage length")) return;
    s->count = layout_number(p, 0);
    if (take(p, ZTOKEN_COMMA) && need_word(p, "align") && need(p, ZTOKEN_EQUAL, "'=' after align"))
        s->alignment = layout_number(p, 0);
    if (need(p, ZTOKEN_RIGHT_BRACKET, "']' after storage length"))
        need(p, ZTOKEN_COLON, "':' after storage declaration");
}

static void member(ZKParser *p, size_t room_index) {
    ZKLocation start = location(p);
    if (take_word(p, "record")) { record_declaration(p, room_index, start); return; }
    if (take_word(p, "storage")) { storage_declaration(p, room_index, start); return; }
    int is_public = visibility(p, p->program->rooms[room_index].is_public);
    ZKLocation at = location(p);
    int brain = take_word(p, "brain");
    ZKType type = brain ? ZK_TYPE_VOID : token_type(p);
    char *identifier;
    if (type == ZK_TYPE_INVALID) {
        fail(p, at, "unsupported kernel member type; expected brain or a fixed-width scalar (host imports/objects are unavailable)");
        return;
    }
    if (!brain) next(p);
    identifier = name(p);
    if (identifier == NULL) return;
    if (take(p, ZTOKEN_LEFT_BRACKET)) {
        ZKFunction *function = (ZKFunction *)append(p, (void **)&p->program->functions,
                                &p->program->function_count, sizeof(*function));
        if (function == NULL) { free(identifier); return; }
        function->location = at;
        function->room_index = room_index;
        function->is_public = is_public;
        function->return_type = type;
        function->name = identifier;
        if (p->token.type != ZTOKEN_RIGHT_BRACKET) do {
            ZKParameter *parameter;
            parameter = (ZKParameter *)append(p, (void **)&function->parameters,
                                        &function->parameter_count, sizeof(*parameter));
            if (parameter == NULL) break;
            parameter->location = location(p);
            parameter->type = ZK_TYPE_USIZE;
            if (take_word(p, "buffer")) {
                parameter->kind = ZK_BUFFER;
            } else if (take_word(p, "out")) {
                parameter->kind = ZK_OUT;
                if (!need(p, ZTOKEN_LEFT_BRACKET, "'[' after out")) break;
                parameter->pointee = token_type(p);
                if (parameter->pointee == ZK_TYPE_INVALID) {
                    fail(p, location(p), "out requires a fixed-width scalar type"); break;
                }
                next(p);
                if (!need(p, ZTOKEN_RIGHT_BRACKET, "']' after out type")) break;
            } else if (take_word(p, "callback")) {
                parameter->kind = ZK_CALLBACK;
                if (!need(p, ZTOKEN_LEFT_BRACKET, "'[' after callback")) break;
                parameter->callback = callback_target(p);
                if (!need(p, ZTOKEN_RIGHT_BRACKET, "']' after callback target")) break;
            } else {
                parameter->type = token_type(p);
                if (parameter->type == ZK_TYPE_INVALID) {
                    fail(p, location(p), "expected a fixed-width kernel parameter type"); break;
                }
                next(p);
            }
            parameter->name = name(p);
        } while (!p->failed && take(p, ZTOKEN_COMMA));
        need(p, ZTOKEN_RIGHT_BRACKET, "']' after kernel parameters");
        if (word(p, "import") || word(p, "export")) {
            function->imported = word(p, "import");
            next(p);
            if (!need(p, ZTOKEN_LEFT_BRACKET, "'[' before native symbol")) return;
            function->symbol = name(p);
            if (!need(p, ZTOKEN_RIGHT_BRACKET, "']' after native symbol")) return;
            if (function->imported) {
                need(p, ZTOKEN_COLON, "':' after kernel import");
                return;
            }
        }
        function->body = block(p);
    } else {
        ZKGlobal *global;
        if (brain) { free(identifier); fail(p, at, "a brain must declare '[parameters]' and a body"); return; }
        global = (ZKGlobal *)append(p, (void **)&p->program->globals,
                                  &p->program->global_count, sizeof(*global));
        if (global == NULL) { free(identifier); return; }
        global->location = at;
        global->room_index = room_index;
        global->is_public = is_public;
        global->type = type;
        global->name = identifier;
        if (take(p, ZTOKEN_EQUAL)) global->initializer = expression(p);
        need(p, ZTOKEN_COLON, "':' after kernel global");
    }
}
static void room(ZKParser *p) {
    ZKLocation at = location(p);
    int is_public = visibility(p, 1);
    ZKRoom *item;
    size_t index = p->program->room_count;
    if (!need_word(p, "room")) return;
    item = (ZKRoom *)append(p, (void **)&p->program->rooms, &p->program->room_count, sizeof(*item));
    if (item == NULL) return;
    item->location = at;
    item->is_public = is_public;
    item->name = name(p);
    if (!need(p, ZTOKEN_LEFT_BRACKET, "'[' after kernel room name") ||
        !need(p, ZTOKEN_RIGHT_BRACKET, "']' after kernel room options") ||
        !need(p, ZTOKEN_LEFT_PAREN, "'(' before kernel room body")) return;
    while (!p->failed && p->token.type != ZTOKEN_RIGHT_PAREN && p->token.type != ZTOKEN_EOF)
        member(p, index);
    need(p, ZTOKEN_RIGHT_PAREN, "')' after kernel room");
}

int zsharp_kernel_parse(const ZSharpKernelSource *sources, size_t source_count,
                         ZKProgram *program, ZSharpDiagnostic *diagnostic) {
    ZKParser p = {0};
    if (program == NULL || sources == NULL || source_count == 0 || source_count > ZK_MAX_SOURCES) {
        if (diagnostic != NULL) {
            diagnostic->line = diagnostic->column = 1;
            snprintf(diagnostic->message, sizeof(diagnostic->message), "kernel parser requires 1..%u complete source modules", ZK_MAX_SOURCES);
        }
        return 0;
    }
    program->sources = sources;
    program->source_count = source_count;
    p.program = program;
    p.diagnostic = diagnostic;
    if (diagnostic != NULL) memset(diagnostic, 0, sizeof(*diagnostic));
    for (size_t i = 0; i < source_count && !p.failed; i++) {
        p.source_index = i;
        if (sources[i].source == NULL || sources[i].source_name == NULL || sources[i].module_name == NULL) {
            fail(&p, (ZKLocation){i, 1, 1}, "incomplete kernel source descriptor"); break;
        }
        zsharp_lexer_init(&p.lexer, sources[i].source);
        next(&p);
        if (!need_word(&p, "zsharp") || !need(&p, ZTOKEN_EQUAL, "'=' after zsharp") ||
            !need_word(&p, "type") || !need(&p, ZTOKEN_DOT, "'.' after type")) break;
        if (!take_word(&p, "script")) {
            fail(&p, location(&p), "executable kernel sources require 'zsharp = type.script'; keep 'type.kernel' configuration in Kernel.zkern");
            break;
        }
        while (!p.failed && p.token.type != ZTOKEN_EOF) room(&p);
    }
    if (!p.failed && program->room_count == 0)
        fail(&p, (ZKLocation){0, 1, 1}, "kernel source must declare at least one room");
    return !p.failed;
}

static void free_expr(ZKExpr *expression) {
    /* Iterating the left spine handles long binary chains without using one
     * native stack frame per operator. Nested right sides are parser-bounded. */
    while (expression != NULL) {
        ZKExpr *left = expression->left;
        free_expr(expression->right);
        for (size_t i = 0; i < expression->argument_count; i++) free_expr(expression->arguments[i]);
        free(expression->arguments);
        free(expression->text);
        free(expression);
        expression = left;
    }
}
static void free_statements(ZKStmt *statement) {
    while (statement != NULL) {
        ZKStmt *next_statement = statement->next;
        free(statement->name);
        free_expr(statement->expression);
        free_expr(statement->target);
        free_statements(statement->body);
        free_statements(statement->else_body);
        free(statement);
        statement = next_statement;
    }
}
void zsharp_kernel_program_free(ZKProgram *program) {
    if (program == NULL) return;
    for (size_t i = 0; i < program->record_count; ++i) {
        ZKRecord *r = &program->records[i];
        for (size_t j = 0; j < r->field_count; ++j) free(r->fields[j].name);
        free(r->fields);
        free(r->name);
    }
    for (size_t i = 0; i < program->storage_count; ++i) {
        free(program->storage[i].name);
        free(program->storage[i].element);
    }
    free(program->storage);
    free(program->records);
    for (size_t i = 0; i < program->room_count; i++) free(program->rooms[i].name);
    for (size_t i = 0; i < program->function_count; i++) {
        ZKFunction *function = &program->functions[i];
        free(function->name);
        free(function->symbol);
        for (size_t j = 0; j < function->parameter_count; j++) {
            free(function->parameters[j].name);
            free(function->parameters[j].callback);
        }
        free(function->parameters);
        free_statements(function->body);
    }
    for (size_t i = 0; i < program->global_count; i++) {
        free(program->globals[i].name);
        free_expr(program->globals[i].initializer);
    }
    free(program->rooms);
    free(program->functions);
    free(program->globals);
    memset(program, 0, sizeof(*program));
}
