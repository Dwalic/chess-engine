# 07 – Move classifier (game review labels)

The move classifier gives a move a chess.com style label:
**book, brilliant, best, excellent, good, inaccuracy, mistake** or **blunder**.
It is used in two places:

| Where | How it is switched on | Default | Which moves get a label |
|---|---|---|---|
| Chess app (`engine_ui/chess_app.cpp`) | `Classify: Off/On` button | **Off** | Moves played on the board by a person (never the engine opponent's moves) |
| UCI engine (`search/src/uci.cpp`) | `setoption name MoveClassifiers value true` | **false** | The last move of every `position ... moves ...` command |
| macOS browser GUI (`mac/app.py`) | `Classify: Off/On` button (uses the UCI option above in a second `basic_search` process) | **Off** | Moves played on the board by a person (see [06_gui_app.md](06_gui_app.md) §13) |

Source files:

| File | What is in it |
|---|---|
| `search/include/search/move_classifier.hpp` | All constants, types, function declarations and a long comment that explains the rules |
| `search/src/move_classifier.cpp` | The implementation: `classifyMove`, `isSacrifice`, `exchangeMaterial`, `analyzeMove`, `describeAnalysis` |
| `tests/move_classifier_tests.cpp` | Unit tests (synthetic scores, real positions, UCI default off) |
| `search/include/search/opening_book.hpp`, `search/src/opening_book.cpp` | The opening book that produces the **book** label (see [08_opening_book.md](08_opening_book.md)) |

Everything lives in `namespace search`.

---

## 1. The big picture in one paragraph

A move is judged by comparing two engine scores, both seen **from the side that made
the move** (the "mover"):

* `best` = the score of the engine's own best move in the position **before** the move,
* `played` = the score of the position **after** the move that was actually played.

The scores are converted from centipawns into a **win chance** between 0 and 1, and the
difference in win chance (the **loss**) decides the label. Mate scores are handled by
separate rules. A move that also gives away material (a **sacrifice**) and is still
best or excellent becomes **brilliant**. Before any of this, the opening book is
checked: a move that is still "theory" is simply labelled **book** and nothing is
searched.

```
            ┌──────────────────────────────┐
 move  ───► │ in opening book? (traceBook) │──yes──► BOOK   (no search)
            └──────────────┬───────────────┘
                           │ no
                           ▼
        search 1: position BEFORE the move, depth 6   ──► engine best move + `best`
                           │
          played move == engine best move? ──yes──► played = best   (1 search)
                           │ no
          does the move end the game? ──checkmate──► played = "mate in 1 ply"
                           │           ──stalemate──► played = 0 cp
                           │ no
        search 2: position AFTER the move, depth 5, score negated ──► `played`
                           │
        isSacrifice(before, move)   (pure material test, no search)
                           │
        classifyMove(best, played, playedIsBest, sacrifice)  ──► label
```

---

## 2. All constants (tunables)

All of these are `inline constexpr` in `search/include/search/move_classifier.hpp`.

| Constant | Value | Meaning |
|---|---|---|
| `kMoveClassifiersDefault` | `false` | Default of the app's Classify button and the UCI `MoveClassifiers` option |
| `kClassifyDepth` | `6` | Search depth (plies) for the position **before** the move. The position after a non-best move is searched at `kClassifyDepth - 1` = **5**. (It was 12 on `master`; v2 lowered it to 6.) |
| `kClassifyMaxTimeMs` | `5000` | Safety cap per search in milliseconds (hard deadline). If reached, the deepest finished iteration is used |
| `kWinProbPerCp` | `0.00368208` | Slope `k` of the win chance curve `W(cp) = 1 / (1 + e^(-k·cp))` (the same curve Lichess uses for win %) |
| `kBestEpsilonCp` | `5` | A different move that loses at most 5 cp is still **best** |
| `kExcellentMaxLoss` | `0.02` | Win chance loss up to and including 0.02 → excellent |
| `kGoodMaxLoss` | `0.05` | up to 0.05 → good |
| `kInaccuracyMaxLoss` | `0.10` | up to 0.10 → inaccuracy |
| `kMistakeMaxLoss` | `0.20` | up to 0.20 → mistake; above → blunder |
| `kMateSlowerExcellentMoves` | `2` | Still mating but at most 2 moves (4 plies) slower → excellent; slower than that → good |
| `kSacrificeMinCp` | `200` | A move is a sacrifice when it gives away at least 200 cp of material |
| `kSacrificeMaxPlies` | `16` | Maximum depth of the capture sequence played out by the sacrifice test |
| `kBrilliantMinPlayedCp` | `-100` | A sacrifice is only brilliant when the mover is at least −1.00 after it (or is mating) |

The material values used by the sacrifice test are in `move_classifier.cpp`:

```cpp
// indexed by PieceType (None, Pawn, Knight, Bishop, Rook, Queen, King)
constexpr int kMaterialValue[7] = {0, 100, 300, 300, 500, 900, 0};
```

So P = 100, N = 300, B = 300, R = 500, Q = 900, King = 0.

---

## 3. Types

```cpp
enum class MoveClass { Brilliant, Best, Excellent, Good, Inaccuracy, Mistake, Blunder, Book };
```

`moveClassName(cls)` returns the lower case word: `"brilliant"`, `"best"`, `"excellent"`,
`"good"`, `"inaccuracy"`, `"mistake"`, `"blunder"`, `"book"` (and `"?"` for anything
else, which cannot happen).

### `MoverScore` – a score from the mover's point of view

| Field | Meaning |
|---|---|
| `mate` | `true` if this is a forced mate score |
| `cp` | centipawns when `mate == false`; positive = good for the mover |
| `matePlies` | when `mate == true`: distance to mate in **plies, counted from the position before the move**. `> 0` the mover gives mate (a move that mates at once is `+1`), `< 0` the mover gets mated |

Helpers: `MoverScore::centipawns(v)`, `MoverScore::mateIn(plies)`, and `mateMoves()` which
turns plies into moves for display: `moves = (|plies| + 1) / 2` with the sign kept.
Examples from the tests: mate in 1 ply → 1, mate in 5 plies → 3, mated in 2 plies → −1.

### `ClassifyInput` – what the pure classification needs

| Field | Meaning |
|---|---|
| `best` | `MoverScore` of the engine's best move (position before) |
| `played` | `MoverScore` of the played move |
| `playedIsBest` | the played move is exactly the engine's best move |
| `sacrifice` | result of `isSacrifice()` |
| `book` | book move: overrides everything |

### `Classification` – the answer

| Field | Meaning |
|---|---|
| `cls` | the label |
| `winLoss` | win chance loss L (0..1). 0 for the mate rules, except the two blunder mate rules, which store `W(best) − W(played)` |
| `cpLoss` | `max(0, best − played)` in centipawns. Only filled by the plain centipawn rule (0 otherwise) |
| `rule` | short name of the rule that decided, e.g. `"same-move-as-engine"` |

---

## 4. Win chance and loss (the normalisation)

### 4.1 The formula

```
W(cp) = 1 / (1 + exp(-0.00368208 × cp))          (centipawns, mover's view)
W(mate for the mover) = 1
W(mover gets mated)   = 0

L = max(0, W(best) − W(played))
```

`W` is a logistic ("S shaped") curve. It is symmetric: `W(-x) = 1 − W(x)`.

| cp | W(cp) |
|---|---|
| −500 | 0.137 |
| −300 | 0.249 |
| −100 | 0.408 |
| 0 | 0.500 |
| +100 | 0.592 |
| +300 | 0.751 |
| +500 | 0.863 |
| +800 | 0.950 |
| +1500 | 0.996 |

### 4.2 Why a win chance and not plain centipawns?

The same centipawn loss matters much more in a balanced position than in a position
that is already won or lost. Going from +15 to +12 does not change the result of the
game, going from 0.00 to −3.00 probably does. The curve is steep around 0 and flat at
the ends, so:

| Before → after (cp) | cp lost | L | Label |
|---|---|---|---|
| 0 → −300 | 300 | 0.251 | blunder |
| +800 → +500 | 300 | 0.087 | inaccuracy |
| +1500 → +1200 | 300 | 0.008 | excellent |
| −900 → −1200 | 300 | 0.023 | good |

(All four rows are unit tests in `centipawnTests()`.)

### 4.3 What the bands mean in centipawns from an equal position

Solving `0.5 − W(x) = L` for x gives the centipawn loss at each band edge when you start
from 0.00:

| Band edge L | cp lost from 0.00 |
|---|---|
| 0.02 (excellent / good) | about 22 cp |
| 0.05 (good / inaccuracy) | about 55 cp |
| 0.10 (inaccuracy / mistake) | about 110 cp |
| 0.20 (mistake / blunder) | about 230 cp |

---

## 5. `classifyMove()` – the exact order of checks

`classifyMove(const ClassifyInput &)` is a **pure function** (no search, no global state).
The checks run strictly in this order; the first that matches decides (except step 6,
which can upgrade the result afterwards).

Notation: `bestMates` = best is a mate for the mover (`matePlies > 0`), `bestMated` = best is
a mate against the mover (`matePlies < 0`), same for `playedMates`, `playedMated`.

### Step 0 – Book

```
if input.book → Book, rule "opening-book", return immediately
```
Scores and sacrifice are ignored, so a book move can never become brilliant or a
blunder.

### Step 1 – Same move as the engine

```
if playedIsBest → Best, rule "same-move-as-engine"
```

### Step 2 – The mover had a forced mate (`bestMates`)

| Condition (checked in this order) | Label | rule |
|---|---|---|
| `playedMates` and `played.matePlies <= best.matePlies` (still mating, not slower) | Best | `keeps-fastest-mate` |
| `playedMates` and `played.matePlies <= best.matePlies + 2 × 2` (at most 2 moves = 4 plies slower) | Excellent | `keeps-mate-slightly-slower` |
| `playedMates` (even slower) | Good | `keeps-mate-much-slower` |
| otherwise (no mate any more, even if still +9, or the mover is now mated) | Blunder | `throws-away-forced-mate` (winLoss = 1 − W(played)) |

### Step 3 – The mover now gets mated (`playedMated`)

| Condition | Label | rule |
|---|---|---|
| `bestMated` and `|played.matePlies| >= |best.matePlies|` (was lost anyway, mate does not come sooner) | Best | `already-mated-resists-longest` |
| `bestMated` (mate comes sooner) | Inaccuracy | `already-mated-gets-mated-sooner` |
| otherwise (the position was not lost to a mate) | Blunder | `allows-forced-mate` (winLoss = W(best) − 0) |

### Step 4 – Played is better than the engine's line (search horizon)

```
if bestMated or playedMates → Best
   rule "escapes-mate" (bestMated) or "finds-mate"
```
This happens when the engine at depth 6 thought the position was lost to a mate but
the played move escapes (search 2 sees deeper into that line), or the played move leads
to a mate the first search did not see.

### Step 5 – Plain centipawns

```
cpLoss  = max(0, best.cp − played.cp)
winLoss = max(0, W(best.cp) − W(played.cp))

cpLoss  <= 5     → Best        rule "within-best-epsilon"
winLoss <= 0.02  → Excellent   rule "win-chance-loss"
winLoss <= 0.05  → Good        rule "win-chance-loss"
winLoss <= 0.10  → Inaccuracy  rule "win-chance-loss"
winLoss <= 0.20  → Mistake     rule "win-chance-loss"
otherwise        → Blunder     rule "win-chance-loss"
```

All upper bounds are **inclusive** (`<=`). Note that the 5 cp "best" check uses
centipawns, the other bands use win chance. If the played move scored *better* than the
engine's best (search noise), `cpLoss` is 0 and the move is Best.

### Step 6 – Brilliant upgrade

```
notWorse = played.mate ? playedMates : (played.cp >= -100)

if sacrifice and notWorse and (label is Best or Excellent) → Brilliant
```

The rule name is kept from the step that decided (e.g. a brilliant engine move still
reports `same-move-as-engine`). Being mated never counts as "not worse", a forced mate
for the mover always does. Because step 0 returns early, a book move is never upgraded.

### 5.1 Text flowchart

```
book? ───────────────────────────────────────────────► BOOK
playedIsBest? ───────────────────────────────────────► BEST ─┐
best is mate FOR mover?                                      │
   ├ played mates, not slower ───────────────────────► BEST ─┤
   ├ played mates, ≤ 2 moves slower ─────────────────► EXCELLENT ─┤
   ├ played mates, slower ───────────────────────────► GOOD       │
   └ no mate any more ───────────────────────────────► BLUNDER    │
played is mate AGAINST mover?                                     │
   ├ best was also mated, not sooner ────────────────► BEST ─┤
   ├ best was also mated, sooner ────────────────────► INACCURACY │
   └ best was not mated ─────────────────────────────► BLUNDER    │
best mated but played not / played mates, best not ──► BEST ─┤
centipawns:                                                  │
   ├ cpLoss ≤ 5 ─────────────────────────────────────► BEST ─┤
   ├ L ≤ 0.02 ───────────────────────────────────────► EXCELLENT ─┤
   ├ L ≤ 0.05 ───────────────────────────────────────► GOOD       │
   ├ L ≤ 0.10 ───────────────────────────────────────► INACCURACY │
   ├ L ≤ 0.20 ───────────────────────────────────────► MISTAKE    │
   └ else ───────────────────────────────────────────► BLUNDER    │
                                                                  ▼
                    BEST or EXCELLENT + sacrifice + (played ≥ −100 cp or mating)
                                         └──────────────► BRILLIANT
```

### 5.2 Worked examples (all are unit tests)

Starting from best = +30 cp (W = 0.528):

| played | cp lost | L | Label | Why |
|---|---|---|---|---|
| +26 | 4 | – | best | ≤ 5 cp |
| +25 | 5 | – | best | ≤ 5 cp (edge, inclusive) |
| +15 | 15 | 0.014 | excellent | L ≤ 0.02 |
| −10 | 40 | 0.037 | good | L ≤ 0.05 |
| −60 | 90 | 0.083 | inaccuracy | L ≤ 0.10 |
| −170 | 200 | 0.179 | mistake | L ≤ 0.20 |
| −300 | 330 | 0.279 | blunder | L > 0.20 |
| +60 | 0 | 0 | best | played scored better than the engine's line |

Mate examples (`mateIn(n)` is in plies):

| best | played | Label |
|---|---|---|
| mate in 3 (5 plies) | mate in 3 | best |
| mate in 3 | mate in 2 (3 plies) | best (faster) |
| mate in 3 | mate in 5 (9 plies, 2 moves slower) | excellent |
| mate in 3 | mate in 6 (11 plies, 3 moves slower) | good |
| mate in 3 | +900 cp | blunder (forced mate thrown away) |
| mate in 3 | mated in 1 | blunder |
| +50 cp | mated in 2 | blunder |
| −800 cp | mated in 2 | blunder (a forced mate is worse than just "lost") |
| mated in 2 | mated in 2 | best |
| mated in 2 | mated in 1 | inaccuracy |
| mated in 2 | −500 cp | best (escapes mate) |
| +300 cp | mate in 3 | best (finds a mate) |

Brilliant examples:

| Input | Label |
|---|---|
| +120 → +120, engine move, sacrifice | brilliant |
| +120 → +105 (excellent), sacrifice | brilliant |
| +120 → +70 (good), sacrifice | good (only best/excellent can be upgraded) |
| +120 → −300, sacrifice | blunder |
| −300 → −300, engine move, sacrifice | best (−3.00 after is "clearly worse") |
| −100 → −100, engine move, sacrifice | brilliant (−1.00 is still allowed) |
| mate in 3 → mate in 3, sacrifice | brilliant |
| mated in 2 → mated in 2, sacrifice | best |

---

## 6. The sacrifice test (`isSacrifice`)

The sacrifice test is **pure material counting**, it does not use the evaluation or the
main search.

### 6.1 `materialBalance(position, side)`

Sum of `kMaterialValue` over all pieces on the board, own pieces positive, enemy pieces
negative (P 100, N 300, B 300, R 500, Q 900, K 0).

### 6.2 `exchangeMaterial(position)` – play out the captures

This is a tiny material-only **quiescence search** (negamax alpha beta), implemented in
`exchangeSearch(position, alpha, beta, ply)`:

1. `standPat = materialBalance(position, side to move)`. The side to move may always
   *stop capturing* and keep this value ("stand pat").
2. If `standPat >= beta` return it (cut off). Otherwise `alpha = max(alpha, standPat)`.
3. If `ply >= kSacrificeMaxPlies` (16) return `alpha`.
4. Generate the **legal** moves and keep only
   * captures (en passant counts as a capture, castling never does), and
   * promotions to a **queen** (with or without capture). Under-promotions are skipped.
5. Order them by MVV-LVA (most valuable victim, then least valuable attacker):
   `key = victim × 16 − attacker / 100 + (promotion ? 800 × 16 : 0)`, highest first
   (`std::stable_sort`). Queen promotions go first.
6. For each move: play it, `score = −exchangeSearch(next, −beta, −alpha, ply + 1)`,
   standard alpha-beta update and beta cut-off.
7. Return `alpha`.

Start window: `(−1 000 000, +1 000 000)`. The result is the material balance, from the
side to move's view, after both sides have played their best captures. Checks, mates
and quiet threats are **ignored**.

### 6.3 kept, baseline, given

```
mover = side to move in `before`

kept     = −exchangeMaterial(position after the move)
           (after the move it is the opponent's turn, so negate to get the mover's view)

baseline = if the mover is in check in `before`:
               materialBalance(before, mover)                (plain material)
           else:
               −exchangeMaterial(nullMovePosition(before))  ("as if the mover had passed")

given     = baseline − kept
sacrifice = given >= 200
```

`nullMovePosition` rebuilds the position from its FEN with the side to move flipped and
the en passant square cleared (castling rights and counters are kept). A null move is
illegal when in check, which is why the in-check case uses the plain material balance.

**Why a baseline at all?** Comparing with "passing" removes material that was lost
anyway. If a knight was already hanging before the move and the mover plays a king
move, the knight is still lost, but that is not a sacrifice: both `kept` and
`baseline` lose the knight, so `given = 0`.

### 6.4 Examples (all in `sacrificeTests()`)

| Position / move | given | Sacrifice? | Explanation |
|---|---|---|---|
| Start position, 1.e4 | 0 | no | nothing can be captured |
| Even trade Bxd6 cxd6 (`4k3/2p5/3n4/8/5B2/8/8/4K3 w`, f4d6) | 0 | no | bishop for knight = 300 for 300 |
| Italian, 3.Nxe5 Nxe5 (`r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w`) | 200 | yes | knight (300) for a pawn (100) |
| Rxd6 into cxd6 (`4k3/2p5/3p4/8/8/8/8/3RK3 w`, d1d6) | 400 | yes | rook for a pawn |
| Greek gift Bxh7+ Kxh7 | 200 | yes | bishop for a pawn |
| Knight already hanging, king move e1e2 | 0 | no | it was lost anyway (baseline) |
| Hanging knight moves to safety (e5c4) | −300 | no | the move *saves* 300 |
| Safe knight to a pawn-defended square (c4e5) | 300 | yes | knight given |
| In check, Kxe2 takes a rook (`4k3/8/8/8/8/8/4r3/4K3 w`) | −500 | no | baseline is the plain material (−500), kept 0 |
| Ruy Lopez Bxc6 with the bishop attacked by a6 | −400 | no | passing loses the bishop and more, the trade keeps it |
| Queen deflection Qd8+ Rxd8 Rxd8# (`2r3k1/5ppp/8/3Q4/8/8/q4PPP/3R2K1 w`) | 400 | yes | queen (900) for a rook (500) |

The last one is also classified for real at depth 8 in `analysisTests()` and comes out
**brilliant** (best move + sacrifice + mating).

---

## 7. `analyzeMove()` – running the searches

```cpp
MoveAnalysis analyzeMove(const chess::Position &before,
                         const chess::Move &move,
                         const std::vector<chess::Position> &history,
                         const AnalyzeLimits &limits = {});
```

`AnalyzeLimits` fields: `depth` (default `kClassifyDepth` = 6), `maxTimeMs` (default
`kClassifyMaxTimeMs` = 5000), `stop` (optional `std::atomic<bool>*`), `book` (the caller
decided it is a book move).

`MoveAnalysis` fields: `ok`, `engineBest`, `input` (the `ClassifyInput`), `materialGiven`,
`searches` (0, 1 or 2), `nodes`, `result` (the `Classification`).

Step by step (exactly as in `move_classifier.cpp`):

1. Generate the legal moves of `before`. If `move` is not among them → return with
   `ok = false`.
2. If `limits.book` → `input.book = true`, classify (gives Book), `ok = true`,
   `searches = 0`. **No search.**
3. `clearSearchState()` – clears the global transposition table so the answer depends
   only on the position, the move and the history (deterministic; the test analyses
   1.Nh3 twice and checks identical class, scores and node count).
4. `depth = max(2, limits.depth)`.
5. **Search 1**: `searchIterative(before, …)` with `maxDepth = depth`, the stop flag,
   the history, and a hard deadline of now + `maxTimeMs`. No soft deadline, so it goes
   to the full depth unless the 5 s cap hits. If there is no legal move or the stop flag
   is set → `ok = false`.
6. `engineBest = bestMove`; `best` = the score, converted to a mate distance in plies
   from the root when it is a mate score (`matePliesFromRoot`: `score > 0 ?
   MateScore − score : −(MateScore + score)`, with `MateScore = 100000`).
7. If the played move is the engine's move → `played = best` (1 search).
8. Otherwise make the move. If the side to move then has no legal moves:
   checkmate → `played = mateIn(1)`; stalemate → `played = 0 cp`. No second search.
9. Otherwise **search 2**: `searchIterative(after, …)` with `maxDepth = depth − 1`
   (the played move is the missing ply, so both moves are judged to the same horizon),
   history = old history + `before` (cleared if the move was a capture or pawn move,
   i.e. `halfmoveClock() == 0`), its own 5 s hard deadline. The score is from the
   opponent's view, so:
   * centipawns → `played = −score`
   * mate: let `p = matePliesFromRoot(score)` (from `after`). If the opponent mates in
     `p` plies, the mover is mated in `p + 1` plies from `before` → `mateIn(−(p + 1))`.
     If the opponent is mated in `|p|` plies, the mover mates in `|p| + 1` →
     `mateIn(−p + 1)`.
   If stopped → `ok = false`.
10. `input.sacrifice = isSacrifice(before, move, &materialGiven)`.
11. `result = classifyMove(input)`, `ok = true`.

**Important:** `analyzeMove` uses the *global* search state of `basic_search`: the
transposition table, the global `SearchOptions` and the active NNUE network (if any).
Never run two analyses at once or next to another search in the same process.

### 7.1 Cost

* 1 search when the played move is the engine's move, 2 otherwise, 0 for a book move.
* At depth 6 / 5 a search is short. On the PC used for this document a UCI session that
  classified three moves (including engine start-up) took about 0.1 s in a Release build.
  The header no longer gives a timing.
* Each search is capped at 5000 ms.

### 7.2 `describeAnalysis()` – the one line summary

Used for the UCI output. Three shapes:

```
move e2e4 class none                                           (ok == false)
move f1b5 class book rule opening-book searches 0              (book move)
move d1h5 class blunder rule win-chance-loss bestmove g1f3 best cp 31 played cp -650
     winloss 0.395 given 0 sacrifice 0 searches 2              (normal, one line)
```

Fields of the normal line: `move` (UCI), `class`, `rule`, `bestmove` (engine's move),
`best cp N` or `best mate M` (M in moves via `mateMoves()`), `played cp N` / `played mate
M`, `winloss` (3 decimals), `given` (material given in cp), `sacrifice 0/1`, `searches`.
(The numbers in the example line above are illustrative, not real output.)

---

## 8. Use in the UCI engine (`MoveClassifiers` option)

Declared in `uci()` as:

```
option name MoveClassifiers type check default false
```

Set with `setoption name MoveClassifiers value true|false` (stored in
`UciEngine::moveClassifiers_`, initialised from `kMoveClassifiersDefault`).

When it is on, `handlePosition()` remembers, while replaying the move list, the last
move, the position before it and the repetition history before it, plus all moves from
the start position. After the position is set up:

1. `traceBook(start, moves)` (opening book, see [08](08_opening_book.md)).
2. `limits.book = !moves.empty() && book.moveInBook.back()` – the last move is a book move.
3. `analyzeMove(lastBefore, lastMove, lastHistory, limits)` with default depth 6 and 5 s cap.
4. Prints `info string classify <describeAnalysis line>` and, if any book position was
   reached, appends ` opening <ECO> <name>` (the last matched opening).

Nothing is printed for `position startpos` without moves, and nothing at all when the
option is off (tested in `defaultOffTests()`).

Example session (from `tests/opening_book_tests.cpp`):

```
uci
setoption name MoveClassifiers value true
position startpos moves e2e4 e7e5 g1f3 b8c6 f1b5
info string classify move f1b5 class book rule opening-book searches 0 opening C60 Ruy Lopez
position startpos moves e2e4 e7e5 g1f3 b8c6 f3g1
info string classify move f3g1 class <label> rule ... opening C...        (out of book: eval label)
```

Side effects in UCI mode worth knowing:

* The classification runs **synchronously inside the `position` command** (it blocks
  until the 1–2 searches are done).
* `analyzeMove` calls `clearSearchState()`, so the engine's transposition table is
  emptied before every classified `position` command.
* It uses whatever the engine has been configured with (Hash, the three search switches
  `TranspositionTable` / `Quiescence` / `RepetitionDetection`, and the
  NNUE network if `EvalFile` is set), because those are global.
* Move variety is never applied: `varietyCp` lives in `SearchLimits` and the classifier
  builds fresh limits where it is 0.

---

## 9. Use in the chess app

### 9.1 The button

* Button id `ButtonId::Classify`, label **`Classify: Off`** / **`Classify: On`**.
* Position: second row of the side panel buttons, right third: `New game | Undo | Classify`.
* Default: off (`classifyMoves_{search::kMoveClassifiersDefault}`).
* `toggleClassifiers()`:
  * **On**: nothing happens until the next human move. Moves played earlier are *not*
    classified retroactively.
  * **Off**: `cancelClassifications()` + `stopClassifier()` – the queue is cleared, the
    running analysis is abandoned through the stop flag, the worker thread is joined and
    **all labels are forgotten**. With the button off no thread exists, no search runs and
    nothing is drawn.

### 9.2 Which moves get a label

`ChessApp::playMove(move, dropPoint, humanMove = true)`. Moves made on the board (click
or drag) use the default `humanMove = true`; the engine opponent's move is played with
`humanMove = false`. So:

* Against an engine, only your moves are labelled, never the engine's.
* In `Opponent: Human` mode (two people on one board) **both sides' moves are labelled** (both are human moves).
* The engine's moves still count for the opening book state (book is traced over the
  whole game).

### 9.3 What happens on a human move (Classify on)

1. The move is made on `game_`.
2. `bookTrace(game_)` (start position from `startFen_` + all moves). If this move is a
   book move → `classifications_[ply] = Book` **immediately**, no thread, no search.
3. Otherwise `queueClassification(ply, before, move)`:
   * builds a `ClassifyJob` with the generation number, the ply, the position before,
     the move, the repetition history (positions since the last capture or pawn move)
     and `line` = every move of the game up to and including this one;
   * starts the worker thread if it is not running and pushes the job.
4. The worker (`classifierLoop`) takes jobs one by one, calls
   `search::analyzeMove(job.before, job.move, job.history, limits)` with the default
   limits (depth 6, 5 s cap) and `limits.stop = &classifyAbort_`, stores the result and
   posts `kClassifyDoneMessage` (`WM_APP + 2`) to the window.
5. `onClassificationDone()` on the UI thread keeps a result only if: it is `ok`, Classify
   is still on, the generation matches (no new game / FEN load since), and the game
   still contains exactly the same moves up to that ply (`line` check). So undo, new game,
   FEN load or a different line silently drop stale results.

The classifier runs **inside the GUI process** on its own thread with the default search
settings and the piece-square evaluation (the GUI process never loads an NNUE network;
the NNUE opponent runs in a separate engine process). It is the only user of the search
code in the GUI process, so `clearSearchState()` does not disturb the engine opponent.

Undo calls `trimClassifications()` (labels beyond the current game length are removed).
New game and FEN load call `cancelClassifications()` (all labels removed, generation
bumped).

### 9.4 Icons (badges)

Every label is a coloured disc with a white symbol, in chess.com game review colours
(`classColour()` and `classGlyph()` in `chess_app.cpp`):

| Class | Colour (RGB) | Symbol |
|---|---|---|
| Brilliant | teal (38, 194, 163) | `!!` |
| Best | green (129, 182, 76) | white five-pointed star (drawn shape) |
| Excellent | light green (150, 188, 75) | `!` |
| Good | grey green (150, 175, 139) | white tick (drawn shape) |
| Inaccuracy | yellow (247, 198, 49) | `?!` |
| Mistake | orange (255, 164, 89) | `?` |
| Blunder | red (250, 65, 45) | `??` |
| Book | brown (168, 136, 101) | white open book (two page polygons, drawn shape) |

Drawing (`drawClassBadge`): a soft black drop shadow (alpha 90, shifted down by 12 % of
the radius), the coloured disc, a thin white ring (alpha 230, width `max(1, 0.12 × r)`,
keeps green badges visible on the green board theme), then the symbol. Text glyphs use
bold Segoe UI at `1.05 × r` for two characters and `1.30 × r` for one character.

Where badges appear:

* **On the board** (`drawClassificationIcons`): top-right corner of the destination
  square, radius `0.19 ×` square width, inset `0.02 ×` square width. Only for the last
  two plies of the shown position (so your move keeps its badge while the engine's reply
  is on the board). A badge is hidden when the next move moved from or captured on that
  square, while the piece is still sliding in (animation) or being dragged.
* **In the move list**: a small badge (radius `0.26 ×` row height) right after the move
  text, for every labelled move.
* Browsing old moves shows the labels of that point of the game.
* There is no legend in the app.

---

## 10. Tests (`tests/move_classifier_tests.cpp`)

| Test function | What it checks |
|---|---|
| `winChanceTests` | W(0) = 0.5, W(100) ≈ 0.592, symmetry, mate = 1, mated = 0, `mateMoves()` conversions |
| `centipawnTests` | Every band from +30, negative loss → best, the four normalisation rows of §4.2 |
| `boundaryTests` | Band edges: L 0.019 excellent / 0.021 good / 0.049 good / 0.052 inaccuracy / 0.099 inaccuracy / 0.101 mistake / 0.199 mistake / 0.201 blunder |
| `mateTests` | All mate rules (table in §5.2) |
| `brilliantTests` | Brilliant upgrade rules (table in §5.2) |
| `sacrificeTests` | `isSacrifice` and `given` on 11 real positions (table in §6.4) |
| `analysisTests` | Real searches at depth 8: Qh5?? hangs the queen → blunder with 2 searches; Scholar's mate Qxf7# → best, mate in 1 ply, 1 search; missing it (a3) → blunder `throws-away-forced-mate`; Qd8+!! → brilliant; g3 instead → blunder; 1.e4 at `kClassifyDepth` (6) → best, excellent or good; determinism (1.Nh3 twice at depth 5); stop flag → not ok; illegal move → not ok |
| `defaultOffTests` | Default is off; `uci` lists `option name MoveClassifiers type check default false`; off prints nothing; on prints `info string classify move d1h5 class …`; off again prints nothing; `position startpos` without moves prints nothing |

Book label tests are in `tests/opening_book_tests.cpp` (see [08](08_opening_book.md)).

Run it alone (after building, see [10_testing_and_build.md](10_testing_and_build.md)):

```
ctest --test-dir cmake-build-docs -R chess_move_classifier --output-on-failure
```

---

## 11. Caveats (also listed in [12_known_limits.md](12_known_limits.md))

* **The judge is only as good as the engine.** Labels come from `basic_search` at depth
  6 with the piece-square evaluation (in the Windows app). A shallow psq search has its
  own taste: in the ctest run for this document 1.e4 came out as *best* (the engine's own
  choice at depth 6), while at depth 5 the same start position gives `bestmove d2d4`, so
  one ply changes the engine's favourite. In practice opening moves are usually labelled
  *book* first.
* **Coarse piece-square scores** make small differences noisy; the 5 cp "best" window is
  narrow compared with the noise.
* **The sacrifice test is material only.** It ignores checks, mates, pins and quiet
  threats, and plays captures at most 16 plies deep. A sacrifice that only works because
  of a later quiet move is still counted (the "not worse" rule then decides), and a
  "sacrifice" that the opponent cannot accept because of a mate threat is still counted
  as giving material.
* **Brilliant needs best or excellent.** A strong sacrifice that the engine at depth 6
  does not understand will not be brilliant.
* **Depth horizon.** Search 1 at depth 6 and search 2 at depth 5 can disagree near
  tactics; step 4 ("escapes-mate", "finds-mate") exists for exactly that.
* **UCI mode** clears the engine's hash table on every classified `position` command and
  blocks that command while it searches.
* **`Opponent: Human` mode** labels both sides.
* **Toggling on mid-game** only labels the moves played after that.
