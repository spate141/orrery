# Screenshots

The board has no camera and no video-out; the only way to see what's on
the panel from the host machine is to have the firmware describe it. This
is what `app_screenshot()` does.

## How it works

1. `app_screenshot(obj)` (in `common/components/orrery_app/app.c`) calls
   LVGL's `lv_snapshot_take()` on `obj`, which rasterizes it (and its
   children) into an off-screen `lv_draw_buf_t` in `LV_COLOR_FORMAT_RGB565`
   -- the same pixel format the display buffer itself uses, so this is a
   pixel-for-pixel copy of what's rendered, not a re-interpretation of it.
2. The raw RGB565 bytes are base64-encoded (via mbedtls, already linked in
   for TLS elsewhere) and printed over the console UART, framed between
   marker lines:
   ```
   ---SCREENSHOT-BEGIN 466 466---
   <base64, one line per ~2400-byte chunk>
   ---SCREENSHOT-END---
   ```
   Base64 instead of raw bytes: the console is a text stream shared with
   `ESP_LOG` output elsewhere in the firmware, and raw binary risks a
   byte that happens to match another tool's framing, control-character
   handling in a terminal, etc. Text-safe and self-delimited is worth the
   ~33% size overhead here, since this only runs on manual trigger, not
   every frame.
3. `scripts/screenshot.py` (run on the host, not inside the ESP-IDF
   virtualenv -- it needs Pillow, which that venv doesn't have) watches
   the serial port for the marker lines, decodes the base64 back to raw
   bytes, converts RGB565 -> RGB888 by hand (bit-shifting each 16-bit
   pixel; see `rgb565_to_rgb888` in that script -- deliberately not using
   one of Pillow's packed-16-bit raw modes like `"BGR;16"`, since those
   names are easy to get backwards), and saves a PNG.

## Triggering a capture

`app_enable_screenshot_button(obj)` wires the board's BOOT button (GPIO0)
to `app_screenshot(obj)`: call it once after `app_begin()`, and from then
on, pressing BOOT dumps a screenshot. A physical button is the natural
trigger for an on-demand debug tool -- nothing needs to be sent from the
host, you just press it while the capture script is listening.

```c
lv_obj_t *scr = app_begin();
...
app_enable_screenshot_button(scr);  // press BOOT any time to capture
```

## Usage

```
# Close any open `idf.py monitor` session first -- both processes want
# exclusive access to the same serial port.
python3 scripts/screenshot.py --port /dev/ttyACM0 --out screenshot.png
# (script prints "waiting for a screenshot" -- press BOOT on the board now)
```

## Limitations

- **Static, not live**: this captures one frame at the moment you press
  the button. It cannot show the breathing/animation motion itself, only
  a snapshot mid-cycle.
- **Blocks the LVGL lock briefly**: `lv_snapshot_take()` runs under
  `app_lock()`/`app_unlock()` internally, for the render step only
  (tens of ms). The base64 dump itself (a couple of seconds at console
  UART speed) happens after the lock is released, so it doesn't stall
  animations while streaming.
- **Shares the serial port with the console**: if other `ESP_LOG` lines
  interleave with the base64 stream, the script will fail to decode
  cleanly (it only reads lines while `in_frame` is true, so stray log
  lines between BEGIN and END would get treated as base64 and fail to
  decode as valid data). In practice this hasn't been an issue since
  nothing else logs during the dump, but if you add logging inside
  the capture window, expect this to break.
