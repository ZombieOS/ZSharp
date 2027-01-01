#include "web_data.h"

#include <mbedtls/constant_time.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>
#include <mbedtls/platform_util.h>
#include <sqlite3.h>

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    PASSWORD_ROUNDS = 600000,
    PASSWORD_MAX_ROUNDS = 2000000,
    PASSWORD_SALT_BYTES = 16,
    PASSWORD_HASH_BYTES = 32,
    MAX_CRYPTO_BYTES = 16 * 1024 * 1024,
    MAX_RANDOM_BYTES = 4096,
    MAX_DATABASES = 32,
    MAX_STATEMENTS = 128,
    MAX_SQL_RESULT = 8 * 1024 * 1024,
    MAX_SQL_ROWS = 10000,
    MAX_SQL_PARAMETERS = 256
};

#define PASSWORD_PREFIX "$pbkdf2-sha256$"

typedef struct WebDatabase {
    uint64_t handle;
    sqlite3 *database;
} WebDatabase;

typedef struct WebStatement {
    uint64_t handle;
    WebDatabase *owner;
    sqlite3_stmt *statement;
    int returns_written_rows;
    unsigned char bound[MAX_SQL_PARAMETERS];
} WebStatement;

typedef struct SqliteState {
    WebDatabase connections[MAX_DATABASES];
    WebStatement statements[MAX_STATEMENTS];
    uint64_t next_handle;
    int sql_error_code;
    int sql_error_extended;
    char sql_error[512];
} SqliteState;

static unsigned char *decode_hex(const char *text, size_t *length);
static char *encode_hex(const unsigned char *bytes, size_t length);

static char *copy_text(const char *text) {
    size_t length = strlen(text);
    char *copy = malloc(length + 1);
    if (copy != NULL) memcpy(copy, text, length + 1);
    return copy;
}

static int is_digit(char digit) {
    return digit >= '0' && digit <= '9';
}

static int parse_positive(const char *text, uint64_t maximum,
    uint64_t *result) {
    uint64_t number = 0;
    if (text == NULL || *text == '\0') return 0;
    for (; *text != '\0'; text++) {
        unsigned digit;
        if (!is_digit(*text)) return 0;
        digit = (unsigned)(*text - '0');
        if (digit > maximum || number > (maximum - digit) / 10) return 0;
        number = number * 10 + digit;
    }
    if (number == 0) return 0;
    *result = number;
    return 1;
}

static int hex_digit(char digit) {
    if (digit >= '0' && digit <= '9') return digit - '0';
    if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
    if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
    return -1;
}

static int hex_into(const char *text, unsigned char *bytes, size_t length) {
    size_t index;
    for (index = 0; index < length; index++) {
        int high = hex_digit(text[index * 2]);
        int low = hex_digit(text[index * 2 + 1]);
        if (high < 0 || low < 0) return 0;
        bytes[index] = (unsigned char)(high * 16 + low);
    }
    return 1;
}

static unsigned char *decode_hex(const char *text, size_t *length) {
    size_t count = strlen(text);
    unsigned char *bytes;
    if (count % 2 != 0 || count / 2 > MAX_CRYPTO_BYTES) return NULL;
    *length = count / 2;
    bytes = malloc(*length == 0 ? 1 : *length);
    if (bytes == NULL) return NULL;
    if (!hex_into(text, bytes, *length)) {
        mbedtls_platform_zeroize(bytes, *length);
        free(bytes);
        return NULL;
    }
    return bytes;
}

static char *encode_hex(const unsigned char *bytes, size_t length) {
    static const char digits[] = "0123456789abcdef";
    size_t index;
    char *hex;
    if (length > (SIZE_MAX - 1) / 2) return NULL;
    hex = malloc(length * 2 + 1);
    if (hex == NULL) return NULL;
    for (index = 0; index < length; index++) {
        hex[index * 2] = digits[bytes[index] >> 4];
        hex[index * 2 + 1] = digits[bytes[index] & 15];
    }
    hex[length * 2] = '\0';
    return hex;
}

int zsharp_crypto_random_bytes(unsigned char *bytes, size_t length) {
    static const unsigned char label[] = "ZSharp crypto API";
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context generator;
    const size_t total = length;
    unsigned char *output = bytes;
    int status;
    if (bytes == NULL) return length == 0;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&generator);
    status = mbedtls_ctr_drbg_seed(&generator, mbedtls_entropy_func, &entropy,
        label, sizeof(label) - 1);
    while (status == 0 && length != 0) {
        size_t chunk = length > MBEDTLS_CTR_DRBG_MAX_REQUEST
            ? MBEDTLS_CTR_DRBG_MAX_REQUEST : length;
        status = mbedtls_ctr_drbg_random(&generator, output, chunk);
        output += chunk;
        length -= chunk;
    }
    mbedtls_ctr_drbg_free(&generator);
    mbedtls_entropy_free(&entropy);
    if (status != 0) mbedtls_platform_zeroize(bytes, total);
    return status == 0;
}

int zsharp_crypto_equal_bytes(const unsigned char *left,
    const unsigned char *right, size_t length) {
    return length == 0 ||
        (left != NULL && right != NULL && mbedtls_ct_memcmp(left, right, length) == 0);
}

static int derive_password(const char *password,
    const unsigned char salt[PASSWORD_SALT_BYTES], unsigned rounds,
    unsigned char digest[PASSWORD_HASH_BYTES]) {
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
        (const unsigned char *)password, strlen(password), salt,
        PASSWORD_SALT_BYTES, rounds, PASSWORD_HASH_BYTES, digest) == 0;
}

static char *hash_password(const char *password) {
    unsigned char salt[PASSWORD_SALT_BYTES];
    unsigned char digest[PASSWORD_HASH_BYTES];
    char *hash = NULL;
    char *salt_hex = NULL;
    char *digest_hex = NULL;
    if (zsharp_crypto_random_bytes(salt, sizeof(salt)) &&
        derive_password(password, salt, PASSWORD_ROUNDS, digest)) {
        salt_hex = encode_hex(salt, sizeof(salt));
        digest_hex = encode_hex(digest, sizeof(digest));
        if (salt_hex != NULL && digest_hex != NULL) {
            char stored[128];
            snprintf(stored, sizeof(stored), PASSWORD_PREFIX "%d$%s$%s",
                PASSWORD_ROUNDS, salt_hex, digest_hex);
            hash = copy_text(stored);
            mbedtls_platform_zeroize(stored, sizeof(stored));
        }
    }
    mbedtls_platform_zeroize(salt, sizeof(salt));
    mbedtls_platform_zeroize(digest, sizeof(digest));
    if (digest_hex != NULL)
        mbedtls_platform_zeroize(digest_hex, PASSWORD_HASH_BYTES * 2);
    free(salt_hex);
    free(digest_hex);
    return hash;
}

static int verify_password(const char *password, const char *stored) {
    unsigned char salt[PASSWORD_SALT_BYTES];
    unsigned char expected[PASSWORD_HASH_BYTES];
    unsigned char actual[PASSWORD_HASH_BYTES];
    char rounds_text[16];
    const size_t prefix_length = sizeof(PASSWORD_PREFIX) - 1;
    const char *salt_start;
    const char *round_end;
    size_t round_length;
    uint64_t rounds;
    int matches;
    if (strncmp(stored, PASSWORD_PREFIX, prefix_length) != 0) return 0;
    stored += prefix_length;
    round_end = strchr(stored, '$');
    if (round_end == NULL) return 0;
    round_length = (size_t)(round_end - stored);
    if (round_length == 0 || round_length >= sizeof(rounds_text)) return 0;
    memcpy(rounds_text, stored, round_length);
    rounds_text[round_length] = '\0';
    if (!parse_positive(rounds_text, PASSWORD_MAX_ROUNDS, &rounds) ||
        rounds < PASSWORD_ROUNDS) return 0;
    salt_start = round_end + 1;
    if (strlen(salt_start) != PASSWORD_SALT_BYTES * 2 + 1 + PASSWORD_HASH_BYTES * 2 ||
        salt_start[PASSWORD_SALT_BYTES * 2] != '$') return 0;
    matches = hex_into(salt_start, salt, sizeof(salt)) &&
        hex_into(salt_start + PASSWORD_SALT_BYTES * 2 + 1, expected, sizeof(expected)) &&
        derive_password(password, salt, (unsigned)rounds, actual) &&
        zsharp_crypto_equal_bytes(expected, actual, sizeof(actual));
    mbedtls_platform_zeroize(actual, sizeof(actual));
    mbedtls_platform_zeroize(expected, sizeof(expected));
    mbedtls_platform_zeroize(salt, sizeof(salt));
    return matches;
}

static int valid_text(const char *value, ZSharpWebDataKind kind) {
    return kind == ZSHARP_WEB_DATA_TEXT && value != NULL;
}

static int input_encoding(const char *value, ZSharpWebDataKind kind) {
    if (!valid_text(value, kind)) return -1;
    if (strcmp(value, "text") == 0) return 0;
    return strcmp(value, "hex") == 0 ? 1 : -1;
}

static int crypto_digest(const char *method, const char *const *args,
    const ZSharpWebDataKind *kinds, size_t argc, char **result,
    char *error, size_t error_size) {
    const int hmac = strncmp(method, "hmac", 4) == 0;
    const size_t message_index = hmac ? 1 : 0;
    const size_t base_count = message_index + 1;
    int sha512 = strcmp(method, "sha512") == 0 || strcmp(method, "hmacSHA512") == 0;
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(
        sha512 ? MBEDTLS_MD_SHA512 : MBEDTLS_MD_SHA256);
    const unsigned char *message, *key = NULL;
    unsigned char *decoded_message = NULL, *decoded_key = NULL;
    unsigned char digest[64];
    size_t message_length, key_length = 0;
    int message_encoding = argc > base_count ? input_encoding(args[base_count], kinds[base_count]) : 0;
    int key_encoding = hmac && argc == 4 ? input_encoding(args[3], kinds[3]) : 0;
    int status = -1;
    if (argc < base_count || argc > base_count + (hmac ? 2 : 1) ||
        !valid_text(args[message_index], kinds[message_index]) ||
        (hmac && !valid_text(args[0], kinds[0])) ||
        message_encoding < 0 || key_encoding < 0) {
        snprintf(error, error_size,
            "Crypto.%s expects %stext with optional text or hex encodings",
            method, hmac ? "a text key, " : "");
        return 0;
    }
    message = (const unsigned char *)args[message_index];
    message_length = strlen(args[message_index]);
    if (message_encoding) {
        decoded_message = decode_hex(args[message_index], &message_length);
        if (decoded_message == NULL) goto invalid_hex;
        message = decoded_message;
    }
    if (hmac) {
        key = (const unsigned char *)args[0];
        key_length = strlen(args[0]);
        if (key_encoding) {
            decoded_key = decode_hex(args[0], &key_length);
            if (decoded_key == NULL) goto invalid_hex;
            key = decoded_key;
        }
    }
    if (info != NULL)
        status = hmac ? mbedtls_md_hmac(info, key, key_length, message, message_length, digest)
                      : mbedtls_md(info, message, message_length, digest);
    if (status == 0) *result = encode_hex(digest, sha512 ? 64 : 32);
    mbedtls_platform_zeroize(digest, sizeof(digest));
    goto done;

invalid_hex:
    snprintf(error, error_size, "Crypto.%s requires valid hexadecimal bytes", method);
done:
    if (decoded_message != NULL) mbedtls_platform_zeroize(decoded_message, message_length);
    if (decoded_key != NULL) mbedtls_platform_zeroize(decoded_key, key_length);
    free(decoded_message);
    free(decoded_key);
    return status == 0;
}

static int crypto_call(const char *method, const char *const *args,
    const ZSharpWebDataKind *kinds, size_t argc, char **result,
    char *error, size_t error_size) {
    if (strcmp(method, "sha256") == 0 || strcmp(method, "sha512") == 0 ||
        strcmp(method, "hmacSHA256") == 0 || strcmp(method, "hmacSHA512") == 0)
        return crypto_digest(method, args, kinds, argc, result, error, error_size);
    if (strcmp(method, "equal") == 0 && argc == 2 &&
        valid_text(args[0], kinds[0]) && valid_text(args[1], kinds[1])) {
        size_t left_length = 0, right_length = 0;
        unsigned char *left = decode_hex(args[0], &left_length);
        unsigned char *right = decode_hex(args[1], &right_length);
        int matches = left != NULL && right != NULL && left_length == right_length &&
            zsharp_crypto_equal_bytes(left, right, left_length);
        if (left != NULL) mbedtls_platform_zeroize(left, left_length);
        if (right != NULL) mbedtls_platform_zeroize(right, right_length);
        free(left);
        free(right);
        *result = copy_text(matches ? "alive" : "dead");
        return 1;
    }
    if (strcmp(method, "randomBytes") == 0 || strcmp(method, "token") == 0) {
        int is_token = strcmp(method, "token") == 0;
        unsigned char bytes[MAX_RANDOM_BYTES];
        uint64_t length = 32;
        if ((argc == 0 && !is_token) || argc > 1 ||
            (argc == 1 && (kinds[0] != ZSHARP_WEB_DATA_NUMBER ||
             !parse_positive(args[0], MAX_RANDOM_BYTES, &length))) ||
            (is_token && length < 16)) {
            snprintf(error, error_size, "Crypto.%s requires %d to %d bytes",
                method, is_token ? 16 : 1, MAX_RANDOM_BYTES);
            return 0;
        }
        if (!zsharp_crypto_random_bytes(bytes, (size_t)length)) {
            snprintf(error, error_size, "Crypto.%s could not obtain secure randomness", method);
            return 0;
        }
        *result = encode_hex(bytes, (size_t)length);
        mbedtls_platform_zeroize(bytes, (size_t)length);
        return 1;
    }
    if (strcmp(method, "passwordHash") == 0 && argc == 1 &&
        valid_text(args[0], kinds[0]) && strlen(args[0]) <= 4096) {
        *result = hash_password(args[0]);
        return *result != NULL;
    }
    if (strcmp(method, "passwordVerify") == 0 && argc == 2 &&
        valid_text(args[0], kinds[0]) && valid_text(args[1], kinds[1]) &&
        strlen(args[0]) <= 4096 && strlen(args[1]) <= 128) {
        *result = copy_text(verify_password(args[0], args[1]) ? "alive" : "dead");
        return 1;
    }
    snprintf(error, error_size, "Crypto.%s received invalid arguments", method);
    return 0;
}

static void sql_failure(SqliteState *state, sqlite3 *database,
    int status, const char *message) {
    state->sql_error_code = status & 0xff;
    state->sql_error_extended = status;
    if (database != NULL && sqlite3_errcode(database) == state->sql_error_code)
        state->sql_error_extended = sqlite3_extended_errcode(database);
    snprintf(state->sql_error, sizeof(state->sql_error), "%s",
        message != NULL ? message : database != NULL ? sqlite3_errmsg(database)
                                                     : sqlite3_errstr(status));
}

static void sql_success(SqliteState *state) {
    state->sql_error_code = 0;
    state->sql_error_extended = 0;
    state->sql_error[0] = '\0';
}

static WebDatabase *find_database(SqliteState *state, const char *text) {
    uint64_t handle;
    size_t index;
    if (text == NULL || strncmp(text, "sqlite:db:", 10) != 0 ||
        !parse_positive(text + 10, UINT64_MAX, &handle)) return NULL;
    for (index = 0; index < MAX_DATABASES; index++)
        if (state->connections[index].handle == handle)
            return &state->connections[index];
    return NULL;
}

static WebStatement *find_statement(SqliteState *state, const char *text) {
    uint64_t handle;
    size_t index;
    if (text == NULL || strncmp(text, "sqlite:st:", 10) != 0 ||
        !parse_positive(text + 10, UINT64_MAX, &handle)) return NULL;
    for (index = 0; index < MAX_STATEMENTS; index++)
        if (state->statements[index].handle == handle)
            return &state->statements[index];
    return NULL;
}

static int is_absolute(const char *path) {
    return path[0] == '/' || path[0] == '\\' ||
        (path[0] != '\0' && path[1] == ':');
}

static char *database_path(const char *project_root, const char *path) {
    size_t root_length, path_length;
    char *full;
    if (*path == '\0' || strncmp(path, "file:", 5) == 0) return NULL;
    if (strcmp(path, ":memory:") == 0 || is_absolute(path)) return copy_text(path);
    if (project_root == NULL || *project_root == '\0') return copy_text(path);
    root_length = strlen(project_root);
    path_length = strlen(path);
    if (root_length > SIZE_MAX - path_length - 2) return NULL;
    full = malloc(root_length + path_length + 2);
    if (full == NULL) return NULL;
    memcpy(full, project_root, root_length);
    full[root_length] = '/';
    memcpy(full + root_length + 1, path, path_length + 1);
    return full;
}

static char *open_database(SqliteState *state, const char *project_root,
    const char *path) {
    sqlite3 *database = NULL;
    WebDatabase *entry = NULL;
    char handle[40];
    char *result;
    char *full = database_path(project_root, path);
    size_t index;
    int status;
    if (full == NULL) {
        sql_failure(state, NULL, SQLITE_CANTOPEN, "SQL.open requires a database path or :memory:");
        return copy_text("");
    }
    for (index = 0; index < MAX_DATABASES; index++) {
        if (state->connections[index].handle == 0) {
            entry = &state->connections[index];
            break;
        }
    }
    if (entry == NULL) {
        free(full);
        sql_failure(state, NULL, SQLITE_FULL, "too many open database connections");
        return copy_text("");
    }
    status = sqlite3_open_v2(full, &database,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL);
    free(full);
    if (status == SQLITE_OK) status = sqlite3_extended_result_codes(database, 1);
    if (status == SQLITE_OK) status = sqlite3_busy_timeout(database, 5000);
    if (status == SQLITE_OK)
        status = sqlite3_db_config(database, SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0, NULL);
    if (status == SQLITE_OK)
        status = sqlite3_db_config(database, SQLITE_DBCONFIG_DEFENSIVE, 1, NULL);
    if (status == SQLITE_OK)
        status = sqlite3_db_config(database, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, NULL);
    if (status == SQLITE_OK)
        status = sqlite3_db_config(database, SQLITE_DBCONFIG_ENABLE_FKEY, 1, NULL);
    if (status != SQLITE_OK) {
        sql_failure(state, database, status, NULL);
        if (database != NULL) sqlite3_close(database);
        return copy_text("");
    }
    sqlite3_limit(database, SQLITE_LIMIT_VARIABLE_NUMBER, MAX_SQL_PARAMETERS);
    sqlite3_limit(database, SQLITE_LIMIT_LENGTH, MAX_SQL_RESULT);
    sqlite3_limit(database, SQLITE_LIMIT_SQL_LENGTH, MAX_SQL_RESULT);
    snprintf(handle, sizeof(handle), "sqlite:db:%" PRIu64, state->next_handle);
    result = copy_text(handle);
    if (result == NULL) sqlite3_close(database);
    else {
        entry->handle = state->next_handle++;
        entry->database = database;
    }
    return result;
}

static int track_writes(void *context, int action, const char *first,
    const char *second, const char *database, const char *source) {
    int *writes = context;
    (void)first;
    (void)second;
    (void)database;
    (void)source;
    if (action == SQLITE_INSERT || action == SQLITE_UPDATE || action == SQLITE_DELETE)
        *writes = 1;
    return SQLITE_OK;
}

static int sql_tail_is_empty(const char *tail) {
    while (tail != NULL && *tail != '\0') {
        if (strchr(" \t\r\n\v\f;", *tail) != NULL) tail++;
        else if (tail[0] == '-' && tail[1] == '-') {
            tail += strcspn(tail, "\n");
        } else if (tail[0] == '/' && tail[1] == '*') {
            tail = strstr(tail + 2, "*/");
            if (tail == NULL) return 0;
            tail += 2;
        } else return 0;
    }
    return 1;
}

static WebStatement *prepare_statement(SqliteState *state, WebDatabase *database,
    const char *sql) {
    sqlite3_stmt *statement = NULL;
    const char *remaining = NULL;
    WebStatement *entry = NULL;
    size_t index;
    int status, writes = 0;
    for (index = 0; index < MAX_STATEMENTS; index++) {
        if (state->statements[index].handle == 0) {
            entry = &state->statements[index];
            break;
        }
    }
    if (entry == NULL) {
        sql_failure(state, NULL, SQLITE_FULL, "too many prepared statements");
        return NULL;
    }
    sqlite3_set_authorizer(database->database, track_writes, &writes);
    status = sqlite3_prepare_v3(database->database, sql, -1,
        SQLITE_PREPARE_PERSISTENT, &statement, &remaining);
    sqlite3_set_authorizer(database->database, NULL, NULL);
    if (status != SQLITE_OK) {
        sql_failure(state, database->database, status, NULL);
        return NULL;
    }
    if (statement == NULL) {
        sql_failure(state, NULL, SQLITE_MISUSE, "SQL requires one statement");
        return NULL;
    }
    if (!sql_tail_is_empty(remaining)) {
        sqlite3_finalize(statement);
        sql_failure(state, NULL, SQLITE_MISUSE, "SQL permits only one statement per call");
        return NULL;
    }
    entry->handle = state->next_handle++;
    entry->owner = database;
    entry->statement = statement;
    entry->returns_written_rows = writes && sqlite3_column_count(statement) != 0;
    memset(entry->bound, 0, sizeof(entry->bound));
    return entry;
}

static int finish_statement(WebStatement *entry) {
    int status = sqlite3_finalize(entry->statement);
    memset(entry, 0, sizeof(*entry));
    return status;
}

static int is_integer(const char *text) {
    const char *first;
    if (*text == '-') text++;
    first = text;
    while (is_digit(*text)) text++;
    return first != text && *text == '\0';
}

static int bind_parameter(SqliteState *state, WebStatement *entry,
    int parameter, const char *value, ZSharpWebDataKind kind, const char *format) {
    sqlite3_stmt *statement = entry->statement;
    int status = SQLITE_MISUSE;
    if (parameter <= 0 || parameter > sqlite3_bind_parameter_count(statement)) {
        sql_failure(state, NULL, SQLITE_RANGE, "unknown SQL parameter");
        return 0;
    }
    if (format != NULL) {
        size_t length;
        unsigned char *blob = kind == ZSHARP_WEB_DATA_TEXT && value != NULL
            && strcmp(format, "blob") == 0 ? decode_hex(value, &length) : NULL;
        if (blob != NULL) {
            status = sqlite3_bind_blob64(statement, parameter, blob, length, SQLITE_TRANSIENT);
            free(blob);
        } else {
            sql_failure(state, NULL, SQLITE_MISMATCH, "SQL blob binding requires hexadecimal text");
            return 0;
        }
    } else if (kind == ZSHARP_WEB_DATA_NULL) {
        status = sqlite3_bind_null(statement, parameter);
    } else if (kind == ZSHARP_WEB_DATA_STATUS && value != NULL) {
        status = sqlite3_bind_int(statement, parameter, strcmp(value, "alive") == 0);
    } else if (kind == ZSHARP_WEB_DATA_TEXT && value != NULL) {
        status = sqlite3_bind_text64(statement, parameter, value, strlen(value),
            SQLITE_TRANSIENT, SQLITE_UTF8);
    } else if (kind == ZSHARP_WEB_DATA_NUMBER && value != NULL) {
        char *end;
        errno = 0;
        if (is_integer(value)) {
            intmax_t integer = strtoimax(value, &end, 10);
            if (errno == ERANGE || *end != '\0' || integer < INT64_MIN || integer > INT64_MAX) {
                sql_failure(state, NULL, SQLITE_RANGE,
                    "SQL integer exceeds signed 64-bit range; bind as text to keep every digit");
                return 0;
            }
            status = sqlite3_bind_int64(statement, parameter, (sqlite3_int64)integer);
        } else {
            double number = strtod(value, &end);
            if (errno == ERANGE || end == value || *end != '\0' || !isfinite(number)) {
                sql_failure(state, NULL, SQLITE_RANGE, "SQL real exceeds finite binary64 range");
                return 0;
            }
            status = sqlite3_bind_double(statement, parameter, number);
        }
    }
    if (status != SQLITE_OK) {
        sql_failure(state, entry->owner->database, status, NULL);
        return 0;
    }
    entry->bound[parameter - 1] = 1;
    return 1;
}

typedef struct SqlJson {
    char *text;
    size_t length;
    size_t capacity;
    int status;
} SqlJson;

static void json_add(SqlJson *json, const char *text, size_t length) {
    size_t needed, capacity;
    char *larger;
    if (json->status != SQLITE_OK) return;
    if (length > MAX_SQL_RESULT - json->length - 1) {
        json->status = SQLITE_TOOBIG;
        return;
    }
    needed = json->length + length + 1;
    if (needed > json->capacity) {
        capacity = json->capacity == 0 ? 256 : json->capacity;
        while (capacity < needed) capacity *= 2;
        larger = realloc(json->text, capacity);
        if (larger == NULL) {
            json->status = SQLITE_NOMEM;
            return;
        }
        json->text = larger;
        json->capacity = capacity;
    }
    memcpy(json->text + json->length, text, length);
    json->length += length;
    json->text[json->length] = '\0';
}

static void json_text(SqlJson *json, const char *text) {
    json_add(json, text, strlen(text));
}

static size_t utf8_sequence(const unsigned char *text, size_t remaining) {
    unsigned char first = text[0], second;
    size_t width;
    if (first < 0x80) return 1;
    if (first >= 0xc2 && first <= 0xdf) width = 2;
    else if (first >= 0xe0 && first <= 0xef) width = 3;
    else if (first >= 0xf0 && first <= 0xf4) width = 4;
    else return 0;
    if (width > remaining) return 0;
    second = text[1];
    if (second < 0x80 || second > 0xbf ||
        (first == 0xe0 && second < 0xa0) ||
        (first == 0xed && second > 0x9f) ||
        (first == 0xf0 && second < 0x90) ||
        (first == 0xf4 && second > 0x8f)) return 0;
    if (width >= 3 && (text[2] < 0x80 || text[2] > 0xbf)) return 0;
    if (width == 4 && (text[3] < 0x80 || text[3] > 0xbf)) return 0;
    return width;
}

static void json_string(SqlJson *json, const unsigned char *text, size_t length) {
    size_t index = 0;
    json_add(json, "\"", 1);
    while (index < length && json->status == SQLITE_OK) {
        unsigned char byte = text[index];
        if (byte == '"' || byte == '\\') {
            char escaped[2] = {'\\', (char)byte};
            json_add(json, escaped, sizeof(escaped));
        } else if (byte < 0x20) {
            char escaped[7];
            snprintf(escaped, sizeof(escaped), "\\u%04x", (unsigned)byte);
            json_add(json, escaped, 6);
        } else if (byte < 0x80) {
            json_add(json, (const char *)text + index, 1);
        } else {
            size_t width = utf8_sequence(text + index, length - index);
            if (width == 0) json_text(json, "\\ufffd");
            else {
                json_add(json, (const char *)text + index, width);
                index += width - 1;
            }
        }
        index++;
    }
    json_add(json, "\"", 1);
}

static void json_integer(SqlJson *json, int64_t number) {
    char text[32];
    snprintf(text, sizeof(text), "%" PRId64, number);
    json_text(json, text);
}

static void json_error(SqlJson *json, const SqliteState *state) {
    if (state->sql_error_code == 0) {
        json_text(json, "null");
        return;
    }
    json_text(json, "{\"code\":");
    json_integer(json, state->sql_error_code);
    json_text(json, ",\"extendedCode\":");
    json_integer(json, state->sql_error_extended);
    json_text(json, ",\"message\":");
    json_string(json, (const unsigned char *)state->sql_error, strlen(state->sql_error));
    json_text(json, "}");
}

static char *query_failure(SqliteState *state) {
    SqlJson json = {0};
    json_text(&json, "{\"ok\":false,\"error\":");
    json_error(&json, state);
    json_text(&json, "}");
    if (json.status == SQLITE_OK) return json.text;
    free(json.text);
    return NULL;
}

static void json_column(SqlJson *json, sqlite3_stmt *statement, int column) {
    int type = sqlite3_column_type(statement, column);
    if (type == SQLITE_NULL) json_text(json, "null");
    else if (type == SQLITE_INTEGER) {
        json_integer(json, sqlite3_column_int64(statement, column));
    } else if (type == SQLITE_FLOAT) {
        double number = sqlite3_column_double(statement, column);
        char text[64];
        if (!isfinite(number)) {
            json_text(json, number < 0 ? "{\"real\":\"-Infinity\"}" : "{\"real\":\"Infinity\"}");
            return;
        }
        sqlite3_snprintf(sizeof(text), text, "%!.17g", number);
        json_text(json, text);
    } else if (type == SQLITE_TEXT) {
        const unsigned char *text = sqlite3_column_text(statement, column);
        int bytes = sqlite3_column_bytes(statement, column);
        if (text == NULL) json->status = SQLITE_NOMEM;
        else json_string(json, text, (size_t)bytes);
    } else {
        const unsigned char *blob = sqlite3_column_blob(statement, column);
        int length = sqlite3_column_bytes(statement, column);
        char *encoded = blob == NULL && length != 0
            ? NULL : encode_hex(blob, (size_t)length);
        if (encoded == NULL) json->status = SQLITE_NOMEM;
        else {
            json_text(json, "{\"blobHex\":\"");
            json_add(json, encoded, (size_t)length * 2);
            json_text(json, "\"}");
        }
        free(encoded);
    }
}

static char *run_statement(SqliteState *state, WebStatement *entry) {
    sqlite3_stmt *statement = entry->statement;
    sqlite3 *database = entry->owner->database;
    SqlJson json = {0};
    size_t rows = 0;
    char savepoint[64], release[80], undo[96];
    int savepoint_active = 0;
    int columns = sqlite3_column_count(statement), column;
    int count = sqlite3_bind_parameter_count(statement);
    int status, reset_status;
    for (column = 0; column < count; column++) {
        if (entry->bound[column]) continue;
        sql_failure(state, NULL, SQLITE_RANGE, "every SQL parameter must be bound before running");
        return query_failure(state);
    }
    json_text(&json, "{\"ok\":true,\"columns\":[");
    for (column = 0; column < columns; column++) {
        const char *name = sqlite3_column_name(statement, column);
        if (name == NULL) {
            json.status = SQLITE_NOMEM;
            break;
        }
        if (column != 0) json_add(&json, ",", 1);
        json_string(&json, (const unsigned char *)name, strlen(name));
    }
    json_text(&json, "],\"rows\":[");
    if (entry->returns_written_rows && json.status == SQLITE_OK) {
        snprintf(savepoint, sizeof(savepoint), "SAVEPOINT zsharp_result_%" PRIu64, entry->handle);
        snprintf(release, sizeof(release), "RELEASE zsharp_result_%" PRIu64, entry->handle);
        snprintf(undo, sizeof(undo), "ROLLBACK TO zsharp_result_%" PRIu64, entry->handle);
        status = sqlite3_exec(database, savepoint, NULL, NULL, NULL);
        if (status != SQLITE_OK) {
            sql_failure(state, database, status, NULL);
            free(json.text);
            return query_failure(state);
        }
        savepoint_active = 1;
    }
    status = json.status;
    while (json.status == SQLITE_OK && (status = sqlite3_step(statement)) == SQLITE_ROW) {
        if (rows == MAX_SQL_ROWS) {
            json.status = SQLITE_TOOBIG;
            break;
        }
        if (rows++ != 0) json_add(&json, ",", 1);
        json_add(&json, "[", 1);
        for (column = 0; column < columns; column++) {
            if (column != 0) json_add(&json, ",", 1);
            json_column(&json, statement, column);
        }
        json_add(&json, "]", 1);
    }
    if (status == SQLITE_DONE && json.status == SQLITE_OK) {
        json_text(&json, "],\"changes\":");
        json_integer(&json, sqlite3_stmt_readonly(statement) ? 0 : sqlite3_changes64(database));
        json_text(&json, ",\"lastInsertId\":");
        json_integer(&json, sqlite3_last_insert_rowid(database));
        json_text(&json, "}");
    }
    if (json.status != SQLITE_OK)
        sql_failure(state, NULL, json.status, json.status == SQLITE_TOOBIG
            ? "SQL query exceeded 10,000 rows or 8 MiB; request a smaller result" : NULL);
    else if (status != SQLITE_DONE) sql_failure(state, database, status, NULL);
    reset_status = sqlite3_reset(statement);
    if (state->sql_error_code == 0 && reset_status != SQLITE_OK)
        sql_failure(state, database, reset_status, NULL);
    if (savepoint_active) {
        if (state->sql_error_code == 0) {
            status = sqlite3_exec(database, release, NULL, NULL, NULL);
            if (status != SQLITE_OK) sql_failure(state, database, status, NULL);
        }
        if (state->sql_error_code != 0) {
            if (sqlite3_exec(database, undo, NULL, NULL, NULL) == SQLITE_OK)
                sqlite3_exec(database, release, NULL, NULL, NULL);
        }
    }
    if (state->sql_error_code == 0) return json.text;
    free(json.text);
    return query_failure(state);
}

static char *execute_sql(SqliteState *state, WebDatabase *database,
    const char *sql, const char *const *args, const ZSharpWebDataKind *kinds,
    size_t argc) {
    WebStatement *entry = prepare_statement(state, database, sql);
    char *result = NULL;
    size_t index;
    if (entry == NULL) return query_failure(state);
    if ((size_t)sqlite3_bind_parameter_count(entry->statement) != argc) {
        sql_failure(state, NULL, SQLITE_RANGE, "SQL parameter count does not match argument count");
    } else {
        for (index = 0; index < argc; index++)
            if (!bind_parameter(state, entry, (int)(index + 1), args[index], kinds[index], NULL))
                break;
        if (index == argc) result = run_statement(state, entry);
    }
    finish_statement(entry);
    return result == NULL && state->sql_error_code != 0 ? query_failure(state) : result;
}

static int sql_arity(const char *method, size_t argc) {
    if (strcmp(method, "error") == 0) return argc == 0;
    if (strcmp(method, "open") == 0) return argc == 1 || argc == 2;
    if (strcmp(method, "bind") == 0) return argc == 3 || argc == 4;
    if (strcmp(method, "prepare") == 0) return argc == 2;
    if (strcmp(method, "execute") == 0) return argc >= 2 && argc <= 32;
    return argc == 1 && (strcmp(method, "close") == 0 || strcmp(method, "begin") == 0 ||
        strcmp(method, "commit") == 0 || strcmp(method, "rollback") == 0 ||
        strcmp(method, "reset") == 0 || strcmp(method, "finalize") == 0 ||
        strcmp(method, "run") == 0);
}

static int sqlite_call(void *driver_state, const char *project_root,
    const char *method, const char *const *args, const ZSharpWebDataKind *kinds,
    size_t argc, char **result, char *error, size_t error_size) {
    SqliteState *state = driver_state;
    WebDatabase *database;
    WebStatement *entry;
    int status;
    if (!sql_arity(method, argc) || (argc > 0 && !valid_text(args[0], kinds[0]))) {
        snprintf(error, error_size, "SQL.%s received invalid arguments", method);
        return 0;
    }
    if (strcmp(method, "error") == 0) {
        SqlJson json = {0};
        json_error(&json, state);
        if (json.status == SQLITE_OK) *result = json.text;
        else free(json.text);
        return 1;
    }
    sql_success(state);
    if (strcmp(method, "open") == 0) {
        if (argc == 2 && (!valid_text(args[1], kinds[1]) || strcmp(args[1], "sqlite") != 0)) {
            sql_failure(state, NULL, SQLITE_MISUSE, "unsupported SQL database engine");
            *result = copy_text("");
        } else *result = open_database(state, project_root, args[0]);
        return 1;
    }
    if (strcmp(method, "bind") == 0 || strcmp(method, "run") == 0 ||
        strcmp(method, "reset") == 0 || strcmp(method, "finalize") == 0) {
        int returns_result = strcmp(method, "run") == 0;
        entry = find_statement(state, args[0]);
        if (entry == NULL) {
            sql_failure(state, NULL, SQLITE_MISUSE, "unknown or closed SQL statement");
            *result = returns_result ? query_failure(state) : copy_text("dead");
            return 1;
        }
        if (returns_result) {
            *result = run_statement(state, entry);
            return 1;
        }
        if (strcmp(method, "bind") == 0) {
            uint64_t number;
            int parameter = 0;
            if (kinds[1] == ZSHARP_WEB_DATA_NUMBER &&
                parse_positive(args[1], MAX_SQL_PARAMETERS, &number))
                parameter = (int)number;
            else if (valid_text(args[1], kinds[1]))
                parameter = sqlite3_bind_parameter_index(entry->statement, args[1]);
            if (argc == 4 && !valid_text(args[3], kinds[3])) {
                sql_failure(state, NULL, SQLITE_MISMATCH, "SQL binding format must be text");
                *result = copy_text("dead");
            } else {
                int bound = bind_parameter(state, entry, parameter, args[2], kinds[2],
                    argc == 4 ? args[3] : NULL);
                *result = copy_text(bound ? "alive" : "dead");
            }
            return 1;
        }
        database = entry->owner;
        if (strcmp(method, "reset") == 0) {
            status = sqlite3_reset(entry->statement);
            if (status == SQLITE_OK) status = sqlite3_clear_bindings(entry->statement);
            if (status == SQLITE_OK) memset(entry->bound, 0, sizeof(entry->bound));
        } else status = finish_statement(entry);
        if (status != SQLITE_OK) sql_failure(state, database->database, status, NULL);
        *result = copy_text(status == SQLITE_OK ? "alive" : "dead");
        return 1;
    }
    database = find_database(state, args[0]);
    if (database == NULL)
        sql_failure(state, NULL, SQLITE_MISUSE, "unknown or closed SQL connection");
    if (strcmp(method, "prepare") == 0) {
        char handle[40];
        if (database != NULL && !valid_text(args[1], kinds[1]))
            sql_failure(state, NULL, SQLITE_MISMATCH, "SQL statement must be text");
        entry = state->sql_error_code == 0 ? prepare_statement(state, database, args[1]) : NULL;
        if (entry == NULL) *result = copy_text("");
        else {
            snprintf(handle, sizeof(handle), "sqlite:st:%" PRIu64, entry->handle);
            *result = copy_text(handle);
            if (*result == NULL) finish_statement(entry);
        }
        return 1;
    }
    if (strcmp(method, "execute") == 0) {
        if (database != NULL && !valid_text(args[1], kinds[1]))
            sql_failure(state, NULL, SQLITE_MISMATCH, "SQL statement must be text");
        *result = state->sql_error_code == 0
            ? execute_sql(state, database, args[1], args + 2, kinds + 2, argc - 2)
            : query_failure(state);
        return 1;
    }
    if (database != NULL) {
        if (strcmp(method, "close") == 0) {
            status = sqlite3_close(database->database);
            if (status == SQLITE_OK) memset(database, 0, sizeof(*database));
        } else {
            const char *command = strcmp(method, "begin") == 0 ? "BEGIN IMMEDIATE"
                : strcmp(method, "commit") == 0 ? "COMMIT" : "ROLLBACK";
            status = sqlite3_exec(database->database, command, NULL, NULL, NULL);
        }
        if (status != SQLITE_OK) sql_failure(state, database->database, status, NULL);
    }
    *result = copy_text(state->sql_error_code == 0 ? "alive" : "dead");
    return 1;
}

static void *sqlite_state_create(void) {
    SqliteState *state = calloc(1, sizeof(*state));
    if (state != NULL) state->next_handle = 1;
    return state;
}

static void sqlite_state_destroy(void *driver_state) {
    SqliteState *state = driver_state;
    size_t index;
    if (state == NULL) return;
    for (index = 0; index < MAX_STATEMENTS; index++)
        if (state->statements[index].handle != 0)
            finish_statement(&state->statements[index]);
    for (index = 0; index < MAX_DATABASES; index++)
        if (state->connections[index].handle != 0)
            sqlite3_close(state->connections[index].database);
    free(state);
}

typedef struct SqlDriver {
    const char *name;
    void *(*create)(void);
    void (*destroy)(void *);
    int (*call)(void *, const char *, const char *, const char *const *,
        const ZSharpWebDataKind *, size_t, char **, char *, size_t);
} SqlDriver;

static const SqlDriver sql_drivers[] = {
    {"sqlite", sqlite_state_create, sqlite_state_destroy, sqlite_call}
};

struct ZSharpWebData {
    void *driver_states[sizeof(sql_drivers) / sizeof(sql_drivers[0])];
    size_t latest_driver;
};

/* All opaque connection and statement handles carry their driver name. */
static size_t select_sql_driver(const ZSharpWebData *state,
    const char *method, size_t argc, const char *const *args,
    const ZSharpWebDataKind *kinds) {
    const char *prefix = NULL;
    size_t length = 0, index;
    if (strcmp(method, "error") == 0) return state->latest_driver;
    if (strcmp(method, "open") == 0) {
        if (argc == 2 && valid_text(args[1], kinds[1])) {
            prefix = args[1];
            length = strlen(prefix);
        }
    } else if (argc != 0 && valid_text(args[0], kinds[0])) {
        const char *end = strchr(args[0], ':');
        if (end != NULL) {
            prefix = args[0];
            length = (size_t)(end - prefix);
        }
    }
    if (prefix != NULL) {
        for (index = 0; index < sizeof(sql_drivers) / sizeof(sql_drivers[0]); index++) {
            if (strlen(sql_drivers[index].name) == length &&
                memcmp(sql_drivers[index].name, prefix, length) == 0) return index;
        }
    }
    /* The default driver supplies normal structured errors for invalid handles
       or unsupported engine names. */
    return 0;
}

int zsharp_web_data_call(ZSharpWebData **state, const char *project_root,
    const char *operation, const char *const *args,
    const ZSharpWebDataKind *kinds, size_t argc, char **result,
    char *error, size_t error_size) {
    int ok;
    *result = NULL;
    if (strncmp(operation, "Crypto.", 7) == 0) {
        ok = crypto_call(operation + 7, args, kinds, argc, result, error, error_size);
    } else if (strncmp(operation, "SQL.", 4) == 0) {
        const SqlDriver *driver;
        size_t index;
        if (*state == NULL) *state = calloc(1, sizeof(**state));
        if (*state == NULL) {
            snprintf(error, error_size, "could not allocate native SQL state");
            return 0;
        }
        index = select_sql_driver(*state, operation + 4, argc, args, kinds);
        driver = &sql_drivers[index];
        if ((*state)->driver_states[index] == NULL)
            (*state)->driver_states[index] = driver->create();
        if ((*state)->driver_states[index] == NULL) {
            snprintf(error, error_size, "could not allocate %s driver state", driver->name);
            return 0;
        }
        (*state)->latest_driver = index;
        ok = driver->call((*state)->driver_states[index], project_root, operation + 4,
            args, kinds, argc, result, error, error_size);
    } else {
        snprintf(error, error_size, "unknown native data operation");
        return 0;
    }
    if (*result == NULL) {
        if (error_size != 0 && error[0] == '\0')
            snprintf(error, error_size, "%s failed", operation);
        return 0;
    }
    return ok;
}

void zsharp_web_data_destroy(ZSharpWebData *state) {
    size_t index;
    if (state == NULL) return;
    for (index = 0; index < sizeof(sql_drivers) / sizeof(sql_drivers[0]); index++)
        if (state->driver_states[index] != NULL)
            sql_drivers[index].destroy(state->driver_states[index]);
    free(state);
}
