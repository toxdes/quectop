# Run quectop at boot

Use the packages for your distribution. The package supplies the service definition. Installing it alone leaves a new service stopped. Run `up` as root, with `sudo`, `doas` or a root shell. See [Monitor another machine](monitor-another-machine.md) for enrollment.

| System | Installation | Service manager |
| --- | --- | --- |
| Debian, Ubuntu | `apt install quectop` | systemd |
| Fedora | `dnf install quectop` | systemd |
| Arch | Install `quectop`, `quectop-bin` or `quectop-git` from the AUR | systemd |
| Alpine | [Install from the Alpine repository](#install-quectop-on-alpine) | OpenRC |

Install `quectop` on each machine you monitor. Install `quectop-hub` on the dashboard host. The hub depends on the probe package. The probe stays stopped until you run `quectop up`.

## Install quectop on Alpine

Use Alpine with OpenRC on `x86_64` or `aarch64`. These commands require the first signed 0.2.0 release. Until then, [build and test the packages locally](publish-a-release.md#local-checks).

Run the following commands once as root on each machine. If you already trust the Toxdes Alpine repository, skip this step.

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

### On the hub

```sh
apk add quectop-hub
quectop-hub up
quectop-hub admin enable
quectop-hub add web1
```

Enter the address the probe can reach. Keep the printed command private.

### On the probe

```sh
apk add quectop
quectop up
```

At the hidden prompt, paste only the `qt2_` token from the printed command. It expires after 10 minutes. Run `quectop status` and check for `connected`. See [Monitor another machine](monitor-another-machine.md) for network settings.

## Lifecycle

Both programs accept the same service commands. Replace `quectop` below with `quectop-hub` for the hub.

- `quectop status` shows service and boot state. Run as administrator for connection and settings details.
- `quectop up` enables automatic startup and starts the service. Repeating it reuses the saved settings.
- `quectop set --publish-ms 60000` updates a probe. A changed configuration restarts a running service and leaves a stopped service stopped.
- `quectop down` stops and disables the service. It keeps settings, keys and data.

The CLI exits after contacting the service manager. It waits up to five seconds for readiness after startup. A pending probe keeps sampling and retries the hub automatically. On a manager timeout, check status before retrying. Use `journalctl -u quectop` on systemd or `rc-service quectop status` on OpenRC.

## Accounts and storage

| Program | Account | Settings and credentials | Default data |
| --- | --- | --- | --- |
| Probe | `quectop-probe` | `/etc/quectop-managed` | `/var/lib/quectop-managed` |
| Hub | `quectop-hub` | `/etc/quectop-hub-managed` | `/var/lib/quectop-hub-managed/site` |

On systemd the package supplies sysusers and tmpfiles rules. On OpenRC the first `up` prepares the account and directories. Reserve each service account and group for its program. Root owns the system settings, the admin verifier, and the probe key. The hub can update its registry and shared boards inside `/etc/quectop-hub-managed/.devices/`. Keep keys outside the dashboard directory. Custom data directories must be writable by the corresponding account.

To clear an optional setting such as `--services`, `--live-dir` or `--cors`, stop the service with `down`. Back up the managed `options` file privately, remove the corresponding line, preserve ownership and permissions, then run `up`. Leave the history layout and `.keys` unchanged. See [credential replacement](monitor-another-machine.md#revoke-a-device) for re-enrollment.

## Without root

With a systemd user manager and the packaged user units, add `--user` to each administration command, including `add`. The service runs as your account. It starts at login unless lingering is enabled. User settings live under `~/.config/PROGRAM-managed` and data under `~/.local/state/PROGRAM-managed`, with a `site` subdirectory for the hub. Substitute the binary name for `PROGRAM`.

## Other supervisors and standalone binaries

Use `quectop run` or `quectop-hub run` with explicit options under your supervisor. Run each as an unprivileged account. Configure restart and boot behavior there. Foreground commands ignore managed settings. See the [probe](../reference/probe.md) and [hub](../reference/hub.md) references.

## Access and removal

The probe account needs search permission on every directory leading to a `--disk` path. Paths inside private home directories may be inaccessible.

Run `quectop down` or `quectop-hub down` before removing an Alpine or Arch package. For user services, run the corresponding command with `--user` before removing any package. DEB and RPM removal stops and disables managed system services. Settings, credentials and history remain on disk.
