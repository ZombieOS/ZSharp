"""Run the online relay regressions against a local TLS listener."""

import asyncio
import importlib.util
from pathlib import Path
import shutil
import ssl
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


RELAY_PATH = Path(__file__).resolve().parents[1] / "tools" / "multiplayer-relay.py"
spec = importlib.util.spec_from_file_location("zsharp_multiplayer_relay", RELAY_PATH)
relay = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = relay
spec.loader.exec_module(relay)


class RelayTests(unittest.IsolatedAsyncioTestCase):
    @classmethod
    def setUpClass(cls):
        openssl = shutil.which("openssl")
        if openssl is None:
            raise unittest.SkipTest("OpenSSL CLI is needed to make a disposable test certificate")
        directory = tempfile.TemporaryDirectory()
        cls.addClassCleanup(directory.cleanup)
        cls.cert = Path(directory.name) / "cert.pem"
        cls.key = Path(directory.name) / "key.pem"
        subprocess.run(
            [openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes",
             "-days", "1", "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
             "-keyout", str(cls.key), "-out", str(cls.cert)],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
        )

    async def asyncSetUp(self):
        self.relay = relay.Relay()
        self.listener = await asyncio.start_server(
            self.relay.handle, "127.0.0.1", 0,
            ssl=relay.tls_context(self.cert, self.key), ssl_shutdown_timeout=1,
        )
        self.address = self.listener.sockets[0].getsockname()
        self.tls = ssl.create_default_context(cafile=str(self.cert))
        self.writers = []

    async def asyncTearDown(self):
        self.listener.close()
        await self.listener.wait_closed()
        await asyncio.gather(*(relay.close_writer(writer) for writer in self.writers))

    async def connect(self, kind, payload):
        reader, writer = await asyncio.open_connection(*self.address, ssl=self.tls)
        self.writers.append(writer)
        await self.send(writer, kind, payload)
        return reader, writer

    @staticmethod
    async def send(writer, kind, payload=b""):
        writer.write(struct.pack("!HB", len(payload) + 1, kind) + payload)
        await writer.drain()

    @staticmethod
    async def receive(reader):
        async def read():
            size = struct.unpack("!H", await reader.readexactly(2))[0]
            frame = await reader.readexactly(size)
            return frame[0], frame[1:]
        return await asyncio.wait_for(read(), timeout=2)

    async def assert_error(self, reader, message):
        self.assertEqual(await self.receive(reader), (relay.ERROR, message))
        self.assertEqual(await asyncio.wait_for(reader.read(), timeout=2), b"")

    async def test_room_routing_limit_and_close(self):
        host, host_writer = await self.connect(relay.HOST, b"\x02")
        kind, code = await self.receive(host)
        self.assertEqual(kind, relay.HOSTED)
        self.assertTrue(len(code) == 16 and code.isdigit())

        guest_one, guest_one_writer = await self.connect(relay.JOIN, code)
        self.assertEqual(await self.receive(guest_one), (relay.JOINED, b""))
        self.assertEqual(await self.receive(host), (relay.PEERS, b"\x01"))
        guest_two, guest_two_writer = await self.connect(relay.JOIN, code)
        self.assertEqual(await self.receive(guest_two), (relay.JOINED, b""))
        self.assertEqual(await self.receive(host), (relay.PEERS, b"\x02"))
        refused, _ = await self.connect(relay.JOIN, code)
        await self.assert_error(refused, b"Room is full")

        await self.send(guest_one_writer, relay.DATA, b"amber")
        self.assertEqual(await self.receive(host), (relay.MESSAGE, struct.pack("!I", 1) + b"amber"))
        await self.send(guest_two_writer, relay.DATA, b"blue")
        self.assertEqual(await self.receive(host), (relay.MESSAGE, struct.pack("!I", 2) + b"blue"))
        message = ("\u00e9" * 2048).encode("utf-8")
        await self.send(host_writer, relay.DATA, message)
        for guest in guest_one, guest_two:
            self.assertEqual(await self.receive(guest), (relay.MESSAGE, struct.pack("!I", 0) + message))

        await relay.close_writer(guest_one_writer)
        self.assertEqual(await self.receive(host), (relay.PEERS, b"\x01"))
        replacement, replacement_writer = await self.connect(relay.JOIN, code)
        self.assertEqual(await self.receive(replacement), (relay.JOINED, b""))
        self.assertEqual(await self.receive(host), (relay.PEERS, b"\x02"))
        await self.send(replacement_writer, relay.DATA, b"rejoined")
        self.assertEqual(await self.receive(host), (relay.MESSAGE, struct.pack("!I", 3) + b"rejoined"))

        await relay.close_writer(host_writer)
        for guest in guest_two, replacement:
            await self.assert_error(guest, b"Host closed the room")
        closed, _ = await self.connect(relay.JOIN, code)
        await self.assert_error(closed, b"Room is unavailable")

    async def test_bad_requests_and_data(self):
        for kind, payload, error in (
            (relay.HOST, b"\x00", b"Host requires a peer limit from 1 to 32"),
            (relay.HOST, b"\x21", b"Host requires a peer limit from 1 to 32"),
            (relay.JOIN, b"1234", b"Join requires a 16-digit room code"),
            (relay.DATA, b"before registering", b"First multiplayer frame must create or join a room"),
        ):
            with self.subTest(kind=kind, payload=payload):
                peer, _ = await self.connect(kind, payload)
                await self.assert_error(peer, error)

        for payload, error in (
            (b"a" * 4097, b"Invalid multiplayer frame length"),
            (b"", b"Multiplayer messages must be nonempty text without NUL bytes"),
            (b"a\0b", b"Multiplayer messages must be nonempty text without NUL bytes"),
            (b"\xff", b"Multiplayer messages must be UTF-8"),
        ):
            with self.subTest(payload=payload[:3]):
                host, writer = await self.connect(relay.HOST, b"\x01")
                self.assertEqual((await self.receive(host))[0], relay.HOSTED)
                await self.send(writer, relay.DATA, payload)
                await self.assert_error(host, error)

    async def test_heartbeat_timeout(self):
        with patch.multiple(relay, PING_INTERVAL=0.025, PONG_TIMEOUT=0.1):
            host, writer = await self.connect(relay.HOST, b"\x01")
            self.assertEqual((await self.receive(host))[0], relay.HOSTED)
            self.assertEqual(await self.receive(host), (relay.PING, b""))
            await self.send(writer, relay.PONG)
            self.assertEqual(await self.receive(host), (relay.PING, b""))
            await self.assert_error(host, b"Multiplayer connection timed out")


if __name__ == "__main__":
    unittest.main()
