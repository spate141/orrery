#include <stdio.h>
#include <string.h>

#include "bsp_sd.h"
#include "esp_log.h"
#include "orrery_app.h"

static const char *TAG = "sd_test";

#define PANEL_CENTER_X 233
#define PANEL_CENTER_Y 233

#define TEST_FILE BSP_SD_MOUNT_POINT "/orrery_sd_test.txt"
#define TEST_PAYLOAD "orrery sd read/write test\n"

// Writes TEST_PAYLOAD to TEST_FILE, reads it back, and confirms the bytes
// round-trip -- proof the card accepts both directions, not just one.
static bool run_readwrite_test(void)
{
    FILE *f = fopen(TEST_FILE, "w");
    if (f == NULL) {
        ESP_LOGE(TAG, "open for write failed");
        return false;
    }
    size_t written = fwrite(TEST_PAYLOAD, 1, strlen(TEST_PAYLOAD), f);
    fclose(f);
    if (written != strlen(TEST_PAYLOAD)) {
        ESP_LOGE(TAG, "short write: %d/%d bytes", (int)written, (int)strlen(TEST_PAYLOAD));
        return false;
    }

    f = fopen(TEST_FILE, "r");
    if (f == NULL) {
        ESP_LOGE(TAG, "open for read failed");
        return false;
    }
    char buf[64] = {0};
    size_t read = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);

    if (read != strlen(TEST_PAYLOAD) || strcmp(buf, TEST_PAYLOAD) != 0) {
        ESP_LOGE(TAG, "readback mismatch: got %d bytes: \"%s\"", (int)read, buf);
        return false;
    }

    ESP_LOGI(TAG, "readback OK: \"%s\"", buf);
    return true;
}

void app_main(void)
{
    lv_obj_t *scr = app_begin();
    if (scr == NULL) {
        ESP_LOGE(TAG, "app_begin failed, halting");
        return;
    }

    app_lock();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_t *label = app_text(scr, PANEL_CENTER_X, PANEL_CENTER_Y, "SD: mounting...", 0xFFFFFF, 0);
    app_unlock();

    bool ok = (bsp_sd_init() == ESP_OK) && run_readwrite_test();
    bsp_sd_deinit();

    app_lock();
    if (ok) {
        app_set_color(label, 0x33CC33);
        app_text_set(label, "SD: PASS");
    } else {
        app_set_color(label, 0xCC3333);
        app_text_set(label, "SD: FAIL (see log)");
    }
    app_unlock();

    ESP_LOGI(TAG, "sd read/write test: %s", ok ? "PASS" : "FAIL");
}
