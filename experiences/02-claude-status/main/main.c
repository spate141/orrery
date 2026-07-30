#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "orrery_app.h"
#include "orrery_net.h"
#include "status_model.h"
#include "status_server.h"
#include "status_types.h"
#include "status_ui.h"

// wifi_secrets.h is gitignored -- copy main/wifi_secrets.h.example to
// main/wifi_secrets.h and fill in your 2.4GHz network's credentials.
// Guarded with __has_include so a fresh clone fails at compile time with
// a sentence instead of a bare "file not found".
#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#else
#error "Copy main/wifi_secrets.h.example to main/wifi_secrets.h and fill in your 2.4GHz WiFi credentials. See this experience's README."
#endif

// Static IP is optional -- see wifi_secrets.h.example. Leaving
// WIFI_STATIC_IP undefined keeps the DHCP behavior unchanged.
#if defined(WIFI_STATIC_IP) && !(defined(WIFI_STATIC_GATEWAY) && defined(WIFI_STATIC_NETMASK))
#error "WIFI_STATIC_IP also needs WIFI_STATIC_GATEWAY and WIFI_STATIC_NETMASK defined in wifi_secrets.h."
#endif

#if defined(WIFI_STATIC_IP)
#ifndef WIFI_STATIC_DNS
#define WIFI_STATIC_DNS NULL
#endif
static const net_static_ip_t s_static_ip = {
    .ip = WIFI_STATIC_IP,
    .gateway = WIFI_STATIC_GATEWAY,
    .netmask = WIFI_STATIC_NETMASK,
    .dns = WIFI_STATIC_DNS,
};
#define STATIC_IP_CFG (&s_static_ip)
#else
#define STATIC_IP_CFG NULL
#endif

static const char *TAG = "main";

static bool s_server_started = false;

// Three checkpoints matching this experience's README's internal-RAM
// budget analysis: after the display+LVGL buffer is up, after WiFi init
// (before association, so this catches esp_wifi_init itself failing),
// and after the first successful connect (the WPA-association peak has
// passed by then). GET / also reports these two numbers live, so the
// budget can be re-checked on a running board without a serial cable.
static void log_heap(const char *label)
{
    ESP_LOGI(TAG, "%s: heap_internal free=%u min=%u", label,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
}

// Runs on the system event task, not the LVGL task -- must not touch
// LVGL directly (see orrery_net.h's net_status_fn doc and this
// experience's README). Forwards through the same queue the HTTP handler
// uses; the LVGL pump timer applies it on the next tick.
static void on_net_status(net_state_t state, const char *ip, int attempt, const char *reason)
{
    status_model_push_net_event(state, ip, attempt, reason);

    // esp_http_server binds to all interfaces, so it only needs starting
    // once, on the first successful connect -- later reconnects/IP
    // changes don't require restarting it.
    if (state == NET_STATE_CONNECTED && !s_server_started) {
        s_server_started = true;
        status_server_start();
        log_heap("after first GOT_IP");
    }
}

// The ONLY function that mutates the model or touches the UI. Runs as an
// lv_timer, which esp_lvgl_port already runs with the LVGL lock held
// (verified against managed_components/espressif__esp_lvgl_port's
// lv_timer_handler() call site) -- so nothing here needs app_lock().
static void model_pump_cb(lv_timer_t *timer)
{
    (void)timer;
    status_view_t view;
    status_model_pump(&view);
    status_ui_render(&view);
}

void app_main(void)
{
    // Panel first, so there's never a black screen while WiFi comes up.
    lv_obj_t *scr = app_begin();
    if (scr == NULL) {
        ESP_LOGE(TAG, "app_begin failed, halting");
        return;
    }
    log_heap("after app_begin");

    app_lock();
    status_ui_init(scr);
    app_unlock();

    status_model_init();

    esp_err_t err = net_wifi_begin(WIFI_SSID, WIFI_PASSWORD, "orrery", STATIC_IP_CFG, on_net_status);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "net_wifi_begin failed: %s", esp_err_to_name(err));
    }
    log_heap("after net_wifi_begin");

    app_lock();
    lv_timer_create(model_pump_cb, 200, NULL);
    app_unlock();

    // Debug tool: press the board's BOOT button any time to dump a
    // screenshot over serial. See docs/screenshot.md. Static screens
    // (the ready card, idle) capture fine; the spin/breathe animations
    // can only be verified with eyes on the panel.
    app_enable_screenshot_button(scr);

    ESP_LOGI(TAG, "claude-status running");
}
