# 01 — Breathing ring

The first thing rendered on this hardware: a single ring, centered on the
panel, that breathes — dims and brightens smoothly on a ~5 second cycle. This
is Phase 1 of the project (see the repo root `plan.md`): confirming the panel,
color order, and LVGL bring-up are all correct before anything more elaborate
gets built on top.

## Flash it

```bash
get_idf   # or: source ~/esp/esp-idf/export.sh
cd experiences/01-breathing-ring
idf.py set-target esp32s3
idf.py -p /dev/ttyACM0 build flash monitor   # adjust the port for your OS
```

You should see one large blue ring, its outer edge sitting just inside the
metal bezel, brightening and dimming smoothly with no flicker or color shift.

## How the ring stays one flat color while "breathing"

An earlier version of this animated the ring's own opacity every frame. That
does not work on this hardware: LVGL was rendering to an ARGB8888 snapshot,
then alpha-blending that snapshot's opacity onto a byte-swapped RGB565 canvas
(`CONFIG_LV_COLOR_16_SWAP`) every frame. Byte-swapping and alpha blending
don't commute, so every intermediate opacity value came out as a visibly
different, wrong hue (the ring cycled through red, magenta, and green as it
dimmed instead of just fading).

The fix: don't touch pixels at all to animate brightness. The ring is drawn
**once** as a static, fully-opaque `lv_arc`, and "breathing" is done entirely
through the panel's brightness register (`display_set_brightness()`, register
`0x51` over QSPI, already exposed by the shared BSP). Dimming the whole panel
uniformly can't desaturate a color the way blending a translucent layer over
a byte-swapped canvas can — so the hue stays fixed while only the brightness
moves. This also removes the per-frame rendering cost entirely, which is why
the ring in this version is much larger than an earlier build that had to
shrink it to hit a 30fps render budget.

## The breathing curve

Brightness follows the canonical Apple/ThingPulse breathing curve rather than
a plain sine or ease-in-out, because the eye is far more sensitive to
brightness changes when dim than when bright — a linear or sine ramp looks
uneven, lingering too long at the bright end and rushing through the dim end.

```
phase in [0, 2*PI)                        // one full breath
b = (exp(sin(phase)) - 1/e) / (e - 1/e)    // 0..1, eases at both ends
brightness = MIN + (MAX - MIN) * b
```

`MIN = 0x30`, `MAX = 0xFF` (per the state-machine notes in the repo root
`plan.md`), one full cycle every 5000ms. Implemented in `main.c` as
`breathe_curve_to_brightness()`, driven by an `lv_anim` that sweeps a linear
phase value; the easing is entirely in the curve, not in the animation path.

Further reading:
- [ThingPulse — cracking the breathing LED algorithm](https://thingpulse.com/breathing-leds-cracking-the-algorithm-behind-our-breathing-pattern/)
- [Recktenwald — Equations for a Breathing LED (PDF)](https://cdn.sparkfun.com/assets/resources/4/4/breathing_LED_equations.pdf)

## Two other fixes bundled into the shared BSP

While bringing this up, two more hardware-specific issues surfaced and were
fixed in `common/components/orrery_bsp/display.c` (so every experience gets
them for free, not just this one):

- **Wrong color order.** This panel needs `LCD_RGB_ELEMENT_ORDER_BGR`, not
  `_RGB` — confirmed by rendering a known color and seeing red and blue
  swapped on the panel (green unaffected), the signature of the panel's
  MADCTL BGR bit rather than an LVGL byte-order problem.
- **Visible vertical bar.** This exact V2 panel revision's visible 466px
  window starts at controller column 6, not 0 (matches the vendor demo's
  `example_lvgl_flush_cb`, which adds `+0x06` to every flush's x-offset only
  under `#ifdef AMOLED_143_V2`). Fixed once via
  `esp_lcd_panel_set_gap(panel_handle, 6, 0)` instead of per-flush.
