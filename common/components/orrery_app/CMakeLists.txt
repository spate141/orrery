idf_component_register(
    SRCS "app.c"
    INCLUDE_DIRS "include"
    REQUIRES "orrery_bsp" "esp_lvgl_port" "mbedtls" "driver"
)
