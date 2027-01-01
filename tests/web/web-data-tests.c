#include "web/web_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static ZSharpWebData *state;

static char *invoke(const char *operation, size_t argc, const char *const *args,
                    const ZSharpWebDataKind *kinds) {
    char error[512] = "";
    char *result = NULL;
    if (!zsharp_web_data_call(&state, ".", operation, args, kinds, argc,
            &result, error, sizeof(error))) {
        fprintf(stderr, "%s failed: %s\n", operation, error);
        zsharp_web_data_destroy(state);
        exit(1);
    }
    return result;
}

static void require_text(const char *operation, char *result, const char *expected) {
    if (strcmp(result, expected) != 0) {
        fprintf(stderr, "%s returned %s, expected %s\n", operation, result, expected);
        zsharp_web_data_destroy(state);
        exit(1);
    }
    free(result);
}

static void require_contains(const char *operation, char *result, const char *expected) {
    if (strstr(result, expected) == NULL) {
        fprintf(stderr, "%s returned %s, expected it to contain %s\n", operation, result, expected);
        zsharp_web_data_destroy(state);
        exit(1);
    }
    free(result);
}

static char *one_text(const char *operation, const char *text) {
    const char *args[] = {text};
    const ZSharpWebDataKind kinds[] = {ZSHARP_WEB_DATA_TEXT};
    return invoke(operation, 1, args, kinds);
}

static char *two_text(const char *operation, const char *left, const char *right) {
    const char *args[] = {left, right};
    const ZSharpWebDataKind kinds[] = {ZSHARP_WEB_DATA_TEXT, ZSHARP_WEB_DATA_TEXT};
    return invoke(operation, 2, args, kinds);
}

static void test_crypto(void) {
    char *password_hash, *other_hash, *token, *other_token;
    const char *args[] = {"1"};
    const ZSharpWebDataKind numeric[] = {ZSHARP_WEB_DATA_NUMBER};
    require_text("SHA-256", one_text("Crypto.sha256", "abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    require_text("SHA-512", one_text("Crypto.sha512", "abc"),
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
        "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    require_text("HMAC-SHA256", two_text("Crypto.hmacSHA256", "Jefe", "what do ya want for nothing?"),
        "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    require_text("HMAC-SHA512", two_text("Crypto.hmacSHA512", "Jefe", "what do ya want for nothing?"),
        "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea250554"
        "9758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737");
    {
        const char *hex_args[] = {"4a656665", "what do ya want for nothing?", "text", "hex"};
        const ZSharpWebDataKind hex_kinds[] = {ZSHARP_WEB_DATA_TEXT, ZSHARP_WEB_DATA_TEXT,
            ZSHARP_WEB_DATA_TEXT, ZSHARP_WEB_DATA_TEXT};
        require_text("Binary key", invoke("Crypto.hmacSHA256", 4, hex_args, hex_kinds),
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    }
    require_text("Hex input", two_text("Crypto.sha256", "616263", "hex"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    require_text("Equal hex", two_text("Crypto.equal", "0A", "0a"), "alive");
    require_text("Different hex", two_text("Crypto.equal", "0A", "0b"), "dead");
    require_text("Malformed hex", two_text("Crypto.equal", "zz", "zz"), "dead");
    token = invoke("Crypto.randomBytes", 1, args, numeric);
    if (strlen(token) != 2) exit(1);
    free(token);
    token = invoke("Crypto.token", 0, NULL, NULL);
    other_token = invoke("Crypto.token", 0, NULL, NULL);
    if (strlen(token) != 64 || strlen(other_token) != 64 || strcmp(token, other_token) == 0)
        exit(1);
    free(token);
    free(other_token);
    password_hash = one_text("Crypto.passwordHash", "correct-horse-battery-staple");
    other_hash = one_text("Crypto.passwordHash", "correct-horse-battery-staple");
    if (strcmp(password_hash, other_hash) == 0) exit(1);
    require_text("Password match",
        two_text("Crypto.passwordVerify", "correct-horse-battery-staple", password_hash), "alive");
    require_text("Password mismatch",
        two_text("Crypto.passwordVerify", "wrong", password_hash), "dead");
    require_text("Malformed password hash",
        two_text("Crypto.passwordVerify", "wrong", "plaintext"), "dead");
    free(password_hash);
    free(other_hash);
}

static void test_sql(void) {
    char *db = one_text("SQL.open", ":memory:");
    char *statement;
    const char *kinds_sql[] = {db, "INSERT INTO items VALUES (?, ?, ?)",
        "9223372036854775807", "say \"hi\" with unicode", NULL};
    const ZSharpWebDataKind kinds[] = {ZSHARP_WEB_DATA_TEXT, ZSHARP_WEB_DATA_TEXT,
        ZSHARP_WEB_DATA_NUMBER, ZSHARP_WEB_DATA_TEXT, ZSHARP_WEB_DATA_NULL};
    if (*db == '\0') exit(1);
    require_contains("Create table", two_text("SQL.execute", db,
        "CREATE TABLE items(id INTEGER PRIMARY KEY, label TEXT UNIQUE, extra BLOB)"),
        "\"ok\":true");
    require_text("Begin", one_text("SQL.begin", db), "alive");
    require_contains("Insert", invoke("SQL.execute", 5, kinds_sql, kinds),
        "\"lastInsertId\":9223372036854775807");
    require_contains("Read staging", two_text("SQL.execute", db,
        "SELECT id, label, extra FROM items"),
        "[[9223372036854775807,\"say \\\"hi\\\" with unicode\",null]]");
    require_text("Rollback", one_text("SQL.rollback", db), "alive");
    require_contains("Rolled back", two_text("SQL.execute", db, "SELECT id FROM items"), "\"rows\":[]");
    require_text("Begin again", one_text("SQL.begin", db), "alive");
    statement = two_text("SQL.prepare", db, "INSERT INTO items VALUES (1, 'test', :data) RETURNING extra");
    if (*statement == '\0') exit(1);
    require_contains("Unbound parameter", one_text("SQL.run", statement), "\"ok\":false");
    {
        const char *args[] = {statement, ":data", "0001ff", "blob"};
        const ZSharpWebDataKind bind_kinds[] = {ZSHARP_WEB_DATA_TEXT, ZSHARP_WEB_DATA_TEXT,
            ZSHARP_WEB_DATA_TEXT, ZSHARP_WEB_DATA_TEXT};
        require_text("Bind blob", invoke("SQL.bind", 4, args, bind_kinds), "alive");
    }
    require_contains("BLOB round trip", one_text("SQL.run", statement), "{\"blobHex\":\"0001ff\"}");
    require_text("Finalize", one_text("SQL.finalize", statement), "alive");
    free(statement);
    require_text("Commit", one_text("SQL.commit", db), "alive");
    require_contains("Single-statement guard",
        two_text("SQL.execute", db, "SELECT 1; DELETE FROM items"), "\"ok\":false");
    require_contains("Structured error", invoke("SQL.error", 0, NULL, NULL), "\"extendedCode\":21");
    require_contains("Persisted", two_text("SQL.execute", db, "SELECT id FROM items"), "\"rows\":[[1]]");
    require_contains("PRAGMA support", two_text("SQL.execute", db, "PRAGMA journal_mode=WAL"), "\"ok\":true");
    require_contains("Query Unicode", two_text("SQL.execute", db,
        "SELECT char(9731), char(1), char(0)"), "\\u0001");
    require_contains("Duplicate key", two_text("SQL.execute", db,
        "INSERT INTO items VALUES (1, 'other', NULL)"), "\"extendedCode\":1555");
    require_contains("Oversized write result", two_text("SQL.execute", db,
        "WITH RECURSIVE nums(n) AS (VALUES(2) UNION ALL SELECT n+1 FROM nums WHERE n<10002)"
        " INSERT INTO items SELECT n, printf('%d',n), NULL FROM nums RETURNING id"),
        "\"ok\":false");
    require_contains("Oversized write rolled back", two_text("SQL.execute", db,
        "SELECT count(*) FROM items; -- trailing comment"), "\"rows\":[[1]]");
    require_text("Close", one_text("SQL.close", db), "alive");
    free(db);
}

int main(void) {
    test_crypto();
    test_sql();
    zsharp_web_data_destroy(state);
    return 0;
}
