"""Quantise a king-bucket checkpoint (tools/nnue/train_hka.py) and write the int16 .nnue.

    python tools/nnue/export_hka.py --ckpt models/hka512_v1/best.pt --out nets/nn_hka512_v1.nnue

Same layout as tools/nnue/export.py with feature_set 2 (768 x 8 mirrored king
buckets): the factoriser is merged into every bucket's rows before quantising,
exactly as in the training forward pass.
"""

import argparse
import os
import struct

import numpy as np
import torch

from export import MAGIC, QA, QB, SCALE, VERSION, fnv1a

FEATURE_SET = 2
BUCKETS = 8
CLIP = 1.98


def quantise(state, hidden):
    ft = (state["ft_b"].float() + state["ft_f"].float().unsqueeze(0))
    ft = ft.reshape(BUCKETS * 768, hidden).clamp(-CLIP, CLIP).cpu().numpy()
    ft_b = state["ft_bias"].float().cpu().numpy()
    out_w = state["out.weight"].float().cpu().numpy().reshape(-1)
    out_b = float(state["out.bias"].float().cpu().numpy().reshape(-1)[0])
    assert out_w.shape == (2 * hidden,)
    q_ft_w = np.clip(np.round(ft * QA), -32767, 32767).astype("<i2")
    q_ft_b = np.clip(np.round(ft_b * QA), -32767, 32767).astype("<i2")
    q_out_w = np.clip(np.round(out_w * QB), -32767, 32767).astype("<i2")
    q_out_b = np.int32(round(out_b * QA * QB))
    return q_ft_w, q_ft_b, q_out_w, q_out_b


def write_nnue(path, hidden, q):
    q_ft_w, q_ft_b, q_out_w, q_out_b = q
    payload = struct.pack("<7I", MAGIC, VERSION, FEATURE_SET, hidden, QA, QB, SCALE)
    payload += q_ft_w.tobytes() + q_ft_b.tobytes() + q_out_w.tobytes()
    payload += struct.pack("<i", int(q_out_b))
    payload += struct.pack("<I", fnv1a(payload))  # ~6 MB: a few seconds
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(payload)
    return len(payload)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ckpt", required=True)
    ap.add_argument("--out", required=True)
    args = ap.parse_args()
    out_abs = os.path.abspath(args.out)
    assert not out_abs.replace("\\", "/").endswith("nets/nn512_v1.nnue"), "refusing to overwrite option 1 net"
    ckpt = torch.load(args.ckpt, map_location="cpu")
    hidden = ckpt["hidden"]
    q = quantise(ckpt["model"], hidden)
    size = write_nnue(args.out, hidden, q)
    print(f"wrote {args.out}: {size} bytes, hidden {hidden}, buckets {BUCKETS}, "
          f"epoch {ckpt['epoch']}, val_loss {ckpt['val_loss']:.6f}")
    print(f"ft weight range {q[0].min()}..{q[0].max()}, out weight range "
          f"{q[2].min()}..{q[2].max()}, out bias {int(q[3])}")


if __name__ == "__main__":
    main()
