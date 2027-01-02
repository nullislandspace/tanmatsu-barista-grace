"""Out-of-scope refusals: N calls x 50 questions, paired with the fixed refusal."""
import argparse, json
from common import (load_config, resolve, parse_json_array, is_ascii, normalize_question,
                   load_jsonl, append_jsonl, write_json)
from strata_client import call

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--out", default="data/refusals.jsonl")
    ap.add_argument("--calls", type=int, default=None)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--mock", action="store_true")
    args = ap.parse_args()
    cfg = load_config(args.config)
    calls = args.calls if args.calls is not None else cfg["refusal_calls"]
    out = resolve(args.out)
    seen = {normalize_question(r["question"]) for r in load_jsonl(out)}
    instructions = resolve("prompts/refusals.md").read_text()
    topics = [
        "general trivia and geography", "coding and programming help",
        "other hardware (raspberry pi, arduino, sonoff, esp32-s3)",
        "math, science and weather", "shopping, pricing and availability",
        "recipes, sports and movies", "history and news",
        "other operating systems and phones", "gaming and entertainment",
        "travel, health and advice", "missing tanmatsu details (price, shipping, accessories)",
        "unrelated diy electronics and projects",
    ]
    for i in range(calls):
        prompt = (f"Call {i + 1} of {calls}. Focus this batch on: {topics[i % len(topics)]}.\n"
                  f"Do not copy the example questions in the instructions verbatim.\n\n"
                  f"{instructions}")
        raw = call(cfg["strata_url"], cfg["strata_model"], prompt, instructions,
                   temperature=cfg["refusal_temperature"], mock=args.dry_run or args.mock)
        count = 0
        for q in parse_json_array(raw, f"refusal call {i}"):
            if not isinstance(q, str) or not q.strip() or not is_ascii(q):
                continue
            if normalize_question(q) in seen:
                continue
            seen.add(normalize_question(q))
            append_jsonl(out, {"question": q.strip(), "canonical_answer": cfg["refusal_answer"]})
            count += 1
        print(f"refusal call {i}: +{count} unique questions", flush=True)

if __name__ == "__main__":
    main()
