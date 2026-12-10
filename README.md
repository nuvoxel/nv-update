# nv_update

One firmware updater for every NuVoxel ESP32 device. It's an ESP-IDF component
(also usable from Arduino-ESP32), licensed under Apache-2.0.

* **Releases come from GitHub, not a NuVoxel server.** A device reads its repository's
  [release manifest](docs/MANIFEST.md) and installs the build for its own image.
  It keeps working for owners who never sign up to anything.
* **Safe to install.** Before anything is erased, the image header is checked
  (chip, project, app descriptor). The image is written to the spare OTA slot and
  must match the manifest's sha256. Every 64 KiB the updater checks that the device
  is still idle.
* **Restarts only when idle.** A device attached to a machine never restarts
  during a job. Your gate callback decides what idle means.
* **Rollback.** On its first boot a new image has to report healthy, or the
  previous image comes back.
* **Official builds are signed, owners stay free.** A device reports whether a
  release is signed by NuVoxel. Unsigned builds install after a confirmation.
  There is no secure boot and nothing is burned into eFuses.
* **Push and pull share one writer.** A local HTTP upload, a USB host or a
  desktop app streams through `nv_update_begin/write/finish`. Pulls from GitHub
  go through `nv_update_check/install`.

## Use

```c
#include "nv_update.h"

nv_update_config_t cfg = {
    .release_base = "https://github.com/nuvoxel/panel/releases",
    .image = "nuvoxel-panel-ws43",
    .official_pubkey_pem = NUVOXEL_RELEASE_PUBKEY,
    .gate = my_gate,              // NULL when idle, else a reason code
    .status = my_status,          // progress for a screen or log
    .prepare_restart = my_close,  // close sockets before esp_restart()
    .healthy = my_healthy,        // first boot of a new image: am I working?
};
nv_update_init(&cfg);

// later, on a task with ~8 KB stack:
nv_release_t rel; nv_update_err_t err;
if (nv_update_check(NULL, &rel, &err) && rel.newer)
    nv_update_install(&rel, /*allow_unofficial=*/false, &err);
```

A community build uses `maker_pubkey_pem` (its maker's key) in place of, or as
well as, NuVoxel's. Releases are labelled **NuVoxel**, **Community, signed by
owner/repo** or **Unsigned** (`rel.label`), and the label never blocks an install.
See [docs/COMMUNITY.md](docs/COMMUNITY.md).

You need `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` and a partition table with two
OTA slots. See [`examples/basic`](examples/basic).

**ESP-IDF:** add this directory to `EXTRA_COMPONENT_DIRS` under the name
`nv_update` (the example shows how), or clone it as `components/nv_update`.
**PlatformIO / Arduino:** add the repository to `lib_deps`. On Arduino-ESP32 2.x
(ESP-IDF 4.4), also set `running_version` (the prebuilt app descriptor does not
carry the sketch's version) and `ca_pem` (that core has no certificate bundle):
PEM roots that github.com and its download host chain to, such as USERTrust ECC
and ISRG Root X1. NuVoxel Scan does this.

## Releasing

Use [`tools/nv-release`](tools/nv-release) (Python standard library plus
`openssl`) to make, sign and verify a release. The steps are in
[docs/RELEASING.md](docs/RELEASING.md).

## Tests

`test/run-host-test.sh` runs the version ordering and signature checks on your
computer, against ESP-IDF's own copy of Mbed TLS. It checks a real key and
signature made by `nv-release`, plus wrong-key and tampered cases.
`examples/basic` builds for ESP32-S3 and ESP32-P4.

## Secret scanning

Every push and pull request runs gitleaks and detect-secrets over the repository, and trivy for known-vulnerable dependencies (`.github/workflows/security.yml`). Run the same secret checks before each commit with `pre-commit install` (see `.pre-commit-config.yaml`). Known false positives, such as the test keys, are listed in `.gitleaksignore` and `.secrets.baseline`.

## Origin

This component started from the NuVoxel Keypad's `fwupdate.c` and the NuVoxel
Panel's `ota.c`.

Copyright 2026 NuVoxel LLC. Apache License 2.0, see [LICENSE](LICENSE).
