"""Disposable KVM lab. Run from the checkout after make release-packages."""
import argparse
import hashlib
from pathlib import Path
import secrets
import shutil
import subprocess
import time
import uuid
from concurrent.futures import ThreadPoolExecutor
from xml.sax.saxutils import escape

CACHE = Path.home() / ".cache/quectop-lab"
LAB = CACHE / "machines"
FORWARD = ("-N", "-o", "ExitOnForwardFailure=yes", "-L", "127.0.0.1:3000:127.0.0.1:7080")
DIST = Path(__file__).resolve().parents[1] / "dist"
VERSION = (DIST.parent / "VERSION").read_text().strip()
NODES = {
    "hub": ("https://cloud.debian.org/images/cloud/bookworm/latest/debian-12-genericcloud-amd64.qcow2",
            "b2d62a18c4b9101f7c554b23488933d8bd7dffcfc5c0da3126b541601381bab4cd63fd12c75b25dd1cd3fbbcc43a98f796815daedd8f0e73c96e504c047292ab", 768),
    "web1": ("https://cloud-images.ubuntu.com/noble/current/noble-server-cloudimg-amd64.img",
             "8b30889c4dd7210ebb9a875fb57ea0a678064afcbeea2c73fc921352dacf8757", 768),
    "web2": ("https://download.fedoraproject.org/pub/fedora/linux/releases/44/Cloud/x86_64/images/Fedora-Cloud-Base-Generic-44-1.7.x86_64.qcow2",
             "28680fe5b371a5a82ebf43a31926e086a168e59949d03969c5093e7071f90b7f", 1024),
    "web3": ("https://dl-cdn.alpinelinux.org/alpine/v3.22/releases/cloud/nocloud_alpine-3.22.4-x86_64-bios-cloudinit-r0.qcow2",
             "d0ddf1faae4d44aee3ad6621f166bd414c2f99b6974fb455408612d59cbb31a5390ca259800ac0c6b60505493880ed6de8beb986f6d0883b26c8e84ce75a266c", 512),
}


def run(*args, **kw):
    return subprocess.run(args, check=True, **kw)


def virsh(*args, system=False):
    uri = "qemu:///system" if system else "qemu:///session"
    return run("virsh", *(["-r"] if system else []), "-c", uri, *args, capture_output=True, text=True).stdout.strip()


def create(node):
    url, digest, ram = NODES[node]
    base = CACHE / url.split("/")[-1]
    if not base.exists():
        part = base.with_suffix(".partial")
        run("curl", "-fsSL", "--retry", "3", "-o", part, url)
        part.rename(base)
    with base.open("rb") as stream:
        if hashlib.file_digest(stream, "sha512" if len(digest) == 128 else "sha256").hexdigest() != digest:
            raise ValueError(f"Check image digest and upstream version for {base}")
    folder = LAB / node
    name = "qt-" + node
    if not folder.exists():
        if name in virsh("list", "--all", "--name").splitlines():
            raise ValueError(f"{name} already exists")
        folder.mkdir()
        uid = str(uuid.uuid4())
        mac = "52:54:00:" + secrets.token_bytes(3).hex(":")
        (folder / "uuid").write_text(uid)
        (folder / "mac").write_text(mac)
        (folder / "meta-data").write_text(f"instance-id: {uid}\nlocal-hostname: {name}\n")
        key = (LAB / "id.pub").read_text().strip()
        (folder / "user-data").write_text(
            "#cloud-config\ndisable_root: false\nssh_pwauth: false\nusers:\n"
            f"  - name: root\n    ssh_authorized_keys:\n      - {key}\n")
        if node == "web3":
            with (folder / "user-data").open("a") as config:
                config.write("runcmd:\n  - sed -i 's/^root:[^:]*/root:*/' /etc/shadow\n"
                             "  - sed -i '1iPermitRootLogin prohibit-password' /etc/ssh/sshd_config\n"
                             "  - rc-service sshd restart\n")
        run("xorriso", "-as", "mkisofs", "-quiet", "-V", "cidata", "-o", "seed.iso",
            "user-data", "meta-data", cwd=folder)
        run("qemu-img", "create", "-f", "qcow2", "-F", "qcow2", "-b", base,
            folder / "disk", "12G")
        path = escape(str(folder))
        xml = f"""<domain type="kvm"><name>{name}</name><uuid>{uid}</uuid>
<memory unit="MiB">{ram}</memory><vcpu>1</vcpu><cpu mode="host-passthrough"/>
<os><type arch="x86_64" machine="pc">hvm</type></os><features><acpi/><apic/></features>
<devices><disk type="file"><driver name="qemu" type="qcow2"/>
<source file="{path}/disk"/><target dev="vda" bus="virtio"/></disk>
<disk type="file" device="cdrom"><driver name="qemu" type="raw"/>
<source file="{path}/seed.iso"/><target dev="hdc" bus="ide"/><readonly/></disk>
<interface type="bridge"><mac address="{mac}"/><source bridge="virbr0"/><model type="virtio"/></interface>
<serial type="file"><source path="{path}/console.log"/></serial>
<graphics type="vnc" autoport="yes" listen="127.0.0.1"/></devices></domain>"""
        (folder / "vm.xml").write_text(xml)
        virsh("define", folder / "vm.xml")
    uid = (folder / "uuid").read_text()
    if uid not in virsh("list", "--uuid").splitlines():
        virsh("start", uid)
    print(name, "running", flush=True)


def address(node):
    mac = (LAB / node / "mac").read_text()
    neighbors = run("ip", "-4", "neigh", "show", "dev", "virbr0", capture_output=True, text=True)
    for line in neighbors.stdout.splitlines():
        if mac in line.split():
            return line.split()[0]
    for line in virsh("net-dhcp-leases", "default", "--mac", mac, system=True).splitlines():
        if mac in line:
            return line.split("ipv4")[1].split("/")[0].strip()
    raise RuntimeError(f"{node} has no DHCP lease yet")


def ssh(node, *args, options=(), invoke=run, **kw):
    return invoke("ssh", "-F", "/dev/null", "-i", LAB / "id", "-o", "IdentitiesOnly=yes",
               "-o", "BatchMode=yes", "-o", "ConnectTimeout=5", "-o", "StrictHostKeyChecking=accept-new",
               "-o", f"UserKnownHostsFile={LAB}/known_hosts", "-o", f"HostKeyAlias=qt-{node}",
               *options, "root@" + address(node), *args, **kw)


def install(node):
    package = "quectop-hub" if node == "hub" else "quectop"
    suffix, command = {
        "web2": (f"-{VERSION}-1.x86_64.rpm", "rpm -Uvh --replacepkgs"),
        "web3": (f"-{VERSION}-r0.x86_64.apk", "apk add --allow-untrusted"),
    }.get(node, (f"_{VERSION}_amd64.deb", "dpkg -i"))
    path = DIST / (package + suffix)
    for _ in range(45):
        try:
            ssh(node, "true", stderr=subprocess.DEVNULL)
            break
        except (RuntimeError, subprocess.CalledProcessError):
            time.sleep(3)
    else:
        raise RuntimeError(f"SSH unavailable on {node}. See {LAB/node/'console.log'}")
    if node == "hub":
        with (DIST / ("quectop" + suffix)).open("rb") as stream:
            ssh(node, "set -e; dir=$(mktemp -d); cat > $dir/probe.deb; "
                "dpkg -i $dir/probe.deb; rm -r $dir", stdin=stream)
    with path.open("rb") as stream:
        ssh(node, f"set -e; cloud-init status --wait || test $? = 2; "
            f"dir=$(mktemp -d); cat > $dir/{path.name}; {command} $dir/{path.name}; "
            f"rm -r $dir; {package} --version", stdin=stream)


def destroy(node):
    folder = LAB / node
    if folder.exists():
        uid = str(uuid.UUID((folder / "uuid").read_text()))
        if uid in virsh("list", "--all", "--uuid").splitlines():
            if virsh("domname", uid) != "qt-" + node:
                raise RuntimeError("Domain identity changed")
            if uid in virsh("list", "--uuid").splitlines():
                virsh("destroy", uid)
            virsh("undefine", uid)
        shutil.rmtree(folder)


def smoke():
    """Exercise the dashboard API on a fresh lab. Leaves the last probe revoked."""
    import http.client
    import socket

    def remote(node, command, data=None):
        return ssh(node, command, input=data, stdout=subprocess.PIPE).stdout.strip()

    with socket.socket() as check:
        check.bind(("127.0.0.1", 3000))
    for node in NODES:
        binary = "quectop-hub" if node == "hub" else "quectop"
        if b"Not configured" not in remote(node, binary + " status"):
            raise RuntimeError(f"{node} is already configured")
    remote("hub", "quectop-hub up")
    key = remote("hub", "quectop-hub admin enable")
    endpoint = address("hub") + ":7070"
    headers = {"Sec-Fetch-Site": "same-origin", "X-Quectop": "1"}

    def request(path, extra=None, body=None):
        conn = http.client.HTTPConnection("127.0.0.1", 3000, timeout=5)
        conn.request("POST" if extra is not None else "GET", path, body, headers | (extra or {}))
        response = conn.getresponse()
        data = response.read()
        conn.close()
        if response.status != 200:
            raise RuntimeError(f"{path} returned {response.status}")
        if path == "/login":
            headers["Cookie"] = response.getheader("Set-Cookie").split(";")[0]
        return data

    with ssh("hub", options=FORWARD, invoke=lambda *args: subprocess.Popen(args)) as tunnel:
        try:
            for _ in range(50):
                if tunnel.poll() is not None:
                    raise RuntimeError("Tunnel failed")
                try:
                    with socket.create_connection(("127.0.0.1", 3000), timeout=1):
                        break
                except OSError:
                    time.sleep(.2)
            else:
                raise RuntimeError("Tunnel timed out")
            if tunnel.poll() is not None:
                raise RuntimeError("Tunnel failed")
            request("/login", {"X-Quectop-Key": key})
            for node in list(NODES)[1:]:
                credential = request("/admin/add", {"X-Device": node, "X-Endpoint": endpoint})
                remote(node, "quectop up --stdin", credential)
                print(node, "enrolled", flush=True)
            snapshot = bytes(4) + b'{"boards":[],"devices":[["web1","Lab"]]}'
            request("/boards.bin", {}, snapshot)
            if request("/boards.bin")[4:] != snapshot[4:]:
                raise RuntimeError("Board round trip failed")
            run("python3", __file__, "verify")
            request("/admin/revoke", {"X-Device": "web3"})
            time.sleep(2)
            for node in list(NODES)[1:]:
                state = b"disconnected" if node == "web3" else b"connected"
                if b"Connection  " + state not in remote(node, "quectop status").splitlines():
                    raise RuntimeError(f"Unexpected state on {node}")
            print("Enrollment, shared boards and revocation passed")
        finally:
            tunnel.terminate()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices="create install status verify smoke ssh tunnel reset destroy".split())
    parser.add_argument("node", nargs="?", choices=NODES)
    args = parser.parse_args()
    nodes = [args.node] if args.node else list(NODES)
    if args.action in ("destroy", "reset"):
        if args.node:
            parser.error("reset and destroy operate on the whole lab")
        for node in nodes:
            destroy(node)
        if LAB.exists():
            shutil.rmtree(LAB)
    if args.action in ("create", "reset"):
        LAB.mkdir(parents=True, exist_ok=True, mode=0o700)
        if not (LAB / "id").exists():
            run("ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", LAB / "id")
        with ThreadPoolExecutor(4) as pool:
            list(pool.map(create, nodes))
    elif args.action == "install":
        with ThreadPoolExecutor(4) as pool:
            list(pool.map(install, nodes))
    elif args.action == "smoke":
        smoke()
    elif args.action == "ssh":
        ssh(args.node or "hub", options=("-t",))
    elif args.action == "tunnel":
        ssh("hub", options=FORWARD)
    elif args.action in ("verify", "status"):
        for node in nodes:
            print(node, address(node), flush=True)
            binary = "quectop-hub" if node == "hub" else "quectop"
            result = ssh(node, f"{binary} status 2>&1 || true", capture_output=True, text=True)
            print(result.stdout)
            if args.action == "verify":
                if node == "hub":
                    if any(f"{name}  connected" not in result.stdout.splitlines() for name in list(NODES)[1:]):
                        raise RuntimeError("Expected web1, web2 and web3")
                elif "Connection  connected" not in result.stdout.splitlines():
                    raise RuntimeError(f"{node} disconnected")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.stderr or str(error))
