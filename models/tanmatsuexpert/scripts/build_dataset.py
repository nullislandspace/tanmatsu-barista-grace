"""Merge questions.jsonl + refusals.jsonl into a shuffled, deduped train.jsonl."""
import argparse, json, random
from common import load_config, resolve, load_jsonl, is_ascii, normalize_question, write_json

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--questions", default="data/questions.jsonl")
    ap.add_argument("--refusals", default="data/refusals.jsonl")
    ap.add_argument("--out", default="data/train.jsonl")
    ap.add_argument("--seed", type=int, default=0)
    args = ap.parse_args()
    rows, seen, stats = [], set(), {"qa": 0, "refusals": 0, "dropped": 0}
    for kind, path, key in (("qa", args.questions, "qa"), ("refusals", args.refusals, "refusals")):
        for r in load_jsonl(resolve(path)):
            q, a = r.get("question", ""), r.get("canonical_answer", "")
            if not q.strip() or not a.strip() or not is_ascii(q) or not is_ascii(a):
                stats["dropped"] += 1; continue
            if normalize_question(q) in seen:
                stats["dropped"] += 1; continue
            seen.add(normalize_question(q))
            row = {"question": q.strip(), "canonical_answer": a.strip()}
            if "fact_id" in r: row["fact_id"] = r["fact_id"]
            if "category" in r: row["category"] = r["category"]
            rows.append(row); stats[key] += 1
    random.Random(args.seed).shuffle(rows)
    out = resolve(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("".join(json.dumps(r) + "\n" for r in rows), encoding="utf-8")
    write_json(resolve("data/dataset_stats.json"),
               {**stats, "total": len(rows), "unique_questions": len(seen)})
    print(f"wrote {out}: {len(rows)} rows (qa={stats['qa']}, refusals={stats['refusals']}, dropped={stats['dropped']})")

if __name__ == "__main__":
    main()
