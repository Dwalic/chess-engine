"""Quantise a trained checkpoint and write the int16 .nnue file read by nnue/src/nnue.cpp.

    python tools/nnue/export.py --ckpt models/nn512_v1/best.pt --out nets/nn512_v1.nnue

File layout (little-endian):
    uint32 magic 0x45554E4E ("NNUE"), version 1, feature_set 1 (plain 768),
           hidden, QA (255), QB (64), scale (400)
    int16  ft_weights[768][hidden]   x QA
    int16  ft_bias[hidden]           x QA
    int16  out_weights[2*hidden]     x QB   (side to move first)
    int32  out_bias                  x QA*QB
    uint32 FNV-1a 32 checksum of every byte before it
"""

import argparse
import os
import struct

import numpy as np
import torch

MAGIC = 0x45554E4E
VERSION = 1
FEATURE_SET = 1
QA = 255
QB = 64
SCALE = 400


def fnv1a(data: bytes) -> int:
    # Plain byte loop: well under a second for the ~800 KB file.
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def quantise(state, hidden):
    ft_w = state["ft.weight"][:768].float().cpu().numpy()          # [768, hidden]
    ft_b = state["ft_bias"].float().cpu().numpy()                   # [hidden]
    out_w = state["out.weight"].float().cpu().numpy().reshape(-1)  # [2*hidden]
    out_b = float(state["out.bias"].float().cpu().numpy().reshape(-1)[0])
    assert ft_w.shape == (768, hidden) and out_w.shape == (2 * hidden,)
    q_ft_w = np.clip(np.round(ft_w * QA), -32767, 32767).astype("<i2")
    q_ft_b = np.clip(np.round(ft_b * QA), -32767, 32767).astype("<i2")
    q_out_w = np.clip(np.round(out_w * QB), -32767, 32767).astype("<i2")
    q_out_b = np.int32(round(out_b * QA * QB))
    return q_ft_w, q_ft_b, q_out_w, q_out_b


def write_nnue(path, hidden, q):
    q_ft_w, q_ft_b, q_out_w, q_out_b = q
    payload = struct.pack("<7I", MAGIC, VERSION, FEATURE_SET, hidden, QA, QB, SCALE)
    payload += q_ft_w.tobytes() + q_ft_b.tobytes() + q_out_w.tobytes()
    payload += struct.pack("<i", int(q_out_b))
    payload += struct.pack("<I", fnv1a(payload))
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(payload)
    return len(payload)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ckpt", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    ckpt = torch.load(args.ckpt, map_location="cpu")
    hidden = ckpt["hidden"]
    q = quantise(ckpt["model"], hidden)
    size = write_nnue(args.out, hidden, q)
    print(f"wrote {args.out}: {size} bytes, hidden {hidden}, epoch {ckpt['epoch']}, "
          f"val_loss {ckpt['val_loss']:.6f}")
    print(f"ft weight range {q[0].min()}..{q[0].max()}, out weight range "
          f"{q[2].min()}..{q[2].max()}, out bias {int(q[3])}")


if __name__ == "__main__":
    main()
