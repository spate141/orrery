#include "status_model.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

static const char *TAG = "status_model";

// TTLs, all in microseconds (esp_timer_get_time()'s unit). A single Bash
// call can legitimately run minutes with no hook traffic between
// PreToolUse and PostToolUse, so the working->stale timeout has to be
// longer than "this looks slow" and shorter than "leave a ghost spinner
// on screen all night".
#define STATUS_TOOL_STALE_US   (120ULL * 1000000ULL)
#define STATUS_STALE_REMOVE_US (180ULL * 1000000ULL)
#define STATUS_DONE_HOLD_US    (8ULL * 1000000ULL)
#define STATUS_IDLE_EXPIRE_US  (30ULL * 60 * 1000000ULL)
// When two or more sessions are tied at the same top-priority state,
// there is genuinely no single right answer for which one deserves the
// screen -- both need you. Rotate among just the tied set instead of
// picking arbitrarily and freezing there.
#define STATUS_TIE_ROTATE_US (4ULL * 1000000ULL)

#define STATUS_QUEUE_DEPTH 12

// The one queue every producer (the HTTP handler task, the WiFi event
// task via status_model_push_net_event) writes into, and the one
// consumer (status_model_pump, called only from the LVGL pump timer)
// reads from. xQueueSend is always called with timeout 0 -- a wedged LVGL
// task must never be able to block the HTTP task or the WiFi task; losing
// a status update under a burst is fine, deadlocking is not.
typedef struct {
    bool is_net;
    union {
        status_event_t hook;
        struct {
            net_state_t state;
            char ip[16];
            int attempt;
            char reason[STATUS_REASON_LEN];
        } net;
    };
} queue_item_t;

static QueueHandle_t s_queue;

// Guards s_sessions and the net_* statics below. NOT on the hot
// event-ingestion path (status_model_push_event/push_net_event never
// touch it) -- it's taken only by status_model_pump (briefly, once per
// 200ms tick) and by status_model_snapshot (the GET /sessions debug read,
// called from the httpd task). This is a deliberate, scoped exception to
// "the model has a single writer": that rule is about keeping the hot
// path lock-free, not about forbidding a debug endpoint from taking a
// short, essentially-uncontended mutex to avoid reading a torn record.
static SemaphoreHandle_t s_table_mutex;

static status_session_t s_sessions[STATUS_MAX_SESSIONS];

static net_state_t s_net_state = NET_STATE_IDLE;
static char s_net_ip[16] = "0.0.0.0";
static int s_net_attempt = 0;
static char s_net_reason[STATUS_REASON_LEN] = "";

void status_model_init(void)
{
    s_queue = xQueueCreate(STATUS_QUEUE_DEPTH, sizeof(queue_item_t));
    s_table_mutex = xSemaphoreCreateMutex();
    memset(s_sessions, 0, sizeof(s_sessions));
}

bool status_model_push_event(const status_event_t *ev)
{
    queue_item_t item = {.is_net = false, .hook = *ev};
    return xQueueSend(s_queue, &item, 0) == pdTRUE;
}

bool status_model_push_net_event(net_state_t state, const char *ip, int attempt, const char *reason)
{
    queue_item_t item = {.is_net = true};
    item.net.state = state;
    strlcpy(item.net.ip, ip ? ip : "0.0.0.0", sizeof(item.net.ip));
    item.net.attempt = attempt;
    strlcpy(item.net.reason, reason ? reason : "", sizeof(item.net.reason));
    return xQueueSend(s_queue, &item, 0) == pdTRUE;
}

static int find_session(const char *id)
{
    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        if (s_sessions[i].in_use && strncmp(s_sessions[i].id, id, STATUS_SESSION_LEN - 1) == 0) {
            return i;
        }
    }
    return -1;
}

// Finds a free slot, or evicts the lowest-priority / oldest-last-seen
// occupant to make room. Never evicts an ST_APPROVAL session -- that's
// the one state where losing the entry silently would defeat the whole
// point of the display. Returns -1 only when the table is entirely full
// of approvals waiting on a human, which should be rare enough that
// dropping the new event and logging is the right call.
static int evict_and_slot(void)
{
    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        if (!s_sessions[i].in_use) {
            return i;
        }
    }

    int victim = -1;
    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        if (s_sessions[i].state == ST_APPROVAL) {
            continue;
        }
        if (victim < 0 || s_sessions[i].state < s_sessions[victim].state ||
            (s_sessions[i].state == s_sessions[victim].state &&
             s_sessions[i].last_seen_us < s_sessions[victim].last_seen_us)) {
            victim = i;
        }
    }
    if (victim < 0) {
        ESP_LOGW(TAG, "session table full of approvals, dropping new session");
        return -1;
    }
    ESP_LOGW(TAG, "session table full, evicting '%s' (state=%d) for a new session", s_sessions[victim].id,
             s_sessions[victim].state);
    return victim;
}

static void set_state(status_session_t *s, status_state_t new_state, uint64_t now)
{
    if (s->state != new_state) {
        s->state = new_state;
        s->state_since_us = now;
    }
}

static void apply_hook_event(const status_event_t *ev, uint64_t now)
{
    if (ev->session[0] == '\0') {
        ESP_LOGW(TAG, "event with no session id, dropping");
        return;
    }

    if (ev->hook == HOOK_EV_SESSION_END) {
        int idx = find_session(ev->session);
        if (idx >= 0) {
            memset(&s_sessions[idx], 0, sizeof(s_sessions[idx]));
        }
        return;
    }

    int idx = find_session(ev->session);
    if (idx < 0) {
        idx = evict_and_slot();
        if (idx < 0) {
            return;
        }
        memset(&s_sessions[idx], 0, sizeof(s_sessions[idx]));
        strlcpy(s_sessions[idx].id, ev->session, sizeof(s_sessions[idx].id));
        s_sessions[idx].in_use = true;
        s_sessions[idx].state = ST_UNKNOWN;
        s_sessions[idx].state_since_us = now;
    }
    status_session_t *s = &s_sessions[idx];

    if (ev->project[0] != '\0') {
        strlcpy(s->project, ev->project, sizeof(s->project));
    }

    switch (ev->hook) {
    case HOOK_EV_SESSION_START:
        set_state(s, ST_IDLE, now);
        s->tool[0] = '\0';
        s->detail[0] = '\0';
        break;
    case HOOK_EV_USER_PROMPT_SUBMIT:
        set_state(s, ST_WORKING, now);
        s->tool[0] = '\0';
        strlcpy(s->detail, ev->detail, sizeof(s->detail));
        break;
    case HOOK_EV_PRE_TOOL_USE:
        set_state(s, ST_TOOL, now);
        strlcpy(s->tool, ev->tool, sizeof(s->tool));
        strlcpy(s->detail, ev->detail, sizeof(s->detail));
        break;
    case HOOK_EV_POST_TOOL_USE:
        set_state(s, ST_WORKING, now);
        s->tool[0] = '\0'; // detail is intentionally left as-is
        break;
    case HOOK_EV_PERMISSION_REQUEST:
        set_state(s, ST_APPROVAL, now);
        if (ev->tool[0] != '\0') {
            strlcpy(s->tool, ev->tool, sizeof(s->tool));
        }
        if (ev->detail[0] != '\0') {
            strlcpy(s->detail, ev->detail, sizeof(s->detail));
        }
        break;
    case HOOK_EV_NOTIFICATION:
        if (ev->notif == NOTIF_PERMISSION_PROMPT) {
            set_state(s, ST_APPROVAL, now);
            if (ev->tool[0] != '\0') {
                strlcpy(s->tool, ev->tool, sizeof(s->tool));
            }
            if (ev->detail[0] != '\0') {
                strlcpy(s->detail, ev->detail, sizeof(s->detail));
            }
        } else if (ev->notif == NOTIF_IDLE_PROMPT) {
            set_state(s, ST_WAITING, now);
        }
        // NOTIF_OTHER: no state change, just the last_seen_us refresh below.
        break;
    case HOOK_EV_STOP:
        set_state(s, ev->stop_abnormal ? ST_ERROR : ST_DONE, now);
        s->tool[0] = '\0';
        break;
    default:
        break;
    }

    s->last_seen_us = now;
}

static void tick_ttls(uint64_t now)
{
    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        status_session_t *s = &s_sessions[i];
        if (!s->in_use) {
            continue;
        }

        if (s->state == ST_TOOL || s->state == ST_WORKING) {
            uint64_t age = now - s->last_seen_us;
            if (age > STATUS_TOOL_STALE_US + STATUS_STALE_REMOVE_US) {
                memset(s, 0, sizeof(*s));
            } else if (age > STATUS_TOOL_STALE_US && s->state != ST_STALE) {
                set_state(s, ST_STALE, now);
            }
        } else if (s->state == ST_STALE) {
            if (now - s->last_seen_us > STATUS_TOOL_STALE_US + STATUS_STALE_REMOVE_US) {
                memset(s, 0, sizeof(*s));
            }
        } else if (s->state == ST_DONE) {
            if (now - s->state_since_us > STATUS_DONE_HOLD_US) {
                set_state(s, ST_IDLE, now);
            }
        } else if (s->in_use && now - s->last_seen_us > STATUS_IDLE_EXPIRE_US) {
            // Catches ST_IDLE / ST_WAITING / ST_APPROVAL / ST_ERROR / ST_UNKNOWN.
            memset(s, 0, sizeof(*s));
        }
    }
}

static void build_view(status_view_t *out, uint64_t now)
{
    memset(out, 0, sizeof(*out));

    status_state_t board_state = ST_UNKNOWN;
    int dot_session_idx[STATUS_MAX_SESSIONS];

    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        if (!s_sessions[i].in_use) {
            continue;
        }
        out->n_total++;
        switch (s_sessions[i].state) {
        case ST_WORKING:
        case ST_TOOL:
            out->n_working++;
            break;
        case ST_APPROVAL:
            out->n_approval++;
            break;
        case ST_WAITING:
            out->n_waiting++;
            break;
        case ST_DONE:
            out->n_done++;
            break;
        case ST_ERROR:
        case ST_STALE:
            out->n_error++;
            break;
        default:
            break;
        }
        if (s_sessions[i].state > board_state) {
            board_state = s_sessions[i].state;
        }
        dot_session_idx[out->dot_count] = i;
        out->dot_state[out->dot_count] = s_sessions[i].state;
        out->dot_count++;
    }
    out->board_state = board_state;

    if (board_state != ST_UNKNOWN) {
        // GCC can't prove n_candidates >= 1 here even though board_state
        // was itself computed as the max over the same session set (so
        // at least one session's state equals it) -- zero-init sidesteps
        // the -Werror=maybe-uninitialized false positive without
        // weakening the logic.
        int candidates[STATUS_MAX_SESSIONS] = {0};
        int n_candidates = 0;
        for (int d = 0; d < out->dot_count; d++) {
            if (out->dot_state[d] == board_state) {
                candidates[n_candidates++] = dot_session_idx[d];
            }
        }
        int pick = candidates[0];
        if (n_candidates > 1) {
            pick = candidates[(now / STATUS_TIE_ROTATE_US) % n_candidates];
        }
        out->has_focus = true;
        out->focus = s_sessions[pick];
        for (int d = 0; d < out->dot_count; d++) {
            if (dot_session_idx[d] == pick) {
                out->dot_is_focus[d] = true;
            }
        }
    }
}

void status_model_pump(status_view_t *out)
{
    uint64_t now = (uint64_t)esp_timer_get_time();

    queue_item_t item;
    while (xQueueReceive(s_queue, &item, 0) == pdTRUE) {
        xSemaphoreTake(s_table_mutex, portMAX_DELAY);
        if (item.is_net) {
            s_net_state = item.net.state;
            strlcpy(s_net_ip, item.net.ip, sizeof(s_net_ip));
            s_net_attempt = item.net.attempt;
            strlcpy(s_net_reason, item.net.reason, sizeof(s_net_reason));
        } else {
            apply_hook_event(&item.hook, now);
        }
        xSemaphoreGive(s_table_mutex);
    }

    xSemaphoreTake(s_table_mutex, portMAX_DELAY);
    tick_ttls(now);
    build_view(out, now);
    out->net_state = s_net_state;
    strlcpy(out->net_ip, s_net_ip, sizeof(out->net_ip));
    out->net_attempt = s_net_attempt;
    strlcpy(out->net_reason, s_net_reason, sizeof(out->net_reason));
    xSemaphoreGive(s_table_mutex);
}

void status_model_snapshot(status_session_t *out, int max, int *count)
{
    xSemaphoreTake(s_table_mutex, portMAX_DELAY);
    int n = 0;
    for (int i = 0; i < STATUS_MAX_SESSIONS && n < max; i++) {
        if (s_sessions[i].in_use) {
            out[n++] = s_sessions[i];
        }
    }
    xSemaphoreGive(s_table_mutex);
    *count = n;
}

int status_model_session_count(void)
{
    xSemaphoreTake(s_table_mutex, portMAX_DELAY);
    int n = 0;
    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        if (s_sessions[i].in_use) {
            n++;
        }
    }
    xSemaphoreGive(s_table_mutex);
    return n;
}

void status_model_clear_all(void)
{
    xSemaphoreTake(s_table_mutex, portMAX_DELAY);
    memset(s_sessions, 0, sizeof(s_sessions));
    xSemaphoreGive(s_table_mutex);
}

const char *status_state_name(status_state_t state)
{
    switch (state) {
    case ST_DONE:
        return "DONE";
    case ST_IDLE:
        return "IDLE";
    case ST_WORKING:
        return "WORKING";
    case ST_TOOL:
        return "TOOL";
    case ST_STALE:
        return "STALE";
    case ST_ERROR:
        return "ERROR";
    case ST_WAITING:
        return "WAITING";
    case ST_APPROVAL:
        return "APPROVAL";
    default:
        return "UNKNOWN";
    }
}

status_state_t status_model_map_event_state(hook_event_t hook, notif_type_t notif, bool stop_abnormal)
{
    switch (hook) {
    case HOOK_EV_SESSION_START:
        return ST_IDLE;
    case HOOK_EV_USER_PROMPT_SUBMIT:
        return ST_WORKING;
    case HOOK_EV_PRE_TOOL_USE:
        return ST_TOOL;
    case HOOK_EV_POST_TOOL_USE:
        return ST_WORKING;
    case HOOK_EV_PERMISSION_REQUEST:
        return ST_APPROVAL;
    case HOOK_EV_NOTIFICATION:
        if (notif == NOTIF_PERMISSION_PROMPT) {
            return ST_APPROVAL;
        }
        if (notif == NOTIF_IDLE_PROMPT) {
            return ST_WAITING;
        }
        return ST_UNKNOWN;
    case HOOK_EV_STOP:
        return stop_abnormal ? ST_ERROR : ST_DONE;
    default:
        return ST_UNKNOWN;
    }
}
