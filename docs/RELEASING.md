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
4. **Sign it** on the maintainer's machine, with the key kept offline:
   ```sh
   nv-release sign --key ~/.nuvoxel/release-key/private.pem dist
   nv-release verify --pubkey keys/official.pem dist
   ```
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
private key stays on the maintainer's machine, with a backup kept offline. The
public key is committed to each firmware repository and compiled in as
`official_pubkey_pem`.

If the key is lost, generate a new pair and ship one release signed with the old
key that carries the new public key. Devices that skip that release still install
later ones, but they show them as unofficial and ask for confirmation.
