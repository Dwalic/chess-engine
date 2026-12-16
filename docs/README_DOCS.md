# Chess engine – documentation index

Complete technical documentation of the chess engine project as it exists
on branch **`chess-engine-v2`**. v2 simplifies the `master` engine (fewer
search tricks, scalar NNUE code, fewer training scripts), adds null-move
pruning, killer moves and simple LMR, and adds a macOS build with a browser
GUI (`mac/`). Every number, name, default and file path in these pages was
taken from the source code. Where the code disagrees with older notes (for
example outdated code comments), the code wins and the difference is
pointed out.

## Chapters

| # | File | What it covers |
|---|---|---|
| 01 | [01_overview.md](01_overview.md) | What the project is, architecture diagrams, libraries and programs (including the macOS build), folder layout, git history, outdated code comments |
| 02 | [02_board_and_movegen.md](02_board_and_movegen.md) | Board representation (`chess::Position` and the fast `SearchBoard`), move encoding, move generation, make/unmake, legality, FEN, SAN/UCI notation, game endings, Zobrist keys, perft |
| 03 | [03_search.md](03_search.md) | Negamax alpha-beta, iterative deepening, transposition table, quiescence, staged move ordering, killer moves, null-move pruning, late move reductions and how the switches gate them, mate scores, time management, stop handling, node counting |
| 04 | [04_evaluation.md](04_evaluation.md) | The default piece-square evaluation (exact tables) and the NNUE evaluation: feature indexing, king buckets, accumulators, incremental updates, quantisation, `.nnue` file format, `EvalFile` loading and errors |
| 05 | [05_uci_and_options.md](05_uci_and_options.md) | Every UCI command and console extra, every UCI option (type, default, min, max, effect), output formats, example sessions |
| 06 | [06_gui_app.md](06_gui_app.md) | The Windows desktop app: layout, every button and control, keyboard and mouse, move navigation, engine opponent, think time, depth/nodes/eval display, classifier icons, variety, opening strip; plus the macOS browser GUI (`mac/app.py`, `mac/index.html`): buttons and HTTP endpoints |
| 07 | [07_move_classifier.md](07_move_classifier.md) | How every move label (book, best, excellent, good, inaccuracy, mistake, blunder, brilliant) is decided: formulas, order of checks, sacrifice test, icons and colours |
| 08 | [08_opening_book.md](08_opening_book.md) | Opening data (lichess-org/chess-openings, CC0), generator script, generated header, position keys, book labels, leaving book, opening names, display |
| 09 | [09_move_variety.md](09_move_variety.md) | `MoveVarietyCp` / `MoveVarietySeed`: candidate moves, root score pass, time reserve, mate skip, fallbacks, app control |
| 10 | [10_testing_and_build.md](10_testing_and_build.md) | Build commands, CMake targets and flags, every test suite and what it checks, running one test |
| 11 | [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md) | Scripts in `tools/`, the NNUE data → training → export pipeline (king-bucket net), why the Lichess eval DB is streamed |
| 12 | [12_known_limits.md](12_known_limits.md) | Honest list of limitations and caveats |
| 13 | [13_glossary.md](13_glossary.md) | Glossary of all terms (cp, mate score, TT, PV, SCReLU, accumulator, bucket, QA, QB, UCI, PGN, ECO, …) |

Older design document: [NNUE_ENGINE_PLAN.md](NNUE_ENGINE_PLAN.md) (the
original two-week plan; it describes intentions, not necessarily what was
built – the chapters above describe what was built).

## Suggested reading order

1. **Overview** (01) for the big picture.
2. **Board** (02) → **Evaluation** (04) → **Search** (03): the core of any
   chess engine – how positions are stored, how they are scored, and how the
   engine looks ahead.
3. **UCI** (05) and **App** (06): how you and other programs use it.
4. **Classifier** (07), **Opening book** (08), **Variety** (09): the newest
   features.
5. **Build/test** (10), **Tools/training** (11), **Limits** (12).
6. Keep the **Glossary** (13) open on the side.

## Quick facts

| Item | Value |
|---|---|
| Language / platform | C++20, Windows (Win32 + GDI+), MinGW-w64 GCC, CMake ≥ 3.20; macOS: engine only (`mac/CMakeLists.txt`) + Python browser GUI |
| Programs | `chess_engine.exe` (app), `basic_search.exe` (UCI engine), `convert_lichess.exe` (training data tool); on macOS `mac/build/basic_search` + `mac/app.py` (http://127.0.0.1:8777/) |
| Search switches | `TranspositionTable`, `Quiescence`, `RepetitionDetection` (all on by default); killers need the TT, null move and LMR need quiescence |
| Default evaluation | Piece-square: values P 100, N 320, B 330, R 500, Q 900, K 0 × square weight 90–110 % |
| NNUE nets | `nets/nn_hka512_v1.nnue` (768×8 king buckets → 512×2 → 1, used by the app), `nets/nn512_v1.nnue` (768 → 512×2 → 1); SCReLU, QA 255, QB 64, scale 400 |
| Mate score | `MateScore = 100000`, `MateThreshold = 99000` |
| Default hash | 16 MB (`Hash`, 1–4096) |
| Tests | 11 CTest entries from 10 test programs |
| Opening data | lichess-org/chess-openings (CC0), compiled into the exe |

## Conventions used in these docs

- `code` font = names exactly as they appear in the source or on the command line.
- Paths are relative to the repository root `chess-engine/` unless they start with a drive letter.
- "cp" = centipawns; scores are from the side to move's point of view unless stated otherwise.
- Square names use the usual a1–h8; square *indexes* are `a1 = 0 … h8 = 63`.
