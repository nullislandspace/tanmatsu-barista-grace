#include "console.h"
#include "debugcon.h"
#include "report.h"
#include "bsp/device.h"
#include "bsp/input.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

static char const TAG[] = "console";

static void inject_navigation(bsp_input_navigation_key_t key) {
    bsp_input_event_t event = {0};
    event.type = INPUT_EVENT_TYPE_NAVIGATION;
    event.args_navigation.key = key;
    event.args_navigation.state = true;
    (void)bsp_input_inject_event(&event);
}

static void inject_scancode(bsp_input_scancode_t code) {
    bsp_input_event_t event = {0};
    event.type = INPUT_EVENT_TYPE_SCANCODE;
    event.args_scancode.scancode = code;
    (void)bsp_input_inject_event(&event);
}

static void inject_keyboard(char ascii) {
    bsp_input_event_t event = {0};
    event.type = INPUT_EVENT_TYPE_KEYBOARD;
    event.args_keyboard.ascii = ascii;
    (void)bsp_input_inject_event(&event);
}

static bool verb_is(char const* line, char const* verb) {
    size_t len = strlen(verb);
    return strncmp(line, verb, len) == 0 && (line[len] == '\0' || line[len] == ' ');
}

bool console_handles(char const* line) {
    return verb_is(line, "UP") || verb_is(line, "DOWN") || verb_is(line, "ENTER") ||
           verb_is(line, "ESC") || verb_is(line, "F1") || verb_is(line, "TYPE") ||
           verb_is(line, "WAIT") || verb_is(line, "STATUS");
}

static void handle_line(char const* line) {
    if (strcmp(line, "EXIT") == 0 || strcmp(line, "BADGELINK") == 0) {
        bsp_device_restart_to_launcher();
        return;
    }
    if (verb_is(line, "UP")) inject_navigation(BSP_INPUT_NAVIGATION_KEY_UP);
    else if (verb_is(line, "DOWN")) inject_navigation(BSP_INPUT_NAVIGATION_KEY_DOWN);
    else if (verb_is(line, "ENTER")) inject_scancode(BSP_INPUT_SCANCODE_ENTER);
    else if (verb_is(line, "ESC")) inject_scancode(BSP_INPUT_SCANCODE_ESC);
    else if (verb_is(line, "F1")) inject_scancode(BSP_INPUT_SCANCODE_F1);
    else if (verb_is(line, "TYPE")) {
        char const* text = line + 5;
        while (*text && *text != '\n') inject_keyboard(*text++);
    } else if (verb_is(line, "WAIT")) {
        unsigned ms = 0;
        if (sscanf(line + 5, "%u", &ms) == 1 && ms) vTaskDelay(pdMS_TO_TICKS(ms));
    } else if (verb_is(line, "STATUS")) {
        report_emitf("STATUS",
                     "{\"t\":\"status\",\"app\":\"at.cavac.barista\","
                     "\"free_int\":%u,\"free_psram\":%u}",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    } else {
        ESP_LOGW(TAG, "unknown console verb: %s", line);
    }
}

void console_pump(void) {
    // One line per call: the caller then drains the input queue, so an
    // injected event is acted on before the next console line is pumped.
    // Draining the whole queue here would starve the input loop when the
    // host dumps a whole script into the debug console at once.
    char line[DEBUGCON_LINE_MAX];
    if (debugcon_poll(line)) handle_line(line);
}
