<p align="center">
  <img src="logo.png" width="150" alt="orrery" />
</p>


# Orrery

A collection of small, self-contained visual "experiences" built for one
specific piece of hardware: a round AMOLED display running on an ESP32-S3,
programmed directly against ESP-IDF (no Arduino layer). Each experience is
its own flashable project — a breathing ring, a glowing flame vortex, and
more to come — sharing a common board-support layer so new ones are quick
to write instead of starting from scratch.

---

## Hardware

Built for the **Waveshare `ESP32-S3-Touch-AMOLED-1.43`** (CNC metal case
variant), confirmed V2 panel revision.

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
| Radios | WiFi + Bluetooth (on-chip; WiFi used by 02-claude-status) | |

<img src="docs/board-pinout.jpeg" alt="Board pinout sticker" width="400">

Photo of the pinout sticker on the back of this exact unit.

**Before buying or flashing anything**, read [docs/hardware.md](docs/hardware.md) —
Waveshare ships more than one panel/touch revision under the same product
name, and that doc covers how to verify which one you actually have.

---

## Repo layout

```
common/components/
  orrery_bsp/     board support: display + panel driver bring-up, RTC,
                  shared I2C bus. Low-level, vendor-specific, one source
                  of truth for pin numbers (bsp_pins.h).
  orrery_app/     a thin, Python-shaped layer on top of orrery_bsp + LVGL:
                  draw a shape, animate it, read the clock, take a
                  screenshot -- without hand-writing LVGL boilerplate in
                  every new experience.
  orrery_net/     WiFi station bring-up, for experiences that need a
                  network connection. Kept separate from orrery_bsp so
                  offline experiences (like 01) never link esp_wifi/lwIP.

experiences/
  01-breathing-ring/   first experience: a ring that dims and brightens
                       smoothly. Confirms the panel, color order, and
                       LVGL bring-up are all correct.
  02-claude-status/    a live Claude Code status display -- a colored,
                       animated ring plus a small Claude mascot show what
                       your Claude Code session(s) are doing (thinking,
                       running a tool, waiting on your approval), pushed
                       over WiFi from Claude Code hooks on your host
                       machine.
  (more to come -- each new experience gets its own numbered folder here)

docs/
  hardware.md              board verification, panel/touch revision gotchas
  esp-idf-setup.md         toolchain setup
  wsl-usb-passthrough.md   flashing/monitoring from WSL specifically
  screenshot.md            how to pull a screenshot off the physical
                           display over serial, for debugging without a
                           camera
  networking.md            WiFi bring-up: credentials, internal-RAM
                           budget, why the board runs the HTTP server
  claude-hooks.md          wiring Claude Code hooks to 02-claude-status
```

Each experience is a full, independently buildable ESP-IDF project. New
experiences pull in `orrery_bsp`/`orrery_app` via `EXTRA_COMPONENT_DIRS`
instead of copying board bring-up code around.

## Building an experience

```bash
get_idf   # or: source ~/esp/esp-idf/export.sh
cd experiences/<name>
idf.py set-target esp32s3
idf.py -p /dev/ttyACM0 build flash monitor   # adjust the port for your OS
```

See [docs/esp-idf-setup.md](docs/esp-idf-setup.md) for first-time
toolchain setup, and [docs/wsl-usb-passthrough.md](docs/wsl-usb-passthrough.md)
if you're flashing from WSL.

## Taking a screenshot

The board has no camera, so screenshots are pulled off the panel over
serial instead:

```bash
# Close any open `idf.py monitor` first -- both want the same serial port.
python3 scripts/screenshot.py --port /dev/ttyACM0 --out screenshot.png
# press the board's BOOT button when the script says it's waiting
```

Requires `pyserial` and `pillow` (`pip install pyserial pillow`) via the
system Python, not the ESP-IDF virtualenv. See
[docs/screenshot.md](docs/screenshot.md) for how it works.

---

## License

MIT. Do whatever you want with it.

---

Built by [Snehal Patel](https://snehal.ai) & Claude Code.
