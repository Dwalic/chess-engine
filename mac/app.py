#!/usr/bin/env python3
"""Mac front end for the King-Bucket NNUE chess engine.

The Windows app (engine_ui/) is Win32 + GDI+, so on macOS this small local web
app plays the same role: it runs the natively built basic_search as a UCI
engine and shows the board in the browser. Same piece set, same engine, same
nets, same move classifier (via the engine's MoveClassifiers option).

Run:  ./venv/bin/python app.py   (opens http://127.0.0.1:8777)
"""
import json
import os
import queue
import subprocess
import sys
import threading
import time
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import chess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ENGINE = os.path.join(HERE, "build", "basic_search")
PIECES = os.path.join(ROOT, "engine_ui", "assets", "pieces")
NETS = {
    "hka": os.path.join(ROOT, "nets", "nn_hka512_v1.nnue"),
    "v1": os.path.join(ROOT, "nets", "nn512_v1.nnue"),
    "psq": "",
}
NET_LABEL = {"hka": "King-Bucket NNUE", "v1": "NNUE v1", "psq": "Piece-square"}
PORT = int(os.environ.get("CHESS_PORT", "8777"))


class Engine:
    """One basic_search process spoken to over UCI."""

    def __init__(self, classify=False):
        self.p = subprocess.Popen([ENGINE], cwd=ROOT, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, text=True, bufsize=1)
        self.lines = queue.Queue()
        threading.Thread(target=self._reader, daemon=True).start()
        self.send("uci")
        self.wait_for("uciok")
        if classify:
            self.send("setoption name MoveClassifiers value true")

    def _reader(self):
        for line in self.p.stdout:
            self.lines.put(line.rstrip("\n"))
        self.lines.put(None)

    def send(self, cmd):
        self.p.stdin.write(cmd + "\n")
        self.p.stdin.flush()

    def wait_for(self, prefix, on_line=None, timeout=120):
        end = time.time() + timeout
        while time.time() < end:
            try:
                line = self.lines.get(timeout=0.5)
            except queue.Empty:
                continue
            if line is None:
                raise RuntimeError("engine exited")
            if on_line:
                on_line(line)
            if line.startswith(prefix):
                return line
        raise TimeoutError(prefix)

    def ready(self):
        self.send("isready")
        self.wait_for("readyok")

    def set_net(self, key):
        path = NETS[key]
        self.send("setoption name EvalFile value " + (path if path else "<empty>"))
        self.send("ucinewgame")  # drop TT entries scored by the previous evaluator
        self.ready()

    def quit(self):
        try:
            self.send("quit")
        except Exception:
            pass


class App:
    def __init__(self):
        self.lock = threading.RLock()
        self.board = chess.Board()
        self.labels = {}          # ply index -> {"cls":..., "best":...}
        self.opening = ""
        self.opponent = "black"   # engine plays: "none" | "white" | "black"
        self.think_ms = 1000
        self.classify = False
        self.variety = 0
        self.net = "hka"
        self.flipped = False
        self.info = {}
        self.thinking = False
        self.gen = 0              # bumps on new game / undo so stale results are dropped
        self.engine = Engine()
        self.engine_net = None
        self.cls_engine = None
        self.cls_queue = queue.Queue()
        threading.Thread(target=self._classifier_loop, daemon=True).start()

    # ---------- engine opponent ----------
    def engine_to_move(self):
        if self.board.is_game_over(claim_draw=True):
            return False
        side = "white" if self.board.turn == chess.WHITE else "black"
        return self.opponent == side

    def maybe_start_engine(self):
        with self.lock:
            if self.thinking or not self.engine_to_move():
                return
            self.thinking = True
            self.info = {}
            gen = self.gen
            moves = " ".join(m.uci() for m in self.board.move_stack)
            ms = self.think_ms
        threading.Thread(target=self._think, args=(gen, moves, ms), daemon=True).start()

    def _think(self, gen, moves, ms):
        def on_line(line):
            if line.startswith("info") and " depth " in line:
                t = line.split()
                d = {}
                for key in ("depth", "nodes", "nps"):
                    if key in t:
                        d[key] = int(t[t.index(key) + 1])
                if "score" in t:
                    i = t.index("score")
                    d["kind"], d["value"] = t[i + 1], int(t[i + 2])
                if "pv" in t:
                    d["pv"] = t[t.index("pv") + 1:t.index("pv") + 6]
                with self.lock:
                    if gen == self.gen:
                        stm_white = len(moves.split()) % 2 == 0 if moves else True
                        if "value" in d and not stm_white:
                            d["value"] = -d["value"]   # store from White's view
                        self.info.update(d)
        try:
            with self.lock:
                net, variety = self.net, self.variety
            if self.engine_net != net:
                self.engine.set_net(net)
                self.engine_net = net
            self.engine.send(f"setoption name MoveVarietyCp value {variety}")
            self.engine.send("position startpos" + (" moves " + moves if moves else ""))
            self.engine.send(f"go movetime {ms}")
            best = self.engine.wait_for("bestmove", on_line=on_line, timeout=ms / 1000 + 60)
        except Exception as e:  # engine died: restart it
            print("engine error:", e, file=sys.stderr)
            with self.lock:
                self.thinking = False
                self.engine = Engine()
                self.engine_net = None
            self.maybe_start_engine()
            return
        mv = best.split()[1] if len(best.split()) > 1 else "(none)"
        with self.lock:
            self.thinking = False
            if gen != self.gen or mv == "(none)":
                stale = True
            else:
                stale = False
        if stale:
            self.maybe_start_engine()
            return
        with self.lock:
            move = chess.Move.from_uci(mv)
            if move in self.board.legal_moves:
                self.board.push(move)
        self.maybe_start_engine()

    # ---------- classifier (separate process so it never blocks play) ----------
    def _classifier_loop(self):
        while True:
            gen, ply, moves, net = self.cls_queue.get()
            try:
                if self.cls_engine is None:
                    self.cls_engine = Engine(classify=True)
                    self.cls_net = None
                if self.cls_net != net:
                    self.cls_engine.set_net(net)
                    self.cls_net = net
                self.cls_engine.send("position startpos moves " + moves)
                line = self.cls_engine.wait_for("info string classify", timeout=300)
                self.cls_engine.ready()
            except Exception as e:
                print("classifier error:", e, file=sys.stderr)
                self.cls_engine = None
                continue
            t = line.split()
            cls = t[t.index("class") + 1] if "class" in t else "none"
            best = t[t.index("bestmove") + 1] if "bestmove" in t else None
            opening = line.split(" opening ", 1)[1] if " opening " in line else ""
            with self.lock:
                if gen == self.gen:
                    self.labels[ply] = {"cls": cls, "best": best}
                    if opening:
                        self.opening = opening

    # ---------- actions ----------
    def play(self, uci):
        with self.lock:
            if self.thinking or self.engine_to_move():
                return "engine is thinking"
            try:
                move = chess.Move.from_uci(uci)
            except ValueError:
                return "bad move"
            if move not in self.board.legal_moves:
                return "illegal move"
            self.board.push(move)
            ply = len(self.board.move_stack) - 1
            if self.classify:
                self.cls_queue.put((self.gen, ply,
                                    " ".join(m.uci() for m in self.board.move_stack), self.net))
        self.maybe_start_engine()
        return None

    def new_game(self):
        with self.lock:
            self._stop()
            self.board = chess.Board()
            self.labels, self.opening, self.info = {}, "", {}
        self.maybe_start_engine()

    def undo(self):
        with self.lock:
            self._stop()
            # take back to the last position where a human is to move
            if self.board.move_stack:
                self.board.pop()
            while self.board.move_stack and self.engine_to_move():
                self.board.pop()
            n = len(self.board.move_stack)
            self.labels = {k: v for k, v in self.labels.items() if k < n}
            if n == 0:
                self.opening = ""
        self.maybe_start_engine()

    def _stop(self):
        self.gen += 1
        if self.thinking:
            self.engine.send("stop")

    def settings(self, s):
        with self.lock:
            if "opponent" in s and s["opponent"] in ("none", "white", "black"):
                self._stop()
                self.opponent = s["opponent"]
            if "think_ms" in s:
                self.think_ms = max(100, min(60000, int(s["think_ms"])))
            if "classify" in s:
                self.classify = bool(s["classify"])
            if "flipped" in s:
                self.flipped = bool(s["flipped"])
            if "variety" in s:
                self.variety = max(0, min(50, int(s["variety"])))  # engine max (MaxMoveVarietyCp)
            if "net" in s and s["net"] in NETS:
                self.net = s["net"]
        self.maybe_start_engine()

    def state(self):
        with self.lock:
            b = self.board
            sans, tmp = [], chess.Board()
            for m in b.move_stack:
                sans.append(tmp.san(m))
                tmp.push(m)
            result = None
            if b.is_game_over(claim_draw=True):
                o = b.outcome(claim_draw=True)
                why = o.termination.name.replace("_", " ").lower()
                result = {"score": o.result(), "why": why}
            last = b.move_stack[-1].uci() if b.move_stack else None
            check = chess.square_name(b.king(b.turn)) if b.is_check() else None
            legal = {}
            for m in b.legal_moves:
                legal.setdefault(chess.square_name(m.from_square), []).append(m.uci()[2:])
            return {
                "fen": b.fen(), "turn": "white" if b.turn else "black",
                "moves": sans, "last": last, "check": check, "legal": legal,
                "result": result, "labels": self.labels, "opening": self.opening,
                "opponent": self.opponent, "think_ms": self.think_ms,
                "classify": self.classify, "variety": self.variety,
                "net": self.net, "net_label": NET_LABEL[self.net],
                "flipped": self.flipped, "thinking": self.thinking, "info": self.info,
                "fullmove": b.fullmove_number,
                "captured": captured(b),
            }


def captured(b):
    start = {"p": 8, "n": 2, "b": 2, "r": 2, "q": 1}
    val = {"p": 1, "n": 3, "b": 3, "r": 5, "q": 9}
    out = {"white": [], "black": []}   # pieces captured BY that colour
    mat = {"white": 0, "black": 0}
    for sym, n in start.items():
        for color, name in ((chess.WHITE, "white"), (chess.BLACK, "black")):
            have = len(b.pieces(chess.Piece.from_symbol(sym).piece_type, color))
            mat[name] += have * val[sym]
            lost = max(0, n - have)
            taker = "black" if name == "white" else "white"
            out[taker] += [("w" if color else "b") + sym.upper()] * lost
    return {"by": out, "diff": mat["white"] - mat["black"]}


APP = None


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def _send(self, code, body, ctype="application/json"):
        data = body if isinstance(body, bytes) else body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            with open(os.path.join(HERE, "index.html"), "rb") as f:
                return self._send(200, f.read(), "text/html; charset=utf-8")
        if self.path.startswith("/pieces/"):
            name = os.path.basename(self.path)
            p = os.path.join(PIECES, name)
            if name.endswith(".png") and os.path.isfile(p):
                with open(p, "rb") as f:
                    return self._send(200, f.read(), "image/png")
        if self.path == "/api/state":
            return self._send(200, json.dumps(APP.state()))
        self._send(404, "not found", "text/plain")

    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        body = json.loads(self.rfile.read(n) or b"{}")
        err = None
        if self.path == "/api/move":
            err = APP.play(body.get("uci", ""))
        elif self.path == "/api/new":
            APP.new_game()
        elif self.path == "/api/undo":
            APP.undo()
        elif self.path == "/api/settings":
            APP.settings(body)
        else:
            return self._send(404, "{}")
        st = APP.state()
        st["error"] = err
        self._send(200, json.dumps(st))


def main():
    global APP
    if not os.path.isfile(ENGINE):
        sys.exit(f"engine not built: {ENGINE}")
    APP = App()
    srv = ThreadingHTTPServer((os.environ.get("CHESS_HOST", "127.0.0.1"), PORT), Handler)
    url = f"http://127.0.0.1:{PORT}/"
    print("chess app on", url, flush=True)
    if "--no-browser" not in sys.argv:
        threading.Timer(0.5, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        APP.engine.quit()
        if APP.cls_engine:
            APP.cls_engine.quit()


if __name__ == "__main__":
    main()
