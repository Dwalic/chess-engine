# 09 · Move variety (MoveVarietyCp / MoveVarietySeed)

A normal alpha-beta engine is **deterministic**: same position, same
settings, same move, every game. That makes games against it repetitive.
*Move variety* lets the engine pick **at random among the moves that are
almost as good as the best one** ("within N centipawns"), so it plays
different but still sound games.

Everything below describes branch `chess-engine-v2` and was checked in:

| File | Part |
|---|---|
| `search/include/search/basic_search.hpp` | `SearchLimits::varietyCp`, `SearchLimits::varietyRng`, `MaxMoveVarietyCp`, `SearchResult::trueBestMove`, `SearchResult::varietyCandidates` |
| `search/src/basic_search.cpp` | `searchIterative` (time reserve, the extra pass, the random pick), `Searcher::varietyCandidates` |
| `search/include/search/uci.hpp`, `search/src/uci.cpp` | UCI options, random generator and seeding, the `info string variety` line |
| `engine_ui/move_variety.hpp` | GUI presets and helpers (header only, no Win32) |
| `engine_ui/chess_app.hpp`, `engine_ui/chess_app.cpp` | The **Variety** button and how the setting reaches the engine process |
| `tests/move_variety_tests.cpp` | Test suite `chess_move_variety` |

See also: [03_search.md](03_search.md) (the normal search),
[05_uci_and_options.md](05_uci_and_options.md) (all UCI options),
[06_gui_app.md](06_gui_app.md) (the app), [07_move_classifier.md](07_move_classifier.md)
(why the classifier is not affected), [12_known_limits.md](12_known_limits.md).

---

## 1. The idea in one paragraph

First the engine runs its **normal search** exactly as without variety and
gets the best move *B* with score *S* at depth *D*. Then, for every other
legal root move, it asks one cheap yes/no question with a null-window
search at the same depth *D*: "does this move score at least *S − N*?"
Every move that answers yes, plus *B* itself, is a **candidate**. One
candidate is chosen **uniformly at random** (equal odds) and played. If
anything is unusual (mate score, only one legal move, `stop`, not enough
time) the engine simply plays *B*.

---

## 2. Settings

### 2.1 UCI options

| Option | Type | Default | Min | Max | Meaning |
|---|---|---|---|---|---|
| `MoveVarietyCp` | spin | 0 | 0 | 50 | Width *N* of the window in centipawns. **0 = off.** |
| `MoveVarietySeed` | spin | 0 | 0 | 2147483647 | Seed of the random generator. **0 = seed from the clock**; any other value gives the same sequence of picks every time. |

* The maximum 50 is the constant `MaxMoveVarietyCp` in
  `basic_search.hpp`. Values are read with `std::stoll` and clamped to the
  range; a non-number prints `info string error: bad <name> value <value>`.
* `searchIterative` clamps once more: `cp = min(limits.varietyCp, MaxMoveVarietyCp)`.
* In `handleGo` the variety fields are only filled in when
  `moveVarietyCp_ > 0`; otherwise `SearchLimits::varietyCp` stays 0 and
  nothing about the search changes (see section 7, the test proves it).

### 2.2 Random generator and seeding

* Type: `std::mt19937_64` (64-bit Mersenne Twister), member `varietyRng_`
  of `UciEngine`.
* `reseedVariety()` seeds it with `moveVarietySeed_` if that is not 0,
  otherwise with `std::chrono::system_clock::now().time_since_epoch().count()`.
* `reseedVariety()` is called:
  1. in the `UciEngine` constructor (engine start),
  2. on every `ucinewgame`,
  3. every time `MoveVarietySeed` is set.
* The same generator is used for every move of a game, so with a fixed
  seed the *n*-th pick after `ucinewgame` is always the same **as long as
  the candidate lists are the same**. Candidate lists depend on the depth
  reached, which with a time limit changes from run to run. So: a fixed
  seed is reproducible for **fixed depth** searches (`go depth N`), not for
  timed ones.
* If `searchIterative` is ever called with `varietyRng == nullptr` (not the
  case from UCI), it creates a local generator seeded from
  `std::chrono::steady_clock::now()`.
* The pick itself is `std::uniform_int_distribution<std::size_t>(0, candidates.size() - 1)`.

---

## 3. Step by step inside `searchIterative`

Code: `search/src/basic_search.cpp`, function `searchIterative`.

### Step 0 — root moves

The legal root moves are generated and ordered. With no legal move the
function returns at once (mate or stalemate, no variety).

### Step 1 — time reserve (only when variety is on and there is a deadline)

```cpp
const auto start = std::chrono::steady_clock::now();
const auto scaled = [start](auto deadline)
{ return deadline <= start ? deadline : start + (deadline - start) * 3 / 4; };
```

Both the soft and the hard deadline of the **normal search** are moved to
**75 %** of the remaining time. The last **25 %** is kept for the extra
candidate pass. The *original* hard deadline is kept for the pass itself.

What that means for the two time modes the engine knows (times are
measured from the start of `searchIterative`, which is a few microseconds
after `go`):

| Mode | Without variety | With variety (normal search) | Variety pass may run until |
|---|---|---|---|
| `go movetime T` | soft = hard = T − 20 ms | soft = hard ≈ 0.75 × (T − 20) | T − 20 ms |
| clock (`wtime`/`btime`...) | soft = hard/2, hard = budget | soft ≈ 0.375 × budget, hard ≈ 0.75 × budget | budget |
| `go depth N` / `infinite` | no deadline | no deadline (nothing scaled) | no deadline |

Example with the app's default **Think: 1s** (`go movetime 1000`): hard =
soft = 980 ms; with variety the normal search stops starting/continuing
iterations at about 735 ms and the pass has until 980 ms.

Consequence: **with variety on, a timed search usually reaches about one
ply less**, because it has 25 % less time for the normal iterations.

### Step 2 — the normal iterative deepening

Exactly the normal loop (depth 1, 2, ..., `maxDepth`), using the scaled
deadlines. Depth 1 always completes. Each completed depth prints an
`info` line. The result is the last **completed** depth: best move
`result.bestMove`, score `result.score`, depth `result.depth`.

Then:

```cpp
result.trueBestMove = result.bestMove;
```

### Step 3 — should variety be applied at all?

All four conditions must hold:

```cpp
if (variety && result.hasMove && !isMateScore(result.score) &&
    moves.size() > 1 &&
    !(limits.stop != nullptr && limits.stop->load()))
```

| Skip reason | Why |
|---|---|
| `varietyCp == 0` | Variety is off. |
| no move | No legal move (already handled in step 0). |
| **mate score** (`|score| > MateThreshold = 99000`) | Never move away from a forced mate, and never away from the best defence when getting mated. A "random" move there could turn a win into a draw or lose faster. |
| only **one legal move** | Nothing to choose from. |
| **`stop` received** | The GUI wants the move now. |

When skipped, `varietyCandidates` stays 0 and `bestMove == trueBestMove`.

### Step 4 — the candidate pass (`Searcher::varietyCandidates`)

Before the pass:

```cpp
const int cp = std::min(limits.varietyCp, MaxMoveVarietyCp);
context.aborted = false;                 // the last iteration may have hit the reduced deadline
context.deadline = limits.hardDeadline;  // full, unscaled deadline
```

The pass is called with depth = `result.depth`, threshold =
`result.score − cp`, and the best move:

```cpp
std::vector<Move> candidates{bestMove};          // best is always in, no search
for (const Move &move : moves) {
    if (move == bestMove) continue;
    make(move);
    score = -negamax(depth - 1, -threshold, -threshold + 1, 1);   // null window
    unmake(move);
    if (aborted) return {};                       // out of time / stop -> empty list
    if (score >= threshold) candidates.push_back(move);
}
```

Key points:

* **Same depth** as the reported result, so all moves are compared on
  equal terms.
* **Null-window search** `(threshold − 1, threshold)` seen from the root:
  the child is searched with window `(−threshold, −threshold + 1)`. (The
  normal root search on this branch always uses the full window; this pass
  is the only place the root uses a null window.) It cannot give
  the exact score of the move, but it answers *"score ≥ threshold?"*
  correctly for this search, and that is all variety needs. Such searches
  are much cheaper than full-window searches.
* The **transposition table is already full** from the normal search, so
  most of these scouts are quick.
* The rule is **inclusive**: a move scoring exactly *S − N* is a
  candidate. A move scoring *S − N − 1* or less is never a candidate.
* The same `Searcher` object is reused (TT, killer table), with null-move
  pruning and LMR active whenever `Quiescence` is on (see
  [03_search.md](03_search.md) §2.4), so the yes/no answer is as accurate as
  the search itself (not an exhaustive proof).
* The nodes of this pass are counted in the final `result.nodes`, but the
  `info` lines were already printed before the pass, so the GUI does not
  see them.

### Step 5 — the pick

```cpp
if (!context.aborted && !candidates.empty()) {
    result.varietyCandidates = candidates.size();
    result.bestMove = candidates[uniform(0, size-1)(rng)];
}
```

* Every candidate has the **same probability** 1 / (number of candidates).
  There is no weighting by score.
* If only the best move qualified, `varietyCandidates = 1` and the best
  move is "picked".
* If the pass was aborted (deadline or `stop`), the list is empty and the
  **true best move** is played (`varietyCandidates` stays 0). This is the
  fallback.
* `result.score` is **not** changed: it is still the score of the true best
  move.

### Step 6 — output (in `UciEngine::handleGo`)

If `result.varietyCandidates > 0`, the worker thread prints, after the
normal `info depth ...` lines and before `bestmove`:

```text
info string variety cp <N> candidates <k> best <true best move> picked <played move>
```

for example `info string variety cp 10 candidates 3 best d2d4 picked c2c4`.
Then `bestmove <played move>`.

Note: the last `info depth` line still shows the **true best** move as
`pv` and its score; the bestmove can differ from that pv by design.

---

## 4. Summary table: what gets played

| Situation | Move played | `varietyCandidates` | `info string variety` line |
|---|---|---|---|
| `MoveVarietyCp` = 0 | best | 0 | no |
| best score is a mate score | best | 0 | no |
| only one legal move | that move | 0 | no |
| `stop` before or during the pass | best | 0 | no |
| pass ran out of time | best | 0 | no |
| pass finished, only best qualifies | best | 1 | yes (`candidates 1`) |
| pass finished, k ≥ 2 candidates | random one of k | k | yes |

---

## 5. Cost

* With variety **off**: zero cost; the search is identical (same move,
  score and node count, checked by the tests).
* With variety **on** and a **fixed depth**: one extra null-window search
  per non-best root move at the same depth. Thanks to the already filled TT
  this is usually small compared with the normal search (not measured for
  this document).
* With variety **on** and a **time limit**: the normal search gets 75 % of
  the time, so it is typically about one ply shallower.

---

## 6. The app: Variety button

### 6.1 Presets (`engine_ui/move_variety.hpp`)

```cpp
constexpr std::array<int, 3> kVarietyPresetsCp{0, 5, 10};
constexpr int kDefaultVarietyCp = kVarietyPresetsCp[0];   // 0 = Off
```

| Helper | Behaviour |
|---|---|
| `nextVarietyCp(current)` | 0 → 5 → 10 → 0; any value that is not a preset goes back to 0 |
| `varietyOptionCommand(cp)` | `"setoption name MoveVarietyCp value <cp>"` |
| `varietyLabel(cp)` | `"Variety: Off"` for cp ≤ 0, else `"Variety: 5"` / `"Variety: 10"` |

The header has no Win32 code so it can be unit tested.

### 6.2 The button

* Label: `Variety: Off` (default), `Variety: 5`, `Variety: 10`.
* Position: third row of buttons in the side panel, on the right, under
  **Classify** and next to **Flip board** and **Board: <theme>** (layout code
  in `ChessApp` layout, "Flip | Theme | Variety share the third row").
* Always enabled (`isButtonEnabled` only ever disables **Undo**). With
  *Opponent: Human* it has no effect because no engine plays.
* Clicking calls `ChessApp::cycleVariety()`, which only changes
  `engineVarietyCp_` and redraws the panel. Nothing is sent at that moment.

### 6.3 How the value reaches the engine

The app keeps two numbers (`chess_app.hpp`):

| Member | Meaning |
|---|---|
| `engineVarietyCp_` | What the button shows (default `kDefaultVarietyCp` = 0) |
| `engineVarietySent_` | What the current engine process has (starts at 0) |

In `ChessApp::maybeStartEngine()` (called when it is the engine's turn):

1. If `engineVarietyCp_ != engineVarietySent_`, the command string
   `setoption name MoveVarietyCp value <cp>` is prepared and
   `engineVarietySent_` is updated.
2. The engine thread sends that `setoption` (if any) **right before** the
   `position fen <start FEN> moves ...` and `go movetime <think time>`
   commands of that move.

So:

* With Variety left at **Off nothing extra is ever sent**.
* A change applies from the **next engine move**; a search already running
  keeps the old value.
* `ChessApp::startEngine()` starts a **fresh engine process** for every
  opponent mode (Basic search / NNUE) and resets `engineVarietySent_ = 0`,
  because a new process starts with `MoveVarietyCp` 0. If the button says
  5 or 10, the value is sent again before the first move of the new process.
* The app **never sends `MoveVarietySeed`**, so the engine seeds from the
  clock: at process start and again on every `ucinewgame` (the app sends
  `ucinewgame` when it starts an engine and on **New game**). Picks are
  therefore different every game.
* Variety works the same for both engine opponents (Basic search and
  NNUE), because both are the same `basic_search.exe` process.

### 6.4 The move classifier is not affected

The classifier (Classify button) runs its **own in-process searches** with
`analyzeMove` and fresh `SearchLimits`, where `varietyCp` is always 0. It
always compares your move with the engine's **true** best move. Variety
only changes what the opponent process plays. See
[07_move_classifier.md](07_move_classifier.md).

---

## 7. Tests: `tests/move_variety_tests.cpp` (ctest name `chess_move_variety`)

The suite prints `All move variety tests passed` and returns 0 on success.
All searches are shallow fixed depths (the file says it runs in well under
a second). Each helper search first calls `clearSearchState()` so results do
not depend on earlier tests.

Seven "quiet" test positions are used (`kQuietFens`): the start position,
a Queen's Gambit Declined position, a Ruy Lopez position, a closed
middlegame, a pawn ending, a knights ending and a bare kings position.

| # | Test function | What it checks |
|---|---|---|
| 1 | `varietyOffTests` | For each quiet FEN at depth 6: variety 0 gives **exactly** the normal search (same best move, score, node count, depth), `varietyCandidates == 0`, `trueBestMove == bestMove`. With variety 5 (seed 1) the true best move and score are unchanged and variety was applied (`varietyCandidates ≥ 1`) unless the score is a mate. |
| 2 | `windowTests` | Switches all three search options off (`TranspositionTable`, `Quiescence`, `RepetitionDetection`), which also turns off killers, null move and LMR: plain fixed-depth alpha-beta, so every root move can be scored exactly and independently. For each FEN at depth 3 it computes the exact score of every root move, builds the exact expected candidate set (score ≥ best − 5), then runs variety 5 with seeds 1..200 and checks: search score = exact best, true best move really is a best move, every pick is within 5 cp, the candidate count equals the exact set size, and **every expected candidate was picked at least once** over the 200 seeds. At least 2 positions must actually offer more than one candidate. Options are restored afterwards. |
| 3 | `mateTests` | Four positions with mate scores (Ra8# mate in 1, scholar's mate Qxf7# with many quiet alternatives, a K+R mate in 2, and Black getting mated in 2). For widths 5, 10 and 50 and seeds 1..8 the move must equal the normal best move and `varietyCandidates` must be 0. All four must really have mate scores, and the mate in 1 with variety 10 must play `a1a8`. |
| 4 | `uciTests` | `uci` lists `option name MoveVarietyCp type spin default 0 min 0 max 50` and `option name MoveVarietySeed type spin default 0`. A full UCI session (seed 12345, width 10, six times `ucinewgame` + QGD position + `go depth 6`) run twice gives the **same bestmoves** both times. With the default settings no output line contains the word `variety`. |
| 5 | `guiHelperTests` | Default is Off; the cycle is 0 → 5 → 10 → 0 and 7 → 0; labels `Variety: Off/5/10`; `varietyOptionCommand(5)` is `setoption name MoveVarietyCp value 5`. |

Run only this suite from a build folder:

```bash
ctest --test-dir cmake-build-docs -R chess_move_variety --output-on-failure
```

(Build instructions: [10_testing_and_build.md](10_testing_and_build.md).)

---

## 8. Limitations

* **Coarse piece-square scores.** With the default evaluation (no
  `EvalFile`) many quiet moves differ by more than 5–10 cp or are scored
  identically in big steps, so in quiet openings variety 10 often finds
  only one candidate. With an NNUE net the scores are finer and there are
  usually more candidates.
* **Equal odds.** A move 9 cp worse is as likely as the best move. There is
  no softmax or score weighting.
* **Scores are relative to one search depth.** "Within N cp at depth D" is
  only as reliable as the depth-D search; with null-move pruning, LMR and
  quiescence, a move just outside
  the window at depth D may be fine at depth D + 1 and vice versa.
* **About one ply less** in timed searches when variety is on.
* **Reproducibility** with a fixed seed only for fixed depth searches.
* **Variety is never used near mates**, which is intended, but it also
  means that once a mate is found the play becomes deterministic again.
* **No exact score of the played move** is reported. The info line shows
  the score and pv of the true best move.

These are also listed in [12_known_limits.md](12_known_limits.md).
