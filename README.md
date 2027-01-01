# Barista for Tanmatsu (Graceloader)

Barista is a small espresso Q&A model (PLE architecture, 4-bit weights)
running entirely on the Tanmatsu ESP32-P4 via Graceloader. A picker
(`app.so`) lists models from `models.json` on the SD card; each model is a
dynamically loaded `modules/<name>.so` built like `app.so`, loading its
`model.bin` from the install basepath into PSRAM.

## Models

| Model | Module | Model file | Behaviour |
|---|---|---|---|
| Barista | `modules/barista.so` | `barista_model.bin` (4,600,186 B) | Type a question, press Enter; up to 48 output pieces. ASCII only, no history. |
| TinyStories | `modules/tinystories.so` | `tinystories_model.bin` (14,912,348 B) | Generates 200 tokens from the fixed prompt "Once upon a time" on entry; Enter regenerates. |

Both share `llm.h` (vendored verbatim, MIT, see `models/*/LICENSE`) and use
int8 staging of the core and tied head into PSRAM, with the hot working set
(activations, norm vectors, int8 KV) in internal RAM first. The generation
worker is pinned to Core 1; UI and HID input run on Core 0.

## Install (SD card only)

```sh
make build
make modules
make install   # uploads app.so, modules/*.so, models.json, model files
```

For faster re-testing after the first full install, `make flash` uploads
only `app.so`, `modules/*.so`, `metadata.json` and `models.json` and
leaves icons and the large model `.bin` files untouched.

`metadata.json` has `"external_only": true`, so the launcher only installs
this app on the SD card (`/sd/apps/at.cavac.barista/`). Run the app from
the launcher. F1 returns to the launcher; Esc returns from a model to the
picker.

## Keyboard

Native badge keys and USB keyboard both work (merged via `gl_input`):

- Type, Backspace, Enter (submit / regenerate), Ctrl-C clears the input.
- Up/Down/PgUp/PgDn/Home/End scroll the transcript.
- `k`/`j` move the picker selection; Enter launches the selected model.

## Display

RGB565 framebuffer, Hershey vector text (vendored from SynthEngine,
`main/text/`), not PAX bitmap fonts — tokens stream as they are generated.
The UI is a scrollable transcript taking most of the screen plus an input
box at the bottom.

## Debug console

Standard `ESP_LOG` on the USB-serial/JTAG console (as in other Graceloader
projects). Each answer/generation logs:

- `[N pieces/tokens, M ms, X per/s]`, profile buckets (input/attn/ffn/ple/head),
- `per-forward: ms/fwd`, `heap free: internal/psram`, and at boot
  `build:` (magic, bytes, FNV-1a fingerprint, SRAM fallbacks) and `config:`.

Parse a captured console log with `tools/benchmark_parse.py` (see
`RESULTS.md`). The S3 Barista baseline is 60.2 ms/piece.

## Limits

- ASCII input only; answers are espresso-domain Q&A, capped at 48 pieces.
- No conversation history, no model-specific tuning beyond the upstream
  weights. A future Tanmatsu-specific model (see `PLAN.md` Phase 13) is
  planned once training artifacts exist.

## Development

- `make check-generated` regenerates committed headers from committed assets
  (Barista + TinyStories) and diffs byte-for-byte.
- `make verify` checks `app.so` symbols against `fakelib/liball.so`.
- See `PLAN.md` for the phased plan and status.

## License

MIT (see `models/*/LICENSE` for the vendored model runtime; Hershey glyph
data is public domain). (C) 2026 Rene Schickbauer
