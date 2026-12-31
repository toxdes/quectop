# Run quectop at boot

Once quectop is [installed](install.md), `quectop up` starts it now and at every boot. The same goes for `quectop-hub up`. This guide covers the everyday commands, running without root, and using your own service manager.

If you haven't connected your first machine yet, start with [Monitor another machine](monitor-another-machine.md).

## Manage the service

The probe and the hub share these commands. For the hub, type `quectop-hub` in place of `quectop`.

| Command | What it does |
| --- | --- |
| `sudo quectop status` | Shows whether quectop is running, whether it is connected, and its settings. |
| `sudo quectop up` | Starts quectop now and at every boot. |
| `sudo quectop down` | Stops quectop and keeps it from starting at boot. Your settings and history stay. |
| `sudo quectop set OPTION VALUE` | Changes a setting. |

On Windows, run them in PowerShell as administrator, without `sudo`.

For example, to send data to the hub once a minute instead of every 30 seconds:

```sh
sudo quectop set --publish-ms 60000
```

quectop saves the setting and restarts if it was running. For all the options, see the [probe](../reference/probe.md#options) and [hub](../reference/hub.md) reference.

To read the logs:

| System | Where to look |
| --- | --- |
| Linux with systemd | `sudo journalctl -u quectop` |
| macOS | `/Library/Logs/quectop.log`, or `~/Library/Logs/quectop.log` with `--user` |
| Windows service | Event Viewer, under **Windows Logs > Application** |

## Remove a setting

`set` can change a setting, but it cannot remove one such as `--services`. To remove it:

1. Run `sudo quectop down`.
2. Open the `options` file in the [settings folder](#where-quectop-keeps-its-files) and delete the line for that setting. On Linux, the file is `/etc/quectop-managed/options`.
3. Run `sudo quectop up`.

## Run without root

On macOS, Windows, and Linux with systemd, you can run quectop as your own user. Add `--user` to every command and leave out `sudo`:

```sh
quectop up --user
quectop status --user
```

quectop then starts when you sign in. To start it at boot on Linux instead, run:

```sh
sudo loginctl enable-linger $USER
```

On Windows, if quectop fails, it stays stopped until you sign in again. When you sign out, you can lose the last minute of readings.

## Where quectop keeps its files

The services do not run as root or administrator. Each one has its own account.

### Linux

| | Probe | Hub |
| --- | --- | --- |
| Account | `quectop-probe` | `quectop-hub` |
| Settings and keys | `/etc/quectop-managed` | `/etc/quectop-hub-managed` |
| History | `/var/lib/quectop-managed` | `/var/lib/quectop-hub-managed/site` |

With `--user`, settings are in `~/.config/quectop-managed` and history is in `~/.local/state/quectop-managed`. The hub uses `quectop-hub-managed` in the same places.

If you set your own `--data-dir`, the account must be able to write to it.

### macOS

| | With `sudo` | With `--user` |
| --- | --- | --- |
| Account | `_quectop` | Yours |
| Settings and keys | `/Library/Application Support/quectop-managed` | `~/.config/quectop-managed` |
| History | `/Library/Application Support/quectop-managed` | `~/.local/state/quectop-managed` |

For the hub, replace `quectop` with `quectop-hub`. Its account is `_quectophub`.

### Windows

| | As administrator | With `--user` |
| --- | --- | --- |
| Account | `NT SERVICE\quectop` | Yours |
| Settings, keys and history | `C:\ProgramData\quectop-managed` | `%LOCALAPPDATA%\quectop\managed` |

For the hub, replace `quectop` with `quectop-hub`.

## Use your own service manager

If you use a different service manager, or you downloaded the binaries, have it start `quectop run` or `quectop-hub run` with the options you need. For example:

```sh
quectop run --hub hub.example.com:7070 --key-file /etc/quectop/key
```

`run` stays in the foreground and ignores settings saved with `up` and `set`. Run it as a normal user, not as root. A hub that accepts other machines needs a [keys file](../reference/hub.md#keys-file).
