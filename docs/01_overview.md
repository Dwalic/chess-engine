# 01 – Project overview

This page is the big picture: what the project is, which programs it builds,
how the pieces fit together, and where everything lives in the repository.
The other chapters go into each part in detail (see
[README_DOCS.md](README_DOCS.md) for the index).

Everything here describes the code on branch `chess-engine-v2`.

---

## 1. What the project is

A chess program written from scratch in **C++20**, mainly for **Windows**
(with a separate macOS build, see the last row). It has these products:

| Product | Built as | What it is |
|---|---|---|
| Desktop app | `chess_engine.exe` (CMake target `chess_engine`, a `WIN32` GUI exe) | A native Win32 + GDI+ chess board. You can play a friend, or play against the engine. It also has move navigation, a move classifier (labels like *best*, *blunder*, *brilliant*), an opening book strip and a "variety" option for the engine. See [06_gui_app.md](06_gui_app.md). |
| UCI engine | `basic_search.exe` (target `basic_search`) | A console chess engine that speaks the **UCI** protocol, so it runs in cutechess, Arena, lichess-bot and other GUIs. Negamax alpha-beta search with iterative deepening, a transposition table, quiescence search, null-move pruning, killer moves and simple late move reductions. See [03_search.md](03_search.md) and [05_uci_and_options.md](05_uci_and_options.md). |
| NNUE evaluation | `nnue/` library + `nets/*.nnue` files | An optional neural-network evaluation that replaces the hand-written evaluation when a net is loaded with `setoption name EvalFile value <path>`. Two nets are in the repo. See [04_evaluation.md](04_evaluation.md). |
| macOS build + browser GUI | `mac/` (`mac/CMakeLists.txt`, `mac/app.py`, `mac/index.html`, `mac/launch.sh`, `mac/stop.sh`) | A native macOS build of `basic_search` (libraries `chess_engine_core`, `chess_nnue`, `chess_search` only, no Win32 app, no tests) and a small Python web app on `http://127.0.0.1:8777/` that plays through that engine over UCI. See §2.4 and [06_gui_app.md](06_gui_app.md) §13. |

Around these there are:

- **Tests** (11 CTest entries built from 10 test programs) – see
  [10_testing_and_build.md](10_testing_and_build.md).
- **Tools**: a C++ converter that turns the Lichess evaluation database
  into training data, Python scripts that train the king-bucket NNUE net
  with PyTorch and export it to the `.nnue` format, and the opening book
  generator – see
  [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md) and
  [08_opening_book.md](08_opening_book.md).

The **default evaluation is the piece-square ("psq") evaluation**. NNUE is
only used when `EvalFile` is set (the app's *Opponent: NNUE* setting does
this for you).

---

## 2. Architecture

### 2.1 Libraries and executables (from `CMakeLists.txt`)

```text
                         +---------------------------+
                         |   chess_engine_core       |   engine/
                         |   (static library)        |   Position, MoveGenerator,
                         |   rules, FEN, notation,   |   Game, FEN, UCI/SAN text
                         |   Game history/endings    |
                         +-------------+-------------+
                                       |
          +----------------------------+------------------+
          |                                               |
+---------v-----------+     +------------------+          |
|   chess_search      |---->|   chess_nnue     |          |
|   (static library)  |     |   (static lib)   |          |
|   search/           |     |   nnue/          |          |
|   basic_search.cpp  |     |   loader, accum- |          |
|   move_classifier   |     |   ulators,       |          |
|   opening_book      |     |   scalar loops   |          |
|   uci.cpp           |     +------------------+          |
+----+-----------+----+                                   |
     |           |                                        |
     |           |  linked in-process (classifier,        |
     |           |  opening book, move variety helpers)   |
     |           v                                        v
     |     +-----------------------------------------------------+
     |     |  chess_engine.exe  (engine_ui/, Win32 + GDI+)       |
     |     |  board, move list, buttons, classifier thread       |
     |     +---------------------------+-------------------------+
     |                                 |  launches as child process,
     |                                 |  talks UCI over pipes
     v                                 v
+-------------------------------------------------+
|  basic_search.exe  (search/src/basic_search_main.cpp)  |
|  UCI loop -> UciEngine -> searchIterative()            |
+-------------------------------------------------+
```

Key points:

- **`chess_engine_core`** (`engine/`) knows the rules of chess and nothing
  else. It is simple and safe (copy-make on a `chess::Position`, legal move
  list in a `std::vector`). The app and all tests use it. See
  [02_board_and_movegen.md](02_board_and_movegen.md).
- **`chess_search`** (`search/`) is the engine: evaluation, search, UCI
  front end, move classifier and opening book. For speed the search does
  **not** use `chess::Position` directly; it uses `search::SearchBoard`
  (`search/include/search/search_board.hpp`), a make/unmake board with a
  mailbox plus bitboards that generates moves in exactly the same order as
  the core move generator.
- **`chess_nnue`** (`nnue/`) loads `.nnue` files and computes the network
  output. Its loops are plain scalar C++ that the compiler auto-vectorises
  in optimised builds (Release adds `-mavx2` by default). It is compiled
  with `-O2` even in Debug builds.
- **`chess_engine.exe`** links `chess_engine_core` and `chess_search`. It
  plays against the engine by **starting `basic_search.exe` as a child
  process** (from the same folder as the app exe) and talking UCI to it
  through pipes (`engine_ui/engine_process.cpp`). The move classifier, on
  the other hand, runs **inside the app** on a worker thread, calling the
  search library directly.
- `chess_engine` has `add_dependencies(chess_engine basic_search)`, so
  building the app always builds the engine exe next to it.
- **`mac/CMakeLists.txt`** is a separate, smaller build for macOS. It
  compiles the same sources of `chess_engine_core`, `chess_nnue` and
  `chess_search` (pointing back to the repo root) and links only the
  `basic_search` program. It defaults to Release, adds no `-mavx2`, and
  builds neither the Win32 app, the tests nor `convert_lichess`.

### 2.2 What happens when the engine thinks (one move, end to end)

```text
GUI / cutechess / app                basic_search.exe
-------------------                  ----------------
"position startpos moves e2e4"  -->  UciEngine::handlePosition  (core Position + history)
"go wtime ... btime ..."        -->  UciEngine::handleGo
                                       computeTimeBudget() -> soft / hard ms
                                       worker thread: searchIterative()
                                         SearchBoard (make/unmake)
                                         iterative deepening 1,2,3,...
                                           negamax alpha-beta (full window at the root)
                                           TT, staged move ordering, killers
                                           null-move pruning, simple LMR
                                           quiescence on captures/promotions
                                           evaluate(): psq  or  NNUE (if EvalFile)
                                         [optional] move variety root pass
                                <--  "info depth .. score cp .. nodes .. pv .."
                                <--  "bestmove e7e5"
```

### 2.3 What happens when you play a move in the app

```text
mouse drag/click  -> legal move check (chess::Game)  -> move made, animated
                  -> opening book trace recomputed from the move list
                  -> if Classify is On: worker thread runs analyzeMove()
                       (book check first; otherwise 1-2 fixed-depth searches)
                       -> label icon drawn on the square and in the move list
                  -> if an engine opponent is set: "position fen <start FEN> moves ..." + "go movetime N"
                       sent to basic_search.exe; the reply is played and
                       depth / nodes / eval shown in the side panel
```

### 2.4 The macOS browser GUI (`mac/`)

```text
browser (mac/index.html)  --HTTP JSON-->  mac/app.py (127.0.0.1:8777, python-chess board)
  polls GET /api/state every 250 ms           |  rules, legal moves, SAN, game end: python-chess
  POST /api/move /new /undo /settings         |
                                              +--> engine process  mac/build/basic_search (UCI)
                                              |      "position startpos moves ..." + "go movetime N"
                                              +--> classifier process  mac/build/basic_search (UCI)
                                                     MoveClassifiers true, reads "info string classify ..."
```

`app.py` replaces the Win32 app on macOS. It keeps the game in a
`python-chess` board (not `chess::Game`) and talks to two separate
`basic_search` processes over UCI: one plays, the other (started the first
time a move is played with Classify on) only classifies moves. Running it:

```sh
cmake -S mac -B mac/build && cmake --build mac/build
python3 -m venv mac/venv && mac/venv/bin/pip install chess
mac/venv/bin/python mac/app.py            # opens http://127.0.0.1:8777/
```

`mac/launch.sh` starts `app.py --no-browser` in the background if nothing
answers on port 8777 yet and then opens the page; `mac/stop.sh` kills the
server and the engine processes. Details are in
[06_gui_app.md](06_gui_app.md) §13.

---

## 3. Folder layout

Only tracked (committed) files are listed, plus important untracked folders
so you know what they are.

| Path | Tracked | Contents |
|---|---|---|
| `CMakeLists.txt` | yes | The whole build: 3 libraries, 2 programs, 10 test programs, 1 tool (`convert_lichess`), 11 CTest entries. |
| `README.md` | yes | Short user README (build, run, options, macOS). Updated for `chess-engine-v2`; this documentation has the details. |
| `pyproject.toml` | yes | Python project info for the tools: Python ≥ 3.12, deps `python-chess`, `tqdm`, `numpy`. (PyTorch is used by the training scripts but is not listed here.) |
| `engine/include/chess/` | yes | `types.hpp`, `move.hpp`, `position.hpp`, `move_generator.hpp`, `notation.hpp`, `game.hpp` |
| `engine/src/` | yes | `position.cpp`, `fen.cpp`, `move_generator.cpp`, `notation.cpp`, `game.cpp` |
| `search/include/search/` | yes | `basic_search.hpp`, `search_board.hpp`, `uci.hpp`, `move_classifier.hpp`, `opening_book.hpp` |
| `search/src/` | yes | `basic_search.cpp` (eval + search), `basic_search_main.cpp` (exe entry point), `uci.cpp`, `move_classifier.cpp`, `opening_book.cpp`, `opening_book_data.inc` (generated opening data) |
| `nnue/include/nnue/nnue.hpp`, `nnue/src/nnue.cpp` | yes | NNUE network format, loader, accumulators, scalar inference loops |
| `nets/nn512_v1.nnue` | yes | Option 1 net, 768 → 512×2 → 1, 789,540 bytes |
| `nets/nn_hka512_v1.nnue` | yes | Option 2 king-bucket net, 768×8 → 512×2 → 1, 6,294,564 bytes (≈ 6.3 MB) |
| `engine_ui/` | yes | Desktop app: `main.cpp`, `chess_app.cpp/.hpp`, `engine_process.cpp/.hpp`, `move_navigator.hpp`, `think_time.hpp`, `search_info.hpp`, `move_variety.hpp`, `gdiplus_include.hpp`, `resources.rc`, `resource.h` |
| `engine_ui/assets/pieces/` | yes | 12 piece PNGs (cburnett set, CC BY-SA 3.0, see `LICENSE.txt`), embedded into the exe as resources |
| `tests/` | yes | 10 test programs: `perft.cpp`, `game_tests.cpp`, `notation_tests.cpp`, `search_tests.cpp`, `engine_play_tests.cpp`, `navigation_tests.cpp`, `move_classifier_tests.cpp`, `nnue_tests.cpp`, `opening_book_tests.cpp`, `move_variety_tests.cpp` |
| `tools/nnue/` | yes | NNUE pipeline: `convert_lichess.cpp`, `train_hka.py`, `export_hka.py`, `bench_nps.sh`, `test_positions.txt`, `test_positions_hka.txt`. Only the king-bucket net can be retrained; the scripts that made `nn512_v1.nnue` are no longer in the repo (the net itself still loads). |
| `tools/openings/gen_openings.py` | yes | Generates `search/src/opening_book_data.inc` from the TSV files |
| `data/openings/raw/` | yes | `a.tsv` … `e.tsv` from lichess-org/chess-openings (CC0) |
| `data/raw/`, `data/processed/`, `data/samples/` | only `.gitkeep` | Training data (Lichess eval DB and converted binaries). Ignored by git. |
| `docs/` | yes | `NNUE_ENGINE_PLAN.md` (original plan) and this documentation |
| `mac/` | yes | macOS build and browser GUI: `CMakeLists.txt` (builds `basic_search` only), `app.py` (Python web server on 127.0.0.1:8777, needs `python-chess`), `index.html` (the page), `launch.sh` / `stop.sh` (zsh helpers), `.gitignore` (`build/`, `venv/`, `__pycache__/`) |
| `presentation/`, `Course Project Guidelines.pdf` | yes | Course report (`.docx`), slides (`.pptx`) and the assignment guidelines |
| `matches/` | partly | Tracked: the 4 old `basic_*_vs_sf1320*.pgn` files, `hka_vs_v1_2026-12-15/` (HKA net vs v1 net) and `sf_ladder_2026-12-15/` (psq, v1 and HKA against Stockfish at several Elo settings, with the runner scripts and status files). Other local match folders are untracked |
| `experiments/results/` | only `.gitkeep` | Placeholder |
| `.vscode/extensions.json` | yes | Editor recommendation |
| `build/`, `cmake-build-*/` | no (gitignored) | Build folders |
| `models/`, `.venv/` | no (gitignored) | PyTorch checkpoints and the Python virtual environment |
| `tools/stockfish/`, `tools/cutechess/` | no (gitignored) | Downloaded third-party programs used for matches |

---

## 4. Project history (git log)

| Commit | Date | What it added |
|---|---|---|
| `6fe48bd` | 2026-11-20 | Initial commit: chess rules engine and native Windows GUI |
| `d2663f0` | 2026-11-20 | GDI+ GUI with drag-and-drop, animations and piece images |
| `665a93a` | 2026-11-20 | Robustness and repetition fixes, more tests |
| `e86ae8f` | 2026-11-20 | Two-week NNUE engine plan (`docs/NNUE_ENGINE_PLAN.md`) |
| `461c787` | 2026-11-21 | `basic_search` UCI engine and play-vs-engine mode in the GUI |
| `04553cf` | 2026-11-21 | NNUE evaluation (`nn512_v1`) and NNUE opponent in the app |
| `9ec36c7` | 2026-11-21 | Move navigation (click moves, arrow keys) |
| `61a11aa` | 2026-11-21 | README update |
| `2a73aac` | 2026-11-21 | Think time setting for the app's engine opponent |
| `c0c4d06` | 2026-11-21 | Depth and nodes display after each engine move |
| `873257a` | 2026-11-21 | Search pruning, incremental psq eval, AVX2 NNUE kernels |
| `3675a0f` | 2026-11-22 | King-bucket net `nn_hka512_v1` and NNUE work |
| `91e3881` | 2026-11-22 | Move classifier with eval labels and icons |
| `381ce49` | 2026-11-22 | Opening book labels and last opening name |
| `418c2ec` | 2026-11-22 | Move variety option for the engine |
| `ecffeb3` | 2026-11-22 | Wiring of classifier, book, variety and eval display into UCI, app and build |
| `5909e58` | 2026-11-22 | Full project documentation (`docs/`) |
| `c8cb8e9` … `9cf423c` | 2026-12-14 – 2026-12-15 | Course report and presentation, Stockfish ladder and HKA-vs-v1 match PGNs in `matches/` (last commit on `master`) |
| `671b4dc` | 2026-12-16 | `chess-engine-v2`: simplified search (only 3 switches), scalar NNUE without AVX2 kernels, fewer training scripts, app default net = `nn_hka512_v1` |
| `f675e02` | 2026-12-16 | Null-move pruning, killer moves and simple LMR |
| `f2c65a5` | 2026-12-16 | Lint fixes in `train_hka.py` |
| `71cac55` | 2026-12-16 | `mac/`: native macOS build and browser GUI |

---

## 5. Outdated comments in the code

`README.md` was brought up to date for `chess-engine-v2` (search features,
the three switches, all UCI options, both nets, all 11 CTest entries and
the macOS build). Some comments in the code are older than the code they
sit next to. Where they disagree, **this documentation follows the code**:

- `search/src/basic_search_main.cpp` (top comment) still says
  "setoption (ignored)". `setoption` is fully handled in
  `search/src/uci.cpp`.
- `search/include/search/basic_search.hpp` (top comment) still calls the
  engine a "beginner" engine searched with "plain negamax + alpha-beta to a
  fixed depth" that "reuses chess::Position and chess::MoveGenerator". The
  search actually uses iterative deepening on `SearchBoard` with the
  features listed in §1.
- `engine_ui/chess_app.hpp` and `engine_ui/engine_process.hpp` still name
  `nets/nn512_v1.nnue` as the *Opponent: NNUE* net, and so does the
  comment next to `CHESS_SOURCE_DIR` in `CMakeLists.txt`. The code
  (`defaultNnuePath()` in `engine_ui/engine_process.cpp`) loads
  **`nets/nn_hka512_v1.nnue`**.
- `CMakeLists.txt` still says `nnue.cpp` "picks its AVX2 kernels at run
  time". v2 has no AVX2 kernels and no run-time CPU dispatch; the NNUE
  loops are plain scalar code that the compiler vectorises.

---

## 6. Reading order

If you want to understand the project from the ground up, read:

1. [02_board_and_movegen.md](02_board_and_movegen.md) – how a position and moves are stored
2. [04_evaluation.md](04_evaluation.md) – how a position gets a score
3. [03_search.md](03_search.md) – how the engine looks ahead and picks a move
4. [05_uci_and_options.md](05_uci_and_options.md) – how other programs talk to the engine
5. [06_gui_app.md](06_gui_app.md) – the desktop app (and the macOS browser GUI)
6. [07_move_classifier.md](07_move_classifier.md), [08_opening_book.md](08_opening_book.md), [09_move_variety.md](09_move_variety.md) – the newest features
7. [10_testing_and_build.md](10_testing_and_build.md), [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md) – building, testing, training
8. [12_known_limits.md](12_known_limits.md) – what does not work well yet
9. [13_glossary.md](13_glossary.md) – all the jargon
