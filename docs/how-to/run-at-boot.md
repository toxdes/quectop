# Run quectop at boot

[Install the packages](install.md) for your distribution. They supply systemd units on Debian, Ubuntu, Fedora, RHEL and Arch Linux, and OpenRC scripts on Alpine.

[Connect a probe to the hub](monitor-another-machine.md) to start both services and enable them at boot. Run the commands as root or use `sudo` or `doas`.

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

[macOS](macos.md#start-the-services) and [Windows](windows.md#start-the-services) use the same commands with their own accounts and paths.

On systemd the package supplies sysusers and tmpfiles rules. On OpenRC the first `up` prepares the account and directories. Reserve each service account and group for its program. Root owns the system settings, the admin verifier, and the probe key. The hub can update its registry and shared boards inside `/etc/quectop-hub-managed/.devices/`. Keep keys outside the dashboard directory. Custom data directories must be writable by the corresponding account.

To clear an optional setting such as `--services`, `--live-dir` or `--cors`, stop the service with `down`. Back up the managed `options` file privately, remove the corresponding line, preserve ownership and permissions, then run `up`. Leave the history layout and `.keys` unchanged. See [credential replacement](monitor-another-machine.md#revoke-a-device) for re-enrollment.

## Without root

With a systemd user manager and the packaged user units, add `--user` to each administration command, including `add`. The service runs as your account. It starts at login unless lingering is enabled. User settings live under `~/.config/PROGRAM-managed` and data under `~/.local/state/PROGRAM-managed`, with a `site` subdirectory for the hub. Substitute the binary name for `PROGRAM`.

## Other supervisors and standalone binaries

Use `quectop run` or `quectop-hub run` with explicit options under your supervisor. Run each as an unprivileged account. Configure restart and boot behavior there. Foreground commands ignore managed settings. See the [probe](../reference/probe.md) and [hub](../reference/hub.md) references.

## Access and removal

The probe account needs search permission on every directory leading to a `--disk` path. Paths inside private home directories may be inaccessible.

Run `quectop down` or `quectop-hub down` before removing an Alpine or Arch package. For user services, run the corresponding command with `--user` before removing any package. DEB and RPM removal stops and disables managed system services. Settings, credentials and history remain on disk.
