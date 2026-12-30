#!/usr/bin/env python3
"""Exercise both CLIs with an isolated HOME and a test-only service manager."""

import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import plistlib
import select
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import termios
import time

ROOT = Path(__file__).resolve().parents[1]
MACOS = sys.platform == "darwin"
LOOPBACK = "lo0" if MACOS else "lo"


def finished(number):
    try:
        os.kill(number, 0)
    except ProcessLookupError:
        return True
    state = subprocess.run(["ps", "-o", "stat=", "-p", str(number)], capture_output=True)
    return state.stdout.strip()[:1] in (b"", b"Z")


def stop(pid):
    number = int(pid.read_text())
    os.kill(number, signal.SIGTERM)
    pid.unlink()
    for _ in range(200):
        if finished(number):
            break
        time.sleep(.01)


def start(home, name, command):
    with (home / "log").open("ab") as log:
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=log, stderr=log)
    (home / (name + ".pid")).write_text(str(process.pid))


def launchd():
    """Stand in for launchctl in test builds only. Run the job as its plist says."""
    verb, target, *rest = sys.argv[1:]
    home = Path.home()
    domain = f"gui/{os.getuid()}"
    if verb == "bootstrap":
        assert target == domain
        path = Path(*rest)
        assert path.parent == home / "Library/LaunchAgents"
        job = plistlib.loads(path.read_bytes())
        assert job["Label"] == path.stem and job["RunAtLoad"] is True
        assert job["KeepAlive"] == {"SuccessfulExit": False} and "UserName" not in job
        assert Path(job["StandardErrorPath"]).parent == home / "Library/Logs"
        name = path.stem.removeprefix("com.toxdes.")
        assert job["ProgramArguments"] == [str(home / name), "run", "--managed-user"]
        for failure in (home / "fail-start", home / "fail-restart"):
            if failure.exists():
                failure.unlink()
                return 5
        assert not (home / (name + ".pid")).exists()
        start(home, name, job["ProgramArguments"])
        return 0
    assert not rest and target.startswith(domain + "/com.toxdes.")
    pid = home / (target.split("com.toxdes.")[1] + ".pid")
    if not pid.exists():
        return 113
    if verb == "bootout":
        stop(pid)
    else:
        assert verb == "print", verb
    return 0


def manager():
    """Stand in for systemctl in test builds only. Run the actual monitor."""
    assert sys.argv[1:4] == ["--user", "--no-ask-password", "--no-pager"]
    verb, unit = sys.argv[4:]
    name = unit.removesuffix(".service")
    assert name in ("quectop", "quectop-hub")
    home = Path.home()
    pid = home / (name + ".pid")
    enabled = home / (name + ".enabled")
    if verb in ("start", "restart") and (home / f"fail-{verb}").exists():
        (home / f"fail-{verb}").unlink()
        return 1
    if verb == "try-restart":
        if not pid.exists():
            return 0
        verb = "restart"
    if verb == "is-enabled":
        return 0 if enabled.exists() else 1
    if verb == "is-active":
        return 0 if pid.exists() else 3
    if verb == "enable":
        enabled.touch()
    elif verb == "disable":
        enabled.unlink()
    elif verb in ("stop", "restart"):
        if not pid.exists():
            return 0
        stop(pid)
    elif verb != "start":
        raise ValueError(verb)
    if verb in ("start", "restart"):
        start(home, name, [home / name, "run", "--managed-user"])
    return 0


def enabled(home, name):
    if MACOS:
        return (home / f"Library/LaunchAgents/com.toxdes.{name}.plist").exists()
    return (home / (name + ".enabled")).exists()


def build(home, sanitize):
    # No runtime executable-path override in the installed programs.
    systemctl = home / ("launchctl" if MACOS else "systemctl")
    systemctl.write_bytes(Path(__file__).read_bytes())
    systemctl.chmod(0o700)
    if MACOS:
        (home / "Library").mkdir()
        for name, source in [("quectop", "main.c"), ("quectop-hub", "hub/main.c")]:
            subprocess.run(["cc", "-Os", "-std=c11", "-D_DARWIN_C_SOURCE", "-w",
                            '-DQUECTOP_VERSION="test"', f'-DLAUNCHCTL="{systemctl}"',
                            *(["-g", "-fsanitize=address,undefined",
                               "-fno-sanitize-recover=all"] if sanitize else []),
                            source, "vendor/monocypher/monocypher.c",
                            "vendor/monocypher/monocypher-ed25519.c",
                            *(["hub/assets.S"] if name.endswith("hub") else
                              ["-framework", "IOKit", "-framework", "CoreFoundation"]),
                            "-o", home / name], cwd=ROOT, check=True)
        return
    for name, source in [("quectop", "main.c"), ("quectop-hub", "hub/main.c")]:
        flags = ["-Os", "-ffreestanding", "-fno-builtin", "-fno-pie", "-no-pie",
                 '-DQUECTOP_VERSION="test"', f'-DSYSTEMCTL="{systemctl}"']
        if sanitize:
            flags += ["-g", "-fsanitize=address,undefined", "-fno-sanitize-recover=all"]
        harness = home / "main.c"
        harness.write_text(f'#include "{ROOT / source}"\n' + """
#if HUB_CLI
_Static_assert(MAX_HOSTS == 64 && MAX_PROBES == 64 && MAX_CLIENTS == 32, "hub capacity");
_Static_assert(RING_MAX_BYTES == (256u << 20), "ring limit");
_Static_assert(CLIENT_TIMEOUT_NS == 10000000000ULL, "HTTP deadline");
#endif
int main(int argc, char **argv, char **env) {
#if HUB_CLI
    struct probe peer = {.last_ns = 42, .timeout_ms = HELLO_TIMEOUT_MS};
    if (probe_deadline(&peer) != 10000000042ULL) return 2;
    peer.timeout_ms = transport_timeout_ms(30000);
    if (probe_deadline(&peer) != 150000000042ULL) return 2;
#endif
    long stack[1024];
    unsigned long n = 0;
    stack[n++] = argc;
    if (argc > 256) return 2;
    for (int i = 0; i <= argc; i++) stack[n++] = (long)argv[i];
    while (*env && n < 1020) stack[n++] = (long)*env++;
    stack[n++] = 0;
    stack[n++] = 0;
    stack[n++] = 0;
    entry(stack);
}
""")
        subprocess.run(["cc", *flags, str(harness), "vendor/monocypher/monocypher.c",
                        "vendor/monocypher/monocypher-ed25519.c",
                        *(["hub/assets.S"] if name.endswith("hub") else []),
                        "-o", home / name], cwd=ROOT, check=True)


def check_prompt(probe, env):
    for interrupt in (False, True):
        # macOS revokes a terminal when its session ends, so read it through master.
        master, slave = os.openpty()
        before = termios.tcgetattr(master)
        try:
            with subprocess.Popen([probe, "up", "--user"], env=env,
                                  preexec_fn=lambda: os.login_tty(slave),
                                  pass_fds=(slave,)) as child:
                try:
                    prompt = b""
                    while b"Device credential" not in prompt:
                        assert select.select([master], [], [], 5)[0], prompt
                        prompt += os.read(master, 256)
                    assert not termios.tcgetattr(master)[3] & termios.ECHO
                    if interrupt:
                        child.send_signal(signal.SIGINT)
                    else:
                        os.write(master, b"invalid-private-test-input\n")
                    shown = b""
                    deadline = time.monotonic() + 5
                    # macOS ends the process only once its output has been read.
                    while child.poll() is None and time.monotonic() < deadline:
                        if select.select([master], [], [], .05)[0]:
                            shown += os.read(master, 4096)
                    assert child.wait(timeout=0) in (1, -signal.SIGINT)
                    assert termios.tcgetattr(master) == before
                    if select.select([master], [], [], .05)[0]:
                        shown += os.read(master, 4096)
                    assert b"private-test-input" not in shown
                finally:
                    if child.poll() is None:
                        child.kill()
        finally:
            os.close(slave)
            os.close(master)


def check_private(path, directory=False):
    attrs = path.lstat()
    assert attrs.st_uid == os.getuid(), path
    assert attrs.st_mode == (stat.S_IFDIR | 0o700 if directory else stat.S_IFREG | 0o600), path
    if not directory:
        assert attrs.st_nlink == 1, path


def check_headers(response):
    assert response.getheader("Cache-Control") == "no-store"
    assert response.getheader("X-Content-Type-Options") == "nosniff"
    assert response.getheader("Referrer-Policy") == "no-referrer"
    assert response.getheader("Connection") == "close"
    assert response.getheader("Access-Control-Allow-Origin") is None
    policy = response.getheader("Content-Security-Policy").split("; ")
    assert "default-src 'self'" in policy and "frame-ancestors 'none'" in policy


def exercise(home):
    from managed import connect  # Not beside the copy that stands in for systemctl.

    probe, hub = home / "quectop", home / "quectop-hub"
    env = dict(os.environ, HOME=str(home))

    def run(binary, *args, data=b"", ok=True):
        result = subprocess.run([binary, *args, "--user"], input=data, capture_output=True,
                                env=env, timeout=12)
        assert result.returncode == (0 if ok else 1), (args, result.returncode, result.stderr)
        assert b"runtime error" not in result.stderr and b"Sanitizer" not in result.stderr
        return result.stdout

    assert b"Not configured" in run(probe, "status")
    check_prompt(probe, env)
    for token in (b"qt1_0.0.0.0:7070/web1/" + b"1"*64, b"", b"qt1_", b"qt1_hub:1/x/" + b"0"*64, b"qt1_hub:1/../" + b"a"*64,
                  b"qt1_hub:1/n/" + b"a"*65, b"qt1_hub:1/n/\x00", b"z"*8192):
        run(probe, "up", "--stdin", data=token, ok=False)
    config = home / ".config" / "quectop-managed"
    assert not any(f.name != ".lock" for f in config.iterdir())
    sentinel = home / "sentinel"
    sentinel.write_bytes(b"x")
    keys = config / ".keys"
    for kind in ("symlink", "hardlink", "fifo"):
        if kind == "symlink":
            keys.symlink_to(sentinel)
        elif kind == "hardlink":
            keys.hardlink_to(sentinel)
        else:
            os.mkfifo(keys)
        run(probe, "up", "--stdin", data=b"qt1_localhost:7070/web1/" + b"1"*64, ok=False)
        assert sentinel.read_bytes() == b"x"
        keys.unlink()

    with socket.socket() as sock:
        for port in range(3000, 65536):
            try:
                sock.bind(("127.0.0.1", port))
                break
            except OSError:
                continue
    endpoint = f"127.0.0.1:{port}"
    (home / "fail-start").touch()
    run(hub, "up", "--probes", endpoint, "--http", "off", ok=False)
    assert not enabled(home, "quectop-hub")
    assert not (home / "quectop-hub.pid").exists()
    run(hub, "up", "--probes", endpoint, "--http", "off", "--advertise", "127.0.0.1")
    with socket.socket() as sock:
        for http_port in range(3000, 65536):
            try:
                sock.bind(("127.0.0.1", http_port))
                break
            except OSError:
                continue
    run(hub, "set", "--http", f"127.0.0.1:{http_port}")

    def request(path, method="GET", body=None, **headers):
        conn = connect(http_port, 3)
        conn.request(method, path, body=body, headers=headers)
        response = conn.getresponse()
        response.body = response.read()
        conn.close()
        return response

    assert request("/hosts.txt").status == 403
    key = run(hub, "admin", "enable").decode().strip()
    assert key.startswith("qtadmin_") and len(key) == 72
    run(hub, "admin", "enable", ok=False)
    hub_dir = home / ".config/quectop-hub-managed"
    check_private(hub_dir, directory=True)
    check_private(hub_dir / ".devices", directory=True)
    for name in (".admin", ".lock", "options", ".devices/.keys"):
        check_private(hub_dir / name)
    assert (hub_dir / ".admin").read_text() == "P" + hashlib.blake2b(key.encode(), digest_size=32).hexdigest()
    sign_in = request("/")
    assert sign_in.status == 200 and b"Sign in" in sign_in.body
    check_headers(sign_in)
    assert "form-action 'none'" in sign_in.getheader("Content-Security-Policy")
    assert request("/style.css").status == 200
    assert request("/app.js").status == 401
    subprocess.run(["bun", "-e", "new Function(await Bun.stdin.text())"],
                   input=request("/login.js").body, check=True)
    assert request("/hosts.txt").status == 401
    assert request("/h/test/live.v2.bin", "HEAD").status == 401
    headers = {"X-Quectop-Key": key, "X-Quectop": "1"}
    assert request("/login", "POST", **headers).status == 403
    headers["Sec-Fetch-Site"] = "same-origin"
    login = request("/login", "POST", **headers)
    assert login.status == 200
    check_headers(login)
    cookie = login.getheader("Set-Cookie")
    assert cookie.startswith("__Host-quectop=") and "Path=/" in cookie and "Domain=" not in cookie
    assert all(flag in cookie for flag in ("Secure", "HttpOnly", "SameSite=Strict", "Max-Age=34560000"))
    session = cookie.split(";")[0]
    dashboard = request("/index.html", Cookie=session)
    assert dashboard.status == 200 and dashboard.getheader("X-Quectop-Role") == "admin"
    check_headers(dashboard)
    api = {"X-Quectop": "1", "Sec-Fetch-Site": "same-origin"}
    assert request("/admin/devices", **api).status == 403
    assert request("/admin/address", **api).status == 403
    api["Cookie"] = session
    advertised = home / ".config/quectop-hub-managed/address"
    assert request("/admin/address", **api).body == endpoint.encode()
    advertised.unlink()
    assert request("/admin/address", **api).body == b""  # loopback only
    snapshot = b'\0\0\0\0{"boards":[],"devices":[["web1","Desk"]]}' + b" " * 8192
    assert request("/boards.bin", "POST", snapshot, **api).status == 200
    assert request("/boards.bin", "POST", snapshot, **api).status == 409
    assert request("/boards.bin", **api).body == b"\1" + snapshot[1:]
    add = {**api, "X-Device": "browser", "X-Endpoint": endpoint}
    assert request("/admin/add", "POST", **{**add, "X-Device": "../bad"}).status == 400
    issued = int(time.time())
    credential = request("/admin/add", "POST", **add).body
    registry = hub_dir / ".devices/.keys"
    expiry = int(registry.read_bytes()[1:9], 16)
    assert issued + 600 <= expiry <= int(time.time()) + 600
    assert credential.startswith(f"qt2_{endpoint}/browser/".encode())
    assert request("/admin/add", "POST", **add).status == 409
    assert request("/admin/devices", **api).body == b"!browser\n"
    assert b"browser" in run(hub, "status")
    previous = credential
    credential = request("/admin/renew", "POST", **add).body
    assert credential.startswith(b"qt2_") and credential != previous
    run(probe, "up", "--token", previous, ok=False)
    run(probe, "up", "--token", credential.replace(b"qt2_", b"qt1_"), ok=False)
    assert b"Connected" in run(probe, "up", "--token", credential, "--interface", LOOPBACK)
    assert request("/admin/renew", "POST", **add).status == 412
    assert credential.split(b"/")[-1] not in keys.read_bytes()
    assert not (config / ".claim").exists()
    assert request("/admin/address", **api).body == endpoint.encode()
    advertised.write_text("example.org:7001")
    assert request("/admin/address", **api).body == b"example.org:7001"
    advertised.write_text(endpoint)
    run(probe, "down")
    permanent = keys.read_bytes()
    (config / "options").unlink()
    keys.unlink()
    # Another installation cannot reuse the same token.
    run(probe, "up", "--token", credential, ok=False)
    assert not keys.exists()
    # Simulate a lost receipt after the hub committed the original key.
    row = b"browser " + credential.split(b"/")[-1] + b"\n"
    tag = hashlib.blake2b(row, digest_size=32).hexdigest().encode()
    (config / ".claim").write_bytes(tag + permanent.split()[1])
    assert b"Connected" in run(probe, "up", "--token", credential, "--interface", LOOPBACK)
    assert keys.read_bytes() == permanent
    assert request("/admin/revoke", "POST", **add).status == 200
    assert b"browser" not in run(hub, "status")
    assert b"disconnected" in run(probe, "status")
    run(probe, "down")
    config.rename(home / "enrolled")
    config.mkdir(mode=0o700)
    (config / ".lock").touch(mode=0o600)
    expired = request("/admin/add", "POST", **add).body
    registry.write_bytes(b"!00000001" + registry.read_bytes()[9:])
    run(probe, "up", "--token", expired, ok=False)
    assert not keys.exists()
    assert request("/admin/revoke", "POST", **add).status == 200
    # IPv6: a dual-stack listener, a bracketed address and a quoted command.
    run(hub, "set", "--probes", f"[::]:{port}")
    printed = subprocess.run([hub, "add", "six", "--advertise", "[::1]", "--user"], env=env,
                             capture_output=True, timeout=12)
    assert printed.returncode == 0 and printed.stderr.endswith(b"echo  | sudo quectop up --stdin"), printed
    assert printed.stdout.startswith(f"'qt2_[::1]:{port}/six/".encode()) and printed.stdout.endswith(b"'\n")
    assert b"Connected" in run(probe, "up", "--token", printed.stdout.strip(b"'\n"), "--interface", LOOPBACK)
    assert b"six  connected" in run(hub, "status")
    assert request("/admin/address", **api).body == f"[::1]:{port}".encode()
    run(probe, "down")
    config.rename(home / "six")
    config.mkdir(mode=0o700)
    (config / ".lock").touch(mode=0o600)
    run(hub, "revoke", "six")
    run(hub, "set", "--probes", endpoint)
    advertised.write_text(endpoint)
    password = "long viewer password 123"
    def viewer_login(secret):
        return request("/login", "POST", **{**headers, "X-Quectop-Key": secret})
    assert request("/admin/viewer", **api).body == b"off"
    for invalid in ("x" * 129, key):
        assert request("/admin/viewer", "POST", **api, **{"X-Quectop-Key":invalid}).status == 400
    assert request("/admin/viewer", "POST", **api, **{"X-Quectop-Key":password}).status == 200
    check_private(registry.parent / ".viewer")
    check_private(registry.parent / "boards.v1.bin")
    assert password.encode() not in (registry.parent / ".viewer").read_bytes()
    assert request("/hosts.txt").status == 401
    viewer = viewer_login(password).getheader("Set-Cookie").split(";")[0]
    read = {**api, "Cookie":viewer}
    assert request("/index.html", **read).getheader("X-Quectop-Role") == "viewer"
    assert request("/boards.bin", **read).body == b"\1" + snapshot[1:]
    assert request("/boards.bin", "POST", snapshot, **read).status == 403
    for path in ("devices", "address", "viewer"):
        assert request("/admin/"+path, **read).status == 403
    for path in ("add", "renew", "revoke", "viewer", "viewer/disable"):
        assert request("/admin/"+path, "POST", **read).status == 403
    assert request("/admin/viewer", "POST", **api, **{"X-Quectop-Key":password+"2"}).status == 200
    assert request("/hosts.txt", **read).status == 401
    assert request("/admin/viewer", **api).body == b"on"
    assert viewer_login(password).status == 401
    # Guessed passwords wait. The admin key cannot be guessed and never does.
    assert viewer_login(password).status == 429
    assert request("/login", "POST", **headers).status == 200
    time.sleep(1.1)
    logout = request("/logout", "POST", Cookie=session, **headers)
    assert logout.status == 200 and "Max-Age=0" in logout.getheader("Set-Cookie")
    run(hub, "admin", "public", ok=False)
    run(hub, "admin", "private")
    assert request("/hosts.txt").status == 401
    viewer = viewer_login(password+"2").getheader("Set-Cookie").split(";")[0]
    # Sessions survive a restart and repeat sign-ins.
    assert request("/hosts.txt", Cookie=viewer).status == 200
    assert request("/hosts.txt", Cookie=session).getheader("X-Quectop-Role") == "admin"
    assert request("/login", "POST", **headers).getheader("Set-Cookie").split(";")[0] == session
    # A short password is weak but allowed.
    assert request("/admin/viewer", "POST", **api, **{"X-Quectop-Key":"short"}).status == 200
    assert request("/hosts.txt", Cookie=viewer).status == 401
    assert viewer_login("short").status == 200
    # An empty password opens read access without signing in.
    for empty in ({"X-Quectop-Key":""}, {}):
        assert request("/admin/viewer", "POST", **api, **empty).status == 200
        assert request("/admin/viewer", **api).body == b"open"
    assert (registry.parent / ".viewer").read_bytes() == b"open"
    root = request("/")
    assert root.status == 200 and b"Sign in" not in root.body
    assert b"Sign in" in request("/login").body
    assert request("/hosts.txt").getheader("X-Quectop-Role") == "guest"
    assert request("/hosts.txt", Cookie=viewer).getheader("X-Quectop-Role") == "guest"
    assert viewer_login("short").status == 401
    assert request("/boards.bin", "POST", snapshot, **{**api, "Cookie":""}).status == 403
    for path in ("devices", "viewer"):
        assert request("/admin/"+path, **{**api, "Cookie":""}).status == 403
    assert request("/hosts.txt", Cookie=session).getheader("X-Quectop-Role") == "admin"
    assert request("/admin/viewer/disable", "POST", **api).status == 200
    assert request("/hosts.txt").status == 401
    assert request("/hosts.txt", Cookie=viewer).status == 401
    assert request("/admin/viewer", **api).body == b"off"
    assert request("/admin/viewer", "POST", **api).status == 200
    assert request("/hosts.txt").status == 200
    lock = os.open(registry.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        fcntl.flock(lock, fcntl.LOCK_EX)
        run(hub, "admin", "private", ok=False)
        assert request("/admin/viewer/disable", "POST", **api).status == 423
    finally:
        os.close(lock)
    settings = registry.parent / ".viewer"
    settings.chmod(0o644)
    run(hub, "admin", "private", ok=False)
    settings.chmod(0o600)
    run(hub, "admin", "private")
    assert request("/hosts.txt").status == 401
    assert request("/admin/viewer", **api).body == b"off"
    run(hub, "admin", "private")
    assert request("/hosts.txt").status == 401
    assert run(hub, "admin", "rotate").decode().strip() != key
    assert request("/hosts.txt", Cookie=session).status == 401
    assert request("/login", "POST", **headers).status == 401
    run(hub, "admin", "disable")
    assert request("/hosts.txt").status == 403
    run(hub, "set", "--http", "off")
    hub_options = home / ".config" / "quectop-hub-managed" / "options"
    intact = hub_options.read_bytes()
    for damaged in (b"", b"--http off\n", b"--probes 0.0.0.0:7070\n", intact[:-1],
                    b"--data-dir /tmp\0suffix\n", b"x" * 4096):
        hub_options.write_bytes(damaged)
        run(hub, "add", "web1", "--advertise", "127.0.0.1", ok=False)
        run(hub, "status", ok=False)
        assert not (hub_options.parent / ".devices/.keys").read_bytes()
    hub_options.write_bytes(intact)
    token = run(hub, "add", "web1", "--quiet")
    assert token.startswith(f"qt2_{endpoint}/web1/".encode())
    run(hub, "add", "web1", ok=False)
    run(hub, "add", ".bad", ok=False)
    run(hub, "add", "x"*65, ok=False)
    run(hub, "add", "x"*64)
    with (config / ".lock").open() as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        run(probe, "up", "--stdin", data=token, ok=False)
        assert not keys.exists()
    # A wrong device name cannot redeem the token.
    run(probe, "up", "--stdin", data=token.replace(b"/web1/", b"/other/"), ok=False)
    assert b"Connected" in run(probe, "up", "--stdin", "--interface", LOOPBACK, data=token)
    assert b"web1  connected" in run(hub, "status")
    assert token.split(b"/")[-1].strip() not in run(probe, "status")
    check_private(config, directory=True)
    for path in (keys, config / "options", config / ".lock", registry):
        check_private(path)
    pid = (home / "quectop.pid").read_bytes()
    run(probe, "up")
    assert (home / "quectop.pid").read_bytes() == pid
    options = config / "options"
    saved = options.read_bytes()
    # An interrupted set can leave a running service on an old inode.
    replacement = config / "replacement"
    replacement.write_bytes(saved)
    replacement.chmod(0o600)
    replacement.replace(options)
    assert b"Connected" in run(probe, "up")
    assert (home / "quectop.pid").read_bytes() != pid
    for args in [("--points", "123"), ("--publish-ms", "0"), ("--publish-ms", "9"*50),
                 ("--hub", "x\n--services bad"), ("--interface", "bad"), ("--services", ","),
                 ("--data-dir", "/" + "x"*4095), ("--hub", "foo:23", "--hub", "bar:23")]:
        run(probe, "set", *args, ok=False)
        assert options.read_bytes() == saved
    (home / "fail-restart").touch()
    run(probe, "set", "--publish-ms", "2000", ok=False)
    assert options.read_bytes() == saved
    run(probe, "set", "--publish-ms", "1000")
    assert b"--publish-ms 1000" in options.read_bytes()
    assert (home / "quectop.pid").read_bytes() != pid
    run(hub, "revoke", "web1")
    assert b"web1" not in run(hub, "status")
    assert b"disconnected" in run(probe, "status")
    run(probe, "down")
    run(probe, "set", "--publish-ms", "2000")
    assert not (home / "quectop.pid").exists()
    assert keys.exists() and b"disabled" in run(probe, "status")
    run(hub, "down")
    run(hub, "down")
    before = hub_options.read_bytes()
    (home / "fail-start").touch()
    run(hub, "up", "--http", "127.0.0.1:8081", ok=False)
    assert hub_options.read_bytes() == before
    assert not enabled(home, "quectop-hub")
    assert not (home / "quectop-hub.pid").exists()
    # Import private 0.1.x files, preserving credentials and existing history.
    old = home / "old"
    old.mkdir()
    config.rename(old / "probe")
    (home / ".config" / "quectop-hub-managed").rename(old / "hub")
    legacy = old / "key"
    legacy.write_bytes(b"web1 " + token.split(b"/")[-1])
    legacy.chmod(0o644)
    run(hub, "up", "--keys", legacy, ok=False)
    legacy.chmod(0o600)
    valid = legacy.read_bytes()
    for invalid in (b"web1 incomplete\n", b"web1 " + b"0" * 64 + b"\n", valid * 2):
        legacy.write_bytes(invalid)
        run(hub, "up", "--keys", legacy, "--probes", endpoint, "--http", "off", ok=False)
    legacy.write_bytes(valid)
    alias = home / "alias"
    alias.symlink_to(old)
    run(hub, "up", "--keys", alias / "key", ok=False)
    run(hub, "up", "--keys", legacy, "--probes", endpoint, "--http", "off")
    run(hub, "down")
    hub_config = home / ".config" / "quectop-hub-managed"
    index = home / ".local/state/quectop-hub-managed/site/hosts.txt"
    original = index.read_bytes() if index.exists() else None
    index.write_bytes(b"x" * 1048576)
    assert b"unknown" in run(hub, "status")
    if original is None:
        index.unlink()
    else:
        index.write_bytes(original)
    (hub_config / "options").unlink()  # Interrupted after writing the registry.
    other = old / "other"
    other.write_bytes(legacy.read_bytes().replace(b"web1 ", b"web2 "))
    other.chmod(0o600)
    run(hub, "up", "--keys", other, ok=False)
    assert (hub_config / ".devices/.keys").read_bytes() == legacy.read_bytes()
    run(hub, "up", "--keys", legacy, "--probes", endpoint, "--http", "off")
    run(hub, "up", "--keys", legacy, ok=False)
    assert b"Connected" in run(probe, "up", "--key-file", legacy, "--hub", endpoint,
                               "--interface", LOOPBACK)
    assert b"web1  connected" in run(hub, "status")
    assert keys.read_bytes() == legacy.read_bytes()
    run(probe, "down")
    run(hub, "down")
    assert b"Sanitizer" not in (home / "log").read_bytes()


if __name__ == "__main__":
    if Path(sys.argv[0]).name == "systemctl":
        sys.exit(manager())
    if Path(sys.argv[0]).name == "launchctl":
        sys.exit(launchd())
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sanitize", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="quectop-cli-") as tmp:
        home = Path(tmp).resolve()  # /var is a symlink on macOS
        build(home, args.sanitize)
        try:
            exercise(home)
        finally:
            for pid in home.glob("*.pid"):
                try:
                    os.kill(int(pid.read_text()), signal.SIGTERM)
                except ProcessLookupError:
                    pass
    print("CLI enrollment, lifecycle, revocation and invalid input passed")
