#pragma once

// GPIO constants for the Waveshare ESP32-S3-Touch-AMOLED-1.43 (confirmed
// V2 panel revision, see docs/hardware.md). Every value here was extracted
// from the vendor demo (09_FactoryProgram), not retyped from a datasheet.
// This is the single source of truth for pin numbers: no other file in
// this project should contain a raw GPIO number.

// --- Display: CO5300/SH8601 driver, 466x466 AMOLED, QSPI ---
#define BSP_LCD_PIN_CS          9
#define BSP_LCD_PIN_SCLK        10
#define BSP_LCD_PIN_D0          11
#define BSP_LCD_PIN_D1          12
#define BSP_LCD_PIN_D2          13
#define BSP_LCD_PIN_D3          14
#define BSP_LCD_PIN_RST         21
#define BSP_LCD_PIN_PWREN       42  // panel power enable, must be driven high before init

// No dedicated backlight GPIO on this board — brightness is controlled
// entirely through the panel's own register (0x51) over QSPI. See
// display_set_brightness() in display.c.
#define BSP_LCD_PIN_BACKLIGHT   (-1)

// --- I2C bus shared by touch, IMU, and RTC ---
// Not wired up until Phase 3/4. Speed and device addresses noted here
// from the vendor demo for when that work starts.
#define BSP_I2C_PIN_SDA         47
#define BSP_I2C_PIN_SCL         48

// IMU: QMI8658, confirmed present and responding on this exact unit
// (WhoAmI = 0x05) during Phase 0 vendor demo bring-up.
#define BSP_IMU_I2C_ADDR        0x6B

// RTC: PCF85063, address per datasheet, not yet verified against this
// specific unit.
#define BSP_RTC_I2C_ADDR        0x51

// Touch: the vendor demo's touch_bsp component talks to an FT3168 at
// 0x38, NOT the CST820 listed in Waveshare's spec sheet (docs/hardware.md
// notes a similar panel-revision mismatch for the display itself). Do not
// assume CST820 when Phase 3 wires up touch — verify against this unit
// with an I2C scan first, the same way the AMOLED_143_V2 gotcha was found.
#define BSP_TOUCH_I2C_ADDR_FT3168_UNVERIFIED   0x38
#define BSP_TOUCH_PIN_RST       (-1)
#define BSP_TOUCH_PIN_INT       (-1)

// --- microSD (1-bit SDMMC) ---
#define BSP_SD_PIN_CLK          41
#define BSP_SD_PIN_CMD          39  // MOSI in the vendor demo's naming
#define BSP_SD_PIN_D0           40  // MISO in the vendor demo's naming
#define BSP_SD_PIN_CS           (-1)

// --- BOOT button ---
#define BSP_BUTTON_PIN_BOOT     0
