"""Check the probe and hub payloads produced by yesb."""

import subprocess
import tarfile
from io import BytesIO
from pathlib import Path

VERSION = Path("VERSION").read_text().strip()


def check(tree, binary, name):
    executable = tree.getmember(f"./usr/bin/{name}")
    if executable.mode & 0o777 != 0o755 or tree.extractfile(executable).read() != binary:
        raise ValueError(f"wrong mode or contents for {name}")
    for directory, source, suffix in [
        ("systemd/system", "system", "service"),
        ("systemd/user", "user", "service"),
        ("sysusers.d", "sysusers.d", "conf"),
        ("tmpfiles.d", "tmpfiles.d", "conf"),
    ]:
        filename = f"{name}.{suffix}"
        member = tree.getmember(f"./usr/lib/{directory}/{filename}")
        expected = Path("packaging", source, filename).read_bytes()
        if member.mode & 0o777 != 0o644 or tree.extractfile(member).read() != expected:
            raise ValueError(f"wrong mode or contents for {member.name}")
    if name == "quectop-hub":
        notice = tree.extractfile("./usr/share/doc/quectop-hub/tabler-icons.LICENSE")
        if notice.read() != Path("web/icons/LICENSE").read_bytes():
            raise ValueError("incorrect Tabler license")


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
                for path, expected in [(f"usr/bin/{name}", binary), (f"etc/init.d/{name}", init)]:
                    member = archive.getmember(path)
                    if not member.isfile() or member.mode != 0o755 or archive.extractfile(member).read() != expected:
                        raise ValueError(f"wrong mode or contents for {path} in {apk}")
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
