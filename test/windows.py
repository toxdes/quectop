#!/usr/bin/env python3
"""Check the Windows probe and hub, natively or with --runner wine on Linux."""

import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import urllib.error
import urllib.request

import managed
from verify import FILES, Shape, fnv, reader

METRICS = ("overall", "user", "system", "iowait", "steal", "cpu pressure",
           "memory pressure", "io pressure", "oom", "memory", "swap", "temperature")
runner: list[str] = []


def native(path: Path) -> str:
    return "Z:" + str(path).replace("/", "\\") if runner else str(path)


def run(*command, **options):
    return subprocess.run([*runner, *map(str, command)], capture_output=True, timeout=30, **options)


@contextmanager
def running(*command):
    with tempfile.TemporaryFile() as log:
        process = subprocess.Popen([*runner, *map(str, command)], stdout=log, stderr=log)
        try:
            yield process
        finally:
            alive = process.poll() is None
            process.kill()
            process.wait()
            log.seek(0)
            if not alive:
                raise AssertionError(f"exited early: {log.read().decode(errors='replace')}")


def wait(ready, what: str, seconds: float = 20):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        try:
            if result := ready():
                return result
        except (OSError, struct.error):
            pass
        time.sleep(0.05)
    raise AssertionError(f"timed out: {what}")


def snapshot(path: Path) -> dict:
    data = path.read_bytes()
    assert data[:8] == b"QUECTOPL" and struct.unpack("<I", data[-4:])[0] == fnv(data[:-4])
    cores, id_bits, metrics = struct.unpack_from("<3I", data, 52)
    interfaces, drives = struct.unpack_from("<2H", data, 124)
    frequencies, width, metadata, services = struct.unpack_from("<4I", data, 136)
    at, names = 160 + (cores * id_bits + frequencies * (id_bits + 1) + 7) // 8, []
    for _ in range(interfaces):
        names.append(data[at + 1:at + 1 + data[at]].decode())
        at += 1 + data[at]
    drive_names = []
    for _ in range(drives):
        drive_names.append(data[at + 1:at + 1 + data[at]].decode())
        at += 1 + data[at]
    shape = Shape(cores, frequencies, width, interfaces, drives)
    assert metrics == len(shape.widths), "unexpected layout"
    read = reader(data[160 + metadata:])
    valid = [read(1) for _ in range(metrics)]
    values = [v if ok else None for v, ok in zip([read(w) for w in shape.widths], valid)]
    return {
        "generated": struct.unpack_from("<Q", data, 24)[0],
        "memory_kib": struct.unpack_from("<Q", data, 40)[0],
        "swap_kib": struct.unpack_from("<Q", data, 128)[0],
        "cores": values[:cores],
        **dict(zip(METRICS, values[cores:cores + 8] + values[shape.oom:shape.oom + 4])),
        "disks busy": dict(zip(drive_names, values[cores + 8:shape.oom])),
        "disk rates": dict(zip(drive_names,
                               zip(*[iter(values[shape.drive_rates:shape.swap_activity])] * 2))),
        "disk latency": dict(zip(drive_names, values[shape.latency:])),
        "mhz": values[shape.temp + 1:shape.network],
        "network": dict(zip(names, zip(*[iter(values[shape.network:shape.drive_rates])] * 2))),
        "swap activity": values[shape.swap_activity], "services": services,
    }


def disks(path: Path) -> list[tuple]:
    data, found = path.read_bytes(), []
    count, at = struct.unpack_from("<I", data, 20)[0], 28
    for _ in range(count):
        read = reader(data[at:])
        source, mount, valid, size, _, inodes, _ = (
            read(16), read(16), read(1), read(6) + 1, read(1), read(1), read(7) + 1)
        assert not inodes, "unexpected inode count"
        total, used, free = (read(size) for _ in range(3))
        at += (48 + 3 * size + 7) // 8
        text = data[at:at + source + mount].decode()
        at += source + mount
        found.append((text[source:], text[:source], bool(valid), total, used, free))
    return found


def first_port() -> int:
    for port in range(3000, 65536):
        with socket.socket() as probe:
            try:
                probe.bind(("127.0.0.1", port))
                return port
            except OSError:
                continue
    raise AssertionError("no free port")


def check_probe(probe: Path, root: Path, services: str | None) -> None:
    data = root / "probe data \u00e9"
    options = ["--interval-ms", "250", "--publish-ms", "500", "--points", "16"]
    if services:
        options += ["--services", services]
    command = [probe, "run", "--data-dir", native(data) + "\\nested", *options]
    live = data / "nested" / "live.v2.bin"
    with running(*command):
        first = wait(lambda: live.exists() and snapshot(live), "live snapshot")
        second = wait(lambda: (s := snapshot(live))["generated"] > first["generated"] + 1000 and s,
                      "second snapshot")
        print(json.dumps(second, indent=1, ensure_ascii=False))
        busy, user, system = (second[k] for k in ("overall", "user", "system"))
        assert None not in second["cores"] and None not in (busy, user, system), "CPU missing"
        assert busy <= 1000 and abs(busy - user - system) <= 1, "inconsistent CPU shares"
        assert second["memory"] and second["memory_kib"], "memory missing"
        assert not any(second[k] is not None for k in (*METRICS[3:9], "swap activity")), \
            "unexpected Linux metric"
        if not runner:  # Wine may not count disk requests.
            assert second["disks busy"], "no physical disk"
            assert None not in second["disks busy"].values(), "disk busy share missing"
            assert all(None not in rates for rates in second["disk rates"].values()), "disk rates missing"
        assert all(v is None or 100 <= v <= 8191 for v in second["mhz"]), "invalid MHz"
        mounted = disks(live.with_name("disks.v2.bin"))
        print("disks", mounted)
        assert any(d[2] and d[3] >= d[4] for d in mounted), "no drive capacity"
        assert all(live.with_name(name).stat().st_size for name in FILES), "history missing"
        again = run(*command)
        assert again.returncode and b"another quectop owns" in again.stderr, again
        with live.open("rb"):  # Python on Windows does not share deletion.
            time.sleep(1.2)
        latest = snapshot(live)["generated"]
        wait(lambda: snapshot(live)["generated"] > latest, "snapshots after a blocked replacement")
    with running(*command):  # Reopens the same history.
        wait(lambda: snapshot(live)["generated"] > latest + 1000, "snapshot after a restart")
    if second["network"]:  # A device change converts the history and archives the old files.
        with running(*command, "--interface", "no-such-adapter"):
            wait(lambda: not snapshot(live)["network"], "snapshot with another layout")
        archives = list((data / "nested" / "archive").iterdir())
        assert len(archives) == 1 and {p.name for p in archives[0].iterdir()} == set(FILES), archives


def check_hub(probe: Path, hub: Path, root: Path, address: str) -> None:
    keys, data = root / "keys dir" / "keys", root / "hub"
    keys.parent.mkdir(parents=True)
    keys.write_text(f"windows-fixture {os.urandom(32).hex()}\n")
    keys.chmod(0o600)  # Wine derives access lists from modes; Windows inherits them.
    device = Path(shutil.copy(keys, root / "device-key"))
    if os.name == "nt":
        everyone = "*S-1-1-0"
        subprocess.run(["icacls", device, "/grant", f"{everyone}:R"], check=True, capture_output=True)
        refused = run(probe, "run", "--data-dir", native(root / "refused"), "--hub", "127.0.0.1:1",
                      "--key-file", native(device))
        assert refused.returncode and b"private" in refused.stderr, refused
        subprocess.run(["icacls", device, "/remove", everyone], check=True, capture_output=True)
    port = first_port()
    http = port + 1
    with running(hub, "run", "--data-dir", native(data), "--keys", native(keys),
                 "--probes", f"{address}:{port}", "--http", f"127.0.0.1:{http}") as server:
        with running(probe, "run", "--data-dir", native(root / "sender"), "--hub", f"{address}:{port}",
                     "--key-file", native(device), "--interval-ms", "250", "--publish-ms", "500",
                     "--points", "16"):
            replica = data / "h" / "windows-fixture"
            first = wait(lambda: snapshot(replica / "live.v2.bin"), "replica")
            wait(lambda: snapshot(replica / "live.v2.bin")["generated"] > first["generated"],
                 "replica update")
            wait(lambda: all((replica / name).exists() for name in FILES), "replica history")

            def get(path: str) -> bytes:
                with urllib.request.urlopen(f"http://127.0.0.1:{http}{path}", timeout=5) as reply:
                    return reply.read()
            assert b"<html" in get("/").lower()
            assert get("/h/windows-fixture/live.v2.bin")[:8] == b"QUECTOPL"
            row = get("/hosts.txt").decode().split("\n")[0].split("\t")
            assert row[:2] == ["windows-fixture", "1"] and int(row[3]) & (16 | 1024) == 16 | 1024, row
            with socket.create_connection(("127.0.0.1", http), timeout=5) as client:
                client.sendall(b"GET /app.js HTTP/1.1\r\nHost: x\r\n\r\n")
                client.shutdown(socket.SHUT_WR)  # finishes sending before it reads
                reply = b"".join(iter(lambda: client.recv(65536), b""))
            assert reply.endswith((data / "app.js").read_bytes()), "half-closed client dropped"
            missing = ["/.lock", "/h/windows-fixture/..%5chosts.txt"]
            if not runner:  # Wine reports a directory's name as it was opened.
                missing.append("/h/WINDOWS-FIXTURE/live.v2.bin")
            for path in missing:
                try:
                    get(path)
                except urllib.error.HTTPError as error:
                    assert error.code == 404, path
                else:
                    raise AssertionError(f"served {path}")
        wait(lambda: b"windows-fixture\t0\t" in (data / "hosts.txt").read_bytes(), "offline host")
        assert server.poll() is None


def check_idle_hub(hub: Path, root: Path) -> None:
    """Without --http the hub must sleep, not spin on an unused poll entry."""
    if os.name != "nt":
        return
    with running(hub, "run", "--data-dir", native(root / "idle"), "--probes",
                 f"127.0.0.1:{first_port()}") as process:
        time.sleep(3)
        seconds = subprocess.check_output(
            ["powershell", "-NoProfile", "-Command",
             f"(Get-Process -Id {process.pid}).CPU.ToString([cultureinfo]::InvariantCulture)"],
            text=True)
        print("idle hub CPU seconds", seconds.strip())
        assert float(seconds) < 0.3, "idle hub is busy"


def check_managed(probe: Path, hub: Path, root: Path) -> None:
    """The service commands: --user, or with administrator rights the real services."""
    env = dict(os.environ, LOCALAPPDATA=native(root / "local"))
    (root / "local").mkdir()
    elevated = b"requires a non-root" in run(probe, "status", "--user", env=env).stderr
    mode = [] if elevated else ["--user"]
    if elevated:
        drive = Path(os.environ["SystemDrive"] + "\\")
        shared = drive / "ProgramData"
        homes = [shared / "quectop-managed", shared / "quectop-hub-managed"]
        assert not any(home.exists() for home in homes), "quectop is already set up here"
        folder = drive / "Program Files" / "quectop-test"
        outside = run(probe, "up", "--stdin", input=b"")
        assert outside.returncode and b"Program Files" in outside.stderr, outside
        folder.mkdir()
        probe, hub = (Path(shutil.copy(binary, folder)) for binary in (probe, hub))
    else:
        homes = [root / "local" / name / "managed" for name in ("quectop", "quectop-hub")]

    def admin(program: str, *args, ok: bool = True, data: bytes = b"") -> bytes:
        result = run({"quectop": probe, "quectop-hub": hub}[program], *args, *mode,
                     input=data, env=env)
        assert (result.returncode == 0) == ok, (args, result)
        return result.stdout

    def connected() -> None:
        if elevated:
            rights = subprocess.check_output(["icacls", homes[0] / ".keys"], text=True)
            assert "Users" not in rights and "Everyone" not in rights, rights

    try:
        managed.exercise(admin, first_port(), homes[0] / "data" / FILES[0], homes[0] / ".keys",
                         connected=connected, newline=b"\r\n")
    finally:
        for binary in (probe, hub):
            run(binary, "down", *mode, env=env)
        if elevated:  # Created above; both were absent before.
            for path in (*homes, folder):
                shutil.rmtree(path, ignore_errors=True)
    print("managed", "services" if elevated else "sign-in processes", "passed")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="directory with quectop.exe and quectop-hub.exe")
    parser.add_argument("--runner", help="command that starts Windows programs, such as wine")
    parser.add_argument("--services", help="also report these services, such as EventLog,Spooler")
    parser.add_argument("--managed", action="store_true",
                        help="also test up, set and down; an administrator terminal installs "
                             "and removes the real services")
    options = parser.parse_args()
    if options.runner:
        if options.managed:
            parser.error("--managed needs Windows: Wine lacks file owners and access lists")
        runner.append(options.runner)
    probe, hub = (options.directory.resolve() / name for name in ("quectop.exe", "quectop-hub.exe"))
    for binary in (probe, hub):
        version = run(binary, "--version")
        assert not version.returncode and version.stdout.startswith(binary.stem.encode()), version
        assert run(binary, "--unknown").returncode == 1
        assert b"--data-dir" in run(binary, "--help").stdout
    with tempfile.TemporaryDirectory(prefix="quectop-windows-") as temporary:
        root = Path(temporary)
        check_probe(probe, root, options.services)
        for name, address in (("ipv4", "127.0.0.1"), ("ipv6", "[::1]")):
            check_hub(probe, hub, root / name, address)
        check_idle_hub(hub, root)
        if options.managed:
            check_managed(probe, hub, root)
    print("windows: startup, metrics, drives, ownership, blocked replacement, restart, "
          "device change, device keys, IPv4 and IPv6 replication and HTTP passed")


if __name__ == "__main__":
    main()
