#pragma once

#include "driver/i2c_master.h"

// Lazily creates (on first call) and returns the I2C bus shared by every
// I2C peripheral on this board (RTC, touch, IMU -- BSP_I2C_PIN_SDA/SCL).
// A single physical I2C peripheral can only have one bus handle at a
// time, so every BSP module that needs I2C must go through this instead
// of calling i2c_new_master_bus itself. Returns NULL if bus creation
// fails.
i2c_master_bus_handle_t bsp_i2c_get_bus(void);

// Logs every address that acks on the shared bus (scans 0x03-0x77, the
// valid 7-bit I2C address range excluding reserved addresses). Use this
// to confirm what's actually on the bus before writing a driver against
// an assumed chip/address -- see docs/hardware.md's note on the display
// panel revision and bsp_pins.h's note on the touch controller for two
// cases on this exact board where the labeled part didn't match reality.
void bsp_i2c_scan(void);
