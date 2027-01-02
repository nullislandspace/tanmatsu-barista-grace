"""Extract facts.json: one Strata call per documentation file, then merge/dedupe."""
import argparse, json
from pathlib import Path
from common import (load_config, resolve, parse_json_array, validate_fact, write_json, sha256_file)
from strata_client import call

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--manifest", default="raw/manifest.json")
    ap.add_argument("--out", default="data/facts.json")
    ap.add_argument("--state", default="data/extract_state.json")
    ap.add_argument("--temperature", type=float, default=None)
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--mock", action="store_true")
    args = ap.parse_args()
    cfg = load_config(args.config)
    temp = args.temperature if args.temperature is not None else cfg["extract_temperature"]
    manifest_path = resolve(args.manifest)
    manifest = json.loads(manifest_path.read_text())
    docs_root = Path(manifest["docs_root"])
    state_path = resolve(args.state)
    state = json.loads(state_path.read_text()) if state_path.is_file() and not args.force else {}
    instructions = (resolve("prompts/extract_facts.md")).read_text()
    facts, seen, warnings = [], set(), []
    for entry in manifest["files"]:
        if args.limit and len(state) >= args.limit and entry["file"] in state:
            continue
        path = docs_root / entry["file"]
        if state.get(entry["file"]) == entry["sha256"] and not args.force:
            print(f"skip {entry['file']} (unchanged)", flush=True)
            continue
        print(f"extracting {entry['file']}", flush=True)
        raw = call(cfg["strata_url"], cfg["strata_model"], path.read_text(),
                   instructions, temperature=temp, mock=args.dry_run or args.mock)
        for obj in parse_json_array(raw, f"facts for {entry['file']}"):
            try:
                validate_fact(obj, seen)
            except SystemExit as e:
                warnings.append(f"{entry['file']}: {e}")
                continue
            seen.add(obj["id"]); facts.append(obj)
        state[entry["file"]] = entry["sha256"]
        write_json(state_path, state)
    out = resolve(args.out)
    existing = json.loads(out.read_text()) if out.is_file() and not args.force else []
    by_id = {f["id"]: f for f in existing}
    for f in facts: by_id[f["id"]] = f
    ordered = sorted(by_id.values(), key=lambda f: f["id"])
    write_json(out, ordered)
    write_json(resolve("data/facts_audit.json"), {
        "facts": len(ordered),
        "by_category": {c: sum(1 for f in ordered if f["category"] == c)
                        for c in ("hardware", "radio", "expansion", "power", "software", "open_source")},
        "warnings": warnings})
    print(f"wrote {out}: {len(ordered)} facts ({len(warnings)} warnings)")

if __name__ == "__main__":
    main()
