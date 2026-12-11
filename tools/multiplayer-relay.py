#!/usr/bin/env python3
"""Run a standalone Z# Multiplayer relay using Python 3.11 or newer."""

import argparse
import asyncio
from dataclasses import dataclass, field
import secrets
import ssl
import struct
import time


HOST, JOIN, DATA, PONG = range(1, 5)
HOSTED, JOINED, MESSAGE, PEERS, ERROR, PING = range(0x81, 0x87)
CODE_LENGTH = 16
MAX_PEERS = 32
MAX_MESSAGE = 4096
MAX_OUTBOX = 64 * 1024
REQUEST_TIMEOUT = 10
CLOSE_TIMEOUT = 2
PING_INTERVAL = 25
PONG_TIMEOUT = 10
BYTES_PER_SECOND = 128 * 1024
FRAMES_PER_SECOND = 256


class ProtocolError(Exception):
    """An invalid request that can be reported to the remote peer."""


@dataclass(eq=False)
class Connection:
    writer: asyncio.StreamWriter
    room: "Room | None" = None
    peer_id: int = 0
    pong: asyncio.Event = field(default_factory=asyncio.Event)
    bytes_left: float = BYTES_PER_SECOND * 2
    frames_left: float = FRAMES_PER_SECOND * 2
    last_data: float = field(default_factory=time.monotonic)

    def send(self, kind, payload=b""):
        if self.writer.is_closing():
            return False
        size = 1 + len(payload)
        if self.writer.transport.get_write_buffer_size() + size + 2 > MAX_OUTBOX:
            self.writer.transport.abort()
            return False
        self.writer.write(struct.pack("!HB", size, kind) + payload)
        return True

    def check_send_rate(self, size):
        now = time.monotonic()
        elapsed = now - self.last_data
        self.last_data = now
        self.bytes_left = min(BYTES_PER_SECOND * 2, self.bytes_left + elapsed * BYTES_PER_SECOND)
        self.frames_left = min(FRAMES_PER_SECOND * 2, self.frames_left + elapsed * FRAMES_PER_SECOND)
        if self.bytes_left < size or self.frames_left < 1:
            raise ProtocolError("Multiplayer message rate exceeded")
        self.bytes_left -= size
        self.frames_left -= 1


@dataclass
class Room:
    code: bytes
    host: Connection
    max_peers: int
    guests: dict[int, Connection] = field(default_factory=dict)
    next_peer_id: int = 1

    def send_peer_count(self):
        self.host.send(PEERS, bytes([len(self.guests)]))


async def read_frame(reader):
    (size,) = struct.unpack("!H", await reader.readexactly(2))
    if not 1 <= size <= MAX_MESSAGE + 1:
        raise ProtocolError("Invalid multiplayer frame length")
    frame = await reader.readexactly(size)
    return frame[0], frame[1:]


async def keep_alive(connection):
    while not connection.writer.is_closing():
        await asyncio.sleep(PING_INTERVAL)
        connection.pong.clear()
        if not connection.send(PING):
            return
        try:
            await asyncio.wait_for(connection.pong.wait(), PONG_TIMEOUT)
        except asyncio.TimeoutError:
            connection.send(ERROR, b"Multiplayer connection timed out")
            connection.writer.close()
            return


async def close_writer(writer):
    writer.close()
    try:
        await asyncio.wait_for(writer.wait_closed(), CLOSE_TIMEOUT)
    except (OSError, asyncio.TimeoutError):
        writer.transport.abort()


class Relay:
    def __init__(self, max_rooms=128, max_connections=512):
        self.max_rooms = max_rooms
        self.max_connections = max_connections
        self.rooms = {}
        self.connections = set()

    def register(self, connection, kind, payload):
        if kind == HOST:
            if len(payload) != 1 or not 1 <= payload[0] <= MAX_PEERS:
                raise ProtocolError("Host requires a peer limit from 1 to 32")
            if len(self.rooms) >= self.max_rooms:
                raise ProtocolError("The relay is full")
            while True:
                code = f"{secrets.randbelow(10 ** CODE_LENGTH):0{CODE_LENGTH}d}".encode("ascii")
                if code not in self.rooms:
                    break
            room = Room(code, connection, payload[0])
            if connection.send(HOSTED, code):
                connection.room = room
                self.rooms[code] = room
            return

        if kind != JOIN:
            raise ProtocolError("First multiplayer frame must create or join a room")
        if len(payload) != CODE_LENGTH or not payload.isdigit():
            raise ProtocolError("Join requires a 16-digit room code")
        room = self.rooms.get(payload)
        if room is None or room.host.writer.is_closing():
            raise ProtocolError("Room is unavailable")
        if len(room.guests) >= room.max_peers or room.next_peer_id > 0xFFFFFFFF:
            raise ProtocolError("Room is full")
        if connection.send(JOINED):
            connection.room = room
            connection.peer_id = room.next_peer_id
            room.next_peer_id += 1
            room.guests[connection.peer_id] = connection
            room.send_peer_count()

    def unregister(self, connection):
        room = connection.room
        if room is None:
            return
        connection.room = None
        if connection is room.host:
            del self.rooms[room.code]
            for guest in room.guests.values():
                guest.room = None
                guest.send(ERROR, b"Host closed the room")
                guest.writer.close()
            room.guests.clear()
        else:
            del room.guests[connection.peer_id]
            room.send_peer_count()

    def forward_data(self, connection, data):
        if not data or b"\0" in data:
            raise ProtocolError("Multiplayer messages must be nonempty text without NUL bytes")
        try:
            data.decode("utf-8")
        except UnicodeDecodeError as error:
            raise ProtocolError("Multiplayer messages must be UTF-8") from error
        payload = struct.pack("!I", connection.peer_id) + data
        room = connection.room
        if connection is room.host:
            for guest in room.guests.values():
                guest.send(MESSAGE, payload)
        else:
            room.host.send(MESSAGE, payload)

    async def handle(self, reader, writer):
        connection = Connection(writer)
        if len(self.connections) >= self.max_connections:
            connection.send(ERROR, b"The relay is full")
            writer.transport.abort()
            return
        self.connections.add(connection)
        heartbeat = None
        try:
            kind, payload = await asyncio.wait_for(read_frame(reader), REQUEST_TIMEOUT)
            self.register(connection, kind, payload)
            if connection.room is None:
                return
            heartbeat = asyncio.create_task(keep_alive(connection))
            while connection.room is not None and not writer.is_closing():
                kind, payload = await read_frame(reader)
                # The host can close while read_frame is suspended.
                if connection.room is None or writer.is_closing():
                    break
                connection.check_send_rate(len(payload))
                if kind == PONG and not payload:
                    connection.pong.set()
                elif kind == DATA:
                    self.forward_data(connection, payload)
                else:
                    raise ProtocolError("Invalid frame for a running multiplayer room")
                # A peer with many buffered frames must yield to other rooms.
                await asyncio.sleep(0)
        except ProtocolError as error:
            connection.send(ERROR, str(error).encode("utf-8"))
        except asyncio.TimeoutError:
            connection.send(ERROR, b"Room request timed out")
        except (OSError, asyncio.IncompleteReadError):
            pass
        finally:
            self.unregister(connection)
            try:
                if heartbeat is not None:
                    heartbeat.cancel()
                    await asyncio.gather(heartbeat, return_exceptions=True)
                await close_writer(writer)
            finally:
                self.connections.discard(connection)


def tls_context(cert, key):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(cert, key)
    return context


async def serve(options):
    relay = Relay(options.max_rooms, options.max_connections)
    server = await asyncio.start_server(
        relay.handle, options.bind, options.port,
        ssl=tls_context(options.cert, options.key),
        ssl_handshake_timeout=REQUEST_TIMEOUT, ssl_shutdown_timeout=CLOSE_TIMEOUT,
        limit=MAX_OUTBOX,
    )
    async with server:
        for listener in server.sockets:
            address, port = listener.getsockname()[:2]
            endpoint = f"[{address}]:{port}" if ":" in address else f"{address}:{port}"
            print(f"Listening on {endpoint}", flush=True)
        await server.serve_forever()


def positive_integer(text):
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("must be a positive integer")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bind", default="127.0.0.1", help="relay listening address")
    parser.add_argument("--port", type=int, default=443, help="TLS port (0 for a free port)")
    parser.add_argument("--cert", required=True, help="TLS server certificate PEM")
    parser.add_argument("--key", required=True, help="TLS server private key PEM")
    parser.add_argument("--max-rooms", type=positive_integer, default=128)
    parser.add_argument("--max-connections", type=positive_integer, default=512)
    options = parser.parse_args()
    if not 0 <= options.port <= 65535:
        parser.error("--port must be from 0 to 65535")
    try:
        asyncio.run(serve(options))
    except KeyboardInterrupt:
        pass
    except OSError as error:
        parser.exit(1, f"Could not run relay: {error}\n")


if __name__ == "__main__":
    main()
