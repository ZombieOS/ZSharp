#ifndef ZSHARP_MULTIPLAYER_H
#define ZSHARP_MULTIPLAYER_H

#include <stdint.h>

#define ZSHARP_MULTIPLAYER_MESSAGE_MAX 4096
#define ZSHARP_MULTIPLAYER_MAX_PEERS 32

typedef struct ZSharpMultiplayer ZSharpMultiplayer;

ZSharpMultiplayer *zsharp_multiplayer_create(void);
void zsharp_multiplayer_destroy(ZSharpMultiplayer *session);
int zsharp_multiplayer_host(ZSharpMultiplayer *session, uint16_t port, unsigned max_peers);
int zsharp_multiplayer_join(ZSharpMultiplayer *session, const char *address, uint16_t port);
int zsharp_multiplayer_host_online(ZSharpMultiplayer *session, const char *address, uint16_t port,
                                   const char *pin, unsigned max_peers);
int zsharp_multiplayer_join_online(ZSharpMultiplayer *session, const char *address, uint16_t port,
                                   const char *pin, const char *invite);
const char *zsharp_multiplayer_invite_code(const ZSharpMultiplayer *session);
int zsharp_multiplayer_send(ZSharpMultiplayer *session, const char *text);
void zsharp_multiplayer_receive(ZSharpMultiplayer *session, char *text);
int zsharp_multiplayer_connected(const ZSharpMultiplayer *session);
int zsharp_multiplayer_running(const ZSharpMultiplayer *session);
int zsharp_multiplayer_is_host(const ZSharpMultiplayer *session);
unsigned zsharp_multiplayer_peer_count(const ZSharpMultiplayer *session);
const char *zsharp_multiplayer_sender(const ZSharpMultiplayer *session);
const char *zsharp_multiplayer_error(const ZSharpMultiplayer *session);
void zsharp_multiplayer_close(ZSharpMultiplayer *session);
void zsharp_multiplayer_pump(ZSharpMultiplayer *session);

#endif
