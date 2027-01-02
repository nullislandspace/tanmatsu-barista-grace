#!/usr/bin/env bash
# Generation stage: docs -> facts -> questions -> refusals -> dataset -> vocab.
# Run with Codex ended (Strata/GPU is one context at a time).
# Usage: bash scripts/run_generation.sh [--dry-run|--mock] [--resume]
set -euo pipefail
cd "$(dirname "$0")/.."
DRY=""
for a in "$@"; do case "$a" in --dry-run|--mock) DRY="$a";; esac; done
python3 scripts/dump_docs.py
python3 scripts/extract_facts.py $DRY
python3 scripts/multiply_questions.py $DRY
python3 scripts/refusals.py $DRY
python3 scripts/build_dataset.py
if python3 -c "import tokenizers" 2>/dev/null; then
  python3 scripts/build_vocab.py $DRY
  python3 scripts/build_vocab_layout.py
else
  UV_CACHE_DIR=/tmp/uv-cache uv run --no-project --with tokenizers==0.23.1 python3 scripts/build_vocab.py ${DRY/--mock/--dry-run}
  UV_CACHE_DIR=/tmp/uv-cache uv run --no-project --with tokenizers==0.23.1 python3 scripts/build_vocab_layout.py
fi
python3 scripts/generate_vocab_headers.py --vocab assets/vocab.json --layout assets/layout.json --out-dir generated
python3 scripts/generate_tokenizer_header.py --tokenizer assets/tokenizer.json --out generated/tokenizer_encoder.h
if python3 -c "import tokenizers" 2>/dev/null; then
  python3 scripts/verify.py
else
  UV_CACHE_DIR=/tmp/uv-cache uv run --no-project --with tokenizers==0.23.1 python3 scripts/verify.py
fi
