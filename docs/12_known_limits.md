# 12 – Known limitations and caveats

An honest list of what the project does **not** do, or does only roughly.
Every item was found in the code (or confirmed by a test). Each one links
to the chapter with the details. This list helps when you present the
project ("what would you improve next?") and explains behaviour that may
look like a bug but is in fact a design limit.

---

## 1. Evaluation

| Limitation | Details |
|---|---|
| **Default evaluation is very simple** | Without `EvalFile` the engine uses the piece-square (psq) evaluation: material (P 100, N 320, B 330, R 500, Q 900, K 0) × one shared square-weight table (90–110 %). There is **no** king safety, pawn structure, mobility, bishop pair, passed pawns, tempo or endgame knowledge. See [04_evaluation.md](04_evaluation.md). |
| **Not tapered** | One table for all phases. The king gets no score for its square at all (value 0), so it is not encouraged to castle in the middlegame or to centralise in the endgame. |
| **Coarse and biased scores** | Because the bonus is a *percentage* of the piece value, heavy pieces get large centralisation bonuses (a queen moving from a corner to the centre gains about +180 cp, a pawn at most +20 cp). Moves are often separated by large, artificial steps. For example 1.Nf3 is worth +38 cp statically but 1.e4 only +10 cp. |
| **NNUE is not the default** | The trained nets are only used when `EvalFile` is set. The engine and the move classifier use psq otherwise. |
| **App's NNUE opponent uses only the first net** | *Opponent: NNUE* always loads `nets/nn512_v1.nnue` (`defaultNnuePath()` in `engine_ui/engine_process.cpp`). The king-bucket net `nets/nn_hka512_v1.nnue` can only be used through UCI `setoption name EvalFile value <path>` (cutechess, lichess-bot, console). There is no net picker in the app. |
| **Failed net load is quiet in UCI** | A bad `EvalFile` path prints only `info string error: cannot load EvalFile <path> (<reason>), using the piece-square evaluation`, **unloads any net that was loaded before**, and the engine keeps playing with psq. GUIs often hide `info string` lines. (The app itself does show a dialog for the NNUE opponent.) |
| **Relative `EvalFile` paths** | Resolved from the engine's working folder, which GUIs often set elsewhere. Always use an absolute path. |
| **TT not cleared on net change** | Changing `EvalFile` does not clear the hash table; only `ucinewgame` does (in practice the table is reset per search anyway, see §2). |
| **AVX2 required for Release exes** | Release builds pass `-mavx2` to *all* code, so those exes need an AVX2 CPU. Build with `-DCHESS_RELEASE_ARCH=` for older CPUs. |
| **Memory** | A `Network` object always reserves room for the 8-bucket weights (about 6 MiB), even when the plain 768-input net is loaded. |

## 2. Search

| Limitation | Details |
|---|---|
| **Single-threaded** | One search thread. There is no `Threads` option. |
| **TT does not carry over between moves** | Every new search increments the TT generation and `probe()` only accepts entries of the current generation, so each `go` starts with an effectively empty table. Killer and history tables are also reset per search. See [03_search.md](03_search.md). |
| **One entry per TT slot** | No buckets; replacement is simple. |
| **Missing standard techniques** | No aspiration windows, no SEE (static exchange evaluation – losing captures are not detected for ordering or pruning), no quiet checks in quiescence, no TT in quiescence, no singular extensions, no counter-move heuristic. |
| **Razoring must stay off** | `Razoring` (default `false`) missed mates in testing, because quiescence does not search checking moves. Delta pruning also ignores checks; its margin is tuned for psq values, not NNUE. |
| **No MultiPV, no pondering** | `go ponder` is treated like `go infinite`, `ponderhit` just lets the search finish, and `bestmove` never has a `ponder` move. |
| **Ignored `go` limits** | `go nodes`, `go mate` and `searchmoves` are ignored. A plain `go nodes N` becomes a depth-4 search (`DefaultGoDepth = 4`). |
| **Short PV** | The `pv` in `info` lines is only the best move, not a full line. No `seldepth` or `hashfull`. |
| **Repetition rule in search** | Inside the search, a **single** earlier repetition already scores 0 (common engine practice, but it differs from the real threefold rule). Game history kept for repetition is capped (1024 positions in `SearchBoard::addHistory`). |
| **No insufficient-material draws in search** | The search does not know K vs K, K+N vs K etc. are draws. Only the game rules in `chess::Game` (app) detect them. |
| **Stop before depth 1** | If `stop` arrives before depth 1 finishes, the engine answers `bestmove 0000`. |
| **Outdated comments** | `basic_search.hpp` still calls it a "simple fixed-depth negamax" engine, and its `SearchOptions` comment says killers are not reduced by LMR (they are, just one ply less). `basic_search_main.cpp` says "setoption (ignored)". The code is right, the comments are old. |

## 3. UCI front end

| Limitation | Details |
|---|---|
| **`uci` shows current values as "default"** | The `option ... default` lines for the search switches print the *current* value (`searchOptions()`), so after `setoption name NullMove value false` a new `uci` prints `default false`. A test relies on this. |
| **Option values are case sensitive** | Option *names* are case-insensitive, but only `true`, `1` or `on` switch a check option on (`TRUE` turns it off). |
| **Values re-joined with single spaces** | `setoption` re-joins the value tokens with one space, so a path with two spaces in a row would break. |
| **`MoveClassifiers` blocks `position`** | With `MoveClassifiers` on, every `position` command runs 1–2 depth-12/11 searches on the main thread (up to 5 s each), cannot be stopped, clears the engine's hash table, and `isready` waits for it. It uses whatever evaluation is set (NNUE if `EvalFile` is set). Keep it off for real games. See [07_move_classifier.md](07_move_classifier.md). |
| **`basic_go` ignores game history** | The console command cannot see repetitions. |

## 4. Move classifier

| Limitation | Details |
|---|---|
| **Labels are only as good as the psq engine** | The app's classifier always uses the psq evaluation at depth 12 (before) / 11 (after), even when you play the NNUE opponent. |
| **1.e4 is "worse" than 1.d4** | The engine thinks 1.e4 is about 0.4 pawns worse than 1.d4, so 1.e4 comes out as *good* when judged by eval. The ctest run made for these docs printed `move e2e4 class good ... bestmove d2d4 best cp 33 played cp -8` (see [10_testing_and_build.md](10_testing_and_build.md)); the test itself only requires best, excellent or good – unless the opening book labels it *book* first, which it normally does. |
| **Material-only sacrifice test** | "Brilliant" needs a sacrifice measured purely by material (P1 N3 B3 R5 Q9, threshold 2 pawns) with a capture play-out capped at 16 plies. Checks, mating threats and quiet threats are not seen, so some real sacrifices are missed and some "sacrifices" are just exchanges that the material count misjudges. |
| **Who gets labelled** | Against the engine only your moves get labels. In *Opponent: Human* mode **both** sides are labelled. |
| **Toggle behaviour** | Turning Classify off deletes all labels; turning it back on only labels moves played from then on (old moves are not re-analysed). |
| **Speed** | Each label needs 1–2 fixed-depth searches (about 50–300 ms each in a Release build, capped at 5 s). Debug builds are much slower. |

## 5. Opening book

| Limitation | Details |
|---|---|
| **Odd moves count as book** | Anything in the lichess-org/chess-openings list is "book", including dubious lines such as 1.Nh3 (Amar Opening) or 2.Qh5 (Parham Attack). |
| **No book after transposition back** | Once one move leaves the book, book ends for the rest of the game, even if a later move reaches a book position by another move order. |
| **Engine moves count too** | The engine's replies advance (or end) the book state, so if the engine leaves book, your later moves get eval labels. |
| **Names, not moves** | The book only labels and names positions. The engine does **not** play from it; it always searches. |
| **UCI build timing** | In UCI mode the book is built (≈ 90 ms) the first time a `position` command runs with `MoveClassifiers` on, not at startup. |

See [08_opening_book.md](08_opening_book.md).

## 6. Move variety

| Limitation | Details |
|---|---|
| **Often only one candidate with psq** | Because psq scores are coarse (§1), quiet opening positions often have no second move within 5 or 10 cp, so variety changes nothing (e.g. the start position is always 1.d4). It works better with NNUE scores. |
| **Costs search depth** | With a time limit, variety reserves the last 25 % of the time for the root score pass, so the engine typically searches about one ply less. If the pass does not finish, the true best move is played. |
| **Equal odds** | Every candidate is picked with the same probability; there is no weighting by score. |
| **Reproducibility** | A fixed `MoveVarietySeed` only gives repeatable picks for fixed-depth searches; timed searches reach different depths. The app never sends a seed, so it always seeds from the clock. |
| **Reported score** | The score shown is the best move's score, not the score of the move actually played. |
| **App button** | The Variety button stays clickable with *Opponent: Human*, where it has no effect. |
| **Mates never randomised** | By design: if the best score is a mate score, the normal best move is played. |

See [09_move_variety.md](09_move_variety.md).

## 7. Desktop app

| Limitation | Details |
|---|---|
| **Windows only** | Win32 + GDI+, built with MinGW-w64 GCC. No Linux/macOS build. |
| **No game clock** | The engine opponent gets a fixed time per move (Think 1/2/5/10/30 s, default 1 s). No clock for the human. |
| **No PGN import/export, no resign/draw offer, no sound** | Only FEN copy/load. The "draw by agreement" text exists in the code but can never appear. |
| **Eval display** | The eval shown is the engine's own score for its last move, and only when playing against the engine. |
| **Browsing old moves** | While viewing an old position, the FEN box and *Copy* still show the latest position. |
| **Captured-piece icons after promotion** | "Captured" pieces are computed as *starting count minus pieces still on the board* (`drawPlayerBar` area of `chess_app.cpp`), so after a promotion the promoted pawn shows up as captured even though nobody took it. |
| **DPI** | The app uses the main screen's DPI at startup and does not re-layout when moved to a monitor with a different scale. |
| **Engine side** | The engine always plays the side at the top of the board; *Flip board* switches sides. Undo against the engine takes back two plies. |

See [06_gui_app.md](06_gui_app.md).

## 8. Tools, training and build

| Limitation | Details |
|---|---|
| **Training needs a CUDA GPU** | `train.py` / `train_hka.py` are written for CUDA. There are no Python tests (`pyproject.toml` points pytest at `tests/python`, which does not exist) and `torch` is not listed in `pyproject.toml`. |
| **Converter drops positions** | `convert_lichess` skips mate scores, positions in check, and capture/promotion best moves, so the `flags` field in the training data is always 0. |
| **Hard-coded path** | `perf_old/bench.py` contains a hard-coded absolute path to `nets/nn512_v1.nnue`. |
| **Plan vs reality** | `docs/NNUE_ENGINE_PLAN.md` describes the original plan (hidden size 256, AdamW, simdjson, embedded net). What was built is different (512, Adam, hand-written JSON parser, net loaded at run time). Trust chapters 04 and 11. |
| **Training data not in git** | `data/raw`, `data/processed` and `models/` are ignored. The exact arguments used for the committed nets come from local logs, not from the repo. |
| **Huge database** | The Lichess eval DB must always be streamed (`zstd -dc … \| convert_lichess`), never decompressed to disk. See [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md). |
| **Old README** | `README.md` predates the classifier, book, variety and the king-bucket net and lists only 7 of the 11 tests (see [01_overview.md](01_overview.md) §5). |
| **Stale test comment** | `tests/engine_play_tests.cpp` says "nets/ is not in git", which is no longer true. |

## 9. Core rules library

| Limitation | Details |
|---|---|
| **Slow legal move generation** | `chess::MoveGenerator` copies the whole position for each pseudo-legal move to test legality. That is fine for the app and tests; the search uses the fast `SearchBoard` instead. |
| **`Position::makeMove` trusts its input** | It does not check legality; callers (`Game`) must check first. |
| **Automatic draws** | `chess::Game` ends the game automatically on the fifty-move rule and threefold repetition (no "claim" step). |
| **En passant square differences** | `chess::Position` always records the en passant square after a double pawn push; `SearchBoard` keeps it only if an enemy pawn attacks it; `Game` and the book key keep it only if the capture is legal. They differ only when the capturing pawn is pinned. |

See [02_board_and_movegen.md](02_board_and_movegen.md).
