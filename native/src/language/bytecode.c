#define _CRT_SECURE_NO_WARNINGS

#include "bytecode.h"
#include "interop/rype_module.h"
#include "web/web_ops.h"
#include "zsharp.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const unsigned char BYTECODE_MAGIC[4] = {'Z', 'S', 'B', 'C'};
static const unsigned char SOURCE_MAP_MAGIC[4] = {'Z', 'S', 'L', '1'};
static const uint16_t BYTECODE_MAJOR = 0;
static const uint16_t BYTECODE_MINOR = 34;
/* Keep ordinary builds readable by existing ZVMs and game players. */
static const uint16_t BROWSER_JS_MINOR = 35;

int zsharp_browser_js_valid_name(const char *name) {
    if (!name || !*name || strlen(name) > ZSHARP_BROWSER_JS_NAME_LIMIT) return 0;
    const char *start = name;
    for (const char *p = name; ; ++p) {
        if (!*p || *p == '.') {
            size_t length = (size_t)(p - start);
            if (!length || (length == 9 && (!memcmp(start, "__proto__", 9) ||
                                            !memcmp(start, "prototype", 9))) ||
                (length == 11 && !memcmp(start, "constructor", 11))) return 0;
            if (!*p) return 1;
            start = p + 1;
        } else if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                     *p == '_' || *p == '$' || (p != start && *p >= '0' && *p <= '9'))) {
            return 0;
        }
    }
}

int zsharp_room_imports_javascript(const ZSharpRoom *room) {
    if (!room) return 0;
    for (size_t i = 0; i < room->import_count; ++i)
        if (!strcmp(room->imports[i].path, "ZSharp.JavaScript")) return 1;
    return 0;
}

#define MOD_FEED_MAX_OPERANDS (1u + 5u * ZSHARP_MOD_FEED_LIMIT)

static int mod_literal(ZSharpOpCode op) {
    return op == ZOP_PUSH_TEXT || op == ZOP_PUSH_NUMBER ||
           op == ZOP_PUSH_STATUS || op == ZOP_PUSH_NULL;
}

static int mod_label_char(int ch) {
    return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
}

int zsharp_mod_field_matches(const char *left, const char *right) {
    while (*left && mod_label_char(*left) == mod_label_char(*right)) {
        ++left;
        ++right;
    }
    return *left == *right;
}

static int mod_feed_count(const ZSharpInstruction *input, size_t *count) {
    const char *digit = input->operand;
    size_t value = 0;
    if (input->op != ZOP_PUSH_NUMBER || !digit || !*digit) return 0;
    for (; *digit; ++digit) {
        if (*digit < '0' || *digit > '9') return 0;
        value = value * 10 + (size_t)(*digit - '0');
        if (value > ZSHARP_MOD_FEED_LIMIT) return 0;
    }
    *count = value;
    return 1;
}

static int mod_grouped_feed(const ZSharpFunction *function, ZSharpModFeed *grouped,
                            char *error, size_t error_size) {
    const ZSharpInstruction *items = function->instructions;
    size_t end, next = 1;
    int has_group[ZSHARP_MOD_FEED_LIMIT] = {0};
    if (function->instruction_count < 3) goto invalid;
    end = function->instruction_count - 1;
    if (items[end].op != ZOP_MOD_FEED_GROUPED || items[end].argument_count != end ||
        end > MOD_FEED_MAX_OPERANDS || !mod_feed_count(items, &grouped->path_count) ||
        !grouped->path_count || grouped->path_count > end - next) goto invalid;

    for (size_t i = 0; i < grouped->path_count; ++i) {
        const ZSharpInstruction *path = &items[next++];
        if (path->op != ZOP_PUSH_TEXT || !path->operand || !*path->operand) goto invalid;
        for (size_t j = 0; j < i; ++j) {
            if (!zsharp_mod_field_matches(grouped->paths[j], path->operand)) continue;
            snprintf(error, error_size, "duplicate Mod.feed script '%s'", path->operand);
            return 0;
        }
        grouped->paths[i] = path->operand;
    }
    while (next < end) {
        const ZSharpInstruction *path = &items[next++];
        size_t slot = 0, pairs;
        if (path->op != ZOP_PUSH_TEXT || !path->operand || !*path->operand ||
            next == end || !mod_feed_count(&items[next++], &pairs) ||
            pairs > ZSHARP_MOD_FEED_LIMIT - grouped->field_count || pairs > (end - next) / 2)
            goto invalid;
        while (slot < grouped->path_count && strcmp(grouped->paths[slot], path->operand)) ++slot;
        if (slot == grouped->path_count) {
            snprintf(error, error_size, "Mod.feed group script '%s' is not declared in the script list",
                     path->operand);
            return 0;
        }
        if (has_group[slot]) {
            snprintf(error, error_size, "duplicate Mod.feed group for script '%s'", path->operand);
            return 0;
        }
        has_group[slot] = 1;
        for (size_t i = 0; i < pairs; ++i) {
            const ZSharpInstruction *key = &items[next++];
            const ZSharpInstruction *value = &items[next++];
            if (key->op != ZOP_PUSH_TEXT || !key->operand || !*key->operand ||
                !mod_literal(value->op)) goto invalid;
            for (size_t j = 0; j < grouped->field_count; ++j) {
                if (!zsharp_mod_field_matches(grouped->fields[j].name, key->operand)) continue;
                snprintf(error, error_size, "duplicate Mod.feed field '%s'", key->operand);
                return 0;
            }
            grouped->fields[grouped->field_count++] = (ZSharpModField){key->operand, value};
        }
    }
    return 1;

invalid:
    snprintf(error, error_size, "Mod.feed requires a script list and valid named field groups");
    return 0;
}

int zsharp_program_uses_mod_feed(const ZSharpProgram *program) {
    for (size_t r = 0; r < program->room_count; ++r)
        for (size_t f = 0; f < program->rooms[r].function_count; ++f) {
            const ZSharpFunction *function = &program->rooms[r].functions[f];
            for (size_t i = 0; i < function->instruction_count; ++i)
                if (function->instructions[i].op == ZOP_MOD_FEED ||
                    function->instructions[i].op == ZOP_MOD_FEED_GROUPED) return 1;
        }
    return 0;
}

int zsharp_mod_submission(const ZSharpProgram *program, const char *game_id,
    ZSharpModFeed *grouped, const ZSharpFunction **handler, const char **definition,
    char *error, size_t error_size) {
    const ZSharpRoom *room;
    const ZSharpFunction *function;
    const ZSharpInstruction *feed;
    const char *import, *name, *dot;
    size_t length;
    *grouped = (ZSharpModFeed){0};
    if (!program || !game_id || program->script_type != ZSCRIPT_NORMAL ||
        program->has_window || program->room_count != 1) goto bad_room;
    room = &program->rooms[0];
    if (!room->is_mod || (room->parent_name && *room->parent_name) || room->is_horde ||
        room->visibility != ZVISIBILITY_NOTICED ||
        room->variable_count || room->json_schema_count || room->attribute_field_count ||
        room->import_count != 1 || room->function_count != 1) goto bad_room;
    function = &room->functions[0];
    if (!function->is_public || function->is_horde || function->return_type != ZRETURN_VOID ||
        function->parameter_count || !function->instruction_count) goto bad_feed;
    import = room->imports[0].path;
    length = strlen(game_id);
    dot = strchr(import, '.');
    if (!dot || (size_t)(dot - import) != length || strncmp(game_id, import, length)) goto bad_import;
    name = dot + 1;
    if (!*name || name[strspn(name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")])
        goto bad_import;
    feed = &function->instructions[function->instruction_count - 1];
    if (feed->op == ZOP_MOD_FEED_GROUPED) {
        if (!mod_grouped_feed(function, grouped, error, error_size)) return 0;
    } else {
        if (feed->op != ZOP_MOD_FEED || feed->argument_count > ZSHARP_MOD_FEED_LIMIT ||
            feed->argument_count != function->instruction_count - 1)
            goto bad_feed;
        for (size_t i = 0; i < feed->argument_count; ++i)
            if (!mod_literal(function->instructions[i].op)) goto bad_feed;
    }
    if (handler) *handler = function;
    if (definition) *definition = name;
    return 1;
bad_room:
    snprintf(error, error_size, "a mod submission needs one noticed room[Mod], one import and one brain");
    return 0;
bad_feed:
    snprintf(error, error_size, "the mod brain must contain exactly one Mod.feed call with literal arguments");
    return 0;
bad_import:
    snprintf(error, error_size, "the mod must import a definition from its target game");
    return 0;
}

int zsharp_bytecode_check_player_features(const ZSharpProgram *program, int native_calls,
                                          char *error, size_t error_size) {
    for (size_t r = 0; r < program->room_count; ++r) {
        const ZSharpRoom *room = &program->rooms[r];
        /* A function reference can reach RYPE through @callback, even
           when there is no direct @ryp instruction in this room. */
        for (size_t i = 0; i < room->import_count; ++i) {
            if (!strncmp(room->imports[i].path, "ryp:", 4)) {
                snprintf(error, error_size, "RYPE imports are unavailable in this player.");
                return 0;
            }
        }
        for (size_t f = 0; f < room->function_count; ++f) {
            const ZSharpFunction *function = &room->functions[f];
            for (size_t i = 0; i < function->instruction_count; ++i) {
                const ZSharpInstruction *instruction = &function->instructions[i];
                const char *operand = instruction->operand;
                int foreign_call = (instruction->op == ZOP_CALL_QUALIFIED ||
                    instruction->op == ZOP_CALL_QUALIFIED_VALUE) && operand != NULL &&
                    operand[0] == '@' && strcmp(operand, "@callback") != 0;
                int supported_native = foreign_call && native_calls &&
                    (strcmp(operand, "@c") == 0 || strcmp(operand, "@cpp") == 0);
                if ((foreign_call && !supported_native) || instruction->op == ZOP_SYSTEM ||
                    instruction->op == ZOP_WEB ||
                    instruction->op == ZOP_BROWSER_BIND || instruction->op == ZOP_BROWSER_JS ||
                    instruction->op == ZOP_BROWSER_CSS || instruction->op == ZOP_BROWSER_AWAIT_JS) {
                    snprintf(error, error_size,
                             "Module '%s' uses a system, browser, or foreign-language feature unavailable in this player.",
                             program->source_name);
                    return 0;
                }
            }
        }
    }
    return 1;
}

const ZSharpMultiplayerMethod *zsharp_multiplayer_method(int32_t operation) {
    static const ZSharpMultiplayerMethod methods[] = {
        [ZMULTIPLAYER_HOST] = {"host", 1, 2},
        [ZMULTIPLAYER_JOIN] = {"join", 2, 2},
        [ZMULTIPLAYER_SEND] = {"send", 1, 1},
        [ZMULTIPLAYER_RECEIVE] = {"receive", 0, 0},
        [ZMULTIPLAYER_CONNECTED] = {"connected", 0, 0},
        [ZMULTIPLAYER_IS_HOST] = {"isHost", 0, 0},
        [ZMULTIPLAYER_PEER_COUNT] = {"peerCount", 0, 0},
        [ZMULTIPLAYER_SENDER] = {"sender", 0, 0},
        [ZMULTIPLAYER_ERROR] = {"error", 0, 0},
        [ZMULTIPLAYER_CLOSE] = {"close", 0, 0},
        [ZMULTIPLAYER_HOST_ONLINE] = {"hostOnline", 3, 4},
        [ZMULTIPLAYER_JOIN_ONLINE] = {"joinOnline", 4, 4},
        [ZMULTIPLAYER_INVITE_CODE] = {"inviteCode", 0, 0}
    };
    if (operation < ZMULTIPLAYER_HOST ||
        (size_t)operation >= sizeof(methods) / sizeof(methods[0])) return NULL;
    return methods[operation].name ? &methods[operation] : NULL;
}

static int multiplayer_instruction_valid(const ZSharpInstruction *instruction) {
    const ZSharpMultiplayerMethod *method =
        zsharp_multiplayer_method(instruction->number_operand);
    return method != NULL &&
           instruction->argument_count >= method->minimum_arguments &&
           instruction->argument_count <= method->maximum_arguments &&
           instruction->index_operand <= 1;
}

int zsharp_call_target_decode(const char *text, ZSharpInstruction *target,
                             char *storage, size_t storage_size,
                             char *error, size_t error_size) {
    char *parts[66], *cursor, *start;
    size_t count = 0, i;
    int foreign = 0;
    if (text == NULL || *text == '\0' || strlen(text) >= storage_size)
        goto invalid;
    strcpy(storage, text);
    start = storage;
    for (cursor = storage;; cursor++) {
        unsigned char ch = (unsigned char)*cursor;
        if (ch == ':' || ch == '.' || ch == 0) {
            if (cursor == start || count == 66) goto invalid;
            parts[count++] = start;
            if (ch == 0) break;
            *cursor = 0;
            start = cursor + 1;
        } else if (!((ch >= 'a' && ch <= 'z') ||
                     (ch >= 'A' && ch <= 'Z') || ch == '_' ||
                     (cursor != start && ch >= '0' && ch <= '9'))) {
            goto invalid;
        }
    }
    foreign = strcmp(parts[0], "py") == 0 || strcmp(parts[0], "js") == 0 ||
              strcmp(parts[0], "lua") == 0 || strcmp(parts[0], "cpp") == 0 ||
              strcmp(parts[0], "rust") == 0 || strcmp(parts[0], "c") == 0 ||
              strcmp(parts[0], "kt") == 0 || strcmp(parts[0], "cs") == 0 ||
              strcmp(parts[0], "java") == 0 || strcmp(parts[0], "go") == 0 ||
              strcmp(parts[0], "rb") == 0 ||
              (ZSHARP_VERSION_MAJOR >= 2 && strncmp(text, "ryp:", 4) == 0);
    if (foreign) {
        if (count < 3) goto invalid;
        target->operand = strcmp(parts[0], "py") == 0 ? "@py" :
            strcmp(parts[0], "js") == 0 ? "@js" :
            strcmp(parts[0], "lua") == 0 ? "@lua" :
            strcmp(parts[0], "cpp") == 0 ? "@cpp" :
            strcmp(parts[0], "rust") == 0 ? "@rust" :
            strcmp(parts[0], "c") == 0 ? "@c" :
            strcmp(parts[0], "kt") == 0 ? "@kt" :
            strcmp(parts[0], "ryp") == 0 ? "@ryp" :
            strcmp(parts[0], "cs") == 0 ? "@cs" :
            strcmp(parts[0], "java") == 0 ? "@java" :
            strcmp(parts[0], "go") == 0 ? "@go" : "@rb";
        for (i = 1; i + 2 < count; i++)
            parts[i][strlen(parts[i])] = '.';
        target->call_file = parts[1];
        target->call_room = "";
        target->call_function = parts[count - 1];
    } else {
        if (count != 3 && count != 4) goto invalid;
        target->operand = count == 4 ? parts[0] : NULL;
        target->call_file = parts[count - 3];
        target->call_room = parts[count - 2];
        target->call_function = parts[count - 1];
    }
    return 1;
invalid:
    snprintf(error, error_size,
             "invalid callback target '%s': expected File:Room:Function, "
             "Project:File:Room:Function, or LANGUAGE:Path:function",
             text == NULL ? "" : text);
    return 0;
}

static void set_error(char *error, size_t error_size, const char *message) {
    if (error != NULL && error_size > 0) {
        snprintf(error, error_size, "%s", message);
    }
}

char *zsharp_copy_text(const char *text, size_t length) {
    char *copy = (char *)malloc(length + 1);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

void zsharp_program_init(ZSharpProgram *program) {
    memset(program, 0, sizeof(*program));
}

static void free_variable(ZSharpVariable *variable) {
    size_t index;
    size_t argument_index;
    free(variable->name);
    free(variable->number_text);
    free(variable->text_value);
    for (index = 0; index < variable->text_item_count; index++) {
        free(variable->text_items[index]);
    }
    free(variable->text_items);
    for (index = 0; index < variable->number_item_count; index++) {
        free(variable->number_items[index]);
    }
    free(variable->number_items);
    free(variable->array_object_type);
    for (index = 0; index < variable->object_item_count; index++) {
        for (argument_index = 0;
             argument_index <
                 variable->object_items[index].constructor_argument_count;
             argument_index++) {
            free(variable->object_items[index]
                     .constructor_arguments[argument_index].number_text);
            free(variable->object_items[index]
                     .constructor_arguments[argument_index].text_value);
        }
        free(variable->object_items[index].constructor_arguments);
    }
    free(variable->object_items);
    free(variable->object_type);
    for (index = 0; index < variable->constructor_argument_count; index++) {
        free(variable->constructor_arguments[index].number_text);
        free(variable->constructor_arguments[index].text_value);
    }
    free(variable->constructor_arguments);
}

static void free_instruction(ZSharpInstruction *instruction) {
    free(instruction->operand);
    free(instruction->call_file);
    free(instruction->call_room);
    free(instruction->call_function);
    free(instruction->call_outcome);
}

static void free_ui_property(ZSharpUIProperty *property) {
    size_t index;
    free(property->name);
    free(property->text_value);
    for (index = 0; index < property->item_count; index++) {
        free(property->items[index]);
    }
    free(property->items);
}

static void free_window(ZSharpWindow *window) {
    size_t index;
    for (index = 0; index < window->import_count; index++) {
        free(window->imports[index].path);
    }
    free(window->imports);
    for (index = 0; index < window->element_count; index++) {
        ZSharpUIElement *element = &window->elements[index];
        size_t property_index;
        free(element->variant);
        free(element->name);
        for (property_index = 0; property_index < element->property_count;
             property_index++) {
            free_ui_property(&element->properties[property_index]);
        }
        free(element->properties);
    }
    free(window->elements);
    free(window->name);
}

static void free_json_fields(ZSharpJsonField *fields, size_t field_count) {
    size_t index;
    for (index = 0; index < field_count; index++) {
        free(fields[index].name);
        free_json_fields(fields[index].fields, fields[index].field_count);
    }
    free(fields);
}

void zsharp_program_free(ZSharpProgram *program) {
    size_t room_index;
    free(program->project_id);
    free(program->source_name);
    free(program->source_path);
    free_window(&program->window);
    for (room_index = 0; room_index < program->room_count; room_index++) {
        ZSharpRoom *room = &program->rooms[room_index];
        size_t variable_index;
        size_t function_index;
        size_t import_index;
        free(room->name);
        free(room->parent_name);
        free(room->qualified_name);
        for (import_index = 0; import_index < room->import_count;
             import_index++) {
            free(room->imports[import_index].path);
        }
        free(room->imports);
        for (import_index = 0; import_index < room->json_schema_count;
             import_index++) {
            ZSharpJsonSchema *schema = &room->json_schemas[import_index];
            free(schema->name);
            free_json_fields(schema->fields, schema->field_count);
        }
        free(room->json_schemas);
        for (import_index = 0; import_index < room->attribute_field_count; import_index++)
            free(room->attribute_fields[import_index]);
        free(room->attribute_fields);
        for (variable_index = 0; variable_index < room->variable_count;
             variable_index++) {
            free_variable(&room->variables[variable_index]);
        }
        free(room->variables);
        for (function_index = 0; function_index < room->function_count;
             function_index++) {
            ZSharpFunction *function = &room->functions[function_index];
            size_t parameter_index;
            size_t instruction_index;
            free(function->name);
            for (parameter_index = 0;
                 parameter_index < function->parameter_count;
                parameter_index++) {
                free(function->parameters[parameter_index].name);
                free(function->parameters[parameter_index].object_type);
            }
            free(function->parameters);
            for (parameter_index = 0;
                 parameter_index < function->outcome_count;
                 parameter_index++) {
                free(function->outcome_names[parameter_index]);
            }
            free(function->outcome_names);
            for (instruction_index = 0;
                 instruction_index < function->instruction_count;
                 instruction_index++) {
                free_instruction(&function->instructions[instruction_index]);
            }
            free(function->instructions);
            free(function->locations);
        }
        free(room->functions);
    }
    free(program->rooms);
    zsharp_program_init(program);
}

#define ADD_ITEM(owner, field, count, type)                                      \
    do {                                                                         \
        type *resized = (type *)realloc(                                         \
            (owner)->field, ((owner)->count + 1) * sizeof(*(owner)->field));     \
        type *item;                                                              \
        if (resized == NULL) {                                                   \
            return NULL;                                                         \
        }                                                                        \
        (owner)->field = resized;                                                \
        item = &(owner)->field[(owner)->count++];                                \
        memset(item, 0, sizeof(*item));                                          \
        return item;                                                             \
    } while (0)

ZSharpRoom *zsharp_program_add_room(ZSharpProgram *program) {
    ADD_ITEM(program, rooms, room_count, ZSharpRoom);
}

int zsharp_room_has_attribute(const ZSharpRoom *room, const char *key) {
    for (size_t i = 0; i < room->attribute_field_count; i++)
        if (strcmp(room->attribute_fields[i], key) == 0) return 1;
    return 0;
}

ZSharpVariable *zsharp_room_add_variable(ZSharpRoom *room) {
    ADD_ITEM(room, variables, variable_count, ZSharpVariable);
}

ZSharpImport *zsharp_room_add_import(ZSharpRoom *room) {
    ADD_ITEM(room, imports, import_count, ZSharpImport);
}

ZSharpJsonSchema *zsharp_room_add_json_schema(ZSharpRoom *room) {
    ADD_ITEM(room, json_schemas, json_schema_count, ZSharpJsonSchema);
}

ZSharpJsonField *zsharp_json_fields_add_field(ZSharpJsonField **fields,
                                             size_t *field_count) {
    ZSharpJsonField *resized =
        realloc(*fields, (*field_count + 1) * sizeof(**fields));
    ZSharpJsonField *field;
    if (resized == NULL) return NULL;
    *fields = resized;
    field = &resized[(*field_count)++];
    memset(field, 0, sizeof(*field));
    return field;
}

ZSharpFunction *zsharp_room_add_function(ZSharpRoom *room) {
    ADD_ITEM(room, functions, function_count, ZSharpFunction);
}

ZSharpParameter *zsharp_function_add_parameter(ZSharpFunction *function) {
    ADD_ITEM(function, parameters, parameter_count, ZSharpParameter);
}

ZSharpInstruction *zsharp_function_add_instruction(ZSharpFunction *function) {
    ADD_ITEM(function, instructions, instruction_count, ZSharpInstruction);
}

ZSharpSourceLocation *zsharp_function_add_location(ZSharpFunction *function) {
    if (function->location_count == function->location_capacity) {
        if (function->location_capacity > SIZE_MAX / sizeof(*function->locations) / 2)
            return NULL;
        size_t capacity = function->location_capacity ? function->location_capacity * 2 : 8;
        ZSharpSourceLocation *locations = realloc(function->locations,
                                                   capacity * sizeof(*locations));
        if (locations == NULL) return NULL;
        function->locations = locations;
        function->location_capacity = capacity;
    }
    return &function->locations[function->location_count++];
}

const ZSharpSourceLocation *zsharp_function_find_location(
    const ZSharpFunction *function, size_t instruction) {
    size_t first = 0;
    size_t end = function->location_count;
    while (first < end) {
        size_t middle = first + (end - first) / 2;
        if (function->locations[middle].instruction <= instruction) first = middle + 1;
        else end = middle;
    }
    return first == 0 ? NULL : &function->locations[first - 1];
}

ZSharpImport *zsharp_window_add_import(ZSharpWindow *window) {
    ADD_ITEM(window, imports, import_count, ZSharpImport);
}

ZSharpUIElement *zsharp_window_add_element(ZSharpWindow *window) {
    ADD_ITEM(window, elements, element_count, ZSharpUIElement);
}

ZSharpUIProperty *zsharp_ui_element_add_property(ZSharpUIElement *element) {
    ADD_ITEM(element, properties, property_count, ZSharpUIProperty);
}

#undef ADD_ITEM

/* Keep the same bytecode encoding for package memory, cache and file outputs.
   File output hashes in batches while writing, so it never reopens the path. */
typedef struct BytecodeWriter {
    FILE *stream;
    unsigned char *data;
    size_t used, capacity, limit;
    ZSharpSha256 digest;
} BytecodeWriter;

static int flush_bytes(BytecodeWriter *writer) {
    if (writer->used && fwrite(writer->data, 1, writer->used, writer->stream) != writer->used)
        return 0;
    zsharp_sha256_update(&writer->digest, writer->data, writer->used);
    writer->used = 0;
    return 1;
}

static int write_bytes(BytecodeWriter *writer, const void *data, size_t size) {
    if (size > writer->capacity - writer->used) {
        if (writer->stream) {
            if (!flush_bytes(writer)) return 0;
            if (size > writer->capacity) {
                zsharp_sha256_update(&writer->digest, data, size);
                return fwrite(data, 1, size, writer->stream) == size;
            }
        } else {
            if (size > writer->limit - writer->used) return 0;
            size_t capacity = writer->capacity ? writer->capacity : 256;
            while (capacity < writer->used + size && capacity <= writer->limit / 2)
                capacity *= 2;
            if (capacity < writer->used + size || capacity > writer->limit)
                capacity = writer->limit;
            unsigned char *resized = realloc(writer->data, capacity);
            if (!resized) return 0;
            writer->data = resized;
            writer->capacity = capacity;
        }
    }
    if (size) memcpy(writer->data + writer->used, data, size);
    writer->used += size;
    return 1;
}

static int write_u8(BytecodeWriter *file, uint8_t value) {
    return write_bytes(file, &value, 1);
}

static int write_u16(BytecodeWriter *file, uint16_t value) {
    unsigned char bytes[2];
    bytes[0] = (unsigned char)(value & 0xffu);
    bytes[1] = (unsigned char)((value >> 8) & 0xffu);
    return write_bytes(file, bytes, sizeof(bytes));
}

static int write_u32(BytecodeWriter *file, uint32_t value) {
    unsigned char bytes[4];
    bytes[0] = (unsigned char)(value & 0xffu);
    bytes[1] = (unsigned char)((value >> 8) & 0xffu);
    bytes[2] = (unsigned char)((value >> 16) & 0xffu);
    bytes[3] = (unsigned char)((value >> 24) & 0xffu);
    return write_bytes(file, bytes, sizeof(bytes));
}

static int write_string(BytecodeWriter *file, const char *text) {
    size_t length = text == NULL ? 0 : strlen(text);
    return length <= UINT32_MAX && write_u32(file, (uint32_t)length) &&
           (length == 0 || write_bytes(file, text, length));
}

static int write_json_fields(BytecodeWriter *file, const ZSharpJsonField *fields,
                             size_t field_count, size_t depth) {
    size_t index;
    if (field_count > UINT32_MAX ||
        !write_u32(file, (uint32_t)field_count)) return 0;
    for (index = 0; index < field_count; index++) {
        const ZSharpJsonField *field = &fields[index];
        if (!write_string(file, field->name) ||
            !write_u8(file, (uint8_t)(field->type |
                                     (field->optional ? 0x80u : 0u)))) return 0;
        if (field->type == ZVALUE_OBJECT &&
            (depth >= ZSHARP_JSON_SCHEMA_MAX_DEPTH ||
             !write_json_fields(file, field->fields, field->field_count,
                                depth + 1))) return 0;
    }
    return 1;
}

static int write_instruction(BytecodeWriter *file,
                             const ZSharpInstruction *instruction) {
    if (!write_u8(file, (uint8_t)instruction->op)) {
        return 0;
    }
    switch (instruction->op) {
        case ZOP_PUSH_NUMBER:
            return write_string(file, instruction->operand);
        case ZOP_PUSH_STATUS:
            return write_u32(file, (uint32_t)instruction->number_operand);
        case ZOP_PUSH_TEXT:
        case ZOP_BROWSER_JS:
        case ZOP_BROWSER_CSS:
        case ZOP_PUSH_FUNCTION:
        case ZOP_STORE_LOCAL_FUNCTION:
        case ZOP_LOAD_NAME:
        case ZOP_STORE_GLOBAL:
        case ZOP_STORE_LOCAL:
        case ZOP_STORE_LOCAL_TEXT:
        case ZOP_STORE_LOCAL_VALUE:
        case ZOP_STORE_LOCAL_TEXT_ARRAY:
        case ZOP_STORE_LOCAL_STATUS:
        case ZOP_STORE_FIELD:
        case ZOP_GET_MEMBER:
        case ZOP_STORE_NAME:
        case ZOP_SET_MEMBER:
            return write_string(file, instruction->operand);
        case ZOP_LOAD_PATH:
        case ZOP_STORE_PATH:
            return write_string(file, instruction->operand) &&
                   write_u32(file, instruction->argument_count);
        case ZOP_SET_MEMBER_PATH:
            return write_string(file, instruction->operand) &&
                   write_u32(file, instruction->index_operand) &&
                   write_string(file, instruction->call_function);
        case ZOP_CALL_METHOD_PATH:
            return write_string(file, instruction->operand) &&
                   write_u32(file, instruction->index_operand) &&
                   write_string(file, instruction->call_function) &&
                   write_u32(file, instruction->argument_count);
        case ZOP_CALL_LOCAL:
        case ZOP_CALL_METHOD:
        case ZOP_ARRAY_ADD_OBJECT:
            return write_string(file, instruction->operand) &&
                   write_u32(file, instruction->argument_count);
        case ZOP_CALL_QUALIFIED:
        case ZOP_BROWSER_BIND:
        case ZOP_CALL_QUALIFIED_VALUE:
            return write_string(file, instruction->operand) &&
                   write_string(file, instruction->call_file) &&
                   write_string(file, instruction->call_room) &&
                   write_string(file, instruction->call_function) &&
                   write_string(file, instruction->call_outcome) &&
                   write_u32(file, instruction->argument_count);
        case ZOP_JUMP_IF_FALSE:
        case ZOP_JUMP:
            return write_u32(file, instruction->index_operand);
        case ZOP_NAMED_IF_START:
            return write_string(file, instruction->operand) &&
                   write_u32(file, instruction->index_operand);
        case ZOP_UI_SET:
            return write_string(file, instruction->operand) &&
                   write_u32(file, (uint32_t)instruction->number_operand) &&
                   write_u32(file, instruction->index_operand) &&
                   write_string(file, instruction->call_function);
        case ZOP_UI_SET_DYNAMIC:
            return write_u32(file, (uint32_t)instruction->number_operand) &&
                   write_u32(file, instruction->index_operand) &&
                   write_string(file, instruction->call_function);
        case ZOP_UI_SET_VALUE:
            return write_string(file, instruction->operand);
        case ZOP_JSON_LOAD:
        case ZOP_JSON_PARSE:
        case ZOP_LOAD_ATTR:
            return write_string(file, instruction->operand);
        case ZOP_JSON_STRINGIFY:
        case ZOP_DLC_INSTALLED:
        case ZOP_DLC_READ_TEXT:
        case ZOP_MOD_RUN:
            return 1;
        case ZOP_MOD_FEED:
            return instruction->argument_count <= ZSHARP_MOD_FEED_LIMIT &&
                   write_u32(file, instruction->argument_count);
        case ZOP_MOD_FEED_GROUPED:
            return instruction->argument_count <= MOD_FEED_MAX_OPERANDS &&
                   write_u32(file, instruction->argument_count);
        case ZOP_RANDOM:
        case ZOP_MATH:
        case ZOP_REGEX:
        case ZOP_TIME:
            return write_u32(file, (uint32_t)instruction->number_operand) &&
                   write_u32(file, instruction->argument_count);
        case ZOP_BROWSER_AWAIT_JS:
            return ZSHARP_VERSION_MAJOR >= 2 &&
                   zsharp_browser_js_valid_name(instruction->operand) &&
                   instruction->argument_count <= ZSHARP_BROWSER_JS_ARGUMENT_LIMIT &&
                   instruction->index_operand <= 1 &&
                   write_string(file, instruction->operand) &&
                   write_u32(file, instruction->argument_count) &&
                   write_u8(file, (uint8_t)instruction->index_operand);
        case ZOP_WEB:
        case ZOP_NETWORK:
            return write_string(file,instruction->operand) && write_u32(file,(uint32_t)instruction->number_operand) && write_u32(file,instruction->argument_count);
        case ZOP_TRY:
            return write_u32(file, instruction->index_operand) &&
                   write_u32(file, instruction->argument_count) &&
                   write_u32(file, (uint32_t)instruction->number_operand);
        case ZOP_TRY_CATCH:
            return write_string(file, instruction->operand);
        case ZOP_TRY_FINALLY: case ZOP_TRY_END: case ZOP_THROW:
            return 1;
        case ZOP_SYSTEM:
            return write_string(file, instruction->operand) &&
                   write_u32(file, instruction->argument_count);
        case ZOP_MULTIPLAYER:
            return multiplayer_instruction_valid(instruction) &&
                   write_u32(file, (uint32_t)instruction->number_operand) &&
                   write_u32(file, instruction->argument_count) &&
                   write_u8(file, (uint8_t)instruction->index_operand);
        case ZOP_DELAY:
            return write_string(file, instruction->operand);
        case ZOP_SCENE_WATCH:
        case ZOP_SCENE_WAIT:
        case ZOP_ADD:
        case ZOP_SUBTRACT:
        case ZOP_MULTIPLY:
        case ZOP_DIVIDE:
        case ZOP_REMAINDER:
        case ZOP_NOT_EQUAL:
        case ZOP_NOT:
        case ZOP_NEGATE:
        case ZOP_SET_INDEX:
        case ZOP_ARRAY_LENGTH:
        case ZOP_GREATER_EQUAL:
        case ZOP_GREATER:
        case ZOP_AND:
        case ZOP_EQUAL:
        case ZOP_LESS:
        case ZOP_LESS_EQUAL:
        case ZOP_OR:
        case ZOP_GET_INDEX:
        case ZOP_PRINT:
        case ZOP_PRINT_UPDATE:
        case ZOP_APPLICATION_QUIT:
        case ZOP_APPLICATION_QUIT_MODE:
        case ZOP_RETURN_VALUE:
        case ZOP_RETURN_VOID:
        case ZOP_RETURN_IF_FALSE:
        case ZOP_PUSH_NULL:
        case ZOP_FILE_READ:
        case ZOP_FILE_SEARCH_EXTENSION:
        case ZOP_FILE_EXISTS:
        case ZOP_FILE_WRITE:
        case ZOP_FILE_APPEND:
            return 1;
        default:
            return 0;
    }
}

static int write_literal(BytecodeWriter *file, const ZSharpLiteral *literal) {
    if (!write_u8(file, (uint8_t)literal->type)) return 0;
    if (literal->type == ZVALUE_NUMBER) {
        return write_string(file, literal->number_text);
    }
    if (literal->type == ZVALUE_STATUS) {
        return write_u32(file, (uint32_t)literal->number_value);
    }
    if (literal->type == ZVALUE_TEXT) {
        return write_string(file, literal->text_value);
    }
    return 0;
}

static int write_variable(BytecodeWriter *file, const ZSharpVariable *variable) {
    size_t item_index;
    int ok = write_u8(file, (uint8_t)variable->is_public) &&
             write_u8(file, (uint8_t)variable->is_horde) &&
             write_u8(file, (uint8_t)variable->type) &&
             write_string(file, variable->name);
    if (ok && variable->type == ZVALUE_NUMBER) {
        return write_string(file, variable->number_text);
    }
    if (ok && (variable->type == ZVALUE_TEXT || variable->type == ZVALUE_FUNCTION)) {
        return write_string(file, variable->text_value);
    }
    if (ok && variable->type == ZVALUE_STATUS) {
        return write_u8(file, (uint8_t)(variable->number_value != 0));
    }
    if (ok && variable->type == ZVALUE_OBJECT) {
        if (!write_string(file, variable->object_type) ||
            variable->constructor_argument_count > UINT32_MAX ||
            !write_u32(file,
                       (uint32_t)variable->constructor_argument_count)) {
            return 0;
        }
        for (item_index = 0;
             item_index < variable->constructor_argument_count; item_index++) {
            if (!write_literal(file,
                               &variable->constructor_arguments[item_index])) {
                return 0;
            }
        }
        return 1;
    }
    if (ok && variable->type == ZVALUE_TEXT_ARRAY) {
        if (variable->text_item_count > UINT32_MAX ||
            !write_u32(file, (uint32_t)variable->text_item_count)) {
            return 0;
        }
        for (item_index = 0; item_index < variable->text_item_count;
             item_index++) {
            if (!write_string(file, variable->text_items[item_index])) {
                return 0;
            }
        }
        return 1;
    }
    if (ok && variable->type == ZVALUE_NUMBER_ARRAY) {
        if (variable->number_item_count > UINT32_MAX ||
            !write_u32(file, (uint32_t)variable->number_item_count)) {
            return 0;
        }
        for (item_index = 0; item_index < variable->number_item_count;
             item_index++) {
            if (!write_string(file, variable->number_items[item_index])) {
                return 0;
            }
        }
        return 1;
    }
    if (!ok || variable->type != ZVALUE_OBJECT_ARRAY ||
        !write_string(file, variable->array_object_type) ||
        variable->object_item_count > UINT32_MAX ||
        !write_u32(file, (uint32_t)variable->object_item_count)) return 0;
    for (item_index = 0; item_index < variable->object_item_count;
         item_index++) {
        const ZSharpObjectArrayItem *item = &variable->object_items[item_index];
        size_t argument_index;
        if (item->constructor_argument_count > UINT32_MAX ||
            !write_u32(file,
                       (uint32_t)item->constructor_argument_count)) return 0;
        for (argument_index = 0;
             argument_index < item->constructor_argument_count;
             argument_index++) {
            if (!write_literal(file,
                               &item->constructor_arguments[argument_index])) {
                return 0;
            }
        }
    }
    return 1;
}

static int write_ui_property(BytecodeWriter *file,
                             const ZSharpUIProperty *property) {
    size_t index;
    if (!write_string(file, property->name) ||
        !write_u8(file, (uint8_t)property->type)) return 0;
    switch (property->type) {
        case ZUI_PROPERTY_TEXT:
        case ZUI_PROPERTY_COLOR:
        case ZUI_PROPERTY_IDENTIFIER:
        case ZUI_PROPERTY_CALLBACK:
            return write_string(file, property->text_value);
        case ZUI_PROPERTY_STATUS:
            return write_u8(file, (uint8_t)(property->status_value != 0));
        case ZUI_PROPERTY_MEASUREMENT:
            return write_string(file, property->text_value) &&
                   write_u8(file, (uint8_t)property->unit);
        case ZUI_PROPERTY_IDENTIFIER_ARRAY:
        case ZUI_PROPERTY_TEXT_ARRAY:
            if (property->item_count > UINT32_MAX ||
                !write_u32(file, (uint32_t)property->item_count)) return 0;
            for (index = 0; index < property->item_count; index++) {
                if (!write_string(file, property->items[index])) return 0;
            }
            return 1;
        case ZUI_PROPERTY_EMPTY_ARRAY:
            return 1;
        default:
            return 0;
    }
}

static int write_window(BytecodeWriter *file, const ZSharpWindow *window) {
    size_t import_index;
    size_t element_index;
    if (!write_u8(file, (uint8_t)(window->is_public != 0)) ||
        !write_string(file, window->name) ||
        window->import_count > UINT32_MAX ||
        !write_u32(file, (uint32_t)window->import_count)) return 0;
    for (import_index = 0; import_index < window->import_count;
         import_index++) {
        if (!write_string(file, window->imports[import_index].path) ||
            !write_u32(file, window->imports[import_index].part_count)) {
            return 0;
        }
    }
    if (window->element_count > UINT32_MAX ||
        !write_u32(file, (uint32_t)window->element_count)) return 0;
    for (element_index = 0; element_index < window->element_count;
         element_index++) {
        const ZSharpUIElement *element = &window->elements[element_index];
        size_t property_index;
        if (!write_u8(file, (uint8_t)(element->is_public != 0)) ||
            !write_u8(file, (uint8_t)element->type) ||
            !write_string(file, element->variant) ||
            !write_string(file, element->name) ||
            element->property_count > UINT32_MAX ||
            !write_u32(file, (uint32_t)element->property_count)) return 0;
        for (property_index = 0; property_index < element->property_count;
             property_index++) {
            if (!write_ui_property(file,
                                   &element->properties[property_index])) {
                return 0;
            }
        }
    }
    return 1;
}

static int write_source_map(BytecodeWriter *file, const ZSharpProgram *program) {
    if (!write_bytes(file, SOURCE_MAP_MAGIC, sizeof(SOURCE_MAP_MAGIC)) ||
        !write_string(file, program->source_path)) return 0;
    for (size_t r = 0; r < program->room_count; ++r) {
        const ZSharpRoom *room = &program->rooms[r];
        for (size_t f = 0; f < room->function_count; ++f) {
            const ZSharpFunction *function = &room->functions[f];
            if (function->location_count > function->instruction_count ||
                !write_u32(file, function->source_line) ||
                !write_u32(file, (uint32_t)function->location_count)) return 0;
            for (size_t i = 0; i < function->location_count; ++i) {
                const ZSharpSourceLocation *location = &function->locations[i];
                if (!write_u32(file, location->instruction) ||
                    !write_u32(file, location->line) ||
                    !write_u32(file, location->column)) return 0;
            }
        }
    }
    return 1;
}

static int encode_program(BytecodeWriter *file, const ZSharpProgram *program,
                          const char *project_id, unsigned char *project_identity,
                          unsigned char *build_hash) {
    unsigned char identity[ZSHARP_SHA256_SIZE], hash[ZSHARP_SHA256_SIZE];
    unsigned char empty_hash[ZSHARP_SHA256_SIZE] = {0};
    size_t hash_offset, room_index;
    int ok;
    uint16_t minor = BYTECODE_MINOR;
    for (room_index = 0; room_index < program->room_count; ++room_index) {
        if (zsharp_room_imports_javascript(&program->rooms[room_index])) {
            if (ZSHARP_VERSION_MAJOR < 2) return 0;
            minor = BROWSER_JS_MINOR;
            break;
        }
    }
    zsharp_project_identity(project_id, identity);
    zsharp_sha256_init(&file->digest);
    ok = write_bytes(file, BYTECODE_MAGIC, sizeof(BYTECODE_MAGIC)) &&
         write_u16(file, BYTECODE_MAJOR) && write_u16(file, minor) &&
         write_string(file, project_id) &&
         write_bytes(file, identity, sizeof(identity));
    if (!ok) return 0;
    /* The embedded digest excludes its own field. */
    if (file->stream) {
        if (!flush_bytes(file)) return 0;
        long offset = ftell(file->stream);
        if (offset < 0 || fwrite(empty_hash, 1, sizeof(hash), file->stream) != sizeof(hash))
            return 0;
        hash_offset = (size_t)offset;
    } else {
        hash_offset = file->used;
        if (!write_bytes(file, empty_hash, sizeof(hash))) return 0;
    }
    ok = write_string(file, program->source_name) &&
         write_u8(file, (uint8_t)program->script_type) &&
         write_u8(file, (uint8_t)(program->has_window != 0));
    if (ok && program->has_window) {
        ok = write_window(file, &program->window);
    }
    ok = ok &&
         program->room_count <= UINT32_MAX &&
         write_u32(file, (uint32_t)program->room_count);
    for (room_index = 0; ok && room_index < program->room_count; room_index++) {
        const ZSharpRoom *room = &program->rooms[room_index];
        int javascript = minor == BROWSER_JS_MINOR && zsharp_room_imports_javascript(room);
        size_t import_index;
        size_t variable_index;
        size_t function_index;
        ok = write_u8(file, (uint8_t)room->visibility) &&
             write_u8(file, (uint8_t)((room->is_horde != 0) |
                                     (room->attribute_field_count != 0 ? 2 : 0) |
                                     (room->is_mod ? 4 : 0))) &&
             write_string(file, room->name) &&
             write_string(file, room->parent_name) &&
             write_string(file, room->qualified_name) &&
             room->import_count <= UINT32_MAX &&
             write_u32(file, (uint32_t)room->import_count);
        for (import_index = 0; ok && import_index < room->import_count;
             import_index++) {
            ok = write_string(file, room->imports[import_index].path) &&
                 write_u32(file, room->imports[import_index].part_count);
        }
        ok = ok && room->json_schema_count <= UINT32_MAX &&
             write_u32(file, (uint32_t)room->json_schema_count);
        for (import_index = 0;
             ok && import_index < room->json_schema_count; import_index++) {
            const ZSharpJsonSchema *schema =
                &room->json_schemas[import_index];
            ok = write_u8(file, (uint8_t)(schema->is_public != 0)) &&
                 write_string(file, schema->name) &&
                 write_json_fields(file, schema->fields, schema->field_count,
                                   0);
        }
        if (ok && room->attribute_field_count != 0) {
            ok = room->attribute_field_count <= ZSHARP_ATTR_MAX_FIELDS &&
                 write_u32(file, (uint32_t)room->attribute_field_count);
            for (import_index = 0; ok && import_index < room->attribute_field_count; import_index++)
                ok = write_string(file, room->attribute_fields[import_index]);
        }
        ok = ok &&
             room->variable_count <= UINT32_MAX &&
             write_u32(file, (uint32_t)room->variable_count);
        for (variable_index = 0; ok && variable_index < room->variable_count;
             variable_index++) {
            ok = write_variable(file, &room->variables[variable_index]);
        }
        ok = ok && room->function_count <= UINT32_MAX &&
             write_u32(file, (uint32_t)room->function_count);
        for (function_index = 0;
             ok && function_index < room->function_count; function_index++) {
            const ZSharpFunction *function = &room->functions[function_index];
            size_t parameter_index;
            size_t instruction_index;
            ok = write_u8(file, (uint8_t)function->is_public) &&
                 write_u8(file, (uint8_t)function->is_horde) &&
                 write_u8(file, (uint8_t)function->disable_auto_run) &&
                 write_u8(file, (uint8_t)function->return_type) &&
                 write_string(file, function->name) &&
                 function->parameter_count <= UINT32_MAX &&
                 write_u32(file, (uint32_t)function->parameter_count);
            for (parameter_index = 0;
                 ok && parameter_index < function->parameter_count;
                 parameter_index++) {
                ok = write_u8(file,
                              (uint8_t)function->parameters[parameter_index].type) &&
                     write_string(file,
                                  function->parameters[parameter_index].name);
                if (ok && function->parameters[parameter_index].type ==
                              ZVALUE_OBJECT) {
                    ok = write_string(
                        file,
                        function->parameters[parameter_index].object_type);
                }
            }
            ok = ok && function->outcome_count <= UINT32_MAX &&
                 write_u32(file, (uint32_t)function->outcome_count);
            for (parameter_index = 0;
                 ok && parameter_index < function->outcome_count;
                 parameter_index++) {
                ok = write_string(file,
                                  function->outcome_names[parameter_index]);
            }
            ok = ok && function->instruction_count <= UINT32_MAX &&
                 write_u32(file, (uint32_t)function->instruction_count);
            for (instruction_index = 0;
                 ok && instruction_index < function->instruction_count;
                 instruction_index++) {
                const ZSharpInstruction *instruction = &function->instructions[instruction_index];
                ok = (instruction->op != ZOP_BROWSER_AWAIT_JS || javascript) &&
                     write_instruction(file, instruction);
            }
        }
    }
    if (!ok || !write_source_map(file, program)) return 0;
    if (file->stream) {
        if (!flush_bytes(file)) return 0;
    } else {
        size_t body = hash_offset + sizeof(hash);
        zsharp_sha256_update(&file->digest, file->data, hash_offset);
        zsharp_sha256_update(&file->digest, file->data + body, file->used - body);
    }
    zsharp_sha256_final(&file->digest, hash);
    if (file->stream) {
        if (fseek(file->stream, (long)hash_offset, SEEK_SET) != 0 ||
            fwrite(hash, 1, sizeof(hash), file->stream) != sizeof(hash)) return 0;
    } else {
        memcpy(file->data + hash_offset, hash, sizeof(hash));
    }
    if (project_identity) memcpy(project_identity, identity, sizeof(identity));
    if (build_hash) memcpy(build_hash, hash, sizeof(hash));
    return 1;
}

static int stream_program(FILE *output, const ZSharpProgram *program, const char *project_id,
                          unsigned char *project_identity, unsigned char *build_hash) {
    unsigned char buffer[8192];
    BytecodeWriter writer = {.stream = output, .data = buffer, .capacity = sizeof(buffer)};
    return encode_program(&writer, program, project_id, project_identity, build_hash);
}

int zsharp_bytecode_write_stream(FILE *output, const ZSharpProgram *program,
                                  const char *project_id, char *error, size_t error_size) {
    if (output && stream_program(output, program, project_id, NULL, NULL)) return 1;
    set_error(error, error_size, "failed while writing Z# bytecode");
    return 0;
}

int zsharp_bytecode_write(
    const char *path, const ZSharpProgram *program, const char *project_id,
    unsigned char project_identity[ZSHARP_SHA256_SIZE],
    unsigned char build_hash[ZSHARP_SHA256_SIZE], char *error,
    size_t error_size) {
    FILE *file = fopen(path, "wb");
    if (!file) {
        set_error(error, error_size, "could not open the bytecode output file");
        return 0;
    }
    int ok = stream_program(file, program, project_id, project_identity, build_hash);
    if (fclose(file) != 0) ok = 0;
    if (!ok) set_error(error, error_size, "failed while writing Z# bytecode");
    return ok;
}

int zsharp_bytecode_encode(const ZSharpProgram *program, const char *project_id,
                           size_t limit, unsigned char **data, size_t *length) {
    BytecodeWriter writer = {.limit = limit};
    *data = NULL;
    *length = 0;
    if (!encode_program(&writer, program, project_id, NULL, NULL)) {
        free(writer.data);
        return 0;
    }
    if (writer.capacity != writer.used) {
        unsigned char *trimmed = realloc(writer.data, writer.used);
        if (!trimmed) {
            free(writer.data);
            return 0;
        }
        writer.data = trimmed;
    }
    *data = writer.data;
    *length = writer.used;
    return 1;
}

/* A small cache entry fits in a single read. Verify and decode that same
   snapshot, with a streaming fallback for large files and header probes. */
typedef struct BytecodeReader {
    FILE *stream;
    const unsigned char *data;
    size_t size, position;
} BytecodeReader;

static int read_bytes(BytecodeReader *file, void *data, size_t size) {
    if (!file->data) return fread(data, 1, size, file->stream) == size;
    if (size > file->size - file->position) return 0;
    if (size) memcpy(data, file->data + file->position, size);
    file->position += size;
    return 1;
}

static int reader_at_end(BytecodeReader *file) {
    if (file->data) return file->position == file->size;
    return fgetc(file->stream) == EOF && !ferror(file->stream);
}

static int read_u8(BytecodeReader *file, uint8_t *value) {
    return read_bytes(file, value, 1);
}

static int read_u16(BytecodeReader *file, uint16_t *value) {
    unsigned char bytes[2];
    if (!read_bytes(file, bytes, sizeof(bytes))) {
        return 0;
    }
    *value = (uint16_t)((uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8));
    return 1;
}

static int read_u32(BytecodeReader *file, uint32_t *value) {
    unsigned char bytes[4];
    if (!read_bytes(file, bytes, sizeof(bytes))) {
        return 0;
    }
    *value = (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
             ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
    return 1;
}

static int read_string(BytecodeReader *file, char **text) {
    uint32_t length = 0;
    char *value;
    if (!read_u32(file, &length) || length > (16u * 1024u * 1024u)) {
        return 0;
    }
    value = (char *)malloc((size_t)length + 1);
    if (value == NULL) {
        return 0;
    }
    if (length > 0 && !read_bytes(file, value, length)) {
        free(value);
        return 0;
    }
    value[length] = '\0';
    *text = value;
    return 1;
}

/* 0.34 readers from Beta 1 verified these bytes without decoding them. */
static int read_source_map(BytecodeReader *file, ZSharpProgram *program) {
    unsigned char magic[sizeof(SOURCE_MAP_MAGIC)];
    if (!read_bytes(file, magic, 1))
        return file->data ? file->position == file->size : !ferror(file->stream);
    if (!read_bytes(file, magic + 1, sizeof(magic) - 1) ||
        memcmp(magic, SOURCE_MAP_MAGIC, sizeof(magic)) != 0 ||
        !read_string(file, &program->source_path)) return 0;
    for (unsigned char *cursor = (unsigned char *)program->source_path; *cursor; ++cursor)
        if (*cursor < ' ' || *cursor == 127) *cursor = '?';
    for (size_t r = 0; r < program->room_count; ++r) {
        ZSharpRoom *room = &program->rooms[r];
        for (size_t f = 0; f < room->function_count; ++f) {
            ZSharpFunction *function = &room->functions[f];
            uint32_t count;
            if (!read_u32(file, &function->source_line) ||
                !read_u32(file, &count) || count > function->instruction_count) return 0;
            if (count != 0) {
                function->locations = calloc(count, sizeof(*function->locations));
                if (function->locations == NULL) return 0;
            }
            function->location_count = count;
            function->location_capacity = count;
            for (size_t i = 0; i < count; ++i) {
                ZSharpSourceLocation *location = &function->locations[i];
                if (!read_u32(file, &location->instruction) ||
                    !read_u32(file, &location->line) ||
                    !read_u32(file, &location->column) ||
                    location->instruction >= function->instruction_count ||
                    location->line == 0 || location->column == 0 ||
                    (i != 0 && location->instruction <= function->locations[i - 1].instruction))
                    return 0;
            }
        }
    }
    return reader_at_end(file);
}

static int read_json_fields(BytecodeReader *file, ZSharpJsonField **fields,
                            size_t *field_count, size_t depth, uint16_t minor) {
    uint32_t count, index;
    if (!read_u32(file, &count) || count > 1000000u) return 0;
    for (index = 0; index < count; index++) {
        ZSharpJsonField *field = zsharp_json_fields_add_field(fields,
                                                         field_count);
        uint8_t type;
        if (field == NULL || !read_string(file, &field->name) ||
            !read_u8(file, &type)) return 0;
        field->optional = (type & 0x80u) != 0;
        if (field->optional && minor < 31) return 0;
        field->type = (ZSharpValueType)(type & 0x7fu);
        switch (field->type) {
            case ZVALUE_TEXT:
            case ZVALUE_NUMBER:
            case ZVALUE_STATUS:
                break;
            case ZVALUE_NULL:
            case ZVALUE_JSON_ANY:
            case ZVALUE_JSON_ARRAY:
                if (minor < 31) return 0;
                break;
            case ZVALUE_TEXT_ARRAY:
            case ZVALUE_NUMBER_ARRAY:
                if (minor < 27) return 0;
                break;
            case ZVALUE_OBJECT:
                if (minor < 27 || depth >= ZSHARP_JSON_SCHEMA_MAX_DEPTH ||
                    !read_json_fields(file, &field->fields, &field->field_count,
                                      depth + 1, minor)) return 0;
                break;
            default:
                return 0;
        }
    }
    return 1;
}

static int read_instruction(BytecodeReader *file, ZSharpInstruction *instruction,
                            uint16_t minor) {
    uint8_t op = 0;
    uint32_t value = 0;
    if (!read_u8(file, &op)) {
        return 0;
    }
    instruction->op = (ZSharpOpCode)op;
    switch (instruction->op) {
        case ZOP_PUSH_NUMBER:
            return read_string(file, &instruction->operand);
        case ZOP_PUSH_STATUS:
            if (!read_u32(file, &value)) return 0;
            instruction->number_operand = (int32_t)value;
            return 1;
        case ZOP_PUSH_TEXT:
        case ZOP_BROWSER_JS:
        case ZOP_BROWSER_CSS:
        case ZOP_PUSH_FUNCTION:
        case ZOP_STORE_LOCAL_FUNCTION:
        case ZOP_LOAD_NAME:
        case ZOP_STORE_GLOBAL:
        case ZOP_STORE_LOCAL:
        case ZOP_STORE_LOCAL_TEXT:
        case ZOP_STORE_LOCAL_VALUE:
        case ZOP_STORE_LOCAL_TEXT_ARRAY:
        case ZOP_STORE_LOCAL_STATUS:
        case ZOP_STORE_FIELD:
        case ZOP_GET_MEMBER:
        case ZOP_STORE_NAME:
        case ZOP_SET_MEMBER:
            return read_string(file, &instruction->operand);
        case ZOP_LOAD_PATH:
        case ZOP_STORE_PATH:
            return read_string(file, &instruction->operand) &&
                   read_u32(file, &instruction->argument_count);
        case ZOP_SET_MEMBER_PATH:
            return read_string(file, &instruction->operand) &&
                   read_u32(file, &instruction->index_operand) &&
                   read_string(file, &instruction->call_function);
        case ZOP_CALL_METHOD_PATH:
            return read_string(file, &instruction->operand) &&
                   read_u32(file, &instruction->index_operand) &&
                   read_string(file, &instruction->call_function) &&
                   read_u32(file, &instruction->argument_count);
        case ZOP_CALL_LOCAL:
        case ZOP_CALL_METHOD:
        case ZOP_ARRAY_ADD_OBJECT:
            return read_string(file, &instruction->operand) &&
                   read_u32(file, &instruction->argument_count);
        case ZOP_CALL_QUALIFIED:
        case ZOP_BROWSER_BIND:
        case ZOP_CALL_QUALIFIED_VALUE:
            return read_string(file, &instruction->operand) &&
                   read_string(file, &instruction->call_file) &&
                   read_string(file, &instruction->call_room) &&
                   read_string(file, &instruction->call_function) &&
                   read_string(file, &instruction->call_outcome) &&
                   read_u32(file, &instruction->argument_count) &&
                   (strcmp(instruction->operand, "@ryp") != 0 ||
                    (ZSHARP_VERSION_MAJOR >= 2 && instruction->op != ZOP_BROWSER_BIND &&
                     !instruction->call_room[0] && zsharp_ryp_valid_name(instruction->call_file, 1) &&
                     zsharp_ryp_valid_name(instruction->call_function, 0)));
        case ZOP_JUMP_IF_FALSE:
        case ZOP_JUMP:
            return read_u32(file, &instruction->index_operand);
        case ZOP_NAMED_IF_START:
            return read_string(file, &instruction->operand) &&
                   read_u32(file, &instruction->index_operand);
        case ZOP_UI_SET:
            if (!read_string(file, &instruction->operand) ||
                !read_u32(file, &value)) return 0;
            instruction->number_operand = (int32_t)value;
            return read_u32(file, &instruction->index_operand) &&
                   read_string(file, &instruction->call_function);
        case ZOP_UI_SET_DYNAMIC:
            if (!read_u32(file, &value)) return 0;
            instruction->number_operand = (int32_t)value;
            return read_u32(file, &instruction->index_operand) &&
                   read_string(file, &instruction->call_function);
        case ZOP_UI_SET_VALUE:
            return read_string(file, &instruction->operand);
        case ZOP_JSON_LOAD:
            return read_string(file, &instruction->operand) &&
                   (minor >= 31 || instruction->operand[0] != '\0');
        case ZOP_JSON_PARSE:
            return minor >= 27 && read_string(file, &instruction->operand) &&
                   (minor >= 31 || (instruction->operand[0] != '\0' &&
                                    instruction->operand[0] != '?'));
        case ZOP_JSON_STRINGIFY:
            return minor >= 31;
        case ZOP_LOAD_ATTR:
            return minor >= 30 && read_string(file, &instruction->operand) &&
                   instruction->operand[0] != '\0';
        case ZOP_RANDOM:
        case ZOP_MATH:
        case ZOP_REGEX:
        case ZOP_TIME:
            if (!read_u32(file, &value)) return 0;
            instruction->number_operand = (int32_t)value;
            return read_u32(file, &instruction->argument_count);
        case ZOP_BROWSER_AWAIT_JS: {
            uint8_t discard;
            char name[ZSHARP_BROWSER_JS_NAME_LIMIT + 1];
            if (ZSHARP_VERSION_MAJOR < 2 || minor < BROWSER_JS_MINOR ||
                !read_u32(file, &value) || value > ZSHARP_BROWSER_JS_NAME_LIMIT ||
                !read_bytes(file, name, value) || memchr(name, 0, value) ||
                !read_u32(file, &instruction->argument_count) ||
                instruction->argument_count > ZSHARP_BROWSER_JS_ARGUMENT_LIMIT ||
                !read_u8(file, &discard) || discard > 1) return 0;
            name[value] = 0;
            if (!zsharp_browser_js_valid_name(name)) return 0;
            instruction->index_operand = discard;
            instruction->operand = zsharp_copy_text(name, value);
            return instruction->operand != NULL;
        }
        case ZOP_WEB: {
            const ZSharpWebOperation *method;
            if (minor < 31 || !read_string(file, &instruction->operand) ||
                !(method = zsharp_web_operation(instruction->operand)) ||
                !read_u32(file, &value) || value > 1 || (value && method->result == WEB_VOID) ||
                !read_u32(file, &instruction->argument_count)) return 0;
            instruction->number_operand = (int32_t)value;
            return instruction->argument_count >= method->minimum &&
                   instruction->argument_count <= method->maximum;
        }
        case ZOP_TRY:
            if (minor < 31 || !read_u32(file, &instruction->index_operand) ||
                !read_u32(file, &instruction->argument_count) || !read_u32(file, &value) ||
                value > INT32_MAX) return 0;
            instruction->number_operand = (int32_t)value;
            return 1;
        case ZOP_TRY_CATCH:
            return minor >= 31 && read_string(file, &instruction->operand) && *instruction->operand;
        case ZOP_TRY_FINALLY: case ZOP_TRY_END: case ZOP_THROW:
            return minor >= 31;
        case ZOP_DLC_INSTALLED:
        case ZOP_DLC_READ_TEXT:
            return minor >= 32;
        case ZOP_MOD_RUN:
            return minor >= 33;
        case ZOP_MOD_FEED:
            return minor >= 33 && read_u32(file, &instruction->argument_count) &&
                   instruction->argument_count <= ZSHARP_MOD_FEED_LIMIT;
        case ZOP_MOD_FEED_GROUPED:
            return minor >= 34 && read_u32(file, &instruction->argument_count) &&
                   instruction->argument_count <= MOD_FEED_MAX_OPERANDS;
        case ZOP_NETWORK:
            if(!read_string(file,&instruction->operand) || !read_u32(file,&value))return 0;
            instruction->number_operand=(int32_t)value;return read_u32(file,&instruction->argument_count);
        case ZOP_SYSTEM:
            return read_string(file, &instruction->operand) &&
                   read_u32(file, &instruction->argument_count);
        case ZOP_MULTIPLAYER: {
            uint8_t produces_value;
            if (minor < 28 || !read_u32(file, &value) || value > INT32_MAX ||
                !read_u32(file, &instruction->argument_count) ||
                !read_u8(file, &produces_value)) return 0;
            instruction->number_operand = (int32_t)value;
            instruction->index_operand = produces_value;
            return multiplayer_instruction_valid(instruction);
        }
        case ZOP_DELAY:
            return read_string(file, &instruction->operand);
        case ZOP_SCENE_WATCH:
        case ZOP_SCENE_WAIT:
            return minor >= 29;
        case ZOP_ADD:
        case ZOP_SUBTRACT:
        case ZOP_MULTIPLY:
        case ZOP_DIVIDE:
        case ZOP_REMAINDER:
        case ZOP_NOT_EQUAL:
        case ZOP_NOT:
        case ZOP_NEGATE:
        case ZOP_SET_INDEX:
        case ZOP_ARRAY_LENGTH:
        case ZOP_GREATER_EQUAL:
        case ZOP_GREATER:
        case ZOP_AND:
        case ZOP_EQUAL:
        case ZOP_LESS:
        case ZOP_LESS_EQUAL:
        case ZOP_OR:
        case ZOP_GET_INDEX:
        case ZOP_PRINT:
        case ZOP_PRINT_UPDATE:
        case ZOP_APPLICATION_QUIT:
        case ZOP_APPLICATION_QUIT_MODE:
        case ZOP_RETURN_VALUE:
        case ZOP_RETURN_VOID:
        case ZOP_RETURN_IF_FALSE:
        case ZOP_PUSH_NULL:
        case ZOP_FILE_READ:
        case ZOP_FILE_SEARCH_EXTENSION:
        case ZOP_FILE_EXISTS:
        case ZOP_FILE_WRITE:
        case ZOP_FILE_APPEND:
            return 1;
        default:
            return 0;
    }
}

static int read_literal(BytecodeReader *file, ZSharpLiteral *literal) {
    uint8_t type = 0;
    uint32_t value = 0;
    if (!read_u8(file, &type)) return 0;
    literal->type = (ZSharpValueType)type;
    if (literal->type == ZVALUE_NUMBER) {
        return read_string(file, &literal->number_text);
    }
    if (literal->type == ZVALUE_STATUS) {
        if (!read_u32(file, &value)) return 0;
        literal->number_value = (int32_t)value;
        return 1;
    }
    if (literal->type == ZVALUE_TEXT) {
        return read_string(file, &literal->text_value);
    }
    return 0;
}

static int read_variable(BytecodeReader *file, ZSharpVariable *variable) {
    uint8_t visibility = 0;
    uint8_t horde = 0;
    uint8_t type = 0;
    uint32_t count = 0;
    uint32_t index;
    if (!read_u8(file, &visibility) || !read_u8(file, &horde) ||
        !read_u8(file, &type) ||
        !read_string(file, &variable->name)) {
        return 0;
    }
    variable->is_public = visibility != 0;
    variable->is_horde = horde != 0;
    variable->type = (ZSharpValueType)type;
    if (variable->type == ZVALUE_NUMBER) {
        return read_string(file, &variable->number_text);
    }
    if (variable->type == ZVALUE_TEXT || variable->type == ZVALUE_FUNCTION) {
        return read_string(file, &variable->text_value);
    }
    if (variable->type == ZVALUE_STATUS) {
        uint8_t status = 0;
        if (!read_u8(file, &status) || status > 1) return 0;
        variable->number_value = status;
        return 1;
    }
    if (variable->type == ZVALUE_OBJECT) {
        if (!read_string(file, &variable->object_type) ||
            !read_u32(file, &count) || count > 1000000u) {
            return 0;
        }
        if (count > 0) {
            variable->constructor_arguments = (ZSharpLiteral *)calloc(
                count, sizeof(*variable->constructor_arguments));
            if (variable->constructor_arguments == NULL) return 0;
        }
        variable->constructor_argument_count = count;
        for (index = 0; index < count; index++) {
            if (!read_literal(file,
                              &variable->constructor_arguments[index])) {
                return 0;
            }
        }
        return 1;
    }
    if (variable->type == ZVALUE_OBJECT_ARRAY) {
        if (!read_string(file, &variable->array_object_type) ||
            !read_u32(file, &count) || count > 1000000u) return 0;
        if (count > 0) {
            variable->object_items = (ZSharpObjectArrayItem *)calloc(
                count, sizeof(*variable->object_items));
            if (variable->object_items == NULL) return 0;
        }
        variable->object_item_count = count;
        for (index = 0; index < count; index++) {
            ZSharpObjectArrayItem *item = &variable->object_items[index];
            uint32_t argument_count;
            uint32_t argument_index;
            if (!read_u32(file, &argument_count) ||
                argument_count > 1000000u) return 0;
            if (argument_count > 0) {
                item->constructor_arguments = (ZSharpLiteral *)calloc(
                    argument_count, sizeof(*item->constructor_arguments));
                if (item->constructor_arguments == NULL) return 0;
            }
            item->constructor_argument_count = argument_count;
            for (argument_index = 0; argument_index < argument_count;
                 argument_index++) {
                if (!read_literal(
                        file, &item->constructor_arguments[argument_index])) {
                    return 0;
                }
            }
        }
        return 1;
    }
    if (variable->type != ZVALUE_TEXT_ARRAY &&
        variable->type != ZVALUE_NUMBER_ARRAY) {
        return 0;
    }
    if (!read_u32(file, &count) || count > 1000000u) return 0;
    if (variable->type == ZVALUE_NUMBER_ARRAY) {
        if (count > 0) {
            variable->number_items = (char **)calloc(
                count, sizeof(*variable->number_items));
            if (variable->number_items == NULL) return 0;
        }
        variable->number_item_count = count;
        for (index = 0; index < count; index++) {
            if (!read_string(file, &variable->number_items[index])) return 0;
        }
        return 1;
    }
    if (count > 0) {
        variable->text_items = (char **)calloc(count, sizeof(char *));
        if (variable->text_items == NULL) return 0;
    }
    variable->text_item_count = count;
    for (index = 0; index < count; index++) {
        if (!read_string(file, &variable->text_items[index])) return 0;
    }
    return 1;
}

static int read_ui_property(BytecodeReader *file, ZSharpUIProperty *property) {
    uint8_t type = 0;
    uint8_t value = 0;
    uint32_t count = 0;
    uint32_t index;
    if (!read_string(file, &property->name) || !read_u8(file, &type) ||
        type < (uint8_t)ZUI_PROPERTY_TEXT ||
        type > (uint8_t)ZUI_PROPERTY_TEXT_ARRAY) return 0;
    property->type = (ZSharpUIPropertyType)type;
    switch (property->type) {
        case ZUI_PROPERTY_TEXT:
        case ZUI_PROPERTY_COLOR:
        case ZUI_PROPERTY_IDENTIFIER:
        case ZUI_PROPERTY_CALLBACK:
            return read_string(file, &property->text_value);
        case ZUI_PROPERTY_STATUS:
            if (!read_u8(file, &value) || value > 1) return 0;
            property->status_value = value != 0;
            return 1;
        case ZUI_PROPERTY_MEASUREMENT:
            if (!read_string(file, &property->text_value) ||
                !read_u8(file, &value) ||
                (value != (uint8_t)ZUI_UNIT_NONE &&
                 value != (uint8_t)ZUI_UNIT_ZU &&
                 value != (uint8_t)ZUI_UNIT_PX)) return 0;
            property->unit = (ZSharpUIUnit)value;
            return 1;
        case ZUI_PROPERTY_IDENTIFIER_ARRAY:
        case ZUI_PROPERTY_TEXT_ARRAY:
            if (!read_u32(file, &count) || count > 1000000u) return 0;
            if (count > 0) {
                property->items =
                    (char **)calloc(count, sizeof(*property->items));
                if (property->items == NULL) return 0;
            }
            property->item_count = count;
            for (index = 0; index < count; index++) {
                if (!read_string(file, &property->items[index])) return 0;
            }
            return 1;
        case ZUI_PROPERTY_EMPTY_ARRAY:
            return 1;
        default:
            return 0;
    }
}

static int read_window(BytecodeReader *file, ZSharpWindow *window) {
    uint8_t visibility = 0;
    uint32_t import_count = 0;
    uint32_t import_index;
    uint32_t element_count = 0;
    uint32_t element_index;
    if (!read_u8(file, &visibility) || visibility > 1 ||
        !read_string(file, &window->name) ||
        !read_u32(file, &import_count) || import_count > 100000u) return 0;
    window->is_public = visibility != 0;
    for (import_index = 0; import_index < import_count; import_index++) {
        ZSharpImport *import = zsharp_window_add_import(window);
        if (import == NULL || !read_string(file, &import->path) ||
            !read_u32(file, &import->part_count) ||
            import->part_count < 2 || import->part_count > 64) return 0;
    }
    if (!read_u32(file, &element_count) || element_count > 1000000u) {
        return 0;
    }
    for (element_index = 0; element_index < element_count; element_index++) {
        ZSharpUIElement *element = zsharp_window_add_element(window);
        uint8_t type = 0;
        uint32_t property_count = 0;
        uint32_t property_index;
        if (element == NULL || !read_u8(file, &visibility) ||
            visibility > 1 || !read_u8(file, &type) ||
            type < (uint8_t)ZUI_DESIGN ||
            type > (uint8_t)ZUI_CONTAINER ||
            !read_string(file, &element->variant) ||
            !read_string(file, &element->name) ||
            !read_u32(file, &property_count) ||
            property_count > 1000000u) return 0;
        element->is_public = visibility != 0;
        element->type = (ZSharpUIElementType)type;
        for (property_index = 0; property_index < property_count;
             property_index++) {
            ZSharpUIProperty *property =
                zsharp_ui_element_add_property(element);
            if (property == NULL || !read_ui_property(file, property)) {
                return 0;
            }
        }
    }
    return 1;
}

static int read_bytecode(const char *path, const char *cache_key,
                         ZSharpProgram *program, char *error, size_t error_size) {
    BytecodeReader input = {.stream = fopen(path, "rb")};
    BytecodeReader *file = &input;
    unsigned char snapshot[16384];
    unsigned char magic[4];
    uint16_t major = 0;
    uint16_t minor = 0;
    uint32_t room_count = 0;
    uint32_t room_index;
    unsigned char expected_identity[ZSHARP_SHA256_SIZE];
    unsigned char actual_hash[ZSHARP_SHA256_SIZE];
    long hash_offset = -1;
    int ok;
    zsharp_program_init(program);
    if (!file->stream) {
        set_error(error, error_size, "could not open the bytecode file");
        return 0;
    }
    if (cache_key != NULL) {
        file->size = fread(snapshot, 1, sizeof(snapshot), file->stream);
        if (ferror(file->stream) ||
            (file->size == sizeof(snapshot) && fseek(file->stream, 0, SEEK_SET) != 0)) {
            fclose(file->stream);
            return 0;
        }
        if (file->size < sizeof(snapshot)) file->data = snapshot;
    }
    ok = read_bytes(file, magic, sizeof(magic)) &&
         memcmp(magic, BYTECODE_MAGIC, sizeof(magic)) == 0 &&
         read_u16(file, &major) && read_u16(file, &minor) &&
         major == BYTECODE_MAJOR &&
         (minor == 14 || minor == 15 || minor == 16 ||
          (minor >= 18 && minor <= BYTECODE_MINOR) ||
          (ZSHARP_VERSION_MAJOR >= 2 && minor == BROWSER_JS_MINOR)) &&
         read_string(file, &program->project_id) &&
         (cache_key == NULL || (minor >= BYTECODE_MINOR &&
          strcmp(cache_key, program->project_id) == 0)) &&
         read_bytes(file, program->project_identity,
                    sizeof(program->project_identity));
    if (ok) hash_offset = file->data ? (long)file->position : ftell(file->stream);
    ok = ok && hash_offset >= 0 &&
         read_bytes(file, program->build_hash, sizeof(program->build_hash));
    if (!ok) {
        fclose(file->stream);
        set_error(error, error_size,
                  "invalid, unsupported, or truncated Z# bytecode");
        zsharp_program_free(program);
        return 0;
    }
    zsharp_project_identity(program->project_id, expected_identity);
    if (memcmp(program->project_identity, expected_identity,
               sizeof(expected_identity)) != 0) {
        fclose(file->stream);
        set_error(error, error_size, "invalid Z# project identity");
        zsharp_program_free(program);
        return 0;
    }
    if (file->data) {
        ZSharpSha256 digest;
        zsharp_sha256_init(&digest);
        zsharp_sha256_update(&digest, file->data, (size_t)hash_offset);
        zsharp_sha256_update(&digest, file->data + file->position, file->size - file->position);
        zsharp_sha256_final(&digest, actual_hash);
    } else {
        ok = zsharp_sha256_file_except(path, hash_offset, sizeof(program->build_hash), actual_hash);
    }
    if (!ok ||
        memcmp(program->build_hash, actual_hash, sizeof(actual_hash)) != 0) {
        fclose(file->stream);
        set_error(error, error_size,
                  "Z# bytecode integrity check failed; the file was changed");
        zsharp_program_free(program);
        return 0;
    }
    ok = read_string(file, &program->source_name);
    if (ok && minor >= 15) {
        uint8_t script_type = 0;
        uint8_t has_window = 0;
        ok = read_u8(file, &script_type) &&
            script_type <= (uint8_t)(minor >= 33 ? ZSCRIPT_MOD_DEFINITION : ZSCRIPT_ACHIEVEMENT) &&
             read_u8(file, &has_window) && has_window <= 1;
        if (ok) {
            program->script_type = (ZSharpScriptType)script_type;
            program->has_window = has_window != 0;
        }
        if (ok && program->has_window) {
            ok = program->script_type == ZSCRIPT_WINDOW &&
                 read_window(file, &program->window);
        }
    }
    ok = ok && read_u32(file, &room_count) && room_count <= 100000u;
    for (room_index = 0; ok && room_index < room_count; room_index++) {
        ZSharpRoom *room = zsharp_program_add_room(program);
        uint8_t visibility = 0;
        uint8_t horde_room = 0;
        uint32_t import_count = 0;
        uint32_t import_index;
        uint32_t schema_count = 0;
        uint32_t schema_index;
        uint32_t variable_count = 0;
        uint32_t variable_index;
        uint32_t function_count = 0;
        uint32_t function_index;
        ok = room != NULL && read_u8(file, &visibility) &&
             read_u8(file, &horde_room) &&
             visibility <= (uint8_t)ZVISIBILITY_FILE &&
             read_string(file, &room->name) &&
             read_string(file, &room->parent_name) &&
             read_string(file, &room->qualified_name) &&
             read_u32(file, &import_count) && import_count <= 100000u;
        for (import_index = 0; ok && import_index < import_count;
             import_index++) {
            ZSharpImport *import = zsharp_room_add_import(room);
            ok = import != NULL && read_string(file, &import->path) &&
                 read_u32(file, &import->part_count) &&
                 import->part_count >= 2 && import->part_count <= 64;
        }
        int javascript = ok && minor == BROWSER_JS_MINOR && zsharp_room_imports_javascript(room);
        if (ok && minor >= 18) {
            ok = read_u32(file, &schema_count) && schema_count <= 100000u;
        }
        for (schema_index = 0; ok && schema_index < schema_count;
             schema_index++) {
            ZSharpJsonSchema *schema = zsharp_room_add_json_schema(room);
            uint8_t is_public = 0;
            ok = schema != NULL && read_u8(file, &is_public) &&
                 read_string(file, &schema->name) &&
                 read_json_fields(file, &schema->fields, &schema->field_count,
                                  0, minor);
            if (schema != NULL) schema->is_public = is_public != 0;
        }
        if (ok && minor >= 30 && (horde_room & 2u)) {
            uint32_t count;
            ok = read_u32(file, &count) && count > 0 && count <= ZSHARP_ATTR_MAX_FIELDS;
            if (ok) {
                room->attribute_fields = calloc(count, sizeof(*room->attribute_fields));
                ok = room->attribute_fields != NULL;
            }
            for (uint32_t i = 0; ok && i < count; i++) {
                char *key = NULL;
                ok = read_string(file, &key) && key[0] != '\0' &&
                     !zsharp_room_has_attribute(room, key);
                if (ok) room->attribute_fields[room->attribute_field_count++] = key;
                else free(key);
            }
        }
        ok = ok &&
             read_u32(file, &variable_count) && variable_count <= 1000000u;
        if (room != NULL) {
            room->visibility = (ZSharpVisibility)visibility;
            room->is_horde = minor >= 30 ? (horde_room & 1u) != 0 : horde_room != 0;
            room->is_mod = minor >= 33 && (horde_room & 4u) != 0;
        }
        for (variable_index = 0;
             ok && variable_index < variable_count; variable_index++) {
            ZSharpVariable *variable = zsharp_room_add_variable(room);
            ok = variable != NULL && read_variable(file, variable);
        }
        if (ok) {
            ok = read_u32(file, &function_count) &&
                 function_count <= 1000000u;
        }
        for (function_index = 0;
             ok && function_index < function_count; function_index++) {
            ZSharpFunction *function = zsharp_room_add_function(room);
            uint8_t disabled = 0;
            uint8_t horde = 0;
            uint8_t return_type = 0;
            uint32_t parameter_count = 0;
            uint32_t parameter_index;
            uint32_t outcome_count = 0;
            uint32_t outcome_index;
            uint32_t instruction_count = 0;
            uint32_t instruction_index;
            ok = function != NULL && read_u8(file, &visibility) &&
                 read_u8(file, &horde) &&
                 read_u8(file, &disabled) && read_u8(file, &return_type) &&
                 read_string(file, &function->name) &&
                 read_u32(file, &parameter_count) &&
                 parameter_count <= 1000000u;
            if (function != NULL) {
                function->is_public = visibility != 0;
                function->is_horde = horde != 0;
                function->disable_auto_run = disabled != 0;
                function->return_type = (ZSharpReturnType)return_type;
            }
            for (parameter_index = 0;
                 ok && parameter_index < parameter_count; parameter_index++) {
                ZSharpParameter *parameter =
                    zsharp_function_add_parameter(function);
                uint8_t type = 0;
                ok = parameter != NULL && read_u8(file, &type) &&
                     read_string(file, &parameter->name);
                if (parameter != NULL) parameter->type = (ZSharpValueType)type;
                if (ok && parameter->type == ZVALUE_OBJECT) {
                    ok = read_string(file, &parameter->object_type);
                }
            }
            if (ok) {
                ok = read_u32(file, &outcome_count) &&
                     outcome_count <= 1000000u;
            }
            if (ok && outcome_count > 0) {
                function->outcome_names = (char **)calloc(
                    outcome_count, sizeof(*function->outcome_names));
                ok = function->outcome_names != NULL;
            }
            if (ok) function->outcome_count = outcome_count;
            for (outcome_index = 0;
                 ok && outcome_index < outcome_count; outcome_index++) {
                ok = read_string(file,
                                 &function->outcome_names[outcome_index]);
            }
            if (ok) {
                ok = read_u32(file, &instruction_count) &&
                     instruction_count <= 10000000u;
            }
            for (instruction_index = 0;
                 ok && instruction_index < instruction_count;
                 instruction_index++) {
                ZSharpInstruction *instruction =
                    zsharp_function_add_instruction(function);
                ok = instruction != NULL &&
                     read_instruction(file, instruction, minor) &&
                     (instruction->op != ZOP_BROWSER_AWAIT_JS || javascript);
            }
        }
    }
    if (ok && minor >= 34) ok = read_source_map(file, program);
    if (fclose(file->stream) != 0) ok = 0;
    if (!ok) {
        set_error(error, error_size,
                  "invalid, unsupported, or truncated Z# bytecode");
        zsharp_program_free(program);
    }
    return ok;
}

int zsharp_bytecode_read(const char *path, ZSharpProgram *program,
                         char *error, size_t error_size) {
    return read_bytecode(path, NULL, program, error, error_size);
}

int zsharp_bytecode_read_cached(const char *path, const char *cache_key,
                               ZSharpProgram *program) {
    return read_bytecode(path, cache_key, program, NULL, 0);
}

int zsharp_bytecode_write_cached_function(FILE *output, const char *key,
                                         const ZSharpFunction *function) {
    ZSharpFunction body = {
        .name = "$body",
        .outcome_names = function->outcome_names,
        .outcome_count = function->outcome_count,
        .instructions = function->instructions,
        .instruction_count = function->instruction_count,
        .locations = function->locations,
        .location_count = function->location_count,
        .source_line = function->source_line,
    };
    ZSharpRoom room = {
        .name = "$function-cache",
        .qualified_name = "$function-cache",
        .functions = &body,
        .function_count = 1,
    };
    ZSharpProgram program = {
        .source_name = "$function-cache",
        .rooms = &room,
        .room_count = 1,
    };
    /* Reuse the normal instruction encoding and content checks. This is a
       transport wrapper for one body, with no cached declaration metadata. */
    return zsharp_bytecode_write_stream(output, &program, key, NULL, 0);
}

int zsharp_bytecode_read_cached_function(const char *path, const char *key,
                                        ZSharpFunction *function) {
    ZSharpProgram cached;
    ZSharpFunction *body;
    if (!zsharp_bytecode_read_cached(path, key, &cached)) return 0;
    if (strcmp(cached.source_name, "$function-cache") != 0 ||
        cached.room_count != 1 || cached.rooms[0].function_count != 1 ||
        strcmp(cached.rooms[0].functions[0].name, "$body") != 0) {
        zsharp_program_free(&cached);
        return 0;
    }
    body = &cached.rooms[0].functions[0];
    if (body->source_line == 0 || function->source_line == 0) {
        zsharp_program_free(&cached);
        return 0;
    }
    for (size_t i = 0; i < body->location_count; ++i) {
        ZSharpSourceLocation *location = &body->locations[i];
        if (location->line < body->source_line ||
            location->line - body->source_line > UINT32_MAX - function->source_line) {
            zsharp_program_free(&cached);
            return 0;
        }
        location->line = location->line - body->source_line + function->source_line;
    }
    function->instructions = body->instructions;
    function->instruction_count = body->instruction_count;
    function->outcome_names = body->outcome_names;
    function->outcome_count = body->outcome_count;
    function->locations = body->locations;
    function->location_count = body->location_count;
    function->location_capacity = body->location_capacity;
    body->instructions = NULL;
    body->instruction_count = 0;
    body->outcome_names = NULL;
    body->outcome_count = 0;
    body->locations = NULL;
    body->location_count = 0;
    body->location_capacity = 0;
    zsharp_program_free(&cached);
    return 1;
}

char *zsharp_bytecode_source_name(const char *path) {
    BytecodeReader input = {.stream = fopen(path, "rb")};
    BytecodeReader *file = &input;
    unsigned char magic[sizeof(BYTECODE_MAGIC)];
    uint16_t major, minor;
    char *project_id = NULL, *source_name = NULL;
    if (!file->stream) return NULL;
    if (read_bytes(file, magic, sizeof(magic)) &&
        memcmp(magic, BYTECODE_MAGIC, sizeof(magic)) == 0 &&
        read_u16(file, &major) && major == BYTECODE_MAJOR &&
        read_u16(file, &minor) && minor >= 15 &&
        minor <= (ZSHARP_VERSION_MAJOR >= 2 ? BROWSER_JS_MINOR : BYTECODE_MINOR) &&
        read_string(file, &project_id) &&
        fseek(file->stream, 2 * ZSHARP_SHA256_SIZE, SEEK_CUR) == 0)
        read_string(file, &source_name);
    free(project_id);
    fclose(file->stream);
    return source_name;
}
