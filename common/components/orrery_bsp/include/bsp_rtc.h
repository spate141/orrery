#pragma once

#include <stdbool.h>
#include <time.h>

#include "esp_err.h"

// Brings up the shared I2C bus (BSP_I2C_PIN_SDA/SCL) and the PCF85063 RTC
// on it (BSP_RTC_I2C_ADDR, confirmed present on this unit by an I2C scan --
// see docs/hardware.md). Safe to call once at startup.
esp_err_t bsp_rtc_init(void);

// Reads the current time from the PCF85063 into *out (tm_year is years
// since 1900, per struct tm convention; the chip only stores 2000-2099).
// Returns false if the oscillator-stop flag is set (chip lost power or was
// never set -- treat the time as unknown) or on I2C error.
bool bsp_rtc_get_time(struct tm *out);

// Writes tm to the PCF85063 (stops the clock, writes all fields, clears
// the oscillator-stop flag, restarts the clock).
esp_err_t bsp_rtc_set_time(const struct tm *tm);
