# Install with Homebrew

> **Note:** The Homebrew packages are not published yet. Until then, [build quectop from source](macos.md#build).

## Install on a MacBook

1. Install the probe:

	```sh
	brew install toxdes/tap/quectop
	```

2. On your hub, run `sudo quectop-hub add macbook`. It prints a command.
3. Run that command on the MacBook without `sudo`, and add `--user` to the end:

	```sh
	echo qt2_… | quectop up --stdin --user
	```

quectop now starts whenever you sign in.

## Install the hub on an always-on Mac

1. Install the hub. This installs the probe too.

	```sh
	brew install toxdes/tap/quectop-hub
	```

2. Start the hub and add this Mac to it:

	```sh
	sudo quectop-hub up
	sudo quectop-hub add macbook --advertise 127.0.0.1
	```

3. Run the command that it prints.

To add more machines later, run `sudo quectop-hub add NAME --advertise HOST`, where `HOST` is an address that they can reach. See [Monitor another machine](monitor-another-machine.md).

## Upgrade

After `brew upgrade`, restart quectop to use the new version:

```sh
quectop down --user && quectop up --user
```

If you started it with `sudo`, use `sudo quectop down && sudo quectop up`. Do the same for `quectop-hub`.

## Uninstall

Run `down` for each program before you uninstall it:

```sh
quectop down --user
brew uninstall quectop
```

Your settings and history stay on the Mac. [Run quectop on macOS](macos.md#start-quectop) lists where they are.
