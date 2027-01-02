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
#include "esp_timer.h"
#include "hal/lcd_types.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "portmacro.h"
#include "freertos/FreeRTOS.h"
#include "ui.h"
#include "models_json.h"
#include "se_text.h"
#include "shapes/pax_misc.h"
#include "shapes/pax_rects.h"
#include "graceloader.h"
#ifdef BARISTA_TESTKIT
#include "console.h"
#include "debugcon.h"
#endif

// Constants
static char const TAG[] = "main";

// One physical HID key arrives as SCANCODE, then NAVIGATION, then
// KEYBOARD (gl_hidhost injects all three). Guard special keys so only
// the first event acts; later duplicates within 100 ms are dropped.
// Guard per logical key (UP/DOWN/ENTER), not globally: injected
// test-console events are batched, so a DOWN followed by an ENTER
// arrives back-to-back and must not suppress the ENTER.
static int64_t last_special_us[3] = {0, 0, 0};
static bool special_once_key(int key) {
    int64_t now = esp_timer_get_time();
    if (now - last_special_us[key] < 100000) return false;
    last_special_us[key] = now;
    return true;
}

// Global variables
static size_t                       display_h_res        = 0;
static size_t                       display_v_res        = 0;
static bsp_display_color_format_t   display_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB;
static bsp_display_endianness_t     display_data_endian  = BSP_DISPLAY_ENDIAN_LITTLE;
static pax_buf_t                    fb                   = {0};
static QueueHandle_t                input_event_queue    = NULL;

static ui_state_t                 ui                   = {0};

// Picker entries live in BSS, not on the main task stack: 16 x 544 B
// would overflow the ~8 KiB main-task stack and trip stack protection
// in app_main's prologue.
static model_entry_t             entries[16]          = {0};

ui_state_t *app_ui_state(void) { return &ui; }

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

static void draw_picker(const model_entry_t *entries, int count, int selected);

// Load and run the selected model module, then redraw the picker.
static void launch_selected(const char *base, const model_entry_t *entries, int count, int selected) {
    if (!special_once_key(2)) return;
    char module_path[320], model_path[320];
    snprintf(module_path, sizeof(module_path), "%s/%s", base, entries[selected].module);
    snprintf(model_path, sizeof(model_path), "%s/%s", base, entries[selected].model);
    ESP_LOGI(TAG, "picker: launching %s (%s)", entries[selected].name, module_path);
    ui.transcript_len = 0;
    if (ui.transcript) ui.transcript[0] = '\0';
    ui.input_len = 0; ui.input[0] = '\0'; ui.scroll_lines = 0;
    graceloader_module_t *mod = NULL;
    if (graceloader_module_load(module_path, &mod) && mod) {
        void (*entry)(int, char const **, char const **) =
            (void (*)(int, char const **, char const **))graceloader_module_entrypoint(mod);
        if (entry) {
            const char *argv[3] = { module_path, module_path, model_path };
            entry(3, argv, NULL);
        }
        graceloader_module_unload(mod);
        ui.transcript_len = 0;
        if (ui.transcript) ui.transcript[0] = '\0';
        ui.input_len = 0; ui.input[0] = '\0'; ui.scroll_lines = 0;
    } else {
        ESP_LOGE(TAG, "module load failed: %s", module_path);
        ui_set_status(&ui, "module load failed");
    }
    draw_picker(entries, count, selected);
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
#ifdef BARISTA_TESTKIT
    static debugcon_identity_t const console_identity = {
        .app = "at.cavac.barista",
        .state = NULL,
        .handles = console_handles,
    };
    debugcon_start(&console_identity);
#endif

    // LEDs
    bsp_led_set_pixel(0, 0xFF0000);  // Red
    bsp_led_set_pixel(1, 0x00FF00);  // Green
    bsp_led_set_pixel(2, 0x0000FF);  // Blue
    bsp_led_set_pixel(3, 0xFFFF00);  // Yellow
    bsp_led_set_pixel(4, 0x00FFFF);  // Magenta
    bsp_led_set_pixel(5, 0xFF00FF);  // Cyan
    bsp_led_send();                  // Send data to the coprocessor
    bsp_led_set_mode(false);         // Take control over all LEDs by disabling automatic mode

    ui_init(&ui, &fb, ui_blit_cb, NULL, (int)display_v_res, (int)display_h_res);

    const char *base = graceloader_get_install_basepath();
    if (!base) base = "/sd/apps/at.cavac.barista";
    int count = 0;
    {
        char path[256];
        snprintf(path, sizeof(path), "%s/models.json", base);
        FILE *f = fopen(path, "rb");
        if (f) {
            static char buf[8192];
            size_t n = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            if (n > 0) {
                buf[n] = '\0';
                count = models_json_parse(buf, entries, 16);
            }
        }
    }
    if (count <= 0) {
        memset(entries, 0, sizeof(entries));
        snprintf(entries[0].name, sizeof(entries[0].name), "Barista");
        snprintf(entries[0].module, sizeof(entries[0].module), "modules/barista.so");
        snprintf(entries[0].model, sizeof(entries[0].model), "barista_model.bin");
        snprintf(entries[0].description, sizeof(entries[0].description), "Espresso Q&A (Barista)");
        count = 1;
        ESP_LOGW(TAG, "models.json missing/malformed; using built-in Barista entry");
    }
    ESP_LOGI(TAG, "picker: %d model(s) from %s/models.json", count, base);

    int selected = 0;
    draw_picker(entries, count, selected);

    while (1) {
        bsp_input_event_t event;
        // Drain queued input before pumping the next console line, so a
        // batched script cannot inject Enter/EXIT before earlier keys land.
        BaseType_t rc = xQueueReceive(input_event_queue, &event, 0);
        if (rc != pdTRUE) {
#ifdef BARISTA_TESTKIT
            console_pump();
#endif
            rc = xQueueReceive(input_event_queue, &event, pdMS_TO_TICKS(50));
        }
        if (rc != pdTRUE) continue;
        switch (event.type) {
            case INPUT_EVENT_TYPE_KEYBOARD: {
                char ch = event.args_keyboard.ascii;
                if (ch == '\n') {
                    launch_selected(base, entries, count, selected);
                } else if (ch == 'k' || ch == 'K') {
                    if (special_once_key(0) && selected > 0) { selected--; draw_picker(entries, count, selected); }
                } else if (ch == 'j' || ch == 'J') {
                    if (special_once_key(1) && selected + 1 < count) { selected++; draw_picker(entries, count, selected); }
                }
                break;
            }
            case INPUT_EVENT_TYPE_NAVIGATION: {
                if (!event.args_navigation.state) break;
                switch (event.args_navigation.key) {
                    case BSP_INPUT_NAVIGATION_KEY_F1: bsp_device_restart_to_launcher(); break;
                    case BSP_INPUT_NAVIGATION_KEY_F2: bsp_input_set_backlight_brightness(0); break;
                    case BSP_INPUT_NAVIGATION_KEY_F3: bsp_input_set_backlight_brightness(100); break;
                    case BSP_INPUT_NAVIGATION_KEY_UP: if (special_once_key(0) && selected > 0) { selected--; draw_picker(entries, count, selected); } break;
                    case BSP_INPUT_NAVIGATION_KEY_DOWN: if (special_once_key(1) && selected + 1 < count) { selected++; draw_picker(entries, count, selected); } break;
                    default: break;
                }
                break;
            }
            case INPUT_EVENT_TYPE_ACTION:
                ESP_LOGI(TAG, "Action event 0x%0" PRIX32 ": %s", (uint32_t)event.args_action.type, event.args_action.state ? "yes" : "no");
                break;
            case INPUT_EVENT_TYPE_SCANCODE: {
                // USB HID keys arrive as scancodes, not ASCII. gl_hidhost
                // marks releases with the 0x80 bit on plain (< 0x100)
                // codes; escaped (>= 0x100) codes are presses.
                unsigned int raw = (unsigned int)event.args_scancode.scancode;
                if (raw < 0x100 && (raw & BSP_INPUT_SCANCODE_RELEASE_MODIFIER)) break;
                if (raw >= 0x100) {
                    switch (raw) {
                        case BSP_INPUT_SCANCODE_ESCAPED_KPENTER:
                            launch_selected(base, entries, count, selected);
                            break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_UP:
                            if (special_once_key(0) && selected > 0) { selected--; draw_picker(entries, count, selected); }
                            break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN:
                            if (special_once_key(1) && selected + 1 < count) { selected++; draw_picker(entries, count, selected); }
                            break;
                        default:
                            ESP_LOGI(TAG, "Scancode event 0x%0" PRIX32, raw);
                            break;
                    }
                    break;
                }
                unsigned int code = raw & ~BSP_INPUT_SCANCODE_RELEASE_MODIFIER;
                switch (code) {
                    case BSP_INPUT_SCANCODE_ENTER:
                        launch_selected(base, entries, count, selected);
                        break;
                    case BSP_INPUT_SCANCODE_K:
                        if (special_once_key(0) && selected > 0) { selected--; draw_picker(entries, count, selected); }
                        break;
                    case BSP_INPUT_SCANCODE_J:
                        if (special_once_key(1) && selected + 1 < count) { selected++; draw_picker(entries, count, selected); }
                        break;
                    default:
                        ESP_LOGI(TAG, "Scancode event 0x%0" PRIX32, raw);
                        break;
                }
                break;
            }
            default: break;
        }
    }
}

static void draw_picker(const model_entry_t *entries, int count, int selected) {
    pax_background(&fb, 0xFF000000u);
    pax_simple_rect(&fb, 0xFFFFFFFFu, 0, 0, (int)display_v_res, 20);
    rendertext_draw(&fb, 0xFF000000u, NULL, 16.0f, 8, 2, "Barista models - Up/Down, Enter to load");
    int y = 36;
    for (int i = 0; i < count; i++) {
        if (i == selected) {
            pax_simple_rect(&fb, 0xFFFFFFFFu, 8, y - 2, (int)display_v_res - 16, 44);
            rendertext_draw(&fb, 0xFF000000u, NULL, 16.0f, 16, y, entries[i].name);
            rendertext_draw(&fb, 0xFF000000u, NULL, 16.0f, 16, y + 20, entries[i].description);
        } else {
            rendertext_draw(&fb, 0xFFFFFFFFu, NULL, 16.0f, 16, y, entries[i].name);
            rendertext_draw(&fb, 0xFFFFFFFFu, NULL, 16.0f, 16, y + 20, entries[i].description);
        }
        y += 56;
    }
    blit();
}
