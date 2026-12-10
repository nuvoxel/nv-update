# Release manifest

Every NuVoxel firmware release on GitHub carries one `manifest.json`. Devices,
the browser installer, ESPHome, Home Assistant and the NuVoxel platform all read
that file. None of them uses the GitHub API, so none of them hits its rate limit.

```
https://github.com/nuvoxel/<repo>/releases/latest/download/manifest.json   latest
https://github.com/nuvoxel/<repo>/releases/download/<tag>/manifest.json   one release
                                              .../manifest.json.sig       signature
```

## Format

The file is an [ESP Web Tools](https://esphome.github.io/esp-web-tools/) manifest
with a few extra fields. ESP Web Tools and ESPHome ignore the fields they don't
know.

```json
{
  "name": "NuVoxel Panel",
  "version": "2026.12.10.001",
  "new_install_prompt_erase": true,
  "builds": [
    {
      "chipFamily": "ESP32-P4",
      "image": "nuvoxel-panel-ws43",
      "ota": {
        "path": "nuvoxel-panel-ws43-2026.12.10.001.bin",
        "sha256": "…64 hex…",
        "md5": "…32 hex…",
        "size": 1834512
      },
      "parts": [
        { "path": "nuvoxel-panel-ws43-2026.12.10.001-factory.bin", "offset": 0, "sha256": "…" }
      ]
    }
  ],
  "nuvoxel": { "schema": 1, "tag": "v2026.12.10.001", "min_driver_proto": 0 }
}
```

| Field | Meaning |
|---|---|
| `version` | A date version, `YYYY.MM.DD.NNN`. The same string is the firmware's `PROJECT_VER` and the tag without its `v`. Versions are compared field by field, as numbers. |
| `builds[].image` | Image id. A device installs only the build whose `image` matches its own. One project can ship several images, such as one per board. |
| `builds[].chipFamily` | ESP Web Tools chip name. ESPHome also selects its build by this field. |
| `builds[].ota` | The app image for an over-the-air update: file name relative to the manifest, plus its `sha256`, `md5` (for ESPHome) and `size`. |
| `builds[].parts` | Optional. The merged factory image at offset 0, used by the browser installer for a first install over USB. |
| `nuvoxel.tag` | The release tag. Devices use it to build download URLs when they read the manifest through `latest`. |
| `nuvoxel.repo` | Optional for NuVoxel's own releases, required for a community signature to count: the `owner/name` of the GitHub repository whose releases carry this manifest. It is inside the signed bytes, so a signed manifest copied to another repository stops counting as signed there. `nv-release make --repo` writes it. |
| `nuvoxel.min_driver_proto` | The oldest driver protocol this firmware needs, or 0 for any. New firmware keeps speaking the previous protocol, so a driver update is never urgent. |

The release also carries `<image>.manifest.json` for each build that has `parts`.
Each of these files holds only that one build. The browser installer uses them
because ESP Web Tools picks the first build that matches a chip family.

## Signature

`manifest.json.sig` is a DER-encoded ECDSA P-256 signature over SHA-256 of the
manifest's exact bytes. The manifest names every file's sha256, so this one
signature covers the whole release.

* Every release gets one of three labels, and every screen, log and page that
  shows a release shows it (`nv_release_t.label`, `nv_update_signer_label()`):

  | Label | When |
  |---|---|
  | **NuVoxel** | Signed by NuVoxel's key, and the device reads from a `github.com/nuvoxel/` repository. If the manifest names a repository (`nuvoxel.repo`), it must be that one. |
  | **Community, signed by owner/repo** | Signed by the maker's key the firmware was built with (`maker_pubkey_pem`), and the manifest's `nuvoxel.repo` is the repository the device reads from. Never called "verified" or "official". |
  | **Unsigned** | Anything else: no signature, a key the device does not have, or a signed manifest that names another repository. |

* The label never blocks an install. An unsigned release (an owner's own build, or
  a fork) installs after an explicit confirmation (`allow_unofficial`); a device
  with a maker key treats a maker-signed release as signed.
* NuVoxel's key counts only for NuVoxel's repositories, and a maker's key only for
  the repository its manifest names. See [COMMUNITY.md](COMMUNITY.md). Nothing is enforced in
  hardware: no secure boot and no eFuses, so owners can always flash their own
  firmware over USB.
* The private key never goes into CI or a repository. `tools/nv-release sign`
  runs on the maintainer's machine.

ECDSA P-256 was chosen because it is already built into the Mbed TLS copy in
every ESP-IDF and Arduino-ESP32 build, so verifying a release adds no dependency.
