# Publish a release

You need Git, [uv](https://docs.astral.sh/uv/), and Docker Buildx with support for `linux/amd64` and `linux/arm64`.

1. Update the version in these places:

	- `VERSION`
	- `packaging/PKGBUILD`, `packaging/PKGBUILD.source`, `packaging/hub/PKGBUILD`, and `packaging/hub/PKGBUILD.source`
	- the [download example](install.md#other-distributions)
	- the [changelog](../../CHANGELOG.md)

2. [Check the packages](#check-the-packages), then merge the release PR into `main`.
3. Tag the merged commit with a signed tag, such as `v0.2.0`, and push the tag. Never reuse a tag.
4. The [release workflow](../../.github/workflows/release.yml) builds the programs and waits. Check the files and checksums it built, then approve the `ci-approval` deployment.

The workflow then signs the packages and publishes them to GitHub Releases, the download server, and the APT, RPM, Alpine, and AUR repositories. Older APT and RPM packages stay in the download bucket until their copies on GitHub are verified.

To test the workflow without publishing, run it by hand on `main`.

## Check the packages

Build and check the packages on your machine:

```sh
uvx yesb@0.3.3 check
make release-packages
uvx yesb@0.3.3 lint
(cd dist && sha256sum --check SHA256SUMS)
```

To install them from a local repository, run one of these commands and follow the instructions it prints:

```sh
uvx yesb@0.3.3 serve apt
uvx yesb@0.3.3 serve rpm
uvx yesb@0.3.3 serve apk
```

For Alpine, the packages must be signed. Create a temporary RSA key outside the repository, and set `APK_PRIVATE_KEY_FILE` to its path before you build.

Install only `quectop-hub`, and check that it brings in `quectop` too.

## Homebrew

The release workflow does not publish the Homebrew formulae yet. To create them, run this on a Mac from the tagged commit:

```sh
make -B release TARGET=darwin-arm64
make -B release TARGET=darwin-amd64
python3 packaging/homebrew/generate.py --output dist/Formula
```

1. Upload both `dist/quectop_VERSION_darwin-*.tar.gz` files to `https://packages.toxdes.com/releases`. If you host them elsewhere, pass that address to `generate.py` with `--base-url`.
2. Copy the files in `dist/Formula` to `Formula/` in `toxdes/homebrew-tap`.

The programs are not notarized by Apple, so macOS may block a copy that was downloaded with a browser.

## The Alpine signing key

The `APK_PRIVATE_KEY` secret in `ci-approval` holds the RSA key that signs the Alpine packages, as an unencrypted PEM file. All projects in the Toxdes Alpine repository share this key, so keep an encrypted backup.

The public key is at `https://packages.toxdes.com/alpine/toxdes.rsa.pub`.
