# Monitor another machine

Install the [service packages](run-at-boot.md). Run the following commands with administrative privileges on the indicated machines.

## On the hub

```sh
sudo quectop-hub up
sudo quectop-hub add web1
```

The first `add` asks for the hub address as reachable from the probe. Enter a hostname, an IPv4 address, or an IPv6 address in brackets, such as `[2001:db8::1]`, optionally with a port. The hub remembers it for later devices. To skip the question, supply `--advertise hub.example.com:7070` to `up` or `add`. Changing the advertised address affects future credentials. Existing probes can use `quectop set --hub HOST:PORT`.

The managed listener defaults to `[::]:7070`, which accepts IPv4 and IPv6. Restrict inbound TCP 7070 to the machines or network you expect. The CLI leaves firewall rules alone. New hubs start with an empty allowlist. The managed dashboard on `127.0.0.1:7080` blocks access until you enable it. Use [nginx](serve-dashboard-with-nginx.md) for remote access or disable it with `sudo quectop-hub set --http off`.

## Register a device in the dashboard

If you already ran `quectop-hub add`, use that credential on the probe. Register each device once.

1. After `quectop-hub up`, run `sudo quectop-hub admin enable` once. Save the printed `qtadmin_` key in a password manager.
2. Open the hub through [HTTPS](serve-dashboard-with-nginx.md) or at `http://localhost:7080/` on the hub. Sign in with the admin key.
3. Open **Settings** and select **Add device**. Enter a unique **Device name**, such as `web1`. Under **Hub address the device connects to**, enter the hub's address as the probe reaches it, including the port. This is not the device's own address.
4. Select **Create command**, then **Copy** in the command box. Run it on the probe before the time shown. If the browser blocks copying, copy the selected text manually.
5. Wait for **Connected**, then select **Open dashboard** or **Done**. Select **Sign out** when you finish.

To remove access, select the device card and select **Revoke**. The hub disconnects that probe immediately and retains its history. Other probes stay connected. Reusing the ID associates the new credential with the same history.

## On the probe

Run the command from the dashboard or `quectop-hub add` within 10 minutes. Omit `sudo` when logged in as root.

```sh
sudo quectop up --token qt2_…
```

Anyone with the token can claim the device first. Command arguments may appear in shell history, process listings and audit logs. To avoid this, run `sudo quectop up` and paste only the token at the hidden prompt. For automation, send the output of `quectop-hub add web1 --quiet` through a trusted pipe to `quectop up --stdin`.

The probe generates its own permanent key. If enrollment is interrupted, retry the same command on that probe. For a pending device, select its card and select **New token**, then **Replace token**. The previous command stops working immediately.

## Check the connection

Run `sudo quectop status` on the probe and `sudo quectop-hub status` on the hub. Check the advertised hostname, firewall and port if the probe stays disconnected.

## Revoke a device

Run `sudo quectop-hub revoke web1`. Revocation removes the key and restarts a running hub to close existing sessions. Other probes reconnect automatically. History remains available. If restart fails, stop or restart the hub before relying on disconnection.

To replace a compromised credential, stop the probe with `down`, move its managed `.keys` and `options` together into private backup storage, then add the device again and run `up` with the original data and sampling options. Keep the same name only for the same device.
