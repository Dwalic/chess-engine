# 11. Tools and the NNUE Training Pipeline

This chapter explains every script and helper program in `tools/` and
`perf_old/`, and how the two NNUE networks shipped in `nets/` were produced:
from the raw Lichess evaluation database, through the C++ converter, the
PyTorch trainers and the exporters, to the `.nnue` files that the engine loads
with `setoption name EvalFile value <path>`.

How the engine *uses* a net at run time (feature indexing, accumulators,
incremental updates, SIMD, file loading) is in
[04_evaluation.md](04_evaluation.md). The opening-book generator is only
summarised here; the full story is in [08_opening_book.md](08_opening_book.md).
Words like SCReLU, QA, QB, bucket and accumulator are explained in
[13_glossary.md](13_glossary.md).

Everything below was checked against the scripts at commit `ecffeb3`. Numbers
marked *(local log)* come from log files on the owner's PC that are **not**
in git (`data/processed/*/convert.log`, `models/*/train_meta.json`,
`models/*/train_log.csv`); they describe the runs that produced the
committed nets.

---

## 1. Overview: what lives where

| Path | Language | Role |
|---|---|---|
| `tools/nnue/convert_lichess.cpp` | C++ (CMake target `convert_lichess`) | Streams the Lichess eval DB from stdin and writes 72-byte training records |
| `tools/nnue/subsample.py` | Python | Randomly picks N records from a record file |
| `tools/nnue/train.py` | Python + PyTorch (CUDA) | Trains **option 1**: 768 → 512×2 → 1 SCReLU |
| `tools/nnue/train_hka.py` | Python + PyTorch (CUDA) | Trains **option 2**: (768 × 8 king buckets) → 512×2 → 1 SCReLU |
| `tools/nnue/export.py` | Python | Quantises an option 1 checkpoint and writes the `.nnue` file |
| `tools/nnue/export_hka.py` | Python | Same for option 2 (feature set 2) |
| `tools/nnue/check_quant.py` | Python | Writes `tools/nnue/test_positions.txt` (reference evals for the C++ test) |
| `tools/nnue/check_quant_hka.py` | Python | Writes `tools/nnue/test_positions_hka.txt` |
| `tools/nnue/test_positions.txt` | data | 1,006 reference positions for `nn512_v1.nnue` (+1 header line) |
| `tools/nnue/test_positions_hka.txt` | data | 1,012 reference positions for `nn_hka512_v1.nnue` (+1 header line) |
| `tools/nnue/make_openings.py` | Python | Picks balanced positions from the training data as an EPD opening file for cutechess |
| `tools/nnue/bench_nps.sh` | Bash | Fixed-depth nodes / nps comparison of psq vs one or more nets |
| `perf_old/bench.py` | Python | Older speed bench (psq or NNUE) through UCI |
| `tools/openings/gen_openings.py` | Python | Generates `search/src/opening_book_data.inc` from the lichess openings TSVs |
| `pyproject.toml` | config | Python project metadata |

Folders that are used by the pipeline but are **git-ignored** (never
committed): `data/raw/` (the Lichess DB), `data/processed/` (training
records), `models/` (PyTorch checkpoints), `.venv/` (Python environment),
`tools/stockfish/` and `tools/cutechess/` (third-party match tools). Only the
final `.nnue` files in `nets/` are committed.

---

## 2. The big picture

```text
 data/raw/lichess_db_eval.jsonl.zst     (22.5 GB compressed, never unpacked to disk)
        │
        │  zstd -dc  (decompress into a pipe, in memory, line by line)
        ▼
 convert_lichess <out.bin> [keep] [seed] [max_lines]      (C++, reads stdin)
        │   sample lines, pick deepest eval, drop mates / checks / captures /
        │   promotions / shallow / invalid, write 72-byte records
        ▼
 data/processed/<run>/all.bin           (72 bytes per position)
        │
        │  (option 1 only) subsample.py --count 50000000  →  train50m.bin
        ▼
 train.py  /  train_hka.py              (PyTorch on the GPU, quantisation-aware)
        │   writes models/<run>/best.pt, last.pt, train_log.csv, train_meta.json
        ▼
 export.py  /  export_hka.py            (round to int16, write header + checksum)
        │
        ▼
 nets/nn512_v1.nnue  /  nets/nn_hka512_v1.nnue
        │
        │  check_quant.py / check_quant_hka.py   (PyTorch vs Python integer emulation)
        ▼
 tools/nnue/test_positions*.txt  ──►  ctest chess_nnue / chess_nnue_hka (C++ must match)
        │
        ▼
 basic_search.exe:  setoption name EvalFile value C:/.../nets/<net>.nnue
```

---

## 3. The data source: Lichess evaluation database

- **File:** `data/raw/lichess_db_eval.jsonl.zst`, 22,499,667,845 bytes
  (about 22.5 GB) on the owner's PC. It is the public Lichess database of
  Stockfish evaluations of positions (downloaded from database.lichess.org).
- **Format:** one JSON object per line, one line per unique position
  (example from `docs/NNUE_ENGINE_PLAN.md` section 2.1):

  ```json
  {"fen": "7r/1p3k2/p1bPR3/5p2/2B2P1p/8/PP4P1/3K4 b - -",
   "evals": [
     {"pvs": [{"cp": 69,   "line": "f7g7 e6e2 h8d8 ..."},
              {"cp": 163,  "line": "h8d8 d1e1 ..."}],
      "knodes": 4189972, "depth": 46}
   ]}
  ```

  - `fen` has only 4 fields (no halfmove / fullmove counters), so the converter
    appends `" 0 1"` before parsing it.
  - `evals` is a list of Stockfish analyses of that position (different depths
    and MultiPV settings). Each has `depth`, `knodes` and `pvs`.
  - `pvs` is sorted best first; each entry has either `cp` (centipawns) or
    `mate` (moves to mate) plus `line` (the PV in UCI moves).
  - **Scores are from White's point of view**, not the side to move.
- **Size:** the converter logs show **417,862,375 lines** (positions) in the
  file *(local log)*. (The plan doc estimated about 310 million from the
  first GB; the real number is higher.) Decompressed, the plan estimated
  about 120 GB; with the real line count it is likely even larger.
- **No game results** are stored in this database, so the training target is
  only the Stockfish evaluation (no win/draw/loss mixing).

### 3.1 Why it must be streamed and never decompressed

This is a hard rule from the owner, and the converter is built around it:

1. **Disk space.** Decompressed, the file is well over 100 GB of JSON text.
   Writing that to disk would fill most of the free space, for a file that is
   only read once, front to back.
2. **No benefit.** The converter only needs each line once, in order. `zstd
   -dc` decompresses into a pipe in small blocks, the converter parses each
   line and throws it away. Memory use stays small (a 16 MB read buffer),
   nothing large is written except the much smaller output (72 bytes per
   *kept* position).
3. **Speed.** Decompression is the bottleneck either way. Streaming lets
   decompression and parsing run at the same time in two processes, and
   avoids writing and re-reading 100+ GB. The real runs took 397 s (option 1)
   and 527 s (option 2) for all 417.9 million lines *(local log)*.
4. **History.** An early NNUE task was cancelled on 2026-11-21 because it was
   decompressing the database to disk; it was restarted with streaming.

The rule is repeated in the converter's header comment ("The database is
NEVER decompressed to disk. Pipe it in"), in `CMakeLists.txt` and in the
docstring of `train_hka.py`.

> **Important:** run the pipe in **Git Bash or cmd.exe, not Windows
> PowerShell 5.1**. PowerShell 5.1 re-encodes text piped between native
> programs, which is extremely slow (and can corrupt binary data).

---

## 4. Step 1: `convert_lichess` (C++)

Source: `tools/nnue/convert_lichess.cpp`. Built by CMake as
`<build>/convert_lichess.exe` (links `chess_search`, so it reuses the
engine's validated `chess::Position::fromFEN` and `search::SearchBoard`).

### 4.1 Command line

```bash
zstd -dc data/raw/lichess_db_eval.jsonl.zst | \
    ./cmake-build-docs/convert_lichess.exe <out.bin> [keep=0.32] [seed=1] [max_lines=0]
```

| Argument | Default | Meaning |
|---|---|---|
| `out.bin` | required | Output file (overwritten) |
| `keep` | `0.32` | Probability of keeping each line (Bernoulli sampling). `>= 1.0` keeps every line |
| `seed` | `1` | Seed of the random generator (SplitMix64) |
| `max_lines` | `0` (no limit) | Stop after this many input lines (useful for quick tests) |

Without arguments it prints the usage line and exits with code 2.

The runs that produced the committed nets *(local log)*:

| Run | Output | Sampled / lines | Kept records |
|---|---|---|---|
| option 1 (`nn512_v1`) | `data/processed/nn512_v1/all.bin` | 137,912,799 / 417,862,375 (about 33 %) | 77,929,162 (5.61 GB) |
| option 2 (`hka512_v1`) | `data/processed/hka512_v1/all.bin` | 250,716,884 / 417,862,375 (60 %, command `convert_lichess all.bin 0.6 7` per the plan doc) | 141,673,732 (10.2 GB) |

So both runs went through the **whole** file; sampling spreads the kept
positions evenly over the whole database instead of taking the first N lines
(file order may correlate with when positions were added).

### 4.2 What happens to each line

For every input line (empty lines are skipped):

1. **Sampling:** draw a 64-bit random number; keep the line only if it is
   below `keep × 2^64`.
2. **Parse JSON** with a small hand-written scanner (`struct Scanner`) made for
   this fixed layout (no JSON library; the plan suggested simdjson, but the
   hand scanner was enough). Malformed lines count as `bad_json`.
3. **Pick one evaluation:** among all `evals`, the one with the **greatest
   `depth`**; on a tie the one with more `knodes`. From it, take `pvs[0]`
   (the best line).
4. **Drop if shallow:** no PV, or depth < **20** → `shallow`.
5. **Drop mates:** if `pvs[0]` has `mate` instead of `cp` → `mate`. (The plan
   doc proposed storing mates as ±(32000 − |n|); the code drops them
   instead.)
6. **Validate the FEN:** append `" 0 1"` and call `Position::fromFEN`; if it
   throws → `invalid`.
7. **Drop positions in check** (`SearchBoard::inCheck()`) → `in_check`.
8. **Look at the best move** (first move of `pvs[0].line`): if it is shorter
   than 4 characters, has bad squares, or the from-square does not hold a
   piece of the side to move → `bad_move`. If the target square is occupied
   (capture) or it is an en passant pawn capture → `capture`. If it has a 5th
   character (promotion) → `promotion`. So only **quiet** positions are kept:
   a static evaluation should judge calm positions, tactics are the job of
   the search (quiescence).
9. **Write a record** (below). The score is turned into the side to move's
   view (negated when Black is to move) and clamped to **±10000** cp.

Every 5,000,000 lines and at the end it prints a statistics line to stderr,
e.g. the end of the option 1 run *(local log)*:

```text
[    397s] done lines 417862375 sampled 137912799 kept 77929162 | bad_json 0 shallow 7667013
          mate 16527922 invalid 1122506 in_check 7939410 bad_move 0 capture 26532837 promotion 193949
kept 77929162 records (5610899664 bytes) -> data/processed/nn512_v1/all.bin
```

Out of the sampled lines about 56 % were kept; the biggest losses are
captures (19 %), mates (12 %), in-check (6 %) and shallow (6 %).

I/O details: stdin is reopened in binary mode on Windows, read in 16 MB
blocks (`1 << 24`), lines split on `\n` (a line crossing a block boundary is
carried over), and records are buffered 65,536 at a time before `fwrite`
(output buffer 4 MB).

### 4.3 The 72-byte record format

Little-endian, packed (`#pragma pack(1)`, `static_assert(sizeof(Record) == 72)`):

| Offset | Field | Type | Meaning |
|---|---|---|---|
| 0 | `features[32]` | `uint16` × 32 | White-perspective feature index of each piece, `0xFFFF` = empty slot. `index = colour*384 + (type-1)*64 + square` with colour White = 0 / Black = 1, type P N B R Q K = 1..6, square a1 = 0 … h8 = 63. Pieces are written in square order a1 → h8 |
| 64 | `score` | `int16` | Stockfish cp from the **side to move's** view, clamped to ±10000 |
| 66 | `stm` | `uint8` | 0 = White to move, 1 = Black |
| 67 | `piece_count` | `uint8` | Number of pieces (= used feature slots) |
| 68 | `depth` | `uint8` | `min(depth, 255)` |
| 69 | `flags` | `uint8` | Always 0 (non-quiet positions are dropped, so the planned in-check / capture / promotion flags are never set) |
| 70 | `best_move` | `uint16` | `from | to << 6 | promo << 12` (promo is always 0 here). Kept for possible future experiments, not used in training |

Only the White-perspective index is stored. The Black-perspective index of
the same piece is pure arithmetic: `((w ^ 56) + 384) % 768` (flip the rank
with `^ 56`, swap "mine/theirs" with `+ 384` modulo 768). No castling rights,
en passant square or move counters are stored (the network does not use them).

---

## 5. Step 2 (option 1 only): `subsample.py`

```bash
python tools/nnue/subsample.py --src data/processed/nn512_v1/all.bin \
    --out data/processed/nn512_v1/train50m.bin --count 50000000
```

| Argument | Default | Meaning |
|---|---|---|
| `--src` | required | Input record file |
| `--out` | required | Output record file |
| `--count` | 50,000,000 | Records to keep (or all if the file is smaller) |
| `--seed` | 1 | NumPy random seed |

It memory-maps the file as 72-byte blobs, picks `count` distinct random
indexes, **sorts them** (so the output keeps file order) and writes them in
chunks of 2,000,000. On the owner's PC only `train50m.bin` (3.6 GB = 50 M ×
72 bytes) is left in `data/processed/nn512_v1/` *(local)*.

---

## 6. Step 3a: training option 1 with `train.py`

### 6.1 Command and arguments

```bash
python tools/nnue/train.py --data data/processed/nn512_v1/all.bin \
    --out models/nn512_v1 --max-positions 50000000 --budget-min 95
```

| Argument | Default | Meaning |
|---|---|---|
| `--data` | required | Record file (72-byte records) |
| `--out` | required | Output folder for checkpoints and logs |
| `--hidden` | 512 | Accumulator size per perspective |
| `--max-positions` | 50,000,000 | Use at most this many records (random subset if the file is bigger) |
| `--val-frac` | 0.01 | Fraction held out for validation (1 %) |
| `--epochs` | 40 | Maximum number of epochs |
| `--budget-min` | 95.0 | Time budget in minutes; the epoch count is reduced to fit |
| `--batch` | 16384 | Batch size |
| `--lr` | 1e-3 | Start learning rate |
| `--lr-end` | 1e-5 | Final learning rate (cosine decay) |
| `--seed` | 1 | Seed for PyTorch and NumPy |

It needs a CUDA GPU (`torch.device("cuda")` is hard-coded; there is no CPU
fallback in the script).

### 6.2 The model

```text
features (≤32 per side) ──► EmbeddingBag(769 × 512, sum) + bias ──► acc_stm   (512)
                                                                    acc_nstm  (512)
concat(acc_stm, acc_nstm) ──► clamp(0, 1)² (SCReLU) ──► Linear(1024 → 1) ──► output
eval_cp = 400 × output
```

- `nn.EmbeddingBag(INPUTS + 1, hidden, mode="sum", padding_idx=768)`: summing
  the rows of the active features **is** the accumulator. Row 768 is padding
  for empty slots (always zero).
- One shared weight matrix and one bias for both perspectives.
- Initialisation: feature weights normal(0, 0.05), padding row zeroed, bias 0.
- The side to move's accumulator comes first (`perspective_indices` swaps the
  White/Black index lists when Black is to move).
- The output is in units of 400 cp (`SCALE = 400`).

### 6.3 Loss, targets and scaling

```python
target = sigmoid(clamp(score, -3000, 3000) / 400)
loss   = mean((sigmoid(output) - target) ** 2)
```

- **MSE in "win probability" space.** Both the prediction and the Stockfish
  score are squashed with a sigmoid of scale 400 cp, so a 100 cp error in a
  balanced position costs much more than a 100 cp error at +2000.
- Scores are clamped to **±3000** cp before the sigmoid (`CP_CLAMP`), so huge
  values (up to the ±10000 stored by the converter) do not give large
  gradients.
- There is no WDL (game result) mixing; the database has no results.

### 6.4 Quantisation-aware training and clipping

The net will run in the engine as int16 integers with **QA = 255** (feature
weights and bias) and **QB = 64** (output weights). To make the integer net
match the float net closely:

- **Fake quantisation in the forward pass:** `fake_quant(w, q) = w +
  (round(w*q)/q − w).detach()`. The forward pass uses weights rounded to the
  integer grid (feature weights and bias on the ×255 grid, output weights on
  ×64, output bias on ×255·64), while the gradient passes straight through as
  if there were no rounding (a *straight-through estimator*).
- **Clipping after every step:** feature weights, feature bias and output
  weights are clamped to **±1.98** (`CLIP`). After ×255 that is at most ±505;
  32 pieces × 505 ≈ 16k still fits in int16 for the accumulator, and 1.98 × 64
  ≈ 127 keeps every output weight within ±128, which the C++ output layer
  relies on so that `clamp(acc) × w` fits in 16 bits.

### 6.5 Optimiser, schedule and epochs

- **Adam** (`torch.optim.Adam`) with learning rate set every step by a cosine
  schedule: `lr = lr_end + 0.5 (lr − lr_end)(1 + cos(π · step / total_steps))`,
  from 1e-3 down to 1e-5. (The plan doc said AdamW; the code uses plain Adam
  with no weight decay.)
- **Automatic epoch count:** 200 warm-up steps are timed first; then
  `epochs = max(1, min(--epochs, budget / (epoch_time × 1.05)))`, where
  `budget = budget_min × 60 − time already spent`. Warm-up steps are real
  training steps done at about the start learning rate.
- Every epoch the training data order is reshuffled on the GPU
  (`torch.randperm`).

### 6.6 Data handling (no data loader)

The whole sampled dataset is moved to the **GPU once**: features as int16
`[N, 32]`, scores int16, side to move uint8 (about 64 bytes per position),
loaded in sorted chunks of 4,000,000 records (sequential disk reads, low
host RAM use). Batches are then just index slices on the GPU. 50 M
positions take about 3.3 GB of GPU memory, which fits in the RTX 4060's 8 GB.

### 6.7 Outputs

In `--out` (e.g. `models/nn512_v1/`, git-ignored):

| File | Content |
|---|---|
| `epoch_NNN.pt` | Checkpoint after every epoch (`model`, `hidden`, `epoch`, `train_loss`, `val_loss`) |
| `last.pt` | Latest checkpoint |
| `best.pt` | Checkpoint with the lowest validation loss |
| `train_log.csv` | Per epoch: `epoch, train_loss, val_loss, val_cp_mae_lt500, lr, seconds` |
| `train_meta.json` | Summary (positions, epochs, batch, lrs, losses, minutes, ms per step) |

`val_cp_mae_lt500` is the mean absolute error in centipawns on validation
positions whose Stockfish score is below 500 cp in absolute value; it is the
most human-readable accuracy number.

The run that produced `nets/nn512_v1.nnue` *(local log, `train_meta.json`)*:
50,000,000 positions (49,500,000 train / 500,000 validation), **45 epochs**
(so it was started with a larger `--epochs` than the default 40), batch
16384, lr 1e-3 → 1e-5, 24.6 ms per step, 54 minutes, best validation loss
0.00705, final validation cp MAE (|cp| < 500) about **79 cp**.

---

## 7. Step 3b: training option 2 with `train_hka.py`

Same output layer, loss, quantisation, clipping, schedule and data format as
option 1. The differences:

### 7.1 Command and arguments

```bash
python tools/nnue/train_hka.py --data data/processed/hka512_v1/all.bin \
    --out models/hka512_v1 --max-positions 135000000 --budget-min 75
```

Arguments are the same as `train.py` except the defaults
`--max-positions 135000000`, `--val-frac 0.005` (0.5 %) and
`--budget-min 75`.

### 7.2 King-bucket features (HalfKA-lite)

`BUCKETS = 8`, `INPUTS = 768 × 8 = 6144` (+1 padding row). For perspective
`P` (0 = White, 1 = Black) with its own king on square `ks`:

```text
rel     = ks if P == 0 else ks ^ 56          (rank flip for Black)
mirror  = file(ks) >= 4                      (king on files e..h: mirror the board)
bucket  = KING_BUCKETS[rel]
sq'     = sq ^ (56 if P else 0) ^ (7 if mirror else 0)
index   = bucket * 768 + (colour != P) * 384 + (type - 1) * 64 + sq'
```

Bucket table (by the rank-flipped king square, a1 = 0; files e..h mirror onto
d..a, so it is symmetric):

| Relative rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 1 | 0 | 1 | 2 | 3 | 3 | 2 | 1 | 0 |
| 2 | 4 | 4 | 5 | 5 | 5 | 5 | 4 | 4 |
| 3 | 6 | 6 | 6 | 6 | 6 | 6 | 6 | 6 |
| 4 | 6 | 6 | 6 | 6 | 6 | 6 | 6 | 6 |
| 5–8 | 7 | 7 | 7 | 7 | 7 | 7 | 7 | 7 |

So the king's home rank gets four fine buckets, the second rank two, ranks 3–4
one, and ranks 5–8 one. This must match `kingBucketLayout` / `featureIndex`
in `nnue/include/nnue/nnue.hpp` (the C++ test `chess_nnue_hka` proves it does).

### 7.3 Factoriser

The model has two feature weight tensors:

- `ft_b`: `[8, 768, 512]`, one block per bucket (initialised to 0);
- `ft_f`: `[768, 512]`, shared by all buckets (the *factoriser*, initialised
  normal × 0.05).

The weights actually used are `merged = ft_b + ft_f` (broadcast over the
buckets), reshaped to `[6144, 512]` and clamped to ±1.98. Because every
bucket shares `ft_f`, rarely seen king positions (for example a king on rank
6) still benefit from what was learned in common positions. Clipping: `ft_b`
to ±3.96 (2 × CLIP), `ft_f`, bias and output weights to ±1.98. Only the merged
matrix is exported.

### 7.4 Compact GPU storage

Instead of 32 feature indexes, every position is stored on the GPU as a
**packed board**: 64 squares × 4 bits = 32 bytes (`0` empty, `1 + colour*6 +
type`), plus score and side to move = **35 bytes per position**. The
king-bucket indexes are rebuilt for every batch by `perspective_indices`
(find both kings, compute bucket and mirror, build indexes, sort so padding
goes last). Data is moved to the GPU in chunks of 500,000.

### 7.5 Outputs and the real run

Same files as option 1 except there are no per-epoch `epoch_NNN.pt` files
(only `last.pt` and `best.pt`); checkpoints also store `buckets`.

The run that produced `nets/nn_hka512_v1.nnue` *(local log)*: 141,673,732
positions (all records of `all.bin`; so `--max-positions` was raised above the
default), 140,965,364 train / 708,368 validation, **20 epochs**, batch 16384,
28.1 ms per step, 89 minutes, best validation loss 0.006355, final validation
cp MAE (|cp| < 500) about **76 cp** (option 1: about 79 cp).

---

## 8. Step 4: export to `.nnue`

```bash
python tools/nnue/export.py     --ckpt models/nn512_v1/best.pt  --out nets/nn512_v1.nnue
python tools/nnue/export_hka.py --ckpt models/hka512_v1/best.pt --out nets/nn_hka512_v1.nnue
```

Both take only `--ckpt` and `--out`. `export_hka.py` refuses to write to a
path ending in `nets/nn512_v1.nnue` (so it can never overwrite the option 1
net) and imports `MAGIC, QA, QB, SCALE, VERSION, fnv1a` from `export.py`.

### 8.1 Quantisation

| Tensor | Float source | Integer | Type |
|---|---|---|---|
| Feature weights | `ft.weight[:768]` (option 1) or merged `ft_b + ft_f`, clamped ±1.98 (option 2) | `round(w × 255)` | int16 |
| Feature bias | `ft_bias` | `round(b × 255)` | int16 |
| Output weights | `out.weight` (1024 values, side to move first) | `round(w × 64)` | int16 |
| Output bias | `out.bias` | `round(b × 255 × 64)` | int32 |

int16 values are additionally clipped to ±32767 (never reached in practice
because of the ±1.98 training clip). The rounding is exactly the rounding the
training forward pass already used, so the exported net reproduces the
trained float net to within the rounding of the final integer divisions.

### 8.2 File layout

All little-endian:

| Part | Type | Option 1 | Option 2 |
|---|---|---|---|
| magic `0x45554E4E` ("NNUE") | uint32 | ✓ | ✓ |
| version | uint32 | 1 | 1 |
| feature set | uint32 | **1** (plain 768) | **2** (768 × 8 king buckets) |
| hidden | uint32 | 512 | 512 |
| QA | uint32 | 255 | 255 |
| QB | uint32 | 64 | 64 |
| scale | uint32 | 400 | 400 |
| feature weights | int16 | `[768][512]` | `[6144][512]` |
| feature bias | int16 | `[512]` | `[512]` |
| output weights | int16 | `[1024]` | `[1024]` |
| output bias | int32 | 1 value | 1 value |
| checksum | uint32 | FNV-1a 32 of all bytes before it | same |

Sizes: option 1 = 28 + 786,432 + 1,024 + 2,048 + 4 + 4 = **789,540 bytes**;
option 2 = 28 + 6,291,456 + 1,024 + 2,048 + 4 + 4 = **6,294,564 bytes**
(about 6.3 MB). Both match the files in `nets/`.

FNV-1a 32: start `h = 2166136261`; for each byte `h = (h XOR byte) ×
16777619 mod 2^32`.

The C++ loader (`nnue::loadNetwork` in `nnue/src/nnue.cpp`) checks the magic,
version 1, feature set 1 or 2, hidden 512, QA 255, QB 64, scale 400, the exact
file size and the checksum, and also rejects any output weight outside ±128.
What happens on a bad `EvalFile` path is in
[04_evaluation.md](04_evaluation.md) and
[05_uci_and_options.md](05_uci_and_options.md).

---

## 9. Step 5: verifying the quantised net

```bash
python tools/nnue/check_quant.py --ckpt models/nn512_v1/best.pt \
    --nnue nets/nn512_v1.nnue --data data/processed/nn512_v1/all.bin \
    --out tools/nnue/test_positions.txt --count 1000

python tools/nnue/check_quant_hka.py --ckpt models/hka512_v1/best.pt \
    --nnue nets/nn_hka512_v1.nnue --data data/processed/hka512_v1/all.bin \
    --out tools/nnue/test_positions_hka.txt --count 1000
```

Arguments: `--ckpt`, `--nnue`, `--data`, `--out` (all required), `--count`
(default 1000), `--seed` (default 7).

What they do:

1. Load the PyTorch checkpoint and the exported `.nnue` file.
2. Take a few fixed FENs (6 in `check_quant.py`: start position, after 1.e4,
   Kiwipete, the perft endgame, K+Q v K with each side to move; plus 6 extra
   king-bucket positions in `check_quant_hka.py`: castled kings, queenside
   castled kings, bare kings, back-rank rook positions) and `--count` random
   positions from the dataset.
3. For each position compute (a) the **PyTorch float** eval in cp and (b) a
   **pure-Python integer emulation** of the C++ eval, built from the `.nnue`
   bytes with exactly the C++ formula:

   ```text
   for each perspective (side to move first):
       x = clamp(acc, 0, QA)
       total += sum((x * out_w) * x)
   output  = trunc_div(total, QA) + out_bias
   eval_cp = trunc_div(output * 400, QA * QB)
   ```

   (`trunc_div` rounds towards zero like C++ integer division.) The
   king-bucket version builds its features from the FEN with a plain loop,
   independent of the vectorised trainer code, so it also cross-checks the
   trainer's indexing.
4. Write `fen | pytorch float cp | python integer emulation cp` lines (FENs are
   written with castling `-` and counters `0 1`) and print the mean / max
   difference.

The files hold 1,006 and 1,012 positions. The C++ test (`chess_nnue`,
`chess_nnue_hka`, see [10_testing_and_build.md](10_testing_and_build.md))
then requires the C++ eval to be **identical** to the Python integer column
for every position and within 5 cp of the float column. Measured: mean
difference 0.51 cp / 0.50 cp, max 1.01 / 1.02 cp.

---

## 10. Helper and benchmark tools

### 10.1 `make_openings.py`: opening positions for matches

```bash
python tools/nnue/make_openings.py --data data/processed/nn512_v1/train50m.bin \
    --out matches/openings_lichess_balanced.epd --count 500
```

| Argument | Default | Meaning |
|---|---|---|
| `--data` | required | Record file |
| `--out` | required | EPD output |
| `--count` | 500 | Number of openings |
| `--max-cp` | 40 | Keep only positions with \|Stockfish cp\| ≤ 40 (balanced) |
| `--min-pieces` | 28 | Keep only positions with at least 28 pieces (early middlegame) |
| `--seed` | 11 | Random seed |

It only looks at the first 5,000,000 records, picks `count` random
candidates, converts each back to a FEN (castling rights are guessed: given
when king and rook still stand on their start squares, since records do not
store them; en passant is always `-`) and writes one EPD line each. cutechess
then plays every opening with both colours. The output file
`matches/openings_lichess_balanced.epd` is in `matches/`, which is not
committed.

### 10.2 `bench_nps.sh`: nodes per second

```bash
tools/nnue/bench_nps.sh <engine.exe> <depth> psq|<absolute net path> [more nets ...]
# example
tools/nnue/bench_nps.sh ./cmake-build-docs/basic_search.exe 10 psq \
    C:/Users/ismai/CLionProjects/chess-engine/nets/nn512_v1.nnue
```

For every eval given (the word `psq` means the default piece-square eval,
anything else is used as `setoption name EvalFile value <path>`) it runs
`go depth <depth>` on six fixed positions (start position, the position
after 1.e4 e5 2.Nf3 Nc6, Kiwipete, an Italian with both sides castled, the
perft endgame, a back-rank rook endgame) in a
fresh engine each, with a 600 s timeout, and prints per position the nodes,
time, best move and score of the last `info depth` line, then a total line
with nodes, time and **nps**. Run it in Git Bash. It only measures speed and
node counts; it plays no games.

### 10.3 `perf_old/bench.py`: older speed bench

```bash
python perf_old/bench.py <engine.exe> <psq|nnue> <depth> [npos=12] [hash=16]
```

Starts the engine, sets `Hash`, and in `nnue` mode sets `EvalFile` to a
**hard-coded absolute path** (`C:/Users/ismai/CLionProjects/chess-engine/nets/nn512_v1.nnue`,
so it only works on the owner's PC without editing). For the first `npos`
FENs of `tools/nnue/test_positions.txt` it sends `ucinewgame`, `position
fen`, the engine's `eval` command (static eval), then `go depth N`, and prints
best move, score, nodes and time per position plus total nodes, time and
nps. It was kept from the NNUE speed work as a reference ("perf_old").

### 10.4 `tools/openings/gen_openings.py`: opening book generator

```bash
python -I tools/openings/gen_openings.py data/openings/raw search/src/opening_book_data.inc
```

Reads `a.tsv` … `e.tsv` from the lichess-org/chess-openings data (CC0, columns
`eco`, `name`, `pgn`), validates every field against strict patterns (ECO
`[A-E][0-9]{2}`, name ≤ 200 characters, PGN tokens = move numbers or SAN
characters only, PGN ≤ 400 characters) and writes one escaped C++ string
literal triple per line into `search/src/opening_book_data.inc` (3,865 lines).
`-I` runs Python in isolated mode (no user site-packages, no current-folder
imports), since the TSVs are downloaded data. The moves themselves are
checked for legality later in C++. Full details:
[08_opening_book.md](08_opening_book.md).

---

## 11. Python environment

- `pyproject.toml` declares project `chess-engine` 0.1.0, Python ≥ 3.12,
  dependencies `python-chess`, `tqdm`, `numpy`, ruff line length 100, and
  pytest `testpaths = ["tests/python"]` (that folder does not exist).
- The training scripts also need **PyTorch with CUDA**, which is **not**
  listed in `pyproject.toml`. None of the NNUE scripts import `python-chess`
  or `tqdm`; they use only `numpy`, `torch` and the standard library.
- The local environment lives in `.venv/` (git-ignored). The plan doc
  describes setting it up: Python 3.13, PyTorch with CUDA from pytorch.org,
  plus numpy; check `torch.cuda.is_available()`.
- Hardware used: RTX 4060 (8 GB) for training, Ryzen 7600X CPU (from the
  plan doc and CMake comments).

---

## 12. Reproducing everything, step by step

All commands from the repo root in **Git Bash**. Paths in `data/` and
`models/` are git-ignored.

```bash
# 0. build the converter (any fresh build folder)
cmake -S . -B cmake-build-train -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-train --target convert_lichess -j 8

# 1a. option 1 data: about a third of all lines (default keep is 0.32)
mkdir -p data/processed/nn512_v1
zstd -dc data/raw/lichess_db_eval.jsonl.zst | \
    ./cmake-build-train/convert_lichess.exe data/processed/nn512_v1/all.bin 0.32 1 \
    2> data/processed/nn512_v1/convert.log

# 1b. option 2 data: 60 % of all lines, seed 7
mkdir -p data/processed/hka512_v1
zstd -dc data/raw/lichess_db_eval.jsonl.zst | \
    ./cmake-build-train/convert_lichess.exe data/processed/hka512_v1/all.bin 0.6 7 \
    2> data/processed/hka512_v1/convert.log

# 2. train (needs CUDA)
.venv/Scripts/python tools/nnue/train.py --data data/processed/nn512_v1/all.bin \
    --out models/nn512_v1 --max-positions 50000000 --budget-min 95
.venv/Scripts/python tools/nnue/train_hka.py --data data/processed/hka512_v1/all.bin \
    --out models/hka512_v1 --max-positions 150000000 --budget-min 90
# (max-positions above the file size = use every record, as the real run did;
#  the budget is an example, the real run took 89 minutes for 20 epochs)

# 3. export (write to NEW names so the committed nets are not overwritten)
.venv/Scripts/python tools/nnue/export.py --ckpt models/nn512_v1/best.pt --out nets/nn512_v2.nnue
.venv/Scripts/python tools/nnue/export_hka.py --ckpt models/hka512_v1/best.pt --out nets/nn_hka512_v2.nnue

# 4. reference positions + C++ check
.venv/Scripts/python tools/nnue/check_quant.py --ckpt models/nn512_v1/best.pt \
    --nnue nets/nn512_v2.nnue --data data/processed/nn512_v1/all.bin \
    --out tools/nnue/test_positions_v2.txt
./cmake-build-train/nnue_tests.exe nets/nn512_v2.nnue tools/nnue/test_positions_v2.txt

# 5. use it
#   setoption name EvalFile value C:/Users/ismai/CLionProjects/chess-engine/nets/nn512_v2.nnue
```

Notes:
- The exact keep value of the original option 1 run is not recorded in git;
  the log shows about 33 % of lines sampled, so it was close to the default
  0.32. The option 2 command `0.6 7` is recorded in the plan doc and matches
  the log.
- The `.venv/Scripts/python` path is the usual Windows venv layout; use
  whichever Python has CUDA PyTorch.
- `nnue_tests` must be run from the repo root (relative paths).

---

## 13. Differences between `docs/NNUE_ENGINE_PLAN.md` and the code

The plan was written before the work and is partly out of date. The code is
the truth:

| Plan says | Code does |
|---|---|
| Hidden size 256 (768 → 256×2 → 1, ~400 KB file) | Hidden size **512** (768 → 512×2 → 1, 789,540-byte file) |
| Optimiser AdamW | Plain **Adam** |
| Mates stored as ±(32000 − \|n\|) | Mate positions are **dropped** by the converter |
| `flags` byte with in-check / capture / promotion bits, filtered in the trainer | Those positions are **dropped** in the converter; `flags` is always 0 |
| Converter at `tools/convert_lichess.cpp`, JSON via simdjson | `tools/nnue/convert_lichess.cpp`, hand-written scanner |
| Trainer in `training/` (`dataset.py`, `model.py`, …) | `tools/nnue/train.py` / `train_hka.py`, single files |
| Net embedded in the exe as an RCDATA resource | Net loaded at run time with `setoption name EvalFile value <path>`; default eval stays piece-square |
| ≈ 310 M positions in the DB | 417,862,375 lines counted by the converter *(local log)* |
| PeSTO tapered evaluation as baseline | The default eval is the simpler piece-value × square-weight eval, see [04_evaluation.md](04_evaluation.md) |
| UCI executable `chess_uci` | The UCI engine is `basic_search` |

Section 3.6 of the plan was updated later and does describe option 2 as
implemented.

---

## 14. Things to keep in mind

- **Secrets:** no tool in `tools/` needs a token. The Lichess bot (which does
  use a token) lives outside this repo and is not part of these docs.
- The training scripts are GPU-only and assume the whole dataset fits in GPU
  memory (option 1 about 64 B per position, option 2 35 B per position).
- `make_openings.py` writes into `matches/`, which is intentionally not
  committed.
- `perf_old/bench.py` has a hard-coded net path.
- There are no automated Python tests; the only check is the C++ comparison
  against `test_positions*.txt`.

See [12_known_limits.md](12_known_limits.md) for the project-wide list of
limitations.
