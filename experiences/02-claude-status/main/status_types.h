#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "orrery_net.h"

// Shared types for the claude-status experience: the state enum, the
// per-session record shape, the wire-level event that crosses from the
// HTTP handler / net callback into the model, and the read-only view the
// model hands to the UI. No LVGL and no esp_http_server here on purpose --
// this header is included by status_model.c, status_ui.c, and
// status_server.c alike, so it has to stay neutral.

// Field widths. Small and fixed-size deliberately: the model holds up to
// STATUS_MAX_SESSIONS of these with no heap allocation anywhere (this
// firmware runs for days unattended; a fragmentation bug found at hour 40
// is not a fun one to chase).
#define STATUS_SESSION_LEN 13 // first 12 chars of a session_id (~48 bits, +NUL
#define STATUS_PROJECT_LEN 25 // basename(cwd), truncated host-side to 24 +NUL
#define STATUS_TOOL_LEN    17 // tool_name, truncated host-side to 16 +NUL
#define STATUS_DETAIL_LEN  73 // tool input / prompt, truncated host-side to 72 +NUL
#define STATUS_REASON_LEN  16 // WiFi disconnect reason string

#define STATUS_MAX_SESSIONS 6 // more dots than this stops being countable at a glance

// Ordered LOW -> HIGH priority. The ordering IS the precedence rule: when
// picking which session to put in "focus" on screen, or which color the
// board-wide ring shows, the state that compares greater wins. Keeping
// this as a single enum ordering (rather than scattered priority ifs)
// means the whole policy is this one list, reviewable in one place.
//
// Anything blocked on a human outranks anything the machine is doing,
// because the entire point of a status light across the room is
// answering "does this need me?" in under a second. ST_STALE outranks
// ST_TOOL/ST_WORKING so a session that died mid-tool-call shows a visible
// warning instead of spinning forever -- a lie is worse than a warning.
typedef enum {
    ST_UNKNOWN = 0,
    ST_DONE,     // Stop seen; holds STATUS_DONE_HOLD_MS then decays to ST_IDLE
    ST_IDLE,     // session alive, nothing running
    ST_WORKING,  // model is thinking (between UserPromptSubmit and a tool/Stop)
    ST_TOOL,     // a tool call is in flight
    ST_STALE,    // was WORKING/TOOL but no update in STATUS_STALE_MS
    ST_ERROR,    // Stop with an abnormal stop_reason
    ST_WAITING,  // Notification/idle_prompt: Claude is waiting on the human
    ST_APPROVAL, // PermissionRequest or Notification/permission_prompt
} status_state_t;

// One row of the session table.
typedef struct {
    char id[STATUS_SESSION_LEN];
    char project[STATUS_PROJECT_LEN];
    char tool[STATUS_TOOL_LEN]; // "" when no tool is currently running
    char detail[STATUS_DETAIL_LEN];
    status_state_t state;
    uint64_t state_since_us; // esp_timer_get_time() at the last STATE CHANGE
    uint64_t last_seen_us;   // esp_timer_get_time() at the last event, any kind
    bool in_use;
} status_session_t;

// Which hook event a status_event_t carries. Maps roughly 1:1 to Claude
// Code hook names; the event -> state mapping itself lives in
// status_model.c, not on the host, so fixing a mapping bug is a reflash
// rather than a change to everyone's ~/.claude/settings.json.
typedef enum {
    HOOK_EV_UNKNOWN = 0,
    HOOK_EV_SESSION_START,
    HOOK_EV_USER_PROMPT_SUBMIT,
    HOOK_EV_PRE_TOOL_USE,
    HOOK_EV_POST_TOOL_USE,
    HOOK_EV_PERMISSION_REQUEST,
    HOOK_EV_NOTIFICATION,
    HOOK_EV_STOP,
    HOOK_EV_SESSION_END,
} hook_event_t;

// Notification sub-type, only meaningful when hook == HOOK_EV_NOTIFICATION.
typedef enum {
    NOTIF_NONE = 0,
    NOTIF_PERMISSION_PROMPT,
    NOTIF_IDLE_PROMPT,
    NOTIF_OTHER,
} notif_type_t;

// A parsed, truncated, already-safe hook event, queued from the HTTP
// handler task to the model's owning task (the LVGL pump timer). Passed
// by value -- fixed-size char arrays only, no pointers, so there is no
// ownership or lifetime question crossing the task boundary.
typedef struct {
    hook_event_t hook;
    notif_type_t notif;
    char session[STATUS_SESSION_LEN];
    char project[STATUS_PROJECT_LEN];
    char tool[STATUS_TOOL_LEN];
    char detail[STATUS_DETAIL_LEN];
    bool stop_abnormal; // Stop event whose stop_reason wasn't a normal finish
} status_event_t;

// Read-only snapshot the model hands to the UI every pump. All fields are
// copied out of the model's internal table, not pointers into it -- the
// UI module never needs to know about the model's storage lifetime.
typedef struct {
    status_state_t board_state; // max priority over all live sessions
    bool has_focus;
    status_session_t focus; // the session currently on screen

    uint8_t dot_count;
    status_state_t dot_state[STATUS_MAX_SESSIONS];
    bool dot_is_focus[STATUS_MAX_SESSIONS];

    uint8_t n_total, n_working, n_approval, n_waiting, n_done, n_error;

    // WiFi state, so the UI can draw the connecting/ready/lost bring-up
    // screens and the dim idle-screen IP without status_ui.c calling
    // orrery_net directly (the model is the single place that has both
    // the hook-driven session state and the net-driven connection state,
    // since both arrive as events on the same queue -- see
    // status_model_push_net_event()).
    net_state_t net_state;
    char net_ip[16];
    int net_attempt;
    char net_reason[STATUS_REASON_LEN];
} status_view_t;
