"""Exercise a local TLS relay with native Z# host and client processes."""

import hashlib
import os
from pathlib import Path
import re
import shutil
import ssl
import subprocess
import sys
import tempfile
import time


SETTINGS = """zsharp = type.settings
Project: "Online Relay Test":
PID: "online_relay_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Native TLS relay integration regression.":
ZSharp: [1.5.0.0]:
Dependencies (
 zsharpheadless:1.0.0.0
):
"""


HOST = """zsharp = type.script
noticed room Server[] (
 import ZSharp.Multiplayer():
 noticed brain Start[] (
  if[not Multiplayer.hostOnline("127.0.0.1", PORT, "PIN", 2)] (
   Print(Multiplayer.error()):
   feed:
  ) else ()
  number Messages = 0:
  text FirstSender = "":
  text Code = "":
  number Remaining = 800:
  loop (
   if[Code == "" and Multiplayer.inviteCode() != ""] (
    Code = Multiplayer.inviteCode():
    File.write("invite.txt", Code):
   ) else ()
   text Message = Multiplayer.receive():
   text Sender = Multiplayer.sender():
   if[Message == "ready" and Sender != "" and Sender != FirstSender] (
    FirstSender = Sender:
    Messages = Messages + 1:
   ) else ()
   if[Messages == 2 and Multiplayer.peerCount() == 2] (
    if[Multiplayer.send("both guests ready")] (
     Print("online broadcast ok"):
    ) else ( Print(Multiplayer.error()): )
    wait(200ms):
    loop.end:
   ) else ()
   Remaining = Remaining - 1:
   if[Remaining == 0] (
    Print(Multiplayer.error()):
    loop.end:
   ) else ()
   wait(10ms):
  )
  Multiplayer.close():
 )
)
"""


CLIENT = """zsharp = type.script
noticed room Client[] (
 import ZSharp.Multiplayer():
 noticed brain Start[] (
  text Invite = File.read("invite.txt"):
  if[not Multiplayer.joinOnline("127.0.0.1", PORT, "PIN", Invite)] (
   Print(Multiplayer.error()):
   feed:
  ) else ()
  status Sent = dead:
  number Remaining = 800:
  loop (
   if[Multiplayer.connected() and not Sent] (
    Sent = Multiplayer.send("ready"):
   ) else ()
   if[Multiplayer.receive() == "both guests ready" and Multiplayer.sender() == "host"] (
    Print("online guest received broadcast"):
    loop.end:
   ) else ()
   Remaining = Remaining - 1:
   if[Remaining == 0] (
    Print(Multiplayer.error()):
    loop.end:
   ) else ()
   wait(10ms):
  )
  Multiplayer.close():
 )
)
"""


WRONG_PIN = """zsharp = type.script
noticed room BadPin[] (
 import ZSharp.Multiplayer():
 noticed brain Start[] (
  Multiplayer.hostOnline("127.0.0.1", PORT, "PIN"):
  number Remaining = 400:
  loop (
   text Error = Multiplayer.error():
   if[Error != ""] (
    Print(Error):
    loop.end:
   ) else ()
   if[Multiplayer.inviteCode() != ""] (
    Print("invalid pin created room"):
    loop.end:
   ) else ()
   Remaining = Remaining - 1:
   if[Remaining == 0] ( loop.end: ) else ()
   wait(10ms):
  )
  Multiplayer.close():
 )
)
"""


def await_match(path, pattern, process, timeout=12):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if path.exists():
            match = re.search(pattern, path.read_text(encoding="utf-8"))
            if match:
                return match
        if process.poll() is not None:
            stdout = process.communicate()[0] if process.stdout else ""
            raise RuntimeError(f"Process exited while waiting for {path.name}: {stdout}")
        time.sleep(0.02)
    raise RuntimeError(f"Timed out while waiting for {path.name}")


def main():
    executable = Path(sys.argv[1]).resolve(strict=True)
    openssl = sys.argv[2] if len(sys.argv) > 2 else shutil.which("openssl")
    if openssl is None:
        raise RuntimeError("OpenSSL CLI is required for an isolated relay certificate")
    relay_program = Path(__file__).resolve().parent.parent / "tools" / "multiplayer-relay.py"
    with tempfile.TemporaryDirectory(prefix="zsharp-online-relay-") as folder:
        root = Path(folder)
        cert = root / "relay.pem"
        key = root / "relay.key"
        subprocess.run([
            openssl, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
            "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
            "-keyout", key, "-out", cert,
        ], cwd=root, check=True, capture_output=True, timeout=20)
        pin = hashlib.sha256(ssl.PEM_cert_to_DER_cert(cert.read_text(encoding="ascii"))).hexdigest()
        (root / "project.zsettings").write_text(SETTINGS, encoding="utf-8")
        environment = dict(os.environ, ZSHARP_SKIP_UPDATE_CHECK="1",
                           ZSHARP_SKIP_DESKTOP_INTEGRATION="1",
                           XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"))
        options = dict(cwd=root, env=environment, text=True, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
        participants = []
        relay_log = root / "relay.log"
        with relay_log.open("w", encoding="utf-8") as log:
            relay = subprocess.Popen([
                sys.executable, relay_program, "--bind", "127.0.0.1", "--port", "0",
                "--cert", cert, "--key", key,
            ], cwd=root, stdout=log, stderr=subprocess.STDOUT)
        try:
            port = await_match(relay_log, r"Listening on 127\.0\.0\.1:(\d+)", relay)[1]
            fixtures = {
                "Server.zsharp": (HOST, pin),
                "Client.zsharp": (CLIENT, pin),
                "WrongPin.zsharp": (WRONG_PIN, "0" * 64 if pin != "0" * 64 else "1" * 64),
            }
            for name, (source, leaf_pin) in fixtures.items():
                (root / name).write_text(source.replace("PORT", port).replace("PIN", leaf_pin),
                                         encoding="utf-8")
            compile_client = subprocess.run([executable, "compile", "Client.zsharp", "-o", "Client.zbc"],
                                            timeout=20, **options)
            assert compile_client.returncode == 0, compile_client.stdout
            wrong = subprocess.run([executable, "run", "WrongPin.zsharp", "--headless"],
                                   timeout=12, **options)
            assert wrong.returncode == 0 and "invalid pin created room" not in wrong.stdout, wrong.stdout
            assert "certificate pin does not match" in wrong.stdout, wrong.stdout

            server = subprocess.Popen([executable, "run", "Server.zsharp", "--headless"], **options)
            participants.append((server, "online broadcast ok"))
            await_match(root / "invite.txt", r"^[0-9]{16}$", server)
            for mode, filename in (("run", "Client.zsharp"), ("run-bytecode", "Client.zbc")):
                client = subprocess.Popen([executable, mode, filename], **options)
                participants.append((client, "online guest received broadcast"))
            for process, expected in participants:
                stdout, _ = process.communicate(timeout=15)
                assert process.returncode == 0 and expected in stdout, (process.args, stdout)
        finally:
            for process, _ in participants:
                if process.poll() is None:
                    process.kill()
                    process.communicate(timeout=5)
            relay.terminate()
            relay.wait(timeout=5)
    print("PASS TLS relay, rejected wrong leaf pin, and two-client source/bytecode broadcast")


if __name__ == "__main__":
    main()
