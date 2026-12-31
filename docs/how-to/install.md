# Install quectop

Install `quectop`, the probe, on each machine you want to monitor. On the machine that will serve the dashboard, install `quectop-hub`, the hub. The hub package includes the probe.

- [Linux](#linux): [Debian and Ubuntu](#debian-and-ubuntu), [Fedora and RHEL](#fedora-and-rhel), [Arch Linux](#arch-linux), [Alpine Linux](#alpine-linux), [other distributions](#other-distributions)
- [macOS](#macos)
- [Windows](#windows)
- [Uninstall](#uninstall)

## Linux

quectop needs Linux 5.1 or later. The packages support x86-64 and 64-bit ARM. For 32-bit ARM, [build from source](build-from-source.md#cross-compile-for-arm).

### Debian and Ubuntu

1. Add the Toxdes package repository:

	```sh
	sudo apt update
	sudo apt install ca-certificates curl
	sudo install -d -m 0755 /etc/apt/keyrings
	sudo curl -fsSL https://packages.toxdes.com/apt/pubkey.asc -o /etc/apt/keyrings/toxdes-archive-keyring.asc
	sudo chmod a+r /etc/apt/keyrings/toxdes-archive-keyring.asc

	sudo tee /etc/apt/sources.list.d/toxdes.sources >/dev/null <<'END'
	Types: deb
	URIs: https://packages.toxdes.com/apt
	Suites: stable
	Components: main
	Signed-By: /etc/apt/keyrings/toxdes-archive-keyring.asc
	END

	sudo apt update
	```

2. Install the probe, or the hub:

	| Probe | Hub |
	| --- | --- |
	| `sudo apt install quectop` | `sudo apt install quectop-hub` |

Next, [start quectop](#next-steps).

### Fedora and RHEL

1. Add the Toxdes package repository:

	```sh
	sudo tee /etc/yum.repos.d/toxdes.repo >/dev/null <<'END'
	[toxdes]
	name=Toxdes
	baseurl=https://packages.toxdes.com/rpm
	enabled=1
	gpgcheck=1
	repo_gpgcheck=1
	gpgkey=https://packages.toxdes.com/rpm/pubkey.asc
	END
	```

2. Install the probe, or the hub:

	| Probe | Hub |
	| --- | --- |
	| `sudo dnf install quectop` | `sudo dnf install quectop-hub` |

	The first time, `dnf` asks you to accept the Toxdes signing key.

Next, [start quectop](#next-steps).

### Arch Linux

quectop is in the [AUR](https://aur.archlinux.org/packages?K=quectop). These commands use `yay`, but any AUR helper works.

| Version | Probe | Hub |
| --- | --- | --- |
| Latest release (recommended) | `yay -S quectop-bin` | `yay -S quectop-bin quectop-hub-bin` |
| Latest release, compiled on your machine | `yay -S quectop` | `yay -S quectop-hub` |
| Development version | `yay -S quectop-git` | `yay -S quectop-git quectop-hub-git` |

Next, [start quectop](#next-steps).

### Alpine Linux

Run these commands as root.

1. Add the Toxdes package repository:

	```sh
	wget -O /etc/apk/keys/toxdes.rsa.pub https://packages.toxdes.com/alpine/toxdes.rsa.pub
	echo https://packages.toxdes.com/alpine >> /etc/apk/repositories
	apk update
	```

2. Install the probe, or the hub:

	| Probe | Hub |
	| --- | --- |
	| `apk add quectop` | `apk add quectop-hub` |

Next, [start quectop](#next-steps).

### Other distributions

Download the programs. You start them yourself, and they are not set up to run at boot.

1. Download the probe and its checksum:

	```sh
	file=quectop_0.2.0_linux_amd64.tar.gz
	curl -fsSLO https://packages.toxdes.com/releases/$file
	curl -fsSLO https://packages.toxdes.com/releases/$file.sha256
	sha256sum -c $file.sha256
	```

	For the hub, use `quectop-hub_0.2.0_linux_amd64.tar.gz`. On 64-bit ARM, replace `amd64` with `arm64`.

2. If the last command printed `OK`, install the program:

	```sh
	tar -xzf $file
	sudo install -m 0755 usr/bin/quectop /usr/local/bin/
	```

To try both programs on one machine, start the hub:

```sh
quectop-hub run --http 127.0.0.1:7080
```

Then start the probe in a second terminal:

```sh
quectop run --hub 127.0.0.1:7070
```

Open <http://127.0.0.1:7080/> to see the dashboard. Press Ctrl+C to stop either program.

> **Warning:** A dashboard started with `run` has no sign-in. Keep it on `127.0.0.1`.

## macOS

quectop runs on Apple Silicon and Intel Macs with macOS 11 or later. macOS support is experimental, and there is no ready-made download yet.

1. [Build quectop](build-from-source.md#macos) on your Mac.
2. Copy the programs to `/usr/local/bin`. Leave out `quectop-hub` if you don't need the hub.

	```sh
	sudo mkdir -p /usr/local/bin
	sudo install -m 0755 quectop quectop-hub /usr/local/bin/
	```

On a Mac that is always on, or that runs the hub, continue with the [quick start](../../README.md#quick-start). The commands are the same as on Linux. If the macOS firewall is on, allow incoming connections for `quectop-hub`.

On a MacBook or a desktop Mac, you can run the probe without `sudo`. It then runs while you are signed in:

1. On your hub, run `sudo quectop-hub add macbook`. It prints a command.
2. Run that command on the Mac without `sudo`, and add `--user` to the end:

	```sh
	echo qt2_… | quectop up --stdin --user
	```

3. If macOS asks whether quectop can find devices on your local network, allow it.

## Windows

quectop runs on 64-bit Windows 10 or later, on x86-64. Windows support is experimental, and there is no ready-made download yet.

1. [Build the Windows programs](build-from-source.md#windows) on Linux. Copy the `.zip` file to the Windows machine and extract it.

	The programs are not signed, so Windows SmartScreen or your antivirus may warn you about them.

2. Open PowerShell as administrator in the folder with the extracted programs, and copy them to `Program Files`:

	```powershell
	mkdir "$env:ProgramFiles\quectop"
	copy quectop.exe, quectop-hub.exe "$env:ProgramFiles\quectop"
	cd "$env:ProgramFiles\quectop"
	```

3. Add this machine to your hub. If the hub runs on another machine, run `quectop-hub add desktop` there. To run the hub on this machine, start it first:

	```powershell
	.\quectop-hub.exe up
	.\quectop-hub.exe admin enable
	.\quectop-hub.exe add desktop
	```

	Save the admin key that the second command prints. You need it to sign in to the dashboard at <http://127.0.0.1:7080/>.

4. Run the command that `add` prints, without `sudo` and with `.\quectop.exe`:

	```powershell
	echo qt2_… | .\quectop.exe up --stdin
	```

quectop now runs as a Windows service and starts with Windows.

If other machines connect to a hub on this machine, allow them through Windows Firewall:

```powershell
New-NetFirewallRule -DisplayName quectop-hub -Direction Inbound -Protocol TCP -LocalPort 7070 -Action Allow
```

If you don't have administrator rights, keep the programs in a folder of your own, use a normal PowerShell window, and add `--user` to each `quectop` and `quectop-hub` command. See [Run without root](run-at-boot.md#run-without-root).

## Next steps

Installing a Linux package does not start anything. To start the hub and connect your first machine, follow the [quick start](../../README.md#quick-start).

## Uninstall

`down` stops quectop and removes it from startup. If you set it up with `--user`, add `--user` to the `down` commands and leave out `sudo`.

Deleting the hub's settings and history deletes its keys and the history of every machine.

### Uninstall on Linux

1. Stop quectop. On the hub machine, also stop the hub:

	```sh
	sudo quectop down
	sudo quectop-hub down
	```

2. Remove the packages with your package manager, for example:

	```sh
	sudo apt remove quectop quectop-hub
	```

3. Your settings and history stay on disk. To delete them too, run:

	```sh
	sudo rm -r /etc/quectop-managed /var/lib/quectop-managed
	```

	For the hub, delete `/etc/quectop-hub-managed` and `/var/lib/quectop-hub-managed`.

### Uninstall on macOS

If you run quectop with `--user`:

```sh
quectop down --user
sudo rm /usr/local/bin/quectop
rm -r ~/.config/quectop-managed ~/.local/state/quectop-managed ~/Library/Logs/quectop.log
```

If you run it with `sudo`, also remove its account:

```sh
sudo quectop down
sudo rm -r /usr/local/bin/quectop "/Library/Application Support/quectop-managed" /Library/Logs/quectop.log
sudo dscl . -delete /Users/_quectop
sudo dscl . -delete /Groups/_quectop
```

For the hub, use `quectop-hub` in the commands and paths, and `_quectophub` for the account.

### Uninstall on Windows

In PowerShell as administrator, stop quectop and delete the programs, settings and history. Skip the `quectop-hub` line if this machine has no hub.

```powershell
cd "$env:ProgramFiles\quectop"
.\quectop.exe down
.\quectop-hub.exe down
cd \
Remove-Item -Recurse "$env:ProgramFiles\quectop", "$env:ProgramData\quectop-managed"
```

For the hub, also delete `$env:ProgramData\quectop-hub-managed`. With `--user`, the settings and history are [in your own profile](run-at-boot.md#windows).
