# Run quectop on Windows

quectop runs on 64-bit Windows 10 or later, on x86-64. Windows support is experimental. A Windows machine can connect to a hub on any platform, and a hub on Windows can monitor any machine.

## Build

There is no ready-made download for Windows yet. You build the programs on Linux with GCC and MinGW-w64 13 or later, [Bun](https://bun.sh) and Python 3:

```sh
make CC=x86_64-w64-mingw32-gcc release
```

This creates `dist/quectop_VERSION_windows-amd64.zip`. Copy it to the Windows machine and extract it.

The programs are not signed, so Windows SmartScreen or your antivirus may warn you about them.

## Start quectop

1. Open PowerShell as administrator in the folder with the extracted programs, and copy them to `Program Files`. Other users cannot change files there.

	```powershell
	mkdir "$env:ProgramFiles\quectop"
	copy quectop.exe, quectop-hub.exe "$env:ProgramFiles\quectop"
	cd "$env:ProgramFiles\quectop"
	```

2. Add this machine to your hub. If the hub runs on another machine, run `quectop-hub add desktop` there. To run the hub on this machine, start it first:

	```powershell
	.\quectop-hub.exe up
	.\quectop-hub.exe add desktop
	```

3. Run the command that the hub prints, without `sudo` and with `.\quectop.exe`:

	```powershell
	echo qt2_… | .\quectop.exe up --stdin
	```

quectop is now a Windows service. It starts with Windows and restarts if it fails.

If other machines connect to a hub on this machine, allow them through Windows Firewall:

```powershell
New-NetFirewallRule -DisplayName quectop-hub -Direction Inbound -Protocol TCP -LocalPort 7070 -Action Allow
```

### Without administrator rights

Add `--user` to each command and use a normal PowerShell window. quectop then runs as you and starts when you sign in. If it fails, it stays stopped until you sign in again. When you sign out, you can lose the last minute of readings.

## Manage quectop

`status`, `set`, `up` and `down` work [as they do on Linux](run-at-boot.md#manage-the-service), without `sudo`.

| | Service | With `--user` |
| --- | --- | --- |
| Settings, keys and history | `C:\ProgramData\quectop-managed` | `%LOCALAPPDATA%\quectop\managed` |
| Account | `NT SERVICE\quectop` | Yours |

For the hub, replace `quectop` with `quectop-hub`.

Errors from the service are in Event Viewer, under **Windows Logs > Application**.

To install a new version, run `down`, replace the programs, and run `up`. Windows cannot replace a program while it is running.

## Track Windows services

To see the state, memory and CPU use of Windows services, list them with `--services`. Use the service name, not the display name:

```powershell
.\quectop.exe set --services "EventLog,Spooler"
```

## What is different on Windows

- quectop cannot read temperatures on Windows.
- Windows does not report pressure, I/O wait, steal, out-of-memory kills or swap activity. The dashboard hides those charts.
- The probe finds the hub through DNS over IPv4 or the hosts file. Local names such as `hub.local`, and names that only your VPN knows, do not work. Use an IP address instead.
- The hub's data must be on an NTFS drive.

For how each value is measured, see [Metrics on macOS and Windows](../reference/macos-windows.md).

## Uninstall

1. Remove the services. Skip the second command if this machine has no hub.

	```powershell
	.\quectop.exe down
	.\quectop-hub.exe down
	```

2. Delete the programs, settings and history:

	```powershell
	cd \
	Remove-Item -Recurse "$env:ProgramFiles\quectop", "$env:ProgramData\quectop-managed"
	```

	For the hub, also delete `$env:ProgramData\quectop-hub-managed`.
