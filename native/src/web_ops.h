#ifndef ZSHARP_WEB_OPS_H
#define ZSHARP_WEB_OPS_H

#include <stddef.h>
#include <string.h>

typedef enum { WEB_TEXT, WEB_STATUS, WEB_NUMBER, WEB_VOID } ZSharpWebResult;
typedef struct {
    const char *name;
    unsigned minimum;
    unsigned maximum;
    ZSharpWebResult result;
} ZSharpWebOperation;

static inline const ZSharpWebOperation *zsharp_web_operation(const char *name) {
    static const ZSharpWebOperation operations[] = {
        {"ENV.get", 1, 2, WEB_TEXT}, {"ENV.has", 1, 2, WEB_STATUS},
        {"Crypto.sha256", 1, 2, WEB_TEXT}, {"Crypto.sha512", 1, 2, WEB_TEXT},
        {"Crypto.hmacSHA256", 2, 4, WEB_TEXT}, {"Crypto.hmacSHA512", 2, 4, WEB_TEXT},
        {"Crypto.equal", 2, 2, WEB_STATUS}, {"Crypto.randomBytes", 1, 1, WEB_TEXT},
        {"Crypto.token", 0, 1, WEB_TEXT}, {"Crypto.passwordHash", 1, 1, WEB_TEXT},
        {"Crypto.passwordVerify", 2, 2, WEB_STATUS},
        {"SQL.open", 1, 2, WEB_TEXT}, {"SQL.prepare", 2, 2, WEB_TEXT},
        {"SQL.close", 1, 1, WEB_STATUS}, {"SQL.bind", 3, 4, WEB_STATUS},
        {"SQL.reset", 1, 1, WEB_STATUS}, {"SQL.finalize", 1, 1, WEB_STATUS},
        {"SQL.begin", 1, 1, WEB_STATUS}, {"SQL.commit", 1, 1, WEB_STATUS},
        {"SQL.rollback", 1, 1, WEB_STATUS}, {"SQL.run", 1, 1, WEB_TEXT},
        {"SQL.execute", 2, 32, WEB_TEXT}, {"SQL.error", 0, 0, WEB_TEXT},
        {"Server.route", 3, 3, WEB_VOID}, {"Server.middleware", 1, 1, WEB_VOID},
        {"Server.listen", 2, 6, WEB_VOID}, {"Server.stop", 0, 0, WEB_VOID},
        {"Server.port", 0, 0, WEB_NUMBER}, {"Server.method", 0, 0, WEB_TEXT},
        {"Server.path", 0, 0, WEB_TEXT}, {"Server.header", 1, 1, WEB_TEXT},
        {"Server.query", 1, 1, WEB_TEXT}, {"Server.param", 1, 1, WEB_TEXT},
        {"Server.bodyHex", 0, 0, WEB_TEXT}, {"Server.body", 0, 0, WEB_TEXT},
        {"Server.requestId", 0, 0, WEB_TEXT}, {"Server.setHeader", 2, 2, WEB_VOID},
        {"Server.respond", 2, 2, WEB_VOID}, {"Server.respondHex", 2, 2, WEB_VOID},
        {"Session.configure", 1, 4, WEB_VOID}, {"Session.start", 1, 1, WEB_TEXT},
        {"Session.user", 0, 0, WEB_TEXT}, {"Session.authorized", 1, 1, WEB_STATUS},
        {"Session.csrf", 0, 0, WEB_TEXT}, {"Session.verifyCSRF", 1, 1, WEB_STATUS},
        {"Session.rotate", 0, 0, WEB_TEXT}, {"Session.invalidate", 0, 0, WEB_VOID},
        {"Log.write", 2, 3, WEB_VOID}, {"Log.redact", 1, 1, WEB_VOID},
        {"Numeric.round", 2, 3, WEB_NUMBER}, {"Numeric.divide", 3, 4, WEB_NUMBER}
    };
    for (size_t i = 0; i < sizeof(operations) / sizeof(*operations); ++i) {
        if (strcmp(name, operations[i].name) == 0) return &operations[i];
    }
    return NULL;
}

static inline const char *zsharp_web_import(const char *name) {
    static const char *const imports[] = {"ZSharp.ENV", "ZSharp.Crypto", "ZSharp.SQL",
        "ZSharp.Server", "ZSharp.Session", "ZSharp.Log", "ZSharp.Numeric"};
    if (!name) return NULL;
    if (strncmp(name, "ZSharp.", 7) == 0) name += 7;
    for (size_t i = 0; i < sizeof(imports) / sizeof(*imports); ++i) {
        const char *family = imports[i] + 7;
        size_t length = strlen(family);
        if (strncmp(family, name, length) == 0 && (name[length] == 0 || name[length] == '.'))
            return imports[i];
    }
    return NULL;
}

#endif
