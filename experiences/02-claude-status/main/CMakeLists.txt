idf_component_register(
    SRCS "main.c" "status_model.c" "status_ui.c" "status_server.c" "mascot.c"
    INCLUDE_DIRS "."
    REQUIRES "orrery_app" "orrery_net" "esp_http_server" "json" "esp_timer"
)
