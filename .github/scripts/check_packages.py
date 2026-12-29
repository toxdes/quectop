"""Check the probe and hub payloads produced by yesb."""

import subprocess
import tarfile
from io import BytesIO
from pathlib import Path

VERSION = Path("VERSION").read_text().strip()


def check_file(tree, path, expected, mode):
    member = tree.getmember(path)
    if not member.isfile() or (member.uid, member.gid, member.mode) != (0, 0, mode):
        raise ValueError(f"wrong type, ownership or mode for {path}")
    if tree.extractfile(member).read() != expected:
        raise ValueError(f"wrong contents for {path}")


def check(tree, binary, name):
    check_file(tree, f"./usr/bin/{name}", binary, 0o755)
    for directory, source, suffix in [
        ("systemd/system", "system", "service"),
        ("systemd/user", "user", "service"),
        ("sysusers.d", "sysusers.d", "conf"),
        ("tmpfiles.d", "tmpfiles.d", "conf"),
    ]:
        filename = f"{name}.{suffix}"
        expected = Path("packaging", source, filename).read_bytes()
        check_file(tree, f"./usr/lib/{directory}/{filename}", expected, 0o644)
    if name == "quectop-hub":
        check_file(tree, "./usr/share/doc/quectop-hub/tabler-icons.LICENSE",
                   Path("web/icons/LICENSE").read_bytes(), 0o644)


def main():
    for arch in ("amd64", "arm64"):
        for name in ("quectop", "quectop-hub"):
            binary = Path(f"artifacts/linux_{arch}/{name}").read_bytes()
            with tarfile.open(f"dist/{name}_{VERSION}_linux_{arch}.tar.gz") as archive:
                check(archive, binary, name)
            cpu = {"amd64": "x86_64", "arm64": "aarch64"}[arch]
            apk = f"dist/{name}-{VERSION}-r0.{cpu}.apk"
            with tarfile.open(apk, "r:gz", ignore_zeros=True) as archive:
                init = Path("packaging/openrc", name).read_bytes()
                check_file(archive, f"usr/bin/{name}", binary, 0o755)
                check_file(archive, f"etc/init.d/{name}", init, 0o755)
            deb = f"dist/{name}_{VERSION}_{arch}.deb"
            payload = subprocess.check_output(["dpkg-deb", "--fsys-tarfile", deb])
            with tarfile.open(fileobj=BytesIO(payload)) as archive:
                check(archive, binary, name)
            if name == "quectop-hub":
                deps = subprocess.check_output(["dpkg-deb", "-f", deb, "Depends"], text=True)
                if "quectop" not in deps.strip().split(", "):
                    raise ValueError("hub package must depend on quectop")


if __name__ == "__main__":
    main()
