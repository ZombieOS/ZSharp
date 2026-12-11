#include "multiplayer.h"
#include "multiplayer_tls.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET MultiplayerSocket;
typedef int MultiplayerSocklen;
#define INVALID_MULTIPLAYER_SOCKET INVALID_SOCKET
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
typedef int MultiplayerSocket;
typedef socklen_t MultiplayerSocklen;
#define INVALID_MULTIPLAYER_SOCKET (-1)
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    HANDSHAKE_SIZE = 8,
    FRAME_HEADER_SIZE = 2,
    RELAY_HEADER_SIZE = 3,
    RELAY_MESSAGE_OVERHEAD = RELAY_HEADER_SIZE + 4,
    RELAY_INVITE_DIGITS = 16,
    INBOX_LIMIT = 64,
    OUTBOX_LIMIT = 32768,
    CONNECT_TIMEOUT_MS = 10000,
    PUMP_LIMIT = 8
};
static const char handshake[HANDSHAKE_SIZE] = {'Z', 'S', 'H', 'A', 'R', 'P', 'M', '1'};

enum RelayMessageType {
    RELAY_HOST = 1,
    RELAY_JOIN = 2,
    RELAY_DATA = 3,
    RELAY_PONG = 4,
    RELAY_HOSTED = 0x81,
    RELAY_JOINED = 0x82,
    RELAY_MESSAGE = 0x83,
    RELAY_PEERS = 0x84,
    RELAY_ERROR = 0x85,
    RELAY_PING = 0x86
};

typedef struct MultiplayerMessage {
    struct MultiplayerMessage *next;
    uint32_t peer_id;
    size_t size;
    char text[];
} MultiplayerMessage;

typedef struct MultiplayerPeer {
    MultiplayerSocket socket;
    uint32_t id;
    uint64_t started;
    int connecting;
    int ready;
    size_t size_in;
    char input[ZSHARP_MULTIPLAYER_MESSAGE_MAX + RELAY_MESSAGE_OVERHEAD];
    char *output;
    size_t output_capacity;
    size_t first_out;
    size_t size_out;
} MultiplayerPeer;

typedef struct MultiplayerOnline {
    ZSharpMultiplayerTls *tls;
    int host;
    int secured;
    int ready;
    unsigned peer_count;
    unsigned max_peers;
    char address[254];
    char pin[65];
    char invite[RELAY_INVITE_DIGITS + 1];
} MultiplayerOnline;

struct ZSharpMultiplayer {
    MultiplayerSocket listener;
    MultiplayerPeer *peers;
    unsigned slots;
    unsigned next_read_peer;
    MultiplayerOnline *online;
    uint32_t next_id;
    int sockets_started;
    struct addrinfo *addresses;
    struct addrinfo *next_address;
    uint64_t connect_started;
    MultiplayerMessage *first_message;
    MultiplayerMessage *last_message;
    unsigned messages;
    char sender[32];
    char error[256];
};

static uint64_t now_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) return 0;
    return (uint64_t)time.tv_sec * 1000 + (uint64_t)time.tv_nsec / 1000000;
#endif
}

static int socket_error(void) {
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

static int socket_would_wait(int error) {
#ifdef _WIN32
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS ||
           error == WSAEALREADY || error == WSAEINTR;
#else
    return error == EAGAIN || error == EWOULDBLOCK || error == EINPROGRESS ||
           error == EALREADY || error == EINTR;
#endif
}

static void close_socket(MultiplayerSocket socket) {
    if (socket == INVALID_MULTIPLAYER_SOCKET) return;
#ifdef _WIN32
    closesocket(socket);
#else
    close(socket);
#endif
}

static int socket_nonblocking(MultiplayerSocket socket) {
#if defined(_WIN32)
    u_long enabled = 1;
    return ioctlsocket(socket, FIONBIO, &enabled) == 0;
#else
    int flags = fcntl(socket, F_GETFL);
    if (flags < 0 || fcntl(socket, F_SETFL, flags | O_NONBLOCK) < 0) return 0;
#ifdef SO_NOSIGPIPE
    int enabled = 1;
    if (setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) < 0) return 0;
#endif
    return fcntl(socket, F_SETFD, FD_CLOEXEC) == 0;
#endif
}

static int socket_connect_ready(MultiplayerSocket socket) {
#ifdef _WIN32
    fd_set write_set, error_set;
    struct timeval timeout = {0};
    FD_ZERO(&write_set);
    FD_ZERO(&error_set);
    FD_SET(socket, &write_set);
    FD_SET(socket, &error_set);
    return select(0, NULL, &write_set, &error_set, &timeout);
#else
    struct pollfd descriptor = {.fd = socket, .events = POLLOUT};
    return poll(&descriptor, 1, 0);
#endif
}

static int session_error(ZSharpMultiplayer *session, const char *error) {
    snprintf(session->error, sizeof(session->error), "%s", error);
    return 0;
}

static int startup_sockets(ZSharpMultiplayer *session) {
    if (session->sockets_started) return 1;
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        return session_error(session, "Could not initialize multiplayer sockets");
#endif
    session->sockets_started = 1;
    return 1;
}

static void close_peer(MultiplayerPeer *peer) {
    close_socket(peer->socket);
    free(peer->output);
    *peer = (MultiplayerPeer){.socket = INVALID_MULTIPLAYER_SOCKET};
}

static void clear_addresses(ZSharpMultiplayer *session) {
    if (session->addresses != NULL) freeaddrinfo(session->addresses);
    session->addresses = NULL;
    session->next_address = NULL;
}

void zsharp_multiplayer_close(ZSharpMultiplayer *session) {
    unsigned index;
    MultiplayerMessage *message = session->first_message;
    close_socket(session->listener);
    session->listener = INVALID_MULTIPLAYER_SOCKET;
    if (session->online != NULL) {
        zsharp_multiplayer_tls_destroy(session->online->tls);
        free(session->online);
        session->online = NULL;
    }
    for (index = 0; index < session->slots; index++) close_peer(&session->peers[index]);
    free(session->peers);
    session->peers = NULL;
    session->slots = 0;
    session->next_read_peer = 0;
    clear_addresses(session);
    while (message != NULL) {
        MultiplayerMessage *next = message->next;
        free(message);
        message = next;
    }
    session->first_message = NULL;
    session->last_message = NULL;
    session->messages = 0;
    session->next_id = 1;
    session->sender[0] = '\0';
    session->error[0] = '\0';
}

ZSharpMultiplayer *zsharp_multiplayer_create(void) {
    ZSharpMultiplayer *session = calloc(1, sizeof(*session));
    if (session != NULL) {
        session->listener = INVALID_MULTIPLAYER_SOCKET;
        session->next_id = 1;
    }
    return session;
}

void zsharp_multiplayer_destroy(ZSharpMultiplayer *session) {
    if (session == NULL) return;
    zsharp_multiplayer_close(session);
#ifdef _WIN32
    if (session->sockets_started) WSACleanup();
#endif
    free(session);
}

static int make_peer_slots(ZSharpMultiplayer *session, unsigned slots) {
    unsigned index;
    session->peers = calloc(slots, sizeof(*session->peers));
    if (session->peers == NULL) return session_error(session, "Could not allocate multiplayer peers");
    session->slots = slots;
    for (index = 0; index < slots; index++) session->peers[index].socket = INVALID_MULTIPLAYER_SOCKET;
    return 1;
}

static int reserve_output(MultiplayerPeer *peer, size_t needed) {
    size_t pending = peer->size_out - peer->first_out;
    if (pending + needed > OUTBOX_LIMIT) return 0;
    if (peer->output_capacity - peer->size_out >= needed) return 1;
    if (peer->first_out != 0) {
        memmove(peer->output, peer->output + peer->first_out, pending);
        peer->size_out = pending;
        peer->first_out = 0;
    }
    if (peer->output_capacity - peer->size_out < needed) {
        size_t capacity = peer->output_capacity ? peer->output_capacity : 256;
        char *output;
        while (capacity < pending + needed) capacity *= 2;
        output = realloc(peer->output, capacity);
        if (output == NULL) return 0;
        peer->output = output;
        peer->output_capacity = capacity;
    }
    return 1;
}

static int queue_relay_frame(MultiplayerPeer *peer, enum RelayMessageType type,
                             const void *data, size_t size) {
    size_t body_size = size + 1;
    if (!reserve_output(peer, size + RELAY_HEADER_SIZE)) return 0;
    peer->output[peer->size_out++] = (char)(body_size >> 8);
    peer->output[peer->size_out++] = (char)(body_size & 0xff);
    peer->output[peer->size_out++] = (char)type;
    if (size != 0) memcpy(peer->output + peer->size_out, data, size);
    peer->size_out += size;
    return 1;
}

static int relay_socket_send(void *context, const unsigned char *data, size_t size) {
    MultiplayerPeer *peer = context;
    int flags = 0, sent;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    sent = (int)send(peer->socket, (const char *)data, (int)size, flags);
    if (sent > 0) return sent;
    return sent < 0 && socket_would_wait(socket_error()) ? 0 : -1;
}

static int relay_socket_receive(void *context, unsigned char *data, size_t size) {
    MultiplayerPeer *peer = context;
    int received = (int)recv(peer->socket, (char *)data, (int)size, 0);
    if (received > 0) return received;
    return received < 0 && socket_would_wait(socket_error()) ? 0 : -1;
}

static void close_outbound_peer(ZSharpMultiplayer *session, MultiplayerPeer *peer) {
    MultiplayerOnline *online = session->online;
    if (online != NULL) {
        zsharp_multiplayer_tls_destroy(online->tls);
        online->tls = NULL;
        online->secured = 0;
        online->ready = 0;
        online->peer_count = 0;
        if (online->host) online->invite[0] = '\0';
    }
    close_peer(peer);
}

static int start_relay_peer(ZSharpMultiplayer *session, MultiplayerSocket socket, int connecting) {
    MultiplayerOnline *online = session->online;
    MultiplayerPeer *peer = &session->peers[0];
    unsigned char max_peers = (unsigned char)online->max_peers;
    int no_delay = 1;
    setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, (const char *)&no_delay, sizeof(no_delay));
    peer->socket = socket;
    peer->connecting = connecting;
    online->tls = zsharp_multiplayer_tls_create(online->address, online->pin,
        relay_socket_send, relay_socket_receive, peer, session->error, sizeof(session->error));
    if (online->tls == NULL ||
        !(online->host ? queue_relay_frame(peer, RELAY_HOST, &max_peers, 1)
                       : queue_relay_frame(peer, RELAY_JOIN, online->invite, RELAY_INVITE_DIGITS))) {
        close_outbound_peer(session, peer);
        return 0;
    }
    return 1;
}

static int start_peer(MultiplayerPeer *peer, MultiplayerSocket socket, uint32_t id, int connecting) {
    int no_delay = 1;
    setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, (const char *)&no_delay, sizeof(no_delay));
    peer->socket = socket;
    peer->id = id;
    peer->started = now_ms();
    peer->connecting = connecting;
    if (!reserve_output(peer, HANDSHAKE_SIZE)) {
        close_peer(peer);
        return 0;
    }
    memcpy(peer->output, handshake, HANDSHAKE_SIZE);
    peer->size_out = HANDSHAKE_SIZE;
    return 1;
}

static MultiplayerSocket create_listener(int family, uint16_t port, unsigned backlog) {
    MultiplayerSocket listener = socket(family, SOCK_STREAM, IPPROTO_TCP);
    int bound, reuse = 1;
    if (listener == INVALID_MULTIPLAYER_SOCKET) return listener;
#ifdef _WIN32
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&reuse, sizeof(reuse));
#else
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#endif
    if (family == AF_INET6) {
        int ipv6_only = 0;
        struct sockaddr_in6 address = {.sin6_family = AF_INET6, .sin6_port = htons(port)};
        bound = setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY,
                           (const char *)&ipv6_only, sizeof(ipv6_only)) == 0 &&
                bind(listener, (const struct sockaddr *)&address, sizeof(address)) == 0;
    } else {
        struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(port)};
        bound = bind(listener, (const struct sockaddr *)&address, sizeof(address)) == 0;
    }
    if (!bound || !socket_nonblocking(listener) || listen(listener, (int)backlog) != 0) {
        close_socket(listener);
        return INVALID_MULTIPLAYER_SOCKET;
    }
    return listener;
}

int zsharp_multiplayer_host(ZSharpMultiplayer *session, uint16_t port, unsigned max_peers) {
    zsharp_multiplayer_close(session);
    if (!port || !max_peers || max_peers > ZSHARP_MULTIPLAYER_MAX_PEERS)
        return session_error(session, "Host requires a port and a valid peer limit");
    if (!startup_sockets(session) || !make_peer_slots(session, max_peers)) return 0;
    session->listener = create_listener(AF_INET6, port, max_peers);
    if (session->listener == INVALID_MULTIPLAYER_SOCKET)
        session->listener = create_listener(AF_INET, port, max_peers);
    if (session->listener == INVALID_MULTIPLAYER_SOCKET) {
        zsharp_multiplayer_close(session);
        return session_error(session, "Could not listen on the requested TCP port");
    }
    return 1;
}

static int try_join_address(ZSharpMultiplayer *session) {
    while (session->next_address != NULL) {
        const struct addrinfo *address = session->next_address;
        MultiplayerSocket socket_fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        int result;
        session->next_address = address->ai_next;
        if (socket_fd == INVALID_MULTIPLAYER_SOCKET) continue;
        if (!socket_nonblocking(socket_fd)) {
            close_socket(socket_fd);
            continue;
        }
        result = connect(socket_fd, address->ai_addr, (MultiplayerSocklen)address->ai_addrlen);
        if (result == 0 || socket_would_wait(socket_error())) {
            if (session->online != NULL) return start_relay_peer(session, socket_fd, result != 0);
            return start_peer(&session->peers[0], socket_fd, 0, result != 0);
        }
        close_socket(socket_fd);
    }
    return 0;
}

static int open_outbound(ZSharpMultiplayer *session, const char *address, uint16_t port) {
    struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_protocol = IPPROTO_TCP};
    char service[8];
    if (!port || !address || !*address || strlen(address) > 253)
        return session_error(session, "Join requires a host name or IP address and port");
    if (!startup_sockets(session)) return 0;
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    if (getaddrinfo(address, service, &hints, &session->addresses) != 0)
        return session_error(session, "Could not resolve the multiplayer host");
    if (!make_peer_slots(session, 1)) {
        clear_addresses(session);
        return 0;
    }
    session->next_address = session->addresses;
    session->connect_started = now_ms();
    if (!try_join_address(session)) {
        char error[sizeof(session->error)];
        snprintf(error, sizeof(error), "%s", session->error[0] ? session->error :
                 session->online ? "Could not connect to the online relay" :
                                   "Could not connect to the multiplayer host");
        zsharp_multiplayer_close(session);
        return session_error(session, error);
    }
    return 1;
}

int zsharp_multiplayer_join(ZSharpMultiplayer *session, const char *address, uint16_t port) {
    zsharp_multiplayer_close(session);
    return open_outbound(session, address, port);
}

static int valid_invite(const char *invite, size_t size) {
    size_t index;
    if (size != RELAY_INVITE_DIGITS) return 0;
    for (index = 0; index < size; index++) {
        if (invite[index] < '0' || invite[index] > '9') return 0;
    }
    return 1;
}

static int open_online(ZSharpMultiplayer *session, const char *address, uint16_t port,
                        const char *pin, unsigned max_peers, const char *invite) {
    MultiplayerOnline *online;
    zsharp_multiplayer_close(session);
    if (!address || !*address || strlen(address) > 253 || !port)
        return session_error(session, "Online multiplayer requires a relay address and port");
    if (!pin || strlen(pin) != 64 || strspn(pin, "0123456789abcdefABCDEF") != 64)
        return session_error(session, "Online multiplayer requires a 64-digit relay certificate fingerprint");
    if (invite == NULL && (!max_peers || max_peers > ZSHARP_MULTIPLAYER_MAX_PEERS))
        return session_error(session, "Online multiplayer requires a peer limit from 1 to 32");
    if (invite != NULL && !valid_invite(invite, strlen(invite)))
        return session_error(session, "An online multiplayer invite must contain exactly 16 digits");
    online = calloc(1, sizeof(*online));
    if (online == NULL) return session_error(session, "Could not allocate online multiplayer state");
    session->online = online;
    online->host = invite == NULL;
    online->max_peers = max_peers;
    strcpy(online->address, address);
    strcpy(online->pin, pin);
    if (invite != NULL) strcpy(online->invite, invite);
    if (!open_outbound(session, address, port)) {
        free(session->online);
        session->online = NULL;
        return 0;
    }
    return 1;
}

int zsharp_multiplayer_host_online(ZSharpMultiplayer *session, const char *address, uint16_t port,
                                   const char *pin, unsigned max_peers) {
    return open_online(session, address, port, pin, max_peers, NULL);
}

int zsharp_multiplayer_join_online(ZSharpMultiplayer *session, const char *address, uint16_t port,
                                   const char *pin, const char *invite) {
    return open_online(session, address, port, pin, 0, invite);
}

static void accept_peers(ZSharpMultiplayer *session) {
    unsigned attempt;
    for (attempt = 0; attempt < PUMP_LIMIT; attempt++) {
        unsigned index;
        MultiplayerSocket socket = accept(session->listener, NULL, NULL);
        if (socket == INVALID_MULTIPLAYER_SOCKET) return;
        for (index = 0; index < session->slots; index++) {
            if (session->peers[index].socket == INVALID_MULTIPLAYER_SOCKET) break;
        }
        if (index == session->slots || !socket_nonblocking(socket)) {
            close_socket(socket);
        } else {
            start_peer(&session->peers[index], socket, session->next_id++, 0);
            if (!session->next_id) session->next_id = 1;
        }
    }
}

static int enqueue_message(ZSharpMultiplayer *session, uint32_t id, const char *text, size_t size) {
    MultiplayerMessage *message = malloc(sizeof(*message) + size + 1);
    if (message == NULL) return 0;
    message->next = NULL;
    message->peer_id = id;
    message->size = size;
    memcpy(message->text, text, size);
    message->text[size] = '\0';
    if (session->last_message != NULL) session->last_message->next = message;
    else session->first_message = message;
    session->last_message = message;
    session->messages++;
    return 1;
}

static int flush_output(MultiplayerPeer *peer) {
    int flags = 0;
    int written;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    if (peer->first_out == peer->size_out) return 1;
    written = (int)send(peer->socket, peer->output + peer->first_out,
                        (int)(peer->size_out - peer->first_out), flags);
    if (written < 0) return socket_would_wait(socket_error());
    if (!written) return 0;
    peer->first_out += (size_t)written;
    if (peer->first_out == peer->size_out) peer->first_out = peer->size_out = 0;
    return 1;
}

static int read_bytes(MultiplayerPeer *peer, size_t size) {
    int received;
    if (peer->size_in >= size) return 1;
    received = (int)recv(peer->socket, peer->input + peer->size_in,
                         (int)(size - peer->size_in), 0);
    if (received < 0) return socket_would_wait(socket_error()) ? 0 : -1;
    if (!received) return -1;
    peer->size_in += (size_t)received;
    return peer->size_in == size;
}

static int pump_peer(ZSharpMultiplayer *session, MultiplayerPeer *peer) {
    unsigned frames;
    if (!flush_output(peer)) return 0;
    if (!peer->ready) {
        int handshake_read = read_bytes(peer, HANDSHAKE_SIZE);
        if (handshake_read <= 0) return handshake_read == 0 && now_ms() - peer->started < CONNECT_TIMEOUT_MS;
        if (memcmp(peer->input, handshake, HANDSHAKE_SIZE) != 0) return 0;
        peer->size_in = 0;
        peer->ready = 1;
        if (peer->id == 0) clear_addresses(session);
    }
    for (frames = 0; frames < PUMP_LIMIT && session->messages < INBOX_LIMIT; frames++) {
        size_t size;
        int read = read_bytes(peer, FRAME_HEADER_SIZE);
        if (read <= 0) return read == 0;
        size = ((unsigned char)peer->input[0] << 8) | (unsigned char)peer->input[1];
        if (!size || size > ZSHARP_MULTIPLAYER_MESSAGE_MAX) return 0;
        read = read_bytes(peer, size + FRAME_HEADER_SIZE);
        if (read <= 0) return read == 0;
        if (memchr(peer->input + FRAME_HEADER_SIZE, '\0', size) != NULL ||
            !enqueue_message(session, peer->id, peer->input + FRAME_HEADER_SIZE, size)) return 0;
        peer->size_in = 0;
    }
    return 1;
}

static int flush_relay(MultiplayerOnline *online, MultiplayerPeer *peer) {
    size_t pending = peer->size_out - peer->first_out;
    int written;
    if (!pending) return 1;
    written = zsharp_multiplayer_tls_write(online->tls,
        (const unsigned char *)peer->output + peer->first_out, pending);
    if (written <= 0) return written;
    peer->first_out += (size_t)written;
    if (peer->first_out == peer->size_out) peer->first_out = peer->size_out = 0;
    return 1;
}

static int relay_read_bytes(MultiplayerOnline *online, MultiplayerPeer *peer, size_t size) {
    int read;
    if (peer->size_in >= size) return 1;
    read = zsharp_multiplayer_tls_read(online->tls,
        (unsigned char *)peer->input + peer->size_in, size - peer->size_in);
    if (read <= 0) return read;
    peer->size_in += (size_t)read;
    return peer->size_in == size;
}

static int handle_relay_frame(ZSharpMultiplayer *session, unsigned type,
                             const char *data, size_t size) {
    MultiplayerOnline *online = session->online;
    if (type == RELAY_ERROR && size > 0 && memchr(data, '\0', size) == NULL) {
        snprintf(session->error, sizeof(session->error), "%.*s", (int)size, data);
        return 0;
    }
    if (type == RELAY_HOSTED && online->host && !online->ready && valid_invite(data, size)) {
        memcpy(online->invite, data, size);
        online->invite[size] = '\0';
        online->ready = 1;
        return 1;
    }
    if (type == RELAY_JOINED && !online->host && !online->ready && size == 0) {
        online->peer_count = 1;
        online->ready = 1;
        return 1;
    }
    if (type == RELAY_PING && size == 0)
        return queue_relay_frame(&session->peers[0], RELAY_PONG, NULL, 0) ||
               session_error(session, "Online multiplayer send queue is full");
    if (type == RELAY_PEERS && online->host && online->ready && size == 1 &&
        (unsigned char)data[0] <= online->max_peers) {
        online->peer_count = (unsigned char)data[0];
        return 1;
    }
    if (type == RELAY_MESSAGE && online->ready && size > 4 &&
        size <= ZSHARP_MULTIPLAYER_MESSAGE_MAX + 4 && memchr(data + 4, '\0', size - 4) == NULL) {
        const unsigned char *id = (const unsigned char *)data;
        uint32_t sender = ((uint32_t)id[0] << 24) | ((uint32_t)id[1] << 16) |
                          ((uint32_t)id[2] << 8) | id[3];
        if ((sender != 0) != online->host)
            return session_error(session, "Online relay returned an invalid sender");
        if (session->messages == INBOX_LIMIT || !enqueue_message(session, sender, data + 4, size - 4))
            return session_error(session, "Online multiplayer receive queue is full");
        return 1;
    }
    return session_error(session, "Online relay returned an invalid message");
}

static int pump_relay(ZSharpMultiplayer *session, MultiplayerPeer *peer) {
    MultiplayerOnline *online = session->online;
    unsigned frames;
    int result;
    if (!online->ready && now_ms() - session->connect_started >= CONNECT_TIMEOUT_MS)
        return session_error(session, "Online multiplayer connection timed out");
    if (!online->secured) {
        result = zsharp_multiplayer_tls_handshake(online->tls);
        if (result < 0)
            return session_error(session, zsharp_multiplayer_tls_error(online->tls));
        if (!result) return 1;
        online->secured = 1;
        clear_addresses(session);
    }
    result = flush_relay(online, peer);
    if (result < 0) return session_error(session, zsharp_multiplayer_tls_error(online->tls));
    if (!result) return 1;
    for (frames = 0; frames < PUMP_LIMIT && session->messages < INBOX_LIMIT; frames++) {
        size_t size;
        result = relay_read_bytes(online, peer, RELAY_HEADER_SIZE);
        if (result < 0) return session_error(session, zsharp_multiplayer_tls_error(online->tls));
        if (!result) return 1;
        size = ((unsigned char)peer->input[0] << 8) | (unsigned char)peer->input[1];
        if (!size || size > ZSHARP_MULTIPLAYER_MESSAGE_MAX + 5)
            return session_error(session, "Online relay returned an invalid frame size");
        result = relay_read_bytes(online, peer, size + FRAME_HEADER_SIZE);
        if (result < 0) return session_error(session, zsharp_multiplayer_tls_error(online->tls));
        if (!result) return 1;
        if (!handle_relay_frame(session, (unsigned char)peer->input[2], peer->input + RELAY_HEADER_SIZE, size - 1))
            return 0;
        peer->size_in = 0;
    }
    return 1;
}

void zsharp_multiplayer_pump(ZSharpMultiplayer *session) {
    unsigned offset;
    unsigned first = session->next_read_peer;
    if (session->listener != INVALID_MULTIPLAYER_SOCKET) accept_peers(session);
    for (offset = 0; offset < session->slots; offset++) {
        unsigned index = (first + offset) % session->slots;
        MultiplayerPeer *peer = &session->peers[index];
        unsigned queued = session->messages;
        if (peer->socket == INVALID_MULTIPLAYER_SOCKET) continue;
        if (peer->connecting) {
            int ready = socket_connect_ready(peer->socket);
            int error = 0;
            MultiplayerSocklen error_size = sizeof(error);
            if (now_ms() - session->connect_started >= CONNECT_TIMEOUT_MS) {
                close_outbound_peer(session, peer);
                clear_addresses(session);
                session_error(session, "Multiplayer connection timed out");
                continue;
            }
            if (!ready) continue;
            if (ready < 0 || getsockopt(peer->socket, SOL_SOCKET, SO_ERROR,
                                        (char *)&error, &error_size) != 0 || error) {
                close_outbound_peer(session, peer);
                if (!try_join_address(session)) {
                    clear_addresses(session);
                    if (!session->error[0])
                        session_error(session, session->online ? "Could not connect to the online relay"
                                                               : "Could not connect to the multiplayer host");
                }
                continue;
            }
            peer->connecting = 0;
        }
        if (session->online != NULL) {
            if (!pump_relay(session, peer)) {
                close_outbound_peer(session, peer);
                clear_addresses(session);
            }
            return;
        }
        int healthy = pump_peer(session, peer);
        if (queued < INBOX_LIMIT && session->messages == INBOX_LIMIT)
            session->next_read_peer = (index + 1) % session->slots;
        if (!healthy) {
            int was_ready = peer->ready;
            close_peer(peer);
            if (session->listener == INVALID_MULTIPLAYER_SOCKET) {
                if (!was_ready && try_join_address(session)) continue;
                clear_addresses(session);
                session_error(session, was_ready ? "Disconnected from the multiplayer host"
                                                 : "Host closed the connection or sent an incompatible handshake");
            }
        }
    }
}

int zsharp_multiplayer_send(ZSharpMultiplayer *session, const char *text) {
    size_t length = strlen(text);
    unsigned recipients = 0, index;
    if (!length || length > ZSHARP_MULTIPLAYER_MESSAGE_MAX)
        return session_error(session, "Multiplayer messages must contain 1 to 4096 bytes");
    if (session->online != NULL) {
        if (!session->online->ready || !session->online->peer_count)
            return session_error(session, "There are no connected multiplayer peers");
        if (!queue_relay_frame(&session->peers[0], RELAY_DATA, text, length))
            return session_error(session, "Online multiplayer send queue is full");
        session->error[0] = '\0';
        return 1;
    }
    for (index = 0; index < session->slots; index++) {
        MultiplayerPeer *peer = &session->peers[index];
        if (!peer->ready) continue;
        if (!reserve_output(peer, length + FRAME_HEADER_SIZE))
            return session_error(session, "A multiplayer peer's send queue is full");
        recipients++;
    }
    if (!recipients) return session_error(session, "There are no connected multiplayer peers");
    for (index = 0; index < session->slots; index++) {
        MultiplayerPeer *peer = &session->peers[index];
        if (!peer->ready) continue;
        peer->output[peer->size_out++] = (char)(length >> 8);
        peer->output[peer->size_out++] = (char)(length & 0xff);
        memcpy(peer->output + peer->size_out, text, length);
        peer->size_out += length;
    }
    session->error[0] = '\0';
    return 1;
}

void zsharp_multiplayer_receive(ZSharpMultiplayer *session, char *text) {
    MultiplayerMessage *message = session->first_message;
    if (message == NULL) {
        text[0] = session->sender[0] = '\0';
        return;
    }
    session->first_message = message->next;
    if (session->first_message == NULL) session->last_message = NULL;
    session->messages--;
    memcpy(text, message->text, message->size + 1);
    if (message->peer_id) snprintf(session->sender, sizeof(session->sender), "%lu", (unsigned long)message->peer_id);
    else strcpy(session->sender, "host");
    free(message);
}

int zsharp_multiplayer_is_host(const ZSharpMultiplayer *session) {
    if (session->online != NULL) return session->online->host && session->online->ready;
    return session->listener != INVALID_MULTIPLAYER_SOCKET;
}

unsigned zsharp_multiplayer_peer_count(const ZSharpMultiplayer *session) {
    unsigned count = 0, index;
    if (session->online != NULL) return session->online->peer_count;
    for (index = 0; index < session->slots; index++) count += session->peers[index].ready != 0;
    return count;
}

int zsharp_multiplayer_connected(const ZSharpMultiplayer *session) {
    if (session->online != NULL) return session->online->ready;
    return zsharp_multiplayer_is_host(session) || zsharp_multiplayer_peer_count(session) != 0;
}

int zsharp_multiplayer_running(const ZSharpMultiplayer *session) {
    return zsharp_multiplayer_connected(session) ||
           (session->slots != 0 && session->peers[0].socket != INVALID_MULTIPLAYER_SOCKET);
}

const char *zsharp_multiplayer_sender(const ZSharpMultiplayer *session) { return session->sender; }
const char *zsharp_multiplayer_error(const ZSharpMultiplayer *session) { return session->error; }
const char *zsharp_multiplayer_invite_code(const ZSharpMultiplayer *session) {
    if (session->online == NULL || !session->online->host || !session->online->ready) return "";
    return session->online->invite;
}
