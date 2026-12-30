# Reduce storage writes

SD cards and other flash storage wear out as you write to them. quectop writes little by default, and you can reduce it further.

## Keep the latest readings in memory

Every 30 seconds, the probe replaces a file that holds the latest readings. You can move that file to a directory in RAM. Your history stays on disk.

1. Open the settings for the quectop service:

	```sh
	sudo systemctl edit quectop
	```

2. Add these lines, then save and close the file:

	```ini
	[Service]
	RuntimeDirectory=quectop
	```

	systemd now creates `/run/quectop` each time the probe starts. On most systems, `/run` is in RAM. To check, run `findmnt -no FSTYPE /run`, which should print `tmpfs`.

3. Tell the probe to use it:

	```sh
	sudo quectop set --live-dir /run/quectop
	```

## Write less often

To write the latest readings once a minute instead, run:

```sh
sudo quectop set --publish-ms 60000
```

The dashboard then updates once a minute too.

You can also reduce how much history the probe writes. These two options change the format of the history files, so choose them when you first set up a machine and add them to `quectop up`:

| Option | Effect |
| --- | --- |
| `--interval-ms 10000` | Takes a reading every 10 seconds instead of every 5. |
| `--points 500` | Keeps half as many points in each chart. |

On a machine that already has history, they need a new, empty `--data-dir`.
