#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// orrery_net: WiFi station bring-up, shared across any experience that
// needs a network connection. Kept out of orrery_bsp (which every
// experience links, including offline ones like 01-breathing-ring -- no
// reason to drag esp_wifi/lwIP into a binary that never uses them) and out
// of orrery_app (that's the LVGL drawing layer, not networking).
//
// The HTTP server itself does NOT live here: it's ~10 lines to start, and
// all the value is in the routes, which are application-specific. Each
// networked experience owns its own server and routes; promote that too if
// a third one wants the same shape.
//
// net_status_fn is invoked from the system event task (WIFI_EVENT/IP_EVENT
// handlers), not from the LVGL task. Any callback passed to
// net_wifi_begin() must not block and must not touch lv_obj_t/lv_anim_t
// directly -- hand off through a queue and let an lv_timer apply it, the
// same rule orrery_app's header states for app_lock()/app_unlock().

typedef enum {
    NET_STATE_IDLE,        // before net_wifi_begin() is called
    NET_STATE_CONNECTING,  // associating / waiting for DHCP
    NET_STATE_CONNECTED,   // has an IP
    NET_STATE_RETRYING,    // lost connection or failed, backing off
} net_state_t;

// Fired on every state change. `ip` is "0.0.0.0" unless state is
// NET_STATE_CONNECTED. `attempt` is the reconnect attempt counter (0 on
// first connect and after a successful connect); `reason` is a short
// human-readable disconnect reason (e.g. "AUTH_FAIL", "NO_AP_FOUND") valid
// only when state is NET_STATE_RETRYING, otherwise NULL.
typedef void (*net_status_fn)(net_state_t state, const char *ip, int attempt, const char *reason);

// Initializes NVS (erasing and retrying once on ESP_ERR_NVS_NO_FREE_PAGES /
// ESP_ERR_NVS_NEW_VERSION_FOUND, the standard ESP-IDF pattern), esp_netif,
// the default event loop, and esp_wifi in station mode; kicks off the
// first connection attempt and returns immediately -- this does not block
// waiting for an IP. `cb` may be NULL. Safe to call once at startup, after
// app_begin() (so the panel is already up and can show "connecting").
esp_err_t net_wifi_begin(const char *ssid, const char *password, const char *hostname, net_status_fn cb);

net_state_t net_wifi_state(void);

// "0.0.0.0" until NET_STATE_CONNECTED at least once. Points at a static
// buffer -- copy it if you need to hold onto the value past the next
// net_status_fn callback.
const char *net_wifi_ip(void);

// 0 if not connected or RSSI isn't available yet.
int8_t net_wifi_rssi(void);
