#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "pax_gfx.h"

// Barista UI: scrollable transcript (most of the screen) + input box at the
// bottom, drawn with Hershey vector text (rendertext_draw, direct RGB565).
// Redraws are full-framebuffer (partial/window blits deferred to hardware
// verification); the transcript is kept in PSRAM so scrolling back is free.

typedef void (*ui_blit_fn)(void *ctx);

typedef struct {
    pax_buf_t *fb;
    ui_blit_fn blit;
    void *blit_ctx;
    int width;
    int height;
    char *transcript;
    size_t transcript_len;
    size_t transcript_cap;
    char input[512];
    int input_len;
    int scroll_lines; // lines scrolled up from the bottom; 0 = bottom
    char status[64];
} ui_state_t;

// Initialise the UI on the already-initialised framebuffer.
void ui_init(ui_state_t *ui, pax_buf_t *fb, ui_blit_fn blit, void *blit_ctx, int width, int height);

// Draw the whole framebuffer and blit it.
void ui_draw_and_blit(ui_state_t *ui);

// Append text to the transcript; auto-scrolls to the bottom when at the bottom.
void ui_append_text(ui_state_t *ui, const char *text);

// Emit callback matching barista_emit_fn: append one generated piece and redraw.
void ui_emit_piece(const char *word, bool space_before, void *ctx);

// Input editor actions.
void ui_key_char(ui_state_t *ui, char ch);
void ui_backspace(ui_state_t *ui);
void ui_clear_input(ui_state_t *ui);
const char *ui_input(ui_state_t *ui);

// Scroll the transcript by delta lines (positive = up/older, negative = down).
void ui_scroll_lines(ui_state_t *ui, int delta);
void ui_scroll_to_bottom(ui_state_t *ui);

void ui_set_status(ui_state_t *ui, const char *status);

// Exported from app.so (app_version.script) so dynamically loaded modules
// can use the picker-owned UI state via the app.so builtin.
ui_state_t *app_ui_state(void);
