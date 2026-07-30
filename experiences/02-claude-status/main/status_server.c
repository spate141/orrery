#include "status_server.h"

#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orrery_net.h"
#include "status_model.h"
#include "status_types.h"

static const char *TAG = "status_server";

// The device never trusts the host's own truncation of tool_input --
// content_len over this is rejected before a single byte is parsed, so a
// stray 200KB Write payload bounces instead of sitting in a stack buffer.
#define STATUS_SERVER_MAX_BODY 1536

static httpd_handle_t s_server = NULL;

static bool json_get_str(const cJSON *root, const char *key, char *out, size_t out_size)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        out[0] = '\0';
        return false;
    }
    strlcpy(out, item->valuestring, out_size);
    return true;
}

static hook_event_t parse_hook(const char *s)
{
    if (strcmp(s, "SessionStart") == 0) {
        return HOOK_EV_SESSION_START;
    }
    if (strcmp(s, "UserPromptSubmit") == 0) {
        return HOOK_EV_USER_PROMPT_SUBMIT;
    }
    if (strcmp(s, "PreToolUse") == 0) {
        return HOOK_EV_PRE_TOOL_USE;
    }
    if (strcmp(s, "PostToolUse") == 0) {
        return HOOK_EV_POST_TOOL_USE;
    }
    if (strcmp(s, "PermissionRequest") == 0) {
        return HOOK_EV_PERMISSION_REQUEST;
    }
    if (strcmp(s, "Notification") == 0) {
        return HOOK_EV_NOTIFICATION;
    }
    if (strcmp(s, "Stop") == 0) {
        return HOOK_EV_STOP;
    }
    if (strcmp(s, "SessionEnd") == 0) {
        return HOOK_EV_SESSION_END;
    }
    // Unrecognized event name: treat as a harmless presence pulse rather
    // than a hard error, so a host script newer than this firmware
    // doesn't get 400s for an event type we haven't learned yet.
    return HOOK_EV_UNKNOWN;
}

static notif_type_t parse_notif(const char *s)
{
    if (s[0] == '\0') {
        return NOTIF_NONE;
    }
    if (strcmp(s, "permission_prompt") == 0) {
        return NOTIF_PERMISSION_PROMPT;
    }
    if (strcmp(s, "idle_prompt") == 0) {
        return NOTIF_IDLE_PROMPT;
    }
    return NOTIF_OTHER;
}

static esp_err_t send_json(httpd_req_t *req, cJSON *root, int status_code)
{
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == NULL) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    switch (status_code) {
    case 400:
        httpd_resp_set_status(req, "400 Bad Request");
        break;
    case 413:
        httpd_resp_set_status(req, "413 Payload Too Large");
        break;
    case 503:
        httpd_resp_set_status(req, "503 Service Unavailable");
        break;
    default:
        httpd_resp_set_status(req, "200 OK");
        break;
    }
    esp_err_t err = httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN);
    free(text);
    return err;
}

static esp_err_t send_error(httpd_req_t *req, int status_code, const char *msg)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", false);
    cJSON_AddStringToObject(root, "err", msg);
    return send_json(req, root, status_code);
}

// Reads the whole body into `buf` (capacity buf_size, NUL-terminated on
// success). On oversize or a recv error, sends the appropriate response
// itself and returns ESP_FAIL -- callers should just propagate that up
// without sending anything more.
static esp_err_t recv_body(httpd_req_t *req, char *buf, size_t buf_size, int *out_len)
{
    if ((size_t)req->content_len > buf_size - 1) {
        send_error(req, 413, "payload too large");
        return ESP_FAIL;
    }
    int total = 0;
    while (total < req->content_len) {
        int r = httpd_req_recv(req, buf + total, req->content_len - total);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            send_error(req, 400, "recv failed");
            return ESP_FAIL;
        }
        total += r;
    }
    buf[total] = '\0';
    *out_len = total;
    return ESP_OK;
}

static esp_err_t get_root_handler(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "device", "orrery");
    cJSON_AddStringToObject(root, "experience", "02-claude-status");
    cJSON_AddNumberToObject(root, "api", 1);
    cJSON_AddStringToObject(root, "ip", net_wifi_ip());
    cJSON_AddNumberToObject(root, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(root, "sessions", status_model_session_count());
    // The whole internal-RAM budget argument in this experience's README
    // rests on estimates; these two fields are what let it be checked
    // live, in the field, weeks later, without a serial cable.
    cJSON_AddNumberToObject(root, "heap_internal_free", (double)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(root, "heap_internal_min",
                             (double)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(root, "rssi", net_wifi_rssi());
    return send_json(req, root, 200);
}

static esp_err_t post_event_handler(httpd_req_t *req)
{
    char body[STATUS_SERVER_MAX_BODY + 1];
    int len = 0;
    if (recv_body(req, body, sizeof(body), &len) != ESP_OK) {
        return ESP_OK; // recv_body already sent the error response
    }

    // Not cJSON_Parse: httpd_req_recv does not guarantee a NUL-terminated
    // buffer boundary matches content_len in every case, and
    // ParseWithLength is the documented way to hand cJSON an explicit
    // length instead of relying on a NUL it didn't write.
    cJSON *root = cJSON_ParseWithLength(body, len);
    if (root == NULL) {
        return send_error(req, 400, "bad json");
    }

    char event_str[24] = "";
    json_get_str(root, "event", event_str, sizeof(event_str));
    if (event_str[0] == '\0') {
        cJSON_Delete(root);
        return send_error(req, 400, "missing event");
    }

    status_event_t ev = {0};
    ev.hook = parse_hook(event_str);

    char notif_str[24] = "";
    json_get_str(root, "notif", notif_str, sizeof(notif_str));
    ev.notif = parse_notif(notif_str);

    json_get_str(root, "session", ev.session, sizeof(ev.session));
    json_get_str(root, "project", ev.project, sizeof(ev.project));
    json_get_str(root, "tool", ev.tool, sizeof(ev.tool));
    json_get_str(root, "detail", ev.detail, sizeof(ev.detail));

    char stop_reason[24] = "";
    json_get_str(root, "stop_reason", stop_reason, sizeof(stop_reason));
    // "end_turn" is the normal, expected way a turn ends; anything else
    // non-empty (max_tokens, stop_sequence, or a value we don't know
    // about yet) surfaces as ST_ERROR so a genuinely abnormal stop is
    // visible rather than silently rendered as a plain DONE. This is the
    // one mapping decision documented as least certain -- see this
    // experience's README -- and deliberately a single line to adjust.
    bool stop_abnormal = stop_reason[0] != '\0' && strcmp(stop_reason, "end_turn") != 0;
    ev.stop_abnormal = stop_abnormal;

    cJSON_Delete(root);

    if (ev.session[0] == '\0') {
        return send_error(req, 400, "missing session");
    }

    if (!status_model_push_event(&ev)) {
        return send_error(req, 503, "busy");
    }

    // The mapped state here is a pure function of the event shape, not
    // the actual post-application state (that happens later, on the LVGL
    // pump). It's still the single most useful piece of curl-debuggable
    // feedback: it's exactly how a mapping bug in status_model.c would
    // show up.
    status_state_t mapped = status_model_map_event_state(ev.hook, ev.notif, ev.stop_abnormal);
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    if (mapped == ST_UNKNOWN) {
        cJSON_AddNullToObject(resp, "state");
    } else {
        cJSON_AddStringToObject(resp, "state", status_state_name(mapped));
    }
    cJSON_AddNumberToObject(resp, "sessions", status_model_session_count());
    return send_json(req, resp, 200);
}

static esp_err_t get_sessions_handler(httpd_req_t *req)
{
    status_session_t sessions[STATUS_MAX_SESSIONS];
    int count = 0;
    status_model_snapshot(sessions, STATUS_MAX_SESSIONS, &count);
    uint64_t now = (uint64_t)esp_timer_get_time();

    // Board-wide max state, recomputed locally (not via status_model_pump,
    // which also drains the queue -- this handler must be side-effect
    // free). is_focus here ignores the tie-rotation status_model_pump
    // applies for the on-screen view; good enough for a debug dump.
    status_state_t max_state = ST_UNKNOWN;
    for (int i = 0; i < count; i++) {
        if (sessions[i].state > max_state) {
            max_state = sessions[i].state;
        }
    }

    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < count; i++) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "id", sessions[i].id);
        cJSON_AddStringToObject(item, "project", sessions[i].project);
        cJSON_AddStringToObject(item, "state", status_state_name(sessions[i].state));
        cJSON_AddStringToObject(item, "tool", sessions[i].tool);
        cJSON_AddStringToObject(item, "detail", sessions[i].detail);
        cJSON_AddNumberToObject(item, "elapsed_s", (double)((now - sessions[i].state_since_us) / 1000000));
        cJSON_AddNumberToObject(item, "age_s", (double)((now - sessions[i].last_seen_us) / 1000000));
        cJSON_AddBoolToObject(item, "is_focus", sessions[i].state == max_state && max_state != ST_UNKNOWN);
        cJSON_AddItemToArray(arr, item);
    }
    return send_json(req, arr, 200);
}

static esp_err_t post_clear_handler(httpd_req_t *req)
{
    status_model_clear_all();
    cJSON *resp = cJSON_CreateObject();
    cJSON_AddBoolToObject(resp, "ok", true);
    return send_json(req, resp, 200);
}

esp_err_t status_server_start(void)
{
    if (s_server != NULL) {
        ESP_LOGW(TAG, "status_server_start called again, ignoring (server already running)");
        return ESP_OK;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    // Deltas from the default, all deliberate -- see this experience's
    // README for the full reasoning on each.
    cfg.stack_size = 6144;      // 4096 is tight with cJSON recursion + a 1.5KB body on the stack
    cfg.max_uri_handlers = 6;   // we register 4; no reason to pay for the default 8
    cfg.max_open_sockets = 4;
    cfg.lru_purge_enable = true;  // a half-open socket from a dead WSL session must never wedge the server
    cfg.recv_wait_timeout = 3;
    cfg.send_wait_timeout = 3;
    cfg.keep_alive_enable = false; // hooks are one-shot POSTs; keepalive would just hold sockets open
    // Below the LVGL task's priority (4, set by esp_lvgl_port) so network
    // traffic can never starve the display -- the panel staying smooth
    // matters more than shaving milliseconds off a fire-and-forget POST.
    cfg.task_priority = tskIDLE_PRIORITY + 3;

    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    static const httpd_uri_t root_uri = {.uri = "/", .method = HTTP_GET, .handler = get_root_handler};
    static const httpd_uri_t event_uri = {.uri = "/event", .method = HTTP_POST, .handler = post_event_handler};
    static const httpd_uri_t sessions_uri = {
        .uri = "/sessions", .method = HTTP_GET, .handler = get_sessions_handler};
    static const httpd_uri_t clear_uri = {.uri = "/clear", .method = HTTP_POST, .handler = post_clear_handler};

    httpd_register_uri_handler(s_server, &root_uri);
    httpd_register_uri_handler(s_server, &event_uri);
    httpd_register_uri_handler(s_server, &sessions_uri);
    httpd_register_uri_handler(s_server, &clear_uri);

    ESP_LOGI(TAG, "http server started");
    return ESP_OK;
}
