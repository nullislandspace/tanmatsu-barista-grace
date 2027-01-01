#include <stdio.h>
#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/led.h"
#include "bsp/power.h"
#include "gl_input.h"
#include "driver/gpio.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_types.h"
#include "esp_log.h"
#include "hal/lcd_types.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "portmacro.h"
#include "barista/barista_core.h"
#include "ui.h"
#include "graceloader.h"

// Constants
static char const TAG[] = "main";

// Global variables
static size_t                       display_h_res        = 0;
static size_t                       display_v_res        = 0;
static bsp_display_color_format_t   display_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB;
static bsp_display_endianness_t     display_data_endian  = BSP_DISPLAY_ENDIAN_LITTLE;
static pax_buf_t                    fb                   = {0};
static QueueHandle_t                input_event_queue    = NULL;

static barista_state_t             barista_state        = {0};
static ui_state_t                 ui                   = {0};

#if defined(CONFIG_BSP_TARGET_KAMI)
// Temporary addition for supporting epaper devices (irrelevant for Tanmatsu)
static pax_col_t palette[] = {0xffffffff, 0xff000000, 0xffff0000};  // white, black, red
#endif

void blit(void) {
    bsp_display_blit(0, 0, display_h_res, display_v_res, pax_buf_get_pixels(&fb));
}

static void ui_blit_cb(void *ctx) {
    (void)ctx;
    blit();
}

void app_main(void) {
    // Start the GPIO interrupt service
    gpio_install_isr_service(0);

    // Initialize the Non Volatile Storage partition
    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        res = nvs_flash_erase();
        if (res != ESP_OK) {
            ESP_LOGE(TAG, "Failed to erase NVS flash: %d", res);
            return;
        }
        res = nvs_flash_init();
    }
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize NVS flash: %d", res);
        return;
    }

    // Initialize the Board Support Package
    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 1,
            },
    };
    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize BSP: %d", res);
        return;
    }

    // Get display parameters and rotation
    res = bsp_display_get_parameters(&display_h_res, &display_v_res, &display_color_format, &display_data_endian);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get display parameters: %d", res);
        return;
    }

    // Convert BSP color format into PAX buffer type
    pax_buf_type_t format = PAX_BUF_24_888RGB;
    switch (display_color_format) {
        case BSP_DISPLAY_COLOR_FORMAT_16_565RGB:
            format = PAX_BUF_16_565RGB;
            break;
        case BSP_DISPLAY_COLOR_FORMAT_24_888RGB:
            format = PAX_BUF_24_888RGB;
            break;
        default:
            break;
    }

    // Convert BSP display rotation format into PAX orientation type
    bsp_display_rotation_t display_rotation = bsp_display_get_default_rotation();
    pax_orientation_t orientation = PAX_O_UPRIGHT;
    switch (display_rotation) {
        case BSP_DISPLAY_ROTATION_90:
            orientation = PAX_O_ROT_CCW;
            break;
        case BSP_DISPLAY_ROTATION_180:
            orientation = PAX_O_ROT_HALF;
            break;
        case BSP_DISPLAY_ROTATION_270:
            orientation = PAX_O_ROT_CW;
            break;
        case BSP_DISPLAY_ROTATION_0:
        default:
            orientation = PAX_O_UPRIGHT;
            break;
    }

        // Initialize graphics stack
#if defined(CONFIG_BSP_TARGET_KAMI)
    // Temporary addition for supporting epaper devices (irrelevant for Tanmatsu)
    format = PAX_BUF_2_PAL;
#endif
    pax_buf_init(&fb, NULL, display_h_res, display_v_res, format);
    pax_buf_reversed(&fb, display_data_endian == BSP_DISPLAY_ENDIAN_BIG);
#if defined(CONFIG_BSP_TARGET_KAMI)
    // Temporary addition for supporting epaper devices (irrelevant for Tanmatsu)
    fb.palette      = palette;
    fb.palette_size = sizeof(palette) / sizeof(pax_col_t);
#endif
    pax_buf_set_orientation(&fb, orientation);

#if defined(CONFIG_BSP_TARGET_KAMI)
#define BLACK 0
#define WHITE 1
#define RED   2
#else
#define BLACK 0xFF000000
#define WHITE 0xFFFFFFFF
#define RED   0xFFFF0000
#endif

    // Get input event queue from graceloader (merges native + USB keyboard)
    ESP_ERROR_CHECK(gl_input_get_queue(&input_event_queue));

    // LEDs
    bsp_led_set_pixel(0, 0xFF0000);  // Red
    bsp_led_set_pixel(1, 0x00FF00);  // Green
    bsp_led_set_pixel(2, 0x0000FF);  // Blue
    bsp_led_set_pixel(3, 0xFFFF00);  // Yellow
    bsp_led_set_pixel(4, 0x00FFFF);  // Magenta
    bsp_led_set_pixel(5, 0xFF00FF);  // Cyan
    bsp_led_send();                  // Send data to the coprocessor
    bsp_led_set_mode(false);         // Take control over all LEDs by disabling automatic mode

    // Main section of the app

    // This example shows how to read from the BSP event queue to read input events

    // If you want to run something at an interval in this same main thread you can replace portMAX_DELAY with an amount
    // of ticks to wait, for example pdMS_TO_TICKS(1000)

    ui_init(&ui, &fb, ui_blit_cb, NULL, (int)display_h_res, (int)display_v_res);
    ui_append_text(&ui, "Barista — type a question and press Enter.\n");

    // Load the model from the install basepath on SD (Phase 5 loader lives
    // in barista_core.c); generation runs on the Core 1 worker.
    {
        char model_path[256];
        const char *base = graceloader_get_install_basepath();
        snprintf(model_path, sizeof(model_path), "%s/model.bin", base ? base : "/sd/apps/at.cavac.barista");
        if (barista_init(&barista_state, model_path) != 0) {
            ESP_LOGE(TAG, "barista_init failed; input still accepted");
            ui_set_status(&ui, "model load failed");
        } else {
            ESP_LOGI(TAG, "READY>");
            ui_set_status(&ui, "READY>");
        }
    }

    while (1) {
        bsp_input_event_t event;
        if (xQueueReceive(input_event_queue, &event, portMAX_DELAY) == pdTRUE) {
            switch (event.type) {
                case INPUT_EVENT_TYPE_KEYBOARD: {
                    char ch = event.args_keyboard.ascii;
                    if (ch == '\n') {
                        if (ui.input_len && barista_state.ready) {
                            barista_stats_t stats;
                            char question[512];
                            snprintf(question, sizeof(question), "%s", ui.input);
                            ESP_LOGI(TAG, "Q: %s", question);
                            ui_append_text(&ui, "Q: ");
                            ui_append_text(&ui, question);
                            ui_append_text(&ui, "\n");
                            ui_clear_input(&ui);
                            barista_answer(&barista_state, question, ui_emit_piece, &ui, &stats);
                            ui_append_text(&ui, "\n");
                            char status[64];
                            snprintf(status, sizeof(status), "%d pieces, %.1f/s", stats.pieces, stats.pieces_per_sec);
                            ui_set_status(&ui, status);
                        }
                        ui_clear_input(&ui);
                    } else if (ch == '\b') {
                        ui_backspace(&ui);
                    } else if (ch == 3) {
                        ui_clear_input(&ui);
                    } else {
                        ui_key_char(&ui, ch);
                    }
                    break;
                }
                case INPUT_EVENT_TYPE_NAVIGATION: {
                    ESP_LOGI(TAG, "Navigation event %0" PRIX32 ": %s", (uint32_t)event.args_navigation.key,
                             event.args_navigation.state ? "pressed" : "released");
                    if (!event.args_navigation.state) break;
                    switch (event.args_navigation.key) {
                        case BSP_INPUT_NAVIGATION_KEY_F1:
                            bsp_device_restart_to_launcher();
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_F2:
                            bsp_input_set_backlight_brightness(0);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_F3:
                            bsp_input_set_backlight_brightness(100);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_UP:
                            ui_scroll_lines(&ui, 1);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_DOWN:
                            ui_scroll_lines(&ui, -1);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_PGUP:
                            ui_scroll_lines(&ui, 10);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_PGDN:
                            ui_scroll_lines(&ui, -10);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_HOME:
                            ui_scroll_lines(&ui, 1000);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_END:
                            ui_scroll_to_bottom(&ui);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_BACKSPACE:
                            ui_backspace(&ui);
                            break;
                        case BSP_INPUT_NAVIGATION_KEY_ESC:
                            ui_clear_input(&ui);
                            break;
                        default:
                            break;
                    }
                    break;
                }
                case INPUT_EVENT_TYPE_ACTION: {
                    ESP_LOGI(TAG, "Action event 0x%0" PRIX32 ": %s", (uint32_t)event.args_action.type,
                             event.args_action.state ? "yes" : "no");
                    break;
                }
                case INPUT_EVENT_TYPE_SCANCODE: {
                    ESP_LOGI(TAG, "Scancode event 0x%0" PRIX32, (uint32_t)event.args_scancode.scancode);
                    break;
                }
                default:
                    break;
            }
        }
    }
}
