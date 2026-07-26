#include "bsp_rtc.h"

#include "bsp_i2c.h"
#include "bsp_pins.h"

#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "rtc";

// PCF85063 register map (datasheet section 8.3). Time registers are
// contiguous from SECONDS through YEARS, which is what lets bsp_rtc_get_time()
// and bsp_rtc_set_time() do one burst transfer each instead of one per field.
#define PCF85063_REG_CTRL1    0x00
#define PCF85063_REG_SECONDS  0x04
#define PCF85063_TIME_REG_COUNT 7 // seconds, minutes, hours, days, weekdays, months, years

#define PCF85063_CTRL1_STOP   0x20 // freezes the clock while we write the time registers
#define PCF85063_SECONDS_OS   0x80 // oscillator-stop flag, packed into the seconds byte's top bit

static i2c_master_dev_handle_t s_rtc_dev = NULL;

static inline uint8_t bcd2dec(uint8_t bcd)
{
    return (uint8_t)((bcd >> 4) * 10 + (bcd & 0x0F));
}

static inline uint8_t dec2bcd(uint8_t dec)
{
    return (uint8_t)(((dec / 10) << 4) | (dec % 10));
}

esp_err_t bsp_rtc_init(void)
{
    i2c_master_bus_handle_t bus = bsp_i2c_get_bus();
    if (bus == NULL) {
        return ESP_FAIL;
    }

    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BSP_RTC_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &dev_cfg, &s_rtc_dev), TAG, "add_device failed");

    return ESP_OK;
}

bool bsp_rtc_get_time(struct tm *out)
{
    if (s_rtc_dev == NULL) {
        ESP_LOGW(TAG, "bsp_rtc_get_time called before bsp_rtc_init");
        return false;
    }

    uint8_t reg = PCF85063_REG_SECONDS;
    uint8_t buf[PCF85063_TIME_REG_COUNT];
    esp_err_t err = i2c_master_transmit_receive(s_rtc_dev, &reg, 1, buf, sizeof(buf), -1);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "time read failed: %s", esp_err_to_name(err));
        return false;
    }

    if (buf[0] & PCF85063_SECONDS_OS) {
        // Oscillator was stopped (power loss or never set) -- registers
        // still read back a value, but it isn't a real time.
        return false;
    }

    out->tm_sec  = bcd2dec(buf[0] & 0x7F);
    out->tm_min  = bcd2dec(buf[1] & 0x7F);
    out->tm_hour = bcd2dec(buf[2] & 0x3F); // chip always runs in 24h mode (CTRL1 12_24 bit left at 0)
    out->tm_mday = bcd2dec(buf[3] & 0x3F);
    out->tm_wday = buf[4] & 0x07;
    out->tm_mon  = bcd2dec(buf[5] & 0x1F) - 1; // struct tm months are 0-11
    out->tm_year = bcd2dec(buf[6]) + 100;      // chip stores 2000-2099, struct tm counts from 1900
    out->tm_isdst = 0;

    return true;
}

esp_err_t bsp_rtc_set_time(const struct tm *tm)
{
    if (s_rtc_dev == NULL) {
        ESP_LOGW(TAG, "bsp_rtc_set_time called before bsp_rtc_init");
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t stop_cmd[2] = {PCF85063_REG_CTRL1, PCF85063_CTRL1_STOP};
    ESP_RETURN_ON_ERROR(i2c_master_transmit(s_rtc_dev, stop_cmd, sizeof(stop_cmd), -1), TAG, "stop write failed");

    uint8_t time_cmd[1 + PCF85063_TIME_REG_COUNT] = {
        PCF85063_REG_SECONDS,
        dec2bcd((uint8_t)tm->tm_sec),           // OS flag cleared: top bit of dec2bcd(0-59) is always 0
        dec2bcd((uint8_t)tm->tm_min),
        dec2bcd((uint8_t)tm->tm_hour),
        dec2bcd((uint8_t)tm->tm_mday),
        (uint8_t)(tm->tm_wday & 0x07),
        dec2bcd((uint8_t)(tm->tm_mon + 1)),
        dec2bcd((uint8_t)(tm->tm_year % 100)),
    };
    ESP_RETURN_ON_ERROR(i2c_master_transmit(s_rtc_dev, time_cmd, sizeof(time_cmd), -1), TAG, "time write failed");

    uint8_t start_cmd[2] = {PCF85063_REG_CTRL1, 0x00};
    ESP_RETURN_ON_ERROR(i2c_master_transmit(s_rtc_dev, start_cmd, sizeof(start_cmd), -1), TAG, "start write failed");

    return ESP_OK;
}
