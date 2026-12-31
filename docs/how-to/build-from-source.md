# Build from source

To build quectop, you need:

- GCC or Clang
- GNU Make
- Python 3
- [Bun](https://bun.sh), which bundles the dashboard

To build on or for another system, see [macOS](#macos) and [Windows](#windows).

## Build for this machine

In the repository, run:

```sh
make
```

This creates `quectop` and `quectop-hub`. Both are single files that you can copy to another machine with the same architecture.

To try them, run `./quectop-hub run --http 127.0.0.1:7080` in one terminal and `./quectop run --hub 127.0.0.1:7070` in another, then open <http://127.0.0.1:7080/>.

## Cross-compile for ARM

To build for another architecture, use Clang and LLD.

For 64-bit ARM:

```sh
make -B CC='clang --target=aarch64-linux-gnu --ld-path=/path/to/ld.lld' release TARGET=linux-arm64
```

For 32-bit ARM:

```sh
make -B CC='clang --target=arm-linux-gnueabi --ld-path=/path/to/ld.lld' release TARGET=linux-armv6
```

The 32-bit build runs on ARMv6, ARMv7 and ARMv8 devices, such as older Raspberry Pi models. It does not run on ARMv5.

The programs are in `dist/quectop-linux-arm64` or `dist/quectop-linux-armv6`. To copy the probe to a device, run:

```sh
scp dist/quectop-linux-arm64/quectop user@device.example.com:
```

Always use `-B` when you switch to another compiler or architecture, so that `make` rebuilds everything.

## macOS

Install the Xcode Command Line Tools, Bun and Python 3 on the Mac, then run this in the repository:

```sh
make
```

If you need only the probe, run `make quectop`, which doesn't need Bun or Python.

## Windows

You build the Windows programs on Linux. Install MinGW-w64 with GCC 13 or later, then run:

```sh
make -B CC=x86_64-w64-mingw32-gcc release
```

This creates `dist/quectop_VERSION_windows-amd64.zip`.

## Create an archive

To pack both programs into `dist/quectop-TARGET.tar.gz`, run:

```sh
make release
```

`TARGET` describes the system you built for, such as `linux-amd64`.

## Next steps

- Install the programs on [macOS](install.md#macos) or [Windows](install.md#windows)
- [Run the tests](run-the-tests.md)
- [Use your own service manager](run-at-boot.md#use-your-own-service-manager) to start quectop at boot
