"""Question multiplication: per fact x runs x 25 questions; answers never rewritten."""
import argparse, json
from common import (load_config, resolve, parse_json_array, is_ascii, normalize_question,
                   load_jsonl, append_jsonl, write_json)
from strata_client import call

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--facts", default="data/facts.json")
    ap.add_argument("--out", default="data/questions.jsonl")
    ap.add_argument("--state", default="data/multiply_state.json")
    ap.add_argument("--temperature", type=float, default=None)
    ap.add_argument("--runs", type=int, default=None)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--mock", action="store_true")
    args = ap.parse_args()
    cfg = load_config(args.config)
    temp = args.temperature if args.temperature is not None else cfg["multiply_temperature"]
    runs = args.runs if args.runs is not None else cfg["runs_per_fact"]
    facts = json.loads(resolve(args.facts).read_text())
    out = resolve(args.out)
    existing = load_jsonl(out)
    seen = {(r["fact_id"], normalize_question(r["question"])) for r in existing}
    state_path = resolve(args.state)
    state = json.loads(state_path.read_text()) if state_path.is_file() else {}
    template = resolve("prompts/multiply_questions.md").read_text()
    for fact in facts:
        done = state.get(fact["id"], [])
        for run in range(runs):
            if run in done:
                continue
            prompt = template.replace("{{FACT_JSON}}", json.dumps(fact))
            raw = call(cfg["strata_url"], cfg["strata_model"], prompt,
                       "You generate questions only. Never rewrite the canonical answer.",
                       temperature=temp, mock=args.dry_run or args.mock)
            count = 0
            for q in parse_json_array(raw, f"questions for {fact['id']}"):
                if not isinstance(q, str) or not q.strip() or not is_ascii(q):
                    continue
                key = (fact["id"], normalize_question(q))
                if key in seen:
                    continue
                seen.add(key)
                append_jsonl(out, {"fact_id": fact["id"], "category": fact["category"],
                                   "question": q.strip(), "canonical_answer": fact["canonical_answer"]})
                count += 1
            print(f"{fact['id']} run {run}: +{count} unique questions", flush=True)
            done.append(run); state[fact["id"]] = done
            write_json(state_path, state)

if __name__ == "__main__":
    main()
