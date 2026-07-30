#include "status_ui.h"

#include <math.h>

#include "esp_timer.h"
#include "mascot.h"
#include "orrery_app.h"

// Panel center and safe radii, same convention as
// experiences/01-breathing-ring/main.c: everything relative to (233,233),
// r=233 is the physical edge of the visible circle, r=215 is bezel
// clearance. The ring here sits at r=219 (outer edge 226) -- comfortably
// inside 233, unlike 01 which deliberately ran its ring past the edge.
#define CX 233
#define CY 233

#define RING_RADIUS     219
#define RING_STROKE     14
#define GLOW_LAYERS     3
#define GLOW_WIDTH_STEP 10
#define GLOW_OPA_BASE   90

#define DOT_Y             (CY - 160)
#define DOT_SPACING       22
#define DOT_RADIUS        4
#define DOT_RADIUS_FOCUS  6

// The mascot (mascot.c) occupies the space between the dots row and here.
// WORD is the one line every screen keeps -- the big state word, the WiFi
// status, or the IP; SUB is a small secondary line, only used on a couple
// of screens (see status_ui.h and the state table in this experience's
// README).
#define WORD_Y 336 // 28px
#define SUB_Y  376 // 14px

// Ring/text color pairs per state. Animation carries redundant meaning
// (spin speed, breathe, or still) alongside color, and now the mascot's
// animation carries a third redundant channel, so the palette stays
// legible even to red/green colorblind viewers -- see this experience's
// README for the full state table and the "why" behind each choice.
typedef struct {
    app_color_t core;
    app_color_t glow;
} state_palette_t;

static const state_palette_t PALETTE[] = {
    [ST_UNKNOWN] = {0x111827, 0x111827},
    [ST_DONE] = {0x22C55E, 0x15803D},
    [ST_IDLE] = {0x1E293B, 0x1E293B},
    [ST_WORKING] = {0x3B82F6, 0x1D4ED8},
    [ST_TOOL] = {0x22D3EE, 0x0E7490},
    [ST_STALE] = {0x8A6A2F, 0x5A4520},
    [ST_ERROR] = {0xFF3B30, 0xB91C1C},
    [ST_WAITING] = {0xA855F7, 0x7E22CE},
    [ST_APPROVAL] = {0xFFB000, 0xFF8A00},
};

// Ring "keys" for the three non-session screens, chosen well outside the
// status_state_t enum's range (0..8) so they can share the same
// last-rendered-key comparison that drives animation restarts without
// colliding with a real state value.
enum {
    RK_CONNECTING = 100,
    RK_RETRYING = 101,
    RK_READY = 102,
    RK_IDLE_NOSESSION = 103,
};

#define BOOT_CARD_HOLD_US (10ULL * 1000000ULL)
#define BREATHE_SCALE     10000
#define BREATHE_PERIOD_MS 1600
// Approval breathe stays well above black (0x30, what 01's idle breath
// uses) -- the point here is to keep the state word readable even at the
// dim end, not to fade the panel out.
#define BREATHE_MIN_BRIGHTNESS 0x90
#define BREATHE_MAX_BRIGHTNESS 0xFF

static lv_obj_t *s_scr;
static lv_obj_t *s_ring_glow[GLOW_LAYERS];
static lv_obj_t *s_ring_core;
static lv_obj_t *s_ring_spin;
static lv_obj_t *s_dots[STATUS_MAX_SESSIONS];
static lv_obj_t *s_lbl_word, *s_lbl_sub;

static int s_last_ring_key = -1;
static net_state_t s_last_net_state = NET_STATE_IDLE;
static uint64_t s_boot_card_until_us = 0;

static void show(lv_obj_t *obj, bool visible)
{
    if (visible) {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

// Mixes `c` toward white by `amt` (0..1), for the spin highlight arc --
// it needs to read as a brighter beam riding on top of the base ring, not
// blend into it, and the palette only defines a core/glow pair per state.
static app_color_t lighten(app_color_t c, float amt)
{
    uint8_t r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    r = (uint8_t)(r + (255 - r) * amt);
    g = (uint8_t)(g + (255 - g) * amt);
    b = (uint8_t)(b + (255 - b) * amt);
    return ((app_color_t)r << 16) | ((app_color_t)g << 8) | b;
}

static void set_ring_colors(app_color_t core, app_color_t glow)
{
    for (int i = 0; i < GLOW_LAYERS; i++) {
        app_set_color(s_ring_glow[i], glow);
    }
    app_set_color(s_ring_core, core);
    app_set_color(s_ring_spin, lighten(core, 0.45f));
}

// Raw lv_anim_t use (not app_animate) for the two animations that need to
// be stopped and restarted on a state change: app_animate's malloc'd
// context is opaque to lv_anim_delete's var-matching, so canceling one
// started that way isn't possible from outside app.c. Using the target
// object itself as `var` here means lv_anim_delete(obj, exec_cb) reliably
// finds and removes exactly this animation before a new one starts. The
// same pattern (object-as-var) is what mascot.c's phase clock uses too.
static void spin_exec_cb(void *var, int32_t value)
{
    lv_arc_set_rotation((lv_obj_t *)var, value % 360);
}

static void start_spin(lv_obj_t *obj, uint32_t period_ms)
{
    lv_anim_delete(obj, spin_exec_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, obj);
    lv_anim_set_exec_cb(&a, spin_exec_cb);
    lv_anim_set_values(&a, 0, 360);
    lv_anim_set_time(&a, period_ms);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}

static void stop_spin(lv_obj_t *obj)
{
    lv_anim_delete(obj, spin_exec_cb);
}

// Same exp-sin curve as 01-breathing-ring's breathe_curve_to_brightness,
// which proved this path is hue-stable (brightness-only, never opacity).
static uint8_t breathe_curve(float t)
{
    float phase = t * 2.0f * (float)M_PI;
    float b = (expf(sinf(phase)) - (1.0f / (float)M_E)) / ((float)M_E - (1.0f / (float)M_E));
    if (b < 0.0f) {
        b = 0.0f;
    } else if (b > 1.0f) {
        b = 1.0f;
    }
    return (uint8_t)(BREATHE_MIN_BRIGHTNESS + b * (BREATHE_MAX_BRIGHTNESS - BREATHE_MIN_BRIGHTNESS));
}

static void breathe_exec_cb(void *var, int32_t value)
{
    (void)var;
    app_set_brightness(breathe_curve((float)value / (float)BREATHE_SCALE));
}

static void start_breathe(void)
{
    lv_anim_delete(s_scr, breathe_exec_cb);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_scr); // brightness is global, s_scr is just a stable identity for lv_anim_delete
    lv_anim_set_exec_cb(&a, breathe_exec_cb);
    lv_anim_set_values(&a, 0, BREATHE_SCALE);
    lv_anim_set_time(&a, BREATHE_PERIOD_MS);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}

static void stop_breathe(void)
{
    lv_anim_delete(s_scr, breathe_exec_cb);
}

// The one place that changes ring color, starts/stops the spin and
// breathe animations, restores flat brightness, and now also picks the
// mascot's animation and palette. Called only when `key` differs from the
// previously applied one -- never every pump -- which is what keeps the
// spin (and now the mascot) from visibly restarting every 200ms.
static void apply_state_key(int key)
{
    stop_spin(s_ring_spin);
    stop_breathe();
    show(s_ring_spin, false);

    switch (key) {
    case RK_CONNECTING:
        set_ring_colors(0x334155, 0x1E293B);
        show(s_ring_spin, true);
        start_spin(s_ring_spin, 1500);
        mascot_set_palette(MP_NORMAL);
        mascot_set_anim(MA_LOOK);
        // Held dim deliberately -- a board booting in a dark room
        // shouldn't flash full brightness before anyone's asked it to.
        app_set_brightness(0x60);
        break;
    case RK_RETRYING:
        set_ring_colors(0xF97316, 0xC2410C);
        mascot_set_palette(MP_FADED);
        mascot_set_anim(MA_SLUMP);
        app_set_brightness(0xFF);
        break;
    case RK_READY:
        set_ring_colors(PALETTE[ST_DONE].core, PALETTE[ST_DONE].glow);
        mascot_set_palette(MP_NORMAL);
        mascot_set_anim(MA_WAVE);
        app_set_brightness(0xFF);
        break;
    case RK_IDLE_NOSESSION:
        set_ring_colors(PALETTE[ST_IDLE].core, PALETTE[ST_IDLE].glow);
        mascot_set_palette(MP_DIM);
        mascot_set_anim(MA_SLEEP);
        app_set_brightness(0xFF);
        break;
    default: {
        status_state_t st = (status_state_t)key;
        set_ring_colors(PALETTE[st].core, PALETTE[st].glow);
        mascot_set_palette(MP_NORMAL);
        switch (st) {
        case ST_TOOL:
            show(s_ring_spin, true);
            start_spin(s_ring_spin, 1200);
            mascot_set_accent(PALETTE[ST_TOOL].core);
            mascot_set_anim(MA_FIDDLE);
            app_set_brightness(0xFF);
            break;
        case ST_WORKING:
            show(s_ring_spin, true);
            start_spin(s_ring_spin, 2400);
            mascot_set_anim(MA_WALK);
            app_set_brightness(0xFF);
            break;
        case ST_WAITING:
            show(s_ring_spin, true);
            start_spin(s_ring_spin, 4000);
            mascot_set_anim(MA_LOOK);
            app_set_brightness(0xFF);
            break;
        case ST_APPROVAL:
            mascot_set_anim(MA_ASK);
            start_breathe();
            break;
        case ST_DONE:
            mascot_set_anim(MA_CELEBRATE);
            app_set_brightness(0xFF);
            break;
        case ST_ERROR:
            mascot_set_anim(MA_SAD);
            app_set_brightness(0xFF);
            break;
        case ST_STALE:
            mascot_set_palette(MP_FADED);
            mascot_set_anim(MA_SLUMP);
            app_set_brightness(0xFF);
            break;
        case ST_IDLE:
            mascot_set_palette(MP_DIM);
            mascot_set_anim(MA_SLEEP);
            app_set_brightness(0xFF);
            break;
        default: // ST_UNKNOWN -- an unrecognized state shouldn't invent a mood
            mascot_set_anim(MA_NONE);
            app_set_brightness(0xFF);
            break;
        }
        break;
    }
    }
}

static void hide_all_dots(void)
{
    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        show(s_dots[i], false);
    }
}

static void render_dots(const status_view_t *v)
{
    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        if (i >= v->dot_count) {
            show(s_dots[i], false);
            continue;
        }
        show(s_dots[i], true);
        app_set_color(s_dots[i], PALETTE[v->dot_state[i]].core);
        int r = v->dot_is_focus[i] ? DOT_RADIUS_FOCUS : DOT_RADIUS;
        lv_obj_set_size(s_dots[i], r * 2, r * 2);
        int x = CX + (int)((i - (v->dot_count - 1) / 2.0f) * DOT_SPACING);
        app_set_pos(s_dots[i], x, DOT_Y);
    }
}

static const char *display_word(status_state_t s)
{
    switch (s) {
    case ST_WORKING:
        return "WORKING";
    case ST_TOOL:
        return "RUNNING";
    case ST_APPROVAL:
        return "APPROVE?";
    case ST_WAITING:
        return "WAITING";
    case ST_DONE:
        return "DONE";
    case ST_ERROR:
        return "ERROR";
    case ST_IDLE:
        return "IDLE";
    case ST_STALE:
        return "STALLED";
    default:
        return "?";
    }
}

static void render_net_labels(const status_view_t *v)
{
    // Reset position explicitly -- the previous screen may have been the
    // idle one, which drifts these same two label objects for burn-in
    // mitigation (see mascot.c's burn-in comment).
    app_set_pos(s_lbl_word, CX, WORD_Y);
    show(s_lbl_word, true);
    app_text_set(s_lbl_word, "%s", v->net_state == NET_STATE_RETRYING ? "WIFI LOST" : "CONNECTING");
    app_set_color(s_lbl_word, v->net_state == NET_STATE_RETRYING ? 0xF97316 : 0xCBD5E1);

    app_set_pos(s_lbl_sub, CX, SUB_Y);
    if (v->net_state == NET_STATE_RETRYING) {
        show(s_lbl_sub, true);
        if (v->net_reason[0] != '\0') {
            app_text_set(s_lbl_sub, "retry %d - %s", v->net_attempt, v->net_reason);
        } else {
            app_text_set(s_lbl_sub, "retry %d", v->net_attempt);
        }
        app_set_color(s_lbl_sub, 0x94A3B8);
    } else {
        show(s_lbl_sub, false);
    }
}

static void render_ready_labels(const status_view_t *v)
{
    // Biggest font on screen, deliberately: this is the number you have
    // to type into `orrery_claude_hook.py --set-board`. It stays the
    // biggest thing on the panel even with the mascot waving beside it --
    // see this experience's README for the layout reasoning.
    app_set_pos(s_lbl_word, CX, WORD_Y); // reset any idle-screen drift
    show(s_lbl_word, true);
    app_text_set(s_lbl_word, "%s", v->net_ip);
    app_set_color(s_lbl_word, 0xE2E8F0);

    app_set_pos(s_lbl_sub, CX, SUB_Y);
    show(s_lbl_sub, true);
    app_text_set(s_lbl_sub, "READY");
    app_set_color(s_lbl_sub, 0x22C55E);
}

static void render_idle_labels(const status_view_t *v, int drift_x)
{
    show(s_lbl_word, true);
    app_text_set(s_lbl_word, "IDLE");
    app_set_color(s_lbl_word, 0x475569);
    app_set_pos(s_lbl_word, CX + drift_x, WORD_Y);

    // Kept dim and drifting with the mascot specifically because an
    // always-on bright, pixel-static string is the one real AMOLED
    // burn-in risk in this design -- see mascot.c's burn-in comment.
    show(s_lbl_sub, true);
    app_text_set(s_lbl_sub, "%s", v->net_ip);
    app_set_color(s_lbl_sub, 0x334155);
    app_set_pos(s_lbl_sub, CX + drift_x, SUB_Y);
}

static void render_session_labels(const status_view_t *v)
{
    show(s_lbl_word, true);
    app_set_pos(s_lbl_word, CX, WORD_Y);
    app_text_set(s_lbl_word, "%s", display_word(v->board_state));
    app_set_color(s_lbl_word, PALETTE[v->board_state].core);

    show(s_lbl_sub, false);
}

void status_ui_init(lv_obj_t *scr)
{
    s_scr = scr;
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    // Glow ring, same technique as 01-breathing-ring's draw_glow_ring():
    // N same-centered arcs, each wider and more transparent than the
    // last, drawn back-to-front, plus a bright core ring on top. Colors
    // are all black at init time -- apply_state_key() sets the real
    // colors on the first render, before anything is shown.
    for (int i = GLOW_LAYERS; i >= 1; i--) {
        lv_obj_t *layer = app_ring(scr, CX, CY, RING_RADIUS, RING_STROKE + i * GLOW_WIDTH_STEP, 0x000000);
        lv_obj_set_style_arc_opa(layer, GLOW_OPA_BASE / i, LV_PART_INDICATOR);
        s_ring_glow[GLOW_LAYERS - i] = layer;
    }
    s_ring_core = app_ring(scr, CX, CY, RING_RADIUS, RING_STROKE, 0x000000);

    // Spin/activity highlight: a full-360 track with only a 60-degree
    // window visible (app_ring's `value`), same technique as 01's
    // make_highlight_layer -- animating `rotation` slides the visible
    // window around, reading as a segment orbiting the ring.
    s_ring_spin = app_ring(scr, CX, CY, RING_RADIUS, RING_STROKE, 0x000000);
    lv_arc_set_value(s_ring_spin, 60);
    show(s_ring_spin, false);

    for (int i = 0; i < STATUS_MAX_SESSIONS; i++) {
        s_dots[i] = app_circle(scr, CX, DOT_Y, DOT_RADIUS, 0x000000);
        show(s_dots[i], false);
    }

    s_lbl_word = app_text(scr, CX, WORD_Y, "", 0xFFFFFF, 28);
    s_lbl_sub = app_text(scr, CX, SUB_Y, "", 0xFFFFFF, 14);

    hide_all_dots();
    show(s_lbl_word, false);
    show(s_lbl_sub, false);

    mascot_init(scr);
}

void status_ui_render(const status_view_t *view)
{
    uint64_t now = (uint64_t)esp_timer_get_time();

    if (view->net_state == NET_STATE_CONNECTED && s_last_net_state != NET_STATE_CONNECTED) {
        s_boot_card_until_us = now + BOOT_CARD_HOLD_US;
    }
    s_last_net_state = view->net_state;
    bool boot_card = now < s_boot_card_until_us;

    int ring_key;
    if (view->net_state != NET_STATE_CONNECTED) {
        ring_key = (view->net_state == NET_STATE_RETRYING) ? RK_RETRYING : RK_CONNECTING;
    } else if (boot_card) {
        ring_key = RK_READY;
    } else if (!view->has_focus) {
        ring_key = RK_IDLE_NOSESSION;
    } else {
        ring_key = (int)view->board_state;
    }
    if (ring_key != s_last_ring_key) {
        apply_state_key(ring_key);
        s_last_ring_key = ring_key;
    }

    // mascot_tick() must run every pump regardless of whether the key
    // changed -- it's what drives the idle burn-in drift and settles the
    // celebrate animation, both independent of the state-change guard
    // above. Its return value (the current x drift) is only meaningful
    // while the idle screen is showing; render_idle_labels applies it so
    // the labels drift in lockstep with the sleeping mascot.
    int drift_x = mascot_tick();

    if (view->net_state != NET_STATE_CONNECTED) {
        hide_all_dots();
        render_net_labels(view);
    } else if (boot_card) {
        hide_all_dots();
        render_ready_labels(view);
    } else if (!view->has_focus) {
        hide_all_dots();
        render_idle_labels(view, drift_x);
    } else {
        render_dots(view);
        render_session_labels(view);
    }
}
