"""Write reference positions for the C++ quantisation test (tests/nnue_tests.cpp).

For a random sample of dataset positions (plus a few fixed FENs) it writes
    fen | PyTorch float eval (cp) | Python emulation of the C++ integer eval (cp)
and prints how far the integer eval is from the float one.

    python tools/nnue/check_quant.py --ckpt models/nn512_v1/best.pt \
        --nnue nets/nn512_v1.nnue --data data/processed/nn512_v1/all.bin \
        --out tools/nnue/test_positions.txt --count 1000
"""

import argparse
import struct

import numpy as np
import torch

from train import NNUE, RECORD, perspective_indices

QA, QB, SCALE = 255, 64, 400
PIECES = "PNBRQK"
FIXED = [
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
    "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1",
    "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "4k3/8/8/8/8/8/8/4K2Q w - - 0 1",
    "4k3/8/8/8/8/8/8/4K2Q b - - 0 1",
]


def read_nnue(path):
    raw = open(path, "rb").read()
    hdr = struct.unpack_from("<7I", raw, 0)
    hidden = hdr[3]
    off = 28
    ft_w = np.frombuffer(raw, "<i2", 768 * hidden, off).reshape(768, hidden).astype(np.int64)
    off += 768 * hidden * 2
    ft_b = np.frombuffer(raw, "<i2", hidden, off).astype(np.int64)
    off += hidden * 2
    out_w = np.frombuffer(raw, "<i2", 2 * hidden, off).astype(np.int64)
    off += 4 * hidden
    out_b = struct.unpack_from("<i", raw, off)[0]
    return hidden, ft_w, ft_b, out_w, out_b


def trunc_div(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b > 0) else -q


def int_eval(net, white_feats, stm):
    hidden, ft_w, ft_b, out_w, out_b = net
    w = [f for f in white_feats if f != 0xFFFF]
    b = [((f ^ 56) + 384) % 768 for f in w]
    acc = {0: ft_b + ft_w[w].sum(0), 1: ft_b + ft_w[b].sum(0)}
    assert all(np.abs(a).max() < 32768 for a in acc.values())
    total = 0
    for side, persp in enumerate((stm, stm ^ 1)):
        x = np.clip(acc[persp], 0, QA)
        total += int(((x * out_w[side * hidden:(side + 1) * hidden]) * x).sum())
    output = trunc_div(total, QA) + out_b
    return trunc_div(output * SCALE, QA * QB)


def fen_to_feats(fen):
    board, side = fen.split()[:2]
    feats, rank, file = [], 7, 0
    for ch in board:
        if ch == "/":
            rank, file = rank - 1, 0
        elif ch.isdigit():
            file += int(ch)
        else:
            colour = 0 if ch.isupper() else 1
            sq = rank * 8 + file
            feats.append(colour * 384 + PIECES.index(ch.upper()) * 64 + sq)
            file += 1
    feats = sorted(feats, key=lambda f: f % 64)
    return feats + [0xFFFF] * (32 - len(feats)), 0 if side == "w" else 1


def feats_to_fen(feats, stm):
    board = [None] * 64
    for f in feats:
        if f == 0xFFFF:
            continue
        colour, rest = divmod(int(f), 384)
        ptype, sq = divmod(rest, 64)
        ch = PIECES[ptype]
        board[sq] = ch if colour == 0 else ch.lower()
    rows = []
    for rank in range(7, -1, -1):
        row, empty = "", 0
        for file in range(8):
            p = board[rank * 8 + file]
            if p is None:
                empty += 1
            else:
                row += (str(empty) if empty else "") + p
                empty = 0
        rows.append(row + (str(empty) if empty else ""))
    return "/".join(rows) + (" w" if stm == 0 else " b") + " - - 0 1"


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
    model = NNUE(ckpt["hidden"])
    model.load_state_dict(ckpt["model"])
    model.eval()
    net = read_nnue(args.nnue)

    data = np.memmap(args.data, dtype=RECORD, mode="r")
    rng = np.random.default_rng(args.seed)
    pick = np.sort(rng.choice(data.shape[0], size=args.count, replace=False))
    positions = [fen_to_feats(f) for f in FIXED]
    positions += [(list(map(int, r["f"])), int(r["stm"])) for r in data[pick]]

    feats = torch.tensor([p[0] for p in positions], dtype=torch.int32).to(torch.int16)
    stm = torch.tensor([p[1] for p in positions], dtype=torch.uint8)
    with torch.no_grad():
        f_stm, f_nstm = perspective_indices(feats, stm)
        float_cp = (model(f_stm, f_nstm) * SCALE).numpy()

    diffs = []
    with open(args.out, "w") as fh:
        fh.write("# fen | pytorch float cp | python integer emulation cp\n")
        for (f, s), fc in zip(positions, float_cp):
            q = int_eval(net, f, s)
            diffs.append(abs(q - float(fc)))
            fh.write(f"{feats_to_fen(f, s)} | {fc:.3f} | {q}\n")
    diffs = np.array(diffs)
    print(f"{len(diffs)} positions: |int - float| mean {diffs.mean():.2f} cp, "
          f"max {diffs.max():.2f} cp, within 5 cp {(diffs <= 5).sum()}/{len(diffs)}")
    for fen, fc in zip(FIXED, float_cp[:len(FIXED)]):
        print(f"  {fc:8.1f} cp  {fen}")


if __name__ == "__main__":
    main()
