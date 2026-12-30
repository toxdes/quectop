# Run quectop on macOS

quectop runs on Apple Silicon and Intel Macs with macOS 11 or later. macOS support is experimental. A Mac can connect to a hub on any platform, and a hub on a Mac can monitor any machine.

## Build

There is no ready-made download for macOS yet. To build quectop, install the Xcode Command Line Tools, [Bun](https://bun.sh) and Python 3, then run this in the repository:

```sh
make
```

This creates `quectop` and `quectop-hub`. If you need only the probe, run `make quectop`, which doesn't need Bun or Python.

## Start quectop

There are two ways to run quectop on a Mac:

- [**As yourself**](#as-yourself), without `sudo`. quectop runs while you are signed in. Choose this for a MacBook or a desktop Mac.
- [**As a system service**](#as-a-system-service), with `sudo`. quectop runs from the moment the Mac starts, under its own account. Choose this for an always-on Mac, or for the hub.

### As yourself

1. On the hub, run `sudo quectop-hub add macbook`. It prints a command.
2. On the Mac, copy the probe to a folder where it can stay:

	```sh
	mkdir -p ~/bin
	install -m 0755 quectop ~/bin/
	```

3. Run the command from the hub without `sudo`. Use the full path to the probe, and add `--user` to the end:

	```sh
	echo qt2_… | ~/bin/quectop up --stdin --user
	```

quectop is now running, and starts whenever you sign in. macOS may ask whether quectop can find devices on your local network. Allow it if your hub is on the same network.

### As a system service

1. Copy the programs to `/usr/local/bin`. The service cannot run them from your home folder.

	```sh
	sudo mkdir -p /usr/local/bin
	sudo install -m 0755 quectop quectop-hub /usr/local/bin/
	```

2. Start the hub, if this Mac runs it, and add the Mac:

	```sh
	sudo quectop-hub up
	sudo quectop-hub add macmini
	```

	If your hub is on another machine, run only the second command, on that machine.

3. Run the command that it prints on this Mac.

If the macOS firewall is on, allow incoming connections for `quectop-hub`.

## Manage quectop

`status`, `set`, `up` and `down` work [as they do on Linux](run-at-boot.md#manage-the-service). If you started quectop with `--user`, add `--user` to these commands too.

| | As yourself | As a system service |
| --- | --- | --- |
| Settings and keys | `~/.config/quectop-managed` | `/Library/Application Support/quectop-managed` |
| History | `~/.local/state/quectop-managed` | `/Library/Application Support/quectop-managed` |
| Log | `~/Library/Logs/quectop.log` | `/Library/Logs/quectop.log` |
| Account | Yours | `_quectop` |

For the hub, replace `quectop` with `quectop-hub`. Its account is `_quectophub`.

## Track background services

To see the state, memory and CPU use of launchd jobs, list them with `--services`. Put `user/` or `system/` before each name:

```sh
quectop set --user --services user/com.apple.Finder,system/com.apple.logd
```

macOS shows memory and CPU use only for your own processes. To measure your own jobs, run quectop as yourself.

## What is different on a Mac

- macOS does not report I/O wait, steal, pressure, out-of-memory kills or how busy a disk is. The dashboard hides those charts.
- CPU frequency is available only on Apple Silicon.
- Volumes on the same APFS disk share their free space, so don't add them up.

For how each value is measured, see [Metrics on macOS and Windows](../reference/macos-windows.md).

## Uninstall

If you run quectop as yourself, this removes the program, its settings and its history:

```sh
~/bin/quectop down --user
rm -r ~/bin/quectop ~/.config/quectop-managed ~/.local/state/quectop-managed ~/Library/Logs/quectop.log
```

If you run it as a system service, also remove its account:

```sh
sudo quectop down
sudo rm -r /usr/local/bin/quectop "/Library/Application Support/quectop-managed" /Library/Logs/quectop.log
sudo dscl . -delete /Users/_quectop
sudo dscl . -delete /Groups/_quectop
```

For the hub, use `quectop-hub` in the commands and paths, and `_quectophub` for the account.
