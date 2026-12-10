// nv_update — one firmware updater for every NuVoxel ESP32 device.
//
// Copyright 2026 NuVoxel LLC. Licensed under the Apache License, Version 2.0.
//
// What it does
//   * Pull: read a release manifest from GitHub Releases (or any HTTPS base URL),
//     pick the build for this device's image, and install it.
//   * Push: take an image streamed in by the caller (a local HTTP upload, USB,
//     a host app) through the same writer.
//   * Every path: check the image header before erasing anything, verify the
//     sha256 the manifest names, write the spare OTA slot, restart only when the
//     device says it is idle, confirm the new image is healthy, roll back if not.
//   * Official builds: the manifest carries an ECDSA P-256 signature. A device
//     with a public key compiled in reports whether a release is signed by it.
//     Unsigned or differently signed releases install only when the caller says
//     so (an owner's own build). Nothing is locked: no secure boot, no eFuses.
//
// What it does not do
//   * It never talks to a NuVoxel server. The platform, Home Assistant and the
//     machine app read the same GitHub manifest and ask the device to install.
//   * It has no UI. It reports progress through nv_update_status_cb_t.
//
// Threading: the writer is one session at a time and safe to call from any task.
// nv_update_check()/nv_update_install() block; run them on a task with ~8 KB
// stack, never on the HTTP server or UI task.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ── configuration ────────────────────────────────────────────────────────────

// Return NULL when the device may update or restart now; otherwise a stable
// reason code ("machine_running", "job_active", ...) with a sentence in msg.
typedef const char *(*nv_update_gate_cb_t)(char *msg, size_t n, void *ctx);

typedef enum {
    NV_UPDATE_IDLE = 0,
    NV_UPDATE_CHECKING,       // reading the manifest
    NV_UPDATE_DOWNLOADING,    // pull: bytes arriving from the network
    NV_UPDATE_RECEIVING,      // push: bytes arriving from the caller
    NV_UPDATE_PENDING_RESTART,// written and verified; waiting for the gate
    NV_UPDATE_RESTARTING,
    NV_UPDATE_ROLLING_BACK,
    NV_UPDATE_FAILED,
} nv_update_state_t;

// pct is 0..100, or -1 when it does not apply. msg is a short sentence for a screen.
typedef void (*nv_update_status_cb_t)(nv_update_state_t state, int pct, const char *msg, void *ctx);

// Called just before esp_restart(): close sockets, stop telemetry, park hardware.
typedef void (*nv_update_prepare_restart_cb_t)(void *ctx);

// Called once a second after the first boot of a new image. Return true when the
// device is working (screen drawn, network up, ...). See health_timeout_s.
typedef bool (*nv_update_healthy_cb_t)(void *ctx);

typedef struct {
    // Where releases live, without a trailing slash, e.g.
    // "https://github.com/nuvoxel/panel/releases". The manifest is read from
    // <base>/latest/download/manifest.json, or <base>/download/<tag>/manifest.json.
    const char *release_base;
    // This firmware's image id, matched against builds[].image in the manifest,
    // e.g. "nuvoxel-panel-ws43". One project can ship several images.
    const char *image;
    // PEM public key that signs NuVoxel's own releases (ECDSA P-256), or NULL.
    // It counts only for repositories under github.com/nuvoxel/.
    const char *official_pubkey_pem;
    // Community firmware: the maker's own public key (the "publicKey" in their
    // repository's nuvoxel.json), or NULL. It counts only for a manifest that names
    // this same repository (nuvoxel.repo; see docs/MANIFEST.md).
    const char *maker_pubkey_pem;
    // Seconds a new image has to report healthy before it is rolled back.
    // 0 uses CONFIG_NV_UPDATE_HEALTH_TIMEOUT_S. Needs
    // CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE; without it the image is kept.
    int health_timeout_s;
    // This firmware's version, e.g. "2026.12.10.001", or NULL to read it from the
    // app descriptor. Arduino-ESP32 2.x links a prebuilt descriptor whose version
    // is not the sketch's, so Arduino projects pass theirs here.
    const char *running_version;
    // PEM root certificates to trust for the manifest and image downloads, or
    // NULL for ESP-IDF's certificate bundle. Arduino-ESP32 2.x has no bundle built
    // in, so there it is required: github.com and its download host must chain to
    // one of these roots.
    const char *ca_pem;
    // Optional hooks; any may be NULL.
    nv_update_gate_cb_t            gate;
    nv_update_status_cb_t          status;
    nv_update_prepare_restart_cb_t prepare_restart;
    nv_update_healthy_cb_t         healthy;
    void                          *ctx;
} nv_update_config_t;

// A refusal or failure: a stable code and a sentence for people.
typedef struct {
    const char *code;   // "machine_running", "bad_image", "sha256_mismatch", ... (static)
    char        msg[112];
} nv_update_err_t;

// Copy the config (strings are referenced, not copied: keep them alive) and, if
// this is the first boot of a new image, start the health check.
void nv_update_init(const nv_update_config_t *cfg);

// ── pull: releases ───────────────────────────────────────────────────────────

// Who signed a release, as every screen, log and page must say it. Never a gate:
// an unsigned release still installs (an owner's own build), labelled.
typedef enum {
    NV_SIGNER_NONE = 0,   // "Unsigned"
    NV_SIGNER_MAKER,      // "Community, signed by <owner/repo>"
    NV_SIGNER_NUVOXEL,    // "NuVoxel"
} nv_signer_t;

typedef struct {
    char     version[32];      // "2026.12.10.001"
    char     tag[40];          // the release tag the manifest came from, if known
    char     url[256];         // absolute URL of this image's OTA binary
    char     sha256[65];       // lowercase hex
    uint32_t size;             // bytes, 0 if the manifest does not say
    int      min_driver_proto; // oldest driver protocol this release needs, 0 = any
    bool     signed_official;  // signer == NV_SIGNER_NUVOXEL (kept for older callers)
    nv_signer_t signer;
    char     repo[80];         // "owner/repo" the releases come from (from release_base)
    char     label[112];       // "NuVoxel", "Community, signed by owner/repo" or "Unsigned"
    bool     newer;            // version sorts after the running firmware's
} nv_release_t;

// Read and verify a manifest. tag NULL = the latest release. Fills *out with
// this device's build. Returns false with *err set when there is no usable build.
bool nv_update_check(const char *tag, nv_release_t *out, nv_update_err_t *err);

// The newest release tags of this project (from its GitHub releases feed), newest
// first: up to max of them, e.g. "v2026.12.10.004". Pass one to nv_update_check()
// to read and verify that release, for instance to go back to an older version.
// Returns the count, or -1 with *err set.
int nv_update_list(char tags[][40], int max, nv_update_err_t *err);

// The words for a signer: "NuVoxel", "Community, signed by <repo>", "Unsigned".
const char *nv_update_signer_label(nv_signer_t s, const char *repo, char *buf, size_t n);

// Download *rel and install it. allow_unofficial: install even when the release
// is signed by neither key configured (an owner's own build). A maker-signed
// release counts as signed when a maker key is configured. On success the
// device restarts when the gate allows; the call returns before that.
bool nv_update_install(const nv_release_t *rel, bool allow_unofficial, nv_update_err_t *err);

// ── push: the writer ─────────────────────────────────────────────────────────

// total: image size in bytes. source: for the screen and log ("push from
// 10.0.0.5"). expected_sha256: lowercase hex, or NULL to skip the check.
bool nv_update_begin(size_t total, const char *source, const char *expected_sha256, nv_update_err_t *err);
bool nv_update_write(const void *data, size_t n, nv_update_err_t *err);
// Verify, set the boot partition, and schedule the gated restart.
bool nv_update_finish(nv_update_err_t *err);
void nv_update_abort(const char *why);
bool nv_update_in_progress(void);
bool nv_update_restart_pending(void);

// ── restart, gate and state ──────────────────────────────────────────────────

// NULL when an update or restart may proceed now; else the reason.
const char *nv_update_gate(char *msg, size_t n);

// Restart ~1 s later on another task (so an HTTP reply can go out first).
// gated: wait for the gate, and refuse now if it is closed.
bool nv_update_restart(const char *why, bool gated, nv_update_err_t *err);

// Mark the running image valid now (normally the health check does this).
void nv_update_mark_healthy(void);

const char *nv_update_running_partition(void);
const char *nv_update_image_state(void);   // "valid", "pending-verify", ...
const char *nv_update_running_version(void);

// Compare two date versions ("2026.12.10.001"). <0, 0, >0 like strcmp, but
// numeric per field, and any trailing non-digit suffix ("-dev") is ignored.
int nv_update_version_cmp(const char *a, const char *b);

#ifdef __cplusplus
}
#endif
