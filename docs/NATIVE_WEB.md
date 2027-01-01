# Z# Generation 2 native web

Build with `-DZSHARP_GEN2_PREVIEW=ON` and declare `ZSharp: [2.0.0.0]:`
in the project settings. Run the loopback example with
`zsharp run examples/native-web/Main.zsharp` and use the port printed at
startup. The example uses local demo identity and provides route, binary echo,
rounding, session and shutdown handlers.

## Environment

```zsharp
import ZSharp.ENV():

text Secret = ENV.get("Secret_1", "1.env"):
status IsConfigured = ENV.has("Secret_1", "1.env"):
```

The operating-system environment takes precedence. Omit the file argument to
read only the environment. An optional project-relative dotenv file supports
blank lines, comments, single- and double-quoted values, and equals signs
within values. The last definition wins. A missing value returns empty text.
`ENV.has` distinguishes a defined empty value from an absent value. A malformed
file raises an error with the line number and keeps its contents out of the
diagnostic. Package collection excludes `.env`, `*.env` and their variants.

## HTTP server

```zsharp
import ZSharp.Server():

noticed brain Start[] (
 Server.middleware([Main:Main:Access]):
 Server.route("GET", "/hello/:name", [Main:Main:Hello]):
 Server.listen("127.0.0.1", 8080, "public", 8, 1048576, 15000):
)

noticed brain Access[] (
 Server.setHeader("X-Service", "example"):
)

noticed brain Hello[] (
 Server.setHeader("Content-Type", "text/plain; charset=utf-8"):
 Server.respond(200, "Hello " + Server.param("name")):
)
```

- Listen arguments are IP address, port, optional public directory, worker
  count, maximum request body bytes, and request timeout in milliseconds.
  Port zero selects a free port. `Server.port()` returns the bound port.
- Register routes and middleware before listening. Handlers are public
  zero-argument brains. Register GET, POST, PUT, PATCH, DELETE, HEAD, OPTIONS,
  or use `"*"` to match any supported method. HEAD can reuse a GET route.
  Each middleware runs before the route and can send the response itself.
- `Server.method()`, `Server.path()`, `Server.param("name")`,
  `Server.query("name")`, `Server.header("Name")` and `Server.requestId()` read
  the active request. `Server.bodyHex()` returns the exact payload bytes in
  hex. Use `Server.body()` for text and `Server.respondHex(status, data)` for
  a binary response. Set response headers before responding.
- CivetWeb executes Z# request chains concurrently using its bounded worker
  pool. Each request has one isolated VM cache shared by its middleware and
  route. Database resources close when the request finishes. An
  uncaught handler error returns 500 and leaves the listener available.
  Request deadlines interrupt Z# instructions between operations. A blocking
  native call must return before the VM can check its deadline again.
- `Server.stop()` stops accepting new work and drains accepted requests.
  Terminate TLS at a reverse proxy and bind the runtime to a private address
  such as loopback. Forward requests with their original payload bytes and
  apply request duration and connection limits at the proxy as well.
- The static directory is explicit, uses an extension allowlist, and rejects
  dotenv, hidden paths, and filesystem links out of the public root. The
  host serves a `.zsharp` source file only if it imports `ZSharp.Browser()`.
  Keep backend sources, credentials, and databases outside the public tree.

## Sessions

`Session.configure("cookie-name", 3600, alive, "Lax")` optionally sets the cookie
name, lifetime in seconds, Secure flag, and SameSite mode before listening.
The default is `__Host-zsharp` with Secure, HttpOnly, SameSite=Lax, and Path=/.
Use an insecure cookie only for local HTTP development.

After authenticating a user, call `Session.start(UserId)`. It sets the cookie
and returns a separate CSRF token. Read identity with `Session.user()` and
check a specific identity with `Session.authorized(UserId)`. Use
`Session.verifyCSRF(Server.header("X-CSRF"))` before a cookie-authenticated
write. `Session.rotate()` replaces the cookie and CSRF token.
`Session.invalidate()` ends the session. A request can commit one session
change. The session store is memory-only and scoped to one server process.
Using several replicas requires a shared session backend or request affinity.
If two requests try to rotate or invalidate the same session at once, the
stale change gets HTTP 409 and no replacement cookie.

## Exceptions and cleanup

```zsharp
try (
 throw("could not complete operation"):
) catch[Failure] (
 Print(Failure):
) finally (
 Print("cleanup"):
)
```

Use a catch block, a finally block, or both. Catch receives the error message as
text. Finally runs on normal completion, exceptions, and a `feed` or loop jump
leaving the block. Uncaught errors propagate to the caller. Avoid throwing a
new error or returning from cleanup unless you intend to replace the pending
error or return value. Close long-lived resources explicitly in finally.
These structured exception blocks currently run in native ZVM.

## Rounding and structured logs

`Numeric.round(value, places[, mode])` and
`Numeric.divide(left, right, places[, mode])` require `import ZSharp.Numeric():`.
Use 0–1000 decimal places and `"half-even"` (default), `"half-up"`,
`"down"` (toward zero), `"floor"`, or `"ceiling"`. The operations work on exact
decimal values. Use zero places for whole minor units and keep the existing
`/` operator for legacy division behavior.

With `import ZSharp.Log():`, `Log.write("info", Message[, RequestId]):` writes
UTC JSON lines to stderr. Levels are `debug`, `info`, `warn`, and `error`.
HTTP handlers receive the server's request ID automatically. Register exact
sensitive values with `Log.redact(Secret):` before logging. Redaction applies
to messages and manually supplied request IDs. Avoid logging authorization
headers, cookies, and complete request bodies.
