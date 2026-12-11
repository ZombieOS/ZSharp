# Native data and cryptography in Gen 2

Import `ZSharp.Crypto()` for hashing, verification and secure randomness. Import `ZSharp.SQL()` for SQLite connections and prepared statements. The native ZVM provides both imports.

## Cryptography

| Call | Result |
| --- | --- |
| `Crypto.sha256(Message)` or `Crypto.sha512(Message)` | Lowercase hex digest. Pass `"hex"` as the second argument to hash bytes encoded as hex. |
| `Crypto.hmacSHA256(Key, Message)` or `Crypto.hmacSHA512(Key, Message)` | Lowercase hex HMAC. The optional third argument controls message encoding and the optional fourth controls key encoding. Both accept `"text"` and `"hex"`. |
| `Crypto.equal(ExpectedHex, ReceivedHex)` | `alive` for equal decoded bytes. Comparison of valid, equal-length digests is constant-time. Malformed hex and unequal lengths return `dead`. |
| `Crypto.randomBytes(32)` | 32 random bytes in lowercase hex. Accepts 1 to 4,096 bytes. |
| `Crypto.token()` or `Crypto.token(32)` | URL-safe lowercase hex token. Defaults to 32 random bytes and accepts 16 to 4,096 bytes. |
| `Crypto.passwordHash(Password)` | Salted PBKDF2-HMAC-SHA256 hash with 600,000 iterations and a random salt. Store the entire returned string. |
| `Crypto.passwordVerify(Password, StoredHash)` | `alive` when the password verifies, and `dead` for a wrong password or a malformed hash. |

Text inputs are hashed as UTF-8. For binary payloads use hex encoding to preserve all bytes, including zero. The crypto implementation delegates to Mbed TLS.

## SQLite

`SQL.open(":memory:")` creates an in-memory database. A relative path opens a file in the current project, and an absolute path may point to a separate data directory. The optional engine argument is `"sqlite"`. Each VM execution owns its connections and statements. Use the same connection for all operations in a transaction.

| Call | Result |
| --- | --- |
| `SQL.open(Path)` or `SQL.open(Path, "sqlite")` | Connection handle, or empty text on failure. |
| `SQL.execute(Database, "SELECT ... WHERE id = ?", Id)` | JSON text with either the query result or a structured error. Bind values separately from SQL text. |
| `SQL.prepare(Database, Query)` | Statement handle, or empty text on failure. |
| `SQL.bind(Statement, 1, Value)` or `SQL.bind(Statement, ":name", Value)` | `alive` if the parameter was bound. Positional parameters are one-based. Use the full placeholder name for named parameters. |
| `SQL.bind(Statement, 1, DataHex, "blob")` | `alive` if hexadecimal text was bound as a binary BLOB. |
| `SQL.run(Statement)` | JSON result. It rewinds the statement and retains its bound values so it can be run again. |
| `SQL.reset(Statement)` or `SQL.finalize(Statement)` | `alive` on success. Reset clears bindings, while finalize releases the statement. |
| `SQL.begin(Database)`, `SQL.commit(Database)`, `SQL.rollback(Database)` | `alive` on success. Begin starts an immediate write transaction. |
| `SQL.close(Database)` | `alive` on success. Finalize outstanding statements first. |
| `SQL.error()` | The last SQL error in this execution as a JSON object, or `null`. Read it before calling another SQL operation. |

Bind text for arbitrary-precision decimal values. Whole Z# numbers within SQLite’s signed 64-bit range are bound without losing precision, and fractional numbers are bound as binary64. A `status` binds as `1` or `0`, while `null` binds as SQL NULL. BLOB result values use `{"blobHex":"..."}`. Nonfinite real results use `{"real":"Infinity"}` or `{"real":"-Infinity"}`.

Result rows follow the `columns` order, so duplicate column labels remain distinguishable. `SQL.execute` and `SQL.run` return an object shaped like this.

```json
{"ok":true,"columns":["id","label"],"rows":[[1,"hello"]],"changes":0,"lastInsertId":1}
```

Import `ZSharp.JSON()` and read query values through dynamic JSON.

```zsharp
JSON Results = JSON.parse(SQL.execute(Database, "SELECT id, label FROM items")):
if[Results.ok == alive and Results.rows.Length > 0] (
    Print(Results.rows[0][1]):
)
```

On a database failure the result includes `ok: false` and `error` with `code`, `extendedCode`, and `message`. SQL runs one statement per call. Queries returning more than 10,000 rows or 8 MiB fail. For file-backed service deployments, give the database a dedicated directory outside the static public root and the packaged application.

Run `zsharp run examples/native-data/Main.zsharp` from the repository root for an in-memory example.
