"""Verify facts, dataset, vocab/layout and (if present) the exported model."""
import argparse, json, struct
from pathlib import Path
from common import load_config, resolve, load_jsonl, is_ascii, validate_fact
from answer_pieces import segment_answer

def check_facts(cfg):
    facts = json.loads(resolve("data/facts.json").read_text())
    seen = set()
    for f in facts: validate_fact(f, seen)
    print(f"facts: {len(facts)} OK")

def check_dataset(cfg):
    rows = load_jsonl(resolve("data/train.jsonl"))
    if not rows:
        print("dataset: EMPTY (run generation first)"); return
    for i, r in enumerate(rows):
        if not is_ascii(r["question"]) or not is_ascii(r["canonical_answer"]):
            raise SystemExit(f"train.jsonl row {i}: non-ASCII")
        if len(segment_answer(r["canonical_answer"])) > cfg["max_pieces"]:
            raise SystemExit(f"train.jsonl row {i}: answer > {cfg['max_pieces']} pieces")
    print(f"dataset: {len(rows)} rows OK")
    tok_path = resolve("assets/tokenizer.json")
    layout_path = resolve("assets/layout.json")
    if not tok_path.is_file() or not layout_path.is_file():
        print("seq_len check: skipped (no tokenizer/layout yet)"); return
    from tokenizers import Tokenizer
    tok = Tokenizer.from_file(str(tok_path))
    layout = json.loads(layout_path.read_text())
    bad = 0
    for r in rows:
        q = len(tok.encode(r["question"]).ids)
        pieces = segment_answer(r["canonical_answer"])
        total = q + 1 + len(pieces)
        if q > cfg["seq_len"] - cfg["answer_room"] or total > cfg["seq_len"]:
            bad += 1
    print(f"seq_len check: {bad}/{len(rows)} rows exceed seq_len={cfg['seq_len']}")
    if bad: raise SystemExit("seq_len check failed")

def check_vocab_layout(cfg):
    if not resolve("assets/vocab.json").is_file():
        print("vocab/layout: skipped (not built yet)"); return
    import importlib.util
    spec = importlib.util.spec_from_file_location("gvh", resolve("scripts/generate_vocab_headers.py"))
    mod = importlib.util.module_from_spec(spec); spec.loader.exec_module(mod)
    words, out2in, layout = mod.load(resolve("assets/vocab.json"), resolve("assets/layout.json"))
    lo, hi = cfg["vin_target_range"]; vlo, vhi = cfg["vout_target_range"]
    print(f"vocab/layout: Vin={layout['total']} (target {lo}-{hi}), Vout={len(words)} (target {vlo}-{vhi})")
    if not lo <= layout["total"] <= hi or not vlo <= len(words) <= vhi:
        print("WARNING: vocab sizes outside target ranges")

def check_model(cfg):
    path = resolve("assets/model.bin")
    if not path.is_file():
        print("model.bin: not present yet"); return
    with path.open("rb") as f:
        magic, version, header_bytes, flags = struct.unpack("<IIII", f.read(16))
        vin, vout = struct.unpack("<II", f.read(8))
    if magic != 0x00454C50 or version != 1 or header_bytes != 56:
        raise SystemExit(f"model.bin bad header: magic={magic:#x} version={version}")
    print(f"model.bin: {path.stat().st_size} bytes, Vin={vin}, Vout={vout}, flags={flags}")
    layout = json.loads(resolve("assets/layout.json").read_text())
    if vin != layout["total"] or vout != len(json.loads(resolve("assets/vocab.json").read_text())["tokens"]):
        raise SystemExit("model.bin Vin/Vout disagree with vocab/layout")

def estimate_size(cfg):
    layout_path = resolve("assets/layout.json")
    if layout_path.is_file():
        total = json.loads(layout_path.read_text())["total"]
        vout = len(json.loads(resolve("assets/vocab.json").read_text())["tokens"])
        # PLE table: total * n_layers * ple_dim params; int4 ~0.5 B/param + scales.
        ple_params = total * cfg["n_layers"] * cfg["ple_dim"]
        print(f"estimated PLE table: {ple_params:,} params (~{ple_params * 0.5 / 1e6:.1f} MB int4)")
        print("full size estimate: run export.py after training (exact byte count).")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    args = ap.parse_args()
    cfg = load_config(args.config)
    check_facts(cfg); check_dataset(cfg); check_vocab_layout(cfg); check_model(cfg); estimate_size(cfg)
    print("verify: OK")

if __name__ == "__main__":
    main()
