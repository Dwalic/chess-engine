# 04 — Evaluation (piece-square and NNUE)

This chapter explains **how the engine decides how good a position is** when it
stops searching. There are two evaluators:

| Evaluator | When it is used | Where in the code |
|---|---|---|
| **Piece-square (psq)** — material × square weight | **Default.** Always used unless a network is loaded | `search/include/search/basic_search.hpp` (tables), `search/src/basic_search.cpp` (`pieceSquareValue`, `evaluate`, `evaluateForSideToMove`), `search/include/search/search_board.hpp` (incremental copy `Psq`, `psq_`) |
| **NNUE** — a small neural network | Only after `setoption name EvalFile value <path>` loaded a valid `.nnue` file | `nnue/include/nnue/nnue.hpp`, `nnue/src/nnue.cpp`, accumulator stack in `search/include/search/search_board.hpp` |

The switch between them is one function in `search/src/basic_search.cpp`:

```cpp
inline int evaluateBoard(SearchBoard &board)
{
    if (board.nnueEnabled())
    {
        // Keep network scores well away from the mate range.
        return std::clamp(board.evaluateNnue(), -20000, 20000);
    }
    // Kept incrementally by SearchBoard; the same value as
    // evaluateForSideToMove(board.mirror()).
    return board.psqForSideToMove();
}
```

Every static evaluation inside the search goes through `evaluateBoard`: leaf
nodes through `staticScore`, the "stand pat" score in quiescence, and the
null-move pruning precondition (null move is only tried when
`evaluateBoard(board) >= beta`). See [03_search.md](03_search.md) for where
those calls sit in the search.

Related chapters: [02_board_and_movegen.md](02_board_and_movegen.md) (the
`SearchBoard` that keeps the evaluation up to date),
[05_uci_and_options.md](05_uci_and_options.md) (`EvalFile`, `eval` command),
[11_tools_and_nnue_training.md](11_tools_and_nnue_training.md) (how the nets were
trained and exported), [12_known_limits.md](12_known_limits.md),
[13_glossary.md](13_glossary.md).

---

## 1. Common conventions

### 1.1 Units: centipawns

All scores are integers in **centipawns (cp)**: 100 cp = one pawn.

### 1.2 Sign convention

* `search::evaluate(position)` returns the score **from White's point of view**
  (positive = good for White).
* `search::evaluateForSideToMove(position)` and everything the search uses
  (`evaluateBoard`, `psqForSideToMove()`, `evaluateNnue()`) return the score
  **from the side to move's point of view** (positive = good for the player
  who is about to move). This is what negamax needs (see
  [03_search.md](03_search.md)).

```cpp
int evaluateForSideToMove(const Position &position)
{
    const int score = evaluate(position);
    return position.sideToMove() == Color::White ? score : -score;
}
```

### 1.3 Special scores that are *not* evaluations

These come from the search, not from the evaluator, but you will see them in
the same places (`basic_search.hpp` / `basic_search.cpp`):

| Constant / case | Value | Meaning |
|---|---|---|
| `MateScore` | `100000` | "side to move is checkmated right now". A mate found `n` plies from the root scores `MateScore - n` (shorter mates score higher). |
| `MateThreshold` | `MateScore - 1000` = `99000` | any `|score| > 99000` is a mate score (`isMateScore`). |
| `Infinity` (in `basic_search.cpp`) | `MateScore + 1` = `100001` | alpha-beta window bound. |
| checkmate at ply `p` | `-(MateScore - p)` | returned by `staticScore` / quiescence when the side to move has no legal move and is in check. |
| stalemate | `0` | no legal move and not in check. |
| fifty-move rule | `0` | `halfmoveClock() >= 100`. |
| repetition | `0` | when `RepetitionDetection` is on and the position repeated. |
| NNUE clamp | `[-20000, 20000]` | network outputs are clamped so they can never look like mate scores. |

Note: the search itself does **not** detect insufficient material (e.g. K+N vs
K). Only the GUI's `chess::Game` (`engine/src/game.cpp`,
`isInsufficientMaterial`) ends such games as draws. Inside the search a lone
knight still counts as about +3 pawns with the psq evaluator.

---

## 2. The piece-square (psq) evaluation — the default

### 2.1 The formula

The whole evaluation is one sum (comment at the top of `basic_search.hpp`):

```
f(position) = Σ (White pieces) PieceValue[type] * SquareWeight[square]     / 100
            − Σ (Black pieces) PieceValue[type] * SquareWeight[square ^ 56] / 100
```

with **integer division** (C++ truncation; all products are positive so it is
the same as rounding down). In code (`search/src/basic_search.cpp`):

```cpp
int pieceSquareValue(Piece piece, Square square)
{
    if (piece.isEmpty() || !chess::isValidSquare(square))
        return 0;
    // Mirror the square vertically for Black so both colours read the
    // table from their own side of the board.
    const Square relative = piece.color == Color::White
                                ? square
                                : static_cast<Square>(square ^ 56);
    return valueOf(piece.type) * SquareWeight[relative] / 100;
}

int evaluate(const Position &position)   // White's point of view
{
    int score = 0;
    for (Square square = 0; square < 64; ++square)
    {
        const Piece piece = position.pieceAt(square);
        if (piece.isEmpty()) continue;
        const int value = pieceSquareValue(piece, square);
        score += piece.color == Color::White ? value : -value;
    }
    return score;
}
```

That is **everything**. There are:

* **no** separate middlegame/endgame tables — the evaluation is **not tapered**,
  there is no game-phase formula;
* **no** mobility, king safety, pawn structure (doubled/isolated/passed pawns),
  bishop pair, rook on open file, tempo bonus, or any other term;
* **no** king value: the king is worth 0, so it never contributes (and its
  position is not evaluated at all — the king is as happy on e4 as on g1).

### 2.2 Material values (`PieceValue`)

Indexed by `chess::PieceType` (None, Pawn, Knight, Bishop, Rook, Queen, King):

| Piece | `PieceValue` (cp) |
|---|---|
| None | 0 |
| Pawn | 100 |
| Knight | 320 |
| Bishop | 330 |
| Rook | 500 |
| Queen | 900 |
| King | 0 (excluded) |

These same values are also used for move ordering (MVV-LVA style capture keys)
— see [03_search.md](03_search.md).

### 2.3 The square weight table (`SquareWeight`)

One table, **in percent** (100 = neutral), shared by **every piece type**.
Layout: index `rank * 8 + file`, **a1 = 0, b1 = 1, …, h1 = 7, a2 = 8, …, h8 = 63**
(the same numbering as `chess::Square`). Written from White's side. In the
source it is listed rank 1 first; below it is printed as you would see a board
from White's side (rank 8 at the top):

| rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 8 | 90 | 92 | 94 | 95 | 95 | 94 | 92 | 90 |
| 7 | 92 | 96 | 98 | 100 | 100 | 98 | 96 | 92 |
| 6 | 94 | 98 | 104 | 106 | 106 | 104 | 98 | 94 |
| 5 | 95 | 100 | 106 | **110** | **110** | 106 | 100 | 95 |
| 4 | 95 | 100 | 106 | **110** | **110** | 106 | 100 | 95 |
| 3 | 94 | 98 | 104 | 106 | 106 | 104 | 98 | 94 |
| 2 | 92 | 96 | 98 | 100 | 100 | 98 | 96 | 92 |
| 1 | 90 | 92 | 94 | 95 | 95 | 94 | 92 | 90 |

The shape is a "bowl": corners 90 %, the rest of the rim 92–95 %, the ring
inside 96–100 %, the next ring 104–106 %, and the four centre squares d4, e4,
d5, e5 at 110 %.

**Black's orientation.** Black reads the same table with the square mirrored
vertically: `square ^ 56` flips the rank (a1 ↔ a8, e2 ↔ e7) and keeps the file.
XOR with 56 = binary `111000` flips the three rank bits. Because this table is
already symmetric top-to-bottom the mirroring changes nothing today, but the
code keeps it so that an asymmetric table would still be correct.

### 2.4 The effective per-piece tables

Because every piece uses the same weights, the "piece-square tables" are just
`PieceValue × SquareWeight / 100` (truncated). Here they are in full, from
White's side (Black uses the vertically mirrored square, which gives identical
numbers because the table is symmetric). The king has no table (always 0).

**Pawn (100)** — identical to the weight table itself. Note that rank 1 and
rank 8 entries exist in the table but a pawn can never stand there.

| rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 8 | 90 | 92 | 94 | 95 | 95 | 94 | 92 | 90 |
| 7 | 92 | 96 | 98 | 100 | 100 | 98 | 96 | 92 |
| 6 | 94 | 98 | 104 | 106 | 106 | 104 | 98 | 94 |
| 5 | 95 | 100 | 106 | 110 | 110 | 106 | 100 | 95 |
| 4 | 95 | 100 | 106 | 110 | 110 | 106 | 100 | 95 |
| 3 | 94 | 98 | 104 | 106 | 106 | 104 | 98 | 94 |
| 2 | 92 | 96 | 98 | 100 | 100 | 98 | 96 | 92 |
| 1 | 90 | 92 | 94 | 95 | 95 | 94 | 92 | 90 |

**Knight (320)**

| rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 8 | 288 | 294 | 300 | 304 | 304 | 300 | 294 | 288 |
| 7 | 294 | 307 | 313 | 320 | 320 | 313 | 307 | 294 |
| 6 | 300 | 313 | 332 | 339 | 339 | 332 | 313 | 300 |
| 5 | 304 | 320 | 339 | 352 | 352 | 339 | 320 | 304 |
| 4 | 304 | 320 | 339 | 352 | 352 | 339 | 320 | 304 |
| 3 | 300 | 313 | 332 | 339 | 339 | 332 | 313 | 300 |
| 2 | 294 | 307 | 313 | 320 | 320 | 313 | 307 | 294 |
| 1 | 288 | 294 | 300 | 304 | 304 | 300 | 294 | 288 |

**Bishop (330)** (e.g. 330 × 106 / 100 = 349.8 → **349**, truncated)

| rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 8 | 297 | 303 | 310 | 313 | 313 | 310 | 303 | 297 |
| 7 | 303 | 316 | 323 | 330 | 330 | 323 | 316 | 303 |
| 6 | 310 | 323 | 343 | 349 | 349 | 343 | 323 | 310 |
| 5 | 313 | 330 | 349 | 363 | 363 | 349 | 330 | 313 |
| 4 | 313 | 330 | 349 | 363 | 363 | 349 | 330 | 313 |
| 3 | 310 | 323 | 343 | 349 | 349 | 343 | 323 | 310 |
| 2 | 303 | 316 | 323 | 330 | 330 | 323 | 316 | 303 |
| 1 | 297 | 303 | 310 | 313 | 313 | 310 | 303 | 297 |

**Rook (500)**

| rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 8 | 450 | 460 | 470 | 475 | 475 | 470 | 460 | 450 |
| 7 | 460 | 480 | 490 | 500 | 500 | 490 | 480 | 460 |
| 6 | 470 | 490 | 520 | 530 | 530 | 520 | 490 | 470 |
| 5 | 475 | 500 | 530 | 550 | 550 | 530 | 500 | 475 |
| 4 | 475 | 500 | 530 | 550 | 550 | 530 | 500 | 475 |
| 3 | 470 | 490 | 520 | 530 | 530 | 520 | 490 | 470 |
| 2 | 460 | 480 | 490 | 500 | 500 | 490 | 480 | 460 |
| 1 | 450 | 460 | 470 | 475 | 475 | 470 | 460 | 450 |

**Queen (900)**

| rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 8 | 810 | 828 | 846 | 855 | 855 | 846 | 828 | 810 |
| 7 | 828 | 864 | 882 | 900 | 900 | 882 | 864 | 828 |
| 6 | 846 | 882 | 936 | 954 | 954 | 936 | 882 | 846 |
| 5 | 855 | 900 | 954 | 990 | 990 | 954 | 900 | 855 |
| 4 | 855 | 900 | 954 | 990 | 990 | 954 | 900 | 855 |
| 3 | 846 | 882 | 936 | 954 | 954 | 936 | 882 | 846 |
| 2 | 828 | 864 | 882 | 900 | 900 | 882 | 864 | 828 |
| 1 | 810 | 828 | 846 | 855 | 855 | 846 | 828 | 810 |

Observations a student should notice:

* The positional part is **big for heavy pieces and small for pawns**: a queen
  gains 180 cp from corner to centre, a pawn only 20 cp. So the psq evaluator
  loves centralising queens and rooks early, and barely cares about pawn moves.
* Developing a knight from g1 (294) to f3 (332) is worth **+38 cp**, while
  1.e4 (pawn e2 = 100 → e4 = 110) is worth only **+10 cp**. Opening choices of
  the default engine are driven mostly by search, not by any opening knowledge.

### 2.5 Worked example

**Start position.** White material+position:

* pawns a2…h2: 92+96+98+100+100+98+96+92 = 772
* knights b1, g1: 294 + 294 = 588
* bishops c1, f1: 310 + 310 = 620
* rooks a1, h1: 450 + 450 = 900
* queen d1: 855
* king: 0

Total = **3735**. Black has exactly the mirrored set, also 3735, so
`evaluate(start) = 3735 − 3735 = 0`.

**After 1.e4.** Only the e-pawn changed: 100 (e2) → 110 (e4), so
`evaluate = +10` (White's view). It is now Black to move, so
`evaluateForSideToMove = −10`.

**After 1.e4 Nf6.** Black knight g8 → f6: mirrored squares g1 → f3,
294 → 332 = +38 for Black. `evaluate = 10 − 38 = −28`; White to move, so the
side-to-move score is −28.

You can reproduce this in the UCI shell (see [05_uci_and_options.md](05_uci_and_options.md)):

```
position startpos moves e2e4 g8f6
eval
```

prints `eval (white) -28 cp, (side to move) -28 cp`.

### 2.6 How the search keeps it incremental

Recomputing 64 squares at every node would be slow, so `SearchBoard`
(`search/include/search/search_board.hpp`) keeps the psq score **incrementally**:

1. At compile time `board_detail::makePsq()` builds a table
   `Psq.value[16][64]` indexed by the SearchBoard **piece code**
   (`code = type | colour << 3`, so White pieces are codes 1–6 and Black pieces
   9–14; type 1..6 = P N B R Q K):

   ```cpp
   t.value[type][sq]     =   PieceValue[type] * SquareWeight[sq]      / 100;  // White
   t.value[type | 8][sq] = -(PieceValue[type] * SquareWeight[sq ^ 56] / 100); // Black
   ```

   Black values are stored **negated**, so the board's running sum is always
   White's point of view.
2. `put(sq, code)` does `psq_ += Psq.value[code][sq]` and `remove(sq)` does
   `psq_ -= Psq.value[code][sq]`. `make()` and `unmake()` are built only from
   `put`/`remove`, so `psq_` is always exact (captures, promotions, castling and
   en passant included).
3. `psqScore()` returns `psq_` (White's view) and `psqForSideToMove()` returns
   `stm_ == 0 ? psq_ : -psq_`.

The comment in the code guarantees `psqScore()` equals
`search::evaluate(mirror())`, where `mirror()` is a `chess::Position` copy that
`SearchBoard` keeps in sync. This means the slow reference function and the fast
incremental value always agree; the test suites check the search against the
original copy-per-node search (see [10_testing_and_build.md](10_testing_and_build.md)).

---

## 3. NNUE evaluation

NNUE = "Efficiently Updatable Neural Network". The idea: a big first layer whose
inputs are "which piece stands on which square". Because one move changes only
2–4 of those inputs, the first layer's output (the **accumulator**) can be
updated by adding/subtracting a few weight rows instead of being recomputed.

The engine supports two network types, both from `docs/NNUE_ENGINE_PLAN.md`:

| | Option 1: plain | Option 2: king buckets ("HalfKA-lite") |
|---|---|---|
| File in repo | `nets/nn512_v1.nnue` | `nets/nn_hka512_v1.nnue` |
| `feature_set` in header | `1` (`FeatureSetPlain768`) | `2` (`FeatureSetKingBuckets8`) |
| Inputs per perspective | 768 | 768 × 8 = 6144 |
| Hidden size | 512 (per perspective) | 512 (per perspective) |
| Architecture | 768 → 512 ×2 → SCReLU → 1 | (768×8) → 512 ×2 → SCReLU → 1 |
| File size (exact, `ls -l nets/`) | **789 540 bytes** (~0.77 MB) | **6 294 564 bytes** (~6.0 MiB / 6.3 MB) |
| Used by the Windows GUI's "Opponent: NNUE" | no (only via UCI `EvalFile`) | **yes** (hard-coded `nets\nn_hka512_v1.nnue`) |
| macOS browser GUI (`mac/app.py`) | selectable ("NNUE v1") | selectable ("King-Bucket NNUE", the default) |
| Training scripts still in `tools/nnue/` | no (removed in v2; the file still loads) | yes (`train_hka.py`, `export_hka.py`) |

Both share the same code path; a plain net is simply the special case "one
bucket, never mirrored".

### 3.1 Constants (`nnue/include/nnue/nnue.hpp`)

| Constant | Value | Meaning |
|---|---|---|
| `Inputs` | 768 | 2 colours × 6 piece types × 64 squares |
| `Hidden` | 512 | accumulator width per perspective |
| `QA` | 255 | quantisation scale of feature weights / biases (and the SCReLU clip value) |
| `QB` | 64 | quantisation scale of output weights |
| `Scale` | 400 | network output unit → centipawns |
| `Magic` | `0x45554E4E` | the bytes `N N U E` read as little-endian uint32 |
| `Version` | 1 | file format version |
| `FeatureSetPlain768` | 1 | option 1 |
| `FeatureSetKingBuckets8` | 2 | option 2 |
| `MaxKingBuckets` | 8 | |
| `NumKingKeys` | 16 | `kingKey = bucket * 2 + mirrored` |

### 3.2 Inputs: feature indexing

A **feature** is "a piece of colour `c` and type `t` stands on square `sq`".
Each perspective (White = 0, Black = 1) sees the board *from its own side*.

Definitions: colour `c` (0 White, 1 Black), type `t` (P N B R Q K = 1..6),
square `sq` (a1 = 0 … h8 = 63), perspective `P`.

**Plain (feature set 1):**

```
index = (c == P ? 0 : 384) + (t - 1) * 64 + (P == 0 ? sq : sq ^ 56)
```

In code:

```cpp
constexpr int featureIndex(int perspective, int colour, int type, int square)
{
    return ((colour ^ perspective) * 384) + (type - 1) * 64 +
           (perspective == 0 ? square : square ^ 56);
}
```

So, for each perspective:

* indices 0–383 are **"my" pieces** (pawns 0–63, knights 64–127, bishops
  128–191, rooks 192–255, queens 256–319, king 320–383),
* indices 384–767 are **"their" pieces** in the same order,
* Black's perspective flips the board vertically (`sq ^ 56`) so that, for
  both players, "my pawns move up the board".

Example: a White knight on f3 (`sq` = 21).
White perspective: `0 + 1*64 + 21 = 85`. Black perspective: colour ≠ P →
`384 + 64 + (21 ^ 56 = 45) = 493`.

Kings **are** features (type 6) in both nets.

**King buckets (feature set 2):** the same 768 features, but there are 8
separate copies of the weight rows, chosen by where *the perspective's own
king* stands, and the board is mirrored left↔right when that king is on the
e–h files:

```
ks     = square of P's own king
rel    = P == 0 ? ks : ks ^ 56            (rank flip for Black)
mirror = file(ks) >= 4 ? 7 : 0            (king on e..h -> flip files)
bucket = kingBucketLayout[rel]
index  = bucket * 768 + (c == P ? 0 : 384) + (t - 1) * 64
         + ((P == 0 ? sq : sq ^ 56) ^ mirror)
```

`sq ^ 7` flips the file (a ↔ h, b ↔ g, …). The code packs bucket and mirror into
one **king key**:

```cpp
constexpr int kingKey(std::uint32_t featureSet, int perspective, int kingSquare)
{
    if (featureSet != FeatureSetKingBuckets8) return 0;      // plain nets
    const int rel = perspective == 0 ? kingSquare : kingSquare ^ 56;
    return kingBucketLayout[rel] * 2 + ((kingSquare & 7) >= 4 ? 1 : 0);
}

constexpr int featureIndexKey(int perspective, int key, int code, int square)
{
    return (key >> 1) * Inputs +
           featureIndex(perspective, code, square ^ ((key & 1) * 7));
}
```

`code` is the SearchBoard piece code (`type | colour << 3`); an overload of
`featureIndex` splits it into colour `code >> 3` and type `code & 7`. For a
plain net the key is always 0, so `featureIndexKey` reduces exactly to the plain
formula.

### 3.3 The king bucket map (`kingBucketLayout`)

Indexed by `rel` (the king square seen from the perspective's own side,
a1 = 0). Printed with rank 8 at the top:

| rank | a | b | c | d | e | f | g | h |
|---|---|---|---|---|---|---|---|---|
| 8 | 7 | 7 | 7 | 7 | 7 | 7 | 7 | 7 |
| 7 | 7 | 7 | 7 | 7 | 7 | 7 | 7 | 7 |
| 6 | 7 | 7 | 7 | 7 | 7 | 7 | 7 | 7 |
| 5 | 7 | 7 | 7 | 7 | 7 | 7 | 7 | 7 |
| 4 | 6 | 6 | 6 | 6 | 6 | 6 | 6 | 6 |
| 3 | 6 | 6 | 6 | 6 | 6 | 6 | 6 | 6 |
| 2 | 4 | 4 | 5 | 5 | 5 | 5 | 4 | 4 |
| 1 | 0 | 1 | 2 | 3 | 3 | 2 | 1 | 0 |

In words:

| Bucket | King squares (own side) |
|---|---|
| 0 | a1, h1 (corners) |
| 1 | b1, g1 (castled king) |
| 2 | c1, f1 |
| 3 | d1, e1 (home squares) |
| 4 | a2, b2, g2, h2 |
| 5 | c2, d2, e2, f2 |
| 6 | anywhere on ranks 3–4 |
| 7 | anywhere on ranks 5–8 |

The table is symmetric across the d/e line, which is what makes mirroring
consistent: a king on g1 is bucket 1 with `mirror = 1`, a king on b1 is bucket 1
with `mirror = 0`, and the two board views are exact left-right mirror images,
so they can share the same 768 rows. That is why there are **8 weight sets but
16 king keys**. The same layout is in `tools/nnue/train_hka.py`
(`KING_BUCKETS`); the comment says they must match.

### 3.4 Network structure (what the numbers mean)

```
            White perspective                     Black perspective
   active features of the board          active features of the board
             │                                     │
   acc_W = ft_bias + Σ ft_weights[row]   acc_B = ft_bias + Σ ft_weights[row]   (512 int16 each)
             │                                     │
             └──────────── order by side to move ──┘
                  us = acc[stm], them = acc[stm ^ 1]
                              │
           x = clamp(value, 0, QA)^2        (SCReLU, for all 1024 values)
                              │
     output = Σ x_us·w[0..511] + Σ x_them·w[512..1023]   (then rescaled, see 3.7)
                              │
                       centipawns, side to move's view
```

* The first layer ("feature transformer") weights are **shared** between the
  two perspectives — the same `ftWeights` and `ftBias` are used for White's and
  Black's accumulator; only the feature indices differ.
* The output layer has 1024 weights: `outWeights[0..511]` multiply the **side
  to move's** accumulator, `outWeights[512..1023]` the **other side's**. That
  is how the net knows whose turn it is.

In memory (`struct Network`, 64-byte aligned):

```cpp
std::int16_t ftWeights[MaxKingBuckets * Inputs * Hidden]; // rows used: 768 * buckets
std::int16_t ftBias[Hidden];
std::int16_t outWeights[2 * Hidden];
std::int32_t outBias;
std::uint32_t featureSet = FeatureSetPlain768;
```

Note `ftWeights` is always sized for 8 buckets (8 × 768 × 512 × 2 bytes =
6 291 456 bytes ≈ 6 MiB) even when a plain net is loaded; only the first 768
rows are filled and used then.

`row(net, code, square, perspective, key)` returns
`ftWeights + featureIndexKey(...) * Hidden`, a pointer to the 512 int16 weights
of that feature.

### 3.5 SCReLU

SCReLU = **Squared Clipped ReLU**: `f(x) = clamp(x, 0, 1)²` in float terms.
With the quantised accumulator the "1.0" is represented by `QA = 255`, so the
integer version is `clamp(acc, 0, 255)²`. Negative values become 0, values
above 255 saturate. Training uses the same activation
(`.clamp(0.0, 1.0).square()` in `tools/nnue/train_hka.py`).

### 3.6 Quantisation (QA, QB)

The net is trained in floating point, then converted to integers by the export
script `tools/nnue/export_hka.py` (king-bucket nets; the scripts that produced
the plain `nn512_v1.nnue` were removed in v2, but they used the same
quantisation):

| Tensor | Stored as | Float → int |
|---|---|---|
| feature weights `ft_weights` | int16 | `round(w * QA)` = × 255 |
| feature bias `ft_bias` | int16 | `round(b * QA)` = × 255 |
| output weights `out_weights` | int16 | `round(w * QB)` = × 64 |
| output bias `out_bias` | int32 | `round(b * QA * QB)` = × 16 320 |

The exporter also clips int16 values to ±32767, and clamps the merged
feature weights to ±1.98 before quantising. During training the weights are
clipped to ±1.98 (`CLIP = 1.98`), so after ×64 the output weights are at most
±127, and the feature weights at most ±505. The loader **rejects** a file whose
output weights are outside −128…128 (see 3.12). Since `evaluate()` sums in 64
bits this is no longer an overflow guard, only a sanity check that the file
came from this training pipeline (the code comment says exactly that).

The training "fake quantises" the weights in the forward pass so the trained
float net already behaves like the integer one (see
[11_tools_and_nnue_training.md](11_tools_and_nnue_training.md)).

### 3.7 The output formula (exact integer arithmetic)

From `nnue::evaluate` and the header comment:

```
total   = Σ_{i<512} clamp(us_i, 0, 255)^2 * w_i  +  Σ_{i<512} clamp(them_i, 0, 255)^2 * w_{512+i}
output  = total / QA + outBias                    (int64, truncating division)
eval_cp = output * Scale / (QA * QB)              (= output * 400 / 16320, truncating)
```

Why these divisions? The accumulator is scaled by QA, so `x²` is scaled by
QA²; multiplying by `w` (scaled by QB) gives QA²·QB. Dividing by QA once gives
QA·QB, the same scale as `outBias`. Dividing by QA·QB gives the float net
output, whose unit is "400 cp" (training target `sigmoid(cp / 400)`), so ×400
gives centipawns.

**Tiny worked example** (one hidden value, everything else 0): `us_0 = 128`
(float 0.502), `w_0 = 64` (float 1.0), `outBias = 0`.

```
total   = 128² * 64 = 1 048 576
output  = 1 048 576 / 255 = 4112
eval_cp = 4112 * 400 / 16320 = 100   (100.78 truncated)
```

Float check: 0.502² × 1.0 × 400 = 100.8 cp. ✓

Overflow safety: `x * x` (at most 255² = 65 025) is computed in int32, then
widened to int64 before it is multiplied by `w`, and every term is added
straight into an int64 `total`, so no intermediate sum can overflow. The final
value is returned as `int` and then **clamped to ±20000** by `evaluateBoard`.

Reference values (from `tools/nnue/test_positions*.txt`, Python integer
emulation, which the C++ must match exactly):

| Position | nn512_v1 | nn_hka512_v1 |
|---|---|---|
| start position, White to move | 32 cp | 29 cp |
| after 1.e4, Black to move | −6 cp | −15 cp |

### 3.8 The accumulator and the incremental update

`struct Accumulator { int16_t values[2][512]; }` — `values[0]` is White's
perspective, `values[1]` Black's.

**Full refresh** (`nnue::refresh`, used by tests): `acc[P] = ftBias + Σ rows of
every piece on the board` for both perspectives, with each perspective's king
key read from the board.

**Search stack** (`SearchBoard`, enabled by `enableNnue(net)`): there is one
`NnueEntry` per ply, capacity `MaxSearchPly + 1` = 1025:

```cpp
struct NnueEntry
{
    nnue::Accumulator acc;
    std::uint16_t added[2];    // features added by the move into this ply
    std::uint16_t removed[2];  // features removed
    std::uint8_t nAdd, nSub;
    std::uint8_t key[2];       // king key per perspective at this ply
    bool computed[2];          // is acc valid for this perspective?
};
```

A feature is packed as `code << 8 | square` (`packFeature`).

1. **`enableNnue(net)`** (called by every new `Searcher`, i.e. at the start of
   each search, with `nnue::activeNetwork()`; if that is `nullptr` nothing
   happens and psq is used). It allocates the stack the first time and builds
   entry 0 (the root) for both perspectives through `refreshPerspective`.
2. **`make(move)` is lazy**: it does *not* touch the 512 numbers. It only pushes
   a new entry recording what changed and marks it not computed:
   * normal move / promotion: `added = {piece-after-move on to}`,
     `removed = {piece on from}`, plus `removed[1] = captured piece on its
     square` if it was a capture (the captured square differs from `to` for en
     passant). So `nAdd = 1`, `nSub = 1` or `2`. For a promotion the added
     feature is the new queen/knight/… and the removed one is the pawn.
   * castling: `added = {king on to, rook on rookTo}`,
     `removed = {king on from, rook on rookFrom}` → `nAdd = 2`, `nSub = 2`.
   * the king keys are copied from the parent; then, **if the moving piece is
     a king and its own king key changed**, that perspective is rebuilt right
     away with a full refresh (see 3.9) and marked computed.
3. **`unmake(move)`** just does `--nnuePly_` (pop). Nothing to undo.
4. **`evaluateNnue()`** calls `nnueAccumulator()`, which for each perspective
   walks back to the nearest computed ply, then replays the recorded changes
   forward with one fused pass per ply:

   ```
   child[P] = parent[P] + rows(added) - rows(removed)
   ```

   (`nnue::updatePerspective`, using the child's king key). Then
   `nnue::evaluate(net, acc, stm)` runs the output layer.

Because the update is lazy, positions that are never evaluated (for example
nodes cut off before their static eval is needed) never pay for the accumulator
update. Because a king-key change was already handled by a refresh inside
`make()`, the forward walk never has to cross a bucket change.

Note on perspectives: when a king moves, the **opponent's** perspective does
not change bucket (bucket depends only on the perspective's *own* king); for
the opponent the king move is an ordinary feature change (king is a feature).

`updatePerspective` handles exactly the three shapes that can happen:
(1 add, 1 sub), (1 add, 2 sub), (2 add, 2 sub).

### 3.9 King-bucket refresh

When a king moves into a different king key (bucket or mirror side), every
feature index of that perspective changes, so an incremental update is
impossible. `make()` therefore rebuilds that one perspective from scratch with
`refreshPerspective(net, P, key, pieces, out)`:

1. `out = ftBias`,
2. for every piece code 1–6 and 9–14, walk that code's bitboard and add the
   weight row of each piece (`addRow`), using the new king key.

This costs one row per piece on the board (up to 32 rows), but it only happens
on king moves that change the moving side's own king key. The other
perspective is not refreshed: for it the king move is an ordinary feature
change, applied lazily like any other move. Example: castling king side moves
the White king e1 (bucket 3, mirrored) → g1 (bucket 1, mirrored), so it
triggers one refresh of White's perspective; queen side e1 → c1 changes both
bucket (3 → 2) and mirror (1 → 0).

For plain nets the king key is always 0, so this path never triggers after the
root.

### 3.10 Implementation: plain scalar loops, and build flags

All NNUE kernels in `nnue/src/nnue.cpp` are plain scalar C++ loops; there are
no hand-written SIMD intrinsics and no run-time CPU dispatch:

| Function | Loop |
|---|---|
| `addRow` | `out[i] += w[i]` over 512 int16 values (used by both refresh functions) |
| `updatePerspective` | one fused pass per shape: `out[i] = in[i] + a0[i] − s0[i]` (1 add, 1 sub), `… − s1[i]` (1 add, 2 sub), `… + a1[i] − s0[i] − s1[i]` (2 add, 2 sub); int16 results wrap via `static_cast<int16_t>` |
| `evaluate` | `total += (int64)(x * x) * w[i]` with `x = clamp(a[i], 0, QA)`, for both halves |

These loops have fixed trip counts and no dependencies between lanes, so the
compiler auto-vectorises them in optimised builds (`-O2`/`-O3`), using
whatever vector width the target flags allow.

Build flags in the top-level `CMakeLists.txt`:

* `CHESS_RELEASE_ARCH` (cache string, default `-mavx2`) is added to **Release**
  builds of all targets, so the auto-vectorised loops use 256-bit AVX2
  registers. The comment says this measured about 2.6× faster NNUE search than
  plain SSE2, and `-march=native` was only ~10 % faster than `-mavx2` on a
  Ryzen 7600X. Build with `-DCHESS_RELEASE_ARCH=` (empty) to turn it off.
* The `chess_nnue` library gets `-O2` even in **Debug** builds (GCC/Clang),
  because the loops are ~50× slower unoptimised.

The macOS build (`mac/CMakeLists.txt`) defaults to Release and sets no
architecture flags, so it relies on the compiler's default vectorisation for
the host CPU.

Correctness: `tests/nnue_tests.cpp` checks the file format round trip,
incremental == full refresh after every make and unmake over random games (for
both feature sets), colour-flip symmetry (a position and its colour-flipped
twin must evaluate identically), and a trained net against the PyTorch
reference positions (within 5 cp; by default `nets/nn512_v1.nnue` with
`tools/nnue/test_positions.txt`). See
[10_testing_and_build.md](10_testing_and_build.md).

### 3.11 The `.nnue` file format

Little-endian, no padding, read whole into memory:

| Offset (bytes) | Type | Field | Value in our nets |
|---|---|---|---|
| 0 | uint32 | magic | `0x45554E4E` ("NNUE" as bytes `4E 4E 55 45`) |
| 4 | uint32 | version | 1 |
| 8 | uint32 | feature_set | 1 (plain) or 2 (king buckets) |
| 12 | uint32 | hidden | 512 (`0x200`) |
| 16 | uint32 | qa | 255 (`0xFF`) |
| 20 | uint32 | qb | 64 (`0x40`) |
| 24 | uint32 | scale | 400 (`0x190`) |
| 28 | int16 × (768·B·512) | ft_weights, row-major, **one row of 512 per feature**, features in index order (bucket-major for B = 8) | B = 1 or 8 |
| … | int16 × 512 | ft_bias | |
| … | int16 × 1024 | out_weights, `[0..512)` side to move, `[512..1024)` other side | |
| … | int32 | out_bias | |
| end − 4 | uint32 | checksum: **FNV-1a 32-bit** over every byte before it | |

FNV-1a: `h = 2166136261; for each byte: h ^= byte; h *= 16777619` (mod 2³²).

Size check (this is exactly what the loader computes in `payloadBytes() + 4`):

| | header | ft_weights | ft_bias | out_weights | out_bias | checksum | **total** |
|---|---|---|---|---|---|---|---|
| plain (B=1) | 28 | 786 432 | 1 024 | 2 048 | 4 | 4 | **789 540** |
| king buckets (B=8) | 28 | 6 291 456 | 1 024 | 2 048 | 4 | 4 | **6 294 564** |

Both totals match the real files in `nets/` byte for byte, and reading the first
28 bytes of each file confirms the header values above (feature_set 1 for
`nn512_v1.nnue`, 2 for `nn_hka512_v1.nnue`).

**How the type is detected:** only by the `feature_set` header field. There is
no detection by file name or size; the size is then *checked* against the size
expected for that feature set.

`nnue::saveNetwork` writes the same format (used by the tests).

### 3.12 Loading: `EvalFile`, validation, and errors

**The UCI option** (`search/src/uci.cpp`):

```
option name EvalFile type string default <empty>
```

`setoption name EvalFile value <path>` calls `nnue::setActiveNetwork(value, error)`.
The value is the rest of the line after `value`, with tokens re-joined by single
spaces (so a path containing spaces works, but runs of several spaces collapse
to one). Like every command except `stop`/`isready`/`quit`, `setoption` first
waits for a running search to finish (an infinite search is stopped), so the net
is never swapped in the middle of a search. The new net takes effect at the next
search (each `Searcher` calls `enableNnue(nnue::activeNetwork())`).

**`setActiveNetwork` logic** (`nnue/src/nnue.cpp`):

1. First it **unloads** the current net (`state.net.reset(); state.path.clear();`).
2. If the value is empty, `none` or `<empty>`: stop here → NNUE off, returns true.
3. Else `loadNetwork(path, error)`. On failure the engine is left with **no
   network** (psq fallback — not the previous net!) and returns false.
4. On success the net becomes the process-wide active network.

**`loadNetwork` checks, in order, and the exact error text:**

| Check | `error` string |
|---|---|
| file cannot be opened | `cannot open <path>` |
| shorter than the 28-byte header | `wrong file size <n>` |
| magic ≠ `0x45554E4E` | `bad magic` |
| version ≠ 1, or feature_set not 1/2, or hidden ≠ 512, or qa ≠ 255, or qb ≠ 64, or scale ≠ 400 | `unsupported version / feature set / size / quantisation` |
| size ≠ expected for that feature set | `wrong file size <n> (expected <m>)` |
| FNV-1a mismatch | `checksum mismatch` |
| an output weight outside −128…128 | `output weight <w> out of range (\|w\| must be <= 128)` |

**What the UCI engine prints:**

| Situation | Output line |
|---|---|
| loaded | `info string NNUE network loaded: <path>` |
| value empty / `none` / `<empty>` | `info string NNUE off, using the piece-square evaluation` |
| any failure | `info string error: cannot load EvalFile <path> (<error>), using the piece-square evaluation` |

So a **bad path never crashes the engine and never stops it from playing**: it
just reports the error and plays with the psq evaluation. A GUI or match runner
that ignores `info string` lines would not notice — this is why the project
always uses **absolute** EvalFile paths. A relative path is resolved against the
engine process's current working directory.

Example session:

```
uci
setoption name EvalFile value C:/Users/.../chess-engine/nets/nn_hka512_v1.nnue
isready
position startpos
eval
```

```
info string NNUE network loaded: C:/Users/.../chess-engine/nets/nn_hka512_v1.nnue
readyok
eval (white) 0 cp, (side to move) 0 cp
nnue eval (side to move) 29 cp
```

The `eval` command always prints the psq score, and adds the `nnue eval` line
(unclamped, side to move's view) only when a net is active.

**In the GUI app** (`engine_ui/`): the "Opponent: NNUE" mode starts a fresh
`basic_search.exe` process and calls `EngineProcess::loadEvalFile`, which sends
`setoption name EvalFile value <path>` followed by `isready`, and only accepts
the net if it sees a line starting with `info string NNUE network loaded`
before `readyok`. The path comes from `defaultNnuePath()`: it looks for
`nets\nn_hka512_v1.nnue` (the king-bucket net) next to the exe and up to four parent folders, then in the
source folder baked in at build time (`CHESS_SOURCE_DIR`), and converts the hit
to an absolute path with forward slashes. If nothing is found or the engine does
not confirm, the app shows a "NNUE net not loaded" message box and refuses to
play that mode (instead of silently playing psq). Every mode switch starts a new
engine process, so a loaded net can never leak into "Basic search" mode. See
[06_gui_app.md](06_gui_app.md).

**In the macOS browser GUI** (`mac/app.py`): the user picks one of three
evaluators, "King-Bucket NNUE" (`nets/nn_hka512_v1.nnue`, the default),
"NNUE v1" (`nets/nn512_v1.nnue`) or "Piece-square". `set_net` sends
`setoption name EvalFile value <absolute path>` (or `<empty>` for
piece-square) to the running `build/basic_search` process, then waits for
`readyok`. Unlike the Windows app it does **not** check for the
`NNUE network loaded` line, so a failed load silently falls back to psq. The
same choice is applied to the separate classifier engine process.

**Other users of the evaluator.**

* The move classifier ([07_move_classifier.md](07_move_classifier.md)) calls
  `searchIterative`, so it uses whatever evaluator the process has. Inside the
  GUI app (which never loads a net in its own process) that is always **psq**.
  In the UCI engine with `MoveClassifiers` on *and* an `EvalFile` loaded, it
  uses the NNUE; the macOS GUI does exactly this with its classifier engine
  process.
* Move variety ([09_move_variety.md](09_move_variety.md)) compares root scores
  produced by the same search, so it uses the active evaluator too.

---

## 4. Comparing the two evaluators

| Aspect | psq | NNUE |
|---|---|---|
| Knowledge | material + "centre is good" | learned from Lichess evaluations (see [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md)) |
| Phase / tapering | none | implicit (learned) |
| King safety, pawn structure, mobility | none | implicit (learned); king buckets let the net use different weights per own-king zone |
| Cost per node | one add/sub per changed piece | lazy 512-wide int16 update per ply + 1024-term output |
| Speed | fastest | slower (NPS drops; building with `-mavx2` so the loops auto-vectorise to AVX2 helps a lot) |
| Score granularity | coarse (steps of a few cp tied to squares) | fine, any integer |
| Clamp in search | none (psq totals stay far below the mate range) | ±20000 |
| Default | **yes** | only with `EvalFile` |

---

## 5. Things to keep in mind (also in [12_known_limits.md](12_known_limits.md))

* The **default** evaluation is psq: material plus a centre bonus, nothing
  else. No king safety, no pawn structure, no king position at all, not tapered.
  The engine's strength with psq comes from search, and its scores are coarse
  (many moves get exactly the same score), which affects the classifier and
  move variety.
* Queens and rooks get a large centralisation bonus (up to +180 / +100 cp),
  pawns very little (≤ +20 cp).
* The search has no insufficient-material draw detection.
* A failed `EvalFile` load drops to psq (even if a net was loaded before) and is
  reported only through an `info string`.
* The transposition table is not cleared when `EvalFile` changes; entries from
  the previous evaluator may be reused until `ucinewgame` (which calls
  `clearSearchState()`) or until they are overwritten.
* Release builds (top-level CMake) use `-mavx2` for all code by default, so
  those executables need a CPU with AVX2. The NNUE code itself is plain
  scalar C++ and relies on compiler auto-vectorisation.
* The Windows GUI's NNUE opponent always uses `nn_hka512_v1.nnue` (option 2,
  king buckets); the plain `nn512_v1.nnue` is only reachable through UCI
  `EvalFile` or the macOS GUI. Its training scripts were removed in v2.
* A king move that changes its own king bucket or mirror side costs a full
  refresh of that perspective (one row per piece).
* `Network` always reserves room for 8 buckets (~6 MiB) even for a plain net.
