#include "display.h"

#include "bsp_pins.h"

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_sh8601.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"

static const char *TAG = "display";

#define LCD_HOST          SPI2_HOST
#define LCD_H_RES          466
#define LCD_V_RES          466
#define LCD_BITS_PER_PIXEL 16

// A 400x400 animated object needs ceil(400/buffer_height) render+flush
// passes per frame. At the plan.md-suggested 1/12-screen buffer height
// (~38 lines), that's ~11 passes/frame; measured render time was ~60ms
// regardless of pixel format (RGB565 vs ARGB8888), while flush stayed
// ~0ms — pointing at fixed per-pass overhead accumulating across many
// small passes, not the SPI transfer or the blend math itself. A single,
// taller buffer (~1/3 screen) cuts that to ~3 passes/frame. Single
// buffer, not double, to keep this within internal DMA-capable RAM
// (~253KB free at boot) alongside everything else.
#define LVGL_BUFFER_HEIGHT (LCD_V_RES / 3)

static esp_lcd_panel_io_handle_t s_panel_io = NULL;

// V2 panel init sequence, extracted verbatim from the vendor demo
// (09_FactoryProgram, AMOLED_143_V2 branch). Do not reorder, retype, or
// "clean up" — this exact sequence is what makes the V2 revision of this
// board light up. See docs/hardware.md's "known gotcha" section: the
// same file also contains a non-V2 sequence for an earlier board
// revision that produces a fully silent black screen on this unit.
static const sh8601_lcd_init_cmd_t s_lcd_init_cmds[] = {
    {0x11, (uint8_t[]){0x00}, 0, 80},
    {0xC4, (uint8_t[]){0x80}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 1},
    {0x63, (uint8_t[]){0xFF}, 1, 1},
    {0x51, (uint8_t[]){0x00}, 1, 1},
    {0x29, (uint8_t[]){0x00}, 0, 10},
    {0x51, (uint8_t[]){0xFF}, 1, 0},
};

lv_disp_t *display_init(void)
{
    // PWREN must be driven high before anything else talks to the panel.
    const gpio_config_t pwren_cfg = {
        .pin_bit_mask = 1ULL << BSP_LCD_PIN_PWREN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&pwren_cfg), TAG, "pwren gpio_config failed");
    gpio_set_level(BSP_LCD_PIN_PWREN, 1);

    ESP_LOGI(TAG, "initializing QSPI bus");
    const spi_bus_config_t bus_cfg = {
        .sclk_io_num = BSP_LCD_PIN_SCLK,
        .data0_io_num = BSP_LCD_PIN_D0,
        .data1_io_num = BSP_LCD_PIN_D1,
        .data2_io_num = BSP_LCD_PIN_D2,
        .data3_io_num = BSP_LCD_PIN_D3,
        .max_transfer_sz = LCD_H_RES * LVGL_BUFFER_HEIGHT * LCD_BITS_PER_PIXEL / 8,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_HOST, &bus_cfg, SPI_DMA_CH_AUTO), TAG, "spi_bus_initialize failed");

    ESP_LOGI(TAG, "installing panel IO");
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = BSP_LCD_PIN_CS,
        .dc_gpio_num = -1,
        .spi_mode = 0,
        .pclk_hz = 40 * 1000 * 1000,
        .trans_queue_depth = 10,
        .lcd_cmd_bits = 32,
        .lcd_param_bits = 8,
        .flags = {
            .quad_mode = true,
        },
    };
    ESP_RETURN_ON_ERROR(
        esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &s_panel_io),
        TAG, "esp_lcd_new_panel_io_spi failed");

    ESP_LOGI(TAG, "installing SH8601 panel driver (V2 init sequence)");
    sh8601_vendor_config_t vendor_cfg = {
        .init_cmds = s_lcd_init_cmds,
        .init_cmds_size = sizeof(s_lcd_init_cmds) / sizeof(s_lcd_init_cmds[0]),
        .flags = {
            .use_qspi_interface = 1,
        },
    };
    // BGR, not RGB: confirmed on this unit by rendering a known color and
    // observing red/blue swapped on the panel (green unaffected) with RGB
    // set. That signature is the panel's MADCTL BGR bit, not an LVGL/byte
    // order issue, so it is fixed here rather than via CONFIG_LV_COLOR_16_SWAP.
    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = BSP_LCD_PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = LCD_BITS_PER_PIXEL,
        .vendor_config = &vendor_cfg,
    };
    esp_lcd_panel_handle_t panel_handle = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_sh8601(s_panel_io, &panel_cfg, &panel_handle), TAG, "esp_lcd_new_panel_sh8601 failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(panel_handle), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel_handle), TAG, "panel init failed");

    // V2 panel's visible 466px window starts at controller column 6, not 0
    // (verified against the vendor demo's example_lvgl_flush_cb, which adds
    // this same +0x06 to every flush's x-offset only under #ifdef
    // AMOLED_143_V2). Without it, content is shifted 6px left and a 6-column
    // strip from the previous flush wraps onto the opposite edge, visible as
    // a vertical bar. set_gap applies the offset once here instead of on
    // every draw_bitmap call.
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(panel_handle, 6, 0), TAG, "panel set_gap failed");

    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(panel_handle, true), TAG, "panel disp_on failed");

    ESP_LOGI(TAG, "starting LVGL port");
    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    if (lvgl_port_init(&lvgl_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "lvgl_port_init failed");
        return NULL;
    }

    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = s_panel_io,
        .panel_handle = panel_handle,
        .buffer_size = LCD_H_RES * LVGL_BUFFER_HEIGHT,
        .double_buffer = false,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .rotation = {
            .swap_xy = false,
            .mirror_x = false,
            .mirror_y = false,
        },
        .flags = {
            .buff_dma = true,
            .buff_spiram = false,
            .sw_rotate = false,
        },
    };
    // Note: esp_lvgl_port unconditionally probes esp_lcd_panel_swap_xy()
    // during lvgl_port_add_disp() below, and the SH8601 driver stubs that
    // op out entirely (always logs "swap_xy is not supported by this
    // panel" and returns ESP_ERR_NOT_SUPPORTED, regardless of the value
    // passed). Harmless as long as swap_xy stays false, which it does.
    lv_disp_t *disp = lvgl_port_add_disp(&disp_cfg);
    if (disp == NULL) {
        ESP_LOGE(TAG, "lvgl_port_add_disp failed");
        return NULL;
    }

    // Init sequence above already ramps to 0xFF; set an explicit starting
    // point so display_set_brightness() is the only place brightness is
    // ever written from here on.
    display_set_brightness(0xFF);

    return disp;
}

void display_set_brightness(uint8_t brightness)
{
    if (s_panel_io == NULL) {
        ESP_LOGW(TAG, "display_set_brightness called before display_init");
        return;
    }
    // Same 32-bit QSPI command encoding the vendor demo uses: register
    // 0x51 (brightness), with the quad-mode command-type byte (0x02) in
    // the top byte.
    uint32_t lcd_cmd = (0x51 & 0xFF) << 8;
    lcd_cmd |= 0x02 << 24;
    esp_err_t err = esp_lcd_panel_io_tx_param(s_panel_io, lcd_cmd, &brightness, 1);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "brightness write failed: %s", esp_err_to_name(err));
    }
}
