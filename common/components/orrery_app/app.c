#include "orrery_app.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "bsp_pins.h"
#include "bsp_rtc.h"
#include "display.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"

static const char *TAG = "app";

// Internal scale for the integer value LVGL's anim system carries through
// exec callbacks; app_animate divides this back down to a 0..1 float before
// calling the caller's fn, so the fixed-point scale never leaks into the
// public API.
#define APP_ANIM_SCALE 10000

typedef struct {
    lv_obj_t *target;
    app_anim_fn fn;
} app_anim_ctx_t;

lv_obj_t *app_begin(void)
{
    lv_disp_t *disp = display_init();
    if (disp == NULL) {
        ESP_LOGE(TAG, "display_init failed, halting");
        return NULL;
    }

    if (bsp_rtc_init() != ESP_OK) {
        ESP_LOGW(TAG, "bsp_rtc_init failed -- app_now() will report unknown time");
    }

    return lv_disp_get_scr_act(disp);
}

lv_obj_t *app_circle(lv_obj_t *parent, int x, int y, int radius, app_color_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(obj, radius * 2, radius * 2);
    lv_obj_set_style_radius(obj, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    app_set_pos(obj, x, y);
    return obj;
}

lv_obj_t *app_ring(lv_obj_t *parent, int x, int y, int radius, int stroke_width, app_color_t color)
{
    lv_obj_t *obj = lv_arc_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(obj, radius * 2, radius * 2);
    lv_arc_set_rotation(obj, 270);
    lv_arc_set_bg_angles(obj, 0, 360);
    lv_arc_set_range(obj, 0, 360);
    lv_arc_set_value(obj, 360);
    lv_obj_set_style_arc_width(obj, stroke_width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(obj, lv_color_hex(color), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(obj, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    app_set_pos(obj, x, y);
    return obj;
}

lv_obj_t *app_text(lv_obj_t *parent, int x, int y, const char *str, app_color_t color, int font_size)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_label_set_text(obj, str);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    if (font_size > 0) {
        lv_obj_set_style_text_font(obj, app_font(font_size), 0);
    }
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    app_set_pos(obj, x, y);
    return obj;
}

void app_text_set(lv_obj_t *obj, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    lv_label_set_text_vfmt(obj, fmt, ap);
    va_end(ap);
}

// Table of compiled-in Montserrat sizes, largest first, guarded so this
// compiles and behaves correctly whether or not an experience opted extra
// sizes in via CONFIG_LV_FONT_MONTSERRAT_<n>. 14px is always present (it's
// LVGL's own default), so the walk-down always finds something.
const lv_font_t *app_font(int size)
{
#if LV_FONT_MONTSERRAT_48
    if (size >= 48) {
        return &lv_font_montserrat_48;
    }
#endif
#if LV_FONT_MONTSERRAT_28
    if (size >= 28) {
        return &lv_font_montserrat_28;
    }
#endif
#if LV_FONT_MONTSERRAT_24
    if (size >= 24) {
        return &lv_font_montserrat_24;
    }
#endif
#if LV_FONT_MONTSERRAT_20
    if (size >= 20) {
        return &lv_font_montserrat_20;
    }
#endif
    return &lv_font_montserrat_14;
}

void app_set_pos(lv_obj_t *obj, int x, int y)
{
    // lv_obj_set_size (called by app_circle/app_ring right before this)
    // doesn't synchronously update what lv_obj_get_width/height read back --
    // without forcing a layout pass here, w/h can still read as 0, which
    // centers on (x,y) as a top-left corner instead of a true center and
    // shoves most of the shape off-screen. app_text already forced this
    // itself; centralizing it here means every app_* shape gets it, not
    // just the ones that remembered to ask.
    lv_obj_update_layout(obj);
    int w = lv_obj_get_width(obj);
    int h = lv_obj_get_height(obj);
    lv_obj_set_pos(obj, x - w / 2, y - h / 2);
}

void app_set_color(lv_obj_t *obj, app_color_t color)
{
    if (lv_obj_check_type(obj, &lv_arc_class)) {
        lv_obj_set_style_arc_color(obj, lv_color_hex(color), LV_PART_INDICATOR);
    } else if (lv_obj_check_type(obj, &lv_label_class)) {
        lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    } else {
        lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    }
}

static void app_anim_exec_cb(void *var, int32_t value)
{
    app_anim_ctx_t *ctx = (app_anim_ctx_t *)var;
    ctx->fn(ctx->target, (float)value / (float)APP_ANIM_SCALE);
}

static void app_anim_deleted_cb(lv_anim_t *a)
{
    free(a->var);
}

void app_animate(lv_obj_t *target, uint32_t duration_ms, bool repeat, app_anim_fn fn)
{
    app_anim_ctx_t *ctx = malloc(sizeof(app_anim_ctx_t));
    if (ctx == NULL) {
        ESP_LOGE(TAG, "app_animate: out of memory");
        return;
    }
    ctx->target = target;
    ctx->fn = fn;

    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, ctx);
    lv_anim_set_exec_cb(&a, app_anim_exec_cb);
    lv_anim_set_values(&a, 0, APP_ANIM_SCALE);
    lv_anim_set_time(&a, duration_ms);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_set_deleted_cb(&a, app_anim_deleted_cb);
    if (repeat) {
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    }
    lv_anim_start(&a);
}

void app_set_brightness(uint8_t brightness)
{
    display_set_brightness(brightness);
}

bool app_now(struct tm *out)
{
    return bsp_rtc_get_time(out);
}

void app_screenshot(lv_obj_t *obj)
{
    app_lock();
    lv_draw_buf_t *snap = lv_snapshot_take(obj, LV_COLOR_FORMAT_RGB565);
    app_unlock();

    if (snap == NULL) {
        ESP_LOGE(TAG, "app_screenshot: lv_snapshot_take failed");
        return;
    }

    // Row stride can exceed width*bytes-per-pixel (LVGL pads each row for
    // alignment), so the host needs it to decode correctly -- treating
    // data as tightly packed rows produces a sheared, wrapped-looking
    // image instead of a clean rectangle.
    printf("---SCREENSHOT-BEGIN %" PRIu32 " %" PRIu32 " %" PRIu32 "---\n",
           (uint32_t)snap->header.w, (uint32_t)snap->header.h, (uint32_t)snap->header.stride);

    // chunk_in must be a multiple of 3 -- mbedtls_base64_encode pads its
    // output to a multiple of 4 chars whenever the input isn't, which
    // would otherwise sprinkle '=' padding into the middle of the stream
    // instead of only at the very end.
    const size_t chunk_in = 2400;
    uint8_t out[4096];
    const uint8_t *p = snap->data;
    uint32_t remaining = snap->data_size;
    while (remaining > 0) {
        size_t take = remaining < chunk_in ? remaining : chunk_in;
        size_t out_len = 0;
        mbedtls_base64_encode(out, sizeof(out), &out_len, p, take);
        fwrite(out, 1, out_len, stdout);
        fputc('\n', stdout);
        p += take;
        remaining -= (uint32_t)take;
    }
    fflush(stdout);

    printf("---SCREENSHOT-END---\n");
    fflush(stdout);

    lv_draw_buf_destroy(snap);
}

// 50ms poll period: fast enough that a button press feels instant, slow
// enough that debounce is just "wait for one more low reading."
#define SCREENSHOT_BUTTON_POLL_MS 50

static void screenshot_button_task(void *arg)
{
    lv_obj_t *obj = (lv_obj_t *)arg;
    bool was_pressed = false;
    while (1) {
        bool pressed = gpio_get_level(BSP_BUTTON_PIN_BOOT) == 0; // active low
        if (pressed && !was_pressed) {
            ESP_LOGI(TAG, "BOOT button pressed, taking screenshot");
            app_screenshot(obj);
        }
        was_pressed = pressed;
        vTaskDelay(pdMS_TO_TICKS(SCREENSHOT_BUTTON_POLL_MS));
    }
}

void app_enable_screenshot_button(lv_obj_t *obj)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << BSP_BUTTON_PIN_BOOT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&cfg);
    // 4096 bytes crashed here (LoadProhibited, garbage-looking EXCVADDR --
    // the signature of a stack overflow, not a real null deref): the call
    // chain from app_screenshot's lv_snapshot_take through LVGL's layout
    // and style resolution (lv_obj_update_layout -> layout_update_core ->
    // calc_dynamic_width -> lv_obj_get_style_prop -> ...) goes many frames
    // deep and blew past a 4KB stack.
    xTaskCreate(screenshot_button_task, "screenshot_btn", 16384, obj, tskIDLE_PRIORITY + 1, NULL);
}

void app_lock(void)
{
    lvgl_port_lock(0);
}

void app_unlock(void)
{
    lvgl_port_unlock();
}
