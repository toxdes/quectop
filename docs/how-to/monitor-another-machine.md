# Monitor another machine

This guide connects a machine to your hub, so that it shows up in the dashboard. You can add it from the command line or from the dashboard.

Before you start, [install](install.md) `quectop-hub` on the hub machine and `quectop` on the machine you want to monitor.

## On the hub

1. If the hub is not running yet, start it:

	```sh
	sudo quectop-hub up
	```

2. Allow TCP port 7070 in the hub's firewall. The machines you monitor need no open ports, because they always connect to the hub.

3. Add the machine under a name of your choice, such as `web1`:

	```sh
	sudo quectop-hub add web1
	```

	The first time, quectop asks for the hub's address. Enter a hostname or IP address that the other machine can reach. quectop remembers it for next time.

The hub prints a command to run on the new machine.

## On the probe

Run the command from the hub on the machine you want to monitor. It looks like this:

```sh
echo qt2_… | sudo quectop up --stdin
```

After a few seconds, it prints `Connected to` and the hub's address. The machine now appears in the dashboard, and quectop starts at boot.

The `qt2_…` part is a token that works once and expires after 10 minutes. Until you use it, treat it like a password. To keep it out of your shell history, run `sudo quectop up` on its own and paste the token when asked.

On a MacBook, [run the command with `--user`](install.md#macos). On Windows, [run it in PowerShell](install.md#windows) without `sudo`.

## Register a device in the dashboard

You can also add machines from the dashboard:

1. Sign in with your admin key. If you don't have one yet, run `sudo quectop-hub admin enable` on the hub machine and save the key it prints.
2. Open **Settings** and select **Add device**.
3. Enter a name, and check that the hub address is one the new machine can reach.
4. Select **Create command**, then **Copy**.
5. Run the command on the new machine.

When the dashboard shows **Connected**, select **Open dashboard** to see the first readings.

## Check the connection

On the monitored machine, run:

```sh
sudo quectop status
```

`Connection` should say `connected`. On the hub, `sudo quectop-hub status` lists all your machines.

| Problem | What to do |
| --- | --- |
| The probe stays `disconnected` | Check that the hub is running, that the address is right, and that the firewall allows TCP port 7070. The probe keeps trying, so you don't need to restart it. |
| The hub address is wrong | Run `sudo quectop set --hub HOST:7070` on the probe. For machines you add later, run `sudo quectop-hub set --advertise HOST:7070` on the hub. |
| A Windows machine cannot find the hub by name | Use the hub's IP address. Local names such as `hub.local`, and names that only your VPN knows, do not work on Windows. |
| The token expired | In **Settings**, select **New command** beside the device. On the command line, run `sudo quectop-hub revoke web1`, then add it again. |
| The command was interrupted | Run the same command again on the same machine. |

## Revoke a device

To disconnect a machine, select **Revoke** beside it in **Settings**, or run this on the hub:

```sh
sudo quectop-hub revoke web1
```

The machine is disconnected and cannot connect again. The command also restarts the hub, so your other machines disconnect for a moment. Revoking in the dashboard does not affect them.

The hub keeps the machine's history. If you add the machine back under the same name, the history continues.

If the command ends with `service manager command failed`, the hub did not restart and the machine may still be connected. Restart the hub yourself, for example with `sudo systemctl restart quectop-hub`.

## Replace a device key

If a machine's key may have leaked, give the machine a new one:

1. Revoke the device on the hub, as shown above.
2. On the machine, stop the probe and move its old key and settings away:

	```sh
	sudo quectop down
	sudo mkdir -m 700 /root/quectop-old
	sudo mv /etc/quectop-managed/.keys /etc/quectop-managed/options /root/quectop-old/
	```

3. Add the device again on the hub, under the same name.
4. Run the new command on the machine. If you had changed any settings, add the same options again. You can find them in `/root/quectop-old/options`.
