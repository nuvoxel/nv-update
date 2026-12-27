# Publishing a release

These steps are the same for every NuVoxel firmware repository.

1. **Version.** Choose today's date version, for example `2026.12.10.001`, and set
   it as the firmware's `PROJECT_VER` (in `version.txt` or CMake).
2. **Build** every image the release ships. For each one you need the app binary
   and, for USB installs, a merged factory image. Make the factory image with
   `esptool.py merge_bin` or `idf.py merge-bin`.
3. **Make the manifest:**
   ```sh
   nv-release make --out dist --name "NuVoxel Panel" --version 2026.12.10.001 --repo nuvoxel/panel \
     --build image=nuvoxel-panel-ws43,chip=ESP32-P4,ota=build/app.bin,factory=build/merged.bin
   ```
4. **Sign it** on the maintainer's machine, then check the signature:
   ```sh
   nv-release sign --key ~/.nuvoxel/release-key/private.pem dist
   nv-release verify --pubkey keys/official.pem dist
   ```
   On a machine without the key file, sign with the copy in Key Vault instead.
   It goes straight to `nv-release` and is never written to disk:
   ```sh
   az keyvault secret show --vault-name <vault> --name <secret> --query value -o tsv \
     | nv-release sign --key /dev/stdin dist
   ```
   Never run the `az` command without the pipe: it prints the key.
5. **Publish** everything in `dist/` as the GitHub release tagged `v<version>`:
   ```sh
   gh release create v2026.12.10.001 dist/* --title 2026.12.10.001 --notes-file NOTES.md
   ```
6. **Check from outside:**
   ```sh
   curl -sL https://github.com/nuvoxel/<repo>/releases/latest/download/manifest.json | head
   ```

Drivers, such as the Control4 `.c4z` or a Home Assistant integration, go in the
same release with the same version number.

## The signing key

`nv-release keygen ~/.nuvoxel/release-key` creates the key pair once. The
private key stays on the maintainer's machine, with a copy in an Azure Key Vault
used only for firmware signing, which only the maintainer's account can read.
Don't give a server or a workflow access to that vault. The public key is
committed to each firmware repository and compiled in as `official_pubkey_pem`.

### Changing the key

A device trusts only the public key in the firmware it runs. It shows a release
signed with any other key as Unsigned, and installs it only after someone
confirms.

**While you still have the old key** (a planned change, or the key leaked):

1. Make a new pair in a new folder, and put its public key in each firmware
   repository in place of the old one.
2. Ship one release of each firmware with the new public key in it, **signed with
   the old key**. Devices install it as an official release and trust the new key
   from then on.
3. Sign every later release with the new key. Leave time before the first one: a
   device that skipped the release in step 2 shows later ones as Unsigned.

If the key leaked, do this at once. Whoever has it can sign releases that devices
accept as official until those devices have installed the release in step 2.

**If every copy is lost,** no release can be signed for the devices already out.
Make a new pair, put its public key in the firmware, and sign with the new key.
Devices show that release as Unsigned and don't install it by themselves: each
owner has to confirm it once, or install it over USB. After that, releases signed
with the new key are official on that device again. Say so in the release notes.
