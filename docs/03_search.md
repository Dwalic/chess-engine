# 03 Search

This chapter explains how the engine picks a move: the iterative deepening
loop, the alpha-beta (negamax) search, the transposition table, the
quiescence search, move ordering, every pruning / reduction / extension, draw
and mate handling, time management, stopping and node counting.

Everything here was read from the code at commit `ecffeb3`:

| File | What it holds |
|---|---|
| `search/include/search/basic_search.hpp` | Public API: `PieceValue`, `SquareWeight`, `MateScore`, `SearchResult`, `SearchLimits`, `SearchOptions`, `searchBestMove`, `searchIterative`, helpers |
| `search/src/basic_search.cpp` | The search itself (`Searcher` class, TT, quiescence, root loop) |
| `search/include/search/search_board.hpp` | `SearchBoard` (fast make/unmake board), `MoveList`, Zobrist keys, incremental psq score, NNUE accumulator stack |
| `search/src/uci.cpp` | Turns a UCI `go` command into `SearchLimits` (time management) and prints `info` lines |

Related chapters: board and move generation in
[02_board_and_movegen.md](02_board_and_movegen.md), evaluation (psq and NNUE)
in [04_evaluation.md](04_evaluation.md), UCI commands and options in
[05_uci_and_options.md](05_uci_and_options.md), move variety in
[09_move_variety.md](09_move_variety.md), terms in
[13_glossary.md](13_glossary.md).

> Note: the comment at the top of `basic_search.hpp` still describes "a
> deliberately simple beginner engine ... plain negamax + alpha-beta to a fixed
> depth". That was the starting point. The code today is a full iterative
> deepening PVS search with a transposition table, quiescence and the
> selective search features below; the file comment was never updated.

---

## 1. Big picture

```
UCI "go ..."  (uci.cpp, handleGo)
   │  builds SearchLimits: maxDepth, softDeadline, hardDeadline, stop flag,
   │  game history (for repetitions), varietyCp / varietyRng
   ▼
searchIterative(position, limits, onIteration)        (basic_search.cpp)
   │  rootMoves(): legal moves (chess::MoveGenerator), sorted MVV-LVA
   │  Searcher: one SearchBoard, TT generation bump, killers/history = 0
   │
   │  for depth = 1, 2, ... maxDepth:
   │      searchRoot(moves, depth)  ── full window, PVS over root moves
   │          └─ negamax(depth-1, ...)   recursive alpha-beta
   │                 ├─ TT probe / cutoff
   │                 ├─ reverse futility, (razoring: off), null move
   │                 ├─ hash move → captures → killers → quiets (history)
   │                 │     with futility, late move pruning, LMR, check ext.
   │                 └─ at depth 0: quiesce()  captures only (+ evasions)
   │      info line, mate-found early exit, best move moved to the front
   │
   │  optional move variety pass (MoveVarietyCp > 0)
   ▼
SearchResult { bestMove, score, nodes, depth, trueBestMove, varietyCandidates }
   ▼
"bestmove e2e4"
```

The search is **single threaded**. In the UCI engine it runs on one worker
`std::thread` so that the main thread can still read `stop`, `isready` and
`quit` while it thinks.

---

## 2. Public data structures

### 2.1 Constants (`basic_search.hpp`)

| Name | Value | Meaning |
|---|---|---|
| `PieceValue` | None 0, Pawn 100, Knight 320, Bishop 330, Rook 500, Queen 900, King 0 | Material in centipawns, indexed by `chess::PieceType` |
| `SquareWeight[64]` | 90 … 110 (percent) | Positional multiplier per square (see 04_evaluation.md) |
| `MateScore` | `100000` | Score of "side to move is checkmated now" (negated) |
| `MateThreshold` | `MateScore - 1000` = `99000` | Any \|score\| above this is a mate score |
| `MaxMoveVarietyCp` | `50` | Largest accepted `MoveVarietyCp` |
| `DefaultHashMb` | `16` | Default transposition table size in MB |

Private constants inside `basic_search.cpp`:

| Name | Value | Meaning |
|---|---|---|
| `Infinity` | `MateScore + 1` = `100001` | Window bound bigger than any score |
| `MaxPly` | `128` | Deepest ply (normal + quiescence). At ply ≥ 127 the node just returns its static score |
| `HistoryLimit` | `1 << 20` = `1048576` | History entry cap; when one entry passes it the whole table is halved |
| `NoEval` | `-Infinity` = `-100001` | "Static eval not computed" marker (in check, or not needed) |
| NNUE clamp | `±20000` | NNUE scores are clamped so they stay far from the mate range |

### 2.2 `SearchResult`

| Field | Type / default | Meaning |
|---|---|---|
| `hasMove` | `bool`, `false` | False when the root has no legal move (mate or stalemate) |
| `bestMove` | `chess::Move{}` | The move to play (may be the variety pick) |
| `score` | `int`, `0` | Score from the side to move's view, in cp or a mate score. With variety on it is still the score of the *true* best move |
| `nodes` | `uint64_t`, `0` | Positions visited (see §11) |
| `depth` | `int`, `0` | Depth of the deepest *completed* iteration |
| `trueBestMove` | `chess::Move{}` | Best move of the normal search (same as `bestMove` when variety is off / not applied) |
| `varietyCandidates` | `int`, `0` | Size of the candidate set the variety pick came from; 0 when variety was off or not applied |

### 2.3 `SearchLimits` (input to `searchIterative`)

| Field | Default | Meaning |
|---|---|---|
| `maxDepth` | `64` | Deepest iteration (clamped to at least 1) |
| `hardDeadline` | none | The running iteration is abandoned when reached |
| `softDeadline` | none | No new iteration is started after this point |
| `stop` | `nullptr` | External stop flag (UCI `stop`), polled during the search |
| `history` | empty | Positions played before the root, oldest first, for repetition detection |
| `varietyCp` | `0` | Move variety window in cp (0 = off) |
| `varietyRng` | `nullptr` | Random generator for the variety pick; `nullptr` = a clock-seeded one |

### 2.4 `SearchOptions` (the feature switches)

All search features can be switched off one by one (UCI `setoption`) so their
value can be measured. They are stored in one global (`mutableOptions()`), read
with `searchOptions()` and written with `setSearchOptions()`. Each `Searcher`
**copies** the options when it is created, so changing an option during a
search does not affect the running search.

| Field | UCI name | Default | Section |
|---|---|---|---|
| `killerMoves` | `KillerMoves` | true | §6.3 |
| `historyHeuristic` | `HistoryHeuristic` | true | §6.4 |
| `transpositionTable` | `TranspositionTable` | true | §5 |
| `principalVariationSearch` | `PVS` | true | §4.3 |
| `quiescence` | `Quiescence` | true | §8 |
| `deltaPruning` | `DeltaPruning` | true | §8.2 |
| `repetitionDetection` | `RepetitionDetection` | true | §9.2 |
| `nullMove` | `NullMove` | true | §7.3 |
| `lateMoveReductions` | `LMR` | true | §7.7 |
| `lateMovePruning` | `LateMovePruning` | true | §7.5 |
| `futilityPruning` | `Futility` | true | §7.4 |
| `reverseFutility` | `ReverseFutility` | true | §7.1 |
| `razoring` | `Razoring` | **false** | §7.2 |
| `checkExtension` | `CheckExtension` | true | §7.6 |

A UCI check option is turned on by the value `true`, `1` or `on`; anything
else turns it off. Option names are case insensitive.

The header documents an important property: **with every feature switched
off, the search is the plain fixed-depth alpha-beta and returns exactly the
same moves, scores and node counts as the original basic search** (the
`SearchBoard` generates moves in the same order as `chess::MoveGenerator`). The
selective features (null move, LMR, LMP, futility, reverse futility, razoring,
check extension) *do* change the result of a fixed-depth search – that is
their purpose.

---

## 3. The two entry points

### 3.1 `searchIterative(position, limits, onIteration)` – the real one

Used by the UCI `go` command and by the move classifier
(`search/src/move_classifier.cpp`, see [07_move_classifier.md](07_move_classifier.md)).

Pseudo-code (faithful to `basic_search.cpp`):

```text
result = {}
moves = rootMoves(position, result)          // legal moves, MVV-LVA sorted, result.nodes = 1
if moves empty: return result                // score = -MateScore if in check else 0, hasMove = false

maxDepth = max(limits.maxDepth, 1)
soft, hard = limits deadlines
if varietyCp > 0:                            // keep last 25% of the time for the variety pass
    soft = start + (soft - start) * 3/4      // only if the deadline is still in the future
    hard = start + (hard - start) * 3/4

context.stop = limits.stop
searcher = new Searcher(position, limits.history, context)   // TT generation +1

for depth = 1 .. maxDepth:
    if depth > 1:
        if stop flag set or now >= soft or now >= hard: break
        context.deadline = hard              // depth 1 runs without a deadline
    searcher.searchRoot(moves, depth, result)
    if context.aborted: break                // unfinished iteration is thrown away
    result.nodes = 1 + context.nodes
    onIteration(depth, result)               // UCI prints the info line here
    if isMateScore(result.score) and MateScore - |result.score| <= depth: break
    rotate result.bestMove to the front of moves   // searched first next iteration

result.trueBestMove = result.bestMove
if varietyCp > 0 and hasMove and not mate score and moves.size() > 1 and not stopped:
    ... variety pass (see 09_move_variety.md)
result.nodes = 1 + context.nodes
return result
```

Key facts:

* **Iterative deepening.** Depth 1, 2, 3 … each a complete new search. The
  result of the *deepest fully completed* iteration is returned; a partially
  searched iteration is discarded (no "use the best move found so far in the
  aborted iteration").
* **Depth 1 always runs without a deadline** so there is a move to play even if
  the time has already run out. (Caveat: the external stop flag *is* polled
  during depth 1 – see §10.)
* **Previous best move first.** After each iteration the best root move is
  moved to the front with `std::rotate`; the other root moves keep their
  relative order (initially the MVV-LVA order from `rootMoves`).
* **Mate early exit.** When the score is a mate score and the number of plies
  to mate (`MateScore - |score|`) is ≤ the depth just searched, deeper
  searches cannot find a shorter mate, so the loop stops.
* **No aspiration windows.** Every iteration searches the root with the full
  window (−Infinity, +Infinity).

### 3.2 `searchBestMove(position, depth)` – fixed depth

Used by the console command `basic_go` (default depth 3) and by tests.

* `depth` is clamped to ≥ 1.
* No time limit, no stop flag, **no game history** (so no repetition with the
  moves before the root).
* When the transposition table is on, it still runs depths 1 … depth-1 first
  (to fill the TT with good moves) and returns the result of the requested
  depth. With the TT off it searches only the requested depth.
* `result.nodes` = 1 (root) + all nodes of all iterations.

### 3.3 `rootMoves`

```text
moves = chess::MoveGenerator::generateLegalMoves(position)
result.nodes += 1
if empty: result.score = in check ? -MateScore : 0
else:     orderMoves(position, moves)   // std::stable_sort by orderingKey, descending
```

`orderingKey` (root only):

| Move | Key |
|---|---|
| Capture | `10 * PieceValue[victim] - (int)attackerType` (attacker type: Pawn 1 … King 6) |
| En passant | `10 * 100 - 1 = 999` |
| Promotion | `+ PieceValue[promotion piece]` (added on top of any capture key) |
| Quiet move | `0` |

So the root order is "most valuable victim, least valuable attacker", then
promotions, then quiet moves in generation order.

---

## 4. Alpha-beta, negamax and PVS

### 4.1 Negamax

All scores are from the point of view of the side to move. A child's score is
negated when returned (`score = -negamax(...)`), and the window flips
(`-beta, -alpha`). One function therefore serves both colours.

### 4.2 The root: `searchRoot(moves, depth, result)`

```text
alpha = -Infinity, beta = +Infinity
rootDepth_ = depth; evalStack_[0] = NoEval
for each move (in order):
    make(move)
    if first move or PVS off:
        score = -negamax(depth-1, -beta, -alpha, ply=1)
    else:
        score = -negamax(depth-1, -alpha-1, -alpha, 1)        // null-window scout
        if score > alpha and not aborted:
            score = -negamax(depth-1, -beta, -alpha, 1)       // re-search full window
    unmake(move)
    if aborted: return (result untouched)
    track bestScore / bestMove; alpha = max(alpha, score)
result = {hasMove: true, bestMove, bestScore, depth}
```

The root does **not** probe or store the TT, does not prune, does not reduce
and does not extend (a root move that gives check is not extended; extensions
are decided inside `negamax`).

### 4.3 Principal Variation Search (PVS)

The first move of a node is searched with the full window. Every later move is
first searched with a **null window** `(alpha, alpha+1)`, which only answers
"is this move better than alpha?". Only if it is (and it is below beta) is it
searched again with the full window. With good move ordering most scouts fail
low and are cheap. Option `PVS` (default true); with it off every move gets the
full window.

A node is a **PV node** when `beta - alpha > 1` (full window), otherwise a
non-PV (null window) node. Most pruning is only allowed in non-PV nodes.

### 4.4 `negamax(depth, alpha, beta, ply, allowNull = true)` – step by step

This is the order of operations in the code:

1. **Horizon.** If `depth <= 0` and `Quiescence` is on → return `quiesce(alpha, beta, ply)`.
2. `++nodes`; poll the abort condition (every 1024 nodes, §10). If aborted → return 0 (the caller throws it away).
3. `inCheck = board.inCheck()`.
4. **Leaf / limits.** If `depth <= 0` (only when quiescence is off), or the
   fifty-move counter is ≥ 100, or `ply >= MaxPly - 1` (127) → return
   `staticScore()` (§9.1).
5. **Repetition.** If `RepetitionDetection` and the position repeated → return 0.
6. `pvNode = beta - alpha > 1`, remember `alphaOriginal`.
7. **TT probe** (§5): take the stored move as hash move; if the stored depth ≥
   `depth` and the bound allows it → return the stored score.
8. **Static eval** (only if not in check and at least one of reverse futility,
   razoring, null move, futility, LMP is enabled): `staticEval = evaluateBoard()`,
   stored in `evalStack_[ply]`. `improving` = `ply >= 2` and both evals known
   and `staticEval > evalStack_[ply-2]` (better than after our own previous move).
9. **Whole-node pruning** (only non-PV, not in check, `|beta| < MateThreshold`):
   reverse futility → razoring (off) → null move (§7.1–7.3).
10. **Move loop** in four stages (§6): hash move, noisy moves, killers, quiet
    moves. Each move goes through `tryMove()` which applies futility pruning,
    late move pruning, check extension, LMR and PVS (§7.4–7.7).
11. A beta cutoff returns immediately through `finish(..., BoundLower)`.
12. If no legal move was searched: `inCheck ? -(MateScore - ply) : 0`
    (mate / stalemate).
13. Otherwise `finish(best, bestMove, depth, ply, best > alphaOriginal ? BoundExact : BoundUpper)`.

`finish()` stores the result in the TT (unless the search was aborted) and
returns `best`. This is **fail-soft**: `best` can lie outside the window.

### 4.5 `tryMove(move, quiet, killer)` – one move inside a node

```text
prunable = quiet and legalMoves > 0 and best > -MateThreshold
           and (futile or (lateMovePrune and quietMoves >= lateMoveLimit))
make(move)
givesCheck = (CheckExtension or LMR or lateMovePrune or futile) and board.inCheck()
if prunable and not givesCheck:
    unmake; quietMoves++; return no-cutoff            // skipped, not counted as a node
if quiet: quietMoves++
extend   = CheckExtension and givesCheck and ply < 2 * rootDepth_
newDepth = depth - 1 + (extend ? 1 : 0)
reduction = LMR formula (§7.7) or 0

if legalMoves == 0:                                   // first legal move
    score = -negamax(newDepth, -beta, -alpha, ply+1)
else:
    fullDepth = true
    if reduction > 0:
        score = -negamax(newDepth - reduction, -alpha-1, -alpha, ply+1)
        fullDepth = score > alpha and not aborted
    if fullDepth and PVS off:  score = -negamax(newDepth, -beta, -alpha, ply+1)
    elif fullDepth:
        score = -negamax(newDepth, -alpha-1, -alpha, ply+1)
        if alpha < score < beta and not aborted:
            score = -negamax(newDepth, -beta, -alpha, ply+1)
unmake; legalMoves++
if aborted: return cutoff (to unwind fast)
update best / bestMove / alpha
if alpha >= beta:
    if quiet: rememberQuietCutoff(move, depth, ply)   // killers + history
    return cutoff
```

Notes:

* "quiet" means: no capture, no promotion (castling counts as quiet) – see
  `SearchBoard::isQuiet`. Captures and promotions are never pruned or reduced.
* The first legal move of a node is never pruned (`legalMoves > 0` is
  required), and nothing is pruned while every move so far loses to a mate
  (`best > -MateThreshold`).
* Moves that give check are never pruned by futility / LMP and never reduced.
* To know whether a move gives check the move is made first; a pruned move is
  then immediately unmade. Such a move does **not** increase the node counter.

---

## 5. Transposition table (TT)

### 5.1 Zobrist keys

`SearchBoard` keeps a 64-bit Zobrist key, updated incrementally in `make()` /
`unmake()`. The random numbers are fixed (generated at compile time with
splitmix64 from the seed `0x9E3779B97F4A7C15`):

* `piece[16][64]` – one key per piece code (type | colour << 3) and square
* `castling[16]` – one key per castling-rights combination
* `enPassantFile[8]` – only when an en passant capture is actually possible
  (a pawn of the side to move stands next to the target square)
* `blackToMove`

Because a useless en passant square is dropped, positions that differ only by
it get the same key – needed for correct repetition detection.

### 5.2 Entry layout (16 bytes, `static_assert`ed)

| Field | Type | Content |
|---|---|---|
| `key` | `uint64_t` | Full Zobrist key (used to verify the slot) |
| `score` | `int32_t` | Score, mate scores stored relative to the node (§5.6) |
| `move` | `uint16_t` | Best move, packed; 0 = none |
| `depth` | `uint8_t` | Remaining depth of the search that stored it (≥ 0) |
| `boundAndGeneration` | `uint8_t` | `bound | generation << 2` |

Bound values: `BoundUpper = 1` (fail low, real score ≤ stored),
`BoundLower = 2` (fail high, real score ≥ stored), `BoundExact = 3`.

Packed move (16 bits): bits 0–5 `from`, 6–11 `to`, 12–13 move type
(Normal 0, Promotion 1, EnPassant 2, Castling 3), 14–15 promotion piece minus
Knight (N 0, B 1, R 2, Q 3). The value 0 (a1→a1, Normal) means "no move".

### 5.3 Size

* `setHashSizeMb(mb)` clamps to **1 … 4096 MB** and allocates the largest
  power-of-two number of entries that fits: `entries * 16 bytes <= mb MiB`.
* Default 16 MB → 2^20 = 1,048,576 entries. The UCI engine allocates it in its
  constructor; a bare `searchIterative` call allocates the default on first use.
* Index = `key & (entries - 1)` (low bits of the key). One entry per slot, no
  buckets.

### 5.4 Generations ("clearing" without touching memory)

Each entry carries a 6-bit generation. Every new `Searcher` (= every
`searchIterative` / `searchBestMove` call) calls `newSearch()`, which
increments the generation (mod 64; on wrap to 0 the table is really cleared).
`probe()` only returns entries of the current generation.

**Consequence:** the TT is *not* reused between two `go` commands – each search
starts with an effectively empty table. It is shared between the iterations of
one search (that is where it pays off) and with the variety pass.
`ucinewgame` calls `clearSearchState()`, which zero-fills the whole table.

### 5.5 Probe and store rules

Probe (in `negamax`, after the repetition check, also in PV nodes):

```text
entry = slot for key; valid if entry.key == key and generation matches
if entry.move != 0: hashMove = entry.move           // used even if depth is too low
if entry.depth >= depth:
    s = scoreFromTT(entry.score, ply)
    if bound == Exact or (bound == Lower and s >= beta) or (bound == Upper and s <= alpha):
        return s
```

Store (`finish()`, never when the search was aborted):

* Beta cutoff → `BoundLower` with the cutoff move.
* All moves failed low → `BoundUpper` with move 0 (an existing move of the same
  position from this search is kept).
* Otherwise → `BoundExact` with the best move.
* Replacement: **always replace**, except when the slot already holds the same
  position from this generation with a *greater* depth and the new bound is not
  exact.

The quiescence search neither probes nor stores the TT. The root position is
not stored.

### 5.6 Mate scores in the TT

A mate score means "mate in N plies *from the root*". Stored in the TT it must
mean "from this node", otherwise it would be wrong when the same position is
reached at another ply:

* `scoreToTT`: `score + ply` if `score > MateThreshold`, `score - ply` if
  `score < -MateThreshold`, else unchanged.
* `scoreFromTT`: the reverse (`- ply` / `+ ply`).

---

## 6. Move ordering

Good ordering makes alpha-beta cut early. Inside `negamax` the moves come in
four stages. Moves are generated pseudo-legal by `SearchBoard` and tested with
`isLegal()` (pin / check test without making the move) just before they are
searched.

### 6.1 Stage 0 – hash move

The TT move, if it passes `isPseudoLegal()` and `isLegal()` (a hash collision
could give a nonsense move). It is skipped in later stages.

### 6.2 Stage 1 – noisy moves (captures, en passant, promotions)

`generateNoisy()` then a stable insertion sort (`sortByKey`) by descending key:

| Move | Key (`SearchBoard::OrderValue = {0,100,320,330,500,900,0}`) |
|---|---|
| Piece capture | `10 * OrderValue[victim] - attackerType` (Pawn 1, Knight 2, Bishop 3, Rook 4, Queen 5, King 6) |
| Pawn capture | `10 * OrderValue[victim] - 1` |
| En passant | `10 * 100 - 1 = 999` |
| Promotion | capture key (or 0) `+ OrderValue[promo]`: Q +900, R +500, B +330, N +320 |

Examples: PxQ = 8999, QxQ = 8995, NxR = 4998, PxP = 999, quiet queen
promotion = 900. Ties keep generation order. There is no SEE: losing captures
like QxP (defended) are still tried early (key 995).

### 6.3 Stage 2 – killer moves

Two killers per ply (`killers_[MaxPly][2]`). A killer is a quiet move that
caused a beta cutoff at the same ply elsewhere in the tree. It is tried only if
it is still quiet, pseudo-legal and legal here, and is not the hash move.

Update on a quiet cutoff (`rememberQuietCutoff`): if the move is not already
`killers[ply][0]`, then `killers[1] = killers[0]; killers[0] = move`.

### 6.4 Stage 3 – remaining quiet moves by history

`generateQuiet()`; with `HistoryHeuristic` on, each move gets the key
`history_[side][from][to]` and is sorted (descending, stable); otherwise
generation order. The hash move and the killers are skipped.

History update on a quiet cutoff: `history[side][from][to] += depth * depth`
(depth = remaining depth of the node). If that entry exceeds `HistoryLimit`
(2^20) the **whole** table is halved, which keeps values bounded and makes
recent cutoffs count more.

Killers and history live inside the `Searcher`, so they start at zero at the
beginning of every search and are kept across the iterations of that search.

---

## 7. Selective search: pruning, reductions, extensions

None of these is used at the root. The whole-node prunings (7.1–7.3) need a
non-PV node, not in check, a static eval, and a beta that is not a mate score.

### 7.1 Reverse futility pruning (static null move) – `ReverseFutility`, on

```text
if depth <= 7 and staticEval - margin * depth >= beta:  return staticEval
margin = 70 if improving else 90
```

| depth | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|
| margin (not improving) | 90 | 180 | 270 | 360 | 450 | 540 | 630 |
| margin (improving) | 70 | 140 | 210 | 280 | 350 | 420 | 490 |

Idea: we are so far above beta that even losing `margin` per remaining ply
would still be a cutoff.

### 7.2 Razoring – `Razoring`, **off by default**

```text
if Quiescence on and depth <= 3 and staticEval + 250 * depth < alpha:
    score = quiesce(alpha, alpha+1, ply)
    if score <= alpha: return score
```

Off because the quiescence search has no quiet checks and delta pruning skips
checking captures, so razoring missed mates (the header names WAC.001, a mate
in 2, missed at depth 7). It is kept only as a test option. Do not turn it on.

### 7.3 Null move pruning – `NullMove`, on

Conditions: `allowNull` (the parent was not a null move), `depth >= 3`,
`staticEval >= beta`, and the side to move has a knight, bishop, rook or queen
(`hasNonPawnMaterial()` – a zugzwang guard for pawn endings).

```text
R = 3 + depth / 4 + min((staticEval - beta) / 200, 3)
makeNull()                                   // pass the turn
score = -negamax(depth - 1 - R, -beta, -beta + 1, ply + 1, allowNull = false)
unmakeNull()
if score >= beta:
    if score >= MateThreshold: score = beta  // do not trust a mate found after a pass
    if depth < 10: return score
    verified = negamax(depth - R, beta - 1, beta, ply, allowNull = false)   // verification
    if verified >= beta: return score
// otherwise continue with the normal move loop
```

| depth | 3 | 4–7 | 8–11 | 12–15 | 16+ |
|---|---|---|---|---|---|
| base R (`3 + depth/4`) | 3 | 4 | 5 | 6 | 7… |

Plus 0 / 1 / 2 / 3 when `staticEval - beta` is 0–199 / 200–399 / 400–599 /
600+. At depth 3 the null search depth is −1 or less, so it drops straight
into quiescence.

`makeNull()` pushes the key into the history, removes the en passant square,
flips the side to move and **resets the fifty-move counter to 0**, so
repetition detection does not look back across the null move. The NNUE
accumulator is untouched (the pieces did not change).

### 7.4 Futility pruning – `Futility`, on

Decided once per node:

```text
futile = non-PV and staticEval known and depth <= 6
         and staticEval + 100 + 100 * depth <= alpha
```

When `futile`, every quiet move that does not give check is skipped (except the
first legal move, and not while `best <= -MateThreshold`).

| depth | 1 | 2 | 3 | 4 | 5 | 6 |
|---|---|---|---|---|---|---|
| margin `100 + 100*depth` | 200 | 300 | 400 | 500 | 600 | 700 |

### 7.5 Late move pruning – `LateMovePruning`, on

```text
lateMovePrune = non-PV and not in check and depth <= 7
lateMoveLimit = improving ? 3 + depth*depth : (3 + depth*depth) / 2
skip a quiet non-checking move once quietMoves >= lateMoveLimit
```

`quietMoves` counts the quiet moves already seen in this node (searched or
pruned, including a quiet hash move and killers).

| depth | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|
| limit improving | 4 | 7 | 12 | 19 | 28 | 39 | 52 |
| limit not improving | 2 | 3 | 6 | 9 | 14 | 19 | 26 |

### 7.6 Check extension – `CheckExtension`, on

A move that gives check is searched one ply deeper (`newDepth = depth`
instead of `depth - 1`), as long as `ply < 2 * rootDepth_`. The cap stops
endless check sequences from exploding the tree. Root moves are not extended.

### 7.7 Late move reductions (LMR) – `LMR`, on

A reduction is applied when all of these hold: the move is quiet, `depth >= 3`,
at least 2 legal moves already searched in a non-PV node (3 in a PV node), the
side to move is not in check, and the move does not give check.

```text
r = LmrTable[min(depth,63)][min(legalMoves+1,63)]   // move number counted from 1
r = int(0.75 + ln(depth) * ln(moveNumber) / 2.25)   // table built once
if pvNode:   r -= 1
if killer:   r -= 1
if HistoryHeuristic and history[side][from][to] > HistoryLimit / 8 (= 131072):  r -= 1
r = clamp(r, 0, newDepth - 1)
```

Some table values (rows = depth, columns = move number):

| d \ m | 3 | 4 | 5 | 6 | 8 | 10 | 15 | 20 | 30 | 40 | 63 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 3 | 1 | 1 | 1 | 1 | 1 | 1 | 2 | 2 | 2 | 2 | 2 |
| 6 | 1 | 1 | 2 | 2 | 2 | 2 | 2 | 3 | 3 | 3 | 4 |
| 10 | 1 | 2 | 2 | 2 | 2 | 3 | 3 | 3 | 4 | 4 | 4 |
| 20 | 2 | 2 | 2 | 3 | 3 | 3 | 4 | 4 | 5 | 5 | 6 |

The reduced move is searched with a null window at `newDepth - r`. If it beats
alpha it is re-searched at full depth (null window, then full window if it
lands inside the window), see §4.5.

(The `SearchOptions` comment says killers are excluded from LMR; in the code a
killer *is* reduced, just one ply less.)

### 7.8 What is not implemented

No aspiration windows, no internal iterative deepening, no SEE (static
exchange evaluation), no singular / recapture / passed-pawn extensions, no
countermove or continuation history, no ProbCut, no multi-threading, no
MultiPV, no TT in quiescence, no quiet checks in quiescence.

---

## 8. Quiescence search

At depth 0 the static evaluation could be taken in the middle of a capture
sequence (horizon effect). `quiesce(alpha, beta, ply)` keeps searching
captures until the position is quiet.

### 8.1 Algorithm

```text
nodes++; poll abort → return 0 if aborted
inCheck = board.inCheck()
if halfmove >= 100 or ply >= MaxPly - 1: return staticScore()
if RepetitionDetection and repetition: return 0
best = -Infinity
if not inCheck:
    if no legal move: return 0                         // stalemate
    best = evaluateBoard()                             // "stand pat"
    if best >= beta: return best
    alpha = max(alpha, best)
stages: 0 = noisy moves sorted by key; 1 = quiet moves (only when in check)
for each move:
    if not inCheck and DeltaPruning and not worthSearching(move, best, alpha): skip
    if not legal: skip
    make; score = -quiesce(-beta, -alpha, ply+1); unmake
    best = max(best, score); alpha = max(alpha, score)
    if alpha >= beta: return best
if inCheck and no legal move: return -(MateScore - ply)  // checkmate
return best
```

* **Stand pat:** when not in check, the side to move may decline all captures
  and keep the static eval.
* **In check** there is no stand pat and *all* legal moves (evasions) are
  searched, so mates at the horizon are found.
* No TT, no killers, no history, no SEE, no quiet checks.

### 8.2 Delta pruning – `DeltaPruning`, on (only when not in check)

`worthSearching(move, standPat, alpha)` (here `standPat` is the current `best`,
which starts as the stand-pat score):

```text
gain = 180                                    // 20% of a queen: square weights range 90%..110%
if promotion:
    if not a queen promotion: return false    // under-promotions are skipped
    gain += 900*110/100 - 100*90/100          // = 990 - 90 = 900
gain += PieceValue[victim] * 110 / 100        // victim: pawn for en passant, none (0) for a quiet promotion
return standPat + gain > alpha
```

| Capture of | Pawn | Knight | Bishop | Rook | Queen |
|---|---|---|---|---|---|
| `gain` | 290 | 532 | 543 | 730 | 1170 |

A quiet queen promotion has gain 1080. If even this optimistic gain cannot lift
the score above alpha, the capture is skipped. The margin is exact for the psq
eval (largest possible eval change) but it ignores checks, which is one reason
razoring is unsafe. With NNUE the margin is only a heuristic.

---

## 9. Terminal positions, draws and mate scores

### 9.1 `staticScore(board, inCheck, ply)`

Used at leaves (quiescence off), at the fifty-move limit and at the ply limit:

```text
if no legal move: return inCheck ? -(MateScore - ply) : 0   // mate or stalemate
if halfmove >= 100: return 0                               // fifty-move rule
return evaluateBoard()
```

Mate is checked before the fifty-move rule, so a mate delivered on the 100th
half move still counts as mate.

### 9.2 Repetition detection – `RepetitionDetection`, on

`SearchBoard` keeps an array of earlier keys: first the game history (from
`SearchLimits::history`, max 1024), then every position on the current search
path (`make()` pushes, `unmake()` pops).

```text
isRepetition():
    stop = max(historyCount - halfmove, 0)            // nothing before the last capture / pawn move
    for i = historyCount - 4; i >= stop; i -= 2:      // same side to move, at least 4 plies back
        if keyHistory[i] == key: return true
```

**One** earlier occurrence (twofold repetition) already scores 0, both inside
the search and against the game history – the usual engine shortcut (the side
that can repeat once can repeat again). The root position itself is never
scored as a repetition (the check happens in child nodes).

The UCI front end only passes the positions since the last capture or pawn
move (`handlePosition` clears its list whenever the halfmove clock becomes 0).

### 9.3 Mate scores

* Being mated at ply `p` scores `-(MateScore - p)` = `-(100000 - p)`; giving
  mate is the negation. A shorter mate has a larger absolute value, so the
  search prefers fast mates and slow defeats.
* At the root with no legal move: `-MateScore` (mated) or `0` (stalemate).
* `isMateScore(s)`: `s > 99000 or s < -99000`.
* `mateInMoves(s)` converts to moves for UCI: `(MateScore - s + 1) / 2` when
  winning; `-((MateScore + s) / 2)` when losing.
  Example: mate in 3 plies → score 99997 → "mate 2"; mated in 2 plies →
  −99998 → "mate -1".

---

## 10. Stop handling and time checks

`SearchContext` holds `nodes`, an optional `deadline`, the `stop` pointer and
`aborted`. `shouldAbort()` is called at the start of every `negamax` and
`quiesce` node:

```text
if aborted: return true
if (nodes & 1023) != 0: return false          // look at the clock only every 1024 nodes
if stop flag set or now >= deadline: aborted = true
return aborted
```

Once `aborted` is set every node returns immediately (value 0, ignored), TT
stores are skipped, `searchRoot` leaves the result untouched, and
`searchIterative` breaks out of the iteration loop and returns the last
*completed* iteration.

* UCI `stop` → `stop_ = true`, then the main thread joins the worker. The
  worker prints `bestmove` with the last completed iteration.
* Soft deadline: checked only between iterations.
* Hard deadline: checked inside the search (every 1024 nodes) from depth 2 on.
* Caveat: the stop flag is polled from the very first node, also during
  depth 1. If `stop` arrives before depth 1 has finished (in practice only in
  the first milliseconds), no iteration is complete and the engine answers
  `bestmove 0000`. The header comment "depth 1 always completes" is only true
  for deadlines.

---

## 11. Node counting and `info` output

* `++nodes` at every `negamax` node (except a depth-0 call with quiescence on,
  which is counted by `quiesce`) and every `quiesce` node. Null move searches
  and verification searches count too.
* Moves pruned by futility / LMP (made only to test for check) are not counted.
* The root counts as 1: `result.nodes = 1 + context.nodes`.
* The count is cumulative over all iterations of one search (and includes the
  variety pass in the final result).

After every completed iteration the UCI engine prints (`infoLine` in `uci.cpp`):

```text
info depth <d> score cp <x> | score mate <n> nodes <N> nps <nps> time <ms> pv <bestmove>
```

* `nps = nodes * 1000000 / max(microseconds, 1)` – computed from microseconds
  so very short searches still get a sensible value.
* `time` is milliseconds since `go`.
* `pv` contains **only the best move**, not a full line (the engine does not
  collect a PV).
* No `seldepth`, `hashfull`, `currmove` or `multipv`.
* When the root has no legal move: `info depth 0 score mate 0 ...` (mated) or
  `score cp 0` (stalemate), then `bestmove 0000`.
* With variety applied: `info string variety cp <N> candidates <k> best <move> picked <move>`.

---

## 12. Time management (`uci.cpp`)

Constants: `DefaultGoDepth = 4`, `DefaultBasicGoDepth = 3`,
`ReserveMs = 50`, `MoveTimeMarginMs = 20`.

### 12.1 `go movetime <ms>`

```text
hard = soft = start + max(movetime - 20, 1) ms
```

### 12.2 `go wtime / btime [winc / binc] [movestogo]`

`computeTimeBudget(remaining, increment, movesToGo)` for the side to move:

```text
remaining, increment = max(…, 0)
moves     = movesToGo > 0 ? min(movesToGo, 30) : 30
base      = remaining / moves + increment * 3 / 4
available = max(remaining - 50, 0)
hardMs    = max(min(base, available / 2), 1)
softMs    = max(hardMs / 2, 1)
```

* **Hard** = the per-move budget, never more than half of what is left after a
  50 ms reserve, so one long iteration cannot lose on time.
* **Soft** = half of hard: the next iteration usually costs more than all
  previous ones together, so a new iteration is not started after half the
  budget.

Worked examples:

| Clock | base | hard | soft |
|---|---|---|---|
| 60 000 ms, no inc | 2000 | 2000 | 1000 |
| 10 000 ms + 100 inc (10+0.1) | 333 + 75 = 408 | 408 | 204 |
| 1 000 ms + 100 inc | 33 + 75 = 108 | 108 | 54 |
| 120 ms, no inc | 4 | min(4, 35) = 4 | 2 |
| 300 000 ms, movestogo 10 | 30 000 | 30 000 | 15 000 |

`movetime` wins over the clock if both are given.

### 12.3 Depth and other cases

| `go` arguments | Result |
|---|---|
| `depth n` | `maxDepth = max(n, 1)` (combined with any time limit) |
| nothing / only unsupported keywords (`nodes`, `mate`, `searchmoves`) | `maxDepth = 4` |
| `infinite` or `ponder` | no deadline, `maxDepth = 64`; `bestmove` is held back until `stop` (or `ponderhit`) |
| `movetime` or a clock without `depth` | `maxDepth = 64`, the time decides |

There is no real pondering: `ponderhit` only clears the "infinite" flag so the
running search may finish and print its move.

### 12.4 Effect of move variety on time

With `MoveVarietyCp > 0` both deadlines are pulled in to 3/4 of their distance
from the start of the search; the last 25 % is kept for the variety pass, which
runs at the same depth as the result and uses the original hard deadline. If
that pass does not finish, the true best move is played. Details in
[09_move_variety.md](09_move_variety.md).

---

## 13. How the evaluation is called

`evaluateBoard(SearchBoard&)` is the only place the search asks for a score:

```text
if board.nnueEnabled():  return clamp(board.evaluateNnue(), -20000, 20000)
else:                    return board.psqForSideToMove()
```

* The NNUE network is switched on when the `Searcher` is created:
  `board_.enableNnue(nnue::activeNetwork())`. `activeNetwork()` is non-null only
  after a successful `setoption name EvalFile value <path>`; otherwise (default,
  empty path, bad path) the piece-square evaluation is used.
* The psq score is kept **incrementally** by `SearchBoard::put/remove` (it adds
  or subtracts `Psq.value[code][sq]`), equal to `evaluateForSideToMove()` but
  without scanning 64 squares.
* With NNUE, `make()` only records the changed feature rows; the accumulator is
  updated lazily the first time a node needs its evaluation (and a king-bucket
  change rebuilds that perspective from a "finny" cache table).
* Static eval is called in: quiescence (stand pat), `staticScore` (leaves),
  and in `negamax` for the pruning decisions (only when not in check and a
  pruning feature that needs it is enabled).

Full details of both evaluations: [04_evaluation.md](04_evaluation.md).

---

## 14. The `SearchBoard` in one page

(Full details in [02_board_and_movegen.md](02_board_and_movegen.md).)

* 64-square mailbox (`board_[64]`, piece code = type | colour << 3) plus one
  bitboard per piece code and per colour, cached king squares.
* `make(move)` returns a small `Undo {captured, castling, enPassant, halfmove}`;
  `unmake(move, undo)` restores the board. The key is restored from the key
  history instead of being recomputed.
* Pseudo-legal moves are written into a fixed array `MoveList` (capacity 320,
  no heap), in exactly the order of `chess::MoveGenerator`.
* `isLegal()` tests a move without making it (king moves: is the target
  attacked; en passant: full attack test; in check: attack test; otherwise
  only a pinned piece moving off its pin line is illegal).
* `hasLegalMove()` stops at the first legal move (fast mate/stalemate test).
* A `chess::Position` "mirror" is kept in sync (pieces and side to move only).

---

## 15. Every search parameter at a glance

| Parameter | Value | Where |
|---|---|---|
| Mate score | 100000 (mate threshold 99000) | `basic_search.hpp` |
| Window infinity | 100001 | `basic_search.cpp` |
| Max ply | 128 (leaf at ply ≥ 127) | `basic_search.cpp` |
| Default max depth (`SearchLimits`) | 64 | `basic_search.hpp` |
| Bare `go` depth | 4 | `uci.cpp` |
| `basic_go` default depth | 3 | `uci.cpp` |
| Abort poll interval | every 1024 nodes | `SearchContext::shouldAbort` |
| Hash default / range | 16 MB / 1–4096 MB | `DefaultHashMb`, `resize` |
| TT entry size | 16 bytes, 1 per slot, power-of-two count | `TTEntry` |
| TT generation bits | 6 (0–63) | `newSearch` |
| Aspiration windows | none | – |
| Reverse futility | depth ≤ 7, margin 90·d (70·d improving) | `negamax` |
| Razoring | off; depth ≤ 3, margin 250·d | `negamax` |
| Null move | depth ≥ 3, R = 3 + d/4 + min((eval−beta)/200, 3), verify at depth ≥ 10 | `negamax` |
| Futility | depth ≤ 6, margin 100 + 100·d | `negamax` |
| Late move pruning | depth ≤ 7, limit 3 + d² (halved if not improving) | `negamax` |
| Check extension | +1 ply while ply < 2 × root depth | `tryMove` |
| LMR | depth ≥ 3, after 2 (non-PV) / 3 (PV) moves, r = int(0.75 + ln d · ln m / 2.25), −1 PV, −1 killer, −1 good history (> 131072) | `tryMove` |
| Killers | 2 per ply | `killers_` |
| History | += depth², halve all at > 2^20 | `rememberQuietCutoff` |
| Delta pruning | base 180 + victim·110 %, + 900 for queen promotion, under-promotions skipped | `worthSearching` |
| NNUE clamp | ±20000 cp | `evaluateBoard` |
| Time: moves to go | min(movestogo, 30), default 30 | `computeTimeBudget` |
| Time: increment share | 3/4 | `computeTimeBudget` |
| Time: reserve | 50 ms, never more than half of the rest | `ReserveMs` |
| Time: soft limit | hard / 2 | `computeTimeBudget` |
| movetime margin | 20 ms | `MoveTimeMarginMs` |
| Variety time share | search uses 3/4 of the deadlines, last 1/4 for the variety pass | `searchIterative` |
| Max `MoveVarietyCp` | 50 | `MaxMoveVarietyCp` |

---

## 16. Life of one `go wtime 60000 btime 60000`

1. `handleGo` parses the clocks: White to move, budget hard = 2000 ms, soft =
   1000 ms. `maxDepth` stays 64. `limits.history` = positions since the last
   capture / pawn move. The search starts on a worker thread.
2. `searchIterative` generates the 20 legal moves, sorts them (all quiet → keep
   generation order), creates a `Searcher` (TT generation +1, killers and
   history zero, NNUE accumulator built if a net is loaded).
3. Depth 1 runs (no deadline). `info depth 1 ...` is printed.
4. Before each later depth the clock is checked against the soft deadline
   (1000 ms). Each iteration searches the previous best move first and fills
   the TT so the next iteration orders better.
5. If an iteration is still running at 2000 ms, it is abandoned at the next
   1024-node check and thrown away.
6. The worker prints `bestmove <move>` from the deepest completed iteration.
