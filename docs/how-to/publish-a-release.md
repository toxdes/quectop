# Publish a release

Use Docker Buildx with Linux amd64 and arm64 support, Git and uv.

1. Update `VERSION`, both stable AUR recipes, the [download example](install.md#direct-download) and [the changelog](../../CHANGELOG.md).
2. Run the local checks below and merge the release PR into `main`.
3. Push the matching signed `vX.Y.Z` tag on the merged commit. Never reuse an existing tag.
4. Review the binaries and checksums in the workflow artifact. Approve the `ci-approval` deployment to package, sign, verify and publish the release.

The [release workflow](../../.github/workflows/release.yml) publishes both packages
to GitHub Releases, the download bucket, APT, RPM, Alpine, and AUR. A manual run on
`main` validates unsigned packages without publishing. APT and RPM retain older
versions in the bucket until the GitHub backfill is verified.

## Local checks

```sh
uvx yesb@0.3.3 check
make release-packages
uvx yesb@0.3.3 lint
(cd dist && sha256sum --check SHA256SUMS)
```

`make release-binaries` builds the probe and hub together for each architecture.
`make release-packages` also packages those binaries using `Dockerfile.package`.
To test signed APKs, set `APK_PRIVATE_KEY_FILE` to the path of a temporary RSA private key before building. Keep the key outside the checkout. Run `uvx yesb@0.3.3 serve apk` and follow the printed instructions. Install `quectop-hub` alone to verify that Alpine also installs `quectop`.

For local install tests run `uvx yesb@0.3.3 serve apt` or `uvx yesb@0.3.3 serve rpm`.

## Sign Alpine releases

The `APK_PRIVATE_KEY` secret in `ci-approval` holds the repository's unencrypted RSA private key in PEM format. All projects in the Toxdes Alpine repository use the same key. Keep an encrypted backup.

The protected workflow signs both packages and the repository index. It publishes the APKs to GitHub Releases and the [Alpine repository](install.md#alpine-linux). The repository serves the public key at `https://packages.toxdes.com/alpine/toxdes.rsa.pub`. Manual validation runs need no signing key.
