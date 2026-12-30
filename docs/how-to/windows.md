# Build and test on Windows

The experimental Windows probe and hub use the same version, protocol and history files as Linux. Any hub can serve probes from every platform.

The binaries need 64-bit Windows 10 or later on x86-64. They are unsigned, so SmartScreen or antivirus software may question them.

## Build

Windows binaries are cross-compiled on Linux with GCC and MinGW-w64 13 or later, Bun and Python 3:

```sh
make CC=x86_64-w64-mingw32-gcc release
```

The archive is `dist/quectop_VERSION_windows-amd64.zip`. To build just the probe, run `make CC=x86_64-w64-mingw32-gcc quectop.exe`.

On the Windows machine, with Python 3 installed, run the check from the repository root:

```powershell
python test\windows.py C:\path\to\binaries --services EventLog,Spooler
```

It uses a temporary directory and loopback networking.

Add `--managed` to test the service commands too. In an administrator terminal it installs and removes the real services, so use a machine without quectop. Otherwise it tests `--user`.

## Start the services

The commands match Linux. Copy the programs to a folder in Program Files on the system drive, where other accounts cannot replace them. In an administrator terminal, without `sudo`, run

```powershell
mkdir "$env:ProgramFiles\quectop"
copy quectop.exe, quectop-hub.exe "$env:ProgramFiles\quectop"
cd "$env:ProgramFiles\quectop"
.\quectop-hub.exe up
.\quectop-hub.exe add desktop
```

On the probe, run the printed command in PowerShell without `sudo`, such as `echo qt2_… | .\quectop.exe up --stdin`. [Monitor another machine](monitor-another-machine.md) covers tokens, the dashboard and revocation. [Run at boot](run-at-boot.md#lifecycle) covers `status`, `set` and `down`.

`up` registers a Windows service that starts at boot, restarts after a failure and runs as its own unprivileged account. `down` removes the service. Settings, keys and data stay.

| Program | Account | Settings, credentials and data |
| --- | --- | --- |
| Probe | `NT SERVICE\quectop` | `C:\ProgramData\quectop-managed` |
| Hub | `NT SERVICE\quectop-hub` | `C:\ProgramData\quectop-hub-managed` |

Errors appear in Event Viewer under **Windows Logs > Application**. Windows Firewall blocks remote probes until you allow them on the hub:

```powershell
New-NetFirewallRule -DisplayName quectop-hub -Direction Inbound -Protocol TCP -LocalPort 7070 -Action Allow
```

With `--user`, from a normal terminal, each program runs as you and starts when you sign in. Nothing restarts it after a failure until then, and signing out can lose the last minute of samples. Settings and data live under `%LOCALAPPDATA%\quectop\managed` and `%LOCALAPPDATA%\quectop-hub\managed`.

Run `down` before replacing a program, because Windows locks running files.

## Run in the foreground

In separate terminals, run

```powershell
.\quectop-hub.exe run --http 127.0.0.1:7080
.\quectop.exe run --hub 127.0.0.1:7070
```

Open <http://127.0.0.1:7080/>. CPU and network rates need a second sample. The default publication period is 30 seconds.

Data goes to `%LOCALAPPDATA%\quectop\data` and `%LOCALAPPDATA%\quectop-hub\data`. The hub keeps device keys in `%LOCALAPPDATA%\quectop-hub\keys`. Without a key, the computer name serves as the loopback device ID. A key file must be closed to accounts other than its owner, SYSTEM and Administrators.

## Measurements

- CPU busy, user and system shares cover every processor group.
- Each frequency series is the nominal clock times **% Processor Performance**, averaged over the interval. It can exceed the nominal clock. A core that stayed idle leaves a gap.
- Used RAM is physical memory minus available pages. Swap is the used share of all page files.
- Network rates cover adapters with a physical connector. Use `--interface "Ethernet 2"` for one adapter. Names longer than 15 bytes are shortened. When the adapters change, the probe [converts its history](../reference/data-formats.md#convert-to-new-devices) at startup.
- Disk I/O, busy share and latency cover physical disks without removable media, except mounted disk images. The name `disk0` is Disk 0 in Task Manager. Use `--drive disk2` to select another disk.
- Disk capacity covers fixed drives with a letter. Use `--disk E:\` for a removable drive or a volume mounted in a folder.

Not available: temperature, pressure stalls, I/O wait, steal, OOM kills and swap activity. Windows exposes core temperatures only to kernel drivers, and counts page file reads together with other file reads.

## Monitor services

Use service names, not display names:

```powershell
.\quectop.exe set --services "EventLog,Spooler"
```

RSS, private memory and CPU use add up the service's process and its descendants. A child process that has exited no longer counts. Services that share one `svchost.exe` each report the whole process. Uptime is the age of the service's process.

## Limits

- Hub names resolve through the hosts file and the configured IPv4 DNS servers, for both IPv4 and IPv6 addresses. VPN name rules, mDNS and NetBIOS names do not apply.
- A program that opens a snapshot without sharing deletion delays its replacement until the next publication.
- The hub needs a data directory on NTFS or another volume that reports exact name case.
