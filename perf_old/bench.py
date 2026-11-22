"""NNUE / psq speed bench for basic_search (UCI).

usage: python bench.py <engine.exe> <psq|nnue> <depth> [npos] [hash]

Plays "go depth N" on the first npos FENs of tools/nnue/test_positions.txt
(ucinewgame before each), prints per-position bestmove / score / nodes and
the total nodes, time and nps, plus static evals ("eval" command).
"""
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
NET = "C:/Users/ismai/CLionProjects/chess-engine/nets/nn512_v1.nnue"


def main():
    exe, mode, depth = sys.argv[1], sys.argv[2], int(sys.argv[3])
    npos = int(sys.argv[4]) if len(sys.argv) > 4 else 12
    hash_mb = int(sys.argv[5]) if len(sys.argv) > 5 else 16
    fens = []
    for line in (ROOT / "tools/nnue/test_positions.txt").read_text().splitlines():
        if line.startswith("#") or not line.strip():
            continue
        fens.append(line.split("|")[0].strip())
        if len(fens) == npos:
            break

    p = subprocess.Popen([str(Path(exe).resolve())], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         text=True, bufsize=1)

    def send(s):
        p.stdin.write(s + "\n")
        p.stdin.flush()

    def until(prefix):
        lines = []
        while True:
            line = p.stdout.readline()
            if not line:
                raise RuntimeError("engine exited")
            line = line.strip()
            lines.append(line)
            if line.startswith(prefix):
                return lines

    send("uci")
    until("uciok")
    send(f"setoption name Hash value {hash_mb}")
    if mode == "nnue":
        send(f"setoption name EvalFile value {NET}")
    send("isready")
    out = until("readyok")
    for l in out:
        if l.startswith("info string"):
            print(l)

    tot_nodes = 0
    tot_time = 0.0
    for i, fen in enumerate(fens):
        send("ucinewgame")
        send(f"position fen {fen}")
        send("eval")
        send("isready")
        ev = [l for l in until("readyok") if "eval" in l]
        t0 = time.perf_counter()
        send(f"go depth {depth}")
        lines = until("bestmove")
        dt = time.perf_counter() - t0
        info = [l for l in lines if l.startswith("info depth")]
        last = info[-1].split() if info else []
        nodes = int(last[last.index("nodes") + 1]) if "nodes" in last else 0
        score = " ".join(last[last.index("score") + 1:last.index("score") + 3]) if "score" in last else "?"
        tot_nodes += nodes
        tot_time += dt
        print(f"{i:2d} {lines[-1]:<22} score {score:<10} nodes {nodes:>10} "
              f"time {dt:6.2f}s | {' ; '.join(ev)}")

    send("quit")
    p.wait()
    print(f"TOTAL mode={mode} depth={depth} npos={len(fens)} nodes={tot_nodes} "
          f"time={tot_time:.2f}s nps={int(tot_nodes / tot_time)}")


if __name__ == "__main__":
    main()
