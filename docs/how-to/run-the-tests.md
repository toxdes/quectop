# Run the tests

Run the tests from the root of the repository. They don't touch an installed quectop, except where this page says so.

## On this machine

You need Python 3, [uv](https://docs.astral.sh/uv/), [Bun](https://bun.sh), a C compiler, Clang, and LLD.

```sh
make
python3 test/abi.py --target native
python3 test/verify.py
python3 test/cli.py --sanitize
python3 test/services.py
uv run test/crypto.py
uv run test/hub.py
uv run test/resolve.py
python3 test/convert.py
```

| Script | What it tests |
| --- | --- |
| `test/abi.py` | System calls, file structures, clocks, and polling. If LLD is not on your `PATH`, pass it with `--linker`. |
| `test/verify.py` | Data formats, CPU layouts, dashboard decoding, and the probe's behavior. |
| `test/cli.py` | The commands, with a stand-in for the service manager. Run it as a normal user. |
| `test/services.py` | Service discovery and memory figures. |
| `test/crypto.py` | The cryptography, against [published test vectors](../reference/protocol.md#conformance). It downloads them the first time. |
| `test/hub.py` | A real probe with a real hub, plus wrong keys and damaged messages. |
| `test/resolve.py` | Name lookup through `/etc/hosts` and DNS. It needs unprivileged user namespaces. |
| `test/convert.py` | Conversion of old history, and of history after a hardware change. |

## ARM builds

1. [Build both ARM versions](build-from-source.md#cross-compile-for-arm).
2. Install `qemu-aarch64` and `qemu-arm`, then run:

	```sh
	LLD=/path/to/ld.lld
	python3 test/abi.py --target arm64 --linker $LLD
	python3 test/abi.py --target armv6 --linker $LLD
	python3 test/verify.py --arm-binary dist/quectop-linux-arm64/quectop --arm32-binary dist/quectop-linux-armv6/quectop
	python3 test/verify.py --fixture-target arm64 --fixtures-only --linker $LLD
	python3 test/verify.py --fixture-target armv6 --fixtures-only --linker $LLD
	uv run test/crypto.py --target amd64 --target arm64 --target armv6 --linker $LLD
	uv run test/hub.py --probe 'qemu-aarch64 dist/quectop-linux-arm64/quectop' --hub 'qemu-aarch64 dist/quectop-linux-arm64/quectop-hub'
	```

## Release builds

`test/startup.py` starts the programs that `make release` creates and checks that they work together. Run the AMD64 check on an AMD64 machine. The ARM checks use QEMU when needed.

```sh
python3 test/startup.py --target amd64 dist/quectop-linux-amd64
python3 test/startup.py --target arm64 dist/quectop-linux-arm64
python3 test/startup.py --target armv6 dist/quectop-linux-armv6
```

ARM64 kernels can use 4, 16, or 64 KiB memory pages. To test each size, start a virtual machine with such a kernel, for example with `qemu-system-aarch64`. The virtual machine needs Python 3 and `readelf`. Inside it, pass the page size in bytes:

```sh
python3 test/startup.py --target arm64 --page-size 16384 /path/to/quectop-linux-arm64
```

## macOS

After `make`, run these on the Mac:

```sh
python3 test/startup.py --target darwin .
python3 test/cli.py
uv run test/hub.py
```

On Apple Silicon, add `--require-sensors` to the first command to check temperature and frequency too. If you are signed in to the desktop, add `--require-services` to check launchd jobs.

> **Warning:** `test/macos.py` installs and removes the real services with `sudo`. Run it only on a Mac that you can erase.

## Windows

Copy the repository and the programs to the Windows machine, install Python 3, and run:

```powershell
python test\windows.py C:\path\to\programs --services EventLog,Spooler
```

Add `--managed` to test the service commands.

> **Warning:** In an administrator window, `--managed` installs and removes the real services. Don't use it on a machine that runs quectop.

## Package upgrades

`test/upgrade.py` installs the published packages in a Debian or Alpine virtual machine, upgrades them to your packages, and restarts the machine. It checks that settings, sign-ins, and history are kept, and that quectop comes back.

You need an AMD64 machine with QEMU, KVM, and `ssh`. Your packages must have a higher version than the published ones.

```sh
python3 test/upgrade.py debian PACKAGES_DIR
python3 test/upgrade.py alpine PACKAGES_DIR
```

## On GitHub

When a pull request changes code, tests, or packaging, [`platforms.yml`](../../.github/workflows/platforms.yml) runs the macOS, Windows, and upgrade tests on GitHub's machines. The macOS and Windows tests there install the real services, but don't restart the machine.
