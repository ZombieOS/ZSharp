"""Check that native request deadlines and failures release resources safely."""

import concurrent.futures
import http.client
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import tempfile
import threading


FIXTURE_ROOT = Path(__file__).resolve().parent.parent

SCRIPT = """
zsharp = type.script

noticed room Main[] (
    import ZSharp.Server():
    import ZSharp.Session():
    import ZSharp.SQL():
    import ZSharp.JSON():

    noticed brain Start[] (
        text Database = SQL.open("cleanup.db"):
        SQL.execute(Database, "CREATE TABLE entries (id INTEGER PRIMARY KEY)"):
        SQL.execute(Database, "CREATE TABLE concurrency (arrived INTEGER NOT NULL)"):
        SQL.execute(Database, "INSERT INTO concurrency VALUES (0)"):
        SQL.close(Database):
        Session.configure("integration", 60, dead):
        Server.route("POST", "/login", [Main:Main:Login]):
        Server.route("POST", "/fail", [Main:Main:Fail]):
        Server.route("POST", "/rotate", [Main:Main:Rotate]):
        Server.route("GET", "/user", [Main:Main:User]):
        Server.route("GET", "/check", [Main:Main:Check]):
        Server.route("GET", "/slow", [Main:Main:Slow]):
        Server.route("POST", "/stop", [Main:Main:Stop]):
        Server.listen("127.0.0.1", 0, "", 8, 1024, 500):
        Print("Listening " + Server.port()):
    )

    noticed brain Login[] (
        Session.start("alice"):
        Server.respond(200, "ok"):
    )

    noticed brain Fail[] (
        Session.rotate():
        text Database = SQL.open("cleanup.db"):
        SQL.begin(Database):
        SQL.execute(Database, "INSERT INTO entries VALUES (41)"):
        number Bad = 1 / 0:
        Server.respond(200, "unexpected " + Bad):
    )

    noticed brain User[] (
        Server.respond(200, Session.user()):
    )

    noticed brain Rotate[] (
        Session.rotate():
        text Database = SQL.open("cleanup.db"):
        SQL.execute(Database, "UPDATE concurrency SET arrived = arrived + 1"):
        Function.call(Main:Main:WaitForOtherRotation [Database]):
    )

    noticed brain WaitForOtherRotation[text Database] (
        JSON Count = JSON.parse(SQL.execute(Database, "SELECT arrived FROM concurrency")):
        if[Count.rows[0][0] >= 2] (
            SQL.close(Database):
            Server.respond(200, "rotated"):
        ) else (
            wait(10ms):
            Function.call(Main:Main:WaitForOtherRotation [Database]):
        )
    )

    noticed brain Check[] (
        text Database = SQL.open("cleanup.db"):
        status Started = SQL.begin(Database):
        JSON Result = JSON.parse(SQL.execute(Database, "SELECT count(*) FROM entries")):
        SQL.rollback(Database):
        SQL.close(Database):
        Server.respond(200, JSON.stringify(Result) + " " + Started):
    )

    noticed brain Slow[] (
        number Tick = 0:
        loop (
            number.set:Tick = Tick + 1:
        )
    )

    noticed brain Stop[] (
        Server.respond(200, "done"):
        Server.stop():
    )
)
"""


def request(port, method, path, cookie=None):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=8)
    try:
        connection.request(
            method, path, b"" if method == "POST" else None,
            {"Cookie": cookie} if cookie else {},
        )
        reply = connection.getresponse()
        return reply.status, reply.read(), reply.getheader("Set-Cookie")
    finally:
        connection.close()


def run(binary, root):
    shutil.copyfile(
        FIXTURE_ROOT / "examples/native-web/project.zsettings",
        root / "project.zsettings",
    )
    script = root / "Main.zsharp"
    script.write_text(SCRIPT, encoding="utf-8")
    with subprocess.Popen(
        [binary, "run", str(script)], cwd=root,
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
    ) as process:
        lines = queue.Queue()
        threading.Thread(target=lambda: lines.put(process.stdout.readline()), daemon=True).start()
        try:
            line = lines.get(timeout=15)
            if not line:
                process.wait(timeout=10)
                raise AssertionError(process.stderr.read())
            assert line.startswith("Listening "), (line, process.poll())
            port = int(line.split()[1])
            status, _, cookie_header = request(port, "POST", "/login")
            assert status == 200 and cookie_header.startswith("integration=")
            cookie = cookie_header.split(";", 1)[0]
            assert request(port, "GET", "/user", cookie)[:2] == (200, b"alice")

            # The route stages both a session rotation and a database write, then fails.
            assert request(port, "POST", "/fail", cookie) == (500, b"Internal server error", None)
            assert request(port, "GET", "/user", cookie)[:2] == (200, b"alice")
            assert request(port, "GET", "/user", cookie + "; " + cookie)[:2] == (200, b"")
            status, data, _ = request(port, "GET", "/check")
            assert status == 200 and b'"rows":[[0]]' in data and data.endswith(b" alive"), data

            assert request(port, "GET", "/slow")[:2] == (504, b"Request timed out")
            assert request(port, "GET", "/user", cookie)[:2] == (200, b"alice")
            with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
                rotations = list(pool.map(
                    lambda _: request(port, "POST", "/rotate", cookie), range(2),
                ))
            assert sorted(status for status, _, _ in rotations) == [200, 409], rotations
            rotated_header = next(header for status, _, header in rotations if status == 200)
            rotated_cookie = rotated_header.split(";", 1)[0]
            assert request(port, "GET", "/user", rotated_cookie)[:2] == (200, b"alice")
            assert request(port, "GET", "/user", cookie)[:2] == (200, b"")
            assert request(port, "POST", "/stop")[:2] == (200, b"done")
            assert process.wait(timeout=10) == 0
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="zsharp-web-safety-") as directory:
        run(str(Path(sys.argv[1]).resolve()), Path(directory))
    print("Request deadline, SQLite rollback and session isolation passed")
