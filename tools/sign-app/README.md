# Signing Sentinel app images

`sign_app.py` appends a signature to an ESP-IDF app image, and `action.yml` does it in a GitHub
Actions release workflow. The Sentinel launcher checks the signature when it installs the app:
an image signed with a key it trusts for apps is shown as signed by Sentinel, and one that was
changed after signing is not installed without a question. Unsigned apps install as before.

The signature is a 132-byte trailer after the image, the same format the launcher uses for its
own updates (layout in the header of `sign_app.py`). The launcher measures an image from its
headers and never writes the trailer to flash, so a signed image also installs on a launcher
that knows nothing of signatures. Only a bare app image (the build's `<project>.bin`) can be
signed: a merged "flash at 0x0" image cannot carry the trailer where the launcher looks for it.

The script needs only Python 3 and the `openssl` command.

## In a release workflow

After the build, before the checksums are computed:

```yaml
      - name: Sign the app image (when the app signing key is set)
        uses: joshuawowk/sentinel-components/tools/sign-app@<commit>
        with:
          images: build/<project>.bin
          key: ${{ secrets.SENTINEL_APP_SIGNING_KEY_PEM }}
```

Pin a full commit SHA. Without the secret the step warns and leaves the image unsigned; with
`require: true` it fails instead. The outputs are `signed` (`true` or `false`) and `key-id`.
The key is written to a file only the runner's user can read, and removed when the step ends.

The build must not change the image after this step. Compute `SHA256SUMS` after it, so the
published checksum is the signed file's.

## By hand

```sh
python3 tools/sign-app/sign_app.py sign build/app.bin --key app-signing-key.pem
python3 tools/sign-app/sign_app.py verify build/app.bin --public app-signing.pub.pem
python3 tools/sign-app/sign_app.py keyid --public app-signing.pub.pem
python3 tools/sign-app/sign_app.py selftest
```

`verify` exits 0 for a valid signature, 1 for a wrong key, a changed image or a bad signature,
and 2 for an unsigned image. Signing again replaces the earlier signature.

## Keys

An app signing key is an ECDSA P-256 key pair. The private key is kept out of every repository:
in a release workflow it comes from a repository secret. The public halves the launcher trusts
for apps are built into the launcher, separately from the keys it trusts for its own updates, so
an app signing key can never sign a launcher update.
