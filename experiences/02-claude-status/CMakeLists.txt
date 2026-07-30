cmake_minimum_required(VERSION 3.16)

# Pull in the shared board-support components (display.c, bsp_pins.h,
# orrery_net) instead of each experience carrying its own copy.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/../../common/components")

# Board-level defaults (target, PSRAM, USB console, color format) live once
# in common/, layered under this experience's own overrides (partition
# table, extra fonts, WiFi RAM tuning). Later entries win, so
# experience-specific settings go in sdkconfig.defaults below.
set(SDKCONFIG_DEFAULTS
    "${CMAKE_CURRENT_LIST_DIR}/../../common/sdkconfig.defaults"
    "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults"
)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(claude_status)
