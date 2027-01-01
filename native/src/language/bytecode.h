#ifndef ZSHARP_BYTECODE_H
#define ZSHARP_BYTECODE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "hash.h"

typedef enum ZSharpValueType {
    ZVALUE_NUMBER = 1,
    ZVALUE_TEXT = 2,
    ZVALUE_TEXT_ARRAY = 3,
    ZVALUE_STATUS = 4,
    ZVALUE_OBJECT = 5,
    ZVALUE_NUMBER_ARRAY = 6,
    ZVALUE_OBJECT_ARRAY = 7,
    ZVALUE_NULL = 8,
    ZVALUE_FUNCTION = 9,
    ZVALUE_JSON_ANY = 10,
    ZVALUE_JSON_ARRAY = 11
} ZSharpValueType;

typedef enum ZSharpVisibility {
    ZVISIBILITY_SILENT = 0,
    ZVISIBILITY_NOTICED = 1,
    ZVISIBILITY_FILE = 2
} ZSharpVisibility;

typedef struct ZSharpLiteral {
    ZSharpValueType type;
    int32_t number_value;
    char *number_text;
    char *text_value;
} ZSharpLiteral;

typedef struct ZSharpObjectArrayItem {
    ZSharpLiteral *constructor_arguments;
    size_t constructor_argument_count;
    void *runtime_object;
} ZSharpObjectArrayItem;

typedef struct ZSharpVariable {
    int is_public;
    int is_horde;
    ZSharpValueType type;
    char *name;
    int32_t number_value;
    char *number_text;
    char *text_value;
    char **text_items;
    size_t text_item_count;
    char **number_items;
    size_t number_item_count;
    char *array_object_type;
    ZSharpObjectArrayItem *object_items;
    size_t object_item_count;
    char *object_type;
    ZSharpLiteral *constructor_arguments;
    size_t constructor_argument_count;
    void *runtime_object;
} ZSharpVariable;

typedef enum ZSharpReturnType {
    ZRETURN_VOID = 0,
    ZRETURN_NUMBER = 1,
    ZRETURN_TEXT = 2
} ZSharpReturnType;

typedef struct ZSharpParameter {
    ZSharpValueType type;
    char *name;
    char *object_type;
} ZSharpParameter;

typedef struct ZSharpImport {
    char *path;
    uint32_t part_count;
} ZSharpImport;

#define ZSHARP_JSON_SCHEMA_MAX_DEPTH 32
#define ZSHARP_JSON_PATH_MAX_PARTS (ZSHARP_JSON_SCHEMA_MAX_DEPTH + 5)

typedef struct ZSharpJsonField {
    char *name;
    ZSharpValueType type;
    int optional;
    struct ZSharpJsonField *fields;
    size_t field_count;
} ZSharpJsonField;

typedef struct ZSharpJsonSchema {
    int is_public;
    char *name;
    ZSharpJsonField *fields;
    size_t field_count;
} ZSharpJsonSchema;

typedef enum ZSharpScriptType {
    ZSCRIPT_NORMAL = 0,
    ZSCRIPT_WINDOW = 1,
    ZSCRIPT_GAME = 2,
    ZSCRIPT_LEGACY_GAME = 3,
    ZSCRIPT_ACHIEVEMENT = 4,
    ZSCRIPT_MOD_DEFINITION = 5
} ZSharpScriptType;

typedef enum ZSharpUIElementType {
    ZUI_DESIGN = 1,
    ZUI_TEXT = 2,
    ZUI_BUTTON = 3,
    ZUI_IMAGE = 4,
    ZUI_TEXT_INPUT = 5,
    ZUI_DROPDOWN = 6,
    ZUI_CONTAINER = 7
} ZSharpUIElementType;

typedef enum ZSharpUIPropertyType {
    ZUI_PROPERTY_TEXT = 1,
    ZUI_PROPERTY_STATUS = 2,
    ZUI_PROPERTY_COLOR = 3,
    ZUI_PROPERTY_MEASUREMENT = 4,
    ZUI_PROPERTY_IDENTIFIER = 5,
    ZUI_PROPERTY_IDENTIFIER_ARRAY = 6,
    ZUI_PROPERTY_CALLBACK = 7,
    ZUI_PROPERTY_EMPTY_ARRAY = 8,
    ZUI_PROPERTY_TEXT_ARRAY = 9
} ZSharpUIPropertyType;

typedef enum ZSharpUIUnit {
    ZUI_UNIT_NONE = 0,
    ZUI_UNIT_ZU = 1,
    ZUI_UNIT_PX = 2
} ZSharpUIUnit;

typedef struct ZSharpUIProperty {
    char *name;
    ZSharpUIPropertyType type;
    char *text_value;
    int status_value;
    ZSharpUIUnit unit;
    char **items;
    size_t item_count;
} ZSharpUIProperty;

typedef struct ZSharpUIElement {
    int is_public;
    ZSharpUIElementType type;
    char *variant;
    char *name;
    ZSharpUIProperty *properties;
    size_t property_count;
} ZSharpUIElement;

typedef struct ZSharpWindow {
    int is_public;
    char *name;
    ZSharpImport *imports;
    size_t import_count;
    ZSharpUIElement *elements;
    size_t element_count;
} ZSharpWindow;

typedef enum ZSharpOpCode {
    ZOP_PUSH_NUMBER = 1,
    ZOP_PUSH_TEXT = 2,
    ZOP_LOAD_NAME = 3,
    ZOP_STORE_GLOBAL = 4,
    ZOP_STORE_LOCAL = 5,
    ZOP_ADD = 6,
    ZOP_GREATER_EQUAL = 7,
    ZOP_GET_INDEX = 8,
    ZOP_PRINT = 9,
    ZOP_CALL_QUALIFIED = 10,
    ZOP_CALL_LOCAL = 11,
    ZOP_RETURN_VALUE = 12,
    ZOP_JUMP_IF_FALSE = 13,
    ZOP_JUMP = 14,
    ZOP_PUSH_STATUS = 15,
    ZOP_GREATER = 16,
    ZOP_AND = 17,
    ZOP_STORE_FIELD = 18,
    ZOP_GET_MEMBER = 19,
    ZOP_CALL_METHOD = 20,
    ZOP_STORE_NAME = 21,
    ZOP_SET_MEMBER = 22,
    ZOP_EQUAL = 23,
    ZOP_LESS = 24,
    ZOP_LESS_EQUAL = 25,
    ZOP_OR = 26,
    ZOP_RETURN_VOID = 27,
    ZOP_RETURN_IF_FALSE = 28,
    ZOP_LOAD_PATH = 29,
    ZOP_STORE_PATH = 30,
    ZOP_SET_MEMBER_PATH = 31,
    ZOP_CALL_METHOD_PATH = 32,
    ZOP_SUBTRACT = 33,
    ZOP_MULTIPLY = 34,
    ZOP_DIVIDE = 35,
    ZOP_REMAINDER = 36,
    ZOP_NOT_EQUAL = 37,
    ZOP_NOT = 38,
    ZOP_NEGATE = 39,
    ZOP_CALL_QUALIFIED_VALUE = 40,
    ZOP_STORE_LOCAL_TEXT = 41,
    ZOP_SET_INDEX = 42,
    ZOP_ARRAY_LENGTH = 43,
    ZOP_ARRAY_ADD_OBJECT = 44,
    ZOP_NAMED_IF_START = 45,
    ZOP_PUSH_NULL = 46,
    ZOP_UI_SET = 47,
    ZOP_DELAY = 48,
    ZOP_UI_SET_DYNAMIC = 49,
    ZOP_UI_SET_VALUE = 50,
    ZOP_RANDOM = 51,
    ZOP_JSON_LOAD = 52,
    ZOP_STORE_LOCAL_VALUE = 53,
    ZOP_FILE_READ = 54,
    ZOP_FILE_EXISTS = 55,
    ZOP_FILE_WRITE = 56,
    ZOP_FILE_APPEND = 57,
    ZOP_MATH = 58,
    ZOP_PRINT_UPDATE = 59,
    ZOP_APPLICATION_QUIT = 60,
    ZOP_PUSH_FUNCTION = 61,
    ZOP_STORE_LOCAL_FUNCTION = 62,
    ZOP_FILE_SEARCH_EXTENSION = 63,
    ZOP_STORE_LOCAL_TEXT_ARRAY = 64,
    ZOP_REGEX = 65,
    ZOP_BROWSER_BIND = 66,
    ZOP_BROWSER_JS = 67,
    ZOP_BROWSER_CSS = 68,
    ZOP_TIME = 69,
    ZOP_NETWORK = 70,
    ZOP_APPLICATION_QUIT_MODE = 71,
    ZOP_STORE_LOCAL_STATUS = 72,
    ZOP_SYSTEM = 73,
    ZOP_JSON_PARSE = 74,
    ZOP_MULTIPLAYER = 75,
    ZOP_SCENE_WATCH = 76,
    ZOP_SCENE_WAIT = 77,
    ZOP_LOAD_ATTR = 78,
    ZOP_WEB = 79,
    ZOP_JSON_STRINGIFY = 80,
    ZOP_TRY = 81,
    ZOP_TRY_CATCH = 82,
    ZOP_TRY_FINALLY = 83,
    ZOP_TRY_END = 84,
    ZOP_THROW = 85,
    ZOP_DLC_INSTALLED = 86,
    ZOP_DLC_READ_TEXT = 87,
    ZOP_MOD_FEED = 88,
    ZOP_MOD_RUN = 89,
    ZOP_MOD_FEED_GROUPED = 90,
    ZOP_BROWSER_AWAIT_JS = 91
} ZSharpOpCode;

enum {
    ZMATH_ASIN = 11,
    ZMATH_ACOS = 12,
    ZMATH_ATAN = 13,
    ZMATH_ATAN2 = 14
};

typedef enum ZSharpMultiplayerOperation {
    ZMULTIPLAYER_HOST = 1,
    ZMULTIPLAYER_JOIN = 2,
    ZMULTIPLAYER_SEND = 3,
    ZMULTIPLAYER_RECEIVE = 4,
    ZMULTIPLAYER_CONNECTED = 5,
    ZMULTIPLAYER_IS_HOST = 6,
    ZMULTIPLAYER_PEER_COUNT = 7,
    ZMULTIPLAYER_SENDER = 8,
    ZMULTIPLAYER_ERROR = 9,
    ZMULTIPLAYER_CLOSE = 10,
    ZMULTIPLAYER_HOST_ONLINE = 11,
    ZMULTIPLAYER_JOIN_ONLINE = 12,
    ZMULTIPLAYER_INVITE_CODE = 13
} ZSharpMultiplayerOperation;

typedef struct ZSharpMultiplayerMethod {
    const char *name;
    uint32_t minimum_arguments;
    uint32_t maximum_arguments;
} ZSharpMultiplayerMethod;

const ZSharpMultiplayerMethod *zsharp_multiplayer_method(int32_t operation);

typedef struct ZSharpInstruction {
    ZSharpOpCode op;
    int32_t number_operand;
    uint32_t index_operand;
    uint32_t argument_count;
    char *operand;
    char *call_file;
    char *call_room;
    char *call_function;
    char *call_outcome;
} ZSharpInstruction;

/* Decodes a callback target without allocating. Instruction strings borrow
 * storage; only native 3/4-part and existing foreign-language targets pass. */
int zsharp_call_target_decode(const char *text, ZSharpInstruction *target,
                             char *storage, size_t storage_size,
                             char *error, size_t error_size);

#define ZSHARP_TEXT_INITIALIZER_NAME "$text.init"

typedef struct ZSharpSourceLocation {
    uint32_t instruction;
    uint32_t line;
    uint32_t column;
} ZSharpSourceLocation;

typedef struct ZSharpFunction {
    int is_public;
    int is_horde;
    int disable_auto_run;
    ZSharpReturnType return_type;
    char *name;
    ZSharpParameter *parameters;
    size_t parameter_count;
    char **outcome_names;
    size_t outcome_count;
    ZSharpInstruction *instructions;
    size_t instruction_count;
    ZSharpSourceLocation *locations;
    size_t location_count;
    size_t location_capacity;
    uint32_t source_line;
} ZSharpFunction;

#define ZSHARP_MOD_FEED_LIMIT 64u

typedef struct ZSharpModField {
    const char *name;
    const ZSharpInstruction *value;
} ZSharpModField;

typedef struct ZSharpModFeed {
    const char *paths[ZSHARP_MOD_FEED_LIMIT];
    ZSharpModField fields[ZSHARP_MOD_FEED_LIMIT];
    size_t path_count;
    size_t field_count;
} ZSharpModFeed;

int zsharp_mod_field_matches(const char *left, const char *right);

typedef struct ZSharpRoom {
    ZSharpVisibility visibility;
    int is_horde;
    int is_mod;
    char *name;
    char *parent_name;
    char *qualified_name;
    ZSharpImport *imports;
    size_t import_count;
    ZSharpJsonSchema *json_schemas;
    size_t json_schema_count;
    char **attribute_fields;
    size_t attribute_field_count;
    ZSharpVariable *variables;
    size_t variable_count;
    ZSharpFunction *functions;
    size_t function_count;
} ZSharpRoom;

#define ZSHARP_ATTR_MAX_FIELDS 256u

int zsharp_room_has_attribute(const ZSharpRoom *room, const char *key);

#define ZSHARP_BROWSER_JS_ARGUMENT_LIMIT 64u
#define ZSHARP_BROWSER_JS_NAME_LIMIT 255u
int zsharp_browser_js_valid_name(const char *name);
int zsharp_room_imports_javascript(const ZSharpRoom *room);

typedef struct ZSharpProgram {
    char *project_id;
    unsigned char project_identity[ZSHARP_SHA256_SIZE];
    unsigned char build_hash[ZSHARP_SHA256_SIZE];
    char *source_name;
    char *source_path;
    ZSharpScriptType script_type;
    int has_window;
    ZSharpWindow window;
    ZSharpRoom *rooms;
    size_t room_count;
} ZSharpProgram;

void zsharp_program_init(ZSharpProgram *program);
void zsharp_program_free(ZSharpProgram *program);
int zsharp_bytecode_check_player_features(const ZSharpProgram *program, int native_calls,
                                          char *error, size_t error_size);
int zsharp_mod_submission(const ZSharpProgram *program, const char *game_id,
    ZSharpModFeed *grouped, const ZSharpFunction **function, const char **definition,
    char *error, size_t error_size);
int zsharp_program_uses_mod_feed(const ZSharpProgram *program);
char *zsharp_copy_text(const char *text, size_t length);

ZSharpRoom *zsharp_program_add_room(ZSharpProgram *program);
ZSharpImport *zsharp_room_add_import(ZSharpRoom *room);
ZSharpJsonSchema *zsharp_room_add_json_schema(ZSharpRoom *room);
ZSharpJsonField *zsharp_json_fields_add_field(ZSharpJsonField **fields,
                                             size_t *field_count);
ZSharpVariable *zsharp_room_add_variable(ZSharpRoom *room);
ZSharpFunction *zsharp_room_add_function(ZSharpRoom *room);
ZSharpParameter *zsharp_function_add_parameter(ZSharpFunction *function);
ZSharpInstruction *zsharp_function_add_instruction(ZSharpFunction *function);
ZSharpSourceLocation *zsharp_function_add_location(ZSharpFunction *function);
const ZSharpSourceLocation *zsharp_function_find_location(
    const ZSharpFunction *function, size_t instruction);
ZSharpImport *zsharp_window_add_import(ZSharpWindow *window);
ZSharpUIElement *zsharp_window_add_element(ZSharpWindow *window);
ZSharpUIProperty *zsharp_ui_element_add_property(ZSharpUIElement *element);

int zsharp_bytecode_write(
    const char *path, const ZSharpProgram *program, const char *project_id,
    unsigned char project_identity[ZSHARP_SHA256_SIZE],
    unsigned char build_hash[ZSHARP_SHA256_SIZE], char *error,
    size_t error_size);
/* Stream ownership stays with the caller. Memory output is malloc-owned,
   bounded by limit and empty on failure so the caller can retry on disk. */
int zsharp_bytecode_write_stream(FILE *output, const ZSharpProgram *program,
                                  const char *project_id, char *error, size_t error_size);
int zsharp_bytecode_encode(const ZSharpProgram *program, const char *project_id,
                           size_t limit, unsigned char **data, size_t *length);
int zsharp_bytecode_read(const char *path, ZSharpProgram *program,
                         char *error, size_t error_size);
/* Cache entries require the current format and an exact source/build key. */
int zsharp_bytecode_read_cached(const char *path, const char *cache_key,
                               ZSharpProgram *program);
int zsharp_bytecode_read_cached_function(const char *path, const char *key,
                                        ZSharpFunction *function);
int zsharp_bytecode_write_cached_function(FILE *output, const char *key,
                                         const ZSharpFunction *function);
/* Reads the source label from a package entry whose SHA-256 was already verified. */
char *zsharp_bytecode_source_name(const char *path);

#endif
