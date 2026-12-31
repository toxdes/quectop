# Upgrade quectop

Your settings, keys and history are kept when you upgrade. Before you start, check the [changelog](../../CHANGELOG.md) for anything special about the new version.

If you are on version 0.1.0, follow [From 0.1.0](#from-010) instead.

## Upgrade the packages

1. Install the new version on each machine:

	| Distribution | Command |
	| --- | --- |
	| Debian and Ubuntu | `sudo apt update && sudo apt install --only-upgrade quectop quectop-hub` |
	| Fedora and RHEL | `sudo dnf upgrade --refresh quectop` |
	| Arch Linux | `yay -Syu` |
	| Alpine Linux | `apk update && apk upgrade quectop` |

	On Fedora, RHEL and Alpine, add `quectop-hub` to the command on the hub machine.

2. Restart quectop where the package does not do it for you:

	| Setup | Command |
	| --- | --- |
	| Debian, Ubuntu, Fedora and RHEL | Restarts by itself |
	| Arch Linux | `sudo systemctl restart quectop` |
	| Alpine Linux | `rc-service quectop restart` |
	| Set up with `--user` | `systemctl --user restart quectop` |

	On the hub machine, restart `quectop-hub` the same way.

3. Run `sudo quectop status` to check that the machine is connected again, and reload any open dashboard.

## Upgrade without a package

If you [downloaded the programs](install.md#other-distributions) or built them yourself:

1. If you started quectop with `up`, run `sudo quectop down`.
2. Replace the old programs with the new ones.
3. Start quectop again, for example with `sudo quectop up`.

Do the same for `quectop-hub`. On Windows, leave out `sudo`. If you set quectop up with `--user`, add `--user` and leave out `sudo`.

## From 0.1.0

Version 0.1.0 cannot talk to later versions, so upgrade the hub and all your probes together. Probes keep recording in the meantime and send the missing history once both sides are upgraded.

You need enough disk space for a second copy of your history.

### Prepare each machine

1. Stop the old service, and make a private backup of its history, keys and service file.
2. Remove the old service file from `/etc/systemd/system`, then run `sudo systemctl daemon-reload`. If you skip this, quectop stops with `local unit overrides packaged service`.
3. Remove any old copy of the program, for example from `/usr/local/bin`, so that it doesn't run instead of the new one.
4. [Install the package](install.md).

### Upgrade the hub

1. Copy the old data directory into the new one, and give it to the hub's account:

	```sh
	sudo mkdir -p /var/lib/quectop-hub-managed/site
	sudo cp -a OLD_DATA_DIR/. /var/lib/quectop-hub-managed/site/
	sudo chown -R quectop-hub:quectop-hub /var/lib/quectop-hub-managed
	```

2. Start the hub with your old keys file, and turn on the dashboard:

	```sh
	sudo quectop-hub up --keys /etc/quectop-hub/keys --advertise hub.example.com:7070
	sudo quectop-hub admin enable
	```

	Save the admin key that the second command prints. You need it to sign in to the dashboard.

If you used your own `--probes` or `--http` address, add it to the first command.

### Upgrade each probe

1. Copy the old history into the new directory, and give it to the probe's account:

	```sh
	sudo mkdir -p /var/lib/quectop-managed
	sudo cp -a OLD_DATA_DIR/. /var/lib/quectop-managed/
	sudo chown -R quectop-probe:quectop-probe /var/lib/quectop-managed
	```

2. Start the probe with its old key:

	```sh
	sudo quectop up --hub hub.example.com:7070 --key-file /etc/quectop/key
	```

	Add any other options you used before. If you had set `--interval-ms` or `--points`, use the same values, or the old history cannot be converted.

3. Run `sudo quectop status` to check the connection.

The key files must have mode `0600` and must not be symbolic links. Use their full paths.

### Check your history

The first time it starts, quectop converts your history to the new format. The probe's log says `quectop: converted v1 history`. If it says `quectop: v1 history has other settings; starting new history`, the `--interval-ms` or `--points` value is different from before.

Once the dashboard shows your old readings, you can delete the old files to free up space. They are `1h.v1.bin`, `1d.v1.bin`, `7d.v1.bin`, `30d.v1.bin` and `90d.v1.bin`, in the probe's data directory and in each folder under `h/` on the hub. Don't delete `boards.v1.bin`, because it holds your current dashboard layouts.

### Keep your own service files

You can also keep the service files you wrote for 0.1.0. In each one, add `run` after the program name, and change `-o` or `--output` to `--data-dir`. Everything else stays the same.

### Go back to 0.1.0

Run `sudo quectop down`, and `sudo quectop-hub down` on the hub. Then restore the old program, service file, history and keys from your backup, and start the old service.
