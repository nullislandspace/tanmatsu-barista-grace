"""Parse a captured debug-console log into benchmark numbers.

Adapted from esp32-ai/scripts/benchmark_device.py, but offline: the Tanmatsu
port takes prompts through the HID keyboard queue (gl_input), not the serial
console, so a host cannot inject prompts over the console. Capture the
console while typing the fixed prompt set (or let TinyStories generate on
entry), then parse the log here.

Recognises the ESP_LOG lines emitted by models/*/core.c:
  [N pieces, M ms, X pieces/s] / [N tokens, M ms, X tok/s]
  [profile N fwd | input ...ms P% | attn ... | ffn ... | ple ... | head ...]
  config: profile=1 dual_core_requested=1 dual_core_active=1
  build: magic=... bytes=... fp=... fallbacks=...

Usage:
  python3 tools/benchmark_parse.py console.log [--expect dual_core_active=1]
      [--baseline before.json] [--out runs/after.json]
Exits non-zero if a check fails (missing timing/profile/config, or a
baseline fingerprint/answer mismatch). S3 Barista baseline: 60.2 ms/piece.
"""

import argparse
import json
import re
import sys

BARISTA_TIMING = re.compile(r"\[(\d+) pieces, (\d+) ms, ([\d.]+) pieces/s\]")
TINY_TIMING = re.compile(r"\[(\d+) tokens, (\d+) ms, ([\d.]+) tok/s\]")
PROFILE = re.compile(
    r"\[profile (\d+) fwd \| input ([\d.]+)ms ([\d.]+)% \| attn ([\d.]+)ms "
    r"([\d.]+)% \| ffn ([\d.]+)ms ([\d.]+)% \| ple ([\d.]+)ms ([\d.]+)% \| "
    r"head ([\d.]+)ms ([\d.]+)% \| accounted ([\d.]+)%\]")
CONFIG = re.compile(r"config: (.+)")
BUILD = re.compile(r"build: .*?fp=([0-9a-f]+).*?fallbacks=(\d+)")
HEAP = re.compile(r"heap free: internal (\d+) B, psram (\d+) B")


def parse_config(text):
    m = CONFIG.search(text)
    if not m:
        return None
    out = {}
    for pair in m.group(1).split():
        if "=" in pair:
            k, v = pair.split("=", 1)
            out[k] = v
    return out


def parse(text):
    rows = []
    for m in BARISTA_TIMING.finditer(text):
        rows.append({"kind": "barista", "units": int(m.group(1)),
                     "ms": int(m.group(2)), "per_sec": float(m.group(3))})
    for m in TINY_TIMING.finditer(text):
        rows.append({"kind": "tinystories", "units": int(m.group(1)),
                     "ms": int(m.group(2)), "per_sec": float(m.group(3))})
    profiles = []
    for m in PROFILE.finditer(text):
        profiles.append({
            "forwards": int(m.group(1)),
            "input_ms": float(m.group(2)), "input_pct": float(m.group(3)),
            "attn_ms": float(m.group(4)), "attn_pct": float(m.group(5)),
            "ffn_ms": float(m.group(6)), "ffn_pct": float(m.group(7)),
            "ple_ms": float(m.group(8)), "ple_pct": float(m.group(9)),
            "head_ms": float(m.group(10)), "head_pct": float(m.group(11)),
            "accounted_pct": float(m.group(12)),
        })
    build = BUILD.search(text)
    heap = HEAP.search(text)
    result = {
        "rows": rows,
        "profiles": profiles,
        "config": parse_config(text),
        "fingerprint": build.group(1) if build else None,
        "fallbacks": int(build.group(2)) if build else None,
        "heap_free": {"internal": int(heap.group(1)), "psram": int(heap.group(2))}
                     if heap else None,
    }
    if rows:
        total_units = sum(r["units"] for r in rows)
        total_ms = sum(r["ms"] for r in rows)
        result["ms_per_unit"] = total_ms / total_units if total_units else None
        result["units_per_sec"] = total_units * 1000.0 / total_ms if total_ms else None
    if profiles:
        buckets = {k: sum(p[k] for p in profiles) for k in
                   ("input_ms", "attn_ms", "ffn_ms", "ple_ms", "head_ms")}
        result["dominant_bucket"] = max(buckets, key=buckets.get)
        result["bucket_ms"] = buckets
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("logfile")
    ap.add_argument("--expect", action="append", default=[])
    ap.add_argument("--baseline", default=None)
    ap.add_argument("--out", default=None)
    args = ap.parse_args()
    with open(args.logfile) as f:
        text = f.read()
    result = parse(text)
    problems = []
    if not result["rows"]:
        problems.append("no timing lines ([N pieces/tokens, M ms, ...])")
    if not result["profiles"]:
        problems.append("no profile lines")
    if result["config"] is None:
        problems.append("no config: line")
    if result["fingerprint"] is None:
        problems.append("no build: fingerprint")
    if result["fallbacks"]:
        problems.append(f"SRAM fell back to PSRAM: fallbacks={result['fallbacks']}")
    for expect in args.expect:
        if "=" not in expect:
            problems.append(f"bad --expect {expect!r}")
            continue
        key, value = expect.split("=", 1)
        if result["config"] is None or result["config"].get(key) != value:
            problems.append(f"config {key}={result['config'].get(key) if result['config'] else None}, expected {value}")
    if args.baseline:
        with open(args.baseline) as f:
            base = json.load(f)
        if result["fingerprint"] != base.get("fingerprint"):
            problems.append(f"fingerprint {result['fingerprint']} != baseline {base.get('fingerprint')}")
        if result["config"] != base.get("config"):
            problems.append("config differs from baseline")
    if args.out:
        with open(args.out, "w") as f:
            json.dump(result, f, indent=2)
    print(json.dumps(result, indent=2))
    if problems:
        for p in problems:
            print(f"FAIL: {p}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
