"""Train the PLE Q&A model (esp32-ai TinyLM, untied head).

Encoding: input = BPE(question) + [out2in[BOS]] + [out2in[piece...]];
targets (output classes) are -1 on question positions, p1 at the BOS
position, p_{i+1} at p_i, EOS at p_k. Pad input = out2in[<pad>].
"""
import argparse, hashlib, json, math, random, sys, time
from pathlib import Path

def resolve_model_dir():
    return Path(__file__).resolve().parent.parent

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default=None)
    ap.add_argument("--train", default="data/train.jsonl")
    ap.add_argument("--tokenizer", default="assets/tokenizer.json")
    ap.add_argument("--layout", default="assets/layout.json")
    ap.add_argument("--out-dir", default="data/checkpoints")
    ap.add_argument("--steps", type=int, default=None)
    ap.add_argument("--batch-size", type=int, default=None)
    ap.add_argument("--lr", type=float, default=None)
    ap.add_argument("--warmup", type=int, default=None)
    ap.add_argument("--eval-every", type=int, default=None)
    ap.add_argument("--eval-iters", type=int, default=None)
    ap.add_argument("--seed", type=int, default=None)
    ap.add_argument("--tag", default=None)
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()
    from common import load_config, load_jsonl
    cfg = load_config(args.config)
    tcfg = cfg["training"]
    steps = args.steps or tcfg["steps"]; batch_size = args.batch_size or tcfg["batch_size"]
    lr = args.lr or tcfg["lr"]; warmup = args.warmup or tcfg["warmup"]
    eval_every = args.eval_every or tcfg["eval_every"]; eval_iters = args.eval_iters or tcfg["eval_iters"]
    seed = args.seed if args.seed is not None else tcfg["seed"]
    tag = args.tag or tcfg["tag"]
    import numpy as np, torch
    from tokenizers import Tokenizer
    from model import Config, TinyLM  # vendored scripts/model.py (esp32-ai, MIT)
    from answer_pieces import segment_answer
    model_dir = resolve_model_dir()
    tok = Tokenizer.from_file(str(model_dir / args.tokenizer))
    layout = json.loads((model_dir / args.layout).read_text())
    out2in = layout["out2in"]
    classes = [c["token"] for c in json.loads((model_dir / "assets/vocab.json").read_text())["tokens"]]
    rows = load_jsonl(model_dir / args.train)
    encoded, skipped = [], 0
    for r in rows:
        q_ids = tok.encode(r["question"]).ids
        pieces = segment_answer(r["canonical_answer"])
        if len(q_ids) > cfg["seq_len"] - cfg["answer_room"] or len(q_ids) + 1 + len(pieces) > cfg["seq_len"]:
            skipped += 1; continue
        inp = q_ids + [out2in[1]] + [out2in[classes.index(p)] for p in pieces]
        # targets aligned: question masked, BOS->p1, p_i->p_{i+1}, p_k->EOS(2)
        targets = [-1] * len(q_ids) + ([classes.index(pieces[0])] + [classes.index(p) for p in pieces[1:]] + [2] if pieces else [])
        encoded.append((inp, targets))
    print(f"encoded {len(encoded)} rows, skipped {skipped} over-long")
    device = "cuda" if torch.cuda.is_available() else ("mps" if torch.backends.mps.is_available() else "cpu")
    if args.dry_run:
        print(f"device={device} sample: input len {len(encoded[0][0])}, targets {encoded[0][1][:10]}")
        return
    rng = random.Random(1234); idx = list(range(len(encoded))); rng.shuffle(idx)
    n_val = max(1, int(len(idx) * tcfg["val_fraction"]))
    val_rows, train_rows = [encoded[i] for i in idx[:n_val]], [encoded[i] for i in idx[n_val:]]
    torch.manual_seed(seed)
    model_cfg = Config(arm="ple", vocab_size=layout["total"],
                       out_vocab_size=len(classes), d_model=cfg["d_model"],
                       n_layers=cfg["n_layers"], n_heads=cfg["n_heads"],
                       ffn_hidden=cfg["ffn_hidden"], seq_len=cfg["seq_len"],
                       ple_dim=cfg["ple_dim"], rope_theta=cfg["rope_theta"])
    model = TinyLM(model_cfg).to(device)
    print(f"device={device} params={model.param_budget()}")
    decay, no_decay = [], []
    for n, p in model.named_parameters():
        (no_decay if p.ndim < 2 or "table" in n or "tok_emb" in n else decay).append(p)
    opt = torch.optim.AdamW([{"params": decay, "weight_decay": 0.1},
                             {"params": no_decay, "weight_decay": 0.0}],
                            lr=lr, betas=(0.9, 0.95))
    def make_batch(pool):
        sel = random.Random(time.time_ns()).sample(pool, min(batch_size, len(pool)))
        sl = cfg["seq_len"]
        x = torch.full((len(sel), sl), out2in[0], dtype=torch.long)
        y = torch.full((len(sel), sl), -1, dtype=torch.long)
        for i, (inp, tgt) in enumerate(sel):
            x[i, :len(inp)] = torch.tensor(inp); y[i, :len(tgt)] = torch.tensor(tgt)
        return x.to(device), y.to(device)
    def lr_at(step, total, peak, warmup):
        if step < warmup: return peak * (step + 1) / warmup
        p = (step - warmup) / max(1, total - warmup)
        return 0.1 * peak + 0.9 * peak * 0.5 * (1 + math.cos(math.pi * p))
    @torch.no_grad()
    def evaluate():
        model.eval(); losses = [model(*make_batch(val_rows))[1].item() for _ in range(eval_iters)]
        model.train(); return sum(losses) / len(losses)
    history, best, t0 = [], float("inf"), time.time()
    for step in range(steps):
        for g in opt.param_groups: g["lr"] = lr_at(step, steps, lr, warmup)
        x, y = make_batch(train_rows)
        _, loss = model(x, y); opt.zero_grad(set_to_none=True); loss.backward()
        torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0); opt.step()
        if (step + 1) % 25 == 0:
            elapsed = time.time() - t0
            pct = 100.0 * (step + 1) / steps
            eta = elapsed * (steps - (step + 1)) / max(1, step + 1)
            print(f"{tag} progress {step + 1}/{steps} ({pct:.1f}%) elapsed {elapsed:.0f}s ETA {eta:.0f}s", flush=True)
        if step % eval_every == 0 or step == steps - 1:
            vl = evaluate(); best = min(best, vl)
            history.append({"step": step, "train": loss.item(), "val": vl})
            print(f"{tag} step {step:5d} | train {loss.item():.4f} | val {vl:.4f} | {time.time() - t0:.0f}s", flush=True)
    out_dir = model_dir / args.out_dir; out_dir.mkdir(parents=True, exist_ok=True)
    name = f"{tag}-s{seed}"
    tok_sha = hashlib.sha256((model_dir / args.tokenizer).read_bytes()).hexdigest()
    torch.save({"cfg": model_cfg.__dict__, "state": model.state_dict(),
                "tokenizer_sha256": tok_sha, "seed": seed, "tag": tag, "name": name,
                "training": {"batch_size": batch_size, "steps": steps, "lr": lr,
                             "warmup": warmup, "eval_every": eval_every,
                             "eval_iters": eval_iters, "seed": seed}},
               out_dir / f"{name}.pt")
    with open(out_dir / f"{name}.json", "w") as f:
        json.dump({"name": name, "config": model_cfg.__dict__, "params": model.param_budget(),
                   "tokenizer_sha256": tok_sha, "best_val": best, "history": history,
                   "wall_seconds": time.time() - t0}, f, indent=2)
    print(f"checkpoint: {out_dir / f'{name}.pt'}")

if __name__ == "__main__":
    main()
