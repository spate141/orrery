#pragma once

#include "esp_err.h"

// microSD card, wired for 1-bit SDMMC (BSP_SD_PIN_CLK/CMD/D0 -- D1-D3 are
// not wired, so 4-bit mode is not available on this board). No CS pin;
// this is SDMMC, not SPI-mode SD (see bsp_pins.h).
#define BSP_SD_MOUNT_POINT "/sdcard"

// Mounts a FAT filesystem from the card at BSP_SD_MOUNT_POINT. Safe to
// call once at startup; a second call is a no-op returning ESP_OK if
// already mounted. Logs card info (name, size, speed) on success.
esp_err_t bsp_sd_init(void);

// Unmounts and releases the card. Safe to call even if bsp_sd_init was
// never called or failed.
void bsp_sd_deinit(void);
