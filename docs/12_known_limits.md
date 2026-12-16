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
| **Windows app's NNUE opponent uses only the king-bucket net** | *Opponent: NNUE* always loads `nets/nn_hka512_v1.nnue` (`defaultNnuePath()` in `engine_ui/engine_process.cpp`; on `master` it was `nn512_v1`). The plain net `nets/nn512_v1.nnue` can only be used through UCI `setoption name EvalFile value <path>` (cutechess, lichess-bot, console) or the *Eval* button of the macOS browser GUI. There is no net picker in the Windows app. |
| **Failed net load is quiet in UCI** | A bad `EvalFile` path prints only `info string error: cannot load EvalFile <path> (<reason>), using the piece-square evaluation`, **unloads any net that was loaded before**, and the engine keeps playing with psq. GUIs often hide `info string` lines. (The app itself does show a dialog for the NNUE opponent.) |
| **Relative `EvalFile` paths** | Resolved from the engine's working folder, which GUIs often set elsewhere. Always use an absolute path. |
| **TT not cleared on net change** | Changing `EvalFile` does not clear the hash table; only `ucinewgame` does (in practice the table is reset per search anyway, see §2). |
| **AVX2 required for Release exes** | The Windows Release builds pass `-mavx2` to *all* code (so the compiler can vectorise the scalar NNUE loops), so those exes need an AVX2 CPU. Build with `-DCHESS_RELEASE_ARCH=` for older CPUs. There is no run-time CPU check. `mac/CMakeLists.txt` adds no such flag. |
| **Memory** | A `Network` object always reserves room for the 8-bucket weights (about 6 MiB), even when the plain 768-input net is loaded. |

## 2. Search

| Limitation | Details |
|---|---|
| **Single-threaded** | One search thread. There is no `Threads` option. |
| **TT does not carry over between moves** | Every new search increments the TT generation and `probe()` only accepts entries of the current generation, so each `go` starts with an effectively empty table. The killer table is also reset per search (each search builds a new `Searcher`). See [03_search.md](03_search.md). |
| **One entry per TT slot** | No buckets; replacement is simple. |
| **Missing standard techniques** | v2 deliberately keeps the search small. There is no PVS (the root and every node use the plain alpha-beta window), no history heuristic, no futility / reverse futility / late move pruning, no razoring, no delta pruning, no check extension (all of these existed on `master` and were removed). Also no aspiration windows, no SEE (static exchange evaluation – losing captures are not detected for ordering or pruning), no quiet checks in quiescence, no TT in quiescence, no singular extensions, no counter-move heuristic. |
| **Switches gate more than their name says** | Killer moves only run when `TranspositionTable` is on; null-move pruning and LMR only run when `Quiescence` is on. So `setoption name Quiescence value false` also turns off null move and LMR, and turning the TT off also turns off killers. There are no separate options for them. See [03_search.md](03_search.md). |
| **Simple null move and LMR** | Null-move pruning has no verification search; the only zugzwang guard is "side to move has a non-pawn piece" (plus static eval ≥ beta), so a zugzwang position with pieces can still be pruned wrongly. LMR uses one fixed reduction (1 extra ply) instead of a depth/move-number table. |
| **No MultiPV, no pondering** | `go ponder` is treated like `go infinite`, `ponderhit` just lets the search finish, and `bestmove` never has a `ponder` move. |
| **Ignored `go` limits** | `go nodes`, `go mate` and `searchmoves` are ignored. A plain `go nodes N` becomes a depth-4 search (`DefaultGoDepth = 4`). |
| **Short PV** | The `pv` in `info` lines is only the best move, not a full line. No `seldepth` or `hashfull`. |
| **Repetition rule in search** | Inside the search, a **single** earlier repetition already scores 0 (common engine practice, but it differs from the real threefold rule). Game history kept for repetition is capped (1024 positions in `SearchBoard::addHistory`). |
| **No insufficient-material draws in search** | The search does not know K vs K, K+N vs K etc. are draws. Only the game rules in `chess::Game` (app) detect them. |
| **Stop before depth 1** | If `stop` arrives before depth 1 finishes, the engine answers `bestmove 0000`. |
| **Outdated comments** | The top comment of `basic_search.hpp` still calls it a "beginner" engine with "plain negamax + alpha-beta to a fixed depth" that reuses `chess::Position` / `chess::MoveGenerator`. `basic_search_main.cpp` says "setoption (ignored)". `engine_ui/chess_app.hpp`, `engine_ui/engine_process.hpp` and a `CMakeLists.txt` comment still name `nn512_v1.nnue` as the app's net, and `CMakeLists.txt` still mentions run-time AVX2 kernels. The code is right, the comments are old (see [01_overview.md](01_overview.md) §5). |

## 3. UCI front end

| Limitation | Details |
|---|---|
| **`uci` shows current values as "default"** | The `option ... default` lines for the search switches print the *current* value (`searchOptions()`), so after `setoption name Quiescence value false` a new `uci` prints `default false`. A test relies on this. |
| **Option values are case sensitive** | Option *names* are case-insensitive, but only `true`, `1` or `on` switch a check option on (`TRUE` turns it off). |
| **Values re-joined with single spaces** | `setoption` re-joins the value tokens with one space, so a path with two spaces in a row would break. |
| **`MoveClassifiers` blocks `position`** | With `MoveClassifiers` on, every `position` command runs 1–2 depth-6/5 searches on the main thread (up to 5 s each), cannot be stopped, clears the engine's hash table, and `isready` waits for it. It uses whatever evaluation is set (NNUE if `EvalFile` is set). Keep it off for real games. See [07_move_classifier.md](07_move_classifier.md). |
| **`basic_go` ignores game history** | The console command cannot see repetitions. |

## 4. Move classifier

| Limitation | Details |
|---|---|
| **Labels are only as good as the psq engine** | The Windows app's classifier always uses the psq evaluation at depth 6 (before) / 5 (after), even when you play the NNUE opponent. (The macOS browser GUI's classifier uses the net picked with its *Eval* button.) |
| **Shallow, psq-flavoured judgement** | Depth 6 is shallow (it was 12 on `master`), so labels can change with the depth. Example from the ctest run made for these docs: at depth 6, `move e2e4 class best ... bestmove e2e4 best cp 36`; at depth 5 (the determinism test), `move g1h3 class inaccuracy ... bestmove d2d4 best cp 39`. One ply more or less changes the engine's favourite first move. The test only requires best, excellent or good for 1.e4 – and the opening book normally labels these moves *book* first. |
| **Material-only sacrifice test** | "Brilliant" needs a sacrifice measured purely by material (P1 N3 B3 R5 Q9, threshold 2 pawns) with a capture play-out capped at 16 plies. Checks, mating threats and quiet threats are not seen, so some real sacrifices are missed and some "sacrifices" are just exchanges that the material count misjudges. |
| **Who gets labelled** | Against the engine only your moves get labels. In *Opponent: Human* mode **both** sides are labelled. |
| **Toggle behaviour** | Turning Classify off deletes all labels; turning it back on only labels moves played from then on (old moves are not re-analysed). |
| **Speed** | Each label needs 1–2 fixed-depth searches (depth 6 / 5, capped at 5 s each). At depth 6 these are quick in a Release build; Debug builds are much slower. |

## 5. Opening book

| Limitation | Details |
|---|---|
| **Odd moves count as book** | Anything in the lichess-org/chess-openings list is "book", including dubious lines such as 1.Nh3 (Amar Opening) or 2.Qh5 (Parham Attack). |
| **No book after transposition back** | Once one move leaves the book, book ends for the rest of the game, even if a later move reaches a book position by another move order. |
| **Engine moves count too** | The engine's replies advance (or end) the book state, so if the engine leaves book, your later moves get eval labels. |
| **Names, not moves** | The book only labels and names positions. The engine does **not** play from it; it always searches. |
| **UCI build timing** | In UCI mode the book is built (48 ms in the test run for these docs) the first time a `position` command runs with `MoveClassifiers` on, not at startup. |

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
| **Windows only** | Win32 + GDI+, built with MinGW-w64 GCC. No Linux build. On macOS only the engine builds (`mac/CMakeLists.txt`) and the browser GUI in `mac/` stands in for the app (§7a). |
| **No game clock** | The engine opponent gets a fixed time per move (Think 1/2/5/10/30 s, default 1 s). No clock for the human. |
| **No PGN import/export, no resign/draw offer, no sound** | Only FEN copy/load. The "draw by agreement" text exists in the code but can never appear. |
| **Eval display** | The eval shown is the engine's own score for its last move, and only when playing against the engine. |
| **Browsing old moves** | While viewing an old position, the FEN box and *Copy* still show the latest position. |
| **Captured-piece icons after promotion** | "Captured" pieces are computed as *starting count minus pieces still on the board* (`drawPlayerBar` area of `chess_app.cpp`), so after a promotion the promoted pawn shows up as captured even though nobody took it. |
| **DPI** | The app uses the main screen's DPI at startup and does not re-layout when moved to a monitor with a different scale. |
| **Engine side** | The engine always plays the side at the top of the board; *Flip board* switches sides. Undo against the engine takes back two plies. |

See [06_gui_app.md](06_gui_app.md).

## 7a. macOS browser GUI (`mac/`)

| Limitation | Details |
|---|---|
| **Hard-coded paths** | `mac/launch.sh` uses `$HOME/Development/chess-engine/mac` and `./venv/bin/python`; `mac/stop.sh` kills by command-line pattern. Elsewhere, run `app.py` by hand. Both scripts are zsh. |
| **Fewer features than the Windows app** | Always starts from the start position (no FEN load/copy), no move navigation, no themes or animations, no tests. |
| **Opening name needs Classify** | The name comes only from the classifier process's `info string classify … opening …` output, so it appears only for moves played with Classify on. |
| **Variety range** | `app.py` clamps `variety` to 0..50, the engine's own maximum for `MoveVarietyCp` (the button offers 0/10/25/50). |
| **Local only, no auth** | The server listens on `127.0.0.1:8777` by default and has no authentication; setting `CHESS_HOST` to another address exposes it to the network. |
| **Draws claimed at once** | Game end uses `python-chess` with `claim_draw=True`, so a claimable threefold repetition or fifty-move draw ends the game immediately. |

See [06_gui_app.md](06_gui_app.md) §13.

## 8. Tools, training and build

| Limitation | Details |
|---|---|
| **Training needs a CUDA GPU** | `train_hka.py` is written for CUDA. There are no Python tests (`pyproject.toml` points pytest at `tests/python`, which does not exist) and `torch` is not listed in `pyproject.toml`. |
| **Converter drops positions** | `convert_lichess` skips mate scores, positions in check, and capture/promotion best moves, so the `flags` field in the training data is always 0. |
| **Plain net cannot be retrained** | v2 removed the scripts that trained and exported `nets/nn512_v1.nnue`; only the king-bucket pipeline (`train_hka.py`, `export_hka.py`) is left. The v1 net still loads and is still tested (`chess_nnue`). |
| **Plan vs reality** | `docs/NNUE_ENGINE_PLAN.md` describes the original plan (hidden size 256, AdamW, simdjson, embedded net). What was built is different (512, Adam, hand-written JSON parser, net loaded at run time). Trust chapters 04 and 11. |
| **Training data not in git** | `data/raw`, `data/processed` and `models/` are ignored. The exact arguments used for the committed nets come from local logs, not from the repo. |
| **Huge database** | The Lichess eval DB must always be streamed (`zstd -dc … \| convert_lichess`), never decompressed to disk. See [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md). |
| **Stale test comment** | `tests/engine_play_tests.cpp` says "nets/ is not in git", which is no longer true. |

## 9. Core rules library

| Limitation | Details |
|---|---|
| **Slow legal move generation** | `chess::MoveGenerator` copies the whole position for each pseudo-legal move to test legality. That is fine for the app and tests; the search uses the fast `SearchBoard` instead. |
| **`Position::makeMove` trusts its input** | It does not check legality; callers (`Game`) must check first. |
| **Automatic draws** | `chess::Game` ends the game automatically on the fifty-move rule and threefold repetition (no "claim" step). |
| **En passant square differences** | `chess::Position` always records the en passant square after a double pawn push; `SearchBoard` keeps it only if an enemy pawn attacks it; `Game` and the book key keep it only if the capture is legal. They differ only when the capturing pawn is pinned. |

See [02_board_and_movegen.md](02_board_and_movegen.md).
