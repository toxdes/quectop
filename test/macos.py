#!/usr/bin/env python3
"""Install the real launchd services on a disposable Mac, check them and remove them.

Needs sudo without a password and a desktop session, such as a GitHub-hosted runner."""

import argparse
import os
from pathlib import Path
import plistlib
import pwd
import re
import subprocess
import time

import managed
from startup import first_port
from verify import FILES

ROOT = Path(__file__).resolve().parents[1]
FOLDER = Path("/usr/local/quectop-test")
SUPPORT = Path("/Library/Application Support")
ACCOUNTS = {"quectop": "_quectop", "quectop-hub": "_quectophub"}
SUDO = ["sudo", "-n"]


def run(*command, **options) -> subprocess.CompletedProcess:
    return subprocess.run([*map(str, command)], capture_output=True, timeout=60, **options)


def as_root(*command) -> bytes:
    result = run(*SUDO, *command)
    assert not result.returncode, result
    return result.stdout


def job(domain: str, program: str) -> str | None:
    result = run("launchctl", "print", f"{domain}/com.toxdes.{program}")
    return result.stdout.decode() if not result.returncode else None


def process(domain: str, program: str) -> int | None:
    found = re.search(r"^\s*pid = (\d+)", job(domain, program) or "", re.M)
    return int(found[1]) if found else None


def check_restart(domain: str) -> None:
    for program in ACCOUNTS:
        old = process(domain, program)
        assert old, job(domain, program)
        as_root("kill", "-9", old)
        for _ in range(300):
            if process(domain, program) not in (None, old):
                break
            time.sleep(.1)
        else:
            raise AssertionError(f"{program} did not restart: {job(domain, program)}")


def check_accounts() -> dict[str, int]:
    found = {}
    for program, name in ACCOUNTS.items():
        account = pwd.getpwnam(name)
        # Apple adds accounts from 300 up, and Nix uses 351 to 382.
        assert 382 < account.pw_uid < 400 and 382 < account.pw_gid < 400, account
        assert account.pw_shell == "/usr/bin/false" and account.pw_dir == "/var/empty", account
        assert b"IsHidden: 1" in run("dscl", ".", "-read", f"/Users/{name}", "IsHidden").stdout
        found[program] = account.pw_uid
    assert len(set(found.values())) == 2, found
    return found


def exercise(system: bool) -> None:
    home = Path("/") if system else Path.home()
    domain = "system" if system else f"gui/{os.getuid()}"
    jobs = home / "Library" / ("LaunchDaemons" if system else "LaunchAgents")
    if system:
        settings = {name: SUPPORT / f"{name}-managed" for name in ACCOUNTS}
        state = {"quectop": settings["quectop"] / "data"}
    else:
        settings = {name: home / ".config" / f"{name}-managed" for name in ACCOUNTS}
        state = {name: home / ".local/state" / f"{name}-managed" for name in ACCOUNTS}
    plists = [jobs / f"com.toxdes.{name}.plist" for name in ACCOUNTS]
    logs = [home / "Library/Logs" / f"{name}.log" for name in ACCOUNTS]
    created = [*settings.values(), *state.values(), *plists, *logs]
    present = [str(path) for path in created if os.path.lexists(path)]
    present += [name for name in ACCOUNTS if job(domain, name)]
    if system:
        present += [name for name in ACCOUNTS.values()
                    if not run("dscl", ".", "-read", f"/Users/{name}").returncode
                    or not run("dscl", ".", "-read", f"/Groups/{name}").returncode]
    assert not present, f"quectop is already set up here: {present}"

    def command(program: str, *args) -> list:
        return [*(SUDO if system else []), FOLDER / program, *args, *([] if system else ["--user"])]

    def admin(program: str, *args, ok: bool = True, data: bytes = b"") -> bytes:
        result = run(*command(program, *args), input=data)
        assert (result.returncode == 0) == ok, (args, result)
        return result.stdout

    def read(path: Path) -> bytes:
        return as_root("cat", path) if system else path.read_bytes()

    def connected() -> None:
        for program, plist, log in zip(ACCOUNTS, plists, logs):
            assert plistlib.loads(plist.read_bytes())["RunAtLoad"]
            assert plist.stat().st_uid == (0 if system else os.getuid())
            assert log.stat().st_mode & 0o777 == 0o600
            owner = int(run("ps", "-o", "uid=", "-p", process(domain, program)).stdout)
            assert owner == log.stat().st_uid == (accounts[program] if system else os.getuid())
        if system:
            for path in (settings["quectop"] / ".keys", state["quectop"] / FILES[0],
                         settings["quectop-hub"] / ".devices/.keys"):
                refused = run("cat", path)
                assert refused.returncode and b"Permission denied" in refused.stderr, refused
        check_restart(domain)
        for _ in range(300):
            if b"  connected" in admin("quectop", "status"):
                return
            time.sleep(.1)
        raise AssertionError("no connection after a restart")

    try:
        accounts = {}
        if system:
            # The first up creates the account, even when enrollment then fails.
            admin("quectop", "up", "--stdin", ok=False)
            admin("quectop-hub", "up", "--probes", "invalid", ok=False)
            accounts = check_accounts()
        managed.exercise(admin, first_port(), state["quectop"] / FILES[0],
                         settings["quectop"] / ".keys", read, connected)
        assert not any(map(os.path.lexists, plists)) and not any(job(domain, n) for n in ACCOUNTS)
        admin("quectop-hub", "up")  # Reuses the saved settings and the account.
        assert b"running" in admin("quectop-hub", "status")
        assert not system or check_accounts() == accounts
        admin("quectop-hub", "down")
    except BaseException:
        for name, log in zip(ACCOUNTS, logs):
            print(name, job(domain, name), run(*SUDO, "cat", log).stdout.decode(), sep="\n")
        raise
    finally:  # Everything here was absent before.
        for program in ACCOUNTS:
            run(*command(program, "down"))
        as_root("rm", "-rf", *created)
        if system:
            for name in ACCOUNTS.values():
                run(*SUDO, "dscl", ".", "-delete", f"/Users/{name}")
                run(*SUDO, "dscl", ".", "-delete", f"/Groups/{name}")
    print("system services" if system else "sign-in services", "passed")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--disposable", action="store_true", required=True,
                        help="confirm that this Mac can be thrown away")
    parser.parse_args()
    assert os.getuid(), "run as the signed-in user, without sudo"
    programs = [ROOT / name for name in ACCOUNTS]
    if ROOT.is_relative_to("/Users"):
        refused = run(*SUDO, programs[0], "up", "--stdin", input=b"")
        assert refused.returncode and b"/usr/local/bin" in refused.stderr, refused
    assert not FOLDER.exists(), f"{FOLDER} exists"
    as_root("mkdir", "-p", FOLDER)
    try:
        as_root("install", "-m", "0755", *programs, FOLDER)
        for system in (False, True):
            exercise(system)
    finally:
        as_root("rm", "-rf", FOLDER)


if __name__ == "__main__":
    main()
