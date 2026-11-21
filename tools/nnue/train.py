"""Train the 768 -> 512x2 -> 1 SCReLU NNUE (docs/NNUE_ENGINE_PLAN.md section 3).

Input: the 72-byte records written by convert_lichess (tools/nnue/convert_lichess.cpp).

    python tools/nnue/train.py --data data/processed/nn512_v1/all.bin \
        --out models/nn512_v1 --max-positions 50000000 --budget-min 95

The whole sampled dataset is moved to the GPU once (int16 features, ~64 B per
position) and batches are drawn there, so there is no data loader.

Loss: MSE between sigmoid(output_cp / 400) and sigmoid(cp / 400), with cp clamped to
+-3000. The network output is in units of 400 cp (eval_cp = 400 * output).
All weights (feature weights, feature bias, output weights) are clipped to +-1.98
after every step so they fit int16 after quantisation (QA = 255, QB = 64).
Training is quantisation-aware (weights rounded to the int16 grid in the forward
pass, straight-through gradient), so the exported integer net matches the PyTorch
output closely.

The number of epochs is --epochs, reduced automatically so that the run fits in
--budget-min minutes (measured from the speed of the first steps). Checkpoints are
written every epoch; a per-epoch log goes to <out>/train_log.csv.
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

INPUTS = 768
PAD = 768
CLIP = 1.98
CP_CLAMP = 3000
SCALE = 400.0
QA = 255.0
QB = 64.0


def fake_quant(w, q):
    """Round to the int16 grid (step 1/q) in the forward pass, identity gradient (STE)."""
    return w + (torch.round(w * q) / q - w).detach()


class NNUE(nn.Module):
    def __init__(self, hidden=512):
        super().__init__()
        self.hidden = hidden
        self.ft = nn.EmbeddingBag(INPUTS + 1, hidden, mode="sum", padding_idx=PAD)
        self.ft_bias = nn.Parameter(torch.zeros(hidden))
        self.out = nn.Linear(2 * hidden, 1)
        with torch.no_grad():
            self.ft.weight.normal_(0.0, 0.05)
            self.ft.weight[PAD].zero_()

    def forward(self, f_stm, f_nstm):
        # Quantisation-aware: feature weights / bias on the x255 grid and output
        # weights on the x64 grid, exactly the values the int16 export stores, so
        # the C++ integer eval matches this output to within rounding of the final
        # divisions.
        n = f_stm.shape[0]
        w = fake_quant(self.ft.weight, QA)
        acc = F.embedding_bag(torch.cat([f_stm, f_nstm], dim=0), w, mode="sum",
                              padding_idx=PAD) + fake_quant(self.ft_bias, QA)
        x = torch.cat([acc[:n], acc[n:]], dim=1).clamp(0.0, 1.0).square()  # SCReLU
        out = F.linear(x, fake_quant(self.out.weight, QB),
                       fake_quant(self.out.bias, QA * QB))
        return out.squeeze(1)  # units of 400 cp

    @torch.no_grad()
    def clip(self):
        self.ft.weight.clamp_(-CLIP, CLIP)
        self.ft_bias.clamp_(-CLIP, CLIP)
        self.out.weight.clamp_(-CLIP, CLIP)


def perspective_indices(feats, stm):
    """feats: int16 [B, 32] White-perspective indices (-1 = empty); stm: uint8 [B]."""
    w = feats.long()
    pad = w < 0
    w = torch.where(pad, PAD, w)
    b = torch.where(pad, PAD, ((w ^ 56) + 384) % 768)
    black = stm.bool().unsqueeze(1)
    return torch.where(black, b, w), torch.where(black, w, b)


def loss_fn(out, score):
    target = torch.sigmoid(score.float().clamp(-CP_CLAMP, CP_CLAMP) / SCALE)
    return ((torch.sigmoid(out) - target) ** 2).mean()


@torch.no_grad()
def validate(model, feats, score, stm, batch):
    model.eval()
    total, n, mae_sum, mae_n = 0.0, 0, 0.0, 0
    for i in range(0, feats.shape[0], batch):
        f_stm, f_nstm = perspective_indices(feats[i:i + batch], stm[i:i + batch])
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
    ap.add_argument("--max-positions", type=int, default=50_000_000)
    ap.add_argument("--val-frac", type=float, default=0.01)
    ap.add_argument("--epochs", type=int, default=40)
    ap.add_argument("--budget-min", type=float, default=95.0,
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
    if n < total:
        idx = np.sort(rng.choice(total, size=n, replace=False))
    else:
        idx = np.arange(total)
    print(f"dataset: {total:,} records in file, using {n:,}", flush=True)

    # Random train / validation split on the host, then move each part to the
    # GPU in sorted chunks (sequential reads, low host RAM use).
    shuffled = rng.permutation(idx)
    n_val = max(int(n * args.val_frac), 1)
    val_idx = np.sort(shuffled[:n_val])
    train_idx = np.sort(shuffled[n_val:])
    del shuffled, idx

    def to_gpu(sel):
        m = len(sel)
        f = torch.empty((m, 32), dtype=torch.int16, device=dev)
        sc = torch.empty(m, dtype=torch.int16, device=dev)
        st = torch.empty(m, dtype=torch.uint8, device=dev)
        chunk = 4_000_000
        for i in range(0, m, chunk):
            rec = data[sel[i:i + chunk]]
            f[i:i + len(rec)] = torch.from_numpy(rec["f"].view(np.int16).copy()).to(dev)
            sc[i:i + len(rec)] = torch.from_numpy(rec["score"].copy()).to(dev)
            st[i:i + len(rec)] = torch.from_numpy(rec["stm"].copy()).to(dev)
        return f, sc, st

    v_feats, v_score, v_stm = to_gpu(val_idx)
    t_feats, t_score, t_stm = to_gpu(train_idx)
    del data
    n_train = len(train_idx)
    print(f"train {n_train:,}  val {n_val:,}  load {time.time() - t_start:.0f}s  "
          f"gpu mem {torch.cuda.memory_allocated() / 1e9:.2f} GB", flush=True)

    model = NNUE(args.hidden).to(dev)
    opt = torch.optim.Adam(model.parameters(), lr=args.lr)
    steps_per_epoch = n_train // args.batch

    def train_steps(count, step0, total_steps, order):
        run = 0.0
        for s in range(count):
            gstep = step0 + s
            lr = args.lr_end + 0.5 * (args.lr - args.lr_end) * (
                1 + math.cos(math.pi * min(gstep / max(total_steps, 1), 1.0)))
            for g in opt.param_groups:
                g["lr"] = lr
            b = order[s * args.batch:(s + 1) * args.batch]
            f_stm, f_nstm = perspective_indices(t_feats[b], t_stm[b])
            loss = loss_fn(model(f_stm, f_nstm), t_score[b])
            opt.zero_grad(set_to_none=True)
            loss.backward()
            opt.step()
            model.clip()
            run += loss.detach()
        return run

    # Measure speed on a short warm-up, then fix the epoch count.
    order = torch.randperm(n_train, device=dev)
    torch.cuda.synchronize()
    t0 = time.time()
    warm = 200
    train_steps(warm, 0, 10**9, order)  # lr ~ args.lr during warm-up
    torch.cuda.synchronize()
    step_time = (time.time() - t0) / warm
    epoch_time = step_time * steps_per_epoch
    budget = args.budget_min * 60 - (time.time() - t_start)
    epochs = max(1, min(args.epochs, int(budget / (epoch_time * 1.05))))
    total_steps = epochs * steps_per_epoch
    print(f"{step_time * 1000:.1f} ms/step, {steps_per_epoch} steps/epoch, "
          f"{epoch_time:.0f} s/epoch -> {epochs} epochs", flush=True)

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
        val_loss, val_mae = validate(model, v_feats, v_score, v_stm, 65536)
        lr = opt.param_groups[0]["lr"]
        el = time.time() - t_start
        print(f"epoch {epoch:3d}/{epochs}  train {train_loss:.6f}  val {val_loss:.6f}  "
              f"val cp MAE(|cp|<500) {val_mae:.1f}  lr {lr:.2e}  "
              f"epoch {time.time() - te:.0f}s  total {el / 60:.1f} min", flush=True)
        with open(log_path, "a", newline="") as fh:
            csv.writer(fh).writerow([epoch, f"{train_loss:.6f}", f"{val_loss:.6f}",
                                     f"{val_mae:.2f}", f"{lr:.3e}", f"{el:.0f}"])
        ckpt = {"model": model.state_dict(), "hidden": args.hidden, "epoch": epoch,
                "train_loss": train_loss, "val_loss": val_loss}
        torch.save(ckpt, os.path.join(args.out, f"epoch_{epoch:03d}.pt"))
        torch.save(ckpt, os.path.join(args.out, "last.pt"))
        if val_loss < best:
            best = val_loss
            torch.save(ckpt, os.path.join(args.out, "best.pt"))

    meta = {"positions_used": n, "train": n_train, "val": n_val, "epochs": epochs,
            "batch": args.batch, "lr": args.lr, "lr_end": args.lr_end,
            "best_val_loss": best, "final_train_loss": train_loss,
            "final_val_loss": val_loss, "minutes": round((time.time() - t_start) / 60, 1),
            "ms_per_step": round(step_time * 1000, 2)}
    with open(os.path.join(args.out, "train_meta.json"), "w") as fh:
        json.dump(meta, fh, indent=2)
    print(json.dumps(meta, indent=2), flush=True)


if __name__ == "__main__":
    main()
