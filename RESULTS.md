# Results

## Baselines (ESP32-S3, esp32-ai)

| Model | Baseline |
|---|---|
| Barista | 60.2 ms/piece (serial-only, PLAN.md Phase 9) |
| TinyStories | ~9.88 tok/s end-to-end, 94.9 ms/token (esp32-ai RESULTS.md, int8-staged) |

## Tanmatsu (ESP32-P4, Graceloader)

Hardware measurements pending — install on SD and capture the debug
console, then parse with:

```sh
python3 tools/benchmark_parse.py console.log --expect dual_core_active=1 --out runs/before.json
```

Record here, per run: fingerprint, `config:`, ms/piece (Barista) or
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
