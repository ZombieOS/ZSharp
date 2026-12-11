"""Exercise Z# multiplayer between a headless server and native ZVM clients."""

import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


SETTINGS = """zsharp = type.settings
Project: "Multiplayer Test":
PID: "multiplayer_test":
Version: [1.0.0.0]:
Authors: ["Z# Tests"]:
Description: "Native multiplayer regression.":
ZSharp: [1.5.0.0]:
Dependencies (
 zsharpheadless:1.0.0.0
):
"""

SERVER = """zsharp = type.script
noticed room Server[] (
 import ZSharp.Multiplayer():
 noticed brain Start[] (
  if[not Multiplayer.host(PORT, 3)] (
   Print(Multiplayer.error()):
  ) else (
   number Messages = 0:
   text FirstSender = "":
   number Remaining = 500:
   loop (
    text Message = Multiplayer.receive():
    text Sender = Multiplayer.sender():
    if[Message == "ready" and Sender != "" and Sender != FirstSender] (
     FirstSender = Sender:
     Messages = Messages + 1:
    ) else ()
    if[Messages == 2 and Multiplayer.peerCount() == 2] (
     if[Multiplayer.send("Both clients ready")] (
      Print("broadcast ok"):
     ) else ()
     wait(200ms):
     loop.end:
    ) else ()
    Remaining = Remaining - 1:
    if[Remaining == 0] ( loop.end: ) else ()
    wait(10ms):
   )
  )
  Multiplayer.close():
 )
)
"""

CLIENT = """zsharp = type.script
noticed room Client[] (
 import ZSharp.Multiplayer():
 noticed brain Start[] (
  if[Multiplayer.join("127.0.0.1", PORT)] (
   number Remaining = 500:
   status Sent = dead:
   loop (
    if[Multiplayer.connected() and not Sent] (
     Sent = Multiplayer.send("ready"):
    ) else ()
    if[Multiplayer.receive() == "Both clients ready" and Multiplayer.sender() == "host"] (
     Print("client received broadcast"):
     loop.end:
    ) else ()
    Remaining = Remaining - 1:
    if[Remaining == 0] ( loop.end: ) else ()
    wait(10ms):
   )
  ) else ( Print(Multiplayer.error()): )
  Multiplayer.close():
 )
)
"""


def main():
    executable = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="zsharp-multiplayer-") as directory:
        root = Path(directory)
        with socket.socket() as port_reservation:
            port_reservation.bind(("127.0.0.1", 0))
            port = port_reservation.getsockname()[1]
        settings = root / "project.zsettings"
        settings.write_text(SETTINGS, encoding="utf-8")
        (root / "Server.zsharp").write_text(SERVER.replace("PORT", str(port)), encoding="utf-8")
        (root / "Client.zsharp").write_text(CLIENT.replace("PORT", str(port)), encoding="utf-8")
        environment = dict(os.environ, ZSHARP_SKIP_UPDATE_CHECK="1",
                           XDG_CONFIG_HOME=str(root / "config"), XDG_DATA_HOME=str(root / "data"))
        options = dict(cwd=root, env=environment, text=True, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT)
        compile_result = subprocess.run([executable, "compile", "Client.zsharp", "-o", "Client.zbc"],
                                        timeout=20, **options)
        assert compile_result.returncode == 0, compile_result.stdout
        normal = subprocess.run([executable, "run", "Server.zsharp"], timeout=10, **options)
        assert normal.returncode != 0 and "--headless" in normal.stdout, normal.stdout
        settings.write_text(SETTINGS.replace(" zsharpheadless:1.0.0.0\n", ""), encoding="utf-8")
        denied = subprocess.run([executable, "run", "Server.zsharp", "--headless"], timeout=10, **options)
        assert denied.returncode != 0 and "requires zsharpheadless:1.0.0.0" in denied.stdout, denied.stdout
        settings.write_text(SETTINGS, encoding="utf-8")

        participants = []
        try:
            server = subprocess.Popen([executable, "run", "Server.zsharp", "--headless"], **options)
            participants.append((server, "broadcast ok"))
            # A short-lived readiness probe lets the clients start after the listener binds.
            deadline = time.monotonic() + 8
            while True:
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=0.1):
                        break
                except OSError:
                    if time.monotonic() >= deadline or server.poll() is not None:
                        raise RuntimeError(f"Server did not listen: {server.communicate(timeout=8)[0]}")
                    time.sleep(0.02)
            for command, entry in (("run", "Client.zsharp"), ("run-bytecode", "Client.zbc")):
                client = subprocess.Popen([executable, command, entry], **options)
                participants.append((client, "client received broadcast"))
            for process, marker in participants:
                output, _ = process.communicate(timeout=12)
                assert process.returncode == 0 and marker in output, (process.args, output)
        finally:
            for process, _ in participants:
                if process.poll() is None:
                    process.kill()
                    process.communicate()
    print("PASS: headless dependency gate and two-client native multiplayer broadcast")


if __name__ == "__main__":
    main()
