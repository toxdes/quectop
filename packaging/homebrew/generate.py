#!/usr/bin/env python3
"""Generate tap formulae from the two local macOS release archives."""

import argparse
import hashlib
import re
import struct
import tarfile
from pathlib import Path

VERSION = (Path(__file__).resolve().parents[2] / "VERSION").read_text().strip()
BINARIES = ("quectop", "quectop-hub")


def archive(dist, arch, cpu):
    path = dist / f"quectop_{VERSION}_darwin-{arch}.tar.gz"
    with tarfile.open(path, "r:gz") as bundle:
        for name in BINARIES:
            member = bundle.getmember(f"quectop-darwin-{arch}/{name}")
            if not member.isfile() or not member.mode & 0o100:
                raise ValueError(f"{name} is not executable in {path}")
            data = bundle.extractfile(member).read()
            if data[:8] != struct.pack("<II", 0xfeedfacf, cpu):
                raise ValueError(f"expected a thin {arch} Mach-O for {name} in {path}")
            if f"{name} {VERSION}\n".encode() not in data:
                raise ValueError(f"expected {name} {VERSION} in {path}")
    return path.name, hashlib.sha256(path.read_bytes()).hexdigest()


def formula(name, archives, base_url):
    hub = name == "quectop-hub"
    description = "Dashboard hub for quectop probes" if hub else "Lightweight resource monitor probe"
    args = '"--probes", "127.0.0.1:7070", "--http", "127.0.0.1:7080"' if hub else '"--hub", "127.0.0.1:7070"'
    lines = [
        f'class {"QuectopHub" if hub else "Quectop"} < Formula',
        f'  desc "{description}"',
        '  homepage "https://github.com/toxdes/quectop"',
        f'  version "{VERSION}"',
        '  license "MIT"',
    ]
    for method, (filename, digest) in archives.items():
        lines += ["", f"  {method} do", f'    url "{base_url}/{filename}"',
                  f'    sha256 "{digest}"', "  end"]
    lines += ["", "  depends_on macos: :big_sur"]
    if hub:
        lines.append('  depends_on "toxdes/tap/quectop"')
    lines += [
        "", "  def install",
        f'    bin.install "{name}"',
        "  end", "", "  service do",
        f'    run [opt_bin/"{name}", "--data-dir", var/"lib/{name}", {args}]',
        "    keep_alive true",
        f'    log_path var/"log/{name}.log"',
        f'    error_log_path var/"log/{name}.log"',
        "  end", "", "  test do",
        f'    assert_equal "{name} #{{version}}", shell_output("#{{bin}}/{name} --version").strip',
        "  end", "end", "",
    ]
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dist", type=Path, default=Path("dist"))
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--base-url", default="https://packages.toxdes.com/releases")
    args = parser.parse_args()
    if not re.fullmatch(r"https://[a-zA-Z0-9._:/~-]+", args.base_url):
        parser.error("expected an HTTPS archive directory")
    try:
        archives = {"on_arm": archive(args.dist, "arm64", 0x100000c),
                    "on_intel": archive(args.dist, "amd64", 0x1000007)}
    except (OSError, tarfile.TarError, KeyError, ValueError) as error:
        parser.error(str(error))
    args.output.mkdir(parents=True, exist_ok=True)
    for name in BINARIES:
        path = args.output / f"{name}.rb"
        path.write_text(formula(name, archives, args.base_url.rstrip("/")))
        print(f"Wrote {path}")


if __name__ == "__main__":
    main()
