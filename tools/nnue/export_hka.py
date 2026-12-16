"""Quantise a trained King-Bucket checkpoint (tools/nnue/train_hka.py) into an int16 .nnue file.

    python tools/nnue/export_hka.py --ckpt models/hka512_v1/best.pt --out nets/nn_hka512_v1.nnue

The shared factoriser (ft_f) is merged into every bucket's weights (ft_b) before
quantising, matching the forward pass used during training.
"""

import argparse
import os
import struct

import numpy as np
import torch

MAGIC = 0x45554E4E  # "NNUE"
VERSION = 1
FEATURE_SET = 2     # 768 x 8 mirrored king buckets
BUCKETS = 8
QA = 255
QB = 64
SCALE = 400
CLIP = 1.98


def fnv1a(data: bytes) -> int:
    """32-bit FNV-1a integrity checksum appended to the .nnue binary."""
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


def quantise(state, hidden):
    # Merge shared factoriser into each bucket, flatten to [6144, hidden], clamp to +-1.98
    ft = (state["ft_b"].float() + state["ft_f"].float().unsqueeze(0))
    ft = ft.reshape(BUCKETS * 768, hidden).clamp(-CLIP, CLIP).cpu().numpy()
    ft_b = state["ft_bias"].float().cpu().numpy()
    out_w = state["out.weight"].float().cpu().numpy().reshape(-1)
    out_b = float(state["out.bias"].float().cpu().numpy().reshape(-1)[0])
    assert out_w.shape == (2 * hidden,)

    # Round float32 weights onto the int16 / int32 grid used by C++ inference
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
    print(f"wrote {args.out}: {size} bytes, hidden {hidden}, buckets {BUCKETS}, "
          f"epoch {ckpt['epoch']}, val_loss {ckpt['val_loss']:.6f}")


if __name__ == "__main__":
    main()
