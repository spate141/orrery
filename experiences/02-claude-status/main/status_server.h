#pragma once

#include "esp_err.h"

// status_server: the HTTP API (GET /, POST /event, GET /sessions,
// POST /clear). Parses and validates on the httpd task, then hands
// already-truncated, already-safe events to status_model_push_event() /
// status_model_push_net_event() -- never touches LVGL, never blocks on
// the LVGL lock. See status_model.h and this experience's README for the
// threading rationale.
//
// Safe to call once, after the first NET_STATE_CONNECTED (see main.c) --
// esp_http_server binds to all interfaces, so it doesn't need restarting
// on later reconnects/IP changes. Calling it twice is a no-op (logged,
// not fatal).
esp_err_t status_server_start(void);
