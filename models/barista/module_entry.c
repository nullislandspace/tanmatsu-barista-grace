#include <stdio.h>
#include <string.h>

#include "bsp/device.h"
#include "esp_log.h"
#include "gl_input.h"
#include "ui.h"
#include "barista_core.h"
#include "graceloader.h"

static const char TAG[] = "barista_module";

// Module entrypoint: kbelf calls _start(argc, argv, envp) with
// argv[1] = module path, argv[2] = model.bin path (under the install
// basepath). The picker (app.so) owns BSP/display/input and exports the
// shared UI (ui_* + app_ui_state) via the app.so builtin; this module
// only runs generation against that shared UI and returns on Esc/F1,
// so the picker can unload it and show the list again.
void _start(int argc, char const **argv, char const **envp) {
    (void)envp;
    ui_state_t *ui = app_ui_state();
    if (!ui || argc < 3 || !argv[2]) {
        ESP_LOGE(TAG, "bad entry argv (argc=%d)", argc);
        return;
    }
    barista_state_t state = {0};
    if (barista_init(&state, argv[2]) != 0) {
        ui_set_status(ui, "model load failed");
        ui_append_text(ui, "Barista: model load failed.\n");
        return;
    }
    ui_set_status(ui, "READY>");
    ui_append_text(ui, "Barista — type a question and press Enter. Esc returns to the picker.\n");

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
                char ch = event.args_keyboard.ascii;
                if (ch == '\n') {
                    if (ui->input_len && state.ready) {
                        char question[512];
                        snprintf(question, sizeof(question), "%s", ui->input);
                        ui_append_text(ui, "Q: ");
                        ui_append_text(ui, question);
                        ui_append_text(ui, "\n");
                        ui_clear_input(ui);
                        barista_stats_t stats;
                        barista_answer(&state, question, ui_emit_piece, ui, &stats);
                        ui_append_text(ui, "\n");
                        char status[64];
                        snprintf(status, sizeof(status), "%d pieces, %.1f/s", stats.pieces, stats.pieces_per_sec);
                        ui_set_status(ui, status);
                    }
                    ui_clear_input(ui);
                } else if (ch == '\b') {
                    ui_backspace(ui);
                } else if (ch == 3) {
                    ui_clear_input(ui);
                } else {
                    ui_key_char(ui, ch);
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
                    case BSP_INPUT_NAVIGATION_KEY_BACKSPACE: ui_backspace(ui); break;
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
