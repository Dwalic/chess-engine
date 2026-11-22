# 05 · UCI protocol and engine options

This chapter explains how the engine `basic_search.exe` talks to the outside
world. It covers every command the engine understands, every option it
offers, the exact text it prints, how the time for one move is worked out,
and how the threads work together.

Everything here was checked in these files:

| File | What it contains |
|---|---|
| `search/src/basic_search_main.cpp` | `main()`: the input loop (stdin or command line arguments) |
| `search/include/search/uci.hpp` | class `UciEngine`, struct `TimeBudget`, function `computeTimeBudget` |
| `search/src/uci.cpp` | the code behind every command and option |
| `search/include/search/basic_search.hpp` | `SearchLimits`, `SearchOptions`, `DefaultHashMb`, `MaxMoveVarietyCp`, mate score helpers |
| `search/src/basic_search.cpp` | `searchIterative`, `searchBestMove`, the transposition table size |
| `nnue/src/nnue.cpp` | `setActiveNetwork` / `loadNetwork` (used by the `EvalFile` option) |

Related chapters: the search itself is in [03_search.md](03_search.md), the
evaluation and NNUE files are in [04_evaluation.md](04_evaluation.md), the
move classifier is in [07_move_classifier.md](07_move_classifier.md), the
opening book is in [08_opening_book.md](08_opening_book.md) and move variety
is in [09_move_variety.md](09_move_variety.md). Words like *cp*, *PV* or
*TT* are explained in [13_glossary.md](13_glossary.md).

---

## 1. What UCI is (short version)

UCI (Universal Chess Interface) is a plain text protocol. A GUI (cutechess,
Arena, our own app `chess_engine.exe`, the lichess bot bridge) starts the
engine as a child process and writes one command per line to the engine's
standard input. The engine answers with lines on its standard output.

The usual conversation is:

1. GUI: `uci` → engine lists its name and options and ends with `uciok`.
2. GUI: `setoption ...` for every option it wants to change.
3. GUI: `isready` → engine: `readyok` (a "are you done with the last command" ping).
4. For every move: GUI sends `position ...` then `go ...`; the engine prints
   `info ...` lines while thinking and finally `bestmove <move>`.
5. GUI: `quit`.

Moves are always written in *long algebraic / UCI notation*: from square,
to square, and a promotion letter if needed, for example `e2e4`, `g1f3`,
`e7e8q`, and castling as the king move `e1g1` (see `moveToUci` in
`engine/include/chess/notation.hpp`).

---

## 2. Program start: `main()`

File: `search/src/basic_search_main.cpp`.

```text
main
 ├─ std::ios::sync_with_stdio(false)
 ├─ create search::UciEngine engine(std::cout)
 ├─ if there are command line arguments:
 │     join all arguments with spaces, split the result on ';',
 │     feed every piece to engine.handleCommand(...)
 │     (stop early if a command returns false, i.e. "quit")
 │     then handleCommand("quit") and exit
 └─ otherwise:
       read stdin line by line, handleCommand(line) for each,
       stop when it returns false (after "quit"/"exit") or stdin ends,
       then handleCommand("quit") and exit
```

So there are two ways to use the program:

* **As a UCI engine** (normal case): run it with no arguments and type or
  pipe commands.
* **One-shot from the command line**: pass the commands joined with `;`.

```bash
basic_search.exe "position startpos; basic_go depth 3"
basic_search.exe "position startpos moves e2e4 e7e5; go depth 6"
```

End of input (stdin closed) behaves exactly like `quit`: a search with a
depth or time limit still prints its `bestmove`, an infinite one is stopped
first.

When the `UciEngine` object is created (constructor in `uci.cpp`):

* the position is set to the standard starting position,
* the transposition table is allocated straight away with
  `setHashSizeMb(DefaultHashMb)` (16 MB) so the first search does not pay
  for the allocation,
* the move variety random generator is seeded (`reseedVariety()`, see
  section 6).

> Note: the comment at the top of `basic_search_main.cpp` still says
> "setoption (ignored)" and "A bare go searches to depth 4". The second part
> is true, the first is out of date: `setoption` is fully implemented (see
> section 5).

---

## 3. Threading model

The engine uses **two threads at most**:

| Thread | What it does |
|---|---|
| Main thread | Reads input lines and runs `UciEngine::handleCommand` for each one. All commands except `go` run here, start to finish. |
| Worker thread (`worker_`) | Created by `go`. Runs `searchIterative(...)`, prints the `info` lines and the `bestmove` line, then ends. |

The search itself is single threaded (no parallel search).

Important rules inside `handleCommand` (in this order):

1. A trailing `\r` is removed (so Windows CRLF input works). Empty lines are
   ignored.
2. **Commands answered even while a search runs:**
   * `isready` → prints `readyok` at once.
   * `stop` → sets the stop flag and waits until the worker has printed its
     `bestmove`.
   * `ponderhit` → clears the "infinite" flag (there is no real pondering,
     see 4.9).
   * `quit` / `exit` → if the running search is infinite it is stopped,
     otherwise it is allowed to finish; then the function returns `false` so
     `main()` exits.
3. **Every other command first waits for the running search.** If the
   search is infinite (`go infinite` / `go ponder`) it is stopped first; a
   search with a depth or time limit is simply allowed to finish. Only then
   is the new command processed. (A GUI normally sends `stop` first anyway.)

Output is protected by a mutex (`outMutex_`) and every line is flushed
immediately (`send()`), so lines printed by the worker thread and by the
main thread never get mixed up, and the GUI sees each line as soon as it is
written.

The stop flag is `std::atomic<bool> stop_`. The search polls it (together
with the clock) every 1024 nodes (`SearchContext::shouldAbort` in
`basic_search.cpp`), so it reacts within well under a millisecond.

---

## 4. Commands

### 4.1 `uci`

Switches the engine to "UCI mode" (`uciMode_ = true`, see 4.12) and prints,
exactly in this order:

```text
id name BasicSearch
id author chess-engine team
option name Hash type spin default 16 min 1 max 4096
option name KillerMoves type check default true
option name HistoryHeuristic type check default true
option name TranspositionTable type check default true
option name PVS type check default true
option name Quiescence type check default true
option name DeltaPruning type check default true
option name RepetitionDetection type check default true
option name NullMove type check default true
option name LMR type check default true
option name LateMovePruning type check default true
option name Futility type check default true
option name ReverseFutility type check default true
option name Razoring type check default false
option name CheckExtension type check default true
option name EvalFile type string default <empty>
option name MoveClassifiers type check default false
option name MoveVarietyCp type spin default 0 min 0 max 50
option name MoveVarietySeed type spin default 0 min 0 max 2147483647
uciok
```

Details:

* The 14 search switches print their **current** value (`searchOptions()`),
  not a hard coded one. In a fresh process those are the defaults of
  `struct SearchOptions` (all `true` except `razoring`), which is what is
  shown above. If you change a switch and send `uci` again, the new value is
  printed as the "default".
* `16` is `DefaultHashMb` and `50` is `MaxMoveVarietyCp`, both from
  `basic_search.hpp`.

### 4.2 `isready`

Prints `readyok`. Always answered immediately, also during a search. A GUI
uses it to wait until the engine has processed everything before it.

> Caveat: because `position` runs on the main thread, a `position` command
> with `MoveClassifiers` switched on (which runs 1 or 2 searches, see 4.5)
> delays the answer to a following `isready` until the classification is
> done.

### 4.3 `ucinewgame`

* position back to the starting position,
* game history (used for repetition detection) cleared,
* `clearSearchState()`: the transposition table is wiped (all entries set
  to empty, the table keeps its size),
* `reseedVariety()`: the move variety random generator is reseeded (from
  `MoveVarietySeed`, or from the clock if the seed is 0).

Killer moves and history tables are per search anyway (they live in the
`Searcher` object which is created fresh for every `go`).

### 4.4 `setoption name <name> [value <value>]`

Covered in detail in section 5. Parsing rules:

* Everything after `name` up to the word `value` is the option name; words
  are joined with single spaces.
* Everything after `value` is the value, again joined with single spaces
  (so several spaces in a row inside a path collapse into one).
* The name is compared **case-insensitively** (`hash`, `HASH` and `Hash`
  all work).
* For the on/off (check) options the value counts as "on" only if it is
  exactly `true`, `1` or `on` (lowercase). Anything else, including `True`
  or a missing value, means off.
* Unknown option names are silently ignored.

### 4.5 `position`

```text
position startpos [moves <m1> <m2> ...]
position fen <FEN fields...> [moves <m1> <m2> ...]
```

Step by step (`UciEngine::handlePosition`):

1. Read `startpos` or `fen`. For `fen` all words up to `moves` (or the end
   of the line) are joined back together and parsed with
   `chess::Position::fromFEN`.
   * Invalid FEN → `info string error: invalid FEN (<reason>)`; the old
     position is kept.
   * Neither `startpos` nor `fen` → `info string error: expected 'startpos' or 'fen'`.
2. If the next word is `moves`, every following word is parsed with
   `chess::parseUciMove` against the legal moves of the current position
   (castling, en passant and promotion are recognised from the position;
   promotion letters `q r b n` may be upper or lower case).
   * An illegal or malformed move → `info string error: illegal move <move>`;
     the whole command is dropped and the old position is kept.
3. While the moves are applied, the engine builds the **repetition history**:
   every position before the current one is stored, but the list is
   cleared whenever a capture or pawn move happens (half-move clock 0),
   because positions before such a move can never repeat. This list is
   given to the search (`SearchLimits::history`) so it knows about
   repetitions that happened in the real game.
4. The new position and history are stored.
5. **Only if `MoveClassifiers` is on** and at least one move was given, the
   last move is classified (see 4.5.1).

A word other than `moves` after `startpos` or the FEN is ignored.

#### 4.5.1 The `MoveClassifiers` output line

With `setoption name MoveClassifiers value true`, every `position ... moves ...`
command also judges the **last move** of the list, using the classifier from
[07_move_classifier.md](07_move_classifier.md):

1. `traceBook(start, moves)` walks the whole move list through the opening
   book ([08_opening_book.md](08_opening_book.md)). If the last move is a
   book move, `AnalyzeLimits::book` is set and no search is run.
2. Otherwise `analyzeMove(...)` runs 1 or 2 fixed depth searches (depth
   `kClassifyDepth` = 12 for the position before the move, 11 after it,
   5000 ms safety cap per search, `kClassifyMaxTimeMs`). It calls
   `clearSearchState()` first, which **wipes the transposition table** of
   the engine.
3. One line is printed, built by `describeAnalysis`:

Normal move:

```text
info string classify move <uci> class <label> rule <rule> bestmove <uci> best <score> played <score> winloss <x.xxx> given <n> sacrifice <0|1> searches <1|2>
```

Book move:

```text
info string classify move <uci> class book rule opening-book searches 0
```

If the analysis failed (illegal move or no legal moves before it):

```text
info string classify move <uci> class none
```

If an opening was reached at any point in the game, the text
` opening <ECO> <name>` is appended to the line (for example
` opening C60 Ruy Lopez`). `<score>` is written `cp <n>` or `mate <n>`,
both from the point of view of the side that moved. The possible labels are
`book brilliant best excellent good inaccuracy mistake blunder`, and the
rule names (`same-move-as-engine`, `win-chance-loss`,
`within-best-epsilon`, `keeps-fastest-mate`, `escapes-mate`, ...) are
listed in [07_move_classifier.md](07_move_classifier.md).

Notes:

* This runs **synchronously on the main thread** inside `position`, and it
  cannot be interrupted (no stop flag is passed).
* It uses the current global search switches (the ones set with
  `setoption`), never move variety.
* Because it clears the TT, the following `go` starts with an empty hash
  table.
* The app (`chess_engine.exe`) does **not** use this option; it runs the
  classifier in its own process. The option exists for testing and for
  other GUIs.

### 4.6 `go`

```text
go [depth <n>] [movetime <ms>] [wtime <ms>] [btime <ms>] [winc <ms>] [binc <ms>] [movestogo <n>] [infinite] [ponder]
```

Parsed tokens (`UciEngine::handleGo`):

| Token | Meaning | Notes |
|---|---|---|
| `depth <n>` | Search to at most `n` plies | Clamped to at least 1 |
| `movetime <ms>` | Think exactly this long | Takes priority over the clock values |
| `wtime <ms>` / `btime <ms>` | Time left on White's / Black's clock | Only the side to move's value is used |
| `winc <ms>` / `binc <ms>` | Increment per move | Default 0 |
| `movestogo <n>` | Moves until the next time control | Default 0 (= unknown) |
| `infinite` | Search until `stop` | `bestmove` is held back until `stop` |
| `ponder` | Treated exactly like `infinite` | No real pondering |

`nodes`, `mate`, `searchmoves` and any other words are **ignored**. If a
number after a keyword can not be read, 0 is used.

How the limits are built:

1. The current time is taken as the start (`Clock::now()`, a steady clock).
2. **`movetime` given:** hard deadline = soft deadline =
   start + max(movetime − 20, 1) ms. The 20 ms is `MoveTimeMarginMs`, kept
   back for process and pipe overhead.
3. **else, a clock for the side to move given:** `computeTimeBudget(clock, increment, movestogo)`
   (section 4.7) gives a soft and a hard time; both become deadlines.
4. **Depth:** if `depth` was given it becomes `maxDepth`. If there is no
   `depth`, no `movetime`, no clock and no `infinite` (a bare `go`, or for
   example `go nodes 1000`), `maxDepth = DefaultGoDepth = 4`. Otherwise
   `maxDepth` keeps its default of 64 from `SearchLimits`.
5. The stop flag pointer and the game history are put into the limits.
6. If `MoveVarietyCp` > 0, the variety width and the engine's random
   generator are added ([09_move_variety.md](09_move_variety.md)).
7. `stop_` is reset, `infinite_` is set, and the worker thread is started
   with a **copy** of the position.

Inside the worker thread:

* `searchIterative` runs depth 1, 2, 3, ... (see [03_search.md](03_search.md)).
  After every finished depth it calls back and the engine prints one
  `info` line (section 4.8).
* Depth 1 always completes, even if the deadline has already passed, so
  there is always a legal move to play if one exists.
* No new depth is started after the soft deadline; the running depth is
  abandoned at the hard deadline (or on `stop`), and the result of the last
  **completed** depth is used.
* The search also ends early when it finds a forced mate that fits inside
  the depth already searched.
* If the root position has no legal move, one `info depth 0 ...` line is
  printed (score `mate 0` if checkmated, `cp 0` if stalemate) and the
  bestmove is `0000`.
* If variety picked a move: `info string variety cp <N> candidates <k> best <true best> picked <move>`.
* For `infinite`/`ponder`, the worker then waits (sleeping 1 ms at a time)
  until `stop` arrives (or `ponderhit` clears the infinite flag).
* Finally: `bestmove <move>`.

There is **no `ponder <move>` part** in the bestmove line, and the engine
never prints `info currmove`, `seldepth`, `hashfull` or a multi-move PV.

### 4.7 Time management: `computeTimeBudget`

```cpp
TimeBudget computeTimeBudget(int64 remainingMs, int64 incrementMs, int movesToGo);
```

Constants: `ReserveMs = 50`.

```text
remaining = max(remainingMs, 0)
inc       = max(incrementMs, 0)
moves     = movesToGo > 0 ? min(movesToGo, 30) : 30
base      = remaining / moves + inc * 3 / 4
available = max(remaining - 50, 0)
hard      = max(min(base, available / 2), 1)
soft      = max(hard / 2, 1)
```

In words: plan to use about 1/30 of the clock (or 1/movestogo, but never
assume more than 30 moves) plus three quarters of the increment, but never
more than half of what is left after a 50 ms reserve. The soft limit is
half of the hard one, because the next iteration usually takes several
times longer than all previous ones together, so starting it late would
just waste time.

Worked examples (all integer maths):

| Clock | Inc | movestogo | base | hard | soft |
|---|---|---|---|---|---|
| 60000 ms | 0 | – | 2000 | 2000 | 1000 |
| 10000 ms | 100 | – | 333 + 75 = 408 | 408 | 204 |
| 300000 ms | 2000 | – | 10000 + 1500 = 11500 | 11500 | 5750 |
| 1000 ms | 0 | – | 33 | 33 | 16 |
| 100 ms | 0 | – | 3 | min(3, 25) = 3 | 1 |
| 60000 ms | 0 | 10 | 6000 | 6000 | 3000 |

(For 10+0.1 cutechess games this is the 10000/100 row at the start of the
game.)

### 4.8 The `info` line format

Built by `infoLine()` in `uci.cpp`, printed once per completed depth:

```text
info depth <d> score <cp N | mate N> nodes <n> nps <n> time <ms> pv <move>
```

| Field | Meaning |
|---|---|
| `depth` | The depth (plies) that just finished |
| `score cp N` | Score in centipawns **from the side to move's point of view** (positive = good for the engine) |
| `score mate N` | Forced mate: `N` > 0 means the engine mates in N moves, `N` < 0 means it gets mated in N moves (`mateInMoves()` in `basic_search.hpp`) |
| `nodes` | Positions visited so far in this search (`1 + context.nodes`) |
| `nps` | nodes × 1 000 000 / elapsed microseconds (computed from microseconds so very short searches still get a sensible number) |
| `time` | Milliseconds since `go` was received |
| `pv` | **Only the best move** at this depth, not a full line |

Mate score maths (from `basic_search.hpp`): `MateScore = 100000`, a mate
found `n` plies from the root is `MateScore − n`, and any score with an
absolute value above `MateThreshold = 99000` is a mate score. Moves to mate
are `(MateScore − score + 1) / 2` when winning and `−(MateScore + score) / 2`
when losing.

### 4.9 `stop`, `ponderhit`

* `stop`: sets the stop flag and **waits** for the worker to print
  `bestmove`. Works for every kind of search, not only infinite ones.
* `ponderhit`: there is no pondering. The command only clears the infinite
  flag, so a `go ponder` search stops waiting for `stop` and prints its
  bestmove as soon as its search has finished. (A `go ponder` without a
  clock or depth has `maxDepth = 64` and no deadline, so in practice it
  keeps searching until `stop`.) The engine does not advertise a `Ponder`
  option, so GUIs normally never send `go ponder`.

### 4.10 `quit` and `exit`

Both end the engine. An infinite search is stopped first; a search with a
limit finishes and prints its bestmove. Then `main()` returns 0.

### 4.11 `debug` and `register`

Accepted and ignored (UCI requires that they are understood).

### 4.12 Console extras (not part of UCI)

For interactive use in a terminal:

| Command | What it does |
|---|---|
| `basic_go [depth] <n>` (also `basic_go <n>`) | Fixed depth search with `searchBestMove` (default depth `DefaultBasicGoDepth` = 3). Runs on the main thread, no time limit, no stop, **no game history** (so it can not see repetitions from earlier moves) and no variety. Prints one `info` line, then `info string san <SAN move>`, then `bestmove <move>`. |
| `eval` | Prints `eval (white) <x> cp, (side to move) <y> cp` using the **piece-square** evaluation (`evaluate`, `evaluateForSideToMove`). If an NNUE net is loaded it also prints `nnue eval (side to move) <z> cp` (computed with a fresh `SearchBoard` and `evaluateNnue()`). |
| `d` | Prints the current position as a FEN string. |
| `help` | Prints a short command list. |

Unknown commands: before `uci` has been received the engine answers
`unknown command: <word> (type help)`. After `uci` they are ignored
silently, as the UCI standard requires.

---

## 5. Options (complete table)

All option names below are exactly as printed by `uci`. Name matching in
`setoption` is case-insensitive.

### 5.1 General options

| Name | Type | Default | Min | Max | Effect |
|---|---|---|---|---|---|
| `Hash` | spin | 16 | 1 | 4096 | Transposition table size in MB. See 5.3. |
| `EvalFile` | string | `<empty>` | – | – | Path to an NNUE network file. Empty = piece-square evaluation (the default). See 5.4. |
| `MoveClassifiers` | check | false | – | – | Classify the last move of every `position ... moves ...` command and print an `info string classify ...` line (4.5.1). |
| `MoveVarietyCp` | spin | 0 | 0 | 50 | 0 = off. Otherwise play a random move among the root moves that score at least *best − N* cp. Never applied with a mate score. See [09_move_variety.md](09_move_variety.md). |
| `MoveVarietySeed` | spin | 0 | 0 | 2147483647 | Seed for the variety random generator. 0 = seed from the clock. Setting it reseeds immediately. |

### 5.2 Search feature switches

These exist mainly to **measure** what each search feature is worth: switch
one off, run a fixed depth search, compare node counts and moves. With all
of them off the search is the plain fixed-depth alpha-beta of the original
basic search. What each feature does is explained in
[03_search.md](03_search.md).

| UCI name | Field in `SearchOptions` | Default | Short meaning |
|---|---|---|---|
| `KillerMoves` | `killerMoves` | true | Quiet moves that caused a cutoff at the same ply are tried right after captures |
| `HistoryHeuristic` | `historyHeuristic` | true | Other quiet moves ordered by how often they caused cutoffs |
| `TranspositionTable` | `transpositionTable` | true | Zobrist hash table: reuse results, try the stored best move first |
| `PVS` | `principalVariationSearch` | true | Null-window search for all but the first move, re-search if it beats alpha |
| `Quiescence` | `quiescence` | true | Keep searching captures (and promotions, and all moves in check) past depth 0 |
| `DeltaPruning` | `deltaPruning` | true | In quiescence, skip captures that can not raise alpha even when winning the piece, and under-promotions |
| `RepetitionDetection` | `repetitionDetection` | true | A repeated position (since the last capture/pawn move, in game or search) scores 0 |
| `NullMove` | `nullMove` | true | Null move pruning, R = 3 + depth/4 (+ up to 3 more when eval is far above beta) |
| `LMR` | `lateMoveReductions` | true | Late quiet moves searched with reduced depth (log(depth)·log(move number) table) |
| `LateMovePruning` | `lateMovePruning` | true | Depth ≤ 7, non-PV: skip quiet moves after the first 3 + depth² (halved if not improving) |
| `Futility` | `futilityPruning` | true | Depth ≤ 6, non-PV: skip quiet moves if eval + 100 + 100·depth can not reach alpha |
| `ReverseFutility` | `reverseFutility` | true | Depth ≤ 7, non-PV: return eval if it beats beta by 90·depth (70·depth when improving) |
| `Razoring` | `razoring` | **false** | Depth ≤ 3, non-PV: drop into quiescence if eval + 250·depth < alpha. Off because it missed mates (WAC.001 mate in 2 at depth 7) |
| `CheckExtension` | `checkExtension` | true | A checking move is searched one ply deeper (up to twice the root depth from the root) |

Type `check`, value `true`/`1`/`on` = on, anything else = off. The settings
are **global** (one `SearchOptions` object for the whole process), so they
also affect `basic_go` and the `MoveClassifiers` searches.

### 5.3 `Hash` in detail

```text
setoption name Hash value 64
```

* The value is read with `std::stoi`. If it is not a number:
  `info string error: bad Hash value <value>`.
* `TranspositionTable::resize` clamps it to 1..4096 MB.
* Each entry is 16 bytes (`static_assert(sizeof(TTEntry) == 16)`: 8 byte
  key, 4 byte score, 2 byte packed move, 1 byte depth, 1 byte bound +
  generation).
* The number of entries is the **largest power of two** whose total size
  fits in the requested megabytes (so the index is just `key & mask`).
  16 MB → 1 048 576 entries; 100 MB → 4 194 304 entries (64 MB used).
* If the size does not change the existing entries are kept; only the
  "generation" counter is reset.

### 5.4 `EvalFile` in detail

```text
setoption name EvalFile value C:/Users/you/CLionProjects/chess-engine/nets/nn_hka512_v1.nnue
```

What happens (`nnue::setActiveNetwork` in `nnue/src/nnue.cpp`):

1. The currently loaded net is **always dropped first**.
2. If the value is empty, `none` or `<empty>`, nothing is loaded and the
   engine prints `info string NNUE off, using the piece-square evaluation`.
3. Otherwise the file is loaded and checked (file size, magic, version /
   feature set, checksum, weight ranges; details in
   [04_evaluation.md](04_evaluation.md)).
   * Success: `info string NNUE network loaded: <path>`. Every following
     search evaluates with the net.
   * Failure: `info string error: cannot load EvalFile <path> (<reason>), using the piece-square evaluation`.
     Possible reasons in the code: `cannot open <path>`, `wrong file size ...`,
     `bad magic`, `unsupported version / feature set / size / quantisation`,
     `checksum mismatch`, `output weight ...`.

Things to know:

* A failed load does **not** keep the old net: since the old net was
  dropped in step 1, the engine is now on the piece-square evaluation.
* A **relative path** is resolved against the engine's working directory,
  which is often not the repo. Always use an absolute path (the app does
  this for you).
* Because the value is re-joined with single spaces, a path containing two
  spaces in a row would be broken. Normal paths are fine.
* Both net formats (`nets/nn512_v1.nnue` and the king bucket net
  `nets/nn_hka512_v1.nnue`) are loaded through the same option; the file
  header says which kind it is.

### 5.5 Value errors for the variety options

`MoveVarietyCp` and `MoveVarietySeed` are read with `std::stoll`. A non
number gives `info string error: bad <name> value <value>`. Numbers are
clamped: `MoveVarietyCp` to 0..50, `MoveVarietySeed` to 0..2147483647.

---

## 6. Variety random generator (summary)

`varietyRng_` is a `std::mt19937_64` owned by the `UciEngine`. It is seeded
in the constructor, on `ucinewgame`, and whenever `MoveVarietySeed` is set:
with the seed value if it is not 0, otherwise with
`std::chrono::system_clock::now().time_since_epoch().count()`. Full details
in [09_move_variety.md](09_move_variety.md).

---

## 7. Things that are easy to get wrong

1. **Only `isready`, `stop`, `ponderhit` and `quit` are handled during a
   search.** Anything else (for example a `setoption` or a new `position`)
   waits until a limited search has finished. During `go infinite` it stops
   the search first.
2. **Scores are from the side to move**, not from White. The app converts
   them to White's view itself (`toWhiteView` in `engine_ui/chess_app.cpp`).
3. **`go nodes N` is ignored** and becomes a depth 4 search.
4. **The `pv` is one move long.**
5. **`basic_go` ignores game history and the clock.** Use `go depth N` for
   a "real" search.
6. **Seeds are only reproducible with fixed depth searches.** With a time
   limit the depth reached varies from run to run, so the candidate list and
   therefore the picks vary too.

---

## 8. Example sessions (illustrative)

These sessions were **written from reading the code, not captured from a
real run**. The command and line formats are exact; numbers such as
scores, node counts and times are made up and will differ.

### 8.1 Handshake and a fixed depth search

```text
> uci
< id name BasicSearch
< id author chess-engine team
< option name Hash type spin default 16 min 1 max 4096
< ... (all option lines from section 4.1) ...
< uciok
> isready
< readyok
> ucinewgame
> position startpos moves e2e4 e7e5
> go depth 5
< info depth 1 score cp 40 nodes 31 nps 310000 time 0 pv g1f3
< info depth 2 score cp 0 nodes 160 nps 800000 time 0 pv g1f3
< info depth 3 score cp 35 nodes 900 nps 900000 time 1 pv b1c3
< info depth 4 score cp 0 nodes 3500 nps 1100000 time 3 pv b1c3
< info depth 5 score cp 30 nodes 12000 nps 1200000 time 10 pv g1f3
< bestmove g1f3
```

(`>` = sent to the engine, `<` = printed by the engine.)

### 8.2 A game with a clock (what cutechess sends)

```text
> position startpos moves d2d4 g8f6
> go wtime 9800 btime 9900 winc 100 binc 100
```

White is to move, so `wtime 9800` and `winc 100` are used:
base = 9800/30 + 75 = 401, available/2 = 4875, hard = 401 ms, soft = 200 ms.
No new depth starts after 200 ms; a running depth is cut at 401 ms.

### 8.3 Fixed time per move (what the app sends)

```text
> position fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 moves e2e4
> go movetime 1000
< info depth 1 ...
< ...
< bestmove e7e5
```

Hard and soft deadline are both 980 ms after `go`.

### 8.4 Infinite analysis

```text
> position startpos
> go infinite
< info depth 1 ...
< info depth 2 ...
< ... (keeps going) ...
> stop
< bestmove d2d4
```

### 8.5 Loading a network, good path and bad path

```text
> setoption name EvalFile value C:/Users/you/CLionProjects/chess-engine/nets/nn_hka512_v1.nnue
< info string NNUE network loaded: C:/Users/you/CLionProjects/chess-engine/nets/nn_hka512_v1.nnue
> setoption name EvalFile value nets/missing.nnue
< info string error: cannot load EvalFile nets/missing.nnue (cannot open nets/missing.nnue), using the piece-square evaluation
> setoption name EvalFile value
< info string NNUE off, using the piece-square evaluation
```

### 8.6 Move classifier output

```text
> setoption name MoveClassifiers value true
> position startpos moves e2e4
< info string classify move e2e4 class book rule opening-book searches 0 opening B00 King's Pawn Game
> position fen <some middlegame FEN> moves <move>
< info string classify move <move> class inaccuracy rule win-chance-loss bestmove <engine move> best cp 35 played cp -20 winloss 0.054 given 0 sacrifice 0 searches 2
```

(The opening name shown here is a placeholder; the real name comes from
the generated book data, see [08_opening_book.md](08_opening_book.md). The
second line has no ` opening ...` part because a game started from a FEN
outside the book never reaches a book position. The `eval` numbers in 8.8
are real piece-square values: a pawn on e4 is worth 100 × 110 / 100 = 110,
on e2 100 × 100 / 100 = 100, so 1.e4 gives White +10.)

### 8.7 Move variety

```text
> setoption name MoveVarietySeed value 12345
> setoption name MoveVarietyCp value 10
> ucinewgame
> position startpos
> go depth 6
< info depth 1 ...
< ...
< info depth 6 score cp 30 nodes ... pv d2d4
< info string variety cp 10 candidates 2 best d2d4 picked e2e4
< bestmove e2e4
```

### 8.8 Console use

```text
> position startpos moves e2e4
> d
< rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1
> eval
< eval (white) 10 cp, (side to move) -10 cp
> basic_go 4
< info depth 4 score cp ... nodes ... nps ... time ... pv ...
< info string san e5
< bestmove e7e5
```

(The exact FEN text, in particular whether the en passant square is
written, depends on `Position::toFEN`; see
[02_board_and_movegen.md](02_board_and_movegen.md).)
