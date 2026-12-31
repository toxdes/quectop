# Install quectop

Install `quectop` on each machine you want to monitor. On the machine that will serve the dashboard, install `quectop-hub`, which includes `quectop`.

The packages support x86-64 and 64-bit ARM. For 32-bit ARM, [build from source](build-from-source.md#cross-compile-for-arm).

## Debian and Ubuntu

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

## Fedora and RHEL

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

## Arch Linux

quectop is in the [AUR](https://aur.archlinux.org/packages?K=quectop). These commands use `yay`, but any AUR helper works.

| Version | Probe | Hub |
| --- | --- | --- |
| Latest release (recommended) | `yay -S quectop-bin` | `yay -S quectop-bin quectop-hub-bin` |
| Latest release, compiled on your machine | `yay -S quectop` | `yay -S quectop-hub` |
| Development version | `yay -S quectop-git` | `yay -S quectop-git quectop-hub-git` |

Next, [start quectop](#next-steps).

## Alpine Linux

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

## Direct download

If there is no package for your distribution, download the binaries. You start them yourself, and they are not set up to run at boot.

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

## Next steps

Installing a package does not start anything. To start the hub and connect your first machine, follow the [quick start](../../README.md#quick-start).

## Uninstall

1. Stop quectop. On the hub machine, also stop the hub:

	```sh
	sudo quectop down
	sudo quectop-hub down
	```

	If you set it up with `--user`, use `quectop down --user` instead.

2. Remove the packages with your package manager, for example:

	```sh
	sudo apt remove quectop quectop-hub
	```

Your settings and history stay on disk. To delete them too, run:

```sh
sudo rm -r /etc/quectop-managed /var/lib/quectop-managed
```

On the hub machine, this deletes the hub's keys and the history of every machine:

```sh
sudo rm -r /etc/quectop-hub-managed /var/lib/quectop-hub-managed
```
