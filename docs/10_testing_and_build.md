# 10. Building and Testing

This chapter explains how the project is compiled, what every CMake target is,
which compiler flags are used and why, and what every test suite in `tests/`
checks. It describes branch `chess-engine-v2`: everything here was checked
against `CMakeLists.txt` and the test sources of that branch, and the build
and the full test run were repeated in a fresh folder while writing this
chapter (results in
[section 6](#6-real-test-run-recorded-while-writing-this-chapter)). The
native macOS build and browser GUI in `mac/` are covered in
[section 9](#9-macos-build-and-browser-gui-mac).

Related chapters: [01_overview.md](01_overview.md) (folder layout),
[03_search.md](03_search.md), [04_evaluation.md](04_evaluation.md),
[05_uci_and_options.md](05_uci_and_options.md),
[11_tools_and_nnue_training.md](11_tools_and_nnue_training.md).

---

## 1. Requirements

| What | Used on the owner's PC | Notes |
|---|---|---|
| CMake | `C:/Program Files/CMake/bin/cmake` | `cmake_minimum_required(VERSION 3.20)` |
| C++ compiler | GCC 16.2.0 (WinLibs MinGW-w64, POSIX threads, UCRT), installed with WinGet | The project needs **C++20** (`CMAKE_CXX_STANDARD 20`, required, no GNU extensions) |
| Build tool | `mingw32-make` (generator **"MinGW Makefiles"**) | Ninja is also installed and works with CMake, but every existing build folder uses MinGW Makefiles |
| Resource compiler | `windres` (comes with MinGW) | Needed because the GUI embeds the piece images (`enable_language(RC)`) |
| OS | Windows | The GUI (`chess_engine`) is a native Win32 + GDI+ program, so the top-level `CMakeLists.txt` only builds on Windows. On macOS use the separate `mac/CMakeLists.txt` ([section 9](#9-macos-build-and-browser-gui-mac)) |

The existing `cmake-build-*` folders (made by CLion and by earlier tasks) were
all configured with `CMAKE_GENERATOR = MinGW Makefiles`,
`CMAKE_BUILD_TYPE = Release` and the WinLibs `c++.exe`.

There is no MSVC (`cl.exe`) on the PATH. The code uses GCC/Clang features in
some places (for example `__builtin_ctzll` in `nnue/src/nnue.cpp`, and
`-static` linking for MinGW), so GCC/MinGW (or Clang on macOS) is the
supported toolchain.

---

## 2. Building from scratch

Run these in the repo root (`C:/Users/ismai/CLionProjects/chess-engine`), in
Git Bash, cmd or PowerShell. Use a **new** folder name so you never disturb a
folder whose exe may be running (for example `cmake-build-play-nnue`).

```bash
# 1. configure (Release is also the default if you leave the build type out)
cmake -S . -B cmake-build-docs -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release

# 2. build every target, 8 jobs in parallel
cmake --build cmake-build-docs -j 8

# 3. run all tests
ctest --test-dir cmake-build-docs --output-on-failure
```

Measured while writing this doc: configure plus a full build from an empty
folder took about 18 s with `-j 8`, and the whole test run about 15 s.

To build only one target:

```bash
cmake --build cmake-build-docs --target basic_search -j 8
cmake --build cmake-build-docs --target chess_engine -j 8   # also builds basic_search
```

To start the programs after the build:

```bash
./cmake-build-docs/chess_engine.exe          # the GUI (see 06_gui_app.md)
./cmake-build-docs/basic_search.exe          # the UCI engine (see 05_uci_and_options.md)
```

### 2.1 Build type default

```cmake
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
```

With a single-config generator (MinGW Makefiles, Ninja) and no
`-DCMAKE_BUILD_TYPE`, CMake picks **Release**. The comment in the file gives
the reason: an unoptimised build runs the move generator about five times
slower. IDEs such as CLion pass their own build type (CLion's default
profile is Debug, hence the `cmake-build-debug` folder).

### 2.2 Compiler flags

| Setting | Where | Value | Why |
|---|---|---|---|
| Language standard | global | C++20, required, `CMAKE_CXX_EXTENSIONS OFF` (so `-std=c++20`, not `gnu++20`) | |
| `CHESS_RELEASE_ARCH` | cache variable (string) | default `-mavx2` | Added to **Release** builds only, with a generator expression `$<$<CONFIG:Release>:...>`. The NNUE code is plain scalar loops, so this flag is what lets the compiler auto-vectorise the accumulator and output-layer loops with AVX2. The comment says that made NNUE search about 2.6x faster than plain SSE2, while the piece-square search is unchanged. `-march=native` was only about 10% faster than `-mavx2` on the Ryzen 7600X but would make the exe CPU specific |
| Static runtime | `if(MINGW) add_link_options(-static)` | `-static` | libstdc++, libgcc and winpthread are linked in, so the exes run without the MinGW `bin` folder on the PATH (important when the app, cutechess or the Lichess bot start `basic_search.exe`) |
| `chess_nnue` in Debug | `target_compile_options(chess_nnue PRIVATE $<$<CONFIG:Debug>:-O2>)` | `-O2` | The NNUE loops are about 50x slower unoptimised (Debug NNUE search crawled at about 150k nps). Only this small library is always optimised. The Debug build gets no `-mavx2`, so these loops are vectorised only with the baseline SSE2 |

To build **without AVX2** (for a CPU that does not have it):

```bash
cmake -S . -B cmake-build-noavx -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DCHESS_RELEASE_ARCH=
```

v2 has no hand-written SIMD kernels and no run-time CPU detection: the NNUE
code in `nnue/src/nnue.cpp` is plain scalar loops that the compiler
auto-vectorises for whatever instruction set the build targets (see
[04_evaluation.md](04_evaluation.md)). A build without `-mavx2` therefore
runs on any x86-64 CPU, but its NNUE evaluation is vectorised only with
SSE2 and is slower; the piece-square search is not affected.

### 2.3 GUI-specific settings

`chess_engine` gets these compile definitions:

| Definition | Purpose |
|---|---|
| `_WIN32_WINNT=0x0601` | Target Windows 7+ APIs |
| `UNICODE`, `_UNICODE` | Wide-character Win32 API |
| `NOMINMAX` | Stops `windows.h` from defining `min`/`max` macros |
| `CHESS_SOURCE_DIR="<repo path>"` | Fallback location of the default net `nets/nn_hka512_v1.nnue` for "Opponent: NNUE". The app first looks next to the exe and in its parent folders (see `engine_ui/engine_process.cpp`) |

It links against `user32 gdi32 gdiplus dwmapi shlwapi ole32` plus the project
libraries. `engine_ui/resources.rc` embeds the 12 piece PNGs from
`engine_ui/assets/pieces/`; CMake globs those PNGs and adds them (and
`resource.h`) as `OBJECT_DEPENDS`, so changing an image rebuilds the
resource object.

`add_dependencies(chess_engine basic_search)`: building the GUI always builds
the engine too, because the GUI starts `basic_search.exe` from its own folder
as the opponent.

**No files are copied after the build.** There is no post-build step that
copies `nets/` or the assets. The piece images are compiled into the exe; the
NNUE net is found at run time by `defaultNnuePath()` in
`engine_ui/engine_process.cpp`: it tries `nets\nn_hka512_v1.nnue` (the
king-bucket net; master used `nn512_v1.nnue`) in the exe folder and up to
four parent folders (every build folder sits inside the repo, so
`<repo>/nets/nn_hka512_v1.nnue` is found), then
`CHESS_SOURCE_DIR\nets\nn_hka512_v1.nnue` as the last fallback, and returns
the first hit as an absolute path with forward slashes.

---

## 3. All CMake targets

### 3.1 Libraries

| Target | Sources | Links to | What it is |
|---|---|---|---|
| `chess_engine_core` | `engine/src/position.cpp`, `fen.cpp`, `move_generator.cpp`, `notation.cpp`, `game.cpp` | – | The rules: board, FEN, legal move generation, SAN/UCI notation, game state (draws, repetition, undo). Public include dir `engine/include`. See [02_board_and_movegen.md](02_board_and_movegen.md) |
| `chess_nnue` | `nnue/src/nnue.cpp` | – | NNUE loader, accumulator refresh/update, output layer. Public include dir `nnue/include` |
| `chess_search` | `search/src/basic_search.cpp`, `move_classifier.cpp`, `opening_book.cpp`, `uci.cpp` | `chess_engine_core`, `chess_nnue`, `Threads::Threads` (all PUBLIC) | Search, evaluation, move classifier, opening book and the UCI front end. Public include dir `search/include`. `search/src/opening_book_data.inc` is `#include`d by `opening_book.cpp`, it is not a separate source file |

All three are static libraries (`.a` files in the build folder).

### 3.2 Executables

| Target | Sources | Purpose |
|---|---|---|
| `basic_search` | `search/src/basic_search_main.cpp` | The UCI engine (console). Used by the GUI, cutechess and the Lichess bot |
| `chess_engine` | `engine_ui/main.cpp`, `chess_app.cpp`, `engine_process.cpp`, `resources.rc` | The GUI app (`WIN32` subsystem, no console) |
| `convert_lichess` | `tools/nnue/convert_lichess.cpp` | NNUE training-data converter, reads the Lichess eval DB from stdin. Not a test. See [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md) |
| `chess_tests` | `tests/perft.cpp` | Test: perft |
| `game_tests` | `tests/game_tests.cpp` | Test: `Game` API |
| `notation_tests` | `tests/notation_tests.cpp` | Test: SAN / UCI notation |
| `search_tests` | `tests/search_tests.cpp` | Test: evaluation, search, UCI, `SearchBoard` |
| `engine_play_tests` | `tests/engine_play_tests.cpp` + `engine_ui/engine_process.cpp` | Test: plays against `basic_search.exe` through the GUI's process client |
| `navigation_tests` | `tests/navigation_tests.cpp` | Test: GUI move navigation (`engine_ui/move_navigator.hpp`) |
| `move_classifier_tests` | `tests/move_classifier_tests.cpp` | Test: move classifier |
| `nnue_tests` | `tests/nnue_tests.cpp` | Test: NNUE (used by two ctest entries) |
| `opening_book_tests` | `tests/opening_book_tests.cpp` | Test: opening book and the `book` label |
| `move_variety_tests` | `tests/move_variety_tests.cpp` | Test: move variety (`MoveVarietyCp`) |

Which library each test links: `chess_tests`, `game_tests`, `notation_tests`,
`navigation_tests` and `engine_play_tests` use only `chess_engine_core`;
`search_tests`, `move_classifier_tests`, `nnue_tests`, `opening_book_tests`,
`move_variety_tests` and `convert_lichess` link `chess_search` (which brings
in the core and NNUE). `navigation_tests`, `engine_play_tests` and
`move_variety_tests` also get `engine_ui/` on their include path because they
test GUI header helpers.

---

## 4. How tests are registered (ctest)

`enable_testing()` is called once, then each suite is added with
`add_test`. There is **no test framework** (no GoogleTest/Catch): each test
program is a plain `main()` that checks conditions with a small `require` or
`check` helper and returns non-zero (or throws) on the first failure. ctest
treats exit code 0 as "Passed".

| # | ctest name | Command | Working dir |
|---|---|---|---|
| 1 | `chess_perft` | `chess_tests` | build folder |
| 2 | `chess_game` | `game_tests` | build folder |
| 3 | `chess_notation` | `notation_tests` | build folder |
| 4 | `chess_search` | `search_tests` | build folder |
| 5 | `chess_engine_play` | `engine_play_tests <full path of basic_search.exe>` (via `$<TARGET_FILE:basic_search>`) | build folder |
| 6 | `chess_navigation` | `navigation_tests` | build folder |
| 7 | `chess_move_classifier` | `move_classifier_tests` | build folder |
| 8 | `chess_nnue` | `nnue_tests` (defaults: `nets/nn512_v1.nnue tools/nnue/test_positions.txt`) | **repo root** (`WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}`) |
| 9 | `chess_nnue_hka` | `nnue_tests nets/nn_hka512_v1.nnue tools/nnue/test_positions_hka.txt` | **repo root** |
| 10 | `chess_opening_book` | `opening_book_tests` | build folder |
| 11 | `chess_move_variety` | `move_variety_tests` | build folder |

So there are **11 ctest entries built from 10 test programs** (`nnue_tests`
runs twice, once per net).

### 4.1 Running one test

```bash
# by name (regular expression)
ctest --test-dir cmake-build-docs -R chess_search --output-on-failure

# both NNUE entries
ctest --test-dir cmake-build-docs -R chess_nnue

# with all the program output shown (-V = verbose)
ctest --test-dir cmake-build-docs -R chess_opening_book -V

# list the tests without running them
ctest --test-dir cmake-build-docs -N
```

Note that `-R chess_search` is a regular expression, and `chess_search` does not
match any other test name, but `-R chess_nnue` matches both `chess_nnue` and
`chess_nnue_hka`. Use `-R "^chess_nnue$"` for just the first.

Running the exe directly (prints the same output as `-V`):

```bash
./cmake-build-docs/chess_tests.exe
./cmake-build-docs/search_tests.exe
./cmake-build-docs/engine_play_tests.exe ./cmake-build-docs/basic_search.exe

# nnue_tests uses paths relative to the working directory: run it from the repo root
./cmake-build-docs/nnue_tests.exe                                    # option 1 net
./cmake-build-docs/nnue_tests.exe nets/nn_hka512_v1.nnue tools/nnue/test_positions_hka.txt
```

`engine_play_tests` has an extra mode that reads the human moves from stdin
(UCI notation, whitespace separated), useful to replay a game:

```bash
echo e2e4 g1f3 f1c4 | ./cmake-build-docs/engine_play_tests.exe ./cmake-build-docs/basic_search.exe --stdin
```

---

## 5. Every test suite in detail

### 5.1 `chess_perft` (`tests/perft.cpp`)

**Perft** ("performance test") counts every leaf of the legal move tree to a
fixed depth. If the move generator has any bug (castling, en passant,
promotions, pins, checks), the count is wrong. The counts below are the
published reference numbers (Chess Programming Wiki perft suite). The test
uses the safe `chess::Position` + `MoveGenerator::generateLegalMoves` path
(copy the position for every move).

| Position | FEN | Depth: expected nodes |
|---|---|---|
| Starting position | `rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1` | 1: 20, 2: 400, 3: 8,902 |
| Kiwipete | `r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1` | 1: 48, 2: 2,039, 3: 97,862 |
| Endgame (promotions, en passant) | `8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1` | 1: 14, 2: 191, 3: 2,812, 4: 43,238 |
| Promotions (CPW position 4) | `r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1` | 3: 9,467 |
| Promotions mirrored | `r2q1rk1/pP1p2pp/Q4n2/bbp1p3/Np6/1B3NBn/pPPP1PPP/R3K2R b KQ - 0 1` | 3: 9,467 |
| Position 5 | `rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8` | 3: 62,379 |
| Position 6 | `r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10` | 3: 89,890 |

For Kiwipete at depth 1 it also prints a diagnostic: the number of
pseudo-legal and legal moves and the list of legal moves with their type.

### 5.2 `chess_game` (`tests/game_tests.cpp`)

Tests the high-level `chess::Game` class (the object the GUI uses):

- start FEN, status `Ongoing`, result `None`, no undo at the start;
- `e2-e4` is legal, side to move flips, FEN becomes
  `... b KQkq e3 0 1`, history has SAN `e4`, move number 1, White;
- the same move again (White moving twice) is rejected;
- UCI-string moves: `e7e5` accepted, `e2e4` (illegal now) and `not-a-move`
  rejected;
- undo twice returns to the start FEN, empties history, and a third undo fails;
- check (`4k3/8/8/8/8/8/4r3/4K3 w`): status `Check`, no result, `Kxe2` legal;
- Fool's Mate (`f3 e5 g4 Qh4`): status `Checkmate`, result `BlackWin`, SAN `Qh4#`;
- stalemate (`7k/5Q2/6K1/8/8/8/8/8 b`): `Stalemate`, `Draw`;
- insufficient material: K v K, K+B v K, same-coloured bishops;
- fifty-move rule: halfmove clock 99, one more rook move gives `FiftyMove`;
- threefold repetition by knights going out and back twice;
- castling both ways through `Game` (king and rook squares checked);
- en passant capture `exd6` (captured pawn removed, SAN `exd6`);
- promotion: `a7a8` without a piece is rejected, `a7a8q` makes a queen, SAN `a8=Q`;
- loading a FEN clears history and undo;
- an invalid FEN throws `std::invalid_argument` and leaves the game unchanged;
- five impossible FENs are rejected up front (en passant square for the wrong
  side, en passant square with no pawn, pawn on the first rank, side not to
  move in check, castling right without the rook);
- saturated counters (`65535 65535`) still allow moves and the full-move
  number saturates at 65535;
- repetition ignores an en passant square when no en passant capture is
  legal (1.e4 e5 then knights out and back: draw after 5...Nb8);
- a **real** en passant right does make positions different (needs one
  extra shuffle before the threefold repetition).

### 5.3 `chess_notation` (`tests/notation_tests.cpp`)

Square names (`e2`, `h8`, invalid `i9`, `e`, `e22`), UCI parsing and printing
(`e2e4`; `e2e5`, `e2e4q`, `z9z9`, `e7e8q` rejected), SAN output for: a pawn
move `e4`, castling `O-O` / `O-O-O` (castling move type), en passant `exd6`,
promotions `a8=Q` and `a8=N` (`a7a8` without piece rejected), pawn capture
`exd5`, knight disambiguation by file (`Nbd2`, `Nfd2`), rook disambiguation by
rank (`R1a2`, `R3a2`), check suffix `Qd8+`, checkmate suffix `Qh4#`.

### 5.4 `chess_search` (`tests/search_tests.cpp`)

The biggest suite (about 5 s). It is split into four parts:

**a) Evaluation basics (in `main`)**
- `search::evaluate(start) == 0`;
- `pieceSquareValue(white knight, e4) == 352` and the black knight on e5 also
  352 (mirrored table); the king is excluded from the material sum (value 0);
- colour symmetry: `evaluate(colourFlipped(kiwipete)) == -evaluate(kiwipete)`
  and `evaluateForSideToMove` is equal for both.

**b) Search results (in `main`)**
- start position at depth 3 returns a legal move (and prints move, score,
  nodes, time);
- mate in one is found at depth 1 and 3 with both colours (back-rank `a1a8` /
  `a8a1`) and Scholar's mate `h5f7`;
- a hanging queen is taken (`d1d5`);
- root positions with no legal moves: stalemate gives no move and score 0,
  checkmate gives no move and score `-MateScore`;
- K+Q v K: a mating move is chosen rather than a stalemating one (score must
  be a mate in one).

**c) `testUci()`**
- `uci` prints `id name ...` first and `uciok` last; `isready` prints exactly
  `readyok`;
- `setoption name Hash value 16`, `setoption name UCI_Elo value 1500` (an
  unknown option), `debug on`, an unknown command `xyzzy 1 2 3`, `ucinewgame`
  and a stray `stop` print nothing and do not crash;
- `position startpos moves ...` (with castling `e1g1`) and
  `position fen ... moves a7a8q h7g6` give the exact expected FENs;
  `ucinewgame` resets to the start; an illegal move (`e2e5`) rejects the
  whole command and keeps the old position;
- `go depth 3`, plain `go`, `go movetime 150` (must finish in under 400 ms),
  `go wtime 300 btime 300 winc 0 binc 0 movestogo 5` (under 300 ms): every
  output ends with exactly one `bestmove <legal move>` line and every line
  before it is an `info` line;
- after `e4 e5 Qh5 Nc6 Bc4 Nf6`, `go movetime 300` must play `h5f7`;
- stalemate gives `bestmove 0000`;
- `go infinite` answers `isready` with `readyok` while searching, and `stop`
  produces a `bestmove`;
- `computeTimeBudget(remaining, inc, movesToGo)` for every combination of
  remaining ∈ {0, 1, 30, 100, 500, 1000, 10000, 600000} ms, inc ∈ {0, 100,
  2000}, movesToGo ∈ {0, 1, 5, 40}: soft time is in [1, hard] and hard time
  is never more than half the clock (`max(remaining/2, 1)`).

**d) `testSearchBoard()` and `testSearchFeatures()`**
- `SearchBoard` perft (the fast make/unmake board used by the search) must
  give exactly the reference counts and, at every node, the **same legal
  moves in the same order** as `MoveGenerator`, the same in-check answer,
  and unmake must restore the board. The staged generators must split the
  move list exactly into noisy and quiet moves. Cases: start depth 4
  (197,281), Kiwipete depth 3 (97,862), endgame depth 5 (674,624),
  promotions and mirrored depth 3 (9,467), position 5 depth 3 (62,379),
  position 6 depth 3 (89,890), and an "ep pin" position
  `8/8/8/K2pP2r/8/8/8/7k w - d6` depth 3 (528) where en passant would expose
  the king along the rank.
- **All features off = the original search:** with the three search
  switches off (`transpositionTable`, `quiescence`, `repetitionDetection`;
  in v2 these are the only `SearchOptions` fields) the start position at
  depth 3 must be exactly `d2d4`, score +71, 2,043 nodes, and Kiwipete at
  depth 4 exactly `e2a6`, −5, 6,636 nodes. With quiescence off, null-move
  pruning and LMR are off too (they are gated on `quiescence`), and with the
  TT off the killer moves are off (gated on `transpositionTable`), so this
  really is the plain alpha-beta search.
- **TT and ordering keep the score:** defaults with only `quiescence` and
  `repetitionDetection` switched off (so the TT, hash move and killers are
  on, but null move and LMR are off by the gating) must give the same depth 5
  score as the plain search with fewer nodes, on three positions (start,
  Kiwipete, the perft endgame).
- WAC.001 (`2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/R4RK1 w`) with the
  default options at depth 4 must be `g3g6` with mate in 2.
- Mate scores survive the TT and quiescence (same mate score with everything
  on as with everything off, two positions at depth 4).
- Repetition: knights out and back gives `isRepetition()` and the start key;
  the same works through game history keys added with `addHistory`.
- UCI option parsing: `setoption` for `Quiescence` (false),
  `RepetitionDetection` (false) and `Hash` (4) switch the right flags and
  leave `transpositionTable` on; `uci` lists
  `option name Quiescence type check default false` and
  `option name Hash type spin default 16 min 1 max 4096`.

  > Note: the expected line says `Quiescence ... default false` only because
  > the test itself switched Quiescence off just before calling `uci` (the
  > `uci` output lists the *current* value as the default). The real start-up
  > default is `true` (`bool quiescence{true};` in
  > `search/include/search/basic_search.hpp`). See
  > [05_uci_and_options.md](05_uci_and_options.md) for all defaults.

  There is no longer a test that compares node counts with the selective
  search (null move, LMR) on and off.

  At the end it restores the default options and `DefaultHashMb`.

### 5.5 `chess_engine_play` (`tests/engine_play_tests.cpp`)

Plays against the real `basic_search.exe` through
`engine_ui/engine_process.cpp`, the same UCI process client the GUI uses. The
exe path is passed by ctest as the first argument.

Pure helper checks first (no engine needed):
- **Think time** (`engine_ui/think_time.hpp`): default `kDefaultThinkTimeMs ==
  1000`, `goMoveTimeCommand(1000) == "go movetime 1000"`, presets cycle
  1000 → 2000 → 5000 → 10000 → 30000 ms and wrap back to 1 s, an unknown value
  resets to the first preset, labels `Think: 1s` / `Think: 30s`.
- **Search info parsing** (`engine_ui/search_info.hpp`): `info depth 9 score
  cp 31 nodes 1234567 ...` gives depth 9, nodes 1,234,567, score 31; `info
  string` lines, lines without nodes and `bestmove` lines are ignored; label
  `depth 9  nodes 1,234,567  eval +0.31`; thousands separators; mate scores
  `mate 3` and `mate -2`; a newer info line without a score clears the old
  score.
- **Eval in White's view**: an engine (side-to-move) score is turned into a
  White-view text, e.g. `+0.35` when the engine is White; the sign flips when
  the engine is Black.

Then real games (each engine move uses `go movetime 200` and must come with
an `info depth ... nodes ...` line that has a score, and must be legal):
1. Human (fixed move list, first legal move as fallback) plays White against
   `basic_search` as Black.
2. Board flipped: `basic_search` plays White from a loaded FEN and moves
   first (`position fen <fen> moves ...`).
3. Mate in one: the engine must play `Qxf7#` and the game must be checkmate.
4. `stop` during `go infinite` still gives a legal `bestmove` (the GUI does
   this when you undo while the engine thinks).
5. "Opponent: NNUE": a fresh engine is given a bad EvalFile path
   (`C:/does/not/exist.nnue`), which must be reported as a failure; then the
   real `nets/nn512_v1.nnue` with an **absolute** path must be confirmed with
   `info string NNUE network loaded: ...` and the engine must still play legal
   moves and find a mate. This part is skipped if the net file is missing.
   (The source comment still says "nets/ is not in git"; that is out of date,
   both nets are committed now.)

### 5.6 `chess_navigation` (`tests/navigation_tests.cpp`)

Tests the view-only move navigation of the GUI (`engine_ui/move_navigator.hpp`):
starting live on the latest ply; Left/Right stepping; returning to live when
reaching the end; moves rejected while browsing; Home/End; clicking a move in
the list (and clicking the shown move again is a no-op, invalid indexes are
ignored, clicking the last move returns to live); an empty game; the engine
appending a move while you browse (the view stays put) or while you are live
(the view follows); `followLatest` after new game / undo / opponent change;
the game shrinking under the browsed ply; `gameAtPly` rebuilding the shown
position without touching the live game (also from a FEN where Black moves
first). See [06_gui_app.md](06_gui_app.md).

### 5.7 `chess_move_classifier` (`tests/move_classifier_tests.cpp`)

See [07_move_classifier.md](07_move_classifier.md) for the rules themselves.
- **Centipawn labels** from synthetic scores, e.g. from +0.30: 4 or 5 cp loss
  = best, 15 cp = excellent (L 0.014), 40 cp = good (L 0.037), 90 cp =
  inaccuracy (L 0.083), 200 cp = mistake (L 0.179), 330 cp = blunder (L 0.278);
  a negative loss (played better than the engine's own score) = best.
- **Normalisation:** the same 300 cp loss gives blunder from 0 to −3.00, but
  inaccuracy from +8 to +5, excellent from +15 to +12, good from −9 to −12.
- **Band edges:** inclusive upper bounds of every band.
- **Mate rules:** keeping/finding a faster mate = best; 2 moves slower =
  excellent; 3 moves slower = good; losing the mate (even to +9.00) or going
  from mating to mated = blunder; walking into a mate = blunder; already
  mated and resisting longest = best, mated sooner = inaccuracy; escaping a
  mate = best; the engine's own move with a mate = best.
- **Brilliant:** best + sacrifice and excellent + sacrifice become brilliant;
  good + sacrifice stays good; a losing sacrifice is a blunder; a sacrifice
  that leaves you at −3.00 is only best; exactly −1.00 is still allowed; a
  mating sacrifice is brilliant; a sacrifice while being mated is not.
- **Sacrifice detector** on real positions (material given in centipawns,
  P=100 N=300 B=300 R=500 Q=900): quiet move gives nothing; an exchange that
  saves an attacked bishop is not a sacrifice; Bxd6 cxd6 (even trade) is not;
  Nxe5 in the Italian (knight for pawn, 200) is; rook takes a pawn defended
  by a pawn (400) is; Greek gift Bxh7+ (200) is; an already hanging piece is
  not; moving a hanging piece to safety is not; a knight onto a pawn-defended
  square (300) is; in check the baseline is plain material; Qd8+ Rxd8 Rxd8#
  gives 400.
- **Real fixed-depth analyses** (depth 8): Qh5?? hanging the queen = blunder;
  Scholar's mate `h5f7` = best; missing that mate (`a2a3`) = blunder; the
  queen deflection `d5d8` = brilliant; missing it = blunder; `e2e4` from the
  start position at the real classify depth (`kClassifyDepth`) must be best,
  excellent or good with 1 or 2 searches (the v2 run shows `best`); `g1h3`
  analysed twice at depth 5 must give the same label, scores and node count
  both times (determinism, the run shows `inaccuracy`); a raised stop flag gives `!ok`;
  an illegal move is rejected.
- **UCI:** `MoveClassifiers` default off prints nothing; when on, a
  `position` command prints an `info string classify move ...` line; switching
  it off again stops that.

### 5.8 `chess_nnue` and `chess_nnue_hka` (`tests/nnue_tests.cpp`)

Usage: `nnue_tests [net.nnue] [test_positions.txt]` with defaults
`nets/nn512_v1.nnue` and `tools/nnue/test_positions.txt`, relative to the
working directory (ctest runs it from the repo root). Steps 1–3 run for both
feature sets (plain 768 = feature set 1, 768 × 8 king buckets = feature set
2) every time; step 4 uses the given net.

1. **File format:** a random network (weights in ±505, the range a trained
   net has after ×255 with the ±1.98 clip; output weights in ±127) is saved
   and loaded back for both feature sets; flipping one byte in the middle must
   be caught by the checksum; a missing file must fail; a failed
   `setActiveNetwork("does_not_exist.nnue")` must leave the search on the
   piece-square eval, and `setActiveNetwork("")` must switch NNUE off.
2. **Incremental = full refresh:** random legal games (20–200 plies, stopping
   at no legal moves or halfmove clock 100) with make/unmake on
   `SearchBoard`; at random plies (lazy checking, so the catch-up over
   several moves is tested too) and after unmakes, the incrementally updated
   accumulator must be **exactly** equal (int16) to a full refresh. 400 games
   for each random net, 100 games for the trained net. The start positions
   include Kiwipete, a promotion position and open-king positions (many
   king-bucket and mirror changes).
3. **Symmetry:** eval(position) must equal eval(colour-flipped position).
4. **Against PyTorch:** for every line `fen | pytorch float cp | python
   integer emulation cp` in the positions file, the C++ eval must be
   **exactly equal** to the Python integer emulation, and within **5 cp** of
   the PyTorch float output. If the net or the file is missing this step is
   skipped (not failed).

### 5.9 `chess_opening_book` (`tests/opening_book_tests.cpp`)

See [08_opening_book.md](08_opening_book.md).
- The compiled-in data loads: 3,865 lines, 7,982 positions, 0 bad lines.
- SAN parsing, including a case where two rooks can reach d1 (needs
  disambiguation).
- Lookups: 1.e4 e5 2.Nf3 Nc6 3.Bb5 = `C60 Ruy Lopez`; one more move 3...a6 =
  `C70 Ruy Lopez: Morphy Defense` (most specific name wins); a non-book
  position gives nothing; transposition 1.d4 Nf6 2.c4 e6 and 1.c4 e6 2.d4 Nf6
  share `A50 Indian Defense: Normal Variation`; the start position itself is
  not a book entry.
- Book overrides eval: scores that would give best / good / blunder /
  brilliant all give `book` when the book flag is set; without the flag the
  same input is judged by eval as before; `analyzeMove` with `limits.book`
  runs no search (`searches 0`).
- `traceBook`: all five moves of a line are book; 3.Ng1 leaves the book and
  3...Nb8 returns to the position after 1.e4 e5, but the game stays out of
  book; out of book from move 1 when started from a non-book FEN.
- UCI: with `MoveClassifiers` on, a book move prints `class book rule
  opening-book searches 0 opening C60 Ruy Lopez`; out of book prints an
  eval label plus the last book opening; default off prints nothing.

### 5.10 `chess_move_variety` (`tests/move_variety_tests.cpp`)

See [09_move_variety.md](09_move_variety.md).
1. Variety 0 gives exactly the normal search (same move, score, nodes and
   depth) on quiet positions.
2. With variety 5 every pick is within 5 cp of the best score. The exact
   score of every root move is computed with a plain fixed-depth (depth 3)
   alpha-beta (no TT, no quiescence, no pruning, no extensions) and the
   variety search is run with seeds 1..200; every pick must be inside the
   window and every candidate must be picked at least once.
3. Mate scores (mate in 1, mate in 2, getting mated in 2): for variety 5, 10
   and 50 and seeds 1..8 the normal best move is always returned.
4. UCI options: `MoveVarietyCp` and `MoveVarietySeed` listed with default 0;
   a fixed seed gives the same moves over six `go depth 6` runs; with variety
   off there is never an `info string variety` line.
5. GUI helpers in `engine_ui/move_variety.hpp` (Off / 5 / 10 presets).

---

## 6. Real test run (recorded while writing this chapter)

Fresh build folder, MinGW Makefiles, Release (`-mavx2`), GCC 16.2.0, branch
`chess-engine-v2`:

```text
 1/11 Test  #1: chess_perft ......................   Passed    0.02 sec
 2/11 Test  #2: chess_game .......................   Passed    0.01 sec
 3/11 Test  #3: chess_notation ...................   Passed    0.01 sec
 4/11 Test  #4: chess_search .....................   Passed    5.13 sec
 5/11 Test  #5: chess_engine_play ................   Passed    2.79 sec
 6/11 Test  #6: chess_navigation .................   Passed    0.01 sec
 7/11 Test  #7: chess_move_classifier ............   Passed    0.13 sec
 8/11 Test  #8: chess_nnue .......................   Passed    2.39 sec
 9/11 Test  #9: chess_nnue_hka ...................   Passed    2.40 sec
10/11 Test #10: chess_opening_book ...............   Passed    0.06 sec
11/11 Test #11: chess_move_variety ...............   Passed    1.16 sec

100% tests passed out of 11

Total Test time (real) =  14.12 sec
```

Some interesting lines from the verbose output (`-V`):

```text
search:   features off/on depth 5: 83 in 169132 nodes vs 83 in 41628 nodes (start position)
search:   features off/on depth 5: 313 in 83032 nodes vs 313 in 66762 nodes (Kiwipete)
nnue:     incremental = full (random net): 400 random games, 42691 moves, 36057 exact comparisons
nnue:     pytorch comparison: 1006 positions, |C++ - PyTorch| mean 0.51 cp, max 1.01 cp,
          within 5 cp 1006/1006, equal to Python integer emulation 1006/1006
nnue_hka: pytorch comparison: 1012 positions, |C++ - PyTorch| mean 0.50 cp, max 1.02 cp,
          within 5 cp 1012/1012, equal to Python integer emulation 1012/1012
play:     bad path: info string error: cannot load EvalFile C:/does/not/exist.nnue
          (cannot open C:/does/not/exist.nnue), using the piece-square evaluation
book:     book: 3865 lines, 7982 positions, 0 bad lines, built in 40 ms
classify: rnbqkbnr/.../RNBQKBNR w KQkq - 0 1  move e2e4 class best ... bestmove e2e4 best cp 36 played cp 36
```

The "features on" node counts are with the TT, hash move and killers on but
null move and LMR off (see 5.4). On master the classify line for 1.e4 showed
`good` (the engine preferred 1.d4); with the v2 search at the classify depth
the engine itself picks `e2e4`, so it is `best`.

---

## 7. Python side (not part of the CMake build)

The Python scripts in `tools/` are not built or tested by CMake. The only
Python-to-C++ check is the `chess_nnue` / `chess_nnue_hka` comparison against
the committed reference files `tools/nnue/test_positions*.txt` (the scripts
that generated them were removed in v2).
`pyproject.toml` sets `testpaths = ["tests/python"]` for pytest, but that
folder does not exist, so there are no Python tests. See
[11_tools_and_nnue_training.md](11_tools_and_nnue_training.md).

---

## 8. Troubleshooting

| Problem | Cause / fix |
|---|---|
| `chess_engine.exe` or `basic_search.exe` cannot be overwritten during the build | The exe is running (for example a GUI window or the Lichess bot). Do not close it; build into a different folder instead |
| `chess_nnue` fails with "not available" lines but passes | The PyTorch comparison is skipped when `nets/*.nnue` or `tools/nnue/test_positions*.txt` is missing; running `nnue_tests` from the build folder instead of the repo root makes the relative paths miss |
| Very slow search in CLion | CLion's default profile is Debug. Use a Release profile (only `chess_nnue` is forced to `-O2` in Debug) |
| "Illegal instruction" on an old CPU | Rebuild with `-DCHESS_RELEASE_ARCH=` (no AVX2; NNUE is then slower) |
| Piping the Lichess DB is very slow | Run the `zstd -dc ... | convert_lichess` pipe in Git Bash or cmd, not Windows PowerShell 5.1 |
| macOS: `engine not built: .../mac/build/basic_search` | `app.py` needs the native engine in `mac/build/`; build it first (section 9) |
| macOS: `ModuleNotFoundError: No module named 'chess'` | The venv in `mac/venv` is missing `python-chess`: `mac/venv/bin/pip install python-chess` |

---

## 9. macOS build and browser GUI (`mac/`)

The Windows GUI is Win32 + GDI+, and the top-level `CMakeLists.txt` assumes
MinGW, so v2 adds a separate folder `mac/` for macOS (Apple Silicon):

| File | What it is |
|---|---|
| `mac/CMakeLists.txt` | Builds only the engine: the libraries `chess_engine_core`, `chess_nnue`, `chess_search` and the UCI exe `basic_search`, from the sources one folder up. C++20, Release by default, `CHESS_SOURCE_DIR` set on `chess_search`. No GUI, no tests, no `convert_lichess`, no `-mavx2` |
| `mac/app.py` | Local web app (Python `http.server`, `ThreadingHTTPServer`) on `127.0.0.1:8777`. Uses `python-chess` for the board and rules and drives `mac/build/basic_search` over UCI |
| `mac/index.html` | The browser page: board with drag and drop and promotion picker, eval bar, move list with classifier labels, opening name, engine info |
| `mac/launch.sh` | zsh: starts `app.py --no-browser` in the background if nothing answers on port 8777 (log in `/tmp/chessapp.log`), waits up to 10 s, then `open`s the page |
| `mac/stop.sh` | zsh: kills `app.py` and any `mac/build/basic_search` processes |
| `mac/.gitignore` | Ignores `build/`, `venv/`, `__pycache__/` |

### 9.1 Build

From the repo root, with CMake and Apple Clang (Xcode command line tools):

```bash
cmake -S mac -B mac/build -DCMAKE_CXX_FLAGS='-O3 -mcpu=apple-m1'
cmake --build mac/build
```

`-O3` makes Clang auto-vectorise the plain NNUE loops (NEON is always
available on arm64) and `-mcpu=apple-m1` tunes for Apple Silicon. The
result is `mac/build/basic_search`, a normal UCI engine (same options as on
Windows, see [05_uci_and_options.md](05_uci_and_options.md)). To run the
test suites on a Mac you would have to add them to `mac/CMakeLists.txt`; they
are only registered in the top-level build.

### 9.2 Python environment

`app.py` expects a virtual environment in `mac/venv` with `python-chess`:

```bash
python3 -m venv mac/venv
mac/venv/bin/pip install python-chess
```

### 9.3 Running

```bash
mac/venv/bin/python mac/app.py            # opens http://127.0.0.1:8777/ in the browser
mac/venv/bin/python mac/app.py --no-browser
```

`app.py` exits with `engine not built` if `mac/build/basic_search` is
missing. The port can be changed with the `CHESS_PORT` environment variable
and the bind address with `CHESS_HOST` (default `127.0.0.1`; only change it
if you want the page reachable from other machines, since the API has no
authentication).

`launch.sh` and `stop.sh` hard-code the checkout location
`$HOME/Development/chess-engine/mac` (and `stop.sh` matches processes by
that path), so edit `DIR` in `launch.sh` if the repo lives elsewhere.

What the app does:

- The engine processes are started with the **repo root** as working
  directory. One process plays; a second one, started on first use, has
  `MoveClassifiers` on and labels each human move in the background, so
  classification never blocks play.
- Buttons: Opponent (Human / Engine Black / Engine White), Think time (1, 2,
  5, 10, 30 s, sent as `go movetime`), Eval (`HKA NNUE` =
  `nets/nn_hka512_v1.nnue`, the default; `NNUE v1` = `nets/nn512_v1.nnue`;
  `PSQ` = piece-square, sent as `EvalFile <empty>`), New game, Undo (takes
  back to the last position where the human is to move), Classify on/off,
  Flip board, Variety (Off / 10 / 25 / 50 cp via `MoveVarietyCp`), Switch
  sides. Keys: `f` flip, `n` new game, Cmd/Ctrl+Z undo.
- The page polls `GET /api/state` every 250 ms; actions are `POST /api/move`,
  `/api/new`, `/api/undo` and `/api/settings` with JSON bodies. Piece images
  are served from `engine_ui/assets/pieces/`.
- Game state lives in the Python process (not in the browser), so reloading
  the page keeps the game; restarting `app.py` starts a new game.
