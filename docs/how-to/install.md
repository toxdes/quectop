# Install quectop

Install `quectop` on each machine you want to monitor. On the dashboard host, install `quectop-hub`. The hub package also installs the probe. Both services stay stopped until you start them.

Packages and archives cover x86-64 and 64-bit ARM. For 32-bit ARM, [build from source](build-from-source.md#cross-compile-for-arm).

If you already use the Toxdes repository, skip the repository setup. After you install the packages, [start the hub and connect a probe](../../README.md#quick-start).

## Debian and Ubuntu

Add the Toxdes APT repository. APT reads the signing key directly.

```sh
sudo apt update
sudo apt install ca-certificates curl
sudo install -d -m 0755 /etc/apt/keyrings
key=$(mktemp) &&
	curl --proto '=https' -fsSL https://packages.toxdes.com/apt/pubkey.asc -o "$key" &&
	sudo install -m 0644 "$key" /etc/apt/keyrings/toxdes-archive-keyring.asc &&
	rm "$key"
sudo tee /etc/apt/sources.list.d/toxdes.sources >/dev/null <<'END'
Types: deb
URIs: https://packages.toxdes.com/apt
Suites: stable
Components: main
Signed-By: /etc/apt/keyrings/toxdes-archive-keyring.asc
END
```

Update the package list on each machine.

```sh
sudo apt update
```

| Probe | Hub |
| --- | --- |
| `sudo apt install quectop` | `sudo apt install quectop-hub` |

## Fedora and RHEL

Keep the system repositories enabled for systemd dependencies. Add the Toxdes RPM repository.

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

| Probe | Hub |
| --- | --- |
| `sudo dnf install quectop` | `sudo dnf install quectop-hub` |

## Arch Linux

Choose a build from the [AUR](https://aur.archlinux.org/packages?K=quectop). Run `yay` as your regular user.

| Build | Probe | Hub |
| --- | --- | --- |
| Prebuilt release | `yay -S quectop-bin` | `yay -S quectop-bin quectop-hub-bin` |
| Tagged source | `yay -S quectop` | `yay -S quectop-hub` |
| Current `main` | `yay -S quectop-git` | `yay -S quectop-git quectop-hub-git` |

## Alpine Linux

Use Alpine with OpenRC. Run these commands as root.

```sh
repo=https://packages.toxdes.com/alpine
key=/etc/apk/keys/toxdes.rsa.pub
tmp=$(mktemp) &&
	wget -O "$tmp" "$repo/toxdes.rsa.pub" &&
	chmod 644 "$tmp" &&
	mv "$tmp" "$key" &&
	{ grep -Fxq "$repo" /etc/apk/repositories || echo "$repo" >> /etc/apk/repositories; } &&
	apk update
```

| Probe | Hub |
| --- | --- |
| `apk add quectop` | `apk add quectop-hub` |

## Direct download

Use the standalone binaries with `run`. For managed services and dashboard sign-in, install the packages.

Start in an empty directory. Set `name` to `quectop` for the probe or `quectop-hub` for the hub. On 64-bit ARM, set `arch=arm64`.

```sh
name=quectop
arch=amd64
file=${name}_0.2.0_linux_${arch}.tar.gz
url=https://packages.toxdes.com/releases/$file
curl --proto '=https' -fsSLO "$url" &&
	curl --proto '=https' -fsSLO "$url.sha256" &&
	sha256sum -c "$file.sha256" &&
	tar -xzf "$file" "./usr/bin/$name" &&
	sudo install -m 0755 "usr/bin/$name" /usr/local/bin/ &&
	"/usr/local/bin/$name" --version
```

To try both programs on one machine, repeat the download for the other binary. Run each command in a separate terminal as your regular user.

```sh
quectop-hub run --http 127.0.0.1:7080
```

```sh
quectop run --hub 127.0.0.1:7070
```

Open <http://127.0.0.1:7080/>. This local example assumes the hub has no [keys file](../reference/hub.md#keys-file). Keep the dashboard on loopback. The foreground server has no sign-in.
