"""Reference positions for the C++ quantisation test of the king-bucket net.

Like tools/nnue/check_quant.py, but for train_hka.py / export_hka.py. Writes
    fen | PyTorch float eval (cp) | Python emulation of the C++ integer eval (cp)
The integer emulation builds the king-bucket features straight from the FEN with a
plain loop (independent of the vectorised trainer code).

    python tools/nnue/check_quant_hka.py --ckpt models/hka512_v1/best.pt \
        --nnue nets/nn_hka512_v1.nnue --data data/processed/hka512_v1/all.bin \
        --out tools/nnue/test_positions_hka.txt --count 1000
"""

import argparse
import struct

import numpy as np
import torch

from check_quant import FIXED, PIECES, feats_to_fen, fen_to_feats, trunc_div
from train_hka import (KING_BUCKETS, RECORD, NNUEKingBuckets, pack_boards,
                       perspective_indices)

QA, QB, SCALE = 255, 64, 400
BUCKETS = 8

EXTRA = [
    # kings on different buckets / mirrored halves
    "r1bq1rk1/pppp1ppp/2n2n2/2b1p3/2B1P3/2N2N2/PPPP1PPP/R1BQ1RK1 w - - 0 1",
    "2kr3r/ppp2ppp/2n5/8/8/2N5/PPP2PPP/2KR3R w - - 0 1",
    "8/8/4k3/8/8/3K4/8/8 w - - 0 1",
    "8/5k2/8/8/8/8/1K6/8 b - - 0 1",
    "6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1",
    "6k1/5ppp/8/8/8/8/5PPP/3r2K1 w - - 0 1",
]


def read_nnue(path):
    raw = open(path, "rb").read()
    hdr = struct.unpack_from("<7I", raw, 0)
    assert hdr[2] == 2, "not a king-bucket net"
    hidden = hdr[3]
    rows = 768 * BUCKETS
    off = 28
    ft_w = np.frombuffer(raw, "<i2", rows * hidden, off).reshape(rows, hidden).astype(np.int64)
    off += rows * hidden * 2
    ft_b = np.frombuffer(raw, "<i2", hidden, off).astype(np.int64)
    off += hidden * 2
    out_w = np.frombuffer(raw, "<i2", 2 * hidden, off).astype(np.int64)
    off += 4 * hidden
    out_b = struct.unpack_from("<i", raw, off)[0]
    return hidden, ft_w, ft_b, out_w, out_b


def features(white_feats, p):
    pieces = [(f // 384, (f % 384) // 64, f % 64) for f in white_feats if f != 0xFFFF]
    ks = next(s for c, t, s in pieces if c == p and t == 5)
    mirror = 7 if (ks & 7) >= 4 else 0
    bucket = KING_BUCKETS[ks ^ (56 * p)]
    return [bucket * 768 + (c ^ p) * 384 + t * 64 + (s ^ (56 * p) ^ mirror)
            for c, t, s in pieces]


def int_eval(net, white_feats, stm):
    hidden, ft_w, ft_b, out_w, out_b = net
    acc = {p: ft_b + ft_w[features(white_feats, p)].sum(0) for p in (0, 1)}
    assert all(np.abs(a).max() < 32768 for a in acc.values())
    total = 0
    for side, persp in enumerate((stm, stm ^ 1)):
        x = np.clip(acc[persp], 0, QA)
        total += int(((x * out_w[side * hidden:(side + 1) * hidden]) * x).sum())
    output = trunc_div(total, QA) + out_b
    return trunc_div(output * SCALE, QA * QB)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ckpt", required=True)
    ap.add_argument("--nnue", required=True)
    ap.add_argument("--data", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--count", type=int, default=1000)
    ap.add_argument("--seed", type=int, default=7)
    args = ap.parse_args()

    ckpt = torch.load(args.ckpt, map_location="cpu")
    model = NNUEKingBuckets(ckpt["hidden"])
    model.load_state_dict(ckpt["model"])
    model.eval()
    net = read_nnue(args.nnue)

    data = np.memmap(args.data, dtype=RECORD, mode="r")
    rng = np.random.default_rng(args.seed)
    pick = np.sort(rng.choice(data.shape[0], size=args.count, replace=False))
    fixed = FIXED + EXTRA
    positions = [fen_to_feats(f) for f in fixed]
    positions += [(list(map(int, r["f"])), int(r["stm"])) for r in data[pick]]

    feats = torch.tensor([p[0] for p in positions], dtype=torch.int32).to(torch.int16)
    stm = torch.tensor([p[1] for p in positions], dtype=torch.uint8)
    with torch.no_grad():
        f_stm, f_nstm = perspective_indices(pack_boards(feats), stm)
        float_cp = (model(f_stm, f_nstm) * SCALE).numpy()

    diffs = []
    with open(args.out, "w") as fh:
        fh.write("# king-bucket net | fen | pytorch float cp | python integer emulation cp\n")
        for (f, s), fc in zip(positions, float_cp):
            q = int_eval(net, f, s)
            diffs.append(abs(q - float(fc)))
            fh.write(f"{feats_to_fen(f, s)} | {fc:.3f} | {q}\n")
    diffs = np.array(diffs)
    print(f"{len(diffs)} positions: |int - float| mean {diffs.mean():.2f} cp, "
          f"max {diffs.max():.2f} cp, within 5 cp {(diffs <= 5).sum()}/{len(diffs)}")
    for fen, fc in zip(fixed, float_cp[:len(fixed)]):
        print(f"  {fc:8.1f} cp  {fen}")


if __name__ == "__main__":
    main()
