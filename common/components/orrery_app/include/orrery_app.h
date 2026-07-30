#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "lvgl.h"

// orrery_app: a Python-shaped layer over LVGL + orrery_bsp.
//
// The BSP (display.c/rtc.c) stays low-level on purpose -- that's where the
// vendor-specific QSPI/I2C quirks live and where "full hardware access"
// actually matters. This header is the opposite: opinionated, high-level
// calls for the part you touch on every new experience (draw a shape,
// animate it, read the clock), so a new demo reads close to the Python
// mental model even though it compiles to native C.
//
// Every position is a shape's CENTER, not its top-left corner, matching how
// this project already reasons about the round panel: everything relative
// to (233, 233), never a raw x/y origin.

// Colors are 0xRRGGBB, same as you'd type them in CSS or Python.
typedef uint32_t app_color_t;

// Brings up the panel (via orrery_bsp's display_init) and the RTC, and
// returns the root screen object -- pass this as `parent` to the drawing
// calls below. Halts the app (logs and returns NULL) if the display can't
// be brought up; RTC failure is logged but non-fatal, since not every
// experience needs the clock.
lv_obj_t *app_begin(void);

// --- Shapes ---
// A filled disc, centered at (x, y).
lv_obj_t *app_circle(lv_obj_t *parent, int x, int y, int radius, app_color_t color);

// A circular outline (stroke only, transparent center), centered at (x, y).
// This is what draws a "ring" like the breathing-ring experience's arc.
lv_obj_t *app_ring(lv_obj_t *parent, int x, int y, int radius, int stroke_width, app_color_t color);

// A line of text, centered at (x, y). font_size selects the nearest
// available compiled-in font at or below the requested size (see
// app_font() below) -- pass 0 to leave LVGL's default (Montserrat 14,
// always compiled in) alone.
lv_obj_t *app_text(lv_obj_t *parent, int x, int y, const char *str, app_color_t color, int font_size);

// Re-centers an existing shape at (x, y). Works for anything app_* created.
void app_set_pos(lv_obj_t *obj, int x, int y);

// Recolors a shape created by app_circle/app_ring/app_text. Text color on
// app_text objects, arc color on app_ring objects, background color on
// everything else (app_circle).
void app_set_color(lv_obj_t *obj, app_color_t color);

// printf-shaped label text setter, for UI that rewrites labels every
// frame/tick without hand-rolling a scratch snprintf buffer at every call
// site. obj must be a label (e.g. one returned by app_text).
void app_text_set(lv_obj_t *obj, const char *fmt, ...);

// Nearest available compiled-in Montserrat font at or below `size`,
// falling back to the smallest one compiled in (always at least 14px).
// Which sizes exist beyond 14 is a per-experience build-time choice --
// each one costs flash, so opt in via CONFIG_LV_FONT_MONTSERRAT_<n> in
// that experience's sdkconfig.defaults. Exposed directly (not just via
// app_text) so an experience can style a label it built another way.
const lv_font_t *app_font(int size);

// --- Animation ---
// Runs `fn(target, t)` every frame for duration_ms, with t sweeping 0..1
// linearly. This replaces the ~7-line lv_anim_t dance (init/set_var/
// set_exec_cb/set_values/set_time/set_path_cb/start) with one call; do your
// own easing inside fn if you want a curve (see breathing-ring's exp-sin
// curve for an example of easing computed by hand rather than via LVGL's
// path callbacks).
typedef void (*app_anim_fn)(lv_obj_t *target, float t);
void app_animate(lv_obj_t *target, uint32_t duration_ms, bool repeat, app_anim_fn fn);

// --- Brightness ---
// 0 (off) to 255 (max). Forwards to orrery_bsp's display_set_brightness.
void app_set_brightness(uint8_t brightness);

// --- Clock ---
// Reads the PCF85063 RTC. Returns false if the time was never set (chip
// lost power, or app_begin's bsp_rtc_init failed) -- treat that as "unknown
// time", not midnight Jan 1st.
bool app_now(struct tm *out);

// --- Screenshot ---
// Dumps a snapshot of `obj` (pass the screen from app_begin() to capture
// the whole display) over the console UART as base64-encoded raw RGB565,
// framed between "---SCREENSHOT-BEGIN w h---" and "---SCREENSHOT-END---"
// marker lines. Pair with scripts/screenshot.py, which watches the serial
// port for those markers and writes out a PNG. See docs/screenshot.md.
//
// Takes and releases the LVGL lock itself -- call it from anywhere (a
// button handler, a task, app_main directly) without wrapping it in
// app_lock()/app_unlock() yourself. Rendering the snapshot takes tens of
// milliseconds (done under the lock); streaming it out over the console
// takes a couple of seconds (done after releasing the lock, so it
// doesn't stall animations in the meantime) -- don't call this every
// frame.
void app_screenshot(lv_obj_t *obj);

// Wires the board's BOOT button (GPIO0) to app_screenshot(obj): press it
// at any point afterwards to dump a screenshot over serial. Spawns a
// small polling task internally; call once, typically right after
// app_begin(). A physical button is the natural trigger for an on-demand
// debug tool like this -- nothing on the host side needs to send a
// command, you just press it while scripts/screenshot.py is watching the
// serial port.
void app_enable_screenshot_button(lv_obj_t *obj);

// --- LVGL lock ---
// LVGL is not thread-safe. Anything that touches lv_obj_t/lv_anim_t
// objects outside of an app_animate callback (which already runs with the
// lock held) must be wrapped in app_lock()/app_unlock().
void app_lock(void);
void app_unlock(void);
