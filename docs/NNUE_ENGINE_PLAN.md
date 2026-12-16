# Two-Week Plan: Alpha-Beta Search + NNUE Evaluation

> **Note (branch `chess-engine-v2`):** this is the original plan, written
> before the work, and it is kept as a plan. The code on v2 differs from it in
> several places. NNUE inference uses plain scalar loops that the compiler
> auto-vectorises at `-O3`: there are no hand-written SIMD intrinsics, and a
> king-bucket net rebuilds a perspective from scratch (no refresh cache) when
> its own king changes bucket or mirror side. The v2 search has only
> alpha-beta with a full window (no PVS or aspiration windows), quiescence,
> the transposition table, repetition detection, MVV-LVA ordering, killer
> moves, null-move pruning and a simple late move reduction; there is no
> history heuristic, check extension or futility-style pruning. For what was
> actually built, see [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md)
> (section "Differences between `docs/NNUE_ENGINE_PLAN.md` and the code"),
> [04_evaluation.md](04_evaluation.md) and [03_search.md](03_search.md).

Goal: turn the existing rules engine into a playing engine in the style of
Stockfish. It searches with negamax and alpha-beta pruning, and it evaluates
positions with an **NNUE** (Efficiently Updatable Neural Network) trained on
Stockfish evaluations from the Lichess database.

The plan aims for a **working, measurable engine by the end of week 1** and
spends week 2 on making it stronger, running experiments, and producing
material for the presentation. Every stage has a fallback so the project
cannot end with nothing that plays.

---

## 1. What we are building

```
                 ┌──────────────────────────── training (Python, GPU) ───────────────────────────┐
lichess_db_eval  │  convert (C++)        dataset (.bin)        PyTorch trainer        export      │
 .jsonl.zst ─────┼─► filter + label ───► 72-byte records ───► 768→256x2→1 net ───► quantised .nnue│
                 └──────────────────────────────────────────────────────────────────────────────┘
                                                                                        │
                 ┌──────────────────────────── engine (C++) ──────────────────────────┐ │
  GUI / UCI ────►│ iterative deepening → alpha-beta (PVS) → quiescence → NNUE eval ◄──┼─┘
                 │      TT · move ordering · null move · LMR       incremental accumulators │
                 └────────────────────────────────────────────────────────────────────┘
```

Three tracks can run in parallel (assign owners):

| Track | Owner | Scope |
|---|---|---|
| **A. Search** | _tbd_ | Fast make/unmake, search, transposition table, UCI, time management |
| **B. Data + training** | _tbd_ | Converter, dataset, PyTorch trainer, experiments |
| **C. NNUE inference + integration** | _tbd_ | Quantised network in C++, incremental updates, GUI integration, benchmarks |

---

## 2. The dataset: Lichess evaluation database

File: `data/raw/lichess_db_eval.jsonl.zst` (22.5 GB compressed).

### 2.1 Format (verified from the first lines of our copy)

One JSON object per line, one line per unique position:

```json
{"fen": "7r/1p3k2/p1bPR3/5p2/2B2P1p/8/PP4P1/3K4 b - -",
 "evals": [
   {"pvs": [{"cp": 69,   "line": "f7g7 e6e2 h8d8 ..."},
            {"cp": 163,  "line": "h8d8 d1e1 ..."}],
    "knodes": 4189972, "depth": 46}
 ]}
```

- `fen` has only **4 fields** (no halfmove or fullmove counters). Append ` 0 1` before
  passing it to `Position::fromFEN`.
- `evals` holds one entry per Stockfish analysis of that position, at different depths and
  MultiPV settings.
- `pvs` is sorted best-first. Each entry has either `cp` (centipawns) or `mate` (moves to
  mate, where a negative value means Black mates).
- **Scores are from White's point of view**, not the side to move. The network needs scores
  from the side to move, so negate them when Black is to move.

### 2.2 Measured statistics

These come from the first 300k lines, plus a line count of the first 1 GB of compressed data.

| Statistic | Value | Consequence |
|---|---|---|
| Estimated positions in the file | **≈ 310 million** (13.8M per compressed GB) | Far more than we need; we sample. |
| Uncompressed size | ≈ 120 GB | Stream it and never decompress it to disk. |
| Evals per position | mean 1.8, max 7 | Pick one eval per position (see 2.3). |
| Best depth | median 30, p10 20, p90 99 | Labels are deep and high quality. |
| Best depth < 20 | 9.1 % | Drop these (cheap quality filter). |
| Best line is a **mate** score | **19.1 %** | Must be handled explicitly (see 2.3). |
| Best move is a **capture** | **22.6 %** | Not "quiet" (see 2.4). |
| Positions with 4–7 pieces | 15 % | Heavy on endgames; consider down-sampling. |
| cp spread (White's view, non-mate) | p5 −408, median +14, p95 +628 | Clamp extreme values. |
| Python `json` throughput | ~16k lines/s | Too slow for 310M lines, so the converter is C++. |

### 2.3 Labelling rule

Our idea is right: **for each position, use the evaluation with the greatest `depth`**,
breaking ties by the larger `knodes`. From that eval, take `pvs[0]`, the best line.

| Best line | Stored score (side to move's view) |
|---|---|
| `cp: x` | `x` if White to move, `−x` if Black, clamped to ±10000 |
| `mate: n` | `±(32000 − |n|)`, positive if the side to move is mating |

The converter stores the raw information. The trainer decides how to turn scores into
targets, so we can try alternatives without re-converting:

- **Default:** clamp to ±3000 cp, then target = `sigmoid(score / 400)`. A mate becomes ±3000,
  which is a target of about 0.9994. That is effectively "winning", without huge gradients.
- **Experiment:** drop mate positions entirely, or cap them at around 5 % of the training set.

### 2.4 Filtering: train on quiet positions

A static evaluation should judge positions where nothing is hanging. Tactics are the job of
the search, specifically quiescence search. Stockfish's own trainer, `nnue-pytorch`, skips
non-quiet positions for this reason. We can do the same, because the data gives us the best
move. The converter computes flags, and the trainer filters on them:

| Flag | How it is computed | Default |
|---|---|---|
| `in_check` | Side to move is in check | **skip** |
| `best_capture` | First move of `pvs[0]` captures (including en passant) | **skip** |
| `best_promotion` | First move of `pvs[0]` promotes | **skip** |
| `depth` | Best depth | **skip if < 20** |
| invalid FEN | Rejected by our validated `Position::fromFEN` | **skip, and count it** |

We expect roughly two thirds of the positions to survive, which still leaves about 200M,
far more than we need. We train on a **random sample of 20–100M positions** and hold out
**1 % for validation**. Sample across the whole file rather than taking the first N lines,
because file order may correlate with when positions were added.

### 2.5 Binary training format (72 bytes per position)

```
struct Record {                // little-endian, packed
    uint16 features[32];       // White-perspective feature indices (§3.1); 0xFFFF = empty slot
    int16  score;              // side-to-move POV, see §2.3
    uint8  stm;                // 0 = White to move, 1 = Black
    uint8  piece_count;
    uint8  depth;              // min(depth, 255)
    uint8  flags;              // bit0 in_check, bit1 best_capture, bit2 best_promotion
    uint16 best_move;          // from | to << 6 | promo << 12  (kept for future policy experiments)
};                             // 64 + 2 + 1 + 1 + 1 + 1 + 2 = 72 bytes
```

- The full conversion takes about 310M × 72 B ≈ 22 GB on disk (we have 121 GB free), in
  `data/processed/` (already git-ignored).
- 50M positions are 3.6 GB, which **fits entirely in the RTX 4060's 8 GB of VRAM**. The
  trainer can then sample batches on the GPU with no data loader at all.
- Only White-perspective indices are stored. The Black perspective is pure arithmetic (§3.1),
  so no chess logic is needed in Python.

### 2.6 Converter (`tools/convert_lichess.cpp`, C++)

- Read decompressed lines from stdin:
  `zstd -dc data/raw/lichess_db_eval.jsonl.zst | build/convert_lichess data/processed/all.bin`
- **Run the pipe in Git Bash or `cmd.exe`, not Windows PowerShell 5.1.** PowerShell
  re-encodes text piped between native programs, which is very slow.
- Parse JSON with **simdjson** (single header, via CMake `FetchContent`). A simple hand
  scanner also works, because the format is fixed.
- Reuse `chess::Position::fromFEN` for validation and `chess::parseUciMove` for the
  best-move flags. That way the converter, the GUI and the engine share one tested
  implementation of the rules.
- Print a summary at the end: how many positions were read, rejected, and flagged in each
  category, plus the depth histogram. Copy it into the report.
- Expected runtime: limited by decompression, roughly 10–20 minutes for the whole file on
  the 7600X.

---

## 3. The network

### 3.1 Architecture (main deliverable): `(768 → 256) × 2 → 1`, SCReLU

**Input features.** 768 = 2 colours × 6 piece types × 64 squares, computed separately
**from each side's perspective**. For perspective `P` (the side whose view we compute):

```
rel_colour = (piece colour == P) ? 0 : 1          // "mine" / "theirs"
rel_square = (P == WHITE) ? square : square ^ 56  // flip ranks for Black
index      = rel_colour * 384 + type * 64 + rel_square      // type: P N B R Q K = 0..5
```

We only store the White-perspective index `w`. The Black-perspective index of the same
piece is `((w ^ 56) + 384) % 768`. This was checked exhaustively for all 768 features.

**Feature transformer.** One weight matrix `W[768][256]` and a bias `b[256]`, **shared by
both perspectives**:

```
acc_white = b + Σ W[w_i]          over the pieces on the board (at most 32 rows)
acc_black = b + Σ W[black(w_i)]
```

**Output.** Put the side to move's accumulator first:

```
x   = concat(acc_stm, acc_nstm)           // 512 values
y   = clamp(x, 0, 1)²                      // SCReLU
out = dot(y, v) + c                        // v: 512 weights, c: scalar
eval_cp = out * 400
```

This is about 197k parameters, and the quantised file is about 400 KB.

**Why this design, rather than the HalfKP layout in the README:**

| | `768 → 256×2 → 1` (recommended) | HalfKP `40960 → 256×2 → 32 → 32 → 1` (Stockfish 12) |
|---|---|---|
| Parameters | ~0.2 M | ~10.5 M |
| Data needed | Tens of millions of positions is plenty | Hundreds of millions to train well |
| Accumulator refresh | Never (only incremental updates) | Every king move |
| Training time on a 4060 | Minutes to an hour | Many hours to days |
| Inference code | One output layer | Three layers, int8 matmuls |
| Is it NNUE? | **Yes**: sparse inputs, incremental accumulator, quantised integers | Yes |

What makes a network NNUE is the **efficiently updatable accumulator**: a move changes only
2–4 input features, so the first layer is updated with a few vector additions instead of
being recomputed. Our design has that property completely. HalfKP only adds king-relative
inputs, which become a stretch goal (§3.6). The README's "Proposed architecture" section
should be updated once this design is confirmed.

### 3.2 Training (PyTorch, `training/`)

```python
class NNUE(nn.Module):
    def __init__(self, hidden=256):
        super().__init__()
        # Sum of rows = the accumulator. Index 768 is padding for empty slots.
        self.ft = nn.EmbeddingBag(769, hidden, mode="sum", padding_idx=768)
        self.ft_bias = nn.Parameter(torch.zeros(hidden))
        self.out = nn.Linear(2 * hidden, 1)

    def forward(self, f_stm, f_nstm):          # [batch, 32] int64 feature indices
        a = self.ft(f_stm) + self.ft_bias
        b = self.ft(f_nstm) + self.ft_bias
        x = torch.cat([a, b], dim=1).clamp(0, 1).pow(2)   # SCReLU
        return self.out(x).squeeze(1)                      # in units of 400 cp

# Batch preparation, all on the GPU:
#   w      = record features (0xFFFF -> 768)
#   b      = where(w == 768, 768, ((w ^ 56) + 384) % 768)
#   f_stm  = where(stm == 0, w, b);  f_nstm = where(stm == 0, b, w)

# Loss: mean squared error in win-probability space.
pred   = torch.sigmoid(model(f_stm, f_nstm))
target = torch.sigmoid(score.clamp(-3000, 3000) / 400)
loss   = ((pred - target) ** 2).mean()
```

Hyper-parameters to start from:

| Setting | Value |
|---|---|
| Batch size | 16384 |
| Optimiser | AdamW, lr 1e-3, cosine decay to 1e-5 |
| Epochs | 20–40 over 20–50M positions (measure an epoch on day 3, then decide) |
| Weight clipping | Clamp all weights to **±1.98** after every step, so quantised values fit in int16 (§3.3) |
| Validation | 1 % hold-out; also log the cp mean absolute error on positions with \|score\| < 500 |
| Checkpoints | Every epoch, as `.pt` plus exported `.nnue` |

Environment: Python 3.13 is already installed. Create `.venv`, install **PyTorch with
CUDA** using the selector on pytorch.org, plus `numpy`, `tqdm` and `matplotlib`. Confirm
that `torch.cuda.is_available()` returns true on day 1.

### 3.3 Quantisation and export (`training/export.py`)

| Tensor | Quantisation | Type |
|---|---|---|
| Feature weights `W`, bias `b` | × QA (QA = 255) | int16 |
| Output weights `v` | × QB (QB = 64) | int16 |
| Output bias `c` | × QA·QB | int32 |

File layout: magic number and version, hidden size, then the arrays in the order above,
little-endian. Embed the final network in the executable as an `RCDATA` resource, the same
way the piece images are embedded.

Integer inference, done identically for the side to move (`v[0..255]`) and the other side
(`v[256..511]`):

```
sum = 0
for i: x = clamp(acc[i], 0, QA); sum += (x * v_q[i]) * x   // x*v_q fits in int16 thanks to the ±1.98 clip
eval_cp = (sum / QA + c_q) * 400 / (QA * QB)
```

Accumulators stay within int16: 32 features × 1.98 × 255 is about 16k. The final sum can,
in theory, overflow int32 in the worst case, so the reference implementation should
assert in debug builds or accumulate in int64.

### 3.4 Incremental updates in the engine (`nnue/`)

- Keep a stack of accumulators, one `{white[256], black[256]}` pair per search ply. On
  make-move, copy the parent entry and apply the changes. On unmake, pop the stack.
- Changes per move type:

| Move | Features removed | Features added |
|---|---|---|
| Quiet move | (piece, from) | (piece, to) |
| Capture | (piece, from), (captured, to) | (piece, to) |
| En passant | (pawn, from), (enemy pawn, its square) | (pawn, to) |
| Promotion | (pawn, from), plus the captured piece if any | (promoted piece, to) |
| Castling | (king, from), (rook, from) | (king, to), (rook, to) |

- A 768-feature network **never needs a full refresh**. That is a big simplification
  compared with king-bucketed networks.
- Compile with `-O3 -march=native`. Plain loops over int16 arrays auto-vectorise to AVX2,
  and the Ryzen 7600X (Zen 4) also has AVX-512. Hand-written intrinsics are a stretch goal.

### 3.5 Correctness tests for the network (mandatory, cheap)

1. **Features:** C++ and Python produce identical feature lists for 1,000 FENs taken from
   the dataset.
2. **Quantisation:** C++ integer evaluation is within ±5 cp of PyTorch floating-point
   evaluation on 1,000 FENs.
3. **Incremental = full:** play random legal games and, after every make and unmake,
   assert that the incrementally updated accumulator equals one recomputed from scratch.
4. **Symmetry:** `eval(pos) == eval(colour-flipped, mirrored pos)`. This holds by
   construction; if it fails, the indexing is wrong.

### 3.6 Stretch goals for the network (only after everything else works)

- **King buckets (HalfKA-lite):** use 4–8 input buckets chosen by the own king's square,
  mirrored horizontally. This needs a refresh on bucket changes. It is the closest step
  towards Stockfish's real input features.

  **Implemented as option 2 (`nets/nn_hka512_v1.nnue`, feature set 2):** 8 buckets of the
  own king's square (rank-flipped for Black), mirrored so the king is always on files a–d.
  Bucket layout (relative rank 1: a/h = 0, b/g = 1, c/f = 2, d/e = 3; rank 2: a,b,g,h = 4,
  c–f = 5; ranks 3–4 = 6; ranks 5–8 = 7). Inputs = 768 × 8 = 6144 → 512 × 2 → SCReLU → 1,
  same quantisation as option 1. In the engine each perspective is updated lazily on its
  own; a king move that changes its own (bucket, mirror) key rebuilds that perspective
  with a full refresh (feature bias plus one weight row per piece on the board). Option 1
  nets still load (key is always 0). Training: `tools/nnue/train_hka.py` (factoriser:
  shared 768-row weights added to every bucket, merged at export, positions packed 35 B
  each on the GPU) and `tools/nnue/export_hka.py`; data streamed with the same converter
  pipe (`zstd -dc … | convert_lichess all.bin 0.6 7`). Test: ctest `chess_nnue_hka`
  against the committed reference file `tools/nnue/test_positions_hka.txt`.
- **Hidden layers:** `512 → 16 → 32 → 1`, like Stockfish, with a speed versus strength
  comparison.
- **Ablations** (§6): hidden size 128 vs 256 vs 512, data size 5M vs 20M vs 50M,
  filtering on vs off, and mates kept vs dropped.

---

## 4. The search (`search/`)

### 4.1 Prerequisites: making the board fast

The current `Position` is correct; perft matches the reference counts on all standard
positions. It is built for safety, though: it copies on every move, validates and throws
inside `makeMove`, scans 64 squares to find the king, and allocates `std::vector`s. For
search, add a fast path and **keep perft as the regression oracle**:

- `makeMoveUnchecked()`: no validation, fills an `Undo` record, keeps an incremental
  **Zobrist hash**, and tracks both king squares.
- A fixed-size `MoveList` (an array of 256) instead of `std::vector`.
- In search, generate **pseudo-legal** moves and reject a move only after making it, if
  the mover's king is attacked. Do not call `generateLegalMoves` per node.
- A captures-only generator for quiescence search.
- After each change, perft at depth 4–6 must still match (`tests/perft.cpp`).

A full bitboard rewrite is **not required**. With NNUE, evaluation and search quality
dominate. Bitboards are a week-2 stretch goal if a teammate finishes early.

### 4.2 Search features, in the order we add them

| # | Feature | Why |
|---|---|---|
| 1 | Negamax with alpha-beta, iterative deepening, best move from the last completed depth | Core |
| 2 | Quiescence search (stand-pat, captures and promotions), MVV-LVA ordering | Removes the horizon effect; the network was trained on quiet positions |
| 3 | Transposition table (Zobrist key, depth, score, bound, best move), mate scores adjusted by ply | Big speed-up; supplies the TT move for ordering |
| 4 | Move ordering: TT move → good captures (MVV-LVA) → 2 killer moves per ply → history heuristic | Alpha-beta works best when the best move is searched first |
| 5 | Check extension; draw detection (repetition using the Zobrist history, fifty-move rule) | Correctness in real games |
| 6 | Principal variation search and aspiration windows | Standard and cheap |
| 7 | Null-move pruning (R = 2–3; not in check, not in pawn-only endgames) | Large gain |
| 8 | Late move reductions (reduce late quiet moves, re-search on fail-high) | Large gain |
| 9 | *(stretch)* Reverse futility pruning, futility pruning, static exchange evaluation (SEE) | Extra strength |

**Evaluation baseline:** before the network exists, use a **PeSTO** tapered piece-square
table evaluation (well-known public values; about an hour to implement). It lets track A
work without waiting for track B, and it is the baseline the network must beat.

### 4.3 Protocols, time and tooling

- **UCI** executable `chess_uci` supporting `uci`, `isready`, `ucinewgame`,
  `position startpos|fen … moves …`, `go wtime/btime/winc/binc/movetime/depth/infinite`,
  `stop` and `quit`. It reports `info depth … score cp|mate … nodes … nps … pv …`. Run the
  search on a worker thread so that `stop` works.
- **Time management:** start with `budget = remaining / 25 + increment × 0.75`, with a hard
  limit and a time check every 2,048 nodes.
- **`bench` command:** search a fixed set of about 30 positions to a fixed depth and print
  total nodes and nodes per second. A change in the node count means search behaviour
  changed; nodes per second tracks speed.
- **Matches:** use `cutechess-cli` with a standard opening book (for example from the
  `official-stockfish/books` repository), 10+0.1 s games, and both colours per opening. For
  an absolute rating, play Stockfish with `UCI_LimitStrength` at a few `UCI_Elo` levels.

### 4.4 GUI integration

- Add a "Play vs engine" mode (engine plays White, Black or neither) and a think-time
  setting. Run the search on a worker thread and post the best move back with a
  window message.
- Add an **evaluation bar** beside the board showing the current NNUE evaluation. It is a
  good visual for the presentation.

---

## 5. Repository layout (additions)

```
engine/            existing rules (Position, MoveGenerator, Game) + fast make/unmake, Zobrist
search/            include/search/*.hpp, src/{search,tt,movepick,timeman,hce}.cpp
nnue/              include/nnue/{features,network,accumulator}.hpp, src/network.cpp
uci/               main.cpp  → target chess_uci
tools/             convert_lichess.cpp → target convert_lichess
training/          dataset.py, model.py, train.py, export.py, check_quantisation.py
models/            *.nnue (git-ignored; commit or embed only the final net)
data/processed/    *.bin training data (git-ignored)
experiments/       configs + results (CSV, plots, match logs)
tests/             perft, game, notation, + nnue_tests, search_tests
docs/              this plan, report figures
```

---

## 6. Experiments for the report

The goal is to measure our claims, not assert them. Use 1,000+ games per match when time
allows, and report Elo with error bars.

| Experiment | Question it answers |
|---|---|
| Minimax vs alpha-beta vs alpha-beta with ordering: nodes to depth N | How much does pruning save? |
| Effect of each search feature (§4.2) on Elo | Which techniques matter? |
| **NNUE vs PeSTO evaluation**, same search | Is the learned evaluation better? |
| **Incremental vs full-refresh accumulator**: evaluations per second and nodes per second | Why NNUE is fast |
| Hidden size 128 / 256 / 512 | Speed versus accuracy |
| Training positions 5M / 20M / 50M | How does strength scale with data? |
| Quiet filtering on vs off; mates kept vs dropped | Do data choices matter? |
| Validation loss curves; predicted vs Stockfish cp scatter plot | Does the network fit? |
| Visualise first-layer weights per piece and square | **The network rediscovers piece-square tables** |
| Our engine vs Stockfish at `UCI_Elo` 1500 / 2000 / 2500 | Absolute strength estimate |

---

## 7. Day-by-day schedule

### Week 1: everything working end to end

| Day | Track A: search | Track B: data + training | Track C: NNUE + integration |
|---|---|---|---|
| 1 | Zobrist, `makeMoveUnchecked` with undo, `MoveList`; perft still passes | Python venv with CUDA PyTorch; converter skeleton parsing JSON and selecting the best eval | Feature indexing in C++ (`nnue/features.hpp`) + symmetry test |
| 2 | Negamax, alpha-beta, iterative deepening, PeSTO evaluation; UCI loop | Converter complete: filters, flags, 72-byte records, summary stats; full conversion run | Network file format + loader + full-refresh integer inference |
| 3 | Quiescence search, MVV-LVA, transposition table | Trainer v0 on 5M positions; loss decreases; time one epoch | Accumulator stack + incremental updates + "incremental = full" test |
| 4 | Move ordering (killers, history), check extension, repetition | Exporter + quantisation check against C++ (tests 1 and 2 of §3.5) | `cutechess-cli` + opening book + `bench` set up |
| 5 | Time management, `stop`, mate scores in the TT | **First real network** (20M positions) | **Milestone: NNUE engine plays a full game.** First match: NNUE vs PeSTO |
| 6 | PVS + aspiration windows | Train on 50M positions; tune learning-rate schedule and epochs | Profile: evaluations/s, nodes/s; fix hot spots |
| 7 | Null-move pruning | Buffer / catch-up | Buffer / catch-up |

**End of week 1:** UCI engine with alpha-beta, quiescence, TT and NNUE evaluation, plus
one measured result (NNUE vs PeSTO).

### Week 2: strength, experiments, presentation

| Day | Track A | Track B | Track C |
|---|---|---|---|
| 8 | Late move reductions | Ablation: hidden size 128 / 256 / 512 | GUI: play vs engine (worker thread) |
| 9 | Search feature Elo ladder (§6) | Ablation: data size, filters, mates | GUI: evaluation bar, engine settings |
| 10 | *Stretch:* futility pruning / SEE | Weight visualisations, loss plots | Matches vs Stockfish `UCI_Elo` levels |
| 11 | *Stretch:* bitboards **or** help elsewhere | *Stretch:* king-bucket network | *Stretch:* AVX2 intrinsics |
| 12 | **Feature freeze.** Tests, perft, bench, clean-up | Final network chosen and embedded | Final builds, README update |
| 13 | Report and slides | Report and slides | Demo rehearsal |
| 14 | Buffer | Buffer | Buffer |

---

## 8. Risks and fallbacks

| Risk | Fallback |
|---|---|
| Converter too slow or JSON parsing awkward | Convert only the first ~30M lines with a Python + `orjson` script (already more than enough data) |
| GPU / CUDA setup problems | Train on CPU with 5–10M positions and hidden size 128: slower, but works |
| Network weaker than PeSTO | Check §3.5 tests first (usually indexing or perspective bugs), then the label sign (White vs side-to-move POV), then train longer or on more data |
| Search bugs (wrong mate scores, illegal moves) | `bench` node signature, perft, and matches with `cutechess-cli`'s illegal-move detection |
| Running out of time | Week-1 milestone is already a complete result; week-2 items are ordered by value |

---

## 9. Presentation story

1. **Rules engine:** correctness proven by perft against the published reference counts.
2. **Search:** minimax → alpha-beta → ordering and pruning, showing node counts and an Elo
   ladder.
3. **Data:** 310M Stockfish-evaluated Lichess positions, labelled with the deepest eval and
   filtered to quiet positions.
4. **NNUE:** perspective network, efficiently updatable accumulator, integer quantisation.
   Show the incremental vs full-refresh speed-up and the learned piece-square tables.
5. **Result:** NNUE vs handcrafted evaluation, and the estimated Elo against Stockfish's
   strength-limited levels.
6. **Live demo** in the GUI: play the engine, with the evaluation bar visible.

Background worth one slide: NNUE was introduced by Yu Nasu (2018) for computer shogi.
Stockfish adopted it in version 12 (2020) and later removed its handcrafted evaluation
entirely.
