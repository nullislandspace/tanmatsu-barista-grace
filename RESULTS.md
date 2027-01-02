# Results

## Baselines (ESP32-S3, esp32-ai)

| Model | Baseline |
|---|---|
| Barista | 60.2 ms/piece (serial-only, PLAN.md Phase 9) |
| TinyStories | ~9.88 tok/s end-to-end, 94.9 ms/token (esp32-ai RESULTS.md, int8-staged) |

## Tanmatsu (ESP32-P4, Graceloader)

## Phase 4 A/B — dual-core vs single-core (hardware, 2027-01-02)

Driven with `tools/hardware_run.py` (TESTKIT=ON), same prompt
(`What is espresso?`) and 200-token TinyStories generation in both
builds. `make flash TESTKIT=ON DUAL_CORE=1` vs `DUAL_CORE=0`.

| Build | Model | Result | per-forward | Dominant bucket |
|---|---|---|---|---|
| dual=1 | Barista | 34 pieces, 3312 ms, 10.3 pieces/s | 84.936 ms | ffn 49% |
| dual=0 | Barista | 34 pieces, 4208 ms, 8.1 pieces/s | 107.909 ms | ffn 50% |
| dual=1 | TinyStories | 200 tokens, 23793 ms, 8.4 tok/s | 118.964 ms | head 67% |
| dual=0 | TinyStories | 200 tokens, 31273 ms, 6.4 tok/s | 156.365 ms | head 74% |

Dual-core is faster on both models (Barista 1.27x, TinyStories 1.31x
per-forward); default `DUAL_CORE=1` kept. Fingerprints `e602146b`
(Barista) / `a9bdd778` (TinyStories), fallbacks 0 in both runs.
Logs: `results/hardware/dual1.log` / `dual0.log`, parsed JSON alongside.

Record per run: fingerprint, `config:`, ms/piece (Barista) or
tok/s (TinyStories), dominant profile bucket, heap free. Tune the
dominant bucket first (on S3 the head dominated memory traffic).

Hardware facts already measured (Phase 0 probe, 2027-01-01):

- After BSP/PAX: internal free 452,899 B / total 608,795 B / largest 376,832 B;
  PSRAM free 31,242,560 B / total 33,551,640 B.
- Barista (4,600,186 B) + TinyStories (14,912,348 B) + 32 KiB internal all
  allocated in PSRAM; freeing returned heap exactly.
- Pinned 15 s workers: Core 0 = 18,784,342 iters, Core 1 = 18,773,795 iters.

Host gates (no hardware): `staging_verify` PASS (0 failures) for both
committed `model.bin` files; Barista tokenizer conformance PASS (127 probes);
`make build` / `make modules` / `make verify` / `make check-generated` OK.
