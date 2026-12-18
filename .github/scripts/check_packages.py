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
