// nv_update — reading a release manifest and installing from it.
// Copyright 2026 NuVoxel LLC. Licensed under the Apache License, Version 2.0.
//
// The manifest format is in docs/MANIFEST.md. In short: an ESP Web Tools
// manifest (so the browser installer and ESPHome read the same file) whose
// builds[] carry an "image" id and an "ota" object with path, sha256 and size,
// plus a "nuvoxel" object with the tag and the oldest driver protocol. A
// detached signature sits next to it as manifest.json.sig (DER, ECDSA P-256
// over the exact manifest bytes).
#include "nv_update.h"
#include "nv_update_priv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_http_client.h"
#include "esp_idf_version.h"
#if ESP_IDF_VERSION_MAJOR >= 5 || !defined(ARDUINO)
#include "esp_crt_bundle.h"
#define NVU_CRT_BUNDLE esp_crt_bundle_attach
#else
#define NVU_CRT_BUNDLE NULL     // Arduino-ESP32 2.x: set ca_pem
#endif
#include "cJSON.h"
#include "sdkconfig.h"

static const char *TAG = "nv_update";

#ifndef CONFIG_NV_UPDATE_MANIFEST_MAX
#define CONFIG_NV_UPDATE_MANIFEST_MAX 8192
#endif

// GitHub never serves a release asset from the URL you ask for: it answers 302
// with a signed redirect to release-assets.githubusercontent.com that runs to
// ~950 characters. Both client buffers must hold that (see the Keypad's
// nv_ota_open.c, where the default 512 bytes failed mid-download).
#define HTTP_BUF 4096
#define MAX_REDIRECTS 5

static esp_http_client_handle_t open_follow(const char *url, int *status, int64_t *len)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .cert_pem = g_nvu_cfg.ca_pem,
        .crt_bundle_attach = g_nvu_cfg.ca_pem ? NULL : NVU_CRT_BUNDLE,
        .timeout_ms = 30000,
        .buffer_size = HTTP_BUF,
        .buffer_size_tx = HTTP_BUF,
        .keep_alive_enable = true,
        .disable_auto_redirect = true,
    };
    esp_http_client_handle_t cli = esp_http_client_init(&cfg);
    if (!cli) return NULL;
    esp_http_client_set_header(cli, "User-Agent", "nv_update");
    for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
        if (esp_http_client_open(cli, 0) != ESP_OK) break;
        *len = esp_http_client_fetch_headers(cli);
        *status = esp_http_client_get_status_code(cli);
        if (*status == 301 || *status == 302 || *status == 303 || *status == 307 || *status == 308) {
            if (esp_http_client_set_redirection(cli) != ESP_OK) break;
            esp_http_client_close(cli);
            continue;
        }
        return cli;
    }
    esp_http_client_cleanup(cli);
    return NULL;
}

// Read a whole (small) response. Returns the byte count, or -1 on no response.
static int fetch(const char *url, uint8_t *buf, int cap, int *status)
{
    int64_t len = 0;
    *status = 0;
    esp_http_client_handle_t cli = open_follow(url, status, &len);
    if (!cli) return -1;
    int total = 0, r;
    while (total < cap && (r = esp_http_client_read(cli, (char *)buf + total, cap - total)) > 0) total += r;
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    return total;   // == cap means "at least cap": callers ask for one byte more than they accept
}

static const char *jstr(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

int nv_update_list(char tags[][40], int max, nv_update_err_t *err)
{
    if (!g_nvu_cfg.release_base) { nvu_fail(err, "not_configured", "updater has no release source", NULL); return -1; }
    char url[200];
    strlcpy(url, g_nvu_cfg.release_base, sizeof(url) - 5);
    for (size_t l = strlen(url); l && url[l - 1] == '/'; l--) url[l - 1] = 0;
    strlcat(url, ".atom", sizeof(url));     // https://github.com/<owner>/<repo>/releases.atom
    const int cap = 64 * 1024;
    char *buf = malloc(cap + 1);
    if (!buf) { nvu_fail(err, "no_memory", "out of memory", NULL); return -1; }
    int status = 0;
    int got = fetch(url, (uint8_t *)buf, cap, &status);
    int n = -1;
    if (got < 0) nvu_fail(err, "network", "could not reach the release feed", NULL);
    else if (status != 200) nvu_fail(err, "http", "the release feed answered %s", status == 404 ? "404" : "an error");
    else { buf[got] = 0; n = nvu_atom_tags(buf, tags, max); }
    free(buf);
    return n;
}

bool nv_update_check(const char *tag, nv_release_t *out, nv_update_err_t *err)
{
    memset(out, 0, sizeof(*out));
    if (!g_nvu_cfg.release_base || !g_nvu_cfg.image) { nvu_fail(err, "not_configured", "updater has no release source", NULL); return false; }
    nvu_status(NV_UPDATE_CHECKING, -1, "Checking for updates");

    char dir[200];
    if (tag && *tag) snprintf(dir, sizeof(dir), "%s/download/%s", g_nvu_cfg.release_base, tag);
    else             snprintf(dir, sizeof(dir), "%s/latest/download", g_nvu_cfg.release_base);
    char url[256];

    uint8_t *man = malloc(CONFIG_NV_UPDATE_MANIFEST_MAX + 2);
    uint8_t *sig = malloc(160);
    cJSON *root = NULL;
    bool ok = false;
    int status = 0;
    if (!man || !sig) { nvu_fail(err, "no_memory", "out of memory", NULL); goto out; }

    snprintf(url, sizeof(url), "%s/manifest.json", dir);
    int n = fetch(url, man, CONFIG_NV_UPDATE_MANIFEST_MAX + 1, &status);
    if (n > CONFIG_NV_UPDATE_MANIFEST_MAX) { nvu_fail(err, "bad_manifest", "the release manifest is too large", NULL); goto out; }
    if (n < 0 || status != 200) {
        char s[16]; snprintf(s, sizeof(s), "%d", status);
        nvu_fail(err, status == 404 ? "no_release" : "network", status ? "could not read the release manifest (HTTP %s)" : "could not reach the release server", s);
        goto out;
    }
    man[n] = 0;

    // The signature covers the exact bytes just read, before any parsing.
    bool nuvoxel_ok = false, maker_ok = false;
    int sst = 0;
    if (g_nvu_cfg.official_pubkey_pem || g_nvu_cfg.maker_pubkey_pem) {
        snprintf(url, sizeof(url), "%s/manifest.json.sig", dir);
        int sn = fetch(url, sig, 160, &sst);
        if (sn > 0 && sst == 200) {
            nuvoxel_ok = g_nvu_cfg.official_pubkey_pem && nvu_sig_verify(g_nvu_cfg.official_pubkey_pem, man, n, sig, sn);
            maker_ok = !nuvoxel_ok && g_nvu_cfg.maker_pubkey_pem && nvu_sig_verify(g_nvu_cfg.maker_pubkey_pem, man, n, sig, sn);
        }
    }

    root = cJSON_ParseWithLength((const char *)man, n);
    const char *ver = jstr(root, "version");
    const cJSON *builds = cJSON_GetObjectItemCaseSensitive(root, "builds");
    if (!ver || !cJSON_IsArray(builds)) { nvu_fail(err, "bad_manifest", "the release manifest is not valid", NULL); goto out; }
    const cJSON *nv = cJSON_GetObjectItemCaseSensitive(root, "nuvoxel");
    const char *rtag = jstr(nv, "tag");
    const cJSON *proto = cJSON_GetObjectItemCaseSensitive(nv, "min_driver_proto");

    const cJSON *b, *mine = NULL;
    cJSON_ArrayForEach(b, builds) {
        const char *img = jstr(b, "image");
        if (img && !strcmp(img, g_nvu_cfg.image)) { mine = b; break; }
    }
    if (!mine) { nvu_fail(err, "no_build", "this release has no build for %s", g_nvu_cfg.image); goto out; }
    const cJSON *ota = cJSON_GetObjectItemCaseSensitive(mine, "ota");
    const char *path = jstr(ota, "path"), *sha = jstr(ota, "sha256");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(ota, "size");
    if (!path || !sha || strlen(sha) != 64) { nvu_fail(err, "bad_manifest", "the build has no OTA path or sha256", NULL); goto out; }

    strlcpy(out->version, ver, sizeof(out->version));
    strlcpy(out->tag, rtag ? rtag : (tag ? tag : ""), sizeof(out->tag));
    strlcpy(out->sha256, sha, sizeof(out->sha256));
    out->size = cJSON_IsNumber(size) ? (uint32_t)size->valuedouble : 0;
    out->min_driver_proto = cJSON_IsNumber(proto) ? proto->valueint : 0;
    nvu_repo_from_base(g_nvu_cfg.release_base, out->repo, sizeof(out->repo));
    const char *why = NULL;
    out->signer = nvu_decide_signer(out->repo, jstr(nv, "repo"), nuvoxel_ok, maker_ok, &why);
    out->signed_official = out->signer == NV_SIGNER_NUVOXEL;
    nv_update_signer_label(out->signer, out->repo, out->label, sizeof(out->label));
    if (why) ESP_LOGW(TAG, "manifest signature set aside: %s", why);
    else if (out->signer == NV_SIGNER_NONE) ESP_LOGI(TAG, "manifest signature: %s", sst == 404 ? "none" : "not verified");
    out->newer = nv_update_version_cmp(ver, nv_update_running_version()) > 0;
    if (!strncmp(path, "https://", 8)) strlcpy(out->url, path, sizeof(out->url));
    else if (out->tag[0]) snprintf(out->url, sizeof(out->url), "%s/download/%s/%s", g_nvu_cfg.release_base, out->tag, path);
    else snprintf(out->url, sizeof(out->url), "%s/%s", dir, path);
    ok = true;
    ESP_LOGI(TAG, "release %s (%s): %s, %s", out->version, out->tag, out->newer ? "newer" : "not newer", out->label);
    nvu_status(NV_UPDATE_IDLE, -1, out->newer ? "Update available" : "Up to date");

out:
    if (!ok) nvu_status(NV_UPDATE_FAILED, -1, err ? err->msg : "check failed");
    cJSON_Delete(root);
    free(man);
    free(sig);
    return ok;
}

bool nv_update_install(const nv_release_t *rel, bool allow_unofficial, nv_update_err_t *err)
{
    if (!rel || !rel->url[0]) { nvu_fail(err, "bad_release", "no release to install", NULL); return false; }
    bool want = g_nvu_cfg.official_pubkey_pem || g_nvu_cfg.maker_pubkey_pem;
    if (want && rel->signer == NV_SIGNER_NONE && !allow_unofficial) {
        nvu_fail(err, "unofficial", "release %s is unsigned; confirm to install it anyway", rel->version);
        return false;
    }
    char why[96];
    const char *g = nv_update_gate(why, sizeof(why));
    if (g) { nvu_fail(err, g, "%s", why); return false; }

    int status = 0;
    int64_t len = 0;
    nvu_status(NV_UPDATE_DOWNLOADING, 0, "Downloading");
    esp_http_client_handle_t cli = open_follow(rel->url, &status, &len);
    if (!cli || status != 200) {
        if (cli) { esp_http_client_close(cli); esp_http_client_cleanup(cli); }
        char s[16]; snprintf(s, sizeof(s), "%d", status);
        nvu_fail(err, "network", "download failed (HTTP %s)", s);
        nvu_status(NV_UPDATE_FAILED, -1, err ? err->msg : "download failed");
        return false;
    }
    size_t total = len > 0 ? (size_t)len : rel->size;
    if (!total || (rel->size && total != rel->size)) {
        esp_http_client_close(cli); esp_http_client_cleanup(cli);
        nvu_fail(err, "bad_size", "the download's size does not match the release", NULL);
        nvu_status(NV_UPDATE_FAILED, -1, err ? err->msg : "bad size");
        return false;
    }
    char src[64];
    snprintf(src, sizeof(src), "release %s", rel->version);
    bool ok = nv_update_begin(total, src, rel->sha256, err);
    char *buf = ok ? malloc(4096) : NULL;
    if (ok && !buf) { nv_update_abort("no memory"); nvu_fail(err, "no_memory", "out of memory", NULL); ok = false; }
    size_t got = 0;   // progress is the writer's to report (RECEIVING), not ours
    while (ok && got < total) {
        int r = esp_http_client_read(cli, buf, 4096);
        if (r <= 0) { nv_update_abort("download interrupted"); nvu_fail(err, "network", "download interrupted", NULL); ok = false; break; }
        if (!nv_update_write(buf, (size_t)r, err)) { ok = false; break; }
        got += (size_t)r;
    }
    free(buf);
    esp_http_client_close(cli);
    esp_http_client_cleanup(cli);
    return ok && nv_update_finish(err);
}
