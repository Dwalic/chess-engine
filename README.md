# Chess Engine

A chess engine written from scratch in C++20, with:

- **`chess_engine.exe`**: a native Windows desktop app (Win32 + GDI+) to play
  chess, against a friend or against the engine.
- **`basic_search.exe`**: a UCI engine (alpha-beta search) that works in
  cutechess, Arena and other UCI GUIs.
- Optional **NNUE** evaluation with two nets in `nets/`: the king-bucket net
  `nn_hka512_v1.nnue` (used by the app) and the plain net `nn512_v1.nnue`.
  Without a net the evaluation is piece-square (psq).
- **`mac/`**: a native macOS build of the engine plus a small browser GUI
  (see [Run on macOS](#run-on-macos)).

Full documentation is in [`docs/`](docs/README_DOCS.md).

## Repo layout

| Folder | What is in it |
|---|---|
| `engine/` | Board, legal move generation, rules, FEN, UCI/SAN notation, `Game` |
| `engine_ui/` | The Windows desktop app (GUI, UCI client, move navigation) |
| `search/` | `basic_search`: evaluation, search, UCI front end, move classifier, opening book |
| `nnue/` | NNUE loader and inference (incremental accumulator) |
| `nets/` | Trained nets `nn_hka512_v1.nnue` and `nn512_v1.nnue` |
| `mac/` | macOS build (`CMakeLists.txt`) and browser GUI (`app.py`, `index.html`, `launch.sh`, `stop.sh`) |
| `tools/nnue/` | NNUE data converter (C++) and king-bucket training / export scripts (Python) |
| `tools/openings/` | Generator for the compiled-in opening book |
| `tests/` | Test programs (run with CTest) |
| `docs/` | Documentation (start at `docs/README_DOCS.md`) and `NNUE_ENGINE_PLAN.md` |
| `matches/` | PGNs of engine matches |

## Requirements

- Windows (the app uses the Win32 API)
- CMake 3.20 or newer
- MinGW-w64 GCC with C++20 support (needs `windres` for the resource file)

Notes:

- With no build type given, CMake defaults to **Release**.
- Release builds add `-mavx2`. If your CPU has no AVX2, configure with
  `-DCHESS_RELEASE_ARCH=` to turn it off.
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
- `convert_lichess.exe` (NNUE training data converter)
- the test exes (see [Tests](#tests))

CLion also works: open the folder and build the `chess_engine` target.

## Run the app

```powershell
.\build\chess_engine.exe
```

- Move by drag-and-drop or click-click. Legal moves are shown as dots/rings.
- Buttons: **New game**, **Undo**, **Flip board**, **Board** colour theme,
  **Copy** / **Load** FEN (Enter in the FEN box also loads), plus
  **Opponent**, **Think**, **Classify** and **Variety** (below).
- Shortcuts: `Ctrl+Z` undo, `Ctrl+N` new game, `F` flip, `Esc` cancel.

### Opponent

The **Opponent** button cycles:

**Opponent: Human → Opponent: Basic search → Opponent: NNUE → Human**

- **Human**: two players on one board.
- **Basic search**: `basic_search.exe` with the default psq evaluation.
- **NNUE**: the same engine with `nets/nn_hka512_v1.nnue` loaded. The app
  finds the net by searching up from the exe folder, so any build folder
  inside the repo works. If the net does not load, it says so (status card +
  dialog) instead of quietly playing psq.

The engine plays the side at the top of the board. You are White by
default; press **Flip board** to play Black (the engine then moves first).
It thinks 1 second per move by default; the **Think** button next to the
opponent button cycles 1, 2, 5, 10 and 30 s (used from the next engine move).
**Undo** takes back your move and its reply.

**Classify** (default Off) labels your moves (book, best, excellent, good,
inaccuracy, mistake, blunder, brilliant) and the strip under the Moves
header shows the opening name. **Variety** lets the engine pick randomly
among moves close to its best one. See `docs/06_gui_app.md`.

### Move navigation

- Click a move in the move list to view the position after it.
- `←` / `→`: one move back / forward.
- `Home` / `End`: start position / latest position.
- While viewing an old position the board is view-only: new moves are only
  allowed on the latest position. The status card shows
  "Viewing ..." until you go back (`End` or click the last move).
- If the FEN box has focus, the arrow keys move the text cursor: click the
  board first.

## Run on macOS

The Windows app does not build on macOS, so `mac/` has its own
`CMakeLists.txt` that builds only the engine libraries and `basic_search`,
and a local web GUI (`mac/app.py`, Python `http.server` + `python-chess`)
that runs `mac/build/basic_search` over UCI and serves the board at
`http://127.0.0.1:8777/`.

```sh
cmake -S mac -B mac/build
cmake --build mac/build
python3 -m venv mac/venv
mac/venv/bin/pip install chess
mac/venv/bin/python mac/app.py        # opens http://127.0.0.1:8777/
```

The page has the same ideas as the Windows app: Opponent (Human / Engine
as Black / Engine as White), Think time, Eval (HKA NNUE, NNUE v1, PSQ),
New game, Undo, Classify, Flip board, Variety and Switch sides.
`mac/launch.sh` starts the server in the background (if it is not already
running) and opens the browser; `mac/stop.sh` stops it. Both are zsh
scripts with the repo path hard-coded as `~/Development/chess-engine`.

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
(mailbox + bitboards). On top of that:

- **Transposition table** (Zobrist keys) with the hash move tried first.
- **Move ordering**: hash move, then captures / en passant / promotions in
  MVV-LVA order, then two **killer moves** per ply, then the other quiet
  moves.
- **Quiescence search** on captures and promotions at the leaves.
- **Null-move pruning**: R = 2 + depth/4, at depth >= 3, not in check, not
  twice in a row, only with a non-pawn piece and a static eval >= beta.
- **Late move reductions** (simple): from the 5th legal move on, quiet
  moves at depth >= 3 with neither side in check get a null-window search
  one ply shallower first, and a full re-search only if they beat alpha.
- **Repetition detection** and the fifty-move rule.

Three of these can be switched off with UCI options (below). Killer moves
only run when `TranspositionTable` is on; null-move pruning and LMR only
run when `Quiescence` is on.

### Options

Syntax: `setoption name <Name> value <value>`

Option names are **not** case sensitive. The value **is**: `true`, `1` or
`on` turn a switch on, anything else (including `TRUE`) turns it off. Use
lowercase `true` / `false`.

| Option | Type | Default | What it does |
|---|---|---|---|
| `TranspositionTable` | check | `true` | Transposition table (Zobrist); also enables killer moves |
| `Quiescence` | check | `true` | Quiescence search on captures/promotions; also enables null-move pruning and LMR |
| `RepetitionDetection` | check | `true` | Detects repetitions as draws |
| `Hash` | spin | `16` | TT size in MB, min 1, max 4096 |
| `EvalFile` | string | empty | NNUE net path (see below) |
| `MoveClassifiers` | check | `false` | Prints `info string classify ...` for the last move of every `position` command |
| `MoveVarietyCp` | spin | `0` | Random pick among moves within N cp of the best (0 = off, max 50) |
| `MoveVarietySeed` | spin | `0` | Seed for `MoveVarietyCp` (0 = from the clock) |

Example:

```text
setoption name Quiescence value false
setoption name Hash value 64
```

With all three switches off it is the original plain fixed-depth
alpha-beta (the tests check this).

### EvalFile (NNUE)

```text
setoption name EvalFile value C:/path/to/chess-engine/nets/nn_hka512_v1.nnue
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

Both nets have one 512 accumulator per side and one output:

- `nets/nn_hka512_v1.nnue`: `768×8 → 512x2 → 1`, 8 king buckets with
  left-right mirroring when the own king is on files e–h.
- `nets/nn512_v1.nnue`: `768 → 512x2 → 1` (piece type × colour × square).
- SCReLU activation, int16 quantised weights.
- Updated incrementally during search (make adds/removes rows, unmake pops);
  a king move into another bucket (or across the d/e line) rebuilds that
  side's accumulator.

The data converter and the king-bucket training / export scripts are in
`tools/nnue/` (`convert_lichess.cpp`, `train_hka.py`, `export_hka.py`).
See `docs/04_evaluation.md` and `docs/11_tools_and_nnue_training.md`; the
original plan is in [`docs/NNUE_ENGINE_PLAN.md`](docs/NNUE_ENGINE_PLAN.md).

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
| `chess_navigation` | `navigation_tests` | Move list / arrow key navigation |
| `chess_move_classifier` | `move_classifier_tests` | Move labels, sacrifice test, real analyses, UCI option |
| `chess_nnue` | `nnue_tests` | NNUE format, incremental = refresh, symmetry (`nn512_v1`) |
| `chess_nnue_hka` | `nnue_tests` | The same against the king-bucket net `nn_hka512_v1` |
| `chess_opening_book` | `opening_book_tests` | Book lookups, SAN parsing, book label, leaving book |
| `chess_move_variety` | `move_variety_tests` | `MoveVarietyCp` / `MoveVarietySeed` |

Run one test: `ctest --test-dir build -R chess_search`, or run the exe
directly, e.g. `.\build\search_tests.exe`. `nnue_tests` expects the repo
root as working directory (CTest does that for you).

## Playing vs Stockfish (optional)

`basic_search.exe` can be matched against Stockfish with cutechess-cli,
e.g. with Stockfish at `tools/stockfish/stockfish.exe` (not in the repo,
download it yourself).
