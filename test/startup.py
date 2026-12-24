#!/usr/bin/env python3
"""Check startup, replication and the native executable layout."""

import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import tempfile
from typing import NamedTuple

from verify import FILES, layout_widths, reader, record_size, wait_live


MACHINES = {"amd64": "Advanced Micro Devices X86-64", "arm64": "AArch64", "armv6": "ARM"}
PAGE_SIZES = (4096, 16384, 65536)


class Segment(NamedTuple):
    offset: int
    address: int
    file_bytes: int
    memory_bytes: int
    align: int


def inspect_elf(path: Path, target: str):
    elf = subprocess.check_output(["readelf", "-hWlSd", path], text=True,
                                  env=dict(os.environ, LC_ALL="C"))
    machine = re.search(r"^\s*Machine:\s*(.+)$", elf, re.MULTILINE)
    assert machine and machine[1] == MACHINES[target], path
    assert re.search(r"^\s*Type:\s+DYN\b", elf, re.MULTILINE), f"{path} must be PIE"
    assert not re.search(r"^\s*INTERP\b|\(NEEDED\)", elf, re.MULTILINE), f"{path} must be static"
    segments = {"LOAD": [], "GNU_RELRO": []}
    for line in elf.splitlines():
        fields = line.split()
        if fields and fields[0] in segments:
            segments[fields[0]].append(Segment(*(int(fields[i], 16) for i in (1, 2, 4, 5, -1))))
    assert segments["LOAD"] and segments["LOAD"][0].offset == 0, path
    assert len(segments["GNU_RELRO"]) == 1, f"{path} must have one RELRO segment"
    relro, = segments["GNU_RELRO"]
    writable = [(section, int(start, 16), int(size, 16)) for section, start, size in re.findall(
        r"^\s*\[\s*\d+\]\s+(\.data|\.bss)\s+\S+\s+(\w+)\s+\w+\s+(\w+)", elf, re.MULTILINE)]
    assert any(section == ".bss" for section, _, _ in writable), path
    for page in (PAGE_SIZES if target == "arm64" else (4096,)):
        start, end = relro_range(relro, page)
        assert start < end and relro.address + relro.file_bytes <= end, (path, page, relro)
        for load in segments["LOAD"]:
            assert load.align >= page and (load.address - load.offset) % page == 0, (path, page, load)
        for section, address, size in writable:
            assert address >= end or address + size <= start, (path, page, section)
    return segments["LOAD"][0].address, relro, writable


def relro_range(relro: Segment, page: int) -> tuple[int, int]:
    return relro.address & -page, (relro.address + relro.memory_bytes) & -page


def check_mappings(pid: int, path: Path, layout, page: int) -> None:
    maps = []
    for line in Path(f"/proc/{pid}/maps").read_text().splitlines():
        area, perms, offset, _, _, *file = line.split(maxsplit=5)
        start, end = (int(bound, 16) for bound in area.split("-"))
        maps.append((start, end, perms, int(offset, 16), file))
    first_load, relro, writable = layout
    base = min(start for start, _, _, offset, file in maps if not offset and file == [str(path)])
    base -= first_load & -page

    def require_permissions(start: int, end: int, write: bool) -> None:
        cursor = start
        for left, right, perms, _, _ in maps:
            if right <= cursor:
                continue
            if left > cursor or perms[0] != "r" or (perms[1] == "w") != write:
                break
            cursor = min(right, end)
            if cursor == end:
                return
        raise AssertionError(f"{path} has incorrect permissions at {cursor:#x}")

    start, end = relro_range(relro, page)
    require_permissions(base + start, base + end, False)
    for _, start, size in writable:
        if size:
            require_permissions(base + start, base + start + size, True)


@contextmanager
def running(command):
    with subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) as process:
        try:
            yield process
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def first_port() -> int:
    with socket.socket() as sock:
        for port in range(3000, 65536):
            try:
                sock.bind(("127.0.0.1", port))
            except OSError:
                continue
            return port
    raise RuntimeError("no free loopback port")


JOBS = ("user/com.apple.Finder", "system/com.apple.logd", "user/com.quectop.missing")


def check_darwin_jobs(data: bytes, at: int) -> None:
    at += 1 + data[at]  # Host name.

    def counter():
        nonlocal at
        value = 0
        for shift in range(0, 64, 7):
            byte = data[at]
            at += 1
            value |= (byte & 127) << shift
            if byte < 128:
                return value
        raise AssertionError("invalid service counter")

    jobs = {}
    for _ in JOBS:
        size, flags = data[at:at + 2]
        at += 2
        name = data[at:at + size].decode()
        at += size
        age = counter() if flags & 16 else None
        rss = None
        if flags & 32:
            assert data[at] == 1, "expected only main-process RSS"
            at += 1
            rss = counter()
        jobs[name] = flags, age, rss
    assert at == len(data) - 4
    print("launchd (flags, age in seconds, RSS in KiB)", jobs)
    assert jobs[JOBS[0]][0] == 0xb2 and jobs[JOBS[0]][2] > 0
    assert jobs[JOBS[1]][0] in (0x92, 0xb2)
    assert jobs[JOBS[2]] == (0, None, None)


def check_darwin_snapshot(data: bytes, replica: Path, require_sensors: bool,
                          require_services: bool) -> None:
    cores, _, metrics = struct.unpack_from("<3I", data, 52)
    frequencies, width, metadata, services = struct.unpack_from("<4I", data, 120)
    read = reader(data[144 + metadata:])
    valid = [read(1) for _ in range(metrics)]
    assert any(valid[:cores]) and all(valid[cores:cores + 3]), "missing CPU ticks"
    assert not any(valid[cores + 3:cores + 7]), "unexpected iowait or PSI"
    assert frequencies in (0, cores), "unexpected frequency count"
    assert services == (len(JOBS) if require_services else 0), "unexpected service count"
    if require_services:
        pending, interfaces = struct.unpack_from("<2I", data, 104)
        layout = cores, frequencies, width, interfaces
        latest = (metrics + sum(layout_widths(*layout)) + 7) // 8
        sizes = [record_size(w, *layout) for w in struct.unpack_from("<5I", data, 64)]
        check_darwin_jobs(data, 144 + metadata + latest + sum(sizes) + pending * sizes[0])
    values = [read(10) for _ in range(cores + 9)]
    busy, user, system = values[cores:cores + 3]
    assert busy <= 1000 and abs(busy - user - system) <= 1, "invalid CPU percentages"
    assert valid[cores + 7] and 0 < values[cores + 7] <= 1000, "RAM unavailable"
    raw_temperature = read(12)
    temperature = (raw_temperature - 2048) / 10 if valid[cores + 9] else None
    assert temperature is None or 10 < temperature <= 150, "invalid CPU temperature"
    clocks = [read(width) for _ in range(frequencies)]
    active = [v for i, v in enumerate(clocks) if valid[cores + 10 + i]]
    assert all(100 <= v <= 10000 for v in active), "invalid MHz"
    if require_sensors:
        assert temperature is not None and active, "missing temperature or active frequencies"
    print("CPU temperature (°C)", temperature, "active clocks (MHz)", active)
    assert struct.unpack_from("<I", data, 108)[0] == 1 and all(valid[-2:]), "lo0 rates unavailable"
    disk = replica.with_name("disks.v1.bin").read_bytes()
    assert struct.unpack_from("<I", disk, 20)[0] > 0, "no local filesystems"
    mask = int((replica.parents[2] / "hosts.txt").read_text().strip().split("\t")[-1])
    expected = 16 | 256 | 1024 | (512 if require_services else 0)
    assert mask & ~(32 | 64 | 128) == expected, f"unexpected dashboard metrics {mask}"
    assert bool(mask & 128) == bool(frequencies)
    assert temperature is None or mask & 64
    assert all(replica.with_name(name).is_file() for name in FILES), "missing history"


def check_darwin_interfaces(probe: Path) -> None:
    with tempfile.TemporaryDirectory(prefix="quectop-interfaces-") as temporary:
        path = Path(temporary) / "live.v1.bin"
        generated = 0
        for _ in range(2):
            with running([probe, "--data-dir", temporary, "--interval-ms", "100",
                          "--publish-ms", "100"]) as client:
                data = wait_live(client, path, generated + 1)
                generated, = struct.unpack_from("<Q", data, 24)
                cores, bits = struct.unpack_from("<II", data, 52)
                frequencies, = struct.unpack_from("<I", data, 120)
                count, = struct.unpack_from("<I", data, 108)
                at = 144 + (cores * bits + frequencies * (bits + 1) + 7) // 8
                ids = reader(data[144:at])
                assert [ids(bits) for _ in range(cores)] == list(range(cores))
                assert [(ids(bits), ids(1)) for _ in range(frequencies)] == [
                    (i, 1) for i in range(frequencies)]
                names = []
                for _ in range(count):
                    size = data[at]
                    names.append(data[at + 1:at + 1 + size])
                    at += 1 + size
                assert all(name.startswith(b"en") for name in names)
                assert names == sorted(names, key=lambda name: (len(name), name))


def check_replication(probe: Path, hub: Path, layouts=None, page=None,
                      require_sensors=False, require_services=False) -> None:
    with tempfile.TemporaryDirectory(prefix="quectop-startup-") as temporary:
        root = Path(temporary)
        keys = root / "keys"
        keys.write_text("startup-fixture " + "01" * 32 + "\n")
        keys.chmod(0o600)
        address = f"127.0.0.1:{first_port()}"
        data = root / "hub"
        loopback = "lo0" if os.uname().sysname == "Darwin" else "lo"
        jobs = ["--services", ",".join((*JOBS, JOBS[0]))] if require_services else []
        with running([hub, "--data-dir", data, "--keys", keys, "--probes", address]) as server:
            with running([probe, "--data-dir", root / "probe", "--hub", address,
                          "--key-file", keys, "--interface", loopback, "--points", "16", *jobs,
                          "--interval-ms", "100", "--publish-ms", "200"]) as client:
                replica = data / "h" / "startup-fixture" / "live.v1.bin"
                try:
                    first = wait_live(server, replica)
                    generated, = struct.unpack_from("<Q", first, 24)
                    updated = wait_live(server, replica, generated + 1)
                except AssertionError:
                    if client.poll() is not None:
                        raise AssertionError(client.stderr.read().decode()) from None
                    raise
                if layouts is None:
                    check_darwin_snapshot(updated, replica, require_sensors, require_services)
                    return
                check_mappings(client.pid, probe, layouts[probe], page)
                check_mappings(server.pid, hub, layouts[hub], page)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="directory containing the two release binaries")
    parser.add_argument("--target", choices=[*MACHINES, "darwin"], required=True)
    parser.add_argument("--require-sensors", action="store_true",
                        help="require real CPU temperature and clock readings on Apple Silicon")
    parser.add_argument("--require-services", action="store_true",
                        help="check running Finder and logd jobs in a logged-in Mac session")
    parser.add_argument("--page-size", type=int, choices=PAGE_SIZES,
                        help="check the actual kernel page size, live replication, and mappings")
    args = parser.parse_args()
    if (args.require_sensors or args.require_services) and args.target != "darwin":
        parser.error("--require-sensors and --require-services require --target darwin")
    host = os.uname().machine
    probe, hub = [(args.directory / name).resolve(strict=True) for name in ("quectop", "quectop-hub")]
    if args.target == "darwin":
        if os.uname().sysname != "Darwin" or args.page_size:
            parser.error("--target darwin requires macOS and no --page-size")
        for binary in (probe, hub):
            magic, cpu = struct.unpack_from("<II", binary.read_bytes())
            assert magic == 0xfeedfacf and cpu == {"arm64": 0x100000c, "x86_64": 0x1000007}[host]
            for flag in ("--help", "--version"):
                result = subprocess.run([binary, flag], check=True, timeout=10, capture_output=True)
                assert result.stdout.startswith(binary.name.encode() + b" ") and not result.stderr
        check_darwin_interfaces(probe)
        check_replication(probe, hub, require_sensors=args.require_sensors,
                          require_services=args.require_services)
        print(f"macOS {host} startup, CPU, RAM, network, disk and replication passed")
        return
    native = (host == "x86_64" and args.target == "amd64" or
              host == "aarch64" and args.target == "arm64" or
              host.startswith(("armv6", "armv7", "armv8l")) and args.target == "armv6")
    if args.page_size is not None and (not native or os.sysconf("SC_PAGE_SIZE") != args.page_size):
        parser.error("--page-size requires a native kernel with the requested page size")
    if native:
        runner = []
    elif args.target == "arm64":
        runner = ["qemu-aarch64"]
    elif args.target == "armv6":
        runner = ["qemu-arm", "-cpu", "arm1176"]
    else:
        parser.error("AMD64 startup requires an AMD64 host")
    layouts = {}
    for binary in (probe, hub):
        layouts[binary] = inspect_elf(binary, args.target)
        for flag in ("--help", "--version"):
            result = subprocess.run([*runner, binary, flag], check=True, timeout=10, capture_output=True)
            assert result.stdout.startswith(binary.name.encode() + b" ") and not result.stderr, binary
        print(f"{args.target} {binary.name} static PIE layout and startup passed")
    if args.page_size is not None:
        check_replication(probe, hub, layouts, args.page_size)
        print(f"{args.target} {args.page_size}-byte pages, replication and RELRO mappings passed")


if __name__ == "__main__":
    main()
