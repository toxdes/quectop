# quectop-hub reference

`quectop-hub` collects history from your probes and serves the dashboard.

## Synopsis

```sh
quectop-hub [status] [--user]
quectop-hub up [options] [--advertise HOST[:PORT]] [--user] [--quiet]
quectop-hub set [options] [--advertise HOST[:PORT]] [--user] [--quiet]
quectop-hub add NAME [--advertise HOST[:PORT]] [--user] [--quiet]
quectop-hub revoke NAME [--user] [--quiet]
quectop-hub admin enable|rotate|disable|private [--user]
quectop-hub down [--user] [--quiet]
quectop-hub run [options]
```

| Command | Description |
| --- | --- |
| `status` | Show the service state, the settings, and each device's connection. This is the default. |
| `up` | Start the hub now and at every boot. |
| `set` | Change saved options. Restarts the hub if it is running. |
| `add NAME` | Add a device and print the command that connects it. |
| `revoke NAME` | Remove a device's key and disconnect it. Its history stays. |
| `admin` | Control access to the dashboard. See [Managed dashboard access](#managed-dashboard-access). |
| `down` | Stop the hub and keep it from starting at boot. Settings, keys, and history stay. |
| `run` | Run in the foreground, with only the options on the command line. |

`--user` manages a service that runs as you instead of a system service. See [Run quectop at boot](../how-to/run-at-boot.md) for accounts and file locations.

### Defaults with `up`

- Probes connect on `[::]:7070`, over IPv4 or IPv6. Without IPv6 in the kernel, the hub uses `0.0.0.0:7070`.
- The dashboard is on `127.0.0.1:7080`. `--http off` turns it off, and also clears `--cors`.
- Data is in `/var/lib/quectop-hub-managed/site`. A custom `--data-dir` must be a full path.
- `--keys FILE` imports an existing keys file once, the first time.

### Adding devices

- The token that `add` prints works once and expires after 10 minutes. If it expires, revoke the device and add it again.
- `--advertise` sets the hub address that the token contains. Without it, `add` uses the saved address, or asks for one the first time. In the dashboard, the address field starts with the saved address. Without one, the hub can detect only an IPv4 address.
- `--quiet` prints only the token, for use in scripts. It needs a saved address or `--advertise`.
- A name can be used once. Revoke the old device to use its name again.
- `revoke` restarts a running hub, so all probes reconnect.

## Options

The defaults are for `run`.

| Option | Default | Description |
| --- | --- | --- |
| `--probes IP:PORT` | `127.0.0.1:7070` | Address that probes connect to. Write IPv6 in brackets, such as `[::]:7070`, which also accepts IPv4. |
| `--http IP:PORT` | off | Address of the dashboard. See [Built-in HTTP server](#built-in-http-server). |
| `--cors ORIGIN` | off | Let pages from `ORIGIN` read the data, when the hub runs in the foreground. `ORIGIN` is one origin, such as `https://example.com`, or `*`. Requires `--http`. |
| `--keys FILE` | `$HOME/.config/quectop-hub/keys` | Device keys file. See [Keys file](#keys-file). |
| `--data-dir DIR` | `$HOME/.local/state/quectop-hub` | Where to store history. Created if missing. |
| `--version`, `-v` | | Print the version and exit. |
| `--help` | | Print usage and exit. |

### Exit errors

At startup, the hub exits with status 1 in these cases:

- An option is unknown or has a bad value.
- Another hub holds the lock on the data directory.
- `--probes` listens outside loopback and the keys file does not exist.
- Other users can read the keys file.

## Keys file

The keys file holds one device per line:

```text
NAME HEX
```

- `NAME` is 1–64 characters of `[A-Za-z0-9_.-]`, and does not start with a dot. It becomes the host ID.
- `HEX` is 64 hex digits: a 256-bit key, used as the Noise pre-shared key.
- A `#` starts a comment. Malformed lines are ignored.

The hub reads the file again on every new connection. An added line works for the next connection, and a deleted line stops the next connection from that device. You do not need to restart the hub.

When you import a keys file with `up --keys`, it can hold up to 64 devices. The import fails if the file has malformed lines, zero keys, or duplicate names. The file must have mode `0600` and must not be a link.

### Who can connect

A hub started with `up` accepts only the devices you added. With `run`, the keys file decides:

| Keys file | Who may connect |
| --- | --- |
| Exists | Only listed devices, with their keys. |
| Missing, `--probes` on `127.0.0.0/8` or `::1` | Any probe that uses the all-zero key. The stream is encrypted, but not authenticated. |
| Missing, `--probes` elsewhere | The hub does not start. |

The hub refuses a keys file that other users can read. Fix it with `chmod 600 FILE`. Rejected devices are logged to stderr.

## Data directory

The data directory is a static website, so any web server can serve it. A web server that does so directly skips the hub's sign-in.

| Path | Contents |
| --- | --- |
| `index.html`, `style.css`, `app.js` | The dashboard. The hub installs them at startup when their revision changes. |
| `hosts.txt` | One line for each host: `ID`, a tab, `1` or `0` for connected, a tab, the host name, a tab, and the decimal [metric mask](#metric-mask). |
| `h/ID/` | One host's replica: `1h.v2.bin`, `1d.v2.bin`, `7d.v2.bin`, `30d.v2.bin`, `90d.v2.bin`, `180d.v2.bin`, `365d.v2.bin`, `live.v2.bin`, and `disks.v2.bin`. |
| `.*` | Temporary files and the asset revision marker. Do not serve them. |

### Writes

- The hub replaces snapshots and `hosts.txt` atomically.
- It writes history buckets in place, and the dashboard checks each bucket's checksum.
- At startup, `hosts.txt` lists hosts from earlier runs as offline until their probes connect again.
- At startup, the hub converts each replica's version 1 files. See [Convert version 1 history](data-formats.md#convert-version-1-history).

### Metric mask

The hub derives the mask from validated snapshots, so the dashboard shows only what each device reports. From bit 0 to 15, the flags are iowait, CPU pressure, memory pressure, I/O pressure, live data, swap, temperature, frequency, network, services, disk capacity, steal, OOM kills, disk I/O, swap activity, and disk busy share. The hub remembers sensor readings across gaps and relearns them after a reconnect. It accepts older indexes without the mask.

### Asset revision

The revision is the first 16 hex characters of a SHA-256 hash. The hash covers each asset's name, its byte length (little-endian), and its bytes, in the order CSS, JavaScript, HTML. It detects changed assets and is not a signature.

## Managed dashboard access

When you start the hub with `up`, nobody can open the dashboard until you run `quectop-hub admin enable`. Each admin command restarts a running hub, so probes disconnect for a moment. `rotate` and `disable` also sign out all admins.

| Admin command | Effect |
| --- | --- |
| `enable` | Print a new admin key, once. A viewer password that you set before works again. |
| `rotate` | Replace a lost or leaked admin key. |
| `private` | Require sign-in. Keep the existing viewer password, if any. |
| `disable` | Turn off the dashboard. The admin key stops working. The hub keeps collecting data. |

Sign in with the admin key and open **Settings**. Under **Viewer access**, select **Set password** to let other people see the dashboard. Only admins can edit shared boards or manage devices.

| Viewer access | Who can view the dashboard |
| --- | --- |
| Off | Admins only. Select **Turn off** to return to this setting. |
| Password | Admins and anyone with the viewer password. |
| Open | Anyone who can reach the hub. Select **Sign in** for admin access. |

> **Warning:** An empty password opens the dashboard to everyone who can reach the hub. Even on a private network, a malicious website can then read your monitoring data through the browser of anyone on that network.

A password can have up to 128 printable ASCII characters, and cannot start with `qtadmin_`. Spaces at both ends are removed. Use at least 12 characters.

You stay signed in for up to 400 days, even if the hub restarts. **Sign out** signs out this browser only. Changing the password or turning off viewer access signs out all viewers.

The hub stores the admin key digest in `.admin` and a salted Argon2id verifier or `open` in `.devices/.viewer`. It derives cookies from these and keeps no list of sessions. If you change the log format of a proxy, don't log cookies or the `X-Quectop-Key` header.

## Built-in HTTP server

`--http` serves the dashboard and the files in the data directory.

| Property | Behavior |
| --- | --- |
| Methods | `GET` and `HEAD` for files. The managed hub also accepts same-origin `POST` requests for sessions, boards, and devices. |
| Connections | One response for each connection, after which the server closes the connection. The request must arrive within 10 s. |
| Sign-in | Required when the hub was started with `up`. There is none with `run`. |
| HTTPS | Not supported. Use a proxy, as in [Serve the dashboard with nginx](../how-to/serve-dashboard-with-nginx.md). |

The server maps these paths to files.

| URL path | File |
| --- | --- |
| `/` | `index.html` |
| `/NAME.EXT` | A top-level file |
| `/h/ID/NAME.EXT` | A host file |

Each path segment is `[A-Za-z0-9_.-]` and does not start with a dot. The server does not follow symbolic links. The query string is ignored.

The managed hub sends `Cache-Control: no-store`. The foreground server sends `Cache-Control: no-cache`. File responses also carry these headers:

```text
X-Content-Type-Options: nosniff
Content-Security-Policy: default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'
Referrer-Policy: no-referrer
Connection: close
```

| Extension | `Content-Type` |
| --- | --- |
| `.html` | `text/html; charset=utf-8` |
| `.css` | `text/css; charset=utf-8` |
| `.js` | `text/javascript; charset=utf-8` |
| `.txt` | `text/plain; charset=utf-8` |
| any other | `application/octet-stream` |

## Limits

| Resource | Limit |
| --- | --- |
| Hosts | 64 |
| Probe connections at once | 64 |
| HTTP connections at once | 32 |
| Time from connect to the first decrypted frame | 10 s |
| Time without a frame before a connected device is marked offline | 3 × the device's `--publish-ms` + 60 s |
| History ring file | 256 MiB, up to 1.75 GiB for the seven files of one device |

A new stream for a host replaces that host's previous stream.

## Dashboard

Reload open dashboards after a hub upgrade. See [Data loading](dashboard.md#data-loading) for polling and [Views](dashboard.md#views) for device and board URLs.
