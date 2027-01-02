#include <stdio.h>
#include <inttypes.h>
#include <string.h>

#include "bsp/device.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "gl_input.h"
#include "ui.h"
#include "tanmatsuexpert_core.h"
#include "graceloader.h"
#ifdef TANMATSUEXPERT_TESTKIT
#include "console.h"
#endif

static const char TAG[] = "tanmatsuexpert_module";

// One physical HID key arrives as SCANCODE, then NAVIGATION, then
// KEYBOARD (gl_hidhost injects all three). Guard special keys so only
// the first event acts; later duplicates within 100 ms are dropped.
static int64_t last_special_us = 0;
static bool special_once(void) {
    int64_t now = esp_timer_get_time();
    if (now - last_special_us < 100000) return false;
    last_special_us = now;
    return true;
}

// Module entrypoint: kbelf calls _start(argc, argv, envp) with
// argv[1] = module path, argv[2] = model.bin path (under the install
// basepath). The picker (app.so) owns BSP/display/input and exports the
// shared UI (ui_* + app_ui_state) via the app.so builtin; this module
// only runs generation against that shared UI and returns on Esc/F1,
// so the picker can unload it and show the list again.

// Submit the current input line as a question. Used by KEYBOARD Enter,
// NAVIGATION RETURN and SCANCODE ENTER/KPENTER (USB Enter has no ASCII
// mapping, so it never arrives as KEYBOARD).
static void submit_question(ui_state_t *ui, tanmatsuexpert_state_t *state) {
    if (!special_once()) return;
    if (!ui->input_len || !state->ready) {
        ui_clear_input(ui);
        return;
    }
    char question[512];
    snprintf(question, sizeof(question), "%s", ui->input);
    ui_append_text(ui, "Q: ");
    ui_append_text(ui, question);
    ui_append_text(ui, "\n");
    ui_clear_input(ui);
    tanmatsuexpert_stats_t stats;
    tanmatsuexpert_answer(state, question, ui_emit_piece, ui, &stats);
    ui_append_text(ui, "\n");
    char status[64];
    snprintf(status, sizeof(status), "%d pieces, %.1f/s", stats.pieces, stats.pieces_per_sec);
    ui_set_status(ui, status);
}

void _start(int argc, char const **argv, char const **envp) {
    (void)envp;
    ui_state_t *ui = app_ui_state();
    if (!ui || argc < 3 || !argv[2]) {
        ESP_LOGE(TAG, "bad entry argv (argc=%d)", argc);
        return;
    }
    tanmatsuexpert_state_t state = {0};
    if (tanmatsuexpert_init(&state, argv[2]) != 0) {
        ui_set_status(ui, "model load failed");
        ui_append_text(ui, "Tanmatsu Expert: model load failed.\n");
        tanmatsuexpert_teardown(&state);
        return;
    }
    ui_set_status(ui, "READY>");
    ui_append_text(ui, "Tanmatsu Expert — type a question and press Enter. Esc returns to the picker.\n");

    QueueHandle_t input_queue = NULL;
    if (gl_input_get_queue(&input_queue) != ESP_OK || !input_queue) {
        ESP_LOGE(TAG, "gl_input_get_queue failed");
        tanmatsuexpert_teardown(&state);
        return;
    }
    while (1) {
        bsp_input_event_t event;
        // Drain queued input before pumping the next console line, so a
        // batched script cannot inject Enter/EXIT before earlier keys land.
        BaseType_t rc = xQueueReceive(input_queue, &event, 0);
        if (rc != pdTRUE) {
#ifdef TANMATSUEXPERT_TESTKIT
            console_pump();
#endif
            rc = xQueueReceive(input_queue, &event, pdMS_TO_TICKS(50));
        }
        if (rc != pdTRUE) continue;
        switch (event.type) {
            case INPUT_EVENT_TYPE_KEYBOARD: {
                char ch = event.args_keyboard.ascii;
                ESP_LOGI(TAG, "keyboard ascii=%d", (int)(unsigned char)ch);
                if (ch == '\n') {
                    submit_question(ui, &state);
                } else if (ch == '\b') {
                    if (special_once()) ui_backspace(ui);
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
                    case BSP_INPUT_NAVIGATION_KEY_RETURN: submit_question(ui, &state); break;
                    case BSP_INPUT_NAVIGATION_KEY_UP: if (special_once()) ui_scroll_lines(ui, 1); break;
                    case BSP_INPUT_NAVIGATION_KEY_DOWN: if (special_once()) ui_scroll_lines(ui, -1); break;
                    case BSP_INPUT_NAVIGATION_KEY_PGUP: if (special_once()) ui_scroll_lines(ui, 10); break;
                    case BSP_INPUT_NAVIGATION_KEY_PGDN: if (special_once()) ui_scroll_lines(ui, -10); break;
                    case BSP_INPUT_NAVIGATION_KEY_HOME: if (special_once()) ui_scroll_lines(ui, 1000); break;
                    case BSP_INPUT_NAVIGATION_KEY_END: if (special_once()) ui_scroll_to_bottom(ui); break;
                    case BSP_INPUT_NAVIGATION_KEY_BACKSPACE: if (special_once()) ui_backspace(ui); break;
                    case BSP_INPUT_NAVIGATION_KEY_ESC: if (special_once()) { tanmatsuexpert_teardown(&state); return; } break;
                    case BSP_INPUT_NAVIGATION_KEY_F1: if (special_once()) bsp_device_restart_to_launcher(); break;
                    default: break;
                }
                break;
            }
            case INPUT_EVENT_TYPE_SCANCODE: {
                unsigned int raw = (unsigned int)event.args_scancode.scancode;
                ESP_LOGI(TAG, "scancode 0x%0" PRIX32, raw);
                if (raw < 0x100 && (raw & BSP_INPUT_SCANCODE_RELEASE_MODIFIER)) break;
                if (raw >= 0x100) {
                    switch (raw) {
                        case BSP_INPUT_SCANCODE_ESCAPED_KPENTER: submit_question(ui, &state); break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_UP: if (special_once()) ui_scroll_lines(ui, 1); break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_DOWN: if (special_once()) ui_scroll_lines(ui, -1); break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_PGUP: if (special_once()) ui_scroll_lines(ui, 10); break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_PGDN: if (special_once()) ui_scroll_lines(ui, -10); break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_HOME: if (special_once()) ui_scroll_lines(ui, 1000); break;
                        case BSP_INPUT_SCANCODE_ESCAPED_GREY_END: if (special_once()) ui_scroll_to_bottom(ui); break;
                        default: break;
                    }
                    break;
                }
                unsigned int code = raw & ~BSP_INPUT_SCANCODE_RELEASE_MODIFIER;
                switch (code) {
                    case BSP_INPUT_SCANCODE_ENTER: submit_question(ui, &state); break;
                    case BSP_INPUT_SCANCODE_BACKSPACE: if (special_once()) ui_backspace(ui); break;
                    case BSP_INPUT_SCANCODE_ESC: if (special_once()) { tanmatsuexpert_teardown(&state); return; } break;
                    case BSP_INPUT_SCANCODE_F1: if (special_once()) bsp_device_restart_to_launcher(); break;
                    default: break;
                }
                break;
            }
            default:
                break;
        }
    }
}
