"""Dump the Tanmatsu documentation (.md/.rst) into one text file + manifest."""
import argparse, hashlib
from pathlib import Path
from common import load_config, resolve, write_json

def collect(docs_root):
    files = sorted(p for p in Path(docs_root).rglob("*") if p.is_file() and p.suffix.lower() in (".md", ".rst"))
    return files

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--docs-root", default=None)
    ap.add_argument("--out-dir", default="raw")
    args = ap.parse_args()
    cfg = load_config(args.config)
    docs_root = Path(args.docs_root) if args.docs_root else resolve(cfg["docs_root"])
    if not docs_root.is_dir():
        raise SystemExit(f"docs root not found: {docs_root}")
    files = collect(docs_root)
    if not files:
        raise SystemExit(f"no .md/.rst files under {docs_root}")
    out_dir = resolve(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    parts, manifest = [], []
    for path in files:
        rel = path.relative_to(docs_root).as_posix()
        data = path.read_bytes()
        manifest.append({"file": rel, "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()})
        text = data.decode("utf-8", errors="replace")
        parts.append(f"===== FILE: {rel} =====\n{text.rstrip()}\n")
    (out_dir / "tanmatsu_docs.txt").write_text("\n".join(parts) + "\n", encoding="utf-8")
    write_json(out_dir / "manifest.json", {"docs_root": str(docs_root), "files": manifest,
                                           "total_bytes": sum(m["bytes"] for m in manifest)})
    print(f"dumped {len(files)} files, {sum(m['bytes'] for m in manifest)} bytes -> {out_dir / 'tanmatsu_docs.txt'}")

if __name__ == "__main__":
    main()
