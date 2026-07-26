#pragma once

#include <stdint.h>
#include "lvgl.h"

// Brings up the QSPI bus, the SH8601 panel (V2 init sequence, see
// docs/hardware.md), and registers it with esp_lvgl_port. Returns the
// LVGL display handle, or NULL on failure.
lv_disp_t *display_init(void);

// Writes the panel's brightness register (0x51) directly over QSPI.
// 0x00 is off, 0xFF is max. Safe to call at any time after display_init().
void display_set_brightness(uint8_t brightness);
