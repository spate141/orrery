#include <math.h>

#include "esp_log.h"
#include "orrery_app.h"

static const char *TAG = "main";

// Panel center and the panel's physical limits from docs/hardware.md:
// nothing renders outside r=233 (edge of the visible circle -- the four
// corners past this are physically hidden under the bezel), and normally
// nothing critical sits outside r=215 (bezel clearance margin, to clear
// the metal case with margin). This ring intentionally sits a couple
// pixels past r=233 itself, per explicit request -- expect the outermost
// edge of the stroke to be clipped under the bezel rather than fully
// visible.
#define PANEL_CENTER_X   233
#define PANEL_CENTER_Y   233
#define PANEL_EDGE_RADIUS 235

#define ARC_WIDTH        18
#define RING_RADIUS      (PANEL_EDGE_RADIUS - ARC_WIDTH / 2)

// Flame palette: warm orange base ring, brighter gold/yellow for the
// rotating "vortex" highlight riding on top of it.
#define FLAME_CORE_COLOR      0xFF4500
#define FLAME_GLOW_COLOR      0xFF6A00
#define HIGHLIGHT_CORE_COLOR  0xFFE066
#define HIGHLIGHT_GLOW_COLOR  0xFFB347

// LVGL arcs have no real shadow/blur (lv_draw_arc_dsc_t has no glow
// field -- shadow styles only apply to LV_PART_KNOB on slider-style
// arcs, not the stroke itself). Faked here the old way instead: several
// same-centered arcs, each wider and more transparent than the last,
// drawn back-to-front so the narrowest/brightest one ends up on top.
#define GLOW_LAYERS 3

// How much wider each glow layer is than the one in front of it, and how
// much its opacity drops -- both tuned by eye for a soft-but-not-mushy
// halo rather than a hard-edged double ring.
#define GLOW_WIDTH_STEP  10
#define GLOW_OPA_BASE    90

static void draw_glow_ring(lv_obj_t *scr, int radius, int core_width, app_color_t glow_color, app_color_t core_color)
{
    for (int i = GLOW_LAYERS; i >= 1; i--) {
        lv_obj_t *layer = app_ring(scr, PANEL_CENTER_X, PANEL_CENTER_Y, radius,
                                    core_width + i * GLOW_WIDTH_STEP, glow_color);
        lv_obj_set_style_arc_opa(layer, GLOW_OPA_BASE / i, LV_PART_INDICATOR);
    }
    app_ring(scr, PANEL_CENTER_X, PANEL_CENTER_Y, radius, core_width, core_color);
}

// Vortex highlight: a short bright arc segment (with its own glow) that
// spins continuously around the ring, riding on top of the static flame
// base. app_ring's full-360 track plus a smaller `value` makes only
// HIGHLIGHT_SWEEP_DEG of it visible; animating `rotation` slides that
// visible window around, which reads as the segment orbiting the ring.
#define HIGHLIGHT_SWEEP_DEG 50
#define HIGHLIGHT_PERIOD_MS 3000

static void spin_anim_cb(lv_obj_t *obj, float t)
{
    lv_arc_set_rotation(obj, (int32_t)(t * 360.0f) % 360);
}

static lv_obj_t *make_highlight_layer(lv_obj_t *scr, int radius, int width, app_color_t color, lv_opa_t opa)
{
    lv_obj_t *obj = app_ring(scr, PANEL_CENTER_X, PANEL_CENTER_Y, radius, width, color);
    lv_arc_set_value(obj, HIGHLIGHT_SWEEP_DEG);
    lv_obj_set_style_arc_opa(obj, opa, LV_PART_INDICATOR);
    app_animate(obj, HIGHLIGHT_PERIOD_MS, true, spin_anim_cb);
    return obj;
}

// idle/await brightness bounds: idle sits around 0x30, brightness is part
// of the animation.
#define BREATHE_MIN_BRIGHTNESS  0x30
#define BREATHE_MAX_BRIGHTNESS  0xFF

// One breath (inhale + exhale) per this many ms. Real breathing sits around
// 4-5s; the animation below sweeps a full 0..2*PI phase over this time.
#define BREATHE_PERIOD_MS  5000

// Canonical Apple/ThingPulse breathing curve: run a sine through exp() to
// get a curve that eases at both the dim and bright ends of the breath
// (matching the eye's higher sensitivity to changes when dim), normalized to
// 0..1. This replaces animating opacity, which caused an earlier build's
// color to shift mid-breath (see breathe_anim_cb below).
static uint8_t breathe_curve_to_brightness(float t)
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

// Drives the whole breathe effect through the panel's brightness register
// only, never through opacity: the ring itself is a static, fully-opaque
// arc, drawn once and never touched again. Dimming the whole panel
// uniformly can't desaturate a color the way blending a translucent layer
// over a byte-swapped RGB565 canvas did in an earlier build.
static void breathe_anim_cb(lv_obj_t *ring, float t)
{
    (void)ring;
    app_set_brightness(breathe_curve_to_brightness(t));
}

void app_main(void)
{
    lv_obj_t *scr = app_begin();
    if (scr == NULL) {
        ESP_LOGE(TAG, "app_begin failed, halting");
        return;
    }

    app_lock();

    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    draw_glow_ring(scr, RING_RADIUS, ARC_WIDTH, FLAME_GLOW_COLOR, FLAME_CORE_COLOR);

    // Vortex highlight, layered the same glow-then-core way as the base
    // ring, each layer independently animated to spin (small drift
    // between layers is invisible at this size/speed).
    make_highlight_layer(scr, RING_RADIUS, ARC_WIDTH + 2 * GLOW_WIDTH_STEP, HIGHLIGHT_GLOW_COLOR, GLOW_OPA_BASE / 2);
    make_highlight_layer(scr, RING_RADIUS, ARC_WIDTH + GLOW_WIDTH_STEP, HIGHLIGHT_GLOW_COLOR, GLOW_OPA_BASE);
    make_highlight_layer(scr, RING_RADIUS, ARC_WIDTH, HIGHLIGHT_CORE_COLOR, LV_OPA_COVER);

    // breathe_anim_cb only touches global panel brightness (its target
    // argument is unused), so any object works as the anim's nominal target.
    app_animate(scr, BREATHE_PERIOD_MS, true, breathe_anim_cb);

    app_unlock();

    // Debug tool: press the board's BOOT button any time to dump a
    // screenshot over serial. See docs/screenshot.md.
    app_enable_screenshot_button(scr);

    ESP_LOGI(TAG, "breathing ring running");
}
