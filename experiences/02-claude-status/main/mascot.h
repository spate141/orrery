#pragma once

#include <stdint.h>

#include "lvgl.h"

// Shared with status_ui.c so the mascot and the state-word/sub labels
// agree on the same ground line and horizontal center without either
// file guessing the other's constants.
#define MASCOT_X        233
#define MASCOT_GROUND_Y 270

// A Claude-style mascot built entirely from rounded rectangles -- no
// paths, no curves, and deliberately no rotation anywhere (see this
// experience's README, "Why the mascot is nothing but rectangles"). Every
// function here must be called with the LVGL lock already held; in
// practice that means from status_ui_init() and status_ui_render() only,
// both of which run on the pump timer (see main.c's model_pump_cb).

typedef enum {
    MA_NONE = 0, // rig hidden entirely -- ST_UNKNOWN shouldn't invent a mood
    MA_WALK,     // ST_WORKING
    MA_FIDDLE,   // ST_TOOL -- holds and turns the accent-colored prop
    MA_LOOK,     // ST_WAITING, WiFi connecting
    MA_ASK,      // ST_APPROVAL -- one hand raised
    MA_CELEBRATE,// ST_DONE -- stomp + two staggered confetti bursts, then settles
    MA_WAVE,     // the post-connect READY card
    MA_SLEEP,    // idle / no session
    MA_SLUMP,    // ST_STALE, WiFi retrying
    MA_SAD,      // ST_ERROR
} mascot_anim_t;

typedef enum {
    MP_NORMAL, // Claude orange -- every state except the two below
    MP_DIM,    // no-session idle -- burn-in mitigation, same reasoning as
               // status_ui.c's dim idle IP string
    MP_FADED,  // ST_STALE / WiFi retrying -- something's wrong but not fatal
} mascot_palette_t;

// Creates all 10 rig parts + 10 recycled confetti particles, plus a
// zero-size anchor object used solely as a stable lv_anim_delete identity
// for the phase clock. Nothing is created or destroyed after this
// returns -- status_ui_render()'s per-frame work is all recolor/reposition
// through mascot_set_anim()/mascot_set_palette()/mascot_tick().
void mascot_init(lv_obj_t *parent);

// Idempotent: returns immediately if `anim` is already the running one,
// so calling it from every render pass can never restart a walk cycle
// mid-stride. Only a real change cancels the phase clock, applies the new
// rest pose and part visibility, and starts the new clock -- the same
// contract status_ui.c's apply_state_key() follows for the spin arc.
void mascot_set_anim(mascot_anim_t anim);

// Static recolor, applied once per change. Never animated: LVGL renders
// ARGB8888 and blends onto a byte-swapped RGB565 canvas, and byte-swap +
// alpha-blend don't commute, so a color fade here would visibly shift hue
// mid-transition the same way animated opacity does (see
// 01-breathing-ring/README.md). A palette switch is a single-frame step.
void mascot_set_palette(mascot_palette_t p);

// Color of the prop the mascot holds in MA_FIDDLE. Matches PALETTE[state]
// so the small held object carries the same state-color redundancy as the
// ring, without recoloring the whole mascot.
void mascot_set_accent(uint32_t rgb);

// Call once per pump tick (~5Hz), after mascot_set_anim(). Handles the two
// things that must not live inside the animation exec callback: burn-in
// drift on the indefinitely-persistent MA_SLEEP/MA_SLUMP poses, and
// settling MA_CELEBRATE into a static grin after its two cycles. Cheap,
// mostly a no-op. Returns the current x drift in px so the caller can
// shift the idle screen's own labels by the same amount.
int mascot_tick(void);
