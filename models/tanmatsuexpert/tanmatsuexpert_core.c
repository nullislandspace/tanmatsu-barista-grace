#include "tanmatsuexpert_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#define LLM_INT8_ACT 1
#define LLM_PROFILE 1
#define LLM_PROFILE_NOW() esp_timer_get_time()
#include "llm.h"
#include "bpe_tokenizer.h"
#include "generated/tokenizer_encoder.h"
#include "generated/tanmatsuexpert_words.h"
#include "generated/tanmatsuexpert_out2in.h"

#define TANMATSUEXPERT_ANSWER_ROOM 56
#define TANMATSUEXPERT_MAX_PIECES 48
#define TANMATSUEXPERT_BOUNCE_BYTES 4096
#ifndef TANMATSUEXPERT_DUAL_CORE
#define TANMATSUEXPERT_DUAL_CORE 1
#endif

static const char *TAG = "tanmatsuexpert";

static Model model;
static Scratch scratch;
static BpeTokenizer tokenizer;
static int sram_fallbacks = 0;

static volatile bool worker_stop = false;

// Registry of every heap allocation made by init, so teardown can
// free them all (the staged int8 buffers are only reachable through
// the QT pointers, scratch/norm copies through statics).
static void *tracked[160];
static int tracked_count = 0;
static void track(void *p) {
  if (p && tracked_count < (int)(sizeof(tracked) / sizeof(tracked[0])))
    tracked[tracked_count++] = p;
}

// Remove a pointer from the registry before freeing it manually, so
// teardown does not free it a second time.
static void untrack(void *p) {
  for (int i = 0; i < tracked_count; i++) {
    if (tracked[i] == p) {
      tracked[i] = tracked[--tracked_count];
      return;
    }
  }
}

// ---- dual-core per-layer matvec (worker pinned to Core 1) ------------------
static TaskHandle_t worker_h, main_h;
static const QT *job_t;
static const int8_t *job_xq;
static float job_xs;
static float *job_y;
static int job_split;

static void worker_main(void *arg) {
  (void)arg;
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (worker_stop) {
      vTaskDelete(NULL);
    }
    matvec_i8_range(job_t, job_xq, job_xs, job_y, 0, job_split);
    xTaskNotifyGive(main_h);
  }
}

static void layer_matvec_par(const QT *t, const float *x, float *y) {
  static int8_t xq[LLM_Q8_MAX_INPUT];
  float xs;
  if (t->w8 == NULL || t->rows < 128) {
    MATVEC(t, x, y);
    return;
  }
  quantize_act(x, t->cols, xq, &xs);
  job_t = t;
  job_xq = xq;
  job_xs = xs;
  job_y = y;
  job_split = t->rows / 2;
  xTaskNotifyGive(worker_h);
  matvec_i8_range(t, xq, xs, y, job_split, t->rows);
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}

// ---- allocation tiers ------------------------------------------------------
static void *ps(size_t n) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
  track(p);
  return p;
}

static void *ps_or_die(size_t n, const char *what) {
  void *p = ps(n);
  if (!p) {
    ESP_LOGE(TAG, "PSRAM alloc failed: %s (%u)", what, (unsigned)n);
    return NULL;
  }
  return p;
}

// Internal SRAM for the hot working set, PSRAM fallback (counted and logged).
static void *sram_or_ps(size_t n, const char *what) {
  void *p = heap_caps_malloc(n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  track(p);
  if (p) return p;
  ++sram_fallbacks;
  ESP_LOGW(TAG, "SRAM full, %s -> PSRAM (%u B)", what, (unsigned)n);
  return ps_or_die(n, what);
}

// Relocate RMSNorm weight vectors into internal RAM (4-byte aligned).
static void copy_norms_to_sram(void) {
  Cfg *c = &model.c;
  int D = c->dim, L = c->n_layers, P = c->ple_dim;
  size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const float **vecs[3 * 32 + 2];
  int n_vec = 0, sizes[3 * 32 + 2];
  vecs[n_vec] = &model.ple_proj_norm;
  sizes[n_vec++] = P;
  for (int l = 0; l < L; l++) {
    vecs[n_vec] = &model.attn_norm[l];
    sizes[n_vec++] = D;
    vecs[n_vec] = &model.ffn_norm[l];
    sizes[n_vec++] = D;
    vecs[n_vec] = &model.ple_norm[l];
    sizes[n_vec++] = D;
  }
  vecs[n_vec] = &model.out_norm;
  sizes[n_vec++] = D;
  int moved = 0;
  for (int i = 0; i < n_vec; i++) {
    size_t bytes = (size_t)sizes[i] * sizeof(float);
    void *dst = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    track(dst);
    if (!dst) {
      ++sram_fallbacks;
      continue;
    }
    memcpy(dst, *vecs[i], bytes);
    *vecs[i] = (const float *)dst;
    ++moved;
  }
  ESP_LOGI(TAG, "norms in SRAM: %d/%d vectors, %u B", moved, n_vec,
           (unsigned)(before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
}

static int alloc_scratch(void) {
  Cfg *c = &model.c;
  int D = c->dim, L = c->n_layers, P = c->ple_dim, F = c->ffn, S = c->seq_len;
  size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  scratch.x = (float *)sram_or_ps((size_t)D * 4, "x");
  scratch.h = (float *)sram_or_ps((size_t)(F > D ? F : D) * 4, "h");
  scratch.qkv = (float *)sram_or_ps((size_t)3 * D * 4, "qkv");
  scratch.att = (float *)sram_or_ps((size_t)D * 4, "att");
  scratch.g1 = (float *)sram_or_ps((size_t)F * 4, "g1");
  scratch.g2 = (float *)sram_or_ps((size_t)(P > F ? P : F) * 4, "g2");
  scratch.ple = (float *)sram_or_ps((size_t)L * P * 4, "ple");
  scratch.tmpP = (float *)sram_or_ps((size_t)L * P * 4, "tmpP");
  scratch.trow = (float *)sram_or_ps((size_t)L * P * 4, "trow");
  scratch.logits = (float *)sram_or_ps((size_t)model.out_vocab * 4, "logits");
  scratch.scores = (float *)sram_or_ps((size_t)S * 4, "scores");
  scratch.kcache = (float *)ps_or_die((size_t)L * S * D * 4, "kcache");
  scratch.vcache = (float *)ps_or_die((size_t)L * S * D * 4, "vcache");
  if (!scratch.x || !scratch.h || !scratch.qkv || !scratch.att || !scratch.g1 ||
      !scratch.g2 || !scratch.ple || !scratch.tmpP || !scratch.trow ||
      !scratch.logits || !scratch.scores || !scratch.kcache || !scratch.vcache)
    return -1;
  ESP_LOGI(TAG, "scratch in SRAM: %u B",
           (unsigned)(before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
  copy_norms_to_sram();
  ESP_LOGI(TAG, "sram free %.0f KB",
            heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024.0);
  return 0;
}

// ---- SD model loader -------------------------------------------------------
// Read model.bin in <=4 KB internal-RAM bounce chunks into a PSRAM image,
// computing the FNV-1a fingerprint over the bytes as they land.
static int load_model_from_sd(tanmatsuexpert_state_t *state, const char *model_path) {
  FILE *f = fopen(model_path, "rb");
  if (!f) {
    ESP_LOGE(TAG, "model open failed: %s", model_path);
    return -1;
  }
  if (fseek(f, 0, SEEK_END) != 0) {
    ESP_LOGE(TAG, "model seek failed: %s", model_path);
    fclose(f);
    return -1;
  }
  long len_long = ftell(f);
  if (len_long <= 0 || (size_t)len_long > 64 * 1024 * 1024) {
    ESP_LOGE(TAG, "model size implausible: %ld", len_long);
    fclose(f);
    return -1;
  }
  size_t len = (size_t)len_long;
  if (fseek(f, 0, SEEK_SET) != 0) {
    ESP_LOGE(TAG, "model seek failed: %s", model_path);
    fclose(f);
    return -1;
  }
  uint8_t *image = (uint8_t *)ps(len);
  if (!image) {
    ESP_LOGE(TAG, "PSRAM alloc failed: model image (%u B)", (unsigned)len);
    fclose(f);
    return -1;
  }
  uint8_t *bounce =
      (uint8_t *)heap_caps_malloc(TANMATSUEXPERT_BOUNCE_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!bounce) {
    ESP_LOGE(TAG, "internal bounce alloc failed (%u B)", TANMATSUEXPERT_BOUNCE_BYTES);
    untrack(image);
    free(image);
    fclose(f);
    return -1;
  }
  uint32_t fp = 2166136261u;
  size_t done = 0;
  while (done < len) {
    size_t want = len - done;
    if (want > TANMATSUEXPERT_BOUNCE_BYTES) want = TANMATSUEXPERT_BOUNCE_BYTES;
    size_t got = fread(bounce, 1, want, f);
    if (got != want) {
      ESP_LOGE(TAG, "model short read at %u/%u", (unsigned)done, (unsigned)len);
      free(bounce);
    untrack(image);
      free(image);
      fclose(f);
      return -1;
    }
    memcpy(image + done, bounce, got);
    for (size_t i = 0; i < got; i++) {
      fp ^= bounce[i];
      fp *= 16777619u;
    }
    done += got;
  }
  free(bounce);
  fclose(f);
  if (llm_load(image, &model)) {
    ESP_LOGE(TAG, "bad model image: %s", model_path);
    untrack(image);
    free(image);
    return -1;
  }
  if (model.image_bytes != len) {
    ESP_LOGW(TAG, "model image_bytes %u != file size %u",
             (unsigned)model.image_bytes, (unsigned)len);
  }
  state->image = image;
  state->image_len = len;
  state->fingerprint = fp;
  return 0;
}

int tanmatsuexpert_init(tanmatsuexpert_state_t *state, const char *model_path) {
  memset(state, 0, sizeof(*state));
  if (bpe_tokenizer_load(TOKENIZER_ENCODER_ASSET, TOKENIZER_ENCODER_ASSET_SIZE,
                         &tokenizer)) {
    ESP_LOGE(TAG, "tokenizer load failed");
    return -1;
  }
  if (load_model_from_sd(state, model_path) != 0) return -1;
  Cfg *c = &model.c;
  ESP_LOGI(TAG, "model: Vin=%d Vout=%d D=%d L=%d H=%d F=%d P=%d",
           c->vocab, model.out_vocab, c->dim, c->n_layers, c->n_heads, c->ffn,
           c->ple_dim);
  if (model.out_vocab != TANMATSUEXPERT_WORD_COUNT) {
    ESP_LOGE(TAG, "word table mismatch: model %d vs table %d",
             model.out_vocab, TANMATSUEXPERT_WORD_COUNT);
    return -1;
  }
  if ((int)tokenizer.active_vocab > c->vocab) {
    ESP_LOGE(TAG,
             "tokenizer/model mismatch: encoder can emit %u ids, model reads %d",
             (unsigned)tokenizer.active_vocab, c->vocab);
    return -1;
  }
  {
    uint16_t max_in = 0;
    for (int k = 0; k < TANMATSUEXPERT_WORD_COUNT; k++)
      if (TANMATSUEXPERT_OUT2IN[k] > max_in) max_in = TANMATSUEXPERT_OUT2IN[k];
    if ((int)max_in + 1 != c->vocab) {
      ESP_LOGE(TAG, "out2in/model mismatch: mapped ids reach %u, model reads %d",
               (unsigned)max_in, c->vocab);
      return -1;
    }
  }
  if (alloc_scratch() != 0) return -1;
  int staged = llm_stage_core_int8_alloc(&model, ps);
  {
    void *b = ps(llm_stage_int8_bytes(&model.out_head));
    if (b) {
      llm_stage_int8(&model.out_head, b);
      ++staged;
    }
  }
  state->staged = staged;
  state->sram_fallbacks = sram_fallbacks;
  ESP_LOGI(TAG, "int8-staged %d tensors | psram free %.2f MB", staged,
           heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1048576.0);
  const uint32_t *w = (const uint32_t *)state->image;
  ESP_LOGI(TAG, "build: magic=%08x bytes=%u fp=%08x scratch_sram=1 fallbacks=%d",
           (unsigned)w[0], (unsigned)model.image_bytes, (unsigned)state->fingerprint,
           sram_fallbacks);
  main_h = xTaskGetCurrentTaskHandle();
  // No main handle means notifications cannot wake us, so the worker's
  // result would race the next job; stay single-core.
  if (TANMATSUEXPERT_DUAL_CORE && main_h && xTaskCreatePinnedToCore(worker_main, "mv", 4096, NULL, 2, &worker_h, 1) ==
      pdPASS) {
    model.layer_matvec = layer_matvec_par;
    if (model.out_head.w8) model.head_matvec = layer_matvec_par;
    state->dual_core_active = 1;
  } else if (TANMATSUEXPERT_DUAL_CORE) {
    ESP_LOGW(TAG, "dual-core worker failed; running single core");
  }
  ESP_LOGI(TAG, "config: profile=1 dual_core_requested=%d dual_core_active=%d",
           TANMATSUEXPERT_DUAL_CORE,
           state->dual_core_active);
  state->ready = 1;
  return 0;
}

void tanmatsuexpert_teardown(tanmatsuexpert_state_t *state) {
  if (worker_h) {
    worker_stop = true;
    xTaskNotifyGive(worker_h);
    vTaskDelay(pdMS_TO_TICKS(20));
    worker_h = NULL;
  }
  for (int i = tracked_count - 1; i >= 0; i--) heap_caps_free(tracked[i]);
  tracked_count = 0;
  memset(&scratch, 0, sizeof(scratch));
  memset(&model, 0, sizeof(model));
  main_h = NULL;
  worker_stop = false;
  if (state) {
    state->image = NULL;
    state->image_len = 0;
    state->ready = 0;
  }
  ESP_LOGI(TAG, "teardown: heap free internal %u B, psram %u B",
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void tanmatsuexpert_answer(tanmatsuexpert_state_t *state, const char *question,
                    tanmatsuexpert_emit_fn emit, void *ctx, tanmatsuexpert_stats_t *stats) {
  memset(stats, 0, sizeof(*stats));
  uint16_t ids[BTK_MAX_INPUT_BYTES];
  int n = bpe_encode_ascii(&tokenizer, question, ids,
                           (int)(sizeof(ids) / sizeof(ids[0])));
  if (n == BTK_ERR_NOT_ASCII) {
    ESP_LOGI(TAG, "(ascii only)");
    return;
  }
  if (n <= 0 || n > model.c.seq_len - TANMATSUEXPERT_ANSWER_ROOM) {
    ESP_LOGI(TAG, "(question too long)");
    return;
  }
  int64_t t0 = esp_timer_get_time();
  llm_profile_reset(&scratch);
  int pos = 0;
  for (int i = 0; i < n; i++) llm_forward(&model, ids[i], pos++, &scratch);
  llm_forward(&model, TANMATSUEXPERT_OUT2IN[TANMATSUEXPERT_BOS], pos++, &scratch);
  int pieces_out = 0;
  for (int step = 0; step < TANMATSUEXPERT_MAX_PIECES && pos < model.c.seq_len; step++) {
    int best = 0;
    for (int k = 1; k < TANMATSUEXPERT_WORD_COUNT; k++)
      if (scratch.logits[k] > scratch.logits[best]) best = k;
    if (best == TANMATSUEXPERT_EOS) break;
    const char *w = TANMATSUEXPERT_WORDS[best];
    bool punct = (w[1] == '\0' && strchr(".,:;?", w[0]) != NULL);
    if (emit) emit(w, pieces_out && !punct, ctx);
    pieces_out++;
    llm_forward(&model, TANMATSUEXPERT_OUT2IN[best], pos++, &scratch);
  }
  stats->ms = (double)(esp_timer_get_time() - t0) / 1000.0;
  stats->pieces = pieces_out;
  stats->pieces_per_sec = stats->ms > 0 ? pieces_out * 1000.0 / stats->ms : 0.0;
  stats->input_us = scratch.profile.input_us;
  stats->attn_us = scratch.profile.attn_us;
  stats->ffn_us = scratch.profile.ffn_us;
  stats->ple_us = scratch.profile.ple_us;
  stats->head_us = scratch.profile.head_us;
  stats->forwards = scratch.profile.calls;
  stats->internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  stats->psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  (void)state;
  ESP_LOGI(TAG, "[%d pieces, %.0f ms, %.1f pieces/s]", stats->pieces, stats->ms,
           stats->pieces_per_sec);
  {
    uint64_t tot = stats->input_us + stats->attn_us + stats->ffn_us + stats->ple_us +
                   stats->head_us;
    if (tot == 0) tot = 1;
    ESP_LOGI(TAG,
             "[profile %u fwd | input %.0fms %.0f%% | attn %.0fms %.0f%% | "
             "ffn %.0fms %.0f%% | ple %.0fms %.0f%% | head %.0fms %.0f%% | "
             "accounted %.0f%%]",
             stats->forwards, stats->input_us / 1000.0, 100.0 * stats->input_us / tot,
             stats->attn_us / 1000.0, 100.0 * stats->attn_us / tot,
             stats->ffn_us / 1000.0, 100.0 * stats->ffn_us / tot,
             stats->ple_us / 1000.0, 100.0 * stats->ple_us / tot,
             stats->head_us / 1000.0, 100.0 * stats->head_us / tot,
             100.0 * (tot / 1000.0) / stats->ms);
  }
  ESP_LOGI(TAG, "heap free: internal %u B, psram %u B",
           (unsigned)stats->internal_free, (unsigned)stats->psram_free);
  ESP_LOGI(TAG, "per-forward: %.3f ms/fwd (%u fwd)", stats->forwards ? stats->ms / stats->forwards : 0.0,
           (unsigned)stats->forwards);
}
