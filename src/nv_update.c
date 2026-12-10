// nv_update — the writer, the gated restart and the rollback guard.
// Copyright 2026 NuVoxel LLC. Licensed under the Apache License, Version 2.0.
//
// Built from the NuVoxel Panel's ota.c (head check before erase, idle gate every
// 64 KiB, deferred restart, health-checked rollback) and the Keypad's updater.
#include "nv_update.h"
#include "nv_update_priv.h"
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_idf_version.h"
#if ESP_IDF_VERSION_MAJOR >= 5
#include "esp_app_desc.h"
#else
// ESP-IDF 4.4 (Arduino-ESP32 2.x): same descriptor, older name.
#include "esp_ota_ops.h"
#define esp_app_get_description esp_ota_get_app_description
#endif
#include "esp_system.h"
#include "esp_timer.h"
#include "mbedtls/sha256.h"
#include "sdkconfig.h"

static const char *TAG = "nv_update";

#ifndef CONFIG_NV_UPDATE_HEALTH_TIMEOUT_S
#define CONFIG_NV_UPDATE_HEALTH_TIMEOUT_S 90
#endif
#ifndef CONFIG_NV_UPDATE_GATE_EVERY_KB
#define CONFIG_NV_UPDATE_GATE_EVERY_KB 64
#endif

nv_update_config_t g_nvu_cfg;

static SemaphoreHandle_t s_mx;
static bool              s_active;
static esp_ota_handle_t  s_h;
static const esp_partition_t *s_part;
static size_t            s_total, s_done, s_next_gate;
static uint8_t           s_head[sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t)];
static size_t            s_head_n;
static bool              s_begun;
static char              s_new_ver[32];
static char              s_expect[65];
static mbedtls_sha256_context s_sha;
static volatile bool     s_restart_pending;
static char              s_restart_why[72];
static bool              s_restart_gated;
static volatile bool     s_marked_healthy;
static esp_ota_img_states_t s_run_state = ESP_OTA_IMG_UNDEFINED;
static bool s_run_state_known;

#define HEAD_LEN sizeof(s_head)

// ── helpers ──────────────────────────────────────────────────────────────────

void nvu_status(nv_update_state_t st, int pct, const char *msg)
{
    ESP_LOGI(TAG, "[%d] %d%% %s", (int)st, pct, msg ? msg : "");
    if (g_nvu_cfg.status) g_nvu_cfg.status(st, pct, msg ? msg : "", g_nvu_cfg.ctx);
}

void nvu_fail(nv_update_err_t *err, const char *code, const char *fmt, const char *arg)
{
    if (!err) return;
    err->code = code;
    snprintf(err->msg, sizeof(err->msg), fmt, arg ? arg : "");
}

static void lock(void)   { if (!s_mx) s_mx = xSemaphoreCreateMutex(); xSemaphoreTake(s_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mx); }

const char *nv_update_running_version(void)
{
    return g_nvu_cfg.running_version && g_nvu_cfg.running_version[0] ? g_nvu_cfg.running_version
                                                                      : esp_app_get_description()->version;
}

// ── gate ─────────────────────────────────────────────────────────────────────

const char *nv_update_gate(char *msg, size_t n)
{
    if (msg && n) msg[0] = 0;
    if (!g_nvu_cfg.gate) return NULL;
    return g_nvu_cfg.gate(msg, n, g_nvu_cfg.ctx);
}

bool nv_update_in_progress(void)     { return s_active; }
bool nv_update_restart_pending(void) { return s_restart_pending; }

// ── writer ───────────────────────────────────────────────────────────────────

static void abort_locked(void)
{
    if (s_begun) esp_ota_abort(s_h);
    if (s_active) mbedtls_sha256_free(&s_sha);
    s_begun = false;
    s_active = false;
}

bool nv_update_begin(size_t total, const char *source, const char *expected_sha256, nv_update_err_t *err)
{
    char why[96];
    const char *g;
    if (s_restart_pending) { nvu_fail(err, "restart_pending", "an update is installed and waiting to restart", NULL); return false; }
    if (s_run_state_known && s_run_state == ESP_OTA_IMG_PENDING_VERIFY && !s_marked_healthy) {
        nvu_fail(err, "verifying", "this firmware is still being verified after its own update; try again in a minute", NULL);
        return false;
    }
    lock();
    if (s_active) { unlock(); nvu_fail(err, "update_in_progress", "another update is in progress", NULL); return false; }
    if ((g = nv_update_gate(why, sizeof(why)))) { unlock(); nvu_fail(err, g, "%s", why); return false; }
    s_part = esp_ota_get_next_update_partition(NULL);
    if (!s_part) { unlock(); nvu_fail(err, "no_ota_slot", "no spare OTA partition", NULL); return false; }
    if (total < HEAD_LEN || total > s_part->size) {
        unlock();
        nvu_fail(err, "bad_size", "image size does not fit the spare slot (%s)", s_part->label);
        return false;
    }
    s_expect[0] = 0;
    if (expected_sha256 && *expected_sha256) {
        if (strlen(expected_sha256) != 64) { unlock(); nvu_fail(err, "bad_sha256", "expected sha256 is not 64 hex digits", NULL); return false; }
        for (int i = 0; i < 64; i++) s_expect[i] = (char)tolower((unsigned char)expected_sha256[i]);
        s_expect[64] = 0;
    }
    mbedtls_sha256_init(&s_sha);
    mbedtls_sha256_starts(&s_sha, 0);
    s_active = true;
    s_begun = false;
    s_total = total; s_done = 0; s_head_n = 0;
    s_next_gate = CONFIG_NV_UPDATE_GATE_EVERY_KB * 1024;
    s_new_ver[0] = 0;
    unlock();
    char line[72];
    snprintf(line, sizeof(line), "Receiving from %s", source ? source : "the network");
    nvu_status(NV_UPDATE_RECEIVING, 0, line);
    ESP_LOGW(TAG, "update started: %u bytes into %s (%s)", (unsigned)total, s_part->label, source ? source : "");
    return true;
}

// Everything a wrong image would get wrong, checked before the slot is erased.
static bool check_head(nv_update_err_t *err)
{
    const esp_image_header_t *ih = (const esp_image_header_t *)s_head;
    const esp_app_desc_t *ad = (const esp_app_desc_t *)(s_head + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
    const esp_app_desc_t *me = esp_app_get_description();
    if (ih->magic != ESP_IMAGE_HEADER_MAGIC) { nvu_fail(err, "bad_image", "not an ESP app image (magic)", NULL); return false; }
    if (ih->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) { nvu_fail(err, "bad_image", "image is for a different chip", NULL); return false; }
    if (ad->magic_word != ESP_APP_DESC_MAGIC_WORD) { nvu_fail(err, "bad_image", "image has no app descriptor", NULL); return false; }
    char proj[sizeof(ad->project_name) + 1];
    memcpy(proj, ad->project_name, sizeof(ad->project_name));
    proj[sizeof(ad->project_name)] = 0;
    if (strcmp(proj, me->project_name)) { nvu_fail(err, "bad_image", "image is a different project (%s)", proj); return false; }
    memcpy(s_new_ver, ad->version, sizeof(s_new_ver) - 1);
    s_new_ver[sizeof(s_new_ver) - 1] = 0;
    ESP_LOGW(TAG, "image ok: %s %s (built %s %s), running %s", proj, s_new_ver, ad->date, ad->time, nv_update_running_version());
    return true;
}

bool nv_update_write(const void *data, size_t n, nv_update_err_t *err)
{
    if (!s_active) { nvu_fail(err, "no_session", "no update in progress", NULL); return false; }
    const uint8_t *p = data;
    if (s_done + n > s_total) { nvu_fail(err, "bad_size", "more data than announced", NULL); nv_update_abort("too long"); return false; }
    mbedtls_sha256_update(&s_sha, p, n);
    // Buffer the head until it can be checked; only then erase/write anything.
    if (!s_begun) {
        size_t k = n < HEAD_LEN - s_head_n ? n : HEAD_LEN - s_head_n;
        memcpy(s_head + s_head_n, p, k);
        s_head_n += k; p += k; n -= k; s_done += k;
        if (s_head_n < HEAD_LEN) return true;
        if (!check_head(err)) { nv_update_abort(err ? err->msg : "bad image"); return false; }
        esp_err_t e = esp_ota_begin(s_part, OTA_WITH_SEQUENTIAL_WRITES, &s_h);
        if (e != ESP_OK) { nvu_fail(err, "write_failed", "esp_ota_begin: %s", esp_err_to_name(e)); nv_update_abort("begin"); return false; }
        s_begun = true;
        e = esp_ota_write(s_h, s_head, HEAD_LEN);
        if (e != ESP_OK) { nvu_fail(err, "write_failed", "esp_ota_write: %s", esp_err_to_name(e)); nv_update_abort("write"); return false; }
    }
    if (n) {
        esp_err_t e = esp_ota_write(s_h, p, n);
        if (e != ESP_OK) { nvu_fail(err, "write_failed", "esp_ota_write: %s", esp_err_to_name(e)); nv_update_abort("write"); return false; }
        s_done += n;
    }
    if (s_done >= s_next_gate) {
        s_next_gate += CONFIG_NV_UPDATE_GATE_EVERY_KB * 1024;
        char why[80];
        const char *g = nv_update_gate(why, sizeof(why));
        if (g) { nvu_fail(err, g, "%s (update stopped)", why); nv_update_abort(why); return false; }
        char line[72];
        snprintf(line, sizeof(line), "Installing %s", s_new_ver);
        nvu_status(NV_UPDATE_RECEIVING, (int)((uint64_t)s_done * 100 / s_total), line);
    }
    return true;
}

void nv_update_abort(const char *why)
{
    lock();
    bool was = s_active;
    abort_locked();
    unlock();
    if (was) {
        ESP_LOGW(TAG, "update aborted: %s", why ? why : "");
        nvu_status(NV_UPDATE_FAILED, -1, why);
    }
}

// ── restart ──────────────────────────────────────────────────────────────────

static void restart_now(const char *why)
{
    nvu_status(NV_UPDATE_RESTARTING, -1, why);
    ESP_LOGW(TAG, "restarting: %s", why);
    vTaskDelay(pdMS_TO_TICKS(400));            // let a screen show it
    if (g_nvu_cfg.prepare_restart) g_nvu_cfg.prepare_restart(g_nvu_cfg.ctx);
    vTaskDelay(pdMS_TO_TICKS(600));            // FINs out, HTTP reply flushed
    esp_restart();
}

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(800));            // an HTTP reply goes out first
    for (;;) {
        char why[96];
        const char *g = s_restart_gated ? nv_update_gate(why, sizeof(why)) : NULL;
        if (!g) restart_now(s_restart_why);
        char line[128];
        snprintf(line, sizeof(line), "Restarts when idle: %s", why);
        nvu_status(NV_UPDATE_PENDING_RESTART, 100, line);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static bool start_restart(const char *why, bool gated)
{
    if (s_restart_pending) return true;
    s_restart_pending = true;
    strlcpy(s_restart_why, why, sizeof(s_restart_why));
    s_restart_gated = gated;
    if (xTaskCreate(restart_task, "nvu_restart", 4096, NULL, 6, NULL) != pdPASS) { s_restart_pending = false; return false; }
    return true;
}

static void hex32(const uint8_t *d, char out[65])
{
    static const char h[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[2 * i] = h[d[i] >> 4]; out[2 * i + 1] = h[d[i] & 15]; }
    out[64] = 0;
}

bool nv_update_finish(nv_update_err_t *err)
{
    lock();
    if (!s_active || !s_begun || s_done != s_total) {
        abort_locked();
        unlock();
        nvu_status(NV_UPDATE_FAILED, -1, "image incomplete");
        nvu_fail(err, "incomplete", "image incomplete", NULL);
        return false;
    }
    uint8_t digest[32];
    char got[65];
    mbedtls_sha256_finish(&s_sha, digest);
    hex32(digest, got);
    if (s_expect[0] && strcmp(got, s_expect)) {
        abort_locked();
        unlock();
        ESP_LOGE(TAG, "sha256 mismatch: got %s, expected %s", got, s_expect);
        nvu_status(NV_UPDATE_FAILED, -1, "Download damaged: sha256 does not match");
        nvu_fail(err, "sha256_mismatch", "the image's sha256 does not match the release", NULL);
        return false;
    }
    mbedtls_sha256_free(&s_sha);
    esp_err_t e = esp_ota_end(s_h);
    s_begun = false;
    s_active = false;
    if (e == ESP_OK) e = esp_ota_set_boot_partition(s_part);
    unlock();
    if (e != ESP_OK) {
        nvu_status(NV_UPDATE_FAILED, -1, "image rejected");
        nvu_fail(err, e == ESP_ERR_OTA_VALIDATE_FAILED ? "bad_image" : "write_failed", "image rejected: %s", esp_err_to_name(e));
        ESP_LOGE(TAG, "update failed at the end: %s", esp_err_to_name(e));
        return false;
    }
    char line[72];
    snprintf(line, sizeof(line), "Restarting into %s", s_new_ver);
    ESP_LOGW(TAG, "update to %s (sha256 %s) written to %s; restart pending", s_new_ver, got, s_part->label);
    nvu_status(NV_UPDATE_PENDING_RESTART, 100, line);
    start_restart(line, true);
    return true;
}

bool nv_update_restart(const char *why, bool gated, nv_update_err_t *err)
{
    if (s_active) { nvu_fail(err, "update_in_progress", "an update is in progress", NULL); return false; }
    if (gated) {
        char w[96];
        const char *g = nv_update_gate(w, sizeof(w));
        if (g) { nvu_fail(err, g, "%s", w); return false; }
    }
    if (!start_restart(why ? why : "Restarting", gated)) { nvu_fail(err, "no_memory", "could not start the restart task", NULL); return false; }
    return true;
}

// ── rollback guard ───────────────────────────────────────────────────────────

// The running image's OTA state, read from flash once at init and then kept here.
// Reading otadata maps flash, and doing that while another task is writing the
// update hangs an ESP32-P4 (XIP from PSRAM) until the watchdog resets it, so
// nv_update_image_state() must never touch flash.

void nv_update_mark_healthy(void)
{
    if (s_marked_healthy) return;
    s_marked_healthy = true;
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK && s_run_state_known) s_run_state = ESP_OTA_IMG_VALID;
}

static void health_task(void *arg)
{
    (void)arg;
    int timeout = g_nvu_cfg.health_timeout_s > 0 ? g_nvu_cfg.health_timeout_s : CONFIG_NV_UPDATE_HEALTH_TIMEOUT_S;
    int64_t limit = (int64_t)timeout * 1000000, t0 = esp_timer_get_time();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (s_marked_healthy) break;
        bool ok = g_nvu_cfg.healthy ? g_nvu_cfg.healthy(g_nvu_cfg.ctx) : true;
        if (ok) {
            nv_update_mark_healthy();
            ESP_LOGW(TAG, "new firmware is healthy: marked valid");
            break;
        }
        if (esp_timer_get_time() - t0 > limit) {
            ESP_LOGE(TAG, "new firmware not healthy after %d s: rolling back", timeout);
            nvu_status(NV_UPDATE_ROLLING_BACK, -1, "New firmware failed its checks: rolling back");
            vTaskDelay(pdMS_TO_TICKS(400));
            if (g_nvu_cfg.prepare_restart) g_nvu_cfg.prepare_restart(g_nvu_cfg.ctx);
            vTaskDelay(pdMS_TO_TICKS(600));
            esp_ota_mark_app_invalid_rollback_and_reboot();
            esp_restart();      // no earlier image to go back to: at least restart
        }
    }
    vTaskDelete(NULL);
}

void nv_update_init(const nv_update_config_t *cfg)
{
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    if (cfg) g_nvu_cfg = *cfg;
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    s_run_state_known = esp_ota_get_state_partition(run, &st) == ESP_OK;
    if (s_run_state_known) s_run_state = st;
    if (s_run_state_known && st == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "first boot of new firmware in %s: verifying before keeping it", run->label);
        xTaskCreate(health_task, "nvu_health", 3072, NULL, 3, NULL);
    }
}

const char *nv_update_running_partition(void)
{
    const esp_partition_t *p = esp_ota_get_running_partition();
    return p ? p->label : "?";
}

const char *nv_update_image_state(void)
{
    if (!s_run_state_known) return "unknown";
    switch (s_run_state) {
    case ESP_OTA_IMG_NEW:            return "new";
    case ESP_OTA_IMG_PENDING_VERIFY: return "pending-verify";
    case ESP_OTA_IMG_VALID:          return "valid";
    case ESP_OTA_IMG_INVALID:        return "invalid";
    case ESP_OTA_IMG_ABORTED:        return "aborted";
    default:                         return "undefined";
    }
}
