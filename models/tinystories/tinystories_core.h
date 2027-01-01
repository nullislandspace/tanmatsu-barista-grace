#pragma once

#include <stddef.h>
#include <stdint.h>

// TinyStories core: model loading, staging, dual-core matvec and generation.
// Ported from esp32-ai firmware/esp32_tinystories/esp32_tinystories.ino
// (esp32-ai commit 52ebcbb, MIT, see models/tinystories/LICENSE); the
// vendored runtime header llm.h is included verbatim.
// Model image is loaded from SD into PSRAM; the hot working set goes to
// internal RAM first. Generation emits decoded token bytes through a
// callback so the UI can render them without the core knowing about it.

typedef void (*tinystories_emit_fn)(const unsigned char *bytes, int len, void *ctx);

typedef struct {
  int tokens;
  double ms;
  double tokens_per_sec;
  uint64_t input_us, attn_us, ffn_us, ple_us, head_us;
  uint32_t forwards;
  size_t internal_free;
  size_t psram_free;
} tinystories_stats_t;

typedef struct {
  void *image;
  size_t image_len;
  uint32_t fingerprint;
  int staged;
  int sram_fallbacks;
  int dual_core_active;
  int ready;
} tinystories_state_t;

// Load model.bin from model_path (SD), bind it, run the boot guards,
// allocate scratch, stage int8 tensors and start the Core 1 worker.
// Returns 0 on success; on failure logs the reason and returns -1.
int tinystories_init(tinystories_state_t *state, const char *model_path);

// Stop the Core 1 worker and free every allocation made by
// tinystories_init (model image, int8 staging, scratch, SRAM norm
// copies). Safe to call after a failed init, too.
void tinystories_teardown(tinystories_state_t *state);

// Prime with the fixed prompt and generate N_GENERATE tokens, emitting
// each decoded token through emit. Fills stats on every call.
void tinystories_generate(tinystories_state_t *state,
                         tinystories_emit_fn emit, void *ctx,
                         tinystories_stats_t *stats);
