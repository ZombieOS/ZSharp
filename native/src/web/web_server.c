#include "web_server.h"
#include "web_env.h"
#include "web_data.h"
#include "language/parser.h"
#include "web_ops.h"
#include "civetweb.h"

#include <mbedtls/platform_util.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#include <fcntl.h>
typedef SRWLOCK WebMutex;
typedef CONDITION_VARIABLE WebSignal;
#define LOCK(m) AcquireSRWLockExclusive(m)
#define UNLOCK(m) ReleaseSRWLockExclusive(m)
#define WAIT(s,m) SleepConditionVariableSRW(s,m,INFINITE,0)
#define WAKE(s) WakeConditionVariable(s)
#else
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#include <strings.h>
typedef pthread_mutex_t WebMutex;
typedef pthread_cond_t WebSignal;
#define LOCK(m) pthread_mutex_lock(m)
#define UNLOCK(m) pthread_mutex_unlock(m)
#define WAIT(s,m) pthread_cond_wait(s,m)
#define WAKE(s) pthread_cond_signal(s)
#endif

#define MAX_ROUTES 128
#define MAX_MIDDLEWARE 32
#define MAX_HEADERS 24
#define MAX_SESSIONS 1024
#define MAX_REDACTIONS 64
#define MAX_RESPONSE (8u * 1024u * 1024u)
#define MAX_ACTIVE_BODY (32u * 1024u * 1024u)

typedef struct { char *name; char *value; } Header;
typedef struct { char *method; char *pattern; char *target; } Route;
typedef struct {
    time_t expires;
    uint64_t generation;
    char token[65];
    char csrf[65];
    char *user;
} Session;

struct ZSharpWebRequest {
    ZSharpWebServer *server;
    struct mg_connection *connection;
    const struct mg_request_info *info;
    void *context;
    unsigned char *body;
    size_t body_length;
    char *response;
    size_t response_length;
    uint64_t deadline;
    int status;
    const char *pattern;
    Header headers[MAX_HEADERS];
    size_t header_count;
    char id[33];
    Session session_snapshot;
    Session *session;
    Session pending_session;
    size_t session_index;
    uint64_t session_generation;
    int session_changed;
};

struct ZSharpWebServer {
    WebMutex lock;
    WebSignal drained;
    struct mg_context *http;
    size_t active_body;
    int closing, ready, port;
    unsigned long body_limit;
    unsigned long request_timeout;
    ZSharpWebHandler handler;
    void *handler_context;
    ZSharpWebCleanup cleanup;
    char *public_root;
#ifdef _WIN32
    HANDLE public_directory;
#else
    int public_fd;
#endif
    Route routes[MAX_ROUTES];
    size_t route_count;
    char *middleware[MAX_MIDDLEWARE];
    size_t middleware_count;
    char *redactions[MAX_REDACTIONS];
    size_t redaction_count;
    char cookie_name[65];
    unsigned long cookie_ttl;
    int cookie_secure;
    const char *same_site;
    Session sessions[MAX_SESSIONS];
};

static char *copy(const char *text, size_t length) {
    char *out = malloc(length + 1);
    if (out) {
        memcpy(out, text, length);
        out[length] = 0;
    }
    return out;
}

static int fail(char *error, size_t size, const char *message) {
    snprintf(error, size, "%s", message);
    return 0;
}

static uint64_t clock_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
#endif
}

int zsharp_web_request_expired(const ZSharpWebRequest *request) {
    return request != NULL && clock_ms() >= request->deadline;
}

void **zsharp_web_request_context(ZSharpWebRequest *request) {
    return request != NULL ? &request->context : NULL;
}

static int equal_case(const char *left, const char *right) {
#ifdef _WIN32
    return _stricmp(left, right) == 0;
#else
    return strcasecmp(left, right) == 0;
#endif
}

static int token(const char *s) {
    return s && *s && s[strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789!#$%&'*+-.^_`|~")] == 0;
}

static int number(const char *s, unsigned long min, unsigned long max, unsigned long *value) {
    unsigned long n = 0;
    if (!s || !*s) return 0;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || n > max / 10) return 0;
        n = n * 10 + (unsigned long)(*s - '0');
        if (n > max) return 0;
    }
    *value = n;
    return n >= min;
}

static int result_text(char **out, const char *text, char *error, size_t size) {
    *out = copy(text ? text : "", text ? strlen(text) : 0);
    return *out != NULL || fail(error, size, "out of memory");
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void hex_encode(const unsigned char *bytes, size_t length, char *out) {
    const char *digits = "0123456789abcdef";
    for (size_t i = 0; i < length; ++i) {
        *out++ = digits[bytes[i] >> 4];
        *out++ = digits[bytes[i] & 15];
    }
    *out = 0;
}

static int random_hex(char *out, size_t count) {
    unsigned char bytes[32];
    if (count > sizeof(bytes) || !zsharp_crypto_random_bytes(bytes, count)) return 0;
    hex_encode(bytes, count, out);
    mbedtls_platform_zeroize(bytes, sizeof(bytes));
    return 1;
}

static int is_method(const char *method) {
    static const char *const methods[] = {"GET","POST","PUT","PATCH","DELETE","HEAD","OPTIONS"};
    for (size_t i = 0; i < sizeof(methods) / sizeof(*methods); ++i)
        if (strcmp(methods[i], method) == 0) return 1;
    return 0;
}

static int valid_route_pattern(const char *pattern) {
    const char *segment = pattern;
    if (*pattern != '/' || strlen(pattern) > 1024) return 0;
    while (*segment != 0) {
        const char *end = strchr(++segment, '/');
        size_t length = end ? (size_t)(end - segment) : strlen(segment);
        if (*segment == ':') {
            size_t name_length = strspn(segment + 1,
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_");
            if (name_length == 0 || name_length != length - 1) return 0;
        } else {
            for (size_t i = 0; i < length; ++i) {
                unsigned char byte = (unsigned char)segment[i];
                if (byte <= 32 || byte == '?' || byte == '#' || byte == '\\' || byte == 127)
                    return 0;
            }
        }
        if (!end) break;
        segment = end;
    }
    return 1;
}

static int respond(ZSharpWebRequest *request, int status, const void *data, size_t length) {
    if (request->status || length > MAX_RESPONSE) return 0;
    request->response = copy(data, length);
    if (!request->response) return 0;
    request->response_length = length;
    request->status = status;
    return 1;
}

static int header_value(const char *s) {
    if (!s || strlen(s) > 4096) return 0;
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if ((c < 32 && c != '\t') || c == 127) return 0;
    }
    return 1;
}

static int add_header(ZSharpWebRequest *request, const char *name, const char *value) {
    Header *header;
    if (request->status || !token(name) || strlen(name) > 128 || !header_value(value) ||
        equal_case(name, "Connection") || equal_case(name, "Transfer-Encoding") ||
        equal_case(name, "Content-Length") || equal_case(name, "X-Request-ID") ||
        request->header_count >= MAX_HEADERS) return 0;
    header = &request->headers[request->header_count];
    header->name = copy(name, strlen(name));
    header->value = copy(value, strlen(value));
    if (!header->name || !header->value) {
        free(header->name);
        free(header->value);
        return 0;
    }
    ++request->header_count;
    return 1;
}

static void clear_response(ZSharpWebRequest *request) {
    for (size_t i = 0; i < request->header_count; ++i) {
        free(request->headers[i].name);
        free(request->headers[i].value);
    }
    request->header_count = 0;
    free(request->response);
    request->response = NULL;
    request->response_length = 0;
    request->status = 0;
}

static void send_response(ZSharpWebRequest *request) {
    int status = request->status ? request->status : 500;
    int allow_body = status != 204 && status != 304;
    size_t length = allow_body && request->status ? request->response_length : 0;
    mg_printf(request->connection, "HTTP/1.1 %d %s\r\nConnection: close\r\nX-Request-ID: %s\r\nX-Content-Type-Options: nosniff\r\n",
              status, mg_get_response_code_text(request->connection, status), request->id);
    if (allow_body) mg_printf(request->connection, "Content-Length: %lu\r\n", (unsigned long)length);
    for (size_t i = 0; i < request->header_count; ++i)
        mg_printf(request->connection, "%s: %s\r\n", request->headers[i].name, request->headers[i].value);
    mg_write(request->connection, "\r\n", 2);
    if (length && strcmp(request->info->request_method, "HEAD"))
        mg_write(request->connection, request->response, length);
}

static void dispatch_request(ZSharpWebRequest *request);

static int reserve_body(ZSharpWebServer *server, size_t amount) {
    int reserved = 0;
    LOCK(&server->lock);
    if (server->ready && !server->closing && amount <= MAX_ACTIVE_BODY - server->active_body) {
        server->active_body += amount;
        reserved = 1;
    }
    UNLOCK(&server->lock);
    return reserved;
}

static void release_body(ZSharpWebServer *server, size_t amount) {
    LOCK(&server->lock);
    server->active_body -= amount;
    if (server->closing && server->active_body == 0) WAKE(&server->drained);
    UNLOCK(&server->lock);
}

static int server_request(struct mg_connection *conn) {
    const struct mg_request_info *info = mg_get_request_info(conn);
    ZSharpWebServer *server = info->user_data;
    ZSharpWebRequest request = {0};
    unsigned long declared = 0;
    size_t content_lengths = 0;
    size_t allocated;
    unsigned int transfer_encodings = 0;
    int rc, failed = 0;
    request.info = info;
    request.connection = conn;
    request.server = server;
    request.session_index = MAX_SESSIONS;
    request.deadline = clock_ms() + server->request_timeout;
    if (!random_hex(request.id, 16)) return mg_send_http_error(conn, 503, "%s", "Service unavailable"), 503;
    if (!is_method(info->request_method))
        return mg_send_http_error(conn, 405, "%s", "Method not allowed"), 405;
    for (int i = 0; i < info->num_headers; ++i) {
        const struct mg_header *h = &info->http_headers[i];
        if (equal_case(h->name, "Content-Length")) {
            if (!number(h->value, 0, 0x7ffffffful, &declared) || ++content_lengths > 1)
                return mg_send_http_error(conn, 400, "%s", "Invalid body framing"), 400;
        } else if (equal_case(h->name, "Transfer-Encoding")) {
            if (++transfer_encodings > 1 || !equal_case(h->value, "chunked"))
                return mg_send_http_error(conn, 400, "%s", "Invalid body framing"), 400;
        }
    }
    if (content_lengths && transfer_encodings)
        return mg_send_http_error(conn, 400, "%s", "Invalid body framing"), 400;
    if (declared > server->body_limit)
        return mg_send_http_error(conn, 413, "%s", "Body too large"), 413;
    allocated = (transfer_encodings ? server->body_limit : declared) + 2;
    if (!reserve_body(server, allocated))
        return mg_send_http_error(conn, 503, "%s", "Service unavailable"), 503;
    request.body = malloc(allocated);
    if (!request.body) {
        release_body(server, allocated);
        return mg_send_http_error(conn, 503, "%s", "Service unavailable"), 503;
    }
    if (content_lengths || transfer_encodings) {
        size_t limit = transfer_encodings ? server->body_limit + 1 : declared;
        while (request.body_length < limit) {
            rc = mg_read(conn, request.body + request.body_length, limit - request.body_length);
            if (rc <= 0) {
                failed = rc < 0 || !transfer_encodings;
                break;
            }
            request.body_length += (size_t)rc;
        }
    }
    if (failed || request.body_length > server->body_limit) {
        int status = failed ? 400 : 413;
        free(request.body);
        release_body(server, allocated);
        mg_send_http_error(conn, status, "%s", failed ? "Incomplete body" : "Body too large");
        return status;
    }
    request.body[request.body_length] = 0;
    if (zsharp_web_request_expired(&request))
        respond(&request, 408, "Request timed out", 17);
    else dispatch_request(&request);
    send_response(&request);
    rc = request.status ? request.status : 500;
    clear_response(&request);
    free(request.body);
    release_body(server, allocated);
    return rc;
}

static ZSharpWebServer *get_server(ZSharpWebServer **slot) {
    if (!*slot) {
        ZSharpWebServer *server = calloc(1, sizeof(*server));
        if (!server) return NULL;
#ifdef _WIN32
        InitializeSRWLock(&server->lock);
        InitializeConditionVariable(&server->drained);
#else
        if (pthread_mutex_init(&server->lock, NULL) != 0) {
            free(server);
            return NULL;
        }
        if (pthread_cond_init(&server->drained, NULL) != 0) {
            pthread_mutex_destroy(&server->lock);
            free(server);
            return NULL;
        }
#endif
        memcpy(server->cookie_name, "__Host-zsharp", 14);
#ifndef _WIN32
        server->public_fd = -1;
#endif
        server->cookie_ttl = 3600;
        server->cookie_secure = 1;
        server->same_site = "Lax";
        *slot = server;
    }
    return *slot;
}

static int relative_public(const char *s) {
    const char *start = s;
    if (!s || !*s) return 0;
    for (const char *p = s; ; ++p) {
        if (*p == '/' || *p == 0) {
            if (p == start || *start == '.' || p[-1] == '.') return 0;
            if (*p == 0) return 1;
            start = p + 1;
        } else if (!( (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                      (*p >= '0' && *p <= '9') || *p == '_' || *p == '-' || *p == '.')) return 0;
    }
}

static int start_server(ZSharpWebServer *server, const char *root,
    const char *const *args, size_t count, ZSharpWebHandler handler,
    void *handler_context, ZSharpWebCleanup cleanup, char *error, size_t size) {
    unsigned long port, threads = 8, body_limit = 1024 * 1024, timeout = 15000;
    char bind[128], thread_text[16], timeout_text[16];
    const char *address = args[0];
    const char *options[] = {"listening_ports", bind, "num_threads", thread_text,
        "request_timeout_ms", timeout_text, "enable_keep_alive", "no", NULL};
    struct mg_callbacks callbacks = {0};
    struct mg_server_port actual;
    if (server->http || server->closing) return fail(error, size, "Server is already started or stopped");
    if (!handler) return fail(error, size, "HTTP server requires a VM handler");
    if (!address || !*address || strlen(address) > 64 ||
        address[strspn(address, "0123456789abcdefABCDEF:.")] ||
        !number(args[1], 0, 65535, &port) ||
        (count > 3 && !number(args[3], 1, 64, &threads)) ||
        (count > 4 && !number(args[4], 0, 8 * 1024 * 1024, &body_limit)) ||
        (count > 5 && !number(args[5], 100, 120000, &timeout)))
        return fail(error, size, "invalid Server.listen arguments");
    if (count > 2 && args[2] && *args[2]) {
        char path[4096];
        int wrote;
        if (!relative_public(args[2])) return fail(error, size, "public directory must be explicitly project-relative");
        wrote = snprintf(path, sizeof(path), "%s/%s", root, args[2]);
        if (wrote < 0 || (size_t)wrote >= sizeof(path))
            return fail(error, size, "public directory path is too long");
        /* Open through the project root before retaining the configured path. */
#ifdef _WIN32
        {
            char verify[4096];
            HANDLE handle;
            DWORD attributes;
            for (const char *end = args[2];; end++) {
                if (*end != '/' && *end != 0) continue;
                wrote = snprintf(verify, sizeof(verify), "%s/%.*s", root,
                                 (int)(end - args[2]), args[2]);
                if (wrote < 0 || (size_t)wrote >= sizeof(verify))
                    return fail(error, size, "public directory path is too long");
                attributes = GetFileAttributesA(verify);
                if (attributes == INVALID_FILE_ATTRIBUTES ||
                    (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
                        != FILE_ATTRIBUTE_DIRECTORY)
                    return fail(error, size, "public directory must exist and contain no directory symlinks");
                if (*end == 0) break;
            }
            handle = CreateFileA(verify, FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            if (handle == INVALID_HANDLE_VALUE) {
                return fail(error, size, "could not open public directory");
            }
            {
                BY_HANDLE_FILE_INFORMATION status;
                if (!GetFileInformationByHandle(handle, &status) ||
                    (status.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
                        != FILE_ATTRIBUTE_DIRECTORY) {
                    CloseHandle(handle);
                    return fail(error, size, "public directory must not be a reparse point");
                }
            }
            server->public_directory = handle;
        }
#else
        {
            int fd = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            const char *segment = args[2];
            if (fd < 0) return fail(error, size, "could not open project directory");
            for (;;) {
                const char *slash = strchr(segment, '/');
                size_t length = slash ? (size_t)(slash - segment) : strlen(segment);
                char component[256];
                int next = -1;
                if (length < sizeof(component)) {
                    memcpy(component, segment, length);
                    component[length] = 0;
                    next = openat(fd, component, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                }
                close(fd);
                if (next < 0)
                    return fail(error, size, "public directory must exist and contain no directory symlinks");
                if (!slash) {
                    server->public_fd = next;
                    break;
                }
                fd = next;
                segment = slash + 1;
            }
        }
#endif
        server->public_root = copy(path, strlen(path));
        if (!server->public_root) {
#ifdef _WIN32
            CloseHandle(server->public_directory);
            server->public_directory = NULL;
#else
            close(server->public_fd);
            server->public_fd = -1;
#endif
            return fail(error, size, "out of memory");
        }
    }
    if (strchr(address, ':')) snprintf(bind, sizeof(bind), "[%s]:%lu", address, port);
    else snprintf(bind, sizeof(bind), "%s:%lu", address, port);
    snprintf(thread_text, sizeof(thread_text), "%lu", threads);
    snprintf(timeout_text, sizeof(timeout_text), "%lu", timeout);
    callbacks.begin_request = server_request;
    server->body_limit = body_limit;
    server->request_timeout = timeout;
    server->handler = handler;
    server->handler_context = handler_context;
    server->cleanup = cleanup;
    server->http = mg_start(&callbacks, server, options);
    if (!server->http) {
        free(server->public_root);
        server->public_root = NULL;
#ifdef _WIN32
        if (server->public_directory) CloseHandle(server->public_directory);
        server->public_directory = NULL;
#else
        if (server->public_fd >= 0) close(server->public_fd);
        server->public_fd = -1;
#endif
        return fail(error, size, "could not start HTTP listener");
    }
    LOCK(&server->lock);
    server->port = mg_get_server_ports(server->http, 1, &actual) == 1 ? actual.port : (int)port;
    server->ready = 1;
    UNLOCK(&server->lock);
    return 1;
}

static int segment_match(const char *pattern, const char *path, const char *find,
                         const char **value, size_t *length) {
    if (*pattern != '/' || *path != '/') return 0;
    for (;;) {
        const char *pe = strchr(++pattern, '/'), *ue = strchr(++path, '/');
        size_t pn = pe ? (size_t)(pe - pattern) : strlen(pattern);
        size_t un = ue ? (size_t)(ue - path) : strlen(path);
        if (pn && *pattern == ':') {
            if (!un || pn == 1) return 0;
            if (find && strlen(find) == pn - 1 && memcmp(pattern + 1, find, pn - 1) == 0) {
                *value = path;
                *length = un;
            }
        } else if (pn != un || memcmp(pattern, path, pn)) return 0;
        if (!pe || !ue) return !pe && !ue;
        pattern = pe;
        path = ue;
    }
}

static FILE *open_public(const ZSharpWebServer *server, const char *relative) {
#ifdef _WIN32
    const char *root = server->public_root;
    char path[4096], opened[4096], expected[4096];
    DWORD a, b;
    int descriptor, wrote = snprintf(path, sizeof(path), "%s/%s", root, relative);
    HANDLE file;
    FILE *stream;
    if (wrote < 0 || (size_t)wrote >= sizeof(path)) return NULL;
    BY_HANDLE_FILE_INFORMATION file_info;
    a = GetFinalPathNameByHandleA(server->public_directory, expected,
        sizeof(expected), FILE_NAME_NORMALIZED);
    if (!a || a >= sizeof(expected)) return NULL;
    file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    b = GetFileInformationByHandle(file, &file_info) &&
        !(file_info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        ? GetFinalPathNameByHandleA(file, opened, sizeof(opened), FILE_NAME_NORMALIZED) : 0;
    if (b <= a || b >= sizeof(opened) || strncmp(opened, expected, a) || opened[a] != '\\') {
        CloseHandle(file);
        return NULL;
    }
    descriptor = _open_osfhandle((intptr_t)file, _O_RDONLY | _O_BINARY);
    if (descriptor < 0) { CloseHandle(file); return NULL; }
    stream = _fdopen(descriptor, "rb");
    if (!stream) _close(descriptor);
    return stream;
#else
    int fd = fcntl(server->public_fd, F_DUPFD_CLOEXEC, 0);
    char part[256];
    struct stat info;
    FILE *stream;
    if (fd < 0) return NULL;
    for (;;) {
        const char *slash = strchr(relative, '/');
        size_t size = slash ? (size_t)(slash - relative) : strlen(relative);
        int current;
        if (size >= sizeof(part)) { close(fd); return NULL; }
        memcpy(part, relative, size);
        part[size] = 0;
        current = openat(fd, part, O_RDONLY | O_NOFOLLOW | O_CLOEXEC |
                         (slash ? O_DIRECTORY : O_NONBLOCK));
        close(fd);
        fd = current;
        if (fd < 0) return NULL;
        if (!slash) break;
        relative = slash + 1;
    }
    if (fstat(fd, &info) || !S_ISREG(info.st_mode)) { close(fd); return NULL; }
    stream = fdopen(fd, "rb");
    if (!stream) close(fd);
    return stream;
#endif
}

static int browser_source(const char *source) {
    ZSharpProgram program;
    ZSharpDiagnostic diagnostic = {0};
    int frontend = 0, native = 0;
    if (!zsharp_parse_source(source, "Public", &program, &diagnostic)) return 0;
    for (size_t i = 0; i < program.room_count; ++i) {
        for (size_t j = 0; j < program.rooms[i].import_count; ++j) {
            const char *path = program.rooms[i].imports[j].path;
            if (!strcmp(path, "ZSharp.Browser")) frontend = 1;
            if (!strncmp(path, "ZSharp.", 7) && zsharp_web_import(path)) native = 1;
        }
    }
    zsharp_program_free(&program);
    return frontend && !native;
}

static void static_response(ZSharpWebRequest *request) {
    const char *path = request->info->local_uri, *method = request->info->request_method, *ext;
    long length;
    char *data;
    FILE *file;
    if (!request->server->public_root || (strcmp(method, "GET") && strcmp(method, "HEAD"))) return;
    path = !strcmp(path, "/") ? "index.html" : path + 1;
    if (!relative_public(path)) return;
    for (const char *p = path; p; ) {
        const char *slash = strchr(p, '/');
        char part[256];
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        if (n >= sizeof(part)) return;
        memcpy(part, p, n);
        part[n] = 0;
        if (zsharp_dotenv_name(part)) return;
        p = slash ? slash + 1 : NULL;
    }
    ext = strrchr(path, '.');
    if (!ext || !(equal_case(ext, ".html") || equal_case(ext, ".css") || equal_case(ext, ".js") ||
        equal_case(ext, ".wasm") || equal_case(ext, ".zsharp") || equal_case(ext, ".zsettings") ||
        equal_case(ext, ".json") || equal_case(ext, ".txt") || equal_case(ext, ".png") ||
        equal_case(ext, ".jpg") || equal_case(ext, ".jpeg") || equal_case(ext, ".svg") ||
        equal_case(ext, ".ico") || equal_case(ext, ".woff2") || equal_case(ext, ".webp"))) return;
    file = open_public(request->server, path);
    if (!file) return;
    if (fseek(file, 0, SEEK_END) || (length = ftell(file)) < 0 ||
        (unsigned long)length > MAX_RESPONSE || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return;
    }
    data = malloc((size_t)length + 1);
    if (data && fread(data, 1, (size_t)length, file) == (size_t)length) {
        data[length] = 0;
        if (!equal_case(ext, ".zsharp") || (!memchr(data, 0, (size_t)length) && browser_source(data))) {
            add_header(request, "Content-Type", (equal_case(ext, ".zsharp") || equal_case(ext, ".zsettings"))
                ? "text/plain; charset=utf-8" : mg_get_builtin_mime_type(path));
            request->response = data;
            request->response_length = (size_t)length;
            request->status = 200;
            data = NULL;
        }
    }
    free(data);
    fclose(file);
}

static int session_cookie(ZSharpWebRequest *request, const char *value, unsigned long age) {
    char header[256];
    ZSharpWebServer *s = request->server;
    int written = snprintf(header, sizeof(header), "%s=%s; Path=/; Max-Age=%lu; HttpOnly; SameSite=%s%s",
             s->cookie_name, value, age, s->same_site, s->cookie_secure ? "; Secure" : "");
    if (written < 0 || (size_t)written >= sizeof(header)) return 0;
    for (size_t i = 0; i < request->header_count; ++i) {
        Header *existing = &request->headers[i];
        size_t name_len = strlen(s->cookie_name);
        if (equal_case(existing->name, "Set-Cookie") &&
            strncmp(existing->value, s->cookie_name, name_len) == 0 &&
            existing->value[name_len] == '=') return 0;
    }
    return add_header(request, "Set-Cookie", header) && add_header(request, "Cache-Control", "no-store");
}

static void clear_session(Session *session) {
    free(session->user);
    mbedtls_platform_zeroize(session, sizeof(*session));
}

static int read_cookie(const char *cookie, const char *name, char value[65]) {
    size_t name_len = strlen(name);
    while (cookie && *cookie) {
        const char *end;
        size_t length;
        while (*cookie == ' ' || *cookie == '\t') ++cookie;
        end = strchr(cookie, ';');
        length = end ? (size_t)(end - cookie) : strlen(cookie);
        if (length > name_len && cookie[name_len] == '=' &&
            memcmp(cookie, name, name_len) == 0) {
            if (value[0] || length != name_len + 65) return 0;
            memcpy(value, cookie + name_len + 1, 64);
        }
        cookie = end ? end + 1 : NULL;
    }
    return 1;
}

static int load_session(ZSharpWebRequest *request) {
    char value[65] = {0};
    time_t now = time(NULL);
    int ok = 1;
    for (int index = 0; index < request->info->num_headers; index++) {
        const struct mg_header *header = &request->info->http_headers[index];
        if (equal_case(header->name, "Cookie") &&
            !read_cookie(header->value, request->server->cookie_name, value)) {
            mbedtls_platform_zeroize(value, sizeof(value));
            return 1;
        }
    }
    if (!value[0]) return 1;
    LOCK(&request->server->lock);
    for (size_t i = 0; i < MAX_SESSIONS; ++i) {
        Session *session = &request->server->sessions[i];
        if (!session->user || session->expires <= now) continue;
        if (zsharp_crypto_equal_bytes((const unsigned char *)value,
                (const unsigned char *)session->token, 64)) {
            char *user = copy(session->user, strlen(session->user));
            if (user == NULL) ok = 0;
            else {
                request->session_snapshot = *session;
                request->session_snapshot.user = user;
                request->session = &request->session_snapshot;
                request->session_index = i;
                request->session_generation = session->generation;
            }
            break;
        }
    }
    UNLOCK(&request->server->lock);
    mbedtls_platform_zeroize(value, sizeof(value));
    return ok;
}

/* Running handlers only see request-local session copies. Verify the generation
   while applying a staged rotation/invalidation so simultaneous mutations of
   the same session cannot resurrect a stale cookie. New sessions pick their slot
   at commit time and need no reservation for the duration of a handler. */
static int commit_session(ZSharpWebRequest *request) {
    ZSharpWebServer *server = request->server;
    Session *target = NULL;
    time_t now = time(NULL);
    int ok = 1;
    if (!request->session_changed) return 1;
    LOCK(&server->lock);
    if (request->session_index < MAX_SESSIONS) {
        target = &server->sessions[request->session_index];
        if (!target->user || target->expires <= now ||
            target->generation != request->session_generation) {
            target = NULL;
            ok = 0;
        }
    } else if (request->pending_session.user != NULL) {
        for (size_t i = 0; i < MAX_SESSIONS; ++i) {
            if (!server->sessions[i].user || server->sessions[i].expires <= now) {
                target = &server->sessions[i];
                break;
            }
        }
        if (!target) ok = 0;
    }
    if (target != NULL) {
        uint64_t next_generation = target->generation + 1;
        clear_session(target);
        *target = request->pending_session;
        target->generation = next_generation;
        if (target->user) target->expires = now + (time_t)server->cookie_ttl;
        mbedtls_platform_zeroize(&request->pending_session, sizeof(request->pending_session));
    }
    UNLOCK(&server->lock);
    return ok;
}

static int session_call(ZSharpWebServer *server, ZSharpWebRequest *request,
    const char *method, const char *const *args, size_t count, char **out, char *error, size_t size) {
    Session *session;
    if (!strcmp(method, "configure")) {
        unsigned long ttl = 3600;
        int secure = count < 3 || (args[2] && !strcmp(args[2], "alive"));
        const char *same_site = count > 3 && args[3] ? args[3] : "Lax";
        if (request || server->http || !token(args[0]) || strlen(args[0]) >= sizeof(server->cookie_name) ||
            (count > 1 && !number(args[1], 1, 604800, &ttl)) ||
            (count > 2 && (!args[2] || (strcmp(args[2], "alive") && strcmp(args[2], "dead")))) ||
            (!secure && (!strncmp(args[0], "__Host-", 7) || !strncmp(args[0], "__Secure-", 9))) ||
            (strcmp(same_site, "Strict") && strcmp(same_site, "Lax") &&
             (strcmp(same_site, "None") || !secure)))
            return fail(error, size, "invalid Session.configure options or server already started");
        strcpy(server->cookie_name, args[0]);
        server->cookie_ttl = ttl;
        server->cookie_secure = secure;
        server->same_site = !strcmp(same_site, "Strict") ? "Strict" : !strcmp(same_site, "None") ? "None" : "Lax";
        return 1;
    }
    if (!request) return fail(error, size, "Session operation requires an active HTTP request");
    session = request->session;
    if (!strcmp(method, "user")) return result_text(out, session ? session->user : "", error, size);
    if (!strcmp(method, "csrf")) return result_text(out, session ? session->csrf : "", error, size);
    if (!strcmp(method, "authorized"))
        return result_text(out, session && !strcmp(session->user, args[0]) ? "alive" : "dead", error, size);
    if (!strcmp(method, "verifyCSRF")) {
        int ok = session && strlen(args[0]) == 64 &&
            zsharp_crypto_equal_bytes((const unsigned char *)args[0],
                (const unsigned char *)session->csrf, 64);
        return result_text(out, ok ? "alive" : "dead", error, size);
    }
    if (request->status) return fail(error, size, "session changes must precede the HTTP response");
    if (request->session_changed) return fail(error, size, "one session change is allowed per request");
    if (!strcmp(method, "invalidate")) {
        if (!session_cookie(request, "", 0)) return fail(error, size, "could not expire session cookie");
        request->session_changed = 1;
        request->session = NULL;
        return 1;
    }
    if (!strcmp(method, "rotate") && !session)
        return fail(error, size, "no session to rotate");
    {
        Session replacement = {0};
        const char *user = !strcmp(method, "start") ? args[0] : session->user;
        if (!user || !*user || strlen(user) > 256) return fail(error, size, "invalid session user");
        replacement.user = copy(user, strlen(user));
        if (!replacement.user || !random_hex(replacement.token, 32) ||
            !random_hex(replacement.csrf, 32) ||
            !result_text(out, replacement.csrf, error, size) ||
            !session_cookie(request, replacement.token, server->cookie_ttl)) {
            free(*out);
            *out = NULL;
            clear_session(&replacement);
            return fail(error, size, "could not create a secure session");
        }
        request->pending_session = replacement;
        mbedtls_platform_zeroize(&replacement, sizeof(replacement));
        request->session_changed = 1;
        request->session = &request->pending_session;
    }
    return 1;
}

int zsharp_web_log(ZSharpWebServer **slot, ZSharpWebRequest *request,
    const char *operation, const char *const *args, size_t count, char *error, size_t size) {
    ZSharpWebServer *s = get_server(slot);
    if (!s) return fail(error, size, "out of memory");
    if (!strcmp(operation, "Log.redact")) {
        char *secret;
        if (!args[0] || !*args[0] || strlen(args[0]) > 4096) return fail(error, size, "invalid redaction value");
        LOCK(&s->lock);
        for (size_t i = 0; i < s->redaction_count; ++i) {
            if (!strcmp(s->redactions[i], args[0])) {
                UNLOCK(&s->lock);
                return 1;
            }
        }
        if (s->redaction_count == MAX_REDACTIONS) {
            UNLOCK(&s->lock);
            return fail(error, size, "log redaction storage is full");
        }
        secret = copy(args[0], strlen(args[0]));
        if (secret) s->redactions[s->redaction_count++] = secret;
        UNLOCK(&s->lock);
        return secret != NULL || fail(error, size, "out of memory");
    }
    if (!args[0] || !args[1] || (strcmp(args[0], "debug") && strcmp(args[0], "info") &&
        strcmp(args[0], "warn") && strcmp(args[0], "error")))
        return fail(error, size, "Log.write expects debug, info, warn, or error");
    {
        time_t now = time(NULL);
        struct tm tm;
        char time_text[32] = "unknown";
        const char *values[] = {args[1], request ? request->id : count == 3 ? args[2] : NULL};
#ifdef _WIN32
        if (gmtime_s(&tm, &now) == 0)
#else
        if (gmtime_r(&now, &tm))
#endif
            strftime(time_text, sizeof(time_text), "%Y-%m-%dT%H:%M:%SZ", &tm);
        LOCK(&s->lock);
        fprintf(stderr, "{\"timestamp\":\"%s\",\"level\":\"%s\"", time_text, args[0]);
        for (size_t i = 0; i < 2; ++i) {
            const unsigned char *p = (const unsigned char *)values[i];
            if (!p) continue;
            fprintf(stderr, ",\"%s\":\"", i ? "requestId" : "message");
            while (*p) {
                size_t redact = 0;
                for (size_t j = 0; j < s->redaction_count; ++j) {
                    size_t n = strlen(s->redactions[j]);
                    if (n > redact && !strncmp((const char *)p, s->redactions[j], n)) redact = n;
                }
                if (redact) { fputs("[REDACTED]", stderr); p += redact; }
                else {
                    if (*p == '"' || *p == '\\') fprintf(stderr, "\\%c", *p);
                    else if (*p < 32) fprintf(stderr, "\\u%04x", *p);
                    else fputc(*p, stderr);
                    ++p;
                }
            }
            fputc('"', stderr);
        }
        fputs("}\n", stderr);
        fflush(stderr);
        UNLOCK(&s->lock);
    }
    return 1;
}

int zsharp_server_call(ZSharpWebServer **slot, ZSharpWebRequest *request,
    const char *root, const char *operation, const char *const *args, size_t count,
    ZSharpWebHandler handler, void *handler_context, ZSharpWebCleanup cleanup,
    char **out, char *error, size_t size) {
    ZSharpWebServer *server = get_server(slot);
    const char *method = strchr(operation, '.') + 1;
    *out = NULL;
    if (!server) return fail(error, size, "out of memory");
    for (size_t i = 0; i < count; ++i)
        if (!args[i]) return fail(error, size, "web API arguments cannot be null");
    if (!strncmp(operation, "Session.", 8))
        return session_call(server, request, method, args, count, out, error, size);
    if (!strcmp(method, "listen"))
        return !request && start_server(server, root, args, count, handler,
                                       handler_context, cleanup, error, size);
    if (!strcmp(method, "port")) {
        char port[16];
        snprintf(port, sizeof(port), "%d", server->port);
        return result_text(out, port, error, size);
    }
    if (!strcmp(method, "stop")) {
        LOCK(&server->lock);
        server->closing = 1;
        UNLOCK(&server->lock);
        return 1;
    }
    if (!strcmp(method, "route") || !strcmp(method, "middleware")) {
        if (request || server->http) return fail(error, size, "register handlers before listening");
        if (count == 1) {
            char *target;
            if (server->middleware_count == MAX_MIDDLEWARE) return fail(error, size, "too many middleware handlers");
            target = copy(args[0], strlen(args[0]));
            if (!target) return fail(error, size, "out of memory");
            server->middleware[server->middleware_count++] = target;
        } else {
            Route route;
            if (!valid_route_pattern(args[1]) ||
                (!is_method(args[0]) && strcmp(args[0], "*")) || server->route_count == MAX_ROUTES)
                return fail(error, size, "invalid route method or pattern, or too many routes");
            for (size_t i = 0; i < server->route_count; ++i)
                if (!strcmp(args[0], server->routes[i].method) && !strcmp(args[1], server->routes[i].pattern))
                    return fail(error, size, "duplicate route");
            route.method = copy(args[0], strlen(args[0]));
            route.pattern = copy(args[1], strlen(args[1]));
            route.target = copy(args[2], strlen(args[2]));
            if (!route.method || !route.pattern || !route.target) {
                free(route.method); free(route.pattern); free(route.target);
                return fail(error, size, "out of memory");
            }
            server->routes[server->route_count++] = route;
        }
        return 1;
    }
    if (!request) return fail(error, size, "Server operation requires an active HTTP request");
    if (!strcmp(method, "requestId")) return result_text(out, request->id, error, size);
    if (!strcmp(method, "method")) return result_text(out, request->info->request_method, error, size);
    if (!strcmp(method, "path")) return result_text(out, request->info->local_uri, error, size);
    if (!strcmp(method, "header")) return result_text(out, mg_get_header(request->connection, args[0]), error, size);
    if (!strcmp(method, "setHeader")) {
        size_t name_len = strlen(server->cookie_name);
        if (equal_case(args[0], "Set-Cookie") &&
            strncmp(args[1], server->cookie_name, name_len) == 0 &&
            args[1][name_len] == '=')
            return fail(error, size, "session cookies must be changed with ZSharp.Session");
        return add_header(request, args[0], args[1]) || fail(error, size, "invalid or late response header");
    }
    if (!strcmp(method, "query")) {
        const char *query = request->info->query_string;
        if (query) {
            size_t length = strlen(query);
            int decoded;
            *out = malloc(length + 1);
            if (!*out) return fail(error, size, "out of memory");
            decoded = mg_get_var(query, length, args[0], *out, length + 1);
            if (decoded >= 0 && !memchr(*out, 0, (size_t)decoded)) return 1;
            free(*out);
        }
        return result_text(out, "", error, size);
    }
    if (!strcmp(method, "param")) {
        const char *value = "";
        size_t length = 0;
        if (request->pattern)
            segment_match(request->pattern, request->info->local_uri, args[0], &value, &length);
        *out = copy(value, length);
        return *out != NULL || fail(error, size, "out of memory");
    }
    if (!strcmp(method, "body"))
        return memchr(request->body, 0, request->body_length)
            ? fail(error, size, "body contains non-text bytes; use Server.bodyHex")
            : result_text(out, (const char *)request->body, error, size);
    if (!strcmp(method, "bodyHex")) {
        *out = malloc(request->body_length * 2 + 1);
        if (!*out) return fail(error, size, "out of memory");
        hex_encode(request->body, request->body_length, *out);
        return 1;
    }
    {
        unsigned long status;
        size_t length = strlen(args[1]);
        if (!number(args[0], 200, 599, &status)) return fail(error, size, "invalid HTTP response status");
        if (!strcmp(method, "respond")) {
            return respond(request, (int)status, args[1], length) || fail(error, size, "could not set HTTP response");
        } else {
            unsigned char *data;
            int ok;
            if (length % 2 || length / 2 > MAX_RESPONSE) return fail(error, size, "invalid hex response");
            data = malloc(length / 2 + 1);
            if (!data) return fail(error, size, "out of memory");
            for (size_t i = 0; i < length; i += 2) {
                int a = hex_digit(args[1][i]), b = hex_digit(args[1][i + 1]);
                if (a < 0 || b < 0) { free(data); return fail(error, size, "invalid hex response"); }
                data[i / 2] = (unsigned char)(a * 16 + b);
            }
            ok = respond(request, (int)status, data, length / 2);
            free(data);
            return ok || fail(error, size, "could not set HTTP response");
        }
    }
}

static void dispatch_request(ZSharpWebRequest *request) {
    ZSharpWebServer *server = request->server;
    const Route *route = NULL;
    const char *method = request->info->request_method;
    const char *path = request->info->local_uri;
    int ok = 1;
    char error[512] = {0};
    if (!path) {
        respond(request, 400, "", 0);
        return;
    }
    for (unsigned pass = 0; !route && pass < 3; ++pass) {
        for (size_t i = 0; i < server->route_count; ++i) {
            const Route *item = &server->routes[i];
            int matches = pass == 0 ? !strcmp(item->method, method)
                : pass == 1 ? (!strcmp(method, "HEAD") && !strcmp(item->method, "GET"))
                : !strcmp(item->method, "*");
            if (matches && segment_match(item->pattern, path, NULL, NULL, NULL)) {
                route = item;
                request->pattern = item->pattern;
                break;
            }
        }
    }
    ok = !zsharp_web_request_expired(request) && load_session(request);
    for (size_t i = 0; ok && !request->status && i < server->middleware_count; ++i)
        ok = server->handler(server->handler_context, server->middleware[i],
                             request, error, sizeof(error));
    if (ok && !request->status) {
        if (route) ok = server->handler(server->handler_context, route->target,
                                       request, error, sizeof(error));
        else static_response(request);
    }
    if (server->cleanup) server->cleanup(request);
    if (zsharp_web_request_expired(request)) {
        clear_response(request);
        respond(request, 504, "Request timed out", 17);
    } else if (!ok) {
        const char *event[] = {"error", "HTTP handler failed"};
        zsharp_web_log(&server, request, "Log.write", event, 2, error, sizeof(error));
        clear_response(request);
        respond(request, 500, "Internal server error", 21);
    } else if (!commit_session(request)) {
        clear_response(request);
        respond(request, 409, "Session changed; retry request", 30);
    } else if (!request->status) respond(request, route ? 204 : 404, "", 0);
    clear_session(&request->session_snapshot);
    clear_session(&request->pending_session);
}

int zsharp_server_running(ZSharpWebServer *server) {
    int running;
    if (!server) return 0;
    LOCK(&server->lock);
    running = server->http != NULL && !server->closing;
    UNLOCK(&server->lock);
    return running;
}

void zsharp_server_destroy(ZSharpWebServer *s) {
    if (!s) return;
    LOCK(&s->lock);
    s->closing = 1;
    while (s->active_body != 0) WAIT(&s->drained, &s->lock);
    UNLOCK(&s->lock);
    if (s->http) mg_stop(s->http);
    for (size_t i = 0; i < s->route_count; ++i) {
        free(s->routes[i].method); free(s->routes[i].pattern); free(s->routes[i].target);
    }
    for (size_t i = 0; i < s->middleware_count; ++i) free(s->middleware[i]);
    for (size_t i = 0; i < MAX_SESSIONS; ++i) clear_session(&s->sessions[i]);
    for (size_t i = 0; i < s->redaction_count; ++i) free(s->redactions[i]);
    free(s->public_root);
#ifndef _WIN32
    if (s->public_fd >= 0) close(s->public_fd);
    pthread_cond_destroy(&s->drained);
    pthread_mutex_destroy(&s->lock);
#else
    if (s->public_directory) CloseHandle(s->public_directory);
#endif
    free(s);
}
