# Hardware

## Get the right board

Buy: **Waveshare `ESP32-S3-Touch-AMOLED-1.43`**, CNC metal case variant.

| Component | Part | Bus |
|---|---|---|
| MCU | ESP32-S3R8, dual-core LX7 @ 240MHz | |
| Flash | 16MB | |
| PSRAM | 8MB octal | |
| Display | 1.43in round AMOLED, 466x466, 16.7M color | QSPI |
| Display driver | CO5300 | QSPI |
| Touch | CST820 (per spec sheet) / FT3168 (per vendor demo) | I2C |
| IMU | QMI8658, 6-axis | I2C |
| RTC | PCF85063 | I2C |
| PMIC | ETA6098 | |
| Storage | microSD slot | SPI |

![Board pinout, from the sticker on the back of this unit](board-pinout.jpeg)

The photo above is the pinout sticker on the back of this exact unit --
useful as a quick cross-reference against `bsp_pins.h`, and the source
for the PMIC part number above (not otherwise documented anywhere in
Waveshare's wiki pages for this board as of this writing).

Waveshare sells a near-identical `ESP32-S3-Touch-AMOLED-1.43C` that is
**not pin compatible.** It swaps the IMU and microSD slot for a dual
digital microphone array. If you get the `C` variant, the flick-to-peek
gesture (which relies on the IMU) does not work as described in this repo,
and `firmware/main/bsp_pins.h` needs different pin assignments.

## Verify before writing or flashing anything

Do these in order. Do not skip to flashing your own code before this
passes — a wrong assumption here wastes every hour you spend on top of it.

### 1. Read the silkscreen

Flip the board over. The full part number is printed on the back of the
PCB. Confirm it says `ESP32-S3-Touch-AMOLED-1.43`, not `...-1.43C`.

### 2. Confirm the USB transport

Plug the board in and check how it enumerates.

- Linux/WSL: `lsusb`. Native USB shows a vendor ID of `303a` (Espressif),
  e.g. `303a:1001 Espressif USB JTAG/serial debug unit`. This is the
  expected result for this board and means you use the built-in USB
  Serial/JTAG driver, not a UART bridge chip driver.
- If you instead see a CP210x or CH340 vendor ID, the board is going
  through a UART bridge chip. That changes the transport setup in
  `firmware/main/link.c` (Phase 2) but not the SKU verification below.
- `esptool.py chip_id` working without pressing the BOOT button is a good
  secondary sign you're on native USB.

If you're on Windows using WSL, the device needs to be shared into WSL
first — see [wsl-usb-passthrough.md](wsl-usb-passthrough.md).

### 3. I2C bus scan (confirms IMU presence, i.e. rules out the `C` variant)

The QMI8658 IMU answers at I2C address `0x6B` (or `0x6A` if the address
pin is strapped low). If you have the vendor demo built already, its
example I2C scanner will show this. If no device answers in that range,
you have the `C` variant regardless of what the silkscreen says — trust
the scan over a possibly-mislabeled unit.

### 4. Download and diff the vendor demo

Get the vendor demo from the Waveshare wiki page for the **exact** part
number (not a similar-sounding one). Direct link (as of this writing):
`https://files.waveshare.com/wiki/ESP32-S3-Touch-AMOLED-1.43/ESP32-S3-AMOLED-1.43-Demo.zip`

Build and flash `ESP-IDF/09_FactoryProgram` before writing any of our own
firmware — it's the closest thing to the demo the board ships with, and
exercises display, touch, IMU, RTC, and SD card together. This proves the
toolchain and the board together, independent of any bugs in our code. It
also gives you the CO5300/SH8601 init sequence and pin map to extract
verbatim into `bsp_pins.h` in Phase 1; do not retype or "clean up" that
sequence, copy it exactly.

Note: this demo was built against ESP-IDF ≥ 5.2, where the WiFi-scan
example specifically is known not to work (per the vendor's own notes).
Irrelevant to Orrery since it has no WiFi example in scope, but don't be
alarmed if `06_WIFI_STA` misbehaves — nothing else is affected.

#### Known gotcha: two panel revisions, `AMOLED_143_V2`

`main/example_qspi_with_ram.c` in every ESP-IDF demo folder
(`07_LVGL_Test`, `08_LVGL_SDIMG`, `09_FactoryProgram`, and the Arduino
`lcd_bsp.c`) contains **two complete LCD init command tables**, selected
by a commented-out `#define AMOLED_143_V2` near the top of the file.
Waveshare has shipped at least two hardware revisions of this panel with
different init sequences.

Symptom if you have the "wrong" one for your unit: the board boots
cleanly, the log shows `sh8601: LCD panel create success`, LVGL starts,
`Display LVGL demos` prints, IMU (`QMI8658`) responds correctly, and the
screen is **still completely black**. There is no error anywhere in the
log — the panel commands are simply wrong for your revision, and nothing
detects that at runtime.

Fix: uncomment `#define AMOLED_143_V2`, rebuild, reflash. If your unit
was already lit with the default (non-V2) sequence, leave it commented
out. There's no way to tell which one you have except by trying both —
the silkscreen doesn't distinguish sub-revisions, and this is orthogonal
to the `.43` vs `.43C` variant question above.

This matters beyond just running the demo: when Phase 1 extracts the
init command sequence into our own `display.c`, extract the sequence that
actually worked for your unit (V1 or V2), and note which one it was.

## Round display constraint

LVGL does not know the panel is round — the four corners of the 466x466
square framebuffer are physically not there, hidden under the bezel.

- Keep everything inside a radius of 233px from center (233, 233) — the
  edge of the visible circle.
- Keep text and other critical elements inside radius **215px** to clear
  the metal case bezel with margin.

Draw a temporary debug circle at r=215 during display bring-up (Phase 1)
to calibrate against the physical case, then remove it.

## Why AMOLED and not IPS

Round IPS panels show a faint gray glow across the whole disc, so the
display reads as a lit circle inside a dark bezel. AMOLED blacks are truly
off, so the panel edge disappears and the animation appears to float above
the desk rather than sit inside a screen. Keep every face's background at
pure `0x000000` and skip borders/cards to preserve this effect.
