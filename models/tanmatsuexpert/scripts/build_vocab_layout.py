"""Build vocab.json + layout.json from canonical answers (Barista-shaped).

Order: specials, punctuation (ASCII-sorted), then words alphabetically.
A piece reuses its BPE id if it encodes as a single BPE token, else it is
appended in class order. Vin = bpe_vocab + appended rows.
"""
import argparse, json
from common import load_config, resolve, load_jsonl, write_json
from answer_pieces import segment_answer

SPECIALS = ["<pad>", "<bos>", "<eos>", "<unk>"]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--facts", default="data/facts.json")
    ap.add_argument("--train", default="data/train.jsonl")
    ap.add_argument("--tokenizer", default="assets/tokenizer.json")
    ap.add_argument("--out-dir", default="assets")
    args = ap.parse_args()
    cfg = load_config(args.config)
    answers = []
    for f in json.loads(resolve(args.facts).read_text()):
        answers.append(f["canonical_answer"])
    for r in load_jsonl(resolve(args.train)):
        if r["canonical_answer"] not in answers:
            answers.append(r["canonical_answer"])
    pieces = set()
    for a in answers:
        pieces.update(segment_answer(a))
    punct = sorted(p for p in pieces if len(p) == 1 and not p.isalnum())
    words = sorted(p for p in pieces if len(p) > 1 or (len(p) == 1 and p.isalnum()))
    classes = SPECIALS + punct + words
    if len(set(classes)) != len(classes):
        raise SystemExit("duplicate output classes")
    from tokenizers import Tokenizer
    tok = Tokenizer.from_file(str(resolve(args.tokenizer)))
    bpe_vocab = tok.get_vocab_size()
    out2in, appended = [], 0
    for cls in classes:
        if cls in SPECIALS:
            out2in.append(bpe_vocab + appended); appended += 1; continue
        ids = tok.encode(cls).ids
        if len(ids) == 1 and ids[0] < bpe_vocab:
            out2in.append(ids[0])
        else:
            out2in.append(bpe_vocab + appended); appended += 1
    if len(set(out2in)) != len(out2in):
        raise SystemExit("out2in has duplicate ids")
    total = bpe_vocab + appended
    lo, hi = cfg["vin_target_range"]
    vlo, vhi = cfg["vout_target_range"]
    print(f"Vin={total} (bpe_vocab={bpe_vocab}, appended={appended}), "
          f"Vout={len(classes)} (punct={len(punct)}, words={len(words)})")
    if not lo <= total <= hi:
        print(f"WARNING: Vin {total} outside target {lo}-{hi}")
    if not vlo <= len(classes) <= vhi:
        print(f"WARNING: Vout {len(classes)} outside target {vlo}-{vhi}")
    out_dir = resolve(args.out_dir)
    write_json(out_dir / "vocab.json", {
        "version": "v1-tanmatsuexpert", "total": len(classes),
        "tokens": [{"token": c, "tier": "punctuation" if len(c) == 1 and not c.isalnum() else "answers_existing"}
                   for c in classes],
        "tier_counts": {"punctuation": len(punct) + 4, "answers_existing": len(words)}})
    write_json(out_dir / "layout.json", {
        "bpe_vocab": bpe_vocab, "total": total, "n_words": len(classes), "out2in": out2in})
    print(f"wrote {out_dir}/vocab.json and {out_dir}/layout.json")

if __name__ == "__main__":
    main()
