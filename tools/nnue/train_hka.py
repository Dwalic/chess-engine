"""Train NNUE option 2: king buckets (HalfKA-lite), 8 mirrored buckets, N = 512.

    (768 x 8 king buckets -> 512) x 2 -> SCReLU -> 1

Same output layer, loss, quantisation (QA 255, QB 64, weights clipped to +-1.98,
quantisation-aware forward pass) and data source as option 1 (tools/nnue/train.py).
Input: the 72-byte records written by convert_lichess, which streams the Lichess
eval DB (zstd -dc ... | convert_lichess out.bin keep seed); the DB itself is never
decompressed to disk.

    python tools/nnue/train_hka.py --data data/processed/hka512_v1/all.bin \
        --out models/hka512_v1 --max-positions 135000000 --budget-min 75

Features, for perspective P (0 = White, 1 = Black) with own king on square ks:
    rel     = ks if P == 0 else ks ^ 56          (rank flip for Black)
    mirror  = file(ks) >= 4                      (king on e..h: mirror the board)
    bucket  = KING_BUCKETS[rel]                  (layout below, 8 buckets)
    sq'     = sq ^ (56 if P else 0) ^ (7 if mirror else 0)
    index   = bucket * 768 + (colour != P) * 384 + (type - 1) * 64 + sq'
Must match nnue/include/nnue/nnue.hpp (kingBucketLayout / featureIndex).

Training uses a factoriser: every feature also has a shared, bucket-independent
768-row weight that is added to each bucket's row (the merged 6144-row matrix is
built every step and is exactly what gets exported). This lets rarely seen king
buckets borrow what was learned in the common ones.

GPU memory: positions are stored on the GPU as a packed board (64 squares x 4 bits =
32 bytes) + score + stm, 35 bytes each, and features are rebuilt per batch.
"""

import argparse
import csv
import json
import math
import os
import time

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

RECORD = np.dtype([("f", "<u2", (32,)), ("score", "<i2"), ("stm", "u1"),
                   ("pc", "u1"), ("depth", "u1"), ("flags", "u1"),
                   ("bm", "<u2")])
assert RECORD.itemsize == 72

BUCKETS = 8
INPUTS = 768 * BUCKETS
PAD = INPUTS
CLIP = 1.98
CP_CLAMP = 3000
SCALE = 400.0
QA = 255.0
QB = 64.0

# King bucket of the (rank-flipped for Black) king square, a1 = 0. Files e..h are
# mirrored onto d..a, so the table is symmetric.
KING_BUCKETS = [
    0, 1, 2, 3, 3, 2, 1, 0,   # rank 1
    4, 4, 5, 5, 5, 5, 4, 4,   # rank 2
    6, 6, 6, 6, 6, 6, 6, 6,   # rank 3
    6, 6, 6, 6, 6, 6, 6, 6,   # rank 4
    7, 7, 7, 7, 7, 7, 7, 7,   # rank 5
    7, 7, 7, 7, 7, 7, 7, 7,   # rank 6
    7, 7, 7, 7, 7, 7, 7, 7,   # rank 7
    7, 7, 7, 7, 7, 7, 7, 7,   # rank 8
]


def fake_quant(w, q):
    """Round to the int16 grid (step 1/q) in the forward pass, identity gradient (STE)."""
    return w + (torch.round(w * q) / q - w).detach()


class NNUEKingBuckets(nn.Module):
    def __init__(self, hidden=512):
        super().__init__()
        self.hidden = hidden
        self.ft_b = nn.Parameter(torch.zeros(BUCKETS, 768, hidden))   # per bucket
        self.ft_f = nn.Parameter(torch.randn(768, hidden) * 0.05)     # factoriser
        self.ft_bias = nn.Parameter(torch.zeros(hidden))
        self.out = nn.Linear(2 * hidden, 1)

    def merged_ft(self):
        """Exported feature weights [6144, hidden] (float, clipped, not rounded)."""
        w = (self.ft_b + self.ft_f.unsqueeze(0)).reshape(INPUTS, self.hidden)
        return w.clamp(-CLIP, CLIP)

    def forward(self, f_stm, f_nstm):
        n = f_stm.shape[0]
        w = fake_quant(self.merged_ft(), QA)
        w = torch.cat([w, w.new_zeros(1, self.hidden)], dim=0)  # PAD row
        acc = F.embedding_bag(torch.cat([f_stm, f_nstm], dim=0), w, mode="sum",
                              padding_idx=PAD) + fake_quant(self.ft_bias, QA)
        x = torch.cat([acc[:n], acc[n:]], dim=1).clamp(0.0, 1.0).square()  # SCReLU
        out = F.linear(x, fake_quant(self.out.weight, QB),
                       fake_quant(self.out.bias, QA * QB))
        return out.squeeze(1)  # units of 400 cp

    @torch.no_grad()
    def clip(self):
        self.ft_b.clamp_(-2 * CLIP, 2 * CLIP)
        self.ft_f.clamp_(-CLIP, CLIP)
        self.ft_bias.clamp_(-CLIP, CLIP)
        self.out.weight.clamp_(-CLIP, CLIP)


def pack_boards(feats):
    """feats int16 [m, 32] White-perspective indices (-1 empty) -> uint8 [m, 32]
    packed board, 4 bits per square: 0 empty, 1 + colour*6 + type (type P..K = 0..5)."""
    f = feats.long()
    valid = f >= 0
    sq = torch.where(valid, f % 64, 64)
    code = torch.where(valid, f // 64 + 1, 0)
    board = torch.zeros((f.shape[0], 65), dtype=torch.long, device=f.device)
    board.scatter_(1, sq, code)
    board = board[:, :64].to(torch.uint8)
    return board[:, 0::2] | (board[:, 1::2] << 4)


def unpack_boards(packed):
    b = torch.stack([packed & 15, packed >> 4], dim=2).reshape(packed.shape[0], 64)
    return b.long()


_CACHE = {}


def _consts(dev):
    if dev not in _CACHE:
        _CACHE[dev] = (torch.tensor(KING_BUCKETS, dtype=torch.long, device=dev),
                       torch.arange(64, dtype=torch.long, device=dev))
    return _CACHE[dev]


def perspective_indices(packed, stm):
    """packed uint8 [B, 32] boards, stm uint8 [B] -> (f_stm, f_nstm) int64 [B, 32]."""
    kb, squares = _consts(packed.device)
    board = unpack_boards(packed)                    # [B, 64], 0 empty, 1..12
    occ = board > 0
    c = (board - 1).clamp(min=0)
    colour = c // 6
    ptype = c % 6
    wk = (board == 6).float().argmax(dim=1)          # white king square
    bk = (board == 12).float().argmax(dim=1)         # black king square

    def side(p, ks):
        rel = ks ^ (56 * p)
        mirror = ((ks & 7) >= 4).long() * 7
        bucket = kb[rel]
        sq = squares.unsqueeze(0) ^ (56 * p) ^ mirror.unsqueeze(1)
        idx = (bucket.unsqueeze(1) * 768 + (colour ^ p) * 384 + ptype * 64 + sq)
        idx = torch.where(occ, idx, PAD)
        return torch.sort(idx, dim=1).values[:, :32]  # PAD is the largest: drop empties

    w = side(0, wk)
    b = side(1, bk)
    black = stm.bool().unsqueeze(1)
    return torch.where(black, b, w), torch.where(black, w, b)


def loss_fn(out, score):
    target = torch.sigmoid(score.float().clamp(-CP_CLAMP, CP_CLAMP) / SCALE)
    return ((torch.sigmoid(out) - target) ** 2).mean()


@torch.no_grad()
def validate(model, boards, score, stm, batch):
    model.eval()
    total, n, mae_sum, mae_n = 0.0, 0, 0.0, 0
    for i in range(0, boards.shape[0], batch):
        f_stm, f_nstm = perspective_indices(boards[i:i + batch], stm[i:i + batch])
        out = model(f_stm, f_nstm)
        s = score[i:i + batch]
        total += loss_fn(out, s).item() * s.shape[0]
        n += s.shape[0]
        mask = s.abs() < 500
        mae_sum += (out[mask] * SCALE - s[mask].float()).abs().sum().item()
        mae_n += int(mask.sum().item())
    model.train()
    return total / n, mae_sum / max(mae_n, 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--hidden", type=int, default=512)
    ap.add_argument("--max-positions", type=int, default=135_000_000)
    ap.add_argument("--val-frac", type=float, default=0.005)
    ap.add_argument("--epochs", type=int, default=40)
    ap.add_argument("--budget-min", type=float, default=75.0,
                    help="training time budget; epochs are reduced to fit")
    ap.add_argument("--batch", type=int, default=16384)
    ap.add_argument("--lr", type=float, default=1e-3)
    ap.add_argument("--lr-end", type=float, default=1e-5)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    torch.manual_seed(args.seed)
    dev = torch.device("cuda")
    t_start = time.time()

    data = np.memmap(args.data, dtype=RECORD, mode="r")
    total = data.shape[0]
    n = min(total, args.max_positions)
    rng = np.random.default_rng(args.seed)
    idx = np.sort(rng.choice(total, size=n, replace=False)) if n < total else np.arange(total)
    print(f"dataset: {total:,} records in file, using {n:,}", flush=True)

    shuffled = rng.permutation(idx)
    n_val = max(int(n * args.val_frac), 1)
    val_idx = np.sort(shuffled[:n_val])
    train_idx = np.sort(shuffled[n_val:])
    del shuffled, idx

    def to_gpu(sel):
        m = len(sel)
        bd = torch.empty((m, 32), dtype=torch.uint8, device=dev)
        sc = torch.empty(m, dtype=torch.int16, device=dev)
        st = torch.empty(m, dtype=torch.uint8, device=dev)
        chunk = 500_000
        for i in range(0, m, chunk):
            rec = data[sel[i:i + chunk]]
            f = torch.from_numpy(rec["f"].view(np.int16).copy()).to(dev)
            bd[i:i + len(rec)] = pack_boards(f)
            sc[i:i + len(rec)] = torch.from_numpy(rec["score"].copy()).to(dev)
            st[i:i + len(rec)] = torch.from_numpy(rec["stm"].copy()).to(dev)
            del f
        return bd, sc, st

    v_boards, v_score, v_stm = to_gpu(val_idx)
    t_boards, t_score, t_stm = to_gpu(train_idx)
    del data
    torch.cuda.empty_cache()
    n_train = len(train_idx)
    print(f"train {n_train:,}  val {n_val:,}  load {time.time() - t_start:.0f}s  "
          f"gpu mem {torch.cuda.memory_allocated() / 1e9:.2f} GB", flush=True)

    model = NNUEKingBuckets(args.hidden).to(dev)
    opt = torch.optim.Adam(model.parameters(), lr=args.lr)
    steps_per_epoch = n_train // args.batch

    def train_steps(count, step0, total_steps, order):
        run = torch.zeros((), device=dev)
        for s in range(count):
            gstep = step0 + s
            lr = args.lr_end + 0.5 * (args.lr - args.lr_end) * (
                1 + math.cos(math.pi * min(gstep / max(total_steps, 1), 1.0)))
            for g in opt.param_groups:
                g["lr"] = lr
            b = order[s * args.batch:(s + 1) * args.batch]
            f_stm, f_nstm = perspective_indices(t_boards[b], t_stm[b])
            loss = loss_fn(model(f_stm, f_nstm), t_score[b])
            opt.zero_grad(set_to_none=True)
            loss.backward()
            opt.step()
            model.clip()
            run += loss.detach()
        return run

    order = torch.randperm(n_train, device=dev)
    torch.cuda.synchronize()
    t0 = time.time()
    warm = 200
    train_steps(warm, 0, 10**9, order)
    torch.cuda.synchronize()
    step_time = (time.time() - t0) / warm
    epoch_time = step_time * steps_per_epoch
    budget = args.budget_min * 60 - (time.time() - t_start)
    epochs = max(1, min(args.epochs, int(budget / (epoch_time * 1.05))))
    total_steps = epochs * steps_per_epoch
    print(f"{step_time * 1000:.1f} ms/step, {steps_per_epoch} steps/epoch, "
          f"{epoch_time:.0f} s/epoch -> {epochs} epochs  "
          f"gpu peak {torch.cuda.max_memory_allocated() / 1e9:.2f} GB", flush=True)

    log_path = os.path.join(args.out, "train_log.csv")
    with open(log_path, "w", newline="") as fh:
        csv.writer(fh).writerow(["epoch", "train_loss", "val_loss", "val_cp_mae_lt500",
                                 "lr", "seconds"])

    best = float("inf")
    step = 0
    for epoch in range(1, epochs + 1):
        te = time.time()
        if epoch > 1:
            order = torch.randperm(n_train, device=dev)
        run = train_steps(steps_per_epoch, step, total_steps, order)
        step += steps_per_epoch
        train_loss = (run / steps_per_epoch).item()
        val_loss, val_mae = validate(model, v_boards, v_score, v_stm, 65536)
        lr = opt.param_groups[0]["lr"]
        el = time.time() - t_start
        print(f"epoch {epoch:3d}/{epochs}  train {train_loss:.6f}  val {val_loss:.6f}  "
              f"val cp MAE(|cp|<500) {val_mae:.1f}  lr {lr:.2e}  "
              f"epoch {time.time() - te:.0f}s  total {el / 60:.1f} min", flush=True)
        with open(log_path, "a", newline="") as fh:
            csv.writer(fh).writerow([epoch, f"{train_loss:.6f}", f"{val_loss:.6f}",
                                     f"{val_mae:.2f}", f"{lr:.3e}", f"{el:.0f}"])
        ckpt = {"model": model.state_dict(), "hidden": args.hidden, "epoch": epoch,
                "buckets": BUCKETS, "train_loss": train_loss, "val_loss": val_loss}
        torch.save(ckpt, os.path.join(args.out, "last.pt"))
        if val_loss < best:
            best = val_loss
            torch.save(ckpt, os.path.join(args.out, "best.pt"))

    meta = {"positions_used": n, "train": n_train, "val": n_val, "epochs": epochs,
            "batch": args.batch, "lr": args.lr, "lr_end": args.lr_end,
            "buckets": BUCKETS, "best_val_loss": best, "final_train_loss": train_loss,
            "final_val_loss": val_loss, "minutes": round((time.time() - t_start) / 60, 1),
            "ms_per_step": round(step_time * 1000, 2)}
    with open(os.path.join(args.out, "train_meta.json"), "w") as fh:
        json.dump(meta, fh, indent=2)
    print(json.dumps(meta, indent=2), flush=True)


if __name__ == "__main__":
    main()
