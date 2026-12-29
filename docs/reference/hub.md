# quectop-hub reference

`quectop-hub` receives probe streams and keeps its data directory as a static website. The site holds the dashboard, a host index, and a copy of each host's files. Any static web server can serve the directory, or the hub can serve it with `--http`.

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

Managed `up` listens on `[::]:7070` for authenticated probes, which also accepts IPv4. On a kernel without IPv6 it listens on `0.0.0.0:7070`. It serves HTTP on `127.0.0.1:7080`. Use `--http off` to disable HTTP and clear CORS. The system data directory defaults to `/var/lib/quectop-hub-managed/site`. Use an absolute path for custom managed storage. See [service management](../how-to/run-at-boot.md).

`add` prints a command containing a single-use `qt2_HOST:PORT/NAME/HEX` token. It expires after 10 minutes. Revoke an expired invitation before adding the same name again. The first addition prompts for the advertised address unless supplied. `--quiet` prints only the credential and requires a supplied or saved address. Duplicate names fail. `revoke` removes the key and restarts a running hub to close all sessions. Other probes reconnect. Historical data remains.

## Foreground options and defaults

| Option | Default | Description |
| --- | --- | --- |
| `--probes IP:PORT` | `127.0.0.1:7070` | Address for probe streams. Write IPv6 in brackets, such as `[::]:7070`, which also accepts IPv4. |
| `--http IP:PORT` | off | Also serve the data directory over HTTP. See [Built-in HTTP server](#built-in-http-server). |
| `--cors ORIGIN` | off | In foreground mode, send `Access-Control-Allow-Origin: ORIGIN` on `--http` responses. `ORIGIN` is one origin, such as `https://example.com`, or `*`. Requires `--http`. |
| `--keys FILE` | `$HOME/.config/quectop-hub/keys` | Device keys file. See [Keys file](#keys-file). |
| `--data-dir DIR` | `$HOME/.local/state/quectop-hub` | Data directory. Created with missing parents. |
| `--version`, `-v` | | Print `quectop-hub 0.2.0` and exit. |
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

Use `up --keys /absolute/path` for a one-time import of a private foreground keys file. Managed enrollment rejects malformed lines, zero keys and duplicate names. Managed services always require a registry, including on loopback.

### Foreground access rules

The keys file decides which devices may connect:

| Keys file | Who may connect |
| --- | --- |
| Exists | Only listed devices, with their keys. |
| Missing, `--probes` on `127.0.0.0/8` or `::1` | Any probe that uses the all-zero key. The stream is encrypted, but not authenticated. |
| Missing, `--probes` elsewhere | The hub does not start. |

The hub refuses a keys file that other users can read. Fix it with `chmod 600 FILE`. Rejected devices are logged to stderr.

## Data directory

The data directory is the web root.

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

The managed hub denies dashboard access until you run `quectop-hub admin enable`. Each admin command restarts a running hub and briefly disconnects probes. `rotate` and `disable` also sign out all admins.

| Admin command | Effect |
| --- | --- |
| `enable` | Print a new 256-bit admin key once. Restore any previous viewer setting. |
| `rotate` | Replace a lost or compromised key. This is the only way to change the key. |
| `private` | Require sign-in. Keep the existing viewer password, if any. |
| `disable` | Invalidate the key and block dashboard access. Probe collection continues. |

Sign in with the admin key and open **Settings**. Under **Viewer access**, select **Set password** to share monitoring data and boards. Only admins can edit shared boards or manage devices.

| Viewer access | Who can view the dashboard |
| --- | --- |
| Off | Admins only. Select **Turn off** to return to this setting. |
| Password | Admins and anyone with the viewer password. |
| Open | Anyone who can reach the hub. Select **Sign in** for admin access. |

Saving an empty password opens public access. A malicious website opened by someone who can reach an Open hub can then read the monitoring data, even on a private network. Set a password to prevent this. The dashboard trims spaces at both ends and warns if the password has fewer than 12 characters. Use up to 128 printable ASCII characters. The prefix `qtadmin_` is reserved.

Session cookies last up to 400 days and survive hub restarts. **Sign out** clears the cookie in this browser. Changing the password or turning off viewer access signs out all viewers.

The hub stores the admin key digest in `.admin` and a salted Argon2id verifier or `open` in `.devices/.viewer`. It derives cookies from the verifiers and keeps no session list.

## Built-in HTTP server

`--http` starts a minimal static file server for the data directory.

| Property | Behavior |
| --- | --- |
| Methods | `GET` and `HEAD` for files. The managed hub also accepts same-origin `POST` requests for sessions, boards, and devices. |
| Connections | One response for each connection, after which the server closes the connection. The request must arrive within 10 s. |
| Security | Managed access controls apply only to the built-in managed server. Foreground mode has no login. Both modes need a proxy for remote HTTPS. See [Serve the dashboard with nginx](../how-to/serve-dashboard-with-nginx.md). |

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
