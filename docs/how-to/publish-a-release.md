# Publish a release

Use Docker Buildx with Linux amd64 and arm64 support, Git and uv.

1. Update `VERSION`, both stable AUR recipes and [the changelog](../../CHANGELOG.md).
2. Run the local checks below and merge the release PR into `main`.
3. Push the matching signed `vX.Y.Z` tag on the merged commit. Never reuse an existing tag.
4. Review the binaries and checksums in the workflow artifact. Approve the `ci-approval` deployment to package, sign, verify and publish the release.

The [release workflow](../../.github/workflows/release.yml) publishes both packages
to GitHub Releases, the download bucket, APT, RPM, Alpine, and AUR. A manual run on
`main` validates unsigned packages without publishing. APT and RPM retain older
versions in the bucket until the GitHub backfill is verified.

## Local checks

```sh
uvx yesb@0.3.2 check
make release-packages
uvx yesb@0.3.2 lint
(cd dist && sha256sum --check SHA256SUMS)
```

`make release-binaries` builds the probe and hub together for each architecture.
`make release-packages` also packages those binaries using `Dockerfile.package`.
To test signed APKs, set `APK_PRIVATE_KEY_FILE` to the path of a temporary RSA private key before building. Keep the key outside the checkout. Run `uvx yesb@0.3.2 serve apk` and follow the printed instructions. Install `quectop-hub` alone to verify that Alpine also installs `quectop`.

For local install tests run `uvx yesb@0.3.2 serve apt` or `uvx yesb@0.3.2 serve rpm`.

## Sign Alpine releases

Before the first Alpine release, set `APK_PRIVATE_KEY` in `ci-approval` to the repository's unencrypted RSA private key in PEM format. All projects in the Toxdes Alpine repository use the same key. Keep an encrypted backup.

The protected workflow signs both packages and the repository index. It publishes the APKs to GitHub Releases and the [Alpine repository](run-at-boot.md#install-quectop-on-alpine). The repository serves the public key at `https://packages.toxdes.com/alpine/toxdes.rsa.pub`. Manual validation runs need no signing key.

## Package names

| AUR package | What it installs |
| --- | --- |
| `quectop`, `quectop-hub` | Builds the tagged release from source |
| `quectop-bin`, `quectop-hub-bin` | Installs the prebuilt release |
| `quectop-git`, `quectop-hub-git` | Builds the current `main` branch |

For APT and RPM, install `quectop` on machines you want to monitor. Install `quectop-hub` on the dashboard machine. The package manager installs `quectop` as a dependency. On the AUR, any probe variant satisfies the hub dependency. For example, `yay -S quectop-bin quectop-hub-bin` installs both prebuilts.

For direct downloads, use the `quectop_VERSION_linux_ARCH.tar.gz` archive on probe machines. Version 0.1.0 uses the older name without `linux_`. Download both archives on a machine that runs both programs. Extract the archives and install the binaries from `usr/bin` in the extracted directory. See [Run quectop at boot](run-at-boot.md) to configure the services.
