# quectop

quectop is a small resource monitor for Linux. It records CPU, memory, temperature, network, disk and service usage, keeps up to a year of history, and shows it in a web dashboard. It uses few enough resources to run on a single-board computer.

It has two parts:

- **`quectop`**, the probe, runs on every machine you want to monitor. It takes a reading every 5 seconds and stores the history on that machine.
- **`quectop-hub`**, the hub, runs on one machine. It collects the history from your probes and serves the dashboard.

```text
quectop on machine A ─┐
quectop on machine B ─┼──▶ quectop-hub ──▶ dashboard in your browser
quectop on machine C ─┘
```

Connections between the probes and the hub are encrypted, and each machine has its own key. If a machine loses its connection to the hub, it keeps recording and catches up later.

## Install

Install the probe on each machine you want to monitor, and the hub on the machine that will serve the dashboard. The hub package includes the probe.

The first time, follow the link for your distribution to add the package repository.

| Distribution | Probe | Hub |
| --- | --- | --- |
| [Debian and Ubuntu](docs/how-to/install.md#debian-and-ubuntu) | `sudo apt install quectop` | `sudo apt install quectop-hub` |
| [Fedora and RHEL](docs/how-to/install.md#fedora-and-rhel) | `sudo dnf install quectop` | `sudo dnf install quectop-hub` |
| [Arch Linux](docs/how-to/install.md#arch-linux) | `yay -S quectop-bin` | `yay -S quectop-bin quectop-hub-bin` |
| [Alpine Linux](docs/how-to/install.md#alpine-linux) | `apk add quectop` | `apk add quectop-hub` |

You can also [download the binaries](docs/how-to/install.md#direct-download) or [build from source](docs/how-to/build-from-source.md).

quectop needs Linux 5.1 or later. Packages are available for x86-64 and 64-bit ARM. For 32-bit ARM, build from source. There are also experimental builds for [macOS](docs/how-to/macos.md) and [Windows](docs/how-to/windows.md).

If you are still on version 0.1.0, read the [upgrade guide](docs/how-to/upgrade.md#from-010) first.

## Quick start

1. On the hub machine, start the hub and turn on the dashboard:

	```sh
	sudo quectop-hub up
	sudo quectop-hub admin enable
	```

	The second command prints your admin key. Save it in a password manager, because it is shown only once.

2. Add the first machine to monitor. This example calls it `web1`:

	```sh
	sudo quectop-hub add web1
	```

	quectop asks for the hub's address. Enter a hostname or IP address that `web1` can reach. The hub uses TCP port 7070, so allow it in your firewall.

3. `quectop-hub add` prints a command. Run that command on `web1` within 10 minutes.

4. On the hub machine, open <http://127.0.0.1:7080/> and sign in with the admin key. `web1` appears in the dashboard.

Both programs now start at boot. To open the dashboard from other computers, [put it behind nginx with HTTPS](docs/how-to/serve-dashboard-with-nginx.md).

## Documentation

- [Monitor another machine](docs/how-to/monitor-another-machine.md)
- [Run quectop at boot](docs/how-to/run-at-boot.md), change its settings, or run it without root
- [Serve the dashboard with nginx](docs/how-to/serve-dashboard-with-nginx.md)
- [Track service memory](docs/how-to/track-service-memory.md)
- [Upgrade quectop](docs/how-to/upgrade.md)
- [All how-to guides](docs/how-to/README.md)
- [Reference](docs/reference/README.md) for every option, file and metric
- [Architecture](docs/architecture.md), for how quectop works inside
- [Changelog](CHANGELOG.md)

To report a security problem, see [Security](SECURITY.md).

## Limitations

- By default, you can open the dashboard only on the hub machine itself. To reach it from elsewhere, use a proxy such as nginx.
- To spare SD cards, quectop does not force every write to disk. If the power fails, you can lose the most recent readings.
