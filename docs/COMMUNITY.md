# Community firmware

Firmware for a community build can use nv_update to deliver updates the same way
NuVoxel's own devices do: from the build's own GitHub releases, checked against a
manifest, installed into the spare slot and rolled back if the new image does not
come up. NuVoxel never hosts the files.

## For a maker

1. Add the `nv_update` component to your firmware and point it at your releases:

   ```c
   nv_update_config_t cfg = {
       .release_base = "https://github.com/jane/spool-scale/releases",
       .image = "spool-scale-s3",
       .maker_pubkey_pem = MY_RELEASE_PUBKEY,   // optional; see below
       /* gate, status, prepare_restart, healthy: as in the README */
   };
   ```

2. Publish each release with `tools/nv-release`, naming your repository:

   ```sh
   nv-release make --out dist --name "Spool scale" --version 2026.12.10.001 \
     --repo jane/spool-scale --build image=spool-scale-s3,chip=ESP32-S3,ota=build/app.bin
   nv-release sign --key ~/my-release-key/private.pem dist     # optional
   nv-release verify --pubkey ~/my-release-key/public.pem --repo jane/spool-scale dist
   gh release create v2026.12.10.001 dist/*
   ```

3. In your repository's `nuvoxel.json`, list the firmware (board and release file)
   and, if you sign, your public key (`publicKey`). nuvoxel.com uses this to show the
   firmware on your build's page and in the browser installer.

Signing is optional. Without it your releases install and are labelled **Unsigned**.

## Keys

* Make a key with `nv-release keygen DIR`. Keep `private.pem` off GitHub and out of
  CI; build it into the firmware's public half only.
* Your key counts only for releases whose signed manifest names your repository
  (`nuvoxel.repo`). A signed manifest copied to another repository is **Unsigned**
  there.
* NuVoxel's key is never accepted for your repository, and yours is never accepted
  for NuVoxel's.
* nuvoxel.com remembers the first key it sees in a repository's `nuvoxel.json` and
  marks the build "key changed" if it later differs, until the change is confirmed.

## Labels

Devices, logs, nuvoxel.com and the installer say who signed a release, and nothing
more: **NuVoxel**, **Community, signed by owner/repo**, or **Unsigned**. A label
never blocks an install. Nothing is enforced in hardware, so owners can always
flash their own firmware.
