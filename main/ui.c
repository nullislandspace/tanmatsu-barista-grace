#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "se_text.h"
#include "shapes/pax_misc.h"
#include "shapes/pax_rects.h"

#define UI_FONT_SIZE 16.0f
#define UI_LINE_HEIGHT 20
#define UI_MARGIN 8
#define UI_STATUS_HEIGHT 20
#define UI_INPUT_HEIGHT 56
#define UI_TRANSCRIPT_CAP (32 * 1024)

#define UI_BLACK 0xFF000000u
#define UI_WHITE 0xFFFFFFFFu
#define UI_DARK 0xFF111111u

static float text_width(const char *text) {
    return rendertext_size(NULL, UI_FONT_SIZE, text).x;
}

// Build wrapped lines into a scratch array of NUL-terminated strings.
// Returns the line count; lines are malloc'ed (freed by the caller).
static int build_lines(const char *text, int max_width, char ***lines_out) {
    int max_lines = 256;
    char **lines = heap_caps_malloc((size_t)max_lines * sizeof(char *), MALLOC_CAP_SPIRAM);
    if (!lines) return 0;
    int count = 0;
    char *line = heap_caps_malloc((size_t)max_width + 2, MALLOC_CAP_SPIRAM);
    if (!line) {
        heap_caps_free(lines);
        return 0;
    }
    int line_len = 0;
    for (const char *p = text; ; p++) {
        char c = *p;
        if (c == '\n' || c == '\0') {
            line[line_len] = '\0';
            if (count < max_lines) lines[count++] = line;
            else {
                // Cap reached: drop the oldest line.
                heap_caps_free(lines[0]);
                memmove(lines, lines + 1, (size_t)(count - 1) * sizeof(char *));
                count--;
                lines[count++] = line;
            }
            line = heap_caps_malloc((size_t)max_width + 2, MALLOC_CAP_SPIRAM);
            if (!line) break;
            line_len = 0;
            if (c == '\0') break;
            continue;
        }
        // Try appending the character; wrap if it would overflow.
        line[line_len] = c;
        line[line_len + 1] = '\0';
        if (text_width(line) > (float)max_width && line_len > 0) {
            line[line_len] = '\0';
            if (count < max_lines) lines[count++] = line;
            else {
                heap_caps_free(lines[0]);
                memmove(lines, lines + 1, (size_t)(count - 1) * sizeof(char *));
                count--;
                lines[count++] = line;
            }
            line = heap_caps_malloc((size_t)max_width + 2, MALLOC_CAP_SPIRAM);
            if (!line) break;
            line[0] = c;
            line[1] = '\0';
            line_len = 1;
        } else {
            line_len++;
        }
    }
    *lines_out = lines;
    return count;
}

static void free_lines(char **lines, int count) {
    for (int i = 0; i < count; i++) heap_caps_free(lines[i]);
    heap_caps_free(lines);
}

void ui_init(ui_state_t *ui, pax_buf_t *fb, ui_blit_fn blit, void *blit_ctx, int width, int height) {
    memset(ui, 0, sizeof(*ui));
    ui->fb = fb;
    ui->blit = blit;
    ui->blit_ctx = blit_ctx;
    ui->width = width;
    ui->height = height;
    ui->transcript_cap = UI_TRANSCRIPT_CAP;
    ui->transcript = heap_caps_malloc(ui->transcript_cap, MALLOC_CAP_SPIRAM);
    if (!ui->transcript) {
        ui->transcript = malloc(ui->transcript_cap);
    }
    if (ui->transcript) ui->transcript[0] = '\0';
    snprintf(ui->status, sizeof(ui->status), "READY>");
}

void ui_draw_and_blit(ui_state_t *ui) {
    if (!ui->fb) return;
    pax_background(ui->fb, UI_BLACK);

    // Status bar at the top.
    pax_simple_rect(ui->fb, UI_WHITE, 0, 0, ui->width, UI_STATUS_HEIGHT);
    rendertext_draw(ui->fb, UI_BLACK, NULL, UI_FONT_SIZE, UI_MARGIN, 2, ui->status);

    // Transcript area.
    int transcript_top = UI_STATUS_HEIGHT;
    int transcript_height = ui->height - UI_STATUS_HEIGHT - UI_INPUT_HEIGHT;
    int max_width = ui->width - 2 * UI_MARGIN;
    if (transcript_height > 0 && max_width > 0 && ui->transcript) {
        char **lines = NULL;
        int count = build_lines(ui->transcript, max_width, &lines);
        int visible = transcript_height / UI_LINE_HEIGHT;
        if (visible > 0 && count > 0) {
            int start = count - visible;
            if (start < 0) start = 0;
            int max_scroll = count - visible;
            if (max_scroll < 0) max_scroll = 0;
            if (ui->scroll_lines > max_scroll) ui->scroll_lines = max_scroll;
            start -= ui->scroll_lines;
            if (start < 0) start = 0;
            for (int i = start; i < count && i < start + visible; i++) {
                rendertext_draw(ui->fb, UI_WHITE, NULL, UI_FONT_SIZE,
                                UI_MARGIN, transcript_top + (i - start) * UI_LINE_HEIGHT, lines[i]);
            }
        }
        if (lines) free_lines(lines, count);
    }

    // Input box at the bottom.
    int input_y = ui->height - UI_INPUT_HEIGHT;
    pax_simple_rect(ui->fb, UI_WHITE, 0, input_y, ui->width, UI_INPUT_HEIGHT);
    char prompt[520];
    snprintf(prompt, sizeof(prompt), "> %s", ui->input);
    rendertext_draw(ui->fb, UI_BLACK, NULL, UI_FONT_SIZE, UI_MARGIN, input_y + 16, prompt);
    // Cursor: black bar just past the prompt text.
    pax_simple_rect(ui->fb, UI_BLACK, (int)((float)UI_MARGIN + text_width(prompt)), input_y + 16, 3, 16);

    if (ui->blit) ui->blit(ui->blit_ctx);
}

void ui_append_text(ui_state_t *ui, const char *text) {
    if (!ui->transcript) return;
    size_t add = strlen(text);
    if (ui->transcript_len + add + 1 > ui->transcript_cap) {
        // Drop the oldest complete line to make room.
        size_t overflow = ui->transcript_len + add + 1 - ui->transcript_cap;
        char *nl = strchr(ui->transcript, '\n');
        size_t drop = nl ? (size_t)(nl - ui->transcript) + 1 : overflow;
        if (drop > ui->transcript_len) drop = ui->transcript_len;
        memmove(ui->transcript, ui->transcript + drop, ui->transcript_len - drop + 1);
        ui->transcript_len -= drop;
    }
    memcpy(ui->transcript + ui->transcript_len, text, add);
    ui->transcript_len += add;
    ui->transcript[ui->transcript_len] = '\0';
    if (ui->scroll_lines == 0) ui_draw_and_blit(ui);
}

void ui_emit_piece(const char *word, bool space_before, void *ctx) {
    ui_state_t *ui = (ui_state_t *)ctx;
    if (!ui) return;
    if (space_before) ui_append_text(ui, " ");
    ui_append_text(ui, word);
}

void ui_key_char(ui_state_t *ui, char ch) {
    if (ch >= 32 && ch < 127 && ui->input_len < (int)sizeof(ui->input) - 1) {
        ui->input[ui->input_len++] = ch;
        ui->input[ui->input_len] = '\0';
        ui_draw_and_blit(ui);
    }
}

void ui_backspace(ui_state_t *ui) {
    if (ui->input_len > 0) {
        ui->input_len--;
        ui->input[ui->input_len] = '\0';
        ui_draw_and_blit(ui);
    }
}

void ui_clear_input(ui_state_t *ui) {
    ui->input_len = 0;
    ui->input[0] = '\0';
    ui_draw_and_blit(ui);
}

const char *ui_input(ui_state_t *ui) {
    return ui->input;
}

void ui_scroll_lines(ui_state_t *ui, int delta) {
    ui->scroll_lines += delta;
    if (ui->scroll_lines < 0) ui->scroll_lines = 0;
    ui_draw_and_blit(ui);
}

void ui_scroll_to_bottom(ui_state_t *ui) {
    ui->scroll_lines = 0;
    ui_draw_and_blit(ui);
}

void ui_set_status(ui_state_t *ui, const char *status) {
    snprintf(ui->status, sizeof(ui->status), "%s", status);
    ui_draw_and_blit(ui);
}
