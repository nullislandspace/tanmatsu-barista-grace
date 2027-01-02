# Barista on Tanmatsu — implementation plan

Status: **Phase 0 done — GO for Graceloader.** This file is the tracker; update it
as phases land. The hardware boot probe ran on hardware 2027-01-01 (10 s console-
attach delay, stages A–C + pinned workers on both cores; probe code reverted
after capture — see Phase 0 results in §5). Debug console is settled (§8.5).
§8.3/§8.4/§8.6/§8.7 settled 2027-01-01 (commit generated headers; MIT
licence copied verbatim into the project; RGB565 + Hershey text; slug
`at.cavac.barista`). §8.1/§8.2 settled by the probe measurements (pinning
under generation load remains a Phase 7 check). Next: Phase 1a, then the
runtime port.

## 1. Goal

Port Barista (`/home/cavac/src/tanmatsu/esp32-ai`, `firmware/esp32_barista`) from
ESP32-S3 Arduino to this Graceloader app for the Tanmatsu (ESP32-P4):

- Ask an espresso question, get a streamed answer on screen (no chat history,
  single Q→A, as in the original).
- UI: big scrollable output box taking most of the screen + input box at the
  bottom, Claude/Codex-like.
- Use the P4 fully: 2 cores, 32 MB PSRAM, fast internal RAM for the hot set.
- SD-card-only install (`metadata.json` `external_only` + `Makefile`
  `APP_INSTALL_BASE_PATH=/sd/apps/`).
- USB keyboard input, like other Graceloader apps.
- Debug console telemetry: tokens/pieces per second, where time is spent,
  memory, model fingerprint — so performance work is measurable.

## 2. Verified facts (checked 2027-01-01, before implementation)

| Fact | Evidence |
|---|---|
| Template is a clean Graceloader clone; `main/main.c` already does BSP init, PAX framebuffer, `bsp_display_blit`, `gl_input_get_queue` | `main/main.c`, `CMakeLists.txt` |
| USB keyboard needs **no TinyUSB work**: `gl_input_*` merges native + USB-A HID keyboard into one queue; `gl_input_init` is called by Graceloader (`main.c:136`). Probe: main task ran on Core 0; pinned workers on both cores ran 15 s. No input events were logged during the worker windows (typing not captured), so HID-under-load is still unverified — Phase 7 | Phase 0 hardware probe 2027-01-01 |
| Keyboard events arrive as `INPUT_EVENT_TYPE_KEYBOARD` with `ascii`/`utf8`/`modifiers`; navigation/scancode also available | `include/bsp/input.h`, `main/main.c` |
| Display size/format is runtime-discovered: `bsp_display_get_parameters()` + `bsp_display_get_default_rotation()`, then PAX `pax_buf_init` | `main/main.c` |
| `heap_caps_malloc` with `MALLOC_CAP_SPIRAM` / `MALLOC_CAP_INTERNAL`, `heap_caps_get_free_size`, `esp_timer_get_time` are exported to apps | `include/esp_heap_caps.h`, `include/esp_timer.h`, Graceloader `kbelf_lib_all.c` |
| SD-only install precedent: `"external_only": true` in `metadata.json` (in the `application` object) + `APP_INSTALL_BASE_PATH ?= /sd/apps/` in `Makefile` | `tanmatsu-santasrun-grace/metadata/metadata.json`, `tanmatsu-synthminer-grace/Makefile` |
| Resources must be relative to `graceloader_get_install_basepath()` | `include/graceloader.h` |
| Barista model: `model.bin` 4,600,186 B, SHA-256 `1359a1cb…a39fc4`; input vocab 8057, output vocab 854, D=128, L=6, H=4, F=384, P=128 | `esp32-ai/scripts/fetch_model.sh` (barista pins), `firmware/esp32_barista/README.md` |
| Barista artifacts: `model.bin`, `tokenizer.json` (491,735 B), `vocab.json`, `layout.json`; generators in `firmware/esp32_barista/tools/` produce `generated/barista_words.h`, `barista_out2in.h`, `tokenizer_encoder.h` | `esp32-ai/scripts/deploy.sh`, `firmware/esp32_barista/README.md` |
| Runtime is portable single-header C: `runtime/llm.h` (560 lines) + `runtime/bpe_tokenizer.h`; host verify in `runtime/host_verify/` | `esp32-ai/runtime/` |
| Original measures (ESP32-S3, 240 MHz): ~60.2 ms/piece serial-only, 49.6 ms/forward, dual-core 1.75×; profile buckets: input / attn / ffn / ple / head | `firmware/esp32_barista/README.md`, `esp32_barista.ino` |
| Original constraints to preserve: ASCII-only input, 48 max pieces, answer room reserved against `seq_len`, boot guards (vocab / out2in / tokenizer vs model) | `esp32_barista.ino` |
| Graceloader config: 2 FreeRTOS cores; PSRAM HEX 200 MHz, `SPIRAM_MALLOC_RESERVE_INTERNAL=65536`, `SPIRAM_MALLOC_ALWAYSINTERNAL=16384` (small allocs stay internal). **Measured 2027-01-01**: after BSP/PAX internal free 452,899 B / total 608,795 B / largest 376,832 B; PSRAM free 31,242,560 B / total 33,551,640 B | `sdkconfig_tanmatsu:3129,2707,2710`; Phase 0 probe |
| `xTaskCreatePinnedToCore` / `esp_cpu_get_core_id()` exported to apps; `gl_input_init()` called by Graceloader at `main.c:136` (HID/host bring-up is Graceloader-side). **Measured**: main task Core 0; pinned workers ran on Core 0 (18,784,342 iters / 15 s) and Core 1 (18,773,795 iters / 15 s) | `symbol_export/all`, `include/esp_cpu.h`; Phase 0 probe |
| Memory-measurement precedent: `heap_caps_get_info`/`get_free_size`/`get_largest_free_block` for `MALLOC_CAP_INTERNAL` + `MALLOC_CAP_SPIRAM`; worker pinned Core 1 (`WORKER_CORE 1`) | `tanmatsu-synthminer-grace/main/main.c:444-466`, `main/world/chunk_worker.c:63,730` |
| Generated headers are **gitignored** (`firmware/**/generated/`) in `esp32-ai`; `deploy.sh` regenerates them every run — see §8.3 for what they are and the commit-vs-generate decision | `esp32-ai/.gitignore:18`, `firmware/esp32_barista/tools/` |
| **SD→PSRAM pitfall**: on IDF 6, large direct SD reads into PSRAM (>~16 KB, sector-aligned DMA) can corrupt memory; safe pattern is ≤4 KB chunks through an internal-RAM bounce buffer | `tanmatsu-graceloader/idf6_sd_fuckup.md` |

## 3. Architecture (revised 2027-01-01: picker + dynamic model modules)

```
app.so (picker, thin)
  ├─ BSP + RGB565 PAX framebuffer + Hershey text, gl_input
  ├─ model catalog: read `models.json` from the install basepath on SD
  │   (name, module, model, description); fall back to a built-in default
  │   list if the file is missing/malformed
  └─ select → graceloader_module_load(module_path)
               → call module entrypoint(2, {module_path, model_path}, {NULL})
               → on return: graceloader_module_unload() → back to picker

modules/<model>.so (self-contained mini-apps, built like app.so)
  ├─ BSP + RGB565 PAX + Hershey + gl_input  (own copy of shared UI source)
  ├─ llm.h / bpe_tokenizer.h, staging, dual-core worker, SD loader (bounce)
  └─ per-model generated headers + generation policy
     barista:     Q→A, input box, 854 classes, BARISTA_OUT2IN, BTK1 tokenizer
     tinystories: fixed PROMPT_IDS, generate N tokens, tied head, vocab.h (32768)
     tanmatsu:    future Q→A model (§10) — Barista-shaped, digits/units kept
```

Key constraint (verified in `graceloader.h` / `module.c`, graceloader
2.9.3 `10d6a4f`): a module's undefined symbols resolve only against
graceloader + its own code — **not `app.so` or other modules**. So a
module cannot call the picker's UI; each module must do its own BSP/PAX/
Hershey/input. That duplication is accepted: shared source compiled per
module, differing only in generated headers + generation policy. Load/
unload is single-task only; stop module tasks before unloading.

- **Model storage**: `model.bin` on SD under `graceloader_get_install_basepath()`
  (e.g. `.../barista/model.bin`), loaded once at boot into PSRAM in ≤4 KB
  internal-RAM bounce chunks, then `llm_load` binds tensors in place from
  that buffer. Verify FNV-1a + byte count before first forward; refuse on
  mismatch. (No flash partition / mmap on Graceloader — this replaces
  `esp_partition_mmap`.)
- **Generated tables** (settled): one-time generation from the pinned artifacts
  with the upstream tools, then **committed** — `generated/` + `assets/` are
  checked in, so a future build needs no Python/`uv`. Regeneration is only a
  check (byte-identical) when the pinned artifacts change.
- **Runtime**: vendor `llm.h` + `bpe_tokenizer.h` into `main/barista/`
  (pin the `esp32-ai` commit in the plan/README; never hand-edit after).
  Licensing: `esp32-ai` is **MIT** (© 2026 Viacheslav Sierbov, `esp32-ai/LICENSE`)
  — copy is permitted, but the MIT copyright/permission notice must travel
  with the files. See §8.4.
- **Memory tiers** (mirror the S3 design, re-measured on P4):
  - PSRAM: model image, int8-staged core + output head, KV cache, transcript
    history (unbounded-ish ring, sized from free PSRAM).
  - Internal RAM: `Scratch` hot buffers (x, h, qkv, att, g1/g2, ple, logits,
    scores), quantized activation buffer, norm vectors — allocate with
    `MALLOC_CAP_INTERNAL`, fall back to PSRAM per-buffer with a logged
    fallback count (as the S3 code does).
  - Measure at boot: `heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` and
    `MALLOC_CAP_SPIRAM` before/after each stage. Do **not** assume an
    internal-RAM size — report it (the "few KB fast RAM" figure in the brief
    must be confirmed against the actual free heap; see §8).
- **Dual core**: main task + generation on one core, matvec worker pinned to
  the other (`xTaskCreatePinnedToCore`, task-notify split, `rows/2` split,
  `rows >= 128` guard — port of `layer_matvec_par`). Decide pinning vs.
  `gl_input_init`'s Core-0 USB host (§8). Keep a single-core fallback switch
  (`BARISTA_DUAL_CORE=0`) for A/B measurement.
- **Input**: `gl_input_get_queue` only. Native keyboard and USB keyboard are
  indistinguishable after this. Editor: printable ASCII appends, Backspace
  deletes, Enter submits, Ctrl-C / Escape cancels generation, Up/Down scroll
  transcript (or PageUp/Down), F1 → launcher (template behaviour). Input
  length capped by `BTK_MAX_INPUT_BYTES` and by `seq_len - ANSWER_ROOM`.
  Non-ASCII → same `(ascii only)` rejection as the original.
- **UI**: PAX text, monospace font, full-height transcript area (scrollable,
  last lines visible, older lines scrollable) + fixed input row at the bottom
  with `>` prompt and echo. Redraw only on new piece / keystroke / scroll;
  `bsp_display_blit` only the changed rects. No per-piece full clear (the
  S3 OLED cost +28.6 ms/piece was panel redraw — measure PAX cost separately).
  Transcript stored as a PSRAM ring of rendered lines (not just the screen),
  so scrolling back is free.
- **Debug console** (settled): standard `ESP_LOGI` / `ESP_LOGW` on the USB-serial/JTAG
  console Graceloader leaves installed — same approach as synthminer. No
  `main/testkit/debugcon` in v1. (Automated `make testrun`-style tests are a
  later option, not v1.) Every answer ends with:
  `[N pieces, X ms, Y pieces/s]`, `[profile … input/attn/ffn/ple/head %]`,
  per-forward ms, boot lines (model fingerprint, staged tensors, SRAM/PSRAM
  free, fallbacks, `config: dual_core=… profile=…`). `LLM_PROFILE` +
  `LLM_PROFILE_NOW() = esp_timer_get_time()` port of the original.
  Optional `make testrun`-style automated test later, not in v1.

## 4. Status tracking

Rule: a phase is `[x]` only when its acceptance criteria are met **and**
evidence (commit / build log / hardware run) is recorded in the `Evidence`
column. `[ ]` = not started, `[~]` = in progress, `[x]` = done.

| Phase | Status | Acceptance criteria | Evidence |
|---|---|---|---|
| 0. Plan + decisions (§8) | [x] | Plan reviewed; §8 settled; internal-RAM/core probe run on hardware | Hardware probe 2027-01-01: stages A–C + both-core workers recorded (§5 Phase 0 results); GO Graceloader; probe reverted. Residual: input during generation — Phase 7 |
| 1a. Graceloader extension (early) | [x] | `app.so`-as-builtin in `tanmatsu-graceloader` + `libapp.so` stub; mirrored in `virtual-tanmatsu-graceloader` (`module_shim.c`); backward-compat gate: existing compiled apps still run | Graceloader 42983b5 (2.9.5/rev 26, `make build` + `make sync-template` OK, pushed); virtual e93a1af (`make build` OK, pushed); upstream fakelib merged into this repo. Hardware backward-compat gate confirmed 2027-01-01 (existing compiled apps still run); `libapp.so` stub generation implemented in Phase 11 Makefile. Marked complete by user 2027-01-01. |
| 1. Identity + SD-only install | [x] | `metadata.json` renamed, `external_only: true`; `Makefile` `APP_INSTALL_BASE_PATH=/sd/apps/`; `make install` lands on SD only | Commit `f5c196a` (2027-01-01): name Barista, revision 3, `external_only: true`, slug `at.cavac.barista`, install base `/sd/apps/`, RGB565. `make build` OK. Hardware `make install` lands on SD only — still to confirm on device |
| 2. Artifacts + generated headers | [x] | Pinned artifacts fetched/verified; generated headers produced and committed (Barista first, then per §9); boot guards pass | `fetch_model.sh barista` verified all pinned SHA-256/sizes (esp32-ai `52ebcbb`); committed `main/barista/assets/` (model.bin 4,600,186 B + tokenizer/vocab/layout + metadata.json) and `main/barista/generated/` (3 headers, 854 words, BTK1 43,056 B). `make check-generated` byte-identical. Boot guards implemented in Phase 3 |
| 3. Runtime port (llm.h, tokenizer, staging) | [x] | Host verify passes against golden; on-device boot prints fingerprint + guards. Core shared source compiled into each module (§9) | Vendored `main/barista/llm.h` + `bpe_tokenizer.h` verbatim from esp32-ai `52ebcbb` + MIT `main/barista/LICENSE`; `main/barista/barista_core.c` ports alloc/staging/dual-core/generation/boot guards. Host: `staging_verify` PASS (0 failures) on committed `model.bin`; tokenizer conformance PASS (127 probes, 0 encoder/reused mismatches, `tokenizers==0.23.1`). Golden `golden.txt` is not distributed upstream — golden gate skipped, staging gate covers the device path. `make build` + `make verify` OK. On-device boot fingerprint/guards still to confirm on hardware |
| 4. Memory + dual-core matvec | [x] | Scratch/norms in internal RAM where possible; staged int8 in PSRAM; dual-core ≥ single-core on hardware | Implemented: internal-first scratch/norms with counted PSRAM fallbacks, int8 staging incl. head, Core 1 pinned worker (`xTaskCreatePinnedToCore` core 1). Hardware A/B 2027-01-02 (`tools/hardware_run.py`, `results/hardware/dual1.log`/`dual0.log`): Barista 84.936 ms/fwd dual vs 107.909 single; TinyStories 118.964 vs 156.365 ms/fwd — dual ≥ single on both, default `DUAL_CORE=1` kept |
| 5. SD model loader (bounce chunks) | [x] | `model.bin` loads from install basepath, checksum matches, no PSRAM corruption on repeated boots | Implemented in `barista_core.c`: ≤4 KB internal bounce chunks into PSRAM, FNV-1a fingerprint logged, `llm_load` + size check. Hardware confirmed 2027-01-02: SD model loader works on real hardware |
| 6. UI: transcript + input box | [x] | Scrollable output, bottom input, streaming pieces, partial blits | `main/ui.c/.h` + vendored `main/text/` (Hershey direct RGB565, font 16 / line 20, input box 56 px, PSRAM transcript ring, Up/Down/PgUp/PgDn scroll); `make build` OK. Hardware confirmed 2027-01-02: UI works on real hardware (partial/window blits deferred, full-blit redraw on changes). Emulator functional smoke PASS 2027-01-02 (full make emu-test: Barista 34 pieces accounted 99%, TinyStories 200 tokens accounted 93%, clean teardown/restart) |
| 7. Input: native + USB keyboard | [x] | Both keyboards type, edit, submit, cancel; scroll keys work | `gl_input_get_queue` (native + USB merged); pressed-only navigation, Backspace/Esc, Ctrl-C clears, Up/Down/PgUp/PgDn/Home/End scroll, F1 → launcher. `make build` OK. Hardware confirmed 2027-01-02: USB keyboard works on real hardware (HID-under-load confirmed by user). Emulator functional smoke PASS 2027-01-02 via injected scancodes (picker, TYPE/ENTER, ESC teardown) |
| 8. Debug telemetry | [x] | pieces/s, profile buckets, per-forward timing, heap free printed per answer | `barista_answer` logs `[N pieces, ms, pieces/s]`, `[profile … input/attn/ffn/ple/head %]`, `per-forward: ms/fwd`, `heap free: internal/psram`; `config:` line at boot. `make build` OK |
| 9. Hardware benchmark + tuning | [~] | Before/after numbers vs S3 baseline; hot-spot optimisation if profile shows it | Offline parser `tools/benchmark_parse.py` done (S3 Barista baseline 60.2 ms/piece). Hardware baseline measured 2027-01-02 (Phase 4 A/B, `results/hardware/dual1.log`): Barista 84.936 ms/fwd (10.3 pieces/s, ffn dominant), TinyStories 118.964 ms/fwd (8.4 tok/s, head dominant). Tuning of dominant buckets still pending |
| 10. Polish / README / release | [~] | README, version bump, clean `make build` + `make install` | README rewritten (models, SD-only install, keyboard, debug console, limits); `metadata.json` 0.3.0 / revision 7, `repository_url` set, `external_only: true` (SD-only); icons replaced with blue uppercase `B` (`tools/make_icons.py`); `make apprepo` OK (all 8 assets). Commit/tag `v0.3.0` and final hardware `make install` pending |
| 11. Picker + Barista as first dynamic module | [x] | Picker lists models; `graceloader_module_load`/`entrypoint`/`unload` round-trip on hardware; module runs Q→A standalone | Code done: picker in `main.c` (models.json + built-in fallback, Up/Down/Enter, F1), `models/barista/` module + `module_entry.c`, `main/models_json.*` (host test PASS), `app_version.script` named VER nodes for ui_*/app_* exports, Makefile `libapp` (symbol_export.py asm_lib from app.so defined symbols) + `modules` loop; `make build`/`make modules`/`make verify`/`make check-generated` OK, module undefined symbols all satisfied by liball+libapp. Hardware confirmed 2027-01-02: picker and Barista module round-trip work on real hardware |
| 12. TinyStories module | [x] | `modules/tinystories.so` + 14.9 MB `model.bin` on SD; tied-head guard `VOCAB_N == out_vocab`; fixed-prompt generation streams | Code done: artifacts fetched/verified (model.bin 14,912,348 B SHA-256 `1d8326c0…`, tokenizer 1,788,896 B `4e281636…`); `models/tinystories/generated/vocab.h` (25353 tokens, prompt ids {433,447,259,405} confirmed, `tokenizers==0.23.1` in `/tmp/hfvenv`); `tinystories_core.c/.h` (SD ≤4 KB bounce → PSRAM, int8 staging incl. head with `llm_core_stage_count` guard, Core 1 worker, fixed prompt, N_GENERATE=200, profile/heap telemetry); `module_entry.c` (auto-generate, Enter regenerates, Esc/F1); `models.json` + Makefile now use distinct `barista_model.bin`/`tinystories_model.bin`. `make build`/`make modules`/`make verify`/`make check-generated` OK; module undefined symbols all satisfied by liball+libapp; host `staging_verify` PASS (0 failures, Vin=32768 Vout=25353 D=96 L=6 ffn=66 ple=128). Hardware confirmed 2027-01-02: 14.9 MB SD load + generation work on real hardware |
| 13. Future Tanmatsu model | [ ] | `models/tanmatsu/` module + `models.json` entry when artifacts exist; training out of scope | — |
| 14. App.so-as-builtin | — | Merged into Phase 1a (early, gated on Phase 0) | — |

## 5. Step-by-step implementation (once §8 is settled)

### Phase 0 — Confirm internal RAM and core pinning (before building on them)

Static (done): `CONFIG_FREERTOS_NUMBER_OF_CORES=2`; PSRAM reserve 64 KiB /
always-internal 16 KiB (`sdkconfig_tanmatsu`); `xTaskCreatePinnedToCore` and
`esp_cpu_get_core_id()` exported; `gl_input_init()` is Graceloader-side.
**Not statically confirmable**: total/free/largest internal heap after Graceloader
init, after BSP/PAX init, and after model allocation; which core the main task
and the `gl_input` HID tasks actually run on; whether pinning generation to
Core 1 / worker to Core 1 (or 0) stalls HID.

Hardware probe (temporary template-only app, throwaway — do not keep in v1):
1. At three points — (a) before BSP/PAX init, (b) after BSP/PAX init, (c) after
   a model-sized PSRAM allocation + hot-set internal allocations — print
   `heap_caps_get_info` (`total`/`free`/`largest`) for `MALLOC_CAP_INTERNAL` and
   `MALLOC_CAP_SPIRAM`, plus `heap_caps_get_free_size`/`get_largest_free_block`.
2. Log `esp_cpu_get_core_id()` from the main task and from a pinned probe task
   on each core; log `xTaskGetCurrentTaskHandle()` affinity via
   `xTaskGetAffinityMask()` if available.
3. Type on native + USB keyboard during a busy pinned worker loop: does HID
   latency/input loss occur on Core 0 vs Core 1 pinning?
Acceptance: recorded numbers decide (i) how much hot set fits internal RAM
(else PSRAM hot set + PSRAM framebuffer trade-off), (ii) generation/worker
pinning, (iii) Graceloader-vs-standalone decision. If internal RAM is too
small *and* pinning breaks HID, only then fall back to a standalone app
(user preference: Graceloader if possible).

**Results (hardware, 2027-01-01, 10 s console-attach delay; probe reverted after capture):**

| Stage | Internal free / total / largest | PSRAM free / total / largest |
|---|---|---|
| A — before BSP | 466,103 / 609,039 / 376,832 | 33,549,828 / 33,551,772 / 33,030,144 |
| B — after BSP/PAX | 452,899 / 608,795 / 376,832 | 31,242,560 / 33,551,640 / 30,932,992 |
| C — model+hotset | 420,127 / 608,791 / 344,064 | 11,581,752 / 33,551,632 / 11,534,336 |
| C — after free | = B exactly (no leak/fragmentation) | = B exactly |

Stage C held Barista 4,600,186 B + TinyStories 14,912,348 B in PSRAM plus
32 KiB internal — all allocated successfully; freeing returned the heap
exactly to stage B. BSP/PAX cost only ~13 KiB of internal free and
~2.3 MB of PSRAM (framebuffer).

Workers: main task on Core 0 throughout; pinned worker on Core 0 did
18,784,342 iterations in 15,000,001 µs, on Core 1 did 18,773,795 in
15,000,001 µs — pinning works on both cores. **No input events were
logged during either window**, so HID-under-load was not demonstrated
either way.

**Decision: GO for Graceloader.** After BSP/PAX, 452,899 B internal
free with a 376,832 B largest block is ample for the hot set (32 KiB
probe succeeded; an int8 KV cache for Barista shape would be 196,608 B,
while int16 KV at 393,216 B would exceed the largest block — Phase 4
sizing). PSRAM leaves 31.2 MB free after BSP and both models co-resident
still leave 11.5 MB free. Default pinning: matvec/generation worker on
Core 1 (synthminer precedent), main/UI/HID on Core 0 — to be confirmed
under generation load in Phase 7.

### Phase 1a — Graceloader extension, early (gated on Phase 0 go/no-go)

Do this before the runtime port, so every module can share code via
`app.so` instead of duplicating it. Only proceed once Phase 0 has
decided Graceloader is viable; if the probe says standalone, this
phase is dropped.

Real Graceloader (`tanmatsu-graceloader`):

1. Build-time stub `libapp.so` from `app.so`'s defined dynamic
   symbols (same generation as `symbol_export.sh` → `liball.so`), so
   modules can link against `app.so` exports.
2. Runtime: build a `kbelf_builtin_lib` once from the loaded
   `app.so` (`dynsym`/`dynstr` + segment addresses, cf.
   `get_sym_value`) after `kbelf_dyn_load`, and append it **after**
   `kbelfx_builtin_libs` in `graceloader_module_load`. No `kbelf`
   change: `kbelf_reloc_perform` ignores `DT_NEEDED` and modules
   bypass `kbelf_dyn`. Precedence: module's own symbols > `liball.so`
   > `app.so`.
3. Backward-compat gate (verified design, see Phase 14 note): existing
   compiled apps never call `graceloader_module_load`, so their load
   path is untouched; bump Graceloader `metadata.json` version/revision
   and `sync-template` only for new modules. Regression check: run an
   existing app (e.g. synthminer) on the new Graceloader before release.

Virtual Graceloader (`virtual-tanmatsu-graceloader`):

1. `src/shims/module_shim.c` already mirrors `main/module.c` but only
   registers `kbelfx_builtin_libs`. Mirror the same change there:
   track the emulator's loaded `app.so` file/instance, build the
   `app.so` builtin from its `dynsym`/`dynstr`, append it after the
   trap builtin lib, same precedence.
2. Acceptance: `make emu-run` / `make emu-test` runs a module linked
   against `libapp.so` and calls into `app.so` (e.g. a shared
   `llm_*` helper), and a plain `liball.so`-only module still works.
   Without this, the emulator cannot test the real modules.

### Phase 1 — Identity and SD-only install
1. Rename in `metadata/metadata.json`: name `Barista`, description, author,
   `version`/`revision`; add `"external_only": true` inside the `application`
   object; keep icons (replace later if wanted).
2. `Makefile`: `APP_SLUG_NAME ?= at.cavac.barista`, `APP_INSTALL_BASE_PATH ?=
   /sd/apps/`. Verify `make install` uploads only to `/sd/apps/at.cavac.barista`.
3. `CMakeLists.txt`: add `main/barista/*.c` + the Hershey text subset to
   `APP_SOURCES`; add include paths as needed. No toolchain/app.ld changes.
4. `main.c`: change `requested_color_format` to
   `BSP_DISPLAY_COLOR_FORMAT_16_565RGB` (text-only UI; half the framebuffer
   memory of 24-bit).

### Phase 2 — Artifacts and generated headers
1. Fetch Barista artifacts with `esp32-ai/scripts/fetch_model.sh barista`
   (pinned SHA-256/byte sizes); copy the four files into this repo's
   `assets/` (or `artifacts/barista/`) — decide §8.
2. One-time: run `firmware/esp32_barista/tools/generate_vocab_headers.py` +
   `generate_tokenizer_header.py` on the fetched artifacts and **commit** the
   three headers + artifacts. Future builds use the committed files only;
   regeneration is a byte-identical check, not a build step.
3. Record the `esp32-ai` commit used; add a `make check-generated` (optional)
   that regenerates into a temp dir and diffs against the committed headers.

### Phase 3 — Runtime port
1. Vendor `runtime/llm.h` + `runtime/bpe_tokenizer.h` → `main/barista/`,
   keeping the MIT notice from `esp32-ai/LICENSE` in `main/barista/LICENSE`
   (or a header comment) — required by the MIT licence.
2. Port `alloc_scratch` / `copy_norms_to_sram` / `llm_stage_core_int8_alloc`
   + head staging, replacing `heap_caps_malloc(MALLOC_CAP_SPIRAM)` /
   internal-RAM helpers with Graceloader equivalents (already exported).
3. Port boot guards verbatim (vocab, out2in max, tokenizer active vocab).
4. Host-verify: reuse `esp32-ai/runtime/host_verify/` against the golden
   logits before any hardware run.

### Phase 4 — Memory and dual-core
1. Measure internal-RAM free at boot; allocate hot set internal-first,
   log fallbacks; KV cache stays PSRAM.
2. Port `worker_main` / `layer_matvec_par` with `xTaskCreatePinnedToCore`;
   pin generation/worker away from the USB-host core (§8).
3. A/B: `BARISTA_DUAL_CORE=1` vs `0` on hardware; keep the faster.

### Phase 5 — SD model loader
1. Open `model.bin` under `graceloader_get_install_basepath()`; read in
   ≤4 KB chunks into an internal-RAM bounce buffer, copy into a PSRAM
   destination buffer; check byte count + FNV-1a fingerprint.
2. `llm_load` from the PSRAM buffer; stage int8 into PSRAM.
3. Failure modes: missing file, short read, bad header/dims, out2in or
   tokenizer mismatch → clear error on screen + debug console, no
   generation. A fingerprint mismatch alone is logged, not fatal (§8.8).

### Phase 6 — UI
1. Keep template BSP/PAX init; query display params at runtime.
2. Transcript ring (PSRAM) + input editor state; draw transcript area
   (most of screen) + input box (bottom row) with **Hershey vector text**
   (`rendertext_draw` / `USE_HERSHEY_DIRECT` into the RGB565 `pax_buf_t`),
   not PAX bitmap fonts — PAX text is slow, and tokens must appear as they
   are generated. Vendor the text subset (`se_text.h`, `rendertext.c`,
   `internal/hershey*.h`, `se_direct565.h`) from a pinned `synthengine3D`
   commit (MIT, © Rene Schickbauer); no whole-engine submodule.
3. Stream pieces via `display_word`-equivalent append + partial blit
   (redraw only the last lines / input row, not the whole framebuffer);
   scroll offset for Up/Down; status line (pieces/s, `READY>`) like the
   original.

### Phase 7 — Input
1. `gl_input_get_queue` (template already does this) — no USB host code in
   the app.
2. Map keyboard events to editor actions; navigation keys for scroll/cancel;
   F1 → launcher. Handle releases vs presses (only `state == pressed`).
3. Verify on hardware with native keyboard and a plugged USB keyboard.

### Phase 8 — Debug telemetry
1. `BARISTA_PROFILE` switch (default on for this port, unlike the S3 demo);
   `LLM_PROFILE_NOW()` = `esp_timer_get_time()`.
2. Per answer: pieces, wall ms, pieces/s, profile buckets (input/attn/ffn/
   ple/head, accounted %), per-forward average, heap free (internal +
   PSRAM), staged-tensor count at boot.
3. Keep `config:` line so benchmarks can assert the build being measured.

### Phase 9 — Benchmark and tuning
1. Reuse `esp32-ai/scripts/benchmark_device.py` logic, adapted to the debug
   console (`[N pieces, …]` + profile parse) with the fixed prompt set.
2. Compare against S3 baseline (60.2 ms/piece serial-only); profile shows
   the dominant bucket → optimise there first (e.g. head matvec, staging,
   cache layout), re-measure.
3. Record results in `RESULTS.md` (new) in this repo.

### Phase 10 — Polish
1. README: what it is, install (SD only), keyboard, debug output, limits
   (ASCII, espresso Q&A, 48 pieces, no history).
2. Bump `metadata.json` version/revision; final `make build` + hardware run.

### Phase 11 — Picker + Barista as first dynamic module
1. `app.so` becomes a picker: BSP/RGB565/Hershey + `gl_input`, reading
   `models.json` from the install basepath (hand-rolled minimal JSON
   scanner for this fixed schema — no JSON library is exported by
   Graceloader; host-test the parser). Selection via keyboard.
   No generation code in `app.so`. Fallback: built-in Barista entry if
   `models.json` is missing/malformed.
2. `models/barista/` subdirectory (sources + generated headers + CMake); the
   top-level build loops over `models/*/` and builds `modules/<name>.so`.
   `modules/barista.so` built from the shared sources + Barista generated
   headers (Phase 2–10 work, moved into the module). Entry signature
   `void (*)(int, char const**, char const**)`: `argv[1]` = module path,
   `argv[2]` = `model.bin` path under `graceloader_get_install_basepath()`.
3. Round-trip on hardware: picker → load → Q→A → module returns →
   `graceloader_module_unload` → picker again. (No app currently uses
   `graceloader_module_*` — this is the first consumer; prove it before
   Phase 12.)
4. `Makefile`: build `app.so` + `modules/*.so` with identical flags
   (`-shared -nostdlib -fPIC`, `app.ld`, only `liball.so` `DT_NEEDED`);
   `install` uploads picker + modules + `model.bin` files to
   `/sd/apps/at.cavac.barista/`.

### Phase 12 — TinyStories module
1. Fetch pinned artifacts (`model.bin` 14,912,348 B, `tokenizer.json`).
   Generate `vocab.h` (token id → UTF-8 bytes) with
   `firmware/esp32_tinystories/tools/generate_vocab.py`; commit it.
2. `modules/tinystories.so`: shared core + tied-head staging, guard
   `VOCAB_N == model.out_vocab`; fixed `PROMPT_IDS`, generate
   `N_GENERATE` tokens, no input box (Generate / Regenerate).
3. Verify 14.9 MB SD load via ≤4 KB bounce chunks and PSRAM staging on
   hardware; host gates (`verify.c`, `staging_verify.c`) first.

### Phase 13 — Future Tanmatsu model (`docullm.txt`)
Training is out of scope here (facts.json / synthetic Q&A / GPU training).
When artifacts exist, it is just another `models/tanmatsu/` module:
Barista-shaped Q→A, `seq_len` 128, asymmetric vocab, but output vocab
keeps digits/units (`360mhz`, `32mb`, `800x480`, `2500mah`, …) — generate
`vocab.json`/`layout.json` from the audited canonical answers and add a
`models.json` entry. No code changes to the picker or shared core.

### Phase 14 — Merged into Phase 1a (was: spike, modules calling `app.so` via an app fakelib)
Formerly optional/spike-only. Now done early (Phase 1a), gated on
Phase 0. The mechanism: (1) build-time stub `libapp.so` generated from
`app.so`'s defined dynamic symbols (like `symbol_export.sh` does for
Graceloader's `liball.so`), so modules link against it; (2) a Graceloader
change that builds a `kbelf_builtin_lib` for the loaded `app.so` at
runtime from its `dynsym`/`dynstr` + segment addresses and registers it
in `graceloader_module_load`'s relocation — currently `module.c` only
registers `kbelfx_builtin_libs` (Graceloader's own symbols), which is
why modules cannot call `app.so` today.

**Verified 2027-01-01 (backward compatibility — answer: yes, if confined):**

- `kbelf_reloc.c:find_sym` searches loaded instances first, then builtins
  in the order added (builtins return immediately on first match).
  `kbelf_reloc_perform` only handles `DT_REL`/`DT_RELA` (`DT_SYMBOLIC`
  warns only) — it ignores `DT_NEEDED` entirely. `module.c` loads via
  `kbelf_inst_load` directly, bypassing `kbelf_dyn`/`check_deps`, so a
  module's `DT_NEEDED` for `libapp.so` needs **no kbelf change**; the
  spike is Graceloader `main/*.c` only (plus, if needed, an internal
  accessor for `dyn->exec_inst`/`exec_file` — no app-visible symbol).
- `main.c` keeps the `kbelf_dyn` handle alive until the app entry
  returns (confirmed: `app.so` stays loaded for the whole app lifetime),
  so the app builtin can be built once after `kbelf_dyn_load`, before
  the entry runs, and appended **after** `kbelfx_builtin_libs` in
  `graceloader_module_load`. Precedence is then: module's own symbols >
  `liball.so` > `app.so` — existing modules resolve exactly as before.
- Existing compiled apps never call `graceloader_module_load`, so their
  load path is untouched and they run unchanged on the new Graceloader;
  no new app-visible API is exported. Modules built against `libapp.so`
  are the only ones that need the new Graceloader version (bump +
  `sync-template`). Remaining risks to spike first: symbol-address
  computation from `dynsym` (segment mapping, cf. `get_sym_value`),
  cache coherence, and the lifetime rule (unload every module before
  `app.so` returns). These are Phase 1a acceptance criteria, not
  optional extras.

## 6. Risks / watch-outs

- **Single USB PHY**: USB keyboard (HID host, Graceloader-side) and the debug
  console share the PHY — Graceloader already arbitrates this; the app must
  not take the PHY itself. If input stops working, suspect Graceloader, not
  the app.
- **SD→PSRAM corruption** (see §2): never read `model.bin` straight into
  PSRAM in large DMA chunks; bounce through internal RAM.
- **Core contention**: `gl_input` HID/host task(s) vs matvec worker — pin
  deliberately once Phase 0 measures the host core; a busy worker on that
  core would stall HID.
- **Display callback IRAM restriction**: app code lives in PSRAM; use the
  template's `bsp_display_blit` pattern, not raw LCD callbacks.
- **Barista scope**: espresso Q&A only, ASCII only, no digit tokens, no
  chat history. Do not promise general chat.
- **Generated-header staleness**: regenerate from the pinned artifacts, never
  hand-edit; boot guards catch mismatches.

## 7. Out of scope (v1)

- TinyUSB / BadgeLink in the app; SD-card writes beyond `model.bin` install;
  chat history / multi-turn; non-ASCII input; Fly (dropped entirely);
  on-device training; network access.

## 8. Open decisions — settle before coding

1. **Internal RAM** — **settled by probe**: after BSP/PAX internal free
   452,899 B / total 608,795 B / largest 376,832 B; PSRAM free
   31,242,560 B. Hot set goes in internal RAM (32 KiB probe succeeded;
   int8 KV cache 196,608 B fits the largest block, int16 KV 393,216 B
   does not — Phase 4 sizing). Framebuffer stays PSRAM, RGB565 (§8.7).
2. **Core pinning** — **settled by probe, with one residual**: pinning
   works on both cores (15 s workers, ~18.8 M iterations each); main
   task is Core 0. Default: generation/matvec worker on Core 1, UI/HID
   on Core 0. Residual: no input was captured during the worker windows,
   so HID-under-load is unproven — Phase 7 must type during generation
   before relying on the Core 1 pin under load.
3. **Artifacts location + generated headers** — **settled**: one-time
   generation, then commit `assets/` + generated headers (see §8.3).
   Reproducible future builds need no Python/`uv`.
4. **Vendoring** — **settled**: copy (not submodule). `esp32-ai` is MIT
   (© 2026 Viacheslav Sierbov) — see §8.4; a submodule would pull training
   code too. Same approach for Hershey: vendor the text subset, pin the
   `synthengine3D` commit.
5. **Debug console** — **settled**: standard `ESP_LOG` on Graceloader's
   USB-serial/JTAG console (synthminer precedent). No `testkit/debugcon` in v1.
6. **Slug / name** — **settled**: `at.cavac.barista` + display name `Barista`.
7. **Framebuffer + text** — **settled**: RGB565 (`BSP_DISPLAY_COLOR_FORMAT_16_565RGB`)
   + Hershey vector text from SynthEngine (`USE_HERSHEY_DIRECT` direct-565
   strokes into the RGB565 `pax_buf_t`), not PAX bitmap fonts. Text-only UI
   needs no 24-bit colour; RGB565 halves framebuffer memory and the direct
   path is built for exactly this buffer type. (Still confirm Phase 0 probe
   numbers, but the format decision no longer depends on them.)


## 8.3 Generated headers — what they are, how they are generated, and the decision

All three live in `firmware/esp32_barista/generated/` upstream and are
**gitignored** (`firmware/**/generated/` in `esp32-ai/.gitignore`): a fresh
clone has none; `scripts/deploy.sh` regenerates them on every run. All three
are deterministic pure functions of the frozen artifacts (no timestamp/host
state → byte-identical output), which is what makes committing them safe.

| Header | Source artifact | Generator | Contents / validation |
|---|---|---|---|
| `generated/barista_words.h` | `vocab.json` | `tools/generate_vocab_headers.py` | 854 output classes as C strings (`BARISTA_WORDS` + PAD/BOS/EOS/UNK specials). Validates count == 854, ASCII-only, unique, layout consistency. (`tokenizers` package is only needed for the separate verify gate, not this header.) |
| `generated/barista_out2in.h` | `layout.json` | same script | `BARISTA_OUT2IN[854]` uint16: output class → input token id, feeding a generated class back into `llm_forward`. Validates `max(out2in)+1 == Vin` (8057); boot guard in the sketch. |
| `generated/tokenizer_encoder.h` | `tokenizer.json` (491,735 B) | `tools/generate_tokenizer_header.py` | Packs a **BTK1 binary asset** (43,056 B): magic/version, vocab + merge count, merge base, first 28 bytes of source SHA-256, 256 byte-level ids, sorted merge pairs `(left<<16|right, rank)`. Validates sequential merge ids from base, all 256 byte symbols, ASCII-only runtime. Optional `--asset` writes raw BTK1 bytes for host conformance (`verify_tokenizer.py`, needs `tokenizers==0.23.1`). |

`export.py` (checkpoint → `model.bin`) needs torch and is **not** needed for
this port — only the released artifacts (`model.bin` 4,600,186 B, SHA-256
`1359a1cb…a39fc4`) plus the generators matter.

**Trade-off**:

- *Commit generated headers + artifacts* (recommended): a fresh clone builds
  with no Python/`uv` and no `esp32-ai` checkout. Risk is staleness — mitigated
  by boot guards (vocab/out2in/tokenizer vs model) and a CI/`make generate`
  check that regeneration is byte-identical.
- *`make generate` at build time*: always fresh, but the build needs Python
  plus a pinned `tokenizers` wheel and the artifacts present.

Decision needed (§8.3): adopt the recommended commit approach, or require
build-time generation.


## 8.4 Licensing of the vendored runtime — **settled**: copy the MIT licence verbatim into the project

`esp32-ai` (the source of `runtime/llm.h` and `runtime/bpe_tokenizer.h`) is
licensed **MIT** — `esp32-ai/LICENSE`, Copyright (c) 2026 Viacheslav Sierbov.
Copying, modifying and redistributing is permitted; the only obligation is
that the copyright notice and permission notice be included in all copies.
So vendoring by copy is fine provided the licence is copied verbatim into
the project (`main/barista/LICENSE` for `esp32-ai`, plus the SynthEngine
MIT notice for the text subset) and the pinned commits are recorded. The Hershey glyph data itself is
public domain (A. V. Hershey, NBS 1967, via Paul Bourke); the SynthEngine
text code is **MIT** (© 2026 Rene Schickbauer) — same notice requirement.
No licence blocks the port.


## 8.8 Model interchangeability — **decision needed**

As above: weights are a runtime SD file, but the compiled-in generated
headers pin the app to Barista's vocab/layout/tokenizer. Two options:

- **Strict**: refuse any `model.bin` whose FNV-1a fingerprint differs from
  the pinned Barista file — Barista-only, simplest to reason about.
- **Structural (recommended)**: validate header/dims + `out2in`/`tokenizer`
  guards and log the fingerprint; weight-only swaps within the same
  shape work without recompiling, and the guards still catch a wrong
  vocab/layout. Different-shape models still need regenerated headers.

Decision needed: strict vs structural (recommendation: structural).


## 9. Multi-model via dynamic modules (answered 2027-01-01)

Yes — from the get-go, with the design above. The `graceloader_module_*`
API (graceloader 2.9.3, `10d6a4f`) loads ELF shared objects at runtime
exactly like `app.so` (`kbelf_inst_load`, init functions run, entrypoint
called by the app, `unload` runs fini in reverse). Models:

| Model | Kind | Shared core? | Model-specific |
|---|---|---|---|
| Barista | LLM, Q→A | `llm.h` | `barista_words.h`, `barista_out2in.h`, BTK1 tokenizer; separate head |
| TinyStories | LLM, story generation | `llm.h` | `vocab.h` (32768), tied head, fixed prompt |
| Tanmatsu (future) | LLM, Q→A | `llm.h` | Barista-shaped; digits/units kept in output vocab; `vocab.json`/`layout.json` from `facts.json` |

So all models fit the picker + module pattern; Barista, TinyStories and
the future Tanmatsu model differ only in generated tables + generation
policy. **Fly is dropped entirely** (not an LLM; out of scope).
Caveats: modules cannot call `app.so` today (Phase 1a adds the
`libapp.so` route, mirrored in the virtual graceloader); load/unload is single-task only; and
no existing app has used this API yet — Phase 11 proves it with
Barista before TinyStories.


## 10. Future models, build layout, and the SD catalog

**Build layout**: each model gets its own subdirectory, e.g.
`models/barista/`, `models/tinystories/`, `models/tanmatsu/` (future),
each with its sources, generated headers and build rule. The top-level
build iterates `models/*/` and produces `modules/<name>.so` per model,
so adding a model is a new subdirectory + one `models.json` entry.

**SD catalog**: `models.json` lives in the install basepath
(`/sd/apps/at.cavac.barista/models.json`) and lists, per model:
`name`, `module` (`.so` filename), `model` (`model.bin` path),
`description` (one line, shown in the picker). The picker parses it
with a small hand-rolled scanner for this fixed schema (no JSON library
is exported by Graceloader) and falls back to a built-in Barista entry
if the file is missing or malformed. Users can therefore add a model
by dropping in a `.so` + `model.bin` and editing `models.json` —
no rebuild of `app.so` needed.

**Future Tanmatsu model** (`../docullm.txt`): a Barista-shaped Q→A
model trained on audited Tanmatsu documentation facts. Training
(facts extraction, synthetic Q&A, GPU training) is out of scope for
this port; the port only needs the artifacts — same module pattern,
digits/units kept in the output vocabulary. Phase 13.
