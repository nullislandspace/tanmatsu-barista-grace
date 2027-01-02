"""Train the BPE tokenizer on questions + canonical answers (device contract).

ByteLevel pre-tokenizer (add_prefix_space=False, use_regex=True), no added
tokens, no special tokens: the on-device encoder implements exactly this.
"""
import argparse, json
from pathlib import Path
from common import load_config, resolve, load_jsonl

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--train", default="data/train.jsonl")
    ap.add_argument("--out", default="assets/tokenizer.json")
    ap.add_argument("--vocab", type=int, default=None)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--docs", default="raw/tanmatsu_docs.txt")
    args = ap.parse_args()
    cfg = load_config(args.config)
    vocab_size = args.vocab if args.vocab is not None else cfg["bpe_vocab"]
    rows = load_jsonl(resolve(args.train))
    if not rows:
        raise SystemExit(f"no rows in {args.train}")
    # Q+A alone has too few distinct words to reach the target vocab; also
    # train on the raw documentation dump so question-side words get merges.
    docs_texts = []
    docs_path = resolve(args.docs)
    if docs_path.is_file():
        docs_texts = [ln.strip() for ln in docs_path.read_text().splitlines() if ln.strip()]
    if args.dry_run:
        texts = [r["question"] + " " + r["canonical_answer"] for r in rows] + docs_texts
        print(f"dry-run: {len(rows)} rows + {len(docs_texts)} doc lines, {len(texts)} texts, target vocab {vocab_size}")
        return
    from tokenizers import Tokenizer, decoders, models, pre_tokenizers, trainers
    tok = Tokenizer(models.BPE(unk_token=None))
    tok.pre_tokenizer = pre_tokenizers.ByteLevel(add_prefix_space=False, use_regex=True)
    tok.decoder = decoders.ByteLevel()
    trainer = trainers.BpeTrainer(
        vocab_size=vocab_size,
        initial_alphabet=pre_tokenizers.ByteLevel.alphabet(),
        show_progress=True)
    texts = [r["question"] + " " + r["canonical_answer"] for r in rows] + docs_texts
    tok.train_from_iterator(texts, trainer=trainer)
    out = resolve(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    tok.save(str(out))
    print(f"wrote {out}: vocab_size={tok.get_vocab_size()}")

if __name__ == "__main__":
    main()
