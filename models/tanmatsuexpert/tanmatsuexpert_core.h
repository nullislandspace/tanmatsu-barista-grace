#pragma once

#include <stddef.h>
#include <stdint.h>

// Tanmatsu Expert core: model loading, staging, dual-core matvec and generation.
// Renamed copy of the Barista core, ported from esp32-ai
// firmware/esp32_barista/esp32_barista.ino (esp32-ai commit 52ebcbb, MIT,
// see models/tanmatsuexpert/LICENSE); the vendored runtime
// headers (llm.h, bpe_tokenizer.h) are included verbatim.
// Model image is loaded from SD into PSRAM; the hot working set goes to
// internal RAM first. Generation emits output pieces through a callback
// so the UI (Phase 6) can render them without the core knowing about it.

typedef void (*tanmatsuexpert_emit_fn)(const char *word, bool space_before, void *ctx);

typedef struct {
  int pieces;
  double ms;
  double pieces_per_sec;
  uint64_t input_us, attn_us, ffn_us, ple_us, head_us;
  uint32_t forwards;
  size_t internal_free;
  size_t psram_free;
} tanmatsuexpert_stats_t;

typedef struct {
  void *image;
  size_t image_len;
  uint32_t fingerprint;
  int staged;
  int sram_fallbacks;
  int dual_core_active;
  int ready;
} tanmatsuexpert_state_t;

// Load model.bin from model_path (SD), bind it, run the boot guards,
// allocate scratch, stage int8 tensors and start the Core 1 worker.
// Returns 0 on success; on failure logs the reason and returns -1.
int tanmatsuexpert_init(tanmatsuexpert_state_t *state, const char *model_path);

// Stop the Core 1 worker and free every allocation made by
// tanmatsuexpert_init (model image, int8 staging, scratch, SRAM norm
// copies). Safe to call after a failed init, too.
void tanmatsuexpert_teardown(tanmatsuexpert_state_t *state);

// Encode question and generate one answer, emitting each piece.
// Fills stats (profile buckets and heap free) on every call.
void tanmatsuexpert_answer(tanmatsuexpert_state_t *state, const char *question,
                    tanmatsuexpert_emit_fn emit, void *ctx, tanmatsuexpert_stats_t *stats);
