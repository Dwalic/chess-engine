"""Pick balanced early-middlegame positions from a convert_lichess record file as an
EPD opening book for cutechess (each opening is then played with both colours).

Keeps positions with |Stockfish cp| <= --max-cp and at least --min-pieces pieces.
Castling rights are restored when king and rook still stand on their start squares
(the records do not store them).

    python tools/nnue/make_openings.py --data data/processed/nn512_v1/train50m.bin \
        --out matches/openings_lichess_balanced.epd --count 500
"""

import argparse

import numpy as np

RECORD = np.dtype([("f", "<u2", (32,)), ("score", "<i2"), ("stm", "u1"),
                   ("pc", "u1"), ("depth", "u1"), ("flags", "u1"), ("bm", "<u2")])
PIECES = "PNBRQK"


def to_fen(feats, stm):
    board = [None] * 64
    for f in feats:
        if f == 0xFFFF:
            continue
        colour, rest = divmod(int(f), 384)
        ptype, sq = divmod(rest, 64)
        board[sq] = PIECES[ptype] if colour == 0 else PIECES[ptype].lower()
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
    castle = ""
    if board[4] == "K":
        castle += "K" if board[7] == "R" else ""
        castle += "Q" if board[0] == "R" else ""
    if board[60] == "k":
        castle += "k" if board[63] == "r" else ""
        castle += "q" if board[56] == "r" else ""
    return "/".join(rows) + (" w " if stm == 0 else " b ") + (castle or "-") + " -"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--data", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--count", type=int, default=500)
    ap.add_argument("--max-cp", type=int, default=40)
    ap.add_argument("--min-pieces", type=int, default=28)
    ap.add_argument("--seed", type=int, default=11)
    args = ap.parse_args()

    data = np.memmap(args.data, dtype=RECORD, mode="r")
    head = data[:5_000_000]
    ok = np.nonzero((np.abs(head["score"]) <= args.max_cp) & (head["pc"] >= args.min_pieces))[0]
    rng = np.random.default_rng(args.seed)
    pick = rng.choice(ok, size=min(args.count, len(ok)), replace=False)
    with open(args.out, "w") as fh:
        for r in head[np.sort(pick)]:
            fh.write(to_fen(r["f"], int(r["stm"])) + "\n")
    print(f"{len(ok):,} candidates, wrote {len(pick)} openings to {args.out}")


if __name__ == "__main__":
    main()
