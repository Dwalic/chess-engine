"""Randomly subsample a convert_lichess record file down to N records (keeps file order).

    python tools/nnue/subsample.py --src data/processed/nn512_v1/all.bin \
        --out data/processed/nn512_v1/train50m.bin --count 50000000
"""

import argparse

import numpy as np

RECORD_BYTES = 72


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--count", type=int, default=50_000_000)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()

    data = np.memmap(args.src, dtype=np.dtype((np.void, RECORD_BYTES)), mode="r")
    n = min(args.count, data.shape[0])
    rng = np.random.default_rng(args.seed)
    idx = np.sort(rng.choice(data.shape[0], size=n, replace=False))
    with open(args.out, "wb") as fh:
        for i in range(0, n, 2_000_000):
            fh.write(data[idx[i:i + 2_000_000]].tobytes())
    print(f"{data.shape[0]:,} -> {n:,} records ({n * RECORD_BYTES / 1e9:.2f} GB) -> {args.out}")


if __name__ == "__main__":
    main()
