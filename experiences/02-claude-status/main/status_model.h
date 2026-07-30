#pragma once

#include "status_types.h"
#include "orrery_net.h"

// status_model: the session table and state machine. Deliberately
// includes neither lvgl.h nor esp_http_server.h -- that's what makes the
// "only the LVGL pump timer touches the model" threading rule mechanically
// checkable rather than just a comment someone can forget. See
// experiences/02-claude-status/README.md for the full threading writeup.
//
// Ownership: status_model_pump() is the ONLY function that mutates the
// session table, and it must only ever be called from the LVGL pump timer
// (which already holds the LVGL lock -- see main.c). Every other function
// here is safe to call from any task: status_model_push_event() only
// enqueues (never blocks, never touches the table), and
// status_model_snapshot() takes a short-lived mutex scoped purely to that
// debug read path (see net.c-style header comment in status_model.c for
// why this one exception to "single writer" exists).

// Creates the event queue and the snapshot mutex. Call once at startup,
// before anything else in this header.
void status_model_init(void);

// Non-blocking. Enqueues `ev` for the next pump. Returns false (and drops
// the event) if the queue is full -- losing one status update is
// acceptable, blocking the caller (the HTTP task or the WiFi event task)
// is not.
bool status_model_push_event(const status_event_t *ev);

// Convenience wrapper so main.c's net_status_fn callback (which runs on
// the system event task) doesn't need to know status_event_t's shape --
// it just forwards whatever orrery_net gave it. Same non-blocking
// contract as status_model_push_event().
bool status_model_push_net_event(net_state_t state, const char *ip, int attempt, const char *reason);

// Drains the queue, applies TTL/decay rules, and writes the current
// board-wide view into *out. Call only from the LVGL pump timer. Always
// fills *out (even if nothing changed since the last call) -- it's cheap,
// and it's what lets the UI's own elapsed-time label tick every second
// without the model needing a separate "dirty" concept.
void status_model_pump(status_view_t *out);

// Copies up to `max` session records into `out`, most-recently-active
// first, and writes the count into *count. For the GET /sessions debug
// endpoint only -- never called by the hot event-ingestion path. Safe to
// call from the httpd task; takes a short mutex the pump also takes
// briefly while mutating the table, so this never sees a torn record.
void status_model_snapshot(status_session_t *out, int max, int *count);

// Total live session count, for GET /'s health payload.
int status_model_session_count(void);

// Empties the whole table (net state untouched). Only used by the
// POST /clear test endpoint, to make manual state-by-state verification
// with curl repeatable without power-cycling the board.
void status_model_clear_all(void);

// Short uppercase name for a state ("WORKING", "APPROVAL", ...), for the
// HTTP debug endpoints and the UI's state-word label. Never NULL.
const char *status_state_name(status_state_t state);

// Pure function, touches no state: what a fresh event of this shape would
// map to, independent of whatever session it might apply to. Used only to
// give the POST /event response a useful "state" field for curl-based
// debugging (see status_server.c) -- the actual table mutation happens
// later, asynchronously, when the LVGL pump timer drains the queue.
// Returns ST_UNKNOWN for events that never change a session's state on
// their own (SessionEnd, an unrecognized event, or a Notification whose
// type isn't permission_prompt/idle_prompt) -- the caller should render
// that as "no state change" rather than a real state name.
status_state_t status_model_map_event_state(hook_event_t hook, notif_type_t notif, bool stop_abnormal);
