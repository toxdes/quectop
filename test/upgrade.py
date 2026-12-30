#!/usr/bin/env python3
"""Upgrade the published packages to newer ones in a virtual machine, then reboot it.

Boots a cloud image with QEMU and KVM and discards every change to it. Needs qemu-system-x86_64,
ssh and network access."""

import argparse
from contextlib import contextmanager
from functools import partial
import hashlib
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import pwd
import shutil
import subprocess
import sys
import tempfile
from threading import Thread
import time
import urllib.request

import managed
from verify import FILES
from windows import METRICS, snapshot, wait

IMAGES = {  # URL and SHA-512
    "debian": ("https://cloud.debian.org/images/cloud/trixie/20261217-2695/debian-13-genericcloud-amd64-20261217-2695.qcow2",
               "95353a3ba8480eb3560ccbb6cff82738d9d0fb066cc30fff9ce8d6978468f8cb82d5b935b8f150d3f481f33dba62be6b2236e7a79111e33569762269867a2e42"),
    "alpine": ("https://dl-cdn.alpinelinux.org/alpine/v3.23/releases/cloud/nocloud_alpine-3.23.4-x86_64-bios-cloudinit-r0.qcow2",
               "05bd2071f54cb47307fd1f9ff99333b3426dafa7fea95253b1100119b4da537e5f415c369a7c74b8c4d11cc22db178e26f39ecb27b7757edbe25d19a9944f061"),
}
PROGRAMS = ("quectop", "quectop-hub")
SETTINGS = Path("/etc/quectop-managed")
REGISTRY = Path("/etc/quectop-hub-managed")
DATA = Path("/var/lib/quectop-managed")
SITE = Path("/var/lib/quectop-hub-managed/site")
STATE = Path("/root/upgrade.json")
KEPT = [SETTINGS / "options", SETTINGS / ".keys", REGISTRY / "options", REGISTRY / ".admin",
        REGISTRY / ".devices/.keys", REGISTRY / ".devices/.viewer", REGISTRY / ".devices/boards.v1.bin"]
SAME_ORIGIN = {"X-Quectop": "1", "Sec-Fetch-Site": "same-origin"}
VIEWER = "a long viewer password"


# These run in the guest, as root.

def run(*command, ok: bool = True, **options) -> str:
    result = subprocess.run([*map(str, command)], capture_output=True, text=True, timeout=300, **options)
    assert not ok or not result.returncode, (command, result)
    return result.stdout


def shell(script: str) -> None:
    retry = 'retry() { for _ in 1 2 3 4 5; do "$@" && return; sleep 3; done; return 1; }\n'
    run("sh", "-euc", retry + script)


def runtime_folder() -> Path:
    return Path(f"/run/user/{pwd.getpwnam('tester').pw_uid}")


def as_user(*command, **options) -> str:
    return run("runuser", "-u", "tester", "--", "env", f"XDG_RUNTIME_DIR={runtime_folder()}", *command,
               cwd="/", **options)


def request(path: str, method: str = "GET", body: bytes | None = None, **headers):
    connection = managed.connect(7080, 5)
    connection.request(method, path, body, headers)
    response = connection.getresponse()
    response.body = response.read()
    connection.close()
    return response


def sign_in(secret: str) -> str:
    response = request("/login", "POST", **SAME_ORIGIN, **{"X-Quectop-Key": secret})
    assert response.status == 200, response.status
    return response.getheader("Set-Cookie").split(";")[0]


def process(program: str, user: str) -> int:
    uid = pwd.getpwnam(user).pw_uid
    for folder in Path("/proc").glob("[0-9]*"):
        try:
            path = os.readlink(folder / "exe").removesuffix(" (deleted)")
            if path == f"/usr/bin/{program}" and f"\nUid:\t{uid}\t" in (folder / "status").read_text():
                return int(folder.name)
        except OSError:  # A kernel thread, or it ended.
            pass
    raise AssertionError(f"{program} does not run as {user}")


def replaced(pid: int) -> bool:
    """Whether the package manager replaced the program this process still runs."""
    return os.readlink(f"/proc/{pid}/exe").endswith(" (deleted)")


def services() -> dict[str, int]:
    return {"quectop": process("quectop", "quectop-probe"), "quectop-hub": process("quectop-hub", "quectop-hub")}


def connected(devices: list[str]) -> None:
    def ready() -> bool:
        status = run("quectop-hub", "status")
        return all(f"{name}  connected" in status for name in devices)
    wait(ready, "devices connected", 60)


def metrics() -> list[str]:
    """The metrics the probe reports, once it has rates."""
    live = DATA / "live.v2.bin"
    first = snapshot(live)["generated"]
    wait(lambda: snapshot(live)["generated"] > first + 1, "two new snapshots", 30)
    values = snapshot(live)
    names = [name for name in METRICS if values[name] is not None]
    return names + [name for name in ("disks busy", "disk rates", "network", "services") if values[name]]


def install_published(system: str) -> None:
    """The commands in docs/how-to/install.md."""
    if system == "debian":
        shell("""
            install -d -m 0755 /etc/apt/keyrings
            retry curl --proto '=https' -fsSL https://packages.toxdes.com/apt/pubkey.asc \
                -o /etc/apt/keyrings/toxdes-archive-keyring.asc
            printf '%s\\n' 'Types: deb' 'URIs: https://packages.toxdes.com/apt' 'Suites: stable' \
                'Components: main' 'Signed-By: /etc/apt/keyrings/toxdes-archive-keyring.asc' \
                > /etc/apt/sources.list.d/toxdes.sources
            export DEBIAN_FRONTEND=noninteractive
            retry apt-get update
            retry apt-get install -y quectop-hub""")
    else:
        shell("""
            retry wget -qO /etc/apk/keys/toxdes.rsa.pub https://packages.toxdes.com/alpine/toxdes.rsa.pub
            echo https://packages.toxdes.com/alpine >> /etc/apk/repositories
            retry apk update
            retry apk add quectop-hub""")


def before(system: str) -> None:
    install_published(system)
    version = run("quectop", "--version")
    run("quectop-hub", "up", "--advertise", "127.0.0.1")
    printed = run("quectop-hub", "admin", "enable")  # OpenRC adds its own lines.
    admin = next(line for line in printed.splitlines() if line.startswith("qtadmin_"))
    cookie = sign_in(admin)
    board = b'\0\0\0\0{"boards":[]}'
    headers = {**SAME_ORIGIN, "Cookie": cookie}
    assert request("/boards.bin", "POST", board, **headers).status == 200
    assert request("/admin/viewer", "POST", **headers, **{"X-Quectop-Key": VIEWER}).status == 200
    token = run("quectop-hub", "add", "fixture", "--quiet")
    run("quectop", "up", "--stdin", "--services", "ssh" if system == "debian" else "sshd",
        "--interval-ms", "1000", "--publish-ms", "1000", input=token)
    devices = ["fixture"]
    if system == "debian":
        run("loginctl", "enable-linger", "tester")
        token = run("quectop-hub", "add", "personal", "--quiet")
        wait((runtime_folder() / "systemd/private").exists, "user manager")
        as_user("quectop", "up", "--user", "--stdin", input=token)
        devices.append("personal")
    connected(devices)
    empty = (DATA / FILES[0]).read_bytes()
    reported = metrics()
    assert {"overall", "memory", "disk rates", "network", "services"} <= set(reported), reported
    time.sleep(15)  # Long enough to complete several of the shortest windows.
    run("quectop", "down")
    history = (DATA / FILES[0]).read_bytes()
    assert sum(map(bool, history)) > sum(map(bool, empty)), "no history to keep"
    run("quectop", "up")
    connected(devices)
    (STATE.parent / "history").write_bytes(history)
    STATE.write_text(json.dumps({
        "version": version, "admin": admin, "cookie": cookie, "devices": devices, "metrics": reported,
        "kept": {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in KEPT}}))
    print("published", version.strip(), "reports", *reported, sep=", ")


def upgrade(system: str) -> None:
    old = services()
    packages = sorted(Path("/root/packages").iterdir())
    if system == "debian":
        personal = process("quectop", "tester")
        run("apt-get", "install", "-y", *packages, env={**os.environ, "DEBIAN_FRONTEND": "noninteractive"})
        new = services()
        assert all(new[name] != old[name] for name in PROGRAMS), "the packages did not restart the services"
        assert replaced(personal), "user services restart by hand"
        as_user("systemctl", "--user", "daemon-reload")
        as_user("systemctl", "--user", "restart", "quectop")
    else:
        run("apk", "add", "--allow-untrusted", *packages)
        assert services() == old and all(map(replaced, old.values())), "OpenRC services restart by hand"
        for program in PROGRAMS:
            run("rc-service", program, "restart")
    check(system)


def check(system: str) -> None:
    state = json.loads(STATE.read_text())
    assert run("quectop", "--version") != state["version"]
    connected(state["devices"])
    for program, pid in services().items():
        assert not replaced(pid), f"{program} still runs the old version"
        status = run(program, "status")
        assert "running" in status and "enabled" in status, status
        limits = Path(f"/proc/{pid}/status").read_text()
        assert "NoNewPrivs:\t1" in limits, limits
        if system == "debian":
            assert "Seccomp:\t2" in limits, limits
            unit = run("systemctl", "show", program, "-p", "NRestarts", "-p", "RestrictNamespaces")
            assert "NRestarts=0" in unit and "RestrictNamespaces=yes" in unit, unit

    for path, digest in state["kept"].items():
        assert hashlib.sha256(Path(path).read_bytes()).hexdigest() == digest, f"{path} changed"
    assert request("/hosts.txt").status == 401
    for cookie, role in ((state["cookie"], "admin"), (sign_in(state["admin"]), "admin"),
                         (sign_in(VIEWER), "viewer")):
        assert request("/hosts.txt", Cookie=cookie).getheader("X-Quectop-Role") == role
    assert b'{"boards":[]}' in request("/boards.bin", Cookie=state["cookie"]).body

    assert set(state["metrics"]) <= set(metrics()), "a metric disappeared"
    history = (STATE.parent / "history").read_bytes()
    replica = SITE / "h/fixture" / FILES[0]

    def grown() -> bool:
        return all(sum(map(bool, path.read_bytes())) > sum(map(bool, history))
                   for path in (DATA / FILES[0], replica))
    wait(grown, "new history", 60)
    for path in (DATA / FILES[0], replica):
        assert all(old in (0, new) for old, new in zip(history, path.read_bytes())), f"{path} lost history"
    print(run("quectop", "--version").strip(), "kept settings, sign-ins, metrics and history")


# These run on the host.

def fetch(system: str, folder: Path) -> Path:
    url, digest = IMAGES[system]
    image = folder / url.rsplit("/", 1)[1]
    if not image.exists():
        partial_image = image.with_suffix(".part")
        with urllib.request.urlopen(url, timeout=60) as source, partial_image.open("wb") as out:
            shutil.copyfileobj(source, out, 1 << 20)
        partial_image.rename(image)
    with image.open("rb") as file:
        assert hashlib.file_digest(file, "sha512").hexdigest() == digest, f"{image} is damaged"
    return image


@contextmanager
def machine(image: Path, folder: Path):
    """Boots the image and yields a function that runs a command in it as root."""
    subprocess.run(["ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-C", "", "-f", folder / "id"], check=True)
    key = (folder / "id.pub").read_text().strip()
    seed = folder / "seed"
    seed.mkdir()
    (seed / "meta-data").write_text("instance-id: quectop\nlocal-hostname: quectop\n")
    (seed / "vendor-data").write_text("")
    (seed / "user-data").write_text(f"""#cloud-config
disable_root: false
users:
  - name: root
    ssh_authorized_keys: ["{key}"]
  - name: tester
runcmd:
  - sed -i "s/^root:!/root:*/" /etc/shadow  # Alpine's SSH server refuses locked accounts.
""")

    class Quiet(SimpleHTTPRequestHandler):
        def log_message(self, *_) -> None:
            pass

    server = ThreadingHTTPServer(("127.0.0.1", 0), partial(Quiet, directory=str(seed)))
    Thread(target=server.serve_forever, daemon=True).start()
    port, _ = managed.free_ports()
    console = folder / "console"
    guest = subprocess.Popen([
        "qemu-system-x86_64", "-enable-kvm", "-cpu", "host", "-smp", "2", "-m", "1024", "-display", "none",
        "-serial", f"file:{console}", "-snapshot", "-drive", f"file={image},if=virtio,format=qcow2",
        "-nic", f"user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:{port}-:22",
        "-smbios", f"type=1,serial=ds=nocloud;s=http://10.0.2.2:{server.server_port}/"])
    ssh = ["ssh", "-F", "none", "-i", folder / "id", "-p", str(port), "-o", "BatchMode=yes",
           "-o", "ConnectTimeout=5", "-o", "StrictHostKeyChecking=no", "-o", "LogLevel=ERROR",
           "-o", f"UserKnownHostsFile={folder / 'hosts'}", "root@127.0.0.1"]

    def guest_run(command: str, **options) -> subprocess.CompletedProcess:
        assert guest.poll() is None, "the machine stopped"
        return subprocess.run([*ssh, command], timeout=600, **options)

    try:
        yield guest_run
    except BaseException:
        print(console.read_text(errors="replace")[-6000:])
        raise
    finally:
        guest.kill()
        guest.wait()
        server.shutdown()


def booted(guest_run, previous: str = "") -> str:
    def boot() -> str:
        found = guest_run("cat /proc/sys/kernel/random/boot_id", capture_output=True, text=True)
        if not found.returncode and found.stdout != previous:
            return found.stdout
        time.sleep(3)  # SSH servers block clients that fail too often.
        return ""
    return wait(boot, "the machine to start", 180)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("system", choices=IMAGES)
    parser.add_argument("packages", type=Path, help="yesb's output directory")
    parser.add_argument("--images", type=Path, default=Path(tempfile.gettempdir()), help="where to keep the image")
    args = parser.parse_args()
    pattern = "*_amd64.deb" if args.system == "debian" else "*.x86_64.apk"
    packages = sorted(args.packages.glob(pattern))
    assert len(packages) == 2, f"need the probe and hub packages: {packages}"
    args.images.mkdir(parents=True, exist_ok=True)
    image = fetch(args.system, args.images)
    logs = ("journalctl -b --no-pager -u quectop -u quectop-hub; systemctl --failed --no-pager"
            if args.system == "debian" else "grep quectop /var/log/messages; rc-status") + "; dmesg | tail -20"

    with tempfile.TemporaryDirectory(prefix="quectop-upgrade-") as folder:
        with machine(image, Path(folder)) as guest_run:
            boot = booted(guest_run)
            guest_run("cloud-init status --wait >/dev/null; mkdir -p test packages", check=False)
            for target, files in (("test", Path(__file__).parent.glob("*.py")), ("packages", packages)):
                bundle = subprocess.run(["tar", "c", *(f"--directory={p.resolve().parent}" if i == 0 else p.name
                                         for p in files for i in range(2))], capture_output=True, check=True)
                guest_run(f"tar x -C {target}", input=bundle.stdout, check=True)

            def phase(name: str) -> None:
                if guest_run(f"PYTHONUNBUFFERED=1 python3 test/upgrade.py --guest {name} {args.system}").returncode:
                    guest_run(logs)
                    raise SystemExit(f"{args.system}: {name} failed")
            phase("before")
            phase("upgrade")
            guest_run("reboot")
            booted(guest_run, boot)
            phase("check")  # Nothing started the services by hand.
    print(f"{args.system}: upgrade and reboot passed")


if __name__ == "__main__":
    if sys.argv[1:2] == ["--guest"]:
        {"before": before, "upgrade": upgrade, "check": check}[sys.argv[2]](sys.argv[3])
    else:
        main()
