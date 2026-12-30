"""The service commands as a user runs them, shared by the macOS and Windows tests."""

import http.client
from pathlib import Path
import socket
import time
from typing import Callable


def free_ports() -> tuple[int, int]:
    """macOS keeps a closed port from other accounts for a while, so take fresh ones."""
    with socket.socket() as first, socket.socket() as second:
        first.bind(("127.0.0.1", 0))
        second.bind(("127.0.0.1", 0))
        return first.getsockname()[1], second.getsockname()[1]


def connect(port: int, timeout: float) -> http.client.HTTPConnection:
    """A command that restarts the hub returns before the hub listens again."""
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=timeout)
    deadline = time.monotonic() + 10
    while True:
        try:
            connection.connect()
            return connection
        except ConnectionRefusedError:
            if time.monotonic() > deadline:
                raise
            time.sleep(.05)


def exercise(admin: Callable[..., bytes], history: Path, key: Path,
             read: Callable[[Path], bytes] = Path.read_bytes,
             connected: Callable[[], None] = lambda: None, newline: bytes = b"\n") -> None:
    """Set up a hub and a probe, enroll, change, revoke and stop them.

    admin(program, *args, ok=True, data=b"") runs a command and returns its output.
    connected() makes further checks while both services run."""
    port, web = free_ports()

    def request(path: str, method: str = "GET", body: bytes | None = None, **headers):
        connection = connect(web, 5)
        connection.request(method, path, body, headers)
        response = connection.getresponse()
        response.body = response.read()
        connection.close()
        return response

    assert b"Not configured" in admin("quectop", "status")
    admin("quectop-hub", "add", "early", ok=False)
    admin("quectop-hub", "up", "--probes", f"127.0.0.1:{port}", "--http", f"127.0.0.1:{web}")
    assert request("/hosts.txt").status == 403
    secret = admin("quectop-hub", "admin", "enable").decode().strip()
    headers = {"X-Quectop": "1", "Sec-Fetch-Site": "same-origin"}
    login = request("/login", "POST", **headers, **{"X-Quectop-Key": secret})
    assert login.status == 200, login.body
    headers["Cookie"] = login.getheader("Set-Cookie").split(";")[0]
    assert request("/hosts.txt", **headers).getheader("X-Quectop-Role") == "admin"
    board = b'\0\0\0\0{"boards":[]}'
    assert request("/boards.bin", "POST", board, **headers).status == 200
    assert request("/boards.bin", **headers).body == b"\1" + board[1:]
    assert request("/admin/viewer", "POST", **headers, **{"X-Quectop-Key": "viewer"}).status == 200
    device = {"X-Device": "browser", "X-Endpoint": f"127.0.0.1:{port}"}
    assert request("/admin/add", "POST", **headers, **device).body.startswith(b"qt2_")
    assert request("/admin/revoke", "POST", **headers, **device).status == 200

    token = admin("quectop-hub", "add", "fixture", "--advertise", "127.0.0.1", "--quiet")
    admin("quectop", "up", "--stdin", data=token.replace(b"/fixture/", b"/other/"), ok=False)
    assert b"Connected" in admin("quectop", "up", "--stdin", data=token.strip() + newline)
    status = admin("quectop", "status")
    assert all(text in status for text in (b"running", b"enabled", b"  connected")), status
    assert token.split(b"/")[-1].strip() not in status + read(key)
    assert b"fixture  connected" in admin("quectop-hub", "status")
    admin("quectop", "up")
    admin("quectop", "set", "--points", "123", ok=False)
    admin("quectop", "set", "--publish-ms", "2000")
    assert b"publish-ms  2000" in admin("quectop", "status")
    connected()
    admin("quectop-hub", "revoke", "fixture")
    assert b"fixture" not in admin("quectop-hub", "status")
    time.sleep(6)
    before = read(history)
    admin("quectop", "down")
    assert read(history) != before, "stopping lost buffered samples"
    for _ in range(2):
        admin("quectop-hub", "down")
    status = admin("quectop", "status")
    assert b"stopped" in status and b"disabled" in status, status
