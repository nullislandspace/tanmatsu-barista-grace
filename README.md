# Barista for Tanmatsu (Graceloader)

Barista is a small PLE-architecture LLM (4-bit weights) running entirely on
the Tanmatsu ESP32-P4 via Graceloader. A picker (`app.so`) lists models from
`models.json` on the SD card; each model is a dynamically loaded
`modules/<name>.so` built like `app.so`, loading its `model.bin` from the
install basepath into PSRAM.

The app is a scrollable transcript taking most of the screen plus an input
box at the bottom, similar to Claude Code / Codex: type a question, press
Enter, and watch tokens stream into the transcript. Native badge keys and
USB keyboards both work. Version `0.3.0` (revision 7 in
`metadata/metadata.json`); the source repository is
<https://github.com/nullislandspace/tanmatsu-barista-grace>.

## Models

| Model | Module | Model file | Behaviour |
|---|---|---|---|
| Barista | `modules/barista.so` | `barista_model.bin` (4,600,186 B) | Espresso Q&A. Type a question, press Enter; up to 48 output pieces. ASCII only, no history. |
| TinyStories | `modules/tinystories.so` | `tinystories_model.bin` (14,912,348 B) | Generates 200 tokens from the fixed prompt "Once upon a time" on entry; Enter regenerates. |
| Tanmatsu Expert | `modules/tanmatsuexpert.so` | `tanmatsuexpert_model.bin` (5,246,656 B) | Tanmatsu hardware & software Q&A (see [Training a model](#training-a-model)). Type a question, press Enter; up to 48 output pieces. Digits, units, pins and part numbers are kept in the output vocabulary. |

All three share the vendored `llm.h` runtime (MIT, see `models/*/LICENSE`)
and use int8 staging of the core (and head) into PSRAM, with the hot
working set (activations, norm vectors, int8 KV cache) in fast internal
RAM first. The generation worker is pinned to Core 1; UI and HID input run
on Core 0. Switching models tears down all allocations and stops the worker
before the next module loads, so models can be switched repeatedly without
leaking PSRAM/internal RAM.

## How it works

- `app.so` (the picker) reads `models.json` from the install basepath
  (`/sd/apps/at.cavac.barista/`), shows the entries, and loads the chosen
  `modules/<name>.so` via Graceloader's dynamic module loader. Esc/F1
  return from a model to the picker / launcher.
- Each `models/<name>/` directory is a self-contained module: its own
  `*_core.c` (SD load in <= 4 KiB bounce chunks into PSRAM, int8 staging,
  dual-core generation), `module_entry.c` (UI/input glue), vendored
  `llm.h` / `bpe_tokenizer.h`, and generated vocabulary headers.
  `make modules` builds every `models/*/` directory generically.
- `model.bin` files are loaded from the SD card at runtime; no model data
  is baked into `app.so`. The same `app.so` can therefore serve any number
  of model modules, as long as each module's `model.bin` and metadata
  entries are installed alongside it.

## Install (SD card only)

```sh
make build
make modules
make install   # uploads app.so, modules/*.so, models.json, icons, model files
```

For faster re-testing after the first full install, `make flash` uploads
only `app.so`, `modules/*.so`, `metadata.json` and `models.json` and
leaves icons and the large model `.bin` files untouched.

`metadata.json` has `"external_only": true`, so the launcher only installs
this app on the SD card (`/sd/apps/at.cavac.barista/`). Run the app from
the launcher. F1 returns to the launcher; Esc returns from a model to the
picker.

To publish to the app repository instead of installing on a device:

```sh
make apprepo   # copies app.so, modules/*.so, models.json, icons, model files
               # into APP_REPO_PATH (default ../tanmatsu-app-repository/at.cavac.barista)
```

`make apprepo` fails if any asset listed in `metadata.json` is missing.
Every file the app reads at runtime (modules, `models.json`, each
`model.bin`) must be listed in `metadata.json` **and** in the Makefile's
`install`/`apprepo` targets — otherwise a repository install breaks while
`make install` (manual uploads) still works.

## Keyboard

Native badge keys and USB keyboard both work (merged via `gl_input`):

- Type, Backspace, Enter (submit / regenerate), Ctrl-C clears the input.
- Up/Down/PgUp/PgDn/Home/End scroll the transcript; a visible cursor
  marks the input position.
- `k`/`j` move the picker selection; Enter launches the selected model.

## Display

RGB565 framebuffer, Hershey vector text (vendored from SynthEngine,
`main/text/`), not PAX bitmap fonts — tokens stream as they are generated.
The UI is a scrollable transcript taking most of the screen plus an input
box at the bottom, with white text on a black background.

## Debug console

Standard `ESP_LOG` on the USB-serial/JTAG console (as in other Graceloader
projects). Each answer/generation logs:

- `[N pieces/tokens, M ms, X per/s]`, profile buckets (input/attn/ffn/ple/head),
- `per-forward: ms/fwd`, `heap free: internal/psram`, and at boot
  `build:` (magic, bytes, FNV-1a fingerprint, SRAM fallbacks) and `config:`.

Parse a captured console log with `tools/benchmark_parse.py` (see
`RESULTS.md`). Measured on hardware (2027-01-02, dual-core): Barista
84.9 ms/fwd (10.3 pieces/s, ffn dominant), TinyStories 119.0 ms/fwd
(8.4 tok/s, head dominant). The ESP32-S3 Barista baseline is 60.2 ms/piece.

## Limits

- ASCII input only; answers are domain-specific Q&A, capped at 48 pieces.
- No conversation history and no model-specific tuning beyond the shipped
  weights. Tanmatsu Expert answers are lowercase by design (its canonical
  answers are lowercase ASCII); see [Training a model](#training-a-model).
- Performance tuning of the dominant profile buckets (ffn for Barista,
  head for TinyStories) is still pending (see `PLAN.md` Phase 9).

## Training a model

`models/tanmatsuexpert/` is a complete, self-contained example of a
Barista-shaped Q&A model trained from scratch — 488 facts extracted from
the Tanmatsu documentation, expanded to 21,642 training rows, Vin=9359 /
Vout=1535, `assets/model.bin` 5,246,656 B. Everything needed to retrain
it, or to train a new model on a different topic, lives in that directory;
there is no dependency on a `../esp32-ai` checkout. See
`models/tanmatsuexpert/README.md` for the stage-by-stage pipeline.

### Retraining Tanmatsu Expert

GPU work must run with Codex ended: Codex and the generation/training
scripts share one LLM context (Strata on `http://127.0.0.1:8080/v1`).
The order is: prepare and dry-run with Codex active, end Codex and run
generation, resume Codex and verify, end Codex again and train, then
resume Codex and verify the result.

```sh
cd models/tanmatsuexpert
bash scripts/run_generation.sh --dry-run   # prepare only; no Strata calls
# (Codex ended)
bash scripts/run_generation.sh             # docs -> facts -> questions -> refusals
                                         # -> dataset -> vocab/layout -> headers
python3 scripts/verify.py                 # facts / dataset / vocab / seq_len
# (Codex ended)
bash scripts/run_training.sh              # train -> export -> assets/model.bin
bash scripts/run_training.sh --dry-run    # first: check device=cuda (host)
python3 scripts/verify.py                 # re-check, incl. model.bin header
```

Generation stages are resumable from state files (`data/extract_state.json`,
`data/multiply_state.json`) and take `--dry-run` / `--mock` for offline
testing. Training prints progress lines with percentage and ETA, and
`run_training.sh` uses the vendored `scripts/model.py` (MIT, esp32-ai
commit `52ebcbb`) via `uv run --project .` — `pyproject.toml` / `uv.lock`
pin `tokenizers==0.23.1`, `numpy` and the AMD ROCm/HIP `torch` wheel
(`2.10.0a0+rocm7.10.0a20251015`, gfx110X-dgpu index), so `train.py`
picks `device=cuda` on an AMD host instead of falling back to CPU.

The shipped training run used 3000 steps, batch 32, lr 0.001, warmup 200
(`config.json` `training`), finishing in ~84 s on the host GPU
(train 0.0036 / val 0.0443; note the val split shares the same canonical
answers across many phrasings, so it is not held-out-fact generalisation).

### Training your own model

1. **Copy the directory** and rename it, e.g. `cp -r models/tanmatsuexpert
   models/<your-slug>`. Keep the architecture unless you retune it:
   D=128, L=6, H=4, F=384, ple_dim=128, seq_len=128, untied head.
2. **Edit `config.json`**: `slug`, `display_name`, `docs_root` (point at
   your `.md`/`.rst` sources), `strata_url` / `strata_model`, temperatures
   and `multiply_per_call` / `runs_per_fact` / `refusal_calls`, the
   `vin_target_range` / `vout_target_range` targets, `bpe_vocab`,
   `refusal_answer`, and the `training` block (`steps`, `batch_size`,
   `lr`, `warmup`, `tag`).
3. **Edit the prompts** in `prompts/*.md` (`extract_facts.md` categories,
   `multiply_questions.md`, `refusals.md`) for your domain. Answers are
   never rewritten by the multiplication stage — only new question
   phrasings are generated for each canonical answer, and all answers
   must stay lowercase ASCII.
4. **Run the same two scripts** (`run_generation.sh`, then
   `run_training.sh`) and `scripts/verify.py` between stages, as above.
   Adjust `bpe_vocab` / vocab targets if `verify.py` warns that Vin/Vout
   are outside the configured ranges.
5. **Wire the module**: the module's `CMakeLists.txt`, `*_core.c/.h`,
   `module_entry.c`, `llm.h`, `bpe_tokenizer.h` and `generated/*.h` go
   into `models/<your-slug>/` (copy Tanmatsu Expert's and rename the
   symbols). Then add an entry to `models.json`, add
   `modules/<your-slug>.so` and `<your-slug>_model.bin` to
   `metadata/metadata.json` assets (bumping `revision`), and add the
   matching `install` / `apprepo` lines for the new `.bin` file in the
   Makefile. `make modules` picks up the new directory automatically.

The pipeline stages are:

| Script | Output |
|---|---|
| `dump_docs.py` | `raw/<docs>.txt` + `raw/manifest.json` |
| `extract_facts.py` | `data/facts.json` (one Strata call per doc file) |
| `multiply_questions.py` | `data/questions.jsonl` (answers never rewritten) |
| `refusals.py` | `data/refusals.jsonl` (fixed refusal string) |
| `build_dataset.py` | `data/train.jsonl` |
| `build_vocab.py` | `assets/tokenizer.json` (BPE on questions + answers) |
| `build_vocab_layout.py` | `assets/vocab.json`, `assets/layout.json` |
| `generate_vocab_headers.py` / `generate_tokenizer_header.py` | `generated/*.h` |
| `train.py` | `data/checkpoints/*.pt` |
| `export.py` | `assets/model.bin`, `metadata.json`, `golden.*` |
| `verify.py` | facts / dataset / vocab / model checks |

## Development

- `make check-generated` regenerates committed headers from committed assets
  and diffs byte-for-byte.
- `make verify` checks `app.so` symbols against `fakelib/liball.so`.
- `make emu-run` / `make emu-test` run the app in the virtual Graceloader
  emulator (`../virtual-tanmatsu-graceloader`) for functional smoke tests;
  performance numbers are device-only.
- See `PLAN.md` for the phased plan and status, and `RESULTS.md` for
  measured baselines.

## License

MIT (see `models/*/LICENSE` for the vendored model runtime; Hershey glyph
data is public domain). (C) 2026 Rene Schickbauer
