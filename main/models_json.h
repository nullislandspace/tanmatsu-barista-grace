#pragma once

#include <stddef.h>

// Minimal hand-rolled scanner for the fixed models.json schema:
//   [ { "name": "...", "module": "...", "model": "...", "description": "..." }, ... ]
// No JSON library is exported by Graceloader, so this parses only string
// fields in this shape. Returns the number of entries parsed, or -1 if
// the text has no complete object.

typedef struct {
    char name[64];
    char module[160];
    char model[160];
    char description[160];
} model_entry_t;

int models_json_parse(const char *text, model_entry_t *out, int max);
