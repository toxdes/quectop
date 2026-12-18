# Upgrade quectop

## From 0.1.0 to 0.2.0

Upgrade the hub and every probe in one maintenance window. Versions 0.1.0 and 0.2.0 cannot exchange data. Each probe keeps recording and sends the missing history once both sides match.

Keep the existing `NAME HEX` keys. Allow space for both versions of the history files.

1. Record the current executable, options, data paths, ownership and service definitions. Stop and disable the old service. Back up its keys, data and unit files privately.
2. Move custom units with the same name out of `/etc/systemd/system`, including overrides you no longer need. Run `sudo systemctl daemon-reload`. Retire any old binary shadowing `/usr/bin` in your PATH. Keep the originals for rollback.
3. Install the [0.2.0 package](run-at-boot.md). Use dedicated copies of the old data owned by the new service account, or grant that account access to the original data. Check parent directory access and writable files. Keep key files outside the data directory.
4. Import the existing private keys on the first `up`. Use absolute paths without symlinks. Each source must be a regular file with one link and mode 0600. The hub accepts up to 64 unique devices and the probe accepts one. Remove malformed entries and zero keys before importing.

### On the hub

By default the managed hub accepts authenticated probes on all IPv4 and IPv6 interfaces and serves HTTP on loopback. Preserve any custom bind addresses with `--probes` and `--http`.

After copying the site to the managed data directory, import the old hub registry.

```sh
sudo quectop-hub up --keys /etc/quectop-hub/keys --advertise hub.example.com:7070 \
  --data-dir /var/lib/quectop-hub-managed/site
sudo quectop-hub admin enable
sudo quectop-hub status
```

Save the printed dashboard admin key privately. Use it to sign in through HTTPS or localhost.

### On each probe

Copy the history to the managed data directory and import the original key. Pass the old options to `up`. Both `--interval-ms` and `--points` must match the original history.

```sh
sudo quectop up --hub hub.example.com:7070 --key-file /etc/quectop/key \
  --data-dir /var/lib/quectop-managed
sudo quectop status
```

### Check the history

On first start, the probe and hub [convert v1 history to v2](../reference/data-formats.md#convert-version-1-history). The probe prints `quectop: converted v1 history`. If it prints `quectop: v1 history has other settings; starting new history`, check the interval and point count against the backup.

Keep `.devices/boards.v1.bin`. It holds the current dashboard layouts.

Once the dashboard shows the old readings, you can remove the five original history files from the probe data directory and each hub replica under `h/ID/`. They are `1h.v1.bin`, `1d.v1.bin`, `7d.v1.bin`, `30d.v1.bin` and `90d.v1.bin`.

### Existing supervisors and rollback

For an existing supervisor, keep the original user, data paths and keys. Insert `run` after the binary name in the service command and replace `-o` or `--output` with `--data-dir`. For new devices on a managed hub, use [`quectop-hub add`](monitor-another-machine.md) in place of `--add-device`.

For rollback, run `down` on the new service. Restore the saved binary, service definition, data, ownership and keys, reload the manager and start the previous service. Reconcile any key changes made after the backup before accepting connections.

## Later managed upgrades

Use the system package manager for updates. DEB and RPM upgrade hooks request a restart for an active managed system service, subject to local policy. Verify status after each upgrade. For user services, OpenRC or installations without restart hooks, restart the running service through its manager to load the new binary. Configuration and history remain on disk.
