# Chess Engine

A chess engine written from scratch in C++20, with:

- **`chess_engine.exe`**: a native Windows desktop app (Win32 + GDI+) to play
  chess, against a friend or against the engine.
- **`basic_search.exe`**: a UCI engine (alpha-beta search) that works in
  cutechess, Arena and other UCI GUIs.
- An optional **NNUE** evaluation (`nets/nn512_v1.nnue`). The default
  evaluation is piece-square (psq).

## Repo layout

| Folder | What is in it |
|---|---|
| `engine/` | Board, legal move generation, rules, FEN, UCI/SAN notation, `Game` |
| `engine_ui/` | The desktop app (GUI, UCI client, move navigation) |
| `search/` | `basic_search`: evaluation, search, UCI front end |
| `nnue/` | NNUE loader and inference (incremental accumulator) |
| `nets/` | Trained net `nn512_v1.nnue` |
| `tools/nnue/` | NNUE training scripts (Python) and data converter |
| `tests/` | Test programs (run with CTest) |
| `docs/` | `NNUE_ENGINE_PLAN.md`, the search + NNUE plan |
| `matches/` | PGNs of engine matches |

## Requirements

- Windows (the app uses the Win32 API)
- CMake 3.20 or newer
- MinGW-w64 GCC with C++20 support (needs `windres` for the resource file)

Notes:

- With no build type given, CMake defaults to **Release**.
- Release builds add `-mavx2` (faster NNUE). If your CPU has no AVX2,
  configure with `-DCHESS_RELEASE_ARCH=` to turn it off.
- The MinGW runtime is linked statically, so the exes run on their own.

## Build

From the repo root:

```powershell
cmake -S . -B build -G "MinGW Makefiles"
cmake --build build
```

This builds everything into `build/`, including:

- `chess_engine.exe` (the app)
- `basic_search.exe` (the UCI engine; the app needs it in the same folder)
- the test exes (see [Tests](#tests))

CLion also works: open the folder and build the `chess_engine` target.

## Run the app

```powershell
.\build\chess_engine.exe
```

- Move by drag-and-drop or click-click. Legal moves are shown as dots/rings.
- Buttons: **New game**, **Undo**, **Flip board**, **Board** colour theme,
  **Copy** / **Load** FEN (Enter in the FEN box also loads).
- Shortcuts: `Ctrl+Z` undo, `Ctrl+N` new game, `F` flip, `Esc` cancel.

### Opponent

The **Opponent** button (above New game) cycles:

**Opponent: Human → Opponent: Basic search → Opponent: NNUE → Human**

- **Human**: two players on one board.
- **Basic search**: `basic_search.exe` with the default psq evaluation.
- **NNUE**: the same engine with `nets/nn512_v1.nnue` loaded. The app finds
  the net by searching up from the exe folder, so any build folder inside the
  repo works. If the net does not load, it says so (status card + dialog)
  instead of quietly playing psq.

The engine plays the side at the top of the board. You are White by
default; press **Flip board** to play Black (the engine then moves first).
It thinks 1 second per move by default; the **Think** button next to the
opponent button cycles 1, 2, 5, 10 and 30 s (used from the next engine move).
**Undo** takes back your move and its reply.

### Move navigation

- Click a move in the move list to view the position after it.
- `←` / `→`: one move back / forward.
- `Home` / `End`: start position / latest position.
- While viewing an old position the board is view-only: new moves are only
  allowed on the latest position. The status card shows
  "Viewing ..." until you go back (`End` or click the last move).
- If the FEN box has focus, the arrow keys move the text cursor: click the
  board first.

## UCI engine (`basic_search.exe`)

Run it with no arguments and type UCI commands, or load it in a UCI GUI.

Supported: `uci`, `isready`, `ucinewgame`, `setoption`,
`position startpos|fen <fen> [moves ...]`, `go depth <n>`,
`go movetime <ms>`, `go wtime/btime/winc/binc/movestogo`, `go infinite`,
`stop`, `quit`. A bare `go` searches to depth 4.

Console extras: `basic_go depth <n>`, `eval`, `d` (print FEN), `help`.
Commands can also be passed on the command line, split by `;`:

```powershell
.\build\basic_search.exe "position startpos; basic_go depth 3"
```

### Search: what it does

Negamax + alpha-beta with iterative deepening, on a make/unmake board
(mailbox + bitboards). On top of that, each feature below can be switched
off.

### Options

Syntax: `setoption name <Name> value <value>`

Option names are **not** case sensitive. The value **is**: `true`, `1` or
`on` turn a switch on, anything else (including `TRUE`) turns it off. Use
lowercase `true` / `false`.

| Option | Type | Default | What it does |
|---|---|---|---|
| `KillerMoves` | check | `true` | Killer move ordering |
| `HistoryHeuristic` | check | `true` | History heuristic ordering |
| `TranspositionTable` | check | `true` | Transposition table (Zobrist) |
| `PVS` | check | `true` | Principal variation search |
| `Quiescence` | check | `true` | Quiescence search on captures |
| `DeltaPruning` | check | `true` | Delta pruning in quiescence |
| `RepetitionDetection` | check | `true` | Detects repetitions as draws |
| `NullMove` | check | `true` | Null move pruning, R = 3 + depth/4 (+eval margin), needs a non-pawn piece, verified at depth >= 10 |
| `LMR` | check | `true` | Late move reductions for late quiet moves (log table) |
| `LateMovePruning` | check | `true` | Skips late quiet moves at depth <= 7 in non-PV nodes |
| `Futility` | check | `true` | Skips quiet moves at depth <= 6 when eval + margin < alpha |
| `ReverseFutility` | check | `true` | Static null move pruning at depth <= 7 |
| `Razoring` | check | `false` | Razoring at depth <= 3 (off: missed mates, qsearch has no checks) |
| `CheckExtension` | check | `true` | Moves that give check are searched 1 ply deeper |
| `Hash` | spin | `16` | TT size in MB, min 1, max 4096 |
| `EvalFile` | string | empty | NNUE net path (see below) |

Example:

```text
setoption name Quiescence value false
setoption name Hash value 64
```

With all seven switches off it is the original plain fixed-depth
alpha-beta (the tests check this).

### EvalFile (NNUE)

```text
setoption name EvalFile value C:/path/to/chess-engine/nets/nn512_v1.nnue
```

- Use an **absolute path**. Relative paths are resolved from the engine's
  working directory, which GUIs and cutechess often set elsewhere.
- On success the engine prints `info string NNUE network loaded: <path>`
  and evaluates with the net from then on.
- Empty value (or `none`) switches back to psq.
- If the file fails to load (missing, wrong format, bad checksum) it prints
  `info string error: cannot load EvalFile ...` and keeps psq.
- Without `EvalFile` the evaluation is always psq.

## NNUE

`nets/nn512_v1.nnue` is a `768 → 512x2 → 1` network:

- 768 inputs (piece type × colour × square), one 512 accumulator per side
- SCReLU activation, int16 quantised weights
- updated incrementally during search (make adds/removes rows, unmake pops)

Training scripts are in `tools/nnue/` (`train.py`, `export.py`, ...). The
plan and design are in [`docs/NNUE_ENGINE_PLAN.md`](docs/NNUE_ENGINE_PLAN.md).

## Tests

Build first, then run all tests with CTest:

```powershell
ctest --test-dir build --output-on-failure
```

| CTest name | Exe | Checks |
|---|---|---|
| `chess_perft` | `chess_tests` | Move generation (perft) |
| `chess_game` | `game_tests` | Game state, history, game endings |
| `chess_notation` | `notation_tests` | UCI and SAN notation |
| `chess_search` | `search_tests` | Search, UCI, feature switches |
| `chess_engine_play` | `engine_play_tests` | Plays `basic_search.exe` via the app's UCI client |
| `chess_nnue` | `nnue_tests` | NNUE format, incremental = refresh, symmetry |
| `chess_navigation` | `navigation_tests` | Move list / arrow key navigation |

Run one test: `ctest --test-dir build -R chess_search`, or run the exe
directly, e.g. `.\build\search_tests.exe`. `nnue_tests` expects the repo
root as working directory (CTest does that for you).

## Playing vs Stockfish (optional)

`basic_search.exe` can be matched against Stockfish with cutechess-cli,
e.g. with Stockfish at `tools/stockfish/stockfish.exe` (not in the repo,
download it yourself).
