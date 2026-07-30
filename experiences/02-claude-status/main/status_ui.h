#pragma once

#include "lvgl.h"
#include "status_types.h"

// status_ui: all LVGL code for this experience, and ONLY LVGL code -- no
// networking, no HTTP, no model internals beyond the read-only
// status_view_t it's handed. Both functions here must only ever be
// called from the LVGL pump timer (see main.c's model_pump_cb), which is
// what guarantees the LVGL lock is already held -- see this experience's
// README for the full threading writeup.

// Builds every LVGL object this experience ever shows (ring layers, the
// spin/activity arc, session dots, the state-word/sub labels, and the
// mascot -- see mascot.h) once, up front. Nothing is created or destroyed
// again after this -- status_ui_render() only recolors, repositions,
// shows/hides, and retexts these same objects, which is what keeps
// repeated renders cheap.
void status_ui_init(lv_obj_t *scr);

// Renders one of four screens (WiFi bring-up, the post-connect "ready"
// card, the no-session idle screen, or the normal session view) based on
// `view`. Safe and cheap to call every pump tick (~5Hz): only recolors/
// repositions the ring, dots, labels, and mascot, and only restarts an
// animation (ring spin/breathe, mascot) when the underlying state
// actually changed since the last call (tracked internally, see
// apply_state_key()) -- calling this every 200ms does not restart a
// spinning arc, or a walk cycle, every 200ms.
void status_ui_render(const status_view_t *view);
