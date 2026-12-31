# Run quectop at boot

If you installed quectop from a package, `quectop up` starts it now and at every boot. The same goes for `quectop-hub up`. This guide covers the everyday commands, running without root, and using your own service manager.

If you haven't connected your first machine yet, start with [Monitor another machine](monitor-another-machine.md).

## Manage the service

The probe and the hub share these commands. For the hub, type `quectop-hub` in place of `quectop`.

| Command | What it does |
| --- | --- |
| `sudo quectop status` | Shows whether quectop is running, whether it is connected, and its settings. |
| `sudo quectop up` | Starts quectop now and at every boot. |
| `sudo quectop down` | Stops quectop and keeps it from starting at boot. Your settings and history stay. |
| `sudo quectop set OPTION VALUE` | Changes a setting. |

For example, to send data to the hub once a minute instead of every 30 seconds:

```sh
sudo quectop set --publish-ms 60000
```

quectop saves the setting and restarts if it was running. For all the options, see the [probe](../reference/probe.md#options) and [hub](../reference/hub.md) reference.

To read the logs on a systemd distribution, run:

```sh
sudo journalctl -u quectop
```

## Remove a setting

`set` can change a setting, but it cannot remove one such as `--services`. To remove it:

1. Run `sudo quectop down`.
2. Open `/etc/quectop-managed/options` with `sudo` and delete the line for that setting. For the hub, the file is `/etc/quectop-hub-managed/options`.
3. Run `sudo quectop up`.

## Run without root

On distributions with systemd, you can run quectop as your own user. Add `--user` to every command and leave out `sudo`:

```sh
quectop up --user
quectop status --user
```

quectop then starts when you log in. To start it at boot instead, run:

```sh
sudo loginctl enable-linger $USER
```

## Where quectop keeps its files

The packaged services do not run as root. Each one has its own account.

| | Probe | Hub |
| --- | --- | --- |
| Account | `quectop-probe` | `quectop-hub` |
| Settings and keys | `/etc/quectop-managed` | `/etc/quectop-hub-managed` |
| History | `/var/lib/quectop-managed` | `/var/lib/quectop-hub-managed/site` |

With `--user`, settings are in `~/.config/quectop-managed` and history is in `~/.local/state/quectop-managed`. The hub uses `quectop-hub-managed` in the same places.

If you set your own `--data-dir`, the account must be able to write to it.

[macOS](macos.md#start-quectop) and [Windows](windows.md#start-quectop) use other locations.

## Use your own service manager

If you use a different service manager, or you downloaded the binaries, have it start `quectop run` or `quectop-hub run` with the options you need. For example:

```sh
quectop run --hub hub.example.com:7070 --key-file /etc/quectop/key
```

`run` stays in the foreground and ignores settings saved with `up` and `set`. Run it as a normal user, not as root. A hub that accepts other machines needs a [keys file](../reference/hub.md#keys-file).
