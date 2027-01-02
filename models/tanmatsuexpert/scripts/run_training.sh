#!/usr/bin/env bash
# Training stage: train -> export -> verify. Run with Codex ended.
# Usage: bash scripts/run_training.sh [--dry-run] [--steps N]
# Self-contained: uses the vendored scripts/model.py and this model's
# own pyproject.toml (uv --project .), no ../esp32-ai checkout needed.
set -euo pipefail
cd "$(dirname "$0")/.."
ARGS=("$@")
# Dry-run only encodes and reports the device; there is no checkpoint to export.
DRY_RUN=0
for arg in "${ARGS[@]}"; do
  if [ "$arg" = "--dry-run" ]; then DRY_RUN=1; break; fi
done
if command -v uv >/dev/null 2>&1; then
  UV_CACHE_DIR=/tmp/uv-cache uv run --project . python3 scripts/train.py "${ARGS[@]}"
else
  PYTHONPATH=scripts python3 scripts/train.py "${ARGS[@]}"
fi
if [ "$DRY_RUN" -eq 0 ]; then
  if command -v uv >/dev/null 2>&1; then
    UV_CACHE_DIR=/tmp/uv-cache uv run --project . python3 scripts/export.py \
      --checkpoint data/checkpoints/tanmatsuexpert-s0.pt --vocab assets/vocab.json \
      --layout assets/layout.json --out-dir assets
    UV_CACHE_DIR=/tmp/uv-cache uv run --project . python3 scripts/verify.py
  else
    PYTHONPATH=scripts python3 scripts/export.py \
      --checkpoint data/checkpoints/tanmatsuexpert-s0.pt --vocab assets/vocab.json \
      --layout assets/layout.json --out-dir assets
    python3 scripts/verify.py
  fi
fi
