#include "models_json.h"

#include <stdio.h>
#include <string.h>

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

// Parse a quoted string starting at p (p points at '"'). Returns pointer past
// the closing quote, or NULL if unterminated. Copies at most dst_len-1 chars.
static const char *parse_string(const char *p, char *dst, size_t dst_len) {
    if (*p != '"') return NULL;
    p++;
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (n + 1 < dst_len) dst[n++] = *p;
        } else if (n + 1 < dst_len) {
            dst[n++] = *p;
        }
        p++;
    }
    if (*p != '"') return NULL;
    dst[n] = '\0';
    return p + 1;
}

static void set_field(model_entry_t *entry, const char *key, const char *value) {
    if (strcmp(key, "name") == 0) snprintf(entry->name, sizeof(entry->name), "%s", value);
    else if (strcmp(key, "module") == 0) snprintf(entry->module, sizeof(entry->module), "%s", value);
    else if (strcmp(key, "model") == 0) snprintf(entry->model, sizeof(entry->model), "%s", value);
    else if (strcmp(key, "description") == 0) snprintf(entry->description, sizeof(entry->description), "%s", value);
}

int models_json_parse(const char *text, model_entry_t *out, int max) {
    if (!text || !out || max <= 0) return -1;
    int count = 0;
    const char *p = text;
    while ((p = strchr(p, '{')) != NULL) {
        model_entry_t entry;
        memset(&entry, 0, sizeof(entry));
        p++;
        int ok = 0;
        while (*p) {
            p = skip_ws(p);
            if (*p == '}') {
                ok = 1;
                p++;
                break;
            }
            if (*p == ',') {
                p++;
                continue;
            }
            char key[32] = {0};
            const char *after = parse_string(p, key, sizeof(key));
            if (!after) break;
            p = skip_ws(after);
            if (*p != ':') break;
            p = skip_ws(p + 1);
            char value[160] = {0};
            const char *after_value = parse_string(p, value, sizeof(value));
            if (!after_value) break;
            p = after_value;
            set_field(&entry, key, value);
        }
        if (!ok) break;
        if (entry.name[0] && entry.module[0] && entry.model[0] && count < max) {
            out[count++] = entry;
        }
    }
    return count > 0 ? count : -1;
}
