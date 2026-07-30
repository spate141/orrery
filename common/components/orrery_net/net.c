#include "orrery_net.h"

#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

static const char *TAG = "net";

// Backoff schedule for reconnect attempts: 1,2,4,8,16,30,30,30... Never
// busy-retries -- a wrong password or a down router with immediate retry
// is a log flood and, on real hardware, a heat/battery problem for no
// benefit (the AP isn't coming back faster because we asked more often).
#define NET_BACKOFF_MAX_MS  30000
#define NET_BACKOFF_BASE_MS 1000
#define NET_BACKOFF_MAX_SHIFT 5 // 1000 << 5 = 32000, clamped to 30000 below

static net_status_fn s_cb = NULL;
static net_state_t s_state = NET_STATE_IDLE;
static char s_ip[16] = "0.0.0.0";
static int s_attempt = 0;
static esp_timer_handle_t s_retry_timer = NULL;
static esp_netif_t *s_netif = NULL;

static const char *disconnect_reason_str(uint8_t reason)
{
    // Subset of wifi_err_reason_t worth distinguishing on a debug screen;
    // everything else collapses to a generic string rather than growing
    // this table to match the full enum.
    switch (reason) {
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
        return "AUTH_FAIL";
    case WIFI_REASON_NO_AP_FOUND:
        return "NO_AP_FOUND";
    case WIFI_REASON_ASSOC_LEAVE:
        return "DISCONNECTED";
    case WIFI_REASON_BEACON_TIMEOUT:
        return "BEACON_TIMEOUT";
    default:
        return "LOST_CONN";
    }
}

static void notify(net_state_t state, const char *reason)
{
    s_state = state;
    if (s_cb != NULL) {
        s_cb(state, s_ip, s_attempt, reason);
    }
}

static void retry_timer_cb(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "reconnect attempt %d", s_attempt);
    esp_wifi_connect();
}

static void arm_retry(const char *reason)
{
    s_attempt++;
    notify(NET_STATE_RETRYING, reason);

    int shift = s_attempt - 1;
    if (shift > NET_BACKOFF_MAX_SHIFT) {
        shift = NET_BACKOFF_MAX_SHIFT;
    }
    uint32_t delay_ms = NET_BACKOFF_BASE_MS << shift;
    if (delay_ms > NET_BACKOFF_MAX_MS) {
        delay_ms = NET_BACKOFF_MAX_MS;
    }
    esp_timer_start_once(s_retry_timer, (uint64_t)delay_ms * 1000);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
        notify(NET_STATE_CONNECTING, NULL);
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *)data;
        strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
        ESP_LOGW(TAG, "disconnected, reason=%d", d->reason);
        arm_retry(disconnect_reason_str(d->reason));
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *evt = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&evt->ip_info.ip));
        s_attempt = 0;
        ESP_LOGI(TAG, "got ip: %s", s_ip);
        notify(NET_STATE_CONNECTED, NULL);
    }
}

static esp_err_t nvs_init_or_erase(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "nvs partition needs erase, retrying");
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

esp_err_t net_wifi_begin(const char *ssid, const char *password, const char *hostname, net_status_fn cb)
{
    s_cb = cb;

    esp_err_t err = nvs_init_or_erase();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_netif_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) { // INVALID_STATE = already created
        ESP_LOGE(TAG, "esp_event_loop_create_default failed: %s", esp_err_to_name(err));
        return err;
    }

    s_netif = esp_netif_create_default_wifi_sta();
    if (s_netif == NULL) {
        ESP_LOGE(TAG, "esp_netif_create_default_wifi_sta failed");
        return ESP_FAIL;
    }
    if (hostname != NULL) {
        esp_netif_set_hostname(s_netif, hostname);
    }

    const esp_timer_create_args_t timer_args = {
        .callback = retry_timer_cb,
        .name = "net_retry",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&timer_args, &s_retry_timer), TAG, "esp_timer_create failed");

    ESP_RETURN_ON_ERROR(
        esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL), TAG,
        "wifi event handler register failed");
    ESP_RETURN_ON_ERROR(
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL), TAG,
        "ip event handler register failed");

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_cfg), TAG, "esp_wifi_init failed");

    // Credentials come from the experience's gitignored wifi_secrets.h
    // every boot; RAM-only storage means nothing sensitive is written to
    // flash and there's no stale-credential class of bug across reflashes.
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "esp_wifi_set_storage failed");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "esp_wifi_set_mode failed");

    wifi_config_t wifi_cfg = {0};
    strlcpy((char *)wifi_cfg.sta.ssid, ssid, sizeof(wifi_cfg.sta.ssid));
    strlcpy((char *)wifi_cfg.sta.password, password, sizeof(wifi_cfg.sta.password));
    wifi_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg), TAG, "esp_wifi_set_config failed");

    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "esp_wifi_start failed");

    // MIN_MODEM: WIFI_PS_NONE keeps the radio hot for no latency benefit
    // at our traffic level (a few POSTs a minute); WIFI_PS_MAX_MODEM can
    // add a DTIM-interval of latency to an inbound POST, which reads as
    // the display lagging. MIN_MODEM is the default for a reason.
    esp_wifi_set_ps(WIFI_PS_MIN_MODEM);

    return ESP_OK;
}

net_state_t net_wifi_state(void)
{
    return s_state;
}

const char *net_wifi_ip(void)
{
    return s_ip;
}

int8_t net_wifi_rssi(void)
{
    if (s_state != NET_STATE_CONNECTED) {
        return 0;
    }
    wifi_ap_record_t rec;
    if (esp_wifi_sta_get_ap_info(&rec) != ESP_OK) {
        return 0;
    }
    return rec.rssi;
}
