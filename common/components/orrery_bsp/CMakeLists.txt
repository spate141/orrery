idf_component_register(
    SRCS "display.c" "rtc.c" "i2c.c" "sd.c"
    INCLUDE_DIRS "include"
    REQUIRES "driver" "esp_lcd" "esp_lcd_sh8601" "esp_lvgl_port" "esp_driver_sdmmc" "fatfs"
)
