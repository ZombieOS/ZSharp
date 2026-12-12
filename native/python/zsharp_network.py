"""Internal asynchronous networking worker; not a user-importable Z# package.

Uses the runtime's bundled CPython standard library and certificate verification.
Threads perform I/O only; the owning ZVM task polls and invokes Z# callbacks.
"""
from __future__ import annotations

import base64
import hashlib
import http.client
import json
import os
import re
import socket
import ssl
import struct
import threading
import time
import urllib.parse
from collections import deque

LIMIT = 1024 * 1024
FRAME_LIMIT = 8 * LIMIT
HTTP_WORKERS = threading.BoundedSemaphore(64)
HEADER_NAME = re.compile(r"[!#$%&'*+.^_`|~0-9A-Za-z-]+")
HEX_BODY = re.compile(r"[0-9A-Fa-f]*")
REDIRECT_STATUSES = {301, 302, 303, 307, 308}
contexts = {}
lock = threading.RLock()


class NetworkError(ValueError):
    """An error whose message contains no request data."""


def certificate_error_message(error):
    # OpenSSL's sanitized reason codes are stable. Avoid passing through
    # verify_message, which can include a request hostname.
    reasons = {
        9: "the certificate is not yet valid",
        10: "the certificate has expired",
        18: "the certificate is self-signed and untrusted",
        19: "the certificate chain contains an untrusted self-signed certificate",
        20: "a trusted issuer could not be found",
        21: "a trusted issuer could not be found",
        62: "the certificate does not match the hostname",
        64: "the certificate does not match the IP address",
    }
    reason = reasons.get(error.verify_code)
    return "TLS certificate verification failed" + (f" ({reason})" if reason else "")


def export(function):
    function.__zsharp_export__ = True
    return function


class Context:
    def __init__(self):
        self.requests = {}
        self.sockets = {}
        self.events = deque()
        self.event_bytes = 0
        self.closed = False
        self.serial = 0
        self.failure = None

    def emit(self, target, *args):
        with lock:
            if not self.closed and target:
                event = json.dumps({"target": target, "args": args}, ensure_ascii=False, separators=(",", ":"))
                size = len(event.encode("utf-8"))
                if len(self.events) >= 256 or self.event_bytes + size > 16 * LIMIT:
                    self.failure = "Network callback queue limit exceeded"
                    self.shutdown()
                    return
                self.events.append((event, size))
                self.event_bytes += size

    def shutdown(self):
        self.closed = True
        self.events.clear()
        self.event_bytes = 0
        for request in self.requests.values():
            abort_http(request)
        for entry in self.sockets.values():
            entry.close()


def url_parts(url, schemes):
    if not isinstance(url, str) or any(ord(char) <= 32 or ord(char) == 127 for char in url):
        raise NetworkError("URL must be text without spaces or control characters")
    try:
        parts = urllib.parse.urlsplit(url)
        valid_port = parts.port != 0
    except ValueError as exc:
        raise NetworkError("Invalid network URL") from exc
    if parts.scheme not in schemes or not parts.hostname or parts.username is not None or not valid_port:
        raise NetworkError("Unsupported URL or credentials in URL")
    if parts.fragment:
        raise NetworkError("Network URLs cannot contain fragments")
    return parts


def http_origin(parts):
    return parts.scheme, parts.hostname, parts.port or (443 if parts.scheme == "https" else 80)


def abort_http(request):
    request["active"] = False
    request["timer"].cancel()
    connection_socket = request["socket"]
    if connection_socket is not None:
        try:
            connection_socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass


def copy_http_response(response):
    expected = response.length
    if expected is not None and expected > LIMIT:
        raise NetworkError("HTTP response exceeds 1 MiB")
    payload = response.read(LIMIT + 1)
    if len(payload) > LIMIT:
        raise NetworkError("HTTP response exceeds 1 MiB")
    if expected is not None and len(payload) != expected:
        raise NetworkError("HTTP response body ended before the declared length")
    return payload


def send_http(request, parts, method, headers, data, redirect, deadline):
    origin = http_origin(parts)
    for _ in range(6):
        scheme, host, port = origin
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise NetworkError("Request timed out")
        if scheme == "https":
            connection = http.client.HTTPSConnection(host, port, timeout=remaining,
                                                     context=ssl.create_default_context())
        else:
            connection = http.client.HTTPConnection(host, port, timeout=remaining)
        try:
            connection.connect()
            with lock:
                if not request["active"]:
                    return None
                request["socket"] = connection.sock
            target = urllib.parse.urlunsplit(("", "", parts.path or "/", parts.query, ""))
            connection.request(method, target, body=data, headers=headers)
            with connection.getresponse() as response:
                location = response.getheader("Location")
                if response.status not in REDIRECT_STATUSES or not location:
                    if sum(len(key) + len(value) + 4 for key, value in response.getheaders()) > 65536:
                        raise NetworkError("HTTP response headers exceed 64 KiB")
                    return response.status, dict(response.getheaders()), copy_http_response(response)
                if redirect == "none":
                    raise NetworkError("HTTP redirect refused")
                next_url = urllib.parse.urljoin(parts.geturl(), location)
                parts = url_parts(next_url, ("http", "https"))
                if http_origin(parts) != origin:
                    raise NetworkError("Cross-origin HTTP redirect refused")
                if ((response.status in (301, 302) and method == "POST") or
                        (response.status == 303 and method not in ("GET", "HEAD"))):
                    method, data = "GET", None
                    headers = {key: value for key, value in headers.items()
                               if key.lower() not in ("content-type", "content-encoding", "content-language", "content-location")}
        finally:
            with lock:
                request["socket"] = None
            connection.close()
    raise NetworkError("HTTP redirect limit exceeded")


def http_request(context, options):
    parts = url_parts(options["url"], ("http", "https"))
    context.serial += 1
    name = options.get("name", f"Request{context.serial}")
    if not isinstance(name, str) or not name or len(name) > 256:
        raise NetworkError("HTTP request name must be 1 to 256 characters of text")
    if context.requests.get(name, {}).get("active"):
        raise NetworkError("HTTP request name is already active")
    if sum(r["active"] for r in context.requests.values()) >= 32:
        raise NetworkError("At most 32 active HTTP requests")
    timeout = options.get("timeout", 30000)
    if not isinstance(timeout, (int, float)) or not 1 <= timeout <= 300000:
        raise NetworkError("HTTP timeout must be 1..300000 ms")
    headers = options.get("headers", {})
    if isinstance(headers, str):
        try:
            headers = json.loads(headers)
        except (ValueError, RecursionError) as exc:
            raise NetworkError("HTTP headers must be valid JSON") from exc
    if not isinstance(headers, dict) or any(not isinstance(k, str) or not isinstance(v, str) for k, v in headers.items()):
        raise NetworkError("HTTP headers must be a JSON object of text values")
    if sum(len(key) + len(value) + 4 for key, value in headers.items()) > 32768:
        raise NetworkError("HTTP request headers exceed 32 KiB")
    names = set()
    for key, value in headers.items():
        lowered = key.lower()
        if (not HEADER_NAME.fullmatch(key) or lowered in names or lowered in {
                "host", "connection", "content-length", "transfer-encoding", "proxy-authorization", "upgrade", "trailer"} or
                any((ord(char) < 32 and char != "\t") or ord(char) == 127 or ord(char) > 255 for char in value)):
            raise NetworkError("Invalid, repeated or transport-managed HTTP header")
        names.add(lowered)
    method = options.get("method", "GET")
    method = method.upper() if isinstance(method, str) else None
    if method not in ("GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS"):
        raise NetworkError("Unsupported HTTP method")
    redirect = options.get("redirect", "none")
    if redirect not in ("none", "same-origin"):
        raise NetworkError('HTTP redirect must be "none" or "same-origin"')
    if options.get("credentials", "omit") != "omit":
        raise NetworkError('Same-origin HTTP credentials are available only in bZVM')
    response_encoding = options.get("responseEncoding", "text")
    if response_encoding not in ("text", "hex"):
        raise NetworkError('HTTP responseEncoding must be "text" or "hex"')
    data = None
    if "body" in options and "bodyHex" in options:
        raise NetworkError("HTTP request accepts either body or bodyHex")
    if "body" in options:
        if not isinstance(options["body"], str):
            raise NetworkError("HTTP body must be text")
        data = options["body"].encode("utf-8")
    if "bodyHex" in options:
        encoded = options["bodyHex"]
        if not isinstance(encoded, str) or len(encoded) % 2 or len(encoded) > 2 * LIMIT or not HEX_BODY.fullmatch(encoded):
            raise NetworkError("HTTP bodyHex requires hexadecimal pairs for up to 1 MiB of bytes")
        data = bytes.fromhex(encoded)
    if data and len(data) > LIMIT:
        raise NetworkError("HTTP body exceeds 1 MiB")
    if method in ("GET", "HEAD"):
        if data:
            raise NetworkError("GET/HEAD cannot have a body")
        data = None
    if not HTTP_WORKERS.acquire(blocking=False):
        raise NetworkError("HTTP connection workers are busy")
    deadline = time.monotonic() + timeout / 1000
    request = {"active": True, "error": options["onError"], "headers": "{}", "socket": None}

    def failed(message):
        with lock:
            if request["active"] and not context.closed:
                abort_http(request)
                context.emit(request["error"], message)

    request["timer"] = threading.Timer(timeout / 1000, failed, args=("Request timed out",))
    request["timer"].daemon = True
    context.requests[name] = request
    while len(context.requests) > 128:
        old = next((key for key, item in context.requests.items() if not item["active"]), None)
        if old is None:
            break
        del context.requests[old]

    def work():
        try:
            response = send_http(request, parts, method, headers, data, redirect, deadline)
            if response is None:
                return
            status, response_headers, payload = response
            if response_encoding == "text" and b"\0" in payload:
                raise NetworkError('HTTP body contains NUL bytes; use responseEncoding: "hex"')
            body = payload.hex() if response_encoding == "hex" else payload.decode("utf-8", errors="replace")
            with lock:
                if request["active"] and not context.closed:
                    request["active"] = False
                    request["timer"].cancel()
                    request["headers"] = json.dumps(response_headers)
                    context.emit(options["onResponse"], status, body)
        except NetworkError as exc:
            failed(str(exc))
        except ssl.SSLCertVerificationError as exc:
            failed(certificate_error_message(exc))
        except ssl.SSLError:
            failed("TLS connection failed")
        except TimeoutError:
            failed("Request timed out")
        except Exception:
            failed("HTTP connection or response failed")
        finally:
            HTTP_WORKERS.release()

    try:
        request["timer"].start()
        threading.Thread(target=work, daemon=True, name="ZVM HTTP").start()
    except RuntimeError:
        HTTP_WORKERS.release()
        abort_http(request)
        raise NetworkError("Could not start HTTP worker") from None


class Websocket:
    def __init__(self, context, url):
        self.parts = url_parts(url, ("ws", "wss"))
        self.context = context
        self.callbacks = {}
        self.state = "connecting"
        self.socket = None
        self.stopped = threading.Event()
        self.send_lock = threading.Lock()
        self.sending = deque()

    def close(self):
        self.state = "closing"
        self.stopped.set()
        sock = self.socket
        if sock:
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            sock.close()

    def exact(self, count):
        result = bytearray()
        while len(result) < count:
            if self.stopped.is_set() or self.context.closed:
                raise EOFError("Socket closed")
            try:
                part = self.socket.recv(count - len(result))
            except socket.timeout:
                self.flush()
                continue
            if not part:
                raise EOFError("Socket disconnected")
            result.extend(part)
        return bytes(result)

    def frame(self, opcode, payload):
        mask = os.urandom(4)
        size = len(payload)
        header = bytes((0x80 | opcode, 0x80 | size)) if size < 126 else (
            bytes((0x80 | opcode, 0x80 | 126)) + struct.pack("!H", size) if size <= 65535 else
            bytes((0x80 | opcode, 0x80 | 127)) + struct.pack("!Q", size))
        with self.send_lock:
            self.socket.sendall(header + mask + bytes(byte ^ mask[i % 4] for i, byte in enumerate(payload)))

    def flush(self):
        while True:
            with lock:
                if not self.sending:
                    return
                message = self.sending.popleft()
            self.frame(1, message)

    def run(self):
        code, reason = 1006, "Connection lost"
        try:
            parts = self.parts
            sock = socket.create_connection((parts.hostname, parts.port or (443 if parts.scheme == "wss" else 80)), timeout=10)
            if parts.scheme == "wss":
                sock = ssl.create_default_context().wrap_socket(sock, server_hostname=parts.hostname)
            self.socket = sock
            if self.stopped.is_set():
                return
            key = base64.b64encode(os.urandom(16)).decode("ascii")
            path = urllib.parse.urlunsplit(("", "", parts.path or "/", parts.query, ""))
            host = parts.hostname
            if ":" in host:
                host = f"[{host}]"
            if parts.port:
                host += f":{parts.port}"
            request = f"GET {path} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
            sock.sendall(request.encode("ascii"))
            response = bytearray()
            while not response.endswith(b"\r\n\r\n"):
                part = sock.recv(1)
                if not part or len(response) > 16384:
                    raise ValueError("Invalid WebSocket handshake")
                response.extend(part)
            lines = response.decode("iso-8859-1").split("\r\n")
            headers = dict(line.split(":", 1) for line in lines[1:] if ":" in line)
            headers = {k.lower(): v.strip() for k, v in headers.items()}
            accept = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode("ascii")).digest()).decode("ascii")
            if not lines[0].startswith("HTTP/1.1 101 ") or headers.get("sec-websocket-accept") != accept or headers.get("upgrade", "").lower() != "websocket" or "upgrade" not in [part.strip().lower() for part in headers.get("connection", "").split(",")]:
                raise ValueError("WebSocket handshake rejected")
            sock.settimeout(0.05)
            with lock:
                self.state = "open"
                self.context.emit(self.callbacks.get("connected"))
            fragments, fragment_kind = bytearray(), None
            while not self.stopped.is_set() and not self.context.closed:
                self.flush()
                first, second = self.exact(2)
                opcode, final = first & 15, bool(first & 128)
                if first & 0x70 or second & 0x80:
                    raise ValueError("Invalid WebSocket frame flags")
                size = second & 127
                if size == 126:
                    size = struct.unpack("!H", self.exact(2))[0]
                elif size == 127:
                    size = struct.unpack("!Q", self.exact(8))[0]
                if size > LIMIT or len(fragments) + size > LIMIT:
                    raise ValueError("WebSocket message exceeds 1 MiB")
                if opcode >= 8 and (not final or size > 125):
                    raise ValueError("Invalid WebSocket control frame")
                payload = self.exact(size)
                if opcode == 8:
                    if len(payload) == 1:
                        raise ValueError("Invalid WebSocket close frame")
                    code = struct.unpack("!H", payload[:2])[0] if payload else 1000
                    reason = payload[2:].decode("utf-8") if payload else ""
                    self.frame(8, payload)
                    break
                if opcode == 9:
                    self.frame(10, payload)
                    continue
                if opcode == 10:
                    continue
                if opcode in (1, 2):
                    if fragment_kind is not None:
                        raise ValueError("Unexpected new WebSocket message")
                    fragment_kind = opcode
                elif opcode != 0 or fragment_kind is None:
                    raise ValueError("Invalid WebSocket opcode")
                fragments.extend(payload)
                if final:
                    if fragment_kind != 1:
                        self.context.emit(self.callbacks.get("error"), "Binary WebSocket messages are not supported")
                    else:
                        self.context.emit(self.callbacks.get("callback"), fragments.decode("utf-8"))
                    fragments.clear()
                    fragment_kind = None
        except Exception as exc:
            if not self.stopped.is_set() and not self.context.closed:
                self.context.emit(self.callbacks.get("error"), str(exc))
        finally:
            if self.stopped.is_set():
                code, reason = 1000, ""
            if self.socket:
                self.socket.close()
            self.state = "closed"
            self.context.emit(self.callbacks.get("closed"), code, reason)


@export
def command(scope, operation, payload):
    args = json.loads(payload)
    with lock:
        context = contexts.setdefault(scope, Context())
        if operation == "shutdown":
            context.shutdown()
            contexts.pop(scope, None)
            return "null"
        if operation == "poll":
            if context.failure:
                raise NetworkError(context.failure)
            events = []
            batch_size = 64
            while context.events and len(events) < 16:
                event, size = context.events[0]
                if batch_size + size + 1 > FRAME_LIMIT:
                    break
                context.events.popleft()
                context.event_bytes -= size
                batch_size += size + 1
                events.append(event)
            active = bool(context.events) or any(r["active"] for r in context.requests.values()) or any(s.state != "closed" for s in context.sockets.values())
            return '{"active":' + str(active).lower() + ',"events":[' + ','.join(events) + ']}'
        if operation == "HTTP.request":
            options = dict(zip(args[::2], args[1::2]))
            try:
                http_request(context, options)
            except NetworkError as exc:
                context.emit(options["onError"], str(exc))
            return "null"
        if operation.startswith("HTTP."):
            request = context.requests.get(args[0])
            if request is None:
                raise NetworkError("Unknown HTTP request")
            if operation == "HTTP.responseHeaders":
                return json.dumps(request["headers"])
            if operation == "HTTP.requestCancel":
                if request["active"]:
                    abort_http(request)
                    context.emit(request["error"], "Request cancelled")
                return "null"
        method = operation.removeprefix("Websocket.")
        if method == "connect":
            url, name = args
            if not isinstance(name, str):
                raise NetworkError("Socket name must be text")
            if name in context.sockets and context.sockets[name].state != "closed":
                raise NetworkError("Socket name is already in use")
            if sum(s.state != "closed" for s in context.sockets.values()) >= 32:
                raise NetworkError("At most 32 sockets")
            entry = Websocket(context, url)
            context.sockets[name] = entry
            threading.Thread(target=entry.run, daemon=True, name="ZVM WebSocket").start()
            return "null"
        entry = context.sockets.get(args[0])
        if entry is None:
            raise NetworkError("Unknown socket name")
        if method in ("callback", "connected", "error", "closed"):
            entry.callbacks[method] = args[1]
            if method == "connected" and entry.state == "open":
                context.emit(args[1])
        elif method == "state":
            return json.dumps(entry.state)
        elif method == "send":
            if entry.state != "open":
                raise NetworkError("Socket must be open before sending")
            message = args[1]
            if not isinstance(message, str):
                raise NetworkError("WebSocket messages must be text")
            message = message.encode("utf-8")
            if len(message) > LIMIT or sum(len(item) for item in entry.sending) + len(message) > LIMIT:
                raise NetworkError("Socket send buffer/message exceeds 1 MiB")
            entry.sending.append(message)
        elif method == "close":
            entry.close()
        else:
            raise NetworkError("Unknown network operation")
        return "null"
