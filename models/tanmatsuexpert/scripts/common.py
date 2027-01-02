"""Shared helpers for the tanmatsuexpert pipeline (stdlib only)."""
import hashlib, json, re
from pathlib import Path

MODEL_DIR = Path(__file__).resolve().parent.parent

def load_config(path=None):
    path = Path(path) if path else MODEL_DIR / "config.json"
    return json.loads(path.read_text())

def resolve(rel):
    return (MODEL_DIR / rel).resolve()

def sha256_file(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()

def is_ascii(text):
    return all(ord(c) < 128 for c in text)

def strip_fences(text):
    text = text.strip()
    if text.startswith("```"):
        lines = text.splitlines()
        if lines and lines[0].startswith("```"):
            lines = lines[1:]
        if lines and lines[-1].strip() == "```":
            lines = lines[:-1]
        text = "\n".join(lines).strip()
    return text

def parse_json(text, what="response"):
    try:
        return json.loads(strip_fences(text))
    except json.JSONDecodeError as e:
        raise SystemExit(f"{what} is not valid JSON: {e}\n---\n{text[:2000]}")

def parse_json_array(text, what="response"):
    data = parse_json(text, what)
    if not isinstance(data, list):
        raise SystemExit(f"{what} must be a JSON array, got {type(data).__name__}")
    return data

def write_json(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + "\n")

def append_jsonl(path, row):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a", encoding="utf-8") as f:
        f.write(json.dumps(row) + "\n")

def load_jsonl(path):
    path = Path(path)
    if not path.is_file():
        return []
    return [json.loads(line) for line in path.read_text().splitlines() if line.strip()]

def normalize_question(q):
    return q.strip().lower()

def validate_fact(obj, seen_ids):
    if not isinstance(obj, dict):
        raise SystemExit(f"fact is not an object: {obj!r}")
    fid = obj.get("id")
    if not isinstance(fid, str) or not re.fullmatch(r"[a-z][a-z0-9_]*", fid):
        raise SystemExit(f"bad fact id: {fid!r}")
    if fid in seen_ids:
        raise SystemExit(f"duplicate fact id: {fid}")
    if obj.get("category") not in ("hardware", "radio", "expansion", "power", "software", "open_source"):
        raise SystemExit(f"fact {fid}: bad category {obj.get('category')!r}")
    ans = obj.get("canonical_answer")
    if not isinstance(ans, str) or not ans.strip() or not is_ascii(ans):
        raise SystemExit(f"fact {fid}: canonical_answer must be non-empty ASCII")
    if ans != ans.lower():
        raise SystemExit(f"fact {fid}: canonical_answer must be lowercase")
    sentences = [s for s in ans.split(". ") if s.strip()]
    if len(sentences) > 2 or len(ans) > 240:
        raise SystemExit(f"fact {fid}: canonical_answer too long ({len(ans)} chars, {len(sentences)} sentences)")
    return obj
