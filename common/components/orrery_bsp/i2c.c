#include "bsp_i2c.h"

#include "bsp_pins.h"
#include "esp_log.h"

static const char *TAG = "i2c";

static i2c_master_bus_handle_t s_bus = NULL;

i2c_master_bus_handle_t bsp_i2c_get_bus(void)
{
    if (s_bus != NULL) {
        return s_bus;
    }

    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = -1,
        .sda_io_num = BSP_I2C_PIN_SDA,
        .scl_io_num = BSP_I2C_PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&bus_cfg, &s_bus) != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed");
        return NULL;
    }
    return s_bus;
}

void bsp_i2c_scan(void)
{
    i2c_master_bus_handle_t bus = bsp_i2c_get_bus();
    if (bus == NULL) {
        ESP_LOGE(TAG, "scan: no bus");
        return;
    }

    ESP_LOGI(TAG, "scanning I2C bus...");
    int found = 0;
    for (uint16_t addr = 0x03; addr <= 0x77; addr++) {
        if (i2c_master_probe(bus, addr, 50) == ESP_OK) {
            ESP_LOGI(TAG, "  found device at 0x%02X", addr);
            found++;
        }
    }
    ESP_LOGI(TAG, "scan done, %d device(s) found", found);
}
