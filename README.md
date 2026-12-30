# quectop

quectop is a resource monitor for Linux. It records CPU, memory, temperature, network, disk, and service usage, and keeps up to 365 days of history. It is designed for machines with limited memory and storage, such as single-board computers.

## Features

- Each program is a single static binary. Sampling and replication need no libc, database or extra management daemon.
- Each device stores its own history. A hub collects copies of the history and serves the dashboard.
- Connections between devices and the hub are encrypted and authenticated with a per-device key.
- Supported systems: Linux 5.1 or later on x86-64, 64-bit ARM, and 32-bit ARM (ARMv6 or later).
- Experimental [macOS builds](docs/how-to/macos.md) support Apple Silicon and Intel, and [Windows builds](docs/how-to/windows.md) support x86-64. One hub can monitor probes from every platform.

## Overview

quectop consists of two programs:

| Program | Role |
| --- | --- |
| `quectop` (the probe) | Runs on each monitored machine. It samples the machine every 5 seconds and stores the history on that machine. |
| `quectop-hub` (the hub) | Runs on one machine. It receives data from all probes and provides the dashboard for a web browser. |

```text
quectop on machine A ─┐
quectop on machine B ─┼──▶ quectop-hub ──▶ dashboard in a web browser
quectop on machine C ─┘
```

## Installation

If you use quectop 0.1.0, follow the [upgrade guide](docs/how-to/upgrade.md) first.

Install the probe on each machine you want to monitor. The hub package also installs the probe on the dashboard host.

On a new machine, follow the link for your distribution before you run the install command.

| Distribution | Probe | Hub |
| --- | --- | --- |
| [Debian and Ubuntu (APT)](docs/how-to/install.md#debian-and-ubuntu) | `sudo apt install quectop` | `sudo apt install quectop-hub` |
| [Fedora and RHEL (RPM)](docs/how-to/install.md#fedora-and-rhel) | `sudo dnf install quectop` | `sudo dnf install quectop-hub` |
| [Arch Linux (AUR)](docs/how-to/install.md#arch-linux) | `yay -S quectop-bin` | `yay -S quectop-bin quectop-hub-bin` |
| [Alpine Linux (APK)](docs/how-to/install.md#alpine-linux) | `apk add quectop` | `apk add quectop-hub` |

For standalone binaries, [download and verify the archives](docs/how-to/install.md#direct-download). On 32-bit ARM, [build from source](docs/how-to/build-from-source.md#cross-compile-for-arm).

## Quick start

Use `sudo` to write system settings and manage the packaged services. Omit it when logged in as root. On Linux, the service manager runs the probe as `quectop-probe` and the hub as `quectop-hub`. With [systemd user services](docs/how-to/run-at-boot.md#without-root), use `--user` and run both commands as your own account. Neither program runs as root.

On the dashboard host, start the hub and enable sign-in.

```sh
sudo quectop-hub up
sudo quectop-hub admin enable
```

Save the admin key in a password manager. Open <http://127.0.0.1:7080/> on the hub. [Register a device in the dashboard](docs/how-to/monitor-another-machine.md#register-a-device-in-the-dashboard) or use the CLI.

```sh
sudo quectop-hub add web1
```

When prompted, enter the address the probe can reach. The hub listens for authenticated probes on TCP port 7070.

On `web1`, run the command below and paste only the `qt2_…` token at the hidden prompt. This keeps it out of shell history and process arguments. The token expires after 10 minutes.

```sh
sudo quectop up
```

Run `sudo quectop status` on the probe and check for `connected`. Both services now [start at boot](docs/how-to/run-at-boot.md).

## Guides

| Task | Guide |
| --- | --- |
| Install the probe or hub | [Install quectop](docs/how-to/install.md) |
| Monitor a machine from another machine | [Monitor another machine](docs/how-to/monitor-another-machine.md) |
| Serve the dashboard over HTTPS with a password | [Serve the dashboard with nginx](docs/how-to/serve-dashboard-with-nginx.md) |
| Start quectop at boot | [Run quectop at boot](docs/how-to/run-at-boot.md) |
| Build for ARM | [Build from source](docs/how-to/build-from-source.md) |
| Reduce writes to flash storage | [Reduce storage writes](docs/how-to/reduce-storage-writes.md) |
| Report the memory use of system services | [Track service memory](docs/how-to/track-service-memory.md) |
| Install a new version | [Upgrade quectop](docs/how-to/upgrade.md) |
| Test a build | [Run the tests](docs/how-to/run-the-tests.md) |

## Documentation

| Document | Content |
| --- | --- |
| [How-to guides](docs/how-to/README.md) | Procedures for specific tasks |
| [Reference](docs/reference/README.md) | Options, files, and protocol messages |
| [Architecture](docs/architecture.md) | Design of quectop and the reasons for it |
| [Changelog](CHANGELOG.md) | Changes by release |
| [Security](SECURITY.md) | How to report a security problem |
| [Publish a release](docs/how-to/publish-a-release.md) | Build, check, and publish packages |

## Limitations

- Keep the managed dashboard on loopback and use an HTTPS proxy for remote access. Foreground and static servers bypass managed authentication.
- History writes skip `fsync` to reduce flash wear. On power loss, history that has not yet been written is lost.
- Managed services save settings locally. Use `set` to change them. For the list, run `quectop --help` or `quectop-hub --help`.
- IPv6 link-local addresses with a zone, such as `fe80::1%eth0`, are not supported. The dashboard reuses the saved hub address. Without one, it can detect only IPv4 addresses.
