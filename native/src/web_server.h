#ifndef ZSHARP_WEB_SERVER_H
#define ZSHARP_WEB_SERVER_H
#include <stddef.h>

typedef struct ZSharpWebServer ZSharpWebServer;
typedef struct ZSharpWebRequest ZSharpWebRequest;
typedef int (*ZSharpWebHandler)(void *context, const char *target,
    ZSharpWebRequest *request, char *error, size_t error_size);
typedef void (*ZSharpWebCleanup)(ZSharpWebRequest *request);

int zsharp_server_call(ZSharpWebServer **server, ZSharpWebRequest *request,
    const char *root, const char *operation, const char *const *args, size_t count,
    ZSharpWebHandler handler, void *handler_context, ZSharpWebCleanup cleanup,
    char **result, char *error, size_t error_size);
int zsharp_server_running(ZSharpWebServer *server);
void **zsharp_web_request_context(ZSharpWebRequest *request);
int zsharp_web_request_expired(const ZSharpWebRequest *request);
void zsharp_server_destroy(ZSharpWebServer *server);
int zsharp_web_log(ZSharpWebServer **server, ZSharpWebRequest *request,
    const char *operation, const char *const *args, size_t count,
    char *error, size_t error_size);
#endif
