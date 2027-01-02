# Tanmatsu Expert (`tanmatsuexpert`)

A Barista-shaped Q&A model answering Tanmatsu hardware/software questions,
built on the `esp32-ai` PLE architecture (D=128, L=6, H=4, F=384, ple_dim=128,
seq_len=128, untied head). Unlike Barista, digits/units/pins/part numbers are
kept in the output vocabulary. Everything lives here so other users can reuse
the pipeline for their own model by copying this directory and editing
`config.json`.

## GPU workflow (one LLM context at a time)

Codex runs through Strata; generation and training must run with Codex ended.

1. **Prepare (Codex):** verify scripts and raw docs with `--dry-run` / `--mock`.
2. **Generate (Codex ended):** `bash scripts/run_generation.sh`
   (dump docs -> facts -> questions -> refusals -> dataset -> vocab/layout).
3. **Verify (Codex resumed):** inspect `data/facts.json`, `data/train.jsonl`,
   `assets/vocab.json` / `layout.json` (`scripts/verify.py`).
4. **Train (Codex ended):** `bash scripts/run_training.sh`
   (train -> `export.py` -> `assets/model.bin` + golden).
5. **Verify (Codex resumed):** check `assets/model.bin` header/fingerprint,
   then wire the module (see `PLAN.md` Phase 13).

## Stages

| Script | Output |
|---|---|
| `dump_docs.py` | `raw/tanmatsu_docs.txt` + `raw/manifest.json` |
| `extract_facts.py` | `data/facts.json` (one Strata call per doc file) |
| `multiply_questions.py` | `data/questions.jsonl` (answers never rewritten) |
| `refusals.py` | `data/refusals.jsonl` (fixed refusal string) |
| `build_dataset.py` | `data/train.jsonl` |
| `build_vocab.py` | `assets/tokenizer.json` (BPE on Q+A) |
| `build_vocab_layout.py` | `assets/vocab.json`, `assets/layout.json` |
| `train.py` | `data/checkpoints/*.pt` |
| `export.py` | `assets/model.bin`, `metadata.json`, `golden.*` |
| `generate_vocab_headers.py`, `generate_tokenizer_header.py` | `generated/*.h` |
| `verify.py` | facts / dataset / vocab / model checks |

Generation scripts take `--dry-run` / `--mock` (no Strata) and resume from
state files. Training/export are self-contained: `scripts/model.py` is a
vendored copy of `esp32-ai`'s `src/model.py` (MIT, commit `52ebcbb`, see
`LICENSE`), and `pyproject.toml` + `uv.lock` pin the training deps
(`tokenizers==0.23.1`, `torch`, `numpy`) — no `../esp32-ai` checkout needed.
`torch` is pinned to the AMD ROCm/HIP wheel
`2.10.0a0+rocm7.10.0a20251015` from the `rocm.nightlies.amd.com`
`gfx110X-dgpu` index (RX 7800 XT / gfx1101), so `train.py` picks
`device=cuda` on the host; PyPI's CUDA torch would fall back to CPU on
AMD hardware. Verify with `bash scripts/run_training.sh --dry-run`
(`device=cuda` expected on the host, `device=cpu` inside the sandbox).
Run `bash scripts/run_training.sh` (uses `uv run --project .`).
