# Upgrade quectop

## From 0.1.0 to 0.2.0

The CLI, protocol (v3 to v4) and history schema (v1 to v2) change. The `NAME HEX` key format stays compatible. A 0.2.0 hub rejects 0.1.0 probes, and a 0.1.0 hub rejects 0.2.0 probes, so upgrade the hub and every probe in one maintenance window. A rejected probe keeps recording and sends the missing history once both sides match.

1. Record the current executable, options, data paths, ownership and service definitions. Stop and disable the old service. Back up its keys, data and unit files privately.
2. Move custom units with the same name out of `/etc/systemd/system`, including overrides you no longer need. Run `sudo systemctl daemon-reload`. Retire any old binary shadowing `/usr/bin` in your PATH. Keep the originals for rollback.
3. Install the [0.2.0 package](run-at-boot.md). Use dedicated copies of the old data owned by the new service account, or grant that account access to the original data. Check parent directory access and writable files. Keep key files outside the data directory.
4. Import the existing private keys on the first `up`. Use absolute paths without symlinks. Each source must be a regular file with one link and mode 0600. The hub accepts up to 64 unique devices and the probe accepts one. Remove malformed entries and zero keys before importing.

This example imports the old hub registry after copying the site to the managed data directory.

```sh
sudo quectop-hub up --keys /etc/quectop-hub/keys --advertise hub.example.com:7070 \
  --data-dir /var/lib/quectop-hub-managed/site
sudo quectop-hub admin enable
sudo quectop-hub status
```

Save the printed dashboard admin key privately. Use it to sign in through HTTPS or localhost.

On each probe, import its original key after copying the history to the managed data directory.

```sh
sudo quectop up --hub hub.example.com:7070 --key-file /etc/quectop/key \
  --data-dir /var/lib/quectop-managed
sudo quectop status
```

Pass through the old options, especially `--interval-ms` and `--points`. Changing either requires fresh history.

At first start, the probe and hub convert v1 history to v2. The probe prints `quectop: converted v1 history`. Conversion needs free space about the size of the v1 files. The v1 files stay in place. Delete `*.v1.bin` once the dashboard shows the old history. CPUs, frequency policies and interfaces that also exist in v1 keep their history. When `--interval-ms` or `--points` differs from the v1 files, the probe prints `quectop: v1 history has other settings; starting new history` and leaves them untouched. Preserve any custom hub bind addresses with `--probes` and `--http`. Managed defaults expose the authenticated probe listener on all IPv4 interfaces and keep HTTP on loopback. Check the dashboard before retiring backups.

For an existing supervisor, keep the original user, data paths and keys. Insert `run` after the binary name in the service command and replace `-o` or `--output` with `--data-dir`. The old `--add-device` option is removed. Managed `add` prints a credential for `up`, distinct from a raw key line.

For rollback, run `down` on the new service. Restore the saved binary, service definition, data, ownership and keys, reload the manager and start the previous service. Reconcile any key changes made after the backup before accepting connections.

## Later managed upgrades

Use the system package manager for updates. DEB and RPM upgrade hooks request a restart for an active managed system service, subject to local policy. Verify status after each upgrade. For user services, OpenRC or installations without restart hooks, restart the running service through its manager to load the new binary. Configuration and history remain on disk.
