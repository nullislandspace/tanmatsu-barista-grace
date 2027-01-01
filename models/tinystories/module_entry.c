#include <stdio.h>
#include <string.h>

#include "bsp/device.h"
#include "esp_log.h"
#include "gl_input.h"
#include "ui.h"
#include "tinystories_core.h"
#include "graceloader.h"

static const char TAG[] = "tinystories_module";

// Emit adapter: decoded token bytes have no embedded NULs (ASCII
// TinyStories domain), but copy into a NUL-terminated buffer anyway
// because ui_append_text uses strlen().
static void emit_bytes(const unsigned char *bytes, int len, void *ctx) {
    ui_state_t *ui = (ui_state_t *)ctx;
    if (!ui || !bytes || len <= 0) return;
    char buf[256];
    if (len >= (int)sizeof(buf)) len = (int)sizeof(buf) - 1;
    memcpy(buf, bytes, (size_t)len);
    buf[len] = '\0';
    ui_append_text(ui, buf);
}

// Module entrypoint: kbelf calls _start(argc, argv, envp) with
// argv[1] = module path, argv[2] = model.bin path (under the install
// basepath). The picker (app.so) owns BSP/display/input and exports the
// shared UI (ui_* + app_ui_state) via the app.so builtin; this module
// only runs generation against that shared UI and returns on Esc/F1,
// so the picker can unload it and show the list again.
// Unlike Barista there is no input box: Enter regenerates a story.
void _start(int argc, char const **argv, char const **envp) {
    (void)envp;
    ui_state_t *ui = app_ui_state();
    if (!ui || argc < 3 || !argv[2]) {
        ESP_LOGE(TAG, "bad entry argv (argc=%d)", argc);
        return;
    }
    tinystories_state_t state = {0};
    if (tinystories_init(&state, argv[2]) != 0) {
        ui_set_status(ui, "model load failed");
        ui_append_text(ui, "TinyStories: model load failed.\n");
        return;
    }
    ui_append_text(ui, "TinyStories — press Enter for a new story, Esc returns to the picker.\n");
    tinystories_stats_t stats;
    tinystories_generate(&state, emit_bytes, ui, &stats);
    ui_append_text(ui, "\n");
    {
        char status[64];
        snprintf(status, sizeof(status), "%d tokens, %.1f/s", stats.tokens, stats.tokens_per_sec);
        ui_set_status(ui, status);
    }

    QueueHandle_t input_queue = NULL;
    if (gl_input_get_queue(&input_queue) != ESP_OK || !input_queue) {
        ESP_LOGE(TAG, "gl_input_get_queue failed");
        return;
    }
    while (1) {
        bsp_input_event_t event;
        if (xQueueReceive(input_queue, &event, portMAX_DELAY) != pdTRUE) continue;
        switch (event.type) {
            case INPUT_EVENT_TYPE_KEYBOARD: {
                if (event.args_keyboard.ascii == '\n' && state.ready) {
                    ui_append_text(ui, "\n--- new story ---\n");
                    tinystories_stats_t s2;
                    tinystories_generate(&state, emit_bytes, ui, &s2);
                    ui_append_text(ui, "\n");
                    char status[64];
                    snprintf(status, sizeof(status), "%d tokens, %.1f/s", s2.tokens, s2.tokens_per_sec);
                    ui_set_status(ui, status);
                }
                break;
            }
            case INPUT_EVENT_TYPE_NAVIGATION: {
                if (!event.args_navigation.state) break;
                switch (event.args_navigation.key) {
                    case BSP_INPUT_NAVIGATION_KEY_UP: ui_scroll_lines(ui, 1); break;
                    case BSP_INPUT_NAVIGATION_KEY_DOWN: ui_scroll_lines(ui, -1); break;
                    case BSP_INPUT_NAVIGATION_KEY_PGUP: ui_scroll_lines(ui, 10); break;
                    case BSP_INPUT_NAVIGATION_KEY_PGDN: ui_scroll_lines(ui, -10); break;
                    case BSP_INPUT_NAVIGATION_KEY_HOME: ui_scroll_lines(ui, 1000); break;
                    case BSP_INPUT_NAVIGATION_KEY_END: ui_scroll_to_bottom(ui); break;
                    case BSP_INPUT_NAVIGATION_KEY_ESC: return;
                    case BSP_INPUT_NAVIGATION_KEY_F1: bsp_device_restart_to_launcher(); break;
                    default: break;
                }
                break;
            }
            default:
                break;
        }
    }
}
