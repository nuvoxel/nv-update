// nv_update example: connect to the network (not shown), then check the latest
// release and install it if it is newer and officially signed.
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nv_update.h"

static const char *TAG = "example";

// Replace with the public key printed by `nv-release keygen`.
static const char OFFICIAL_KEY[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE00000000000000000000000000000\n"
    "-----END PUBLIC KEY-----\n";

static const char *gate(char *msg, size_t n, void *ctx)
{
    (void)ctx;
    // Return a reason code while the device is busy, e.g.:
    //   snprintf(msg, n, "the machine is running a job"); return "machine_running";
    (void)msg; (void)n;
    return NULL;
}

static void status(nv_update_state_t st, int pct, const char *msg, void *ctx)
{
    (void)ctx;
    ESP_LOGI(TAG, "update: state %d, %d%%, %s", (int)st, pct, msg);
}

static void update_task(void *arg)
{
    (void)arg;
    nv_release_t rel;
    nv_update_err_t err = {0};
    if (!nv_update_check(NULL, &rel, &err)) {
        ESP_LOGW(TAG, "check failed: %s (%s)", err.msg, err.code);
    } else if (rel.newer) {
        if (!nv_update_install(&rel, false, &err)) ESP_LOGW(TAG, "install refused: %s (%s)", err.msg, err.code);
    }
    vTaskDelete(NULL);
}

void app_main(void)
{
    nv_update_config_t cfg = {
        .release_base = "https://github.com/nuvoxel/nv-update-example/releases",
        .image = "nv-update-example",
        .official_pubkey_pem = OFFICIAL_KEY,
        .gate = gate,
        .status = status,
    };
    nv_update_init(&cfg);
    // ... bring up Wi-Fi or Ethernet here ...
    xTaskCreate(update_task, "update", 8192, NULL, 5, NULL);
}
