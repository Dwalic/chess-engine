# 13 – Glossary

Short explanations of every term used in this documentation. Where a term
has a concrete value or name in *this* project, it is given, with a link to
the chapter that explains it in full.

## Chess and notation

| Term | Meaning |
|---|---|
| **Ply** | One move by one side (a half-move). "Depth 8" means the search looks 8 plies ahead. |
| **Move (full move)** | One move by White plus one by Black. FEN's last field counts full moves. |
| **FEN** | Forsyth–Edwards Notation: one text line describing a position (piece placement, side to move, castling rights, en passant square, half-move clock, full-move number). Example start position: `rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1`. See [02_board_and_movegen.md](02_board_and_movegen.md). |
| **EPD** | Extended Position Description: like FEN but usually without the two move counters; used for opening files in match tools. |
| **SAN** | Standard Algebraic Notation, the human notation: `e4`, `Nf3`, `exd5`, `O-O`, `e8=Q+`, `Qxf7#`. The app's move list and the opening book TSV files use it. |
| **UCI move / long algebraic** | Coordinates only: `e2e4`, `g1f3`, `e7e8q`. Used on the UCI protocol. |
| **PGN** | Portable Game Notation, the standard text file format for whole games (tags + SAN moves). Match results in `matches/` are PGN files. |
| **ECO** | Encyclopaedia of Chess Openings code, a letter A–E plus two digits (e.g. `C60` = Ruy Lopez). The opening book TSV files are split by the first letter (`a.tsv` … `e.tsv`). See [08_opening_book.md](08_opening_book.md). |
| **Book move / in book** | A move that is part of known opening theory (here: the lichess-org/chess-openings list). |
| **Castling rights** | Whether each side may still castle king-side (K/k) or queen-side (Q/q). |
| **En passant** | The special pawn capture right after a two-square pawn push. |
| **Fifty-move rule** | Draw claim after 50 moves by each side (100 plies) with no capture and no pawn move. |
| **Threefold repetition** | Draw when the same position (same side to move, castling and en passant rights) occurs three times. |
| **Insufficient material** | Draw when neither side can possibly mate (e.g. K vs K, K+N vs K). |
| **Stalemate** | The side to move has no legal move and is not in check: draw. |
| **Checkmate** | The side to move is in check and has no legal move: loss. |
| **Sacrifice** | Giving up material on purpose for another advantage. The classifier has an exact test for it, see [07_move_classifier.md](07_move_classifier.md). |

## Board representation and move generation

| Term | Meaning |
|---|---|
| **Square index** | Squares are numbered `a1 = 0, b1 = 1, … h1 = 7, a2 = 8, … h8 = 63` (rank × 8 + file). `square ^ 56` flips a square vertically (a1 ↔ a8). |
| **Mailbox** | An array of 64 entries saying which piece stands on each square. |
| **Bitboard** | A 64-bit integer with one bit per square, e.g. "all white knights". Fast for attack tests. `SearchBoard` keeps both a mailbox and bitboards. |
| **Pseudo-legal move** | A move that follows the piece movement rules but may leave the own king in check. Legal moves are the pseudo-legal moves that do not. |
| **Make / unmake** | Changing one board in place to play a move, and changing it back exactly. Faster than copying the whole position at every node. |
| **Copy-make** | The simpler alternative: copy the position, then make the move on the copy. Used by `chess::Position`. |
| **Perft** | "Performance test": count all leaf positions of the legal move tree to a fixed depth and compare with known numbers. Proves the move generator is correct. See `tests/perft.cpp`. |
| **Zobrist hash** | A 64-bit key for a position, built by XOR-ing a random number for every (piece, square), the side to move, the castling rights (one key per 16 combinations) and the en passant file (only when an en passant capture is possible). Here the keys are fixed pseudo-random numbers made with splitmix64 at compile time (`search_board.hpp`). Used by the transposition table and repetition detection. |

## Search

| Term | Meaning |
|---|---|
| **Node** | One position visited by the search. **nps** = nodes per second. |
| **Depth** | How many plies the main search looks ahead before quiescence takes over. |
| **Seldepth** | The deepest ply reached including quiescence. Not printed by this engine. |
| **Minimax / Negamax** | Pick the move that is best assuming the opponent also plays best. Negamax writes this with one function: the score for one side is minus the score for the other. |
| **Alpha-beta** | Minimax that skips ("prunes") branches that cannot change the result. *Alpha* is the best score the side to move is already sure of, *beta* is the most the opponent will allow. A **beta cutoff** (fail high) happens when a move scores ≥ beta. |
| **Fail high / fail low** | Score ≥ beta (too good, opponent avoids this line) / score ≤ alpha (not good enough). |
| **Null window** | A window `(alpha, alpha + 1)`: the search only answers "is the score above alpha or not?". Cheap. Used here by null-move pruning, the first (reduced) LMR search and the move variety root pass. |
| **PV (principal variation)** | The line of best moves the search expects for both sides. Printed after `pv` in UCI `info` lines. |
| **PVS (principal variation search)** | Search the first move with the full window, all others with a null window; re-search only if one turns out better. **Not in v2**: it was removed (the old `PVS` option is gone); every move is searched with the normal alpha-beta window, the root included. |
| **Iterative deepening** | Search depth 1, then 2, then 3, …, until time runs out. Earlier iterations fill the TT and improve move ordering, and there is always a finished best move to play. |
| **TT (transposition table)** | A hash table (indexed by Zobrist key) that stores results of positions already searched (score, depth, bound type, best move). The same position reached by a different move order is then not searched again. Size set with the `Hash` option in MB (default 16). See [03_search.md](03_search.md). |
| **Bound type (exact / lower / upper)** | What a TT score means: the exact value, at least this value (from a beta cutoff), or at most this value (all moves failed low). |
| **Quiescence search (qsearch)** | At depth 0, keep searching captures and promotions (all moves when in check) until the position is quiet, so the evaluation is not taken in the middle of an exchange. UCI option `Quiescence`, which also switches null-move pruning and LMR on or off. |
| **Stand pat** | In quiescence, the side to move may "stand" on the static evaluation instead of capturing. |
| **Move ordering** | Searching likely-best moves first so alpha-beta cuts off sooner. Here, in stages: the TT (hash) move, then noisy moves (captures, en passant, promotions) by MVV-LVA, then the killer moves, then the other quiet moves. At the root, iterative deepening puts the previous iteration's best move first. |
| **MVV-LVA** | "Most valuable victim, least valuable attacker": captures of big pieces first, and among those, captures with the cheapest piece first. |
| **Killer move** | A quiet move that caused a beta cutoff at the same ply in a sibling node. This engine keeps **2 per ply** (the newest first) and tries them right after the captures. Only active when `TranspositionTable` is on; no option of its own. Reset for every new search. |
| **Null-move pruning (NMP)** | "Pass" (let the opponent move twice) and search with a null window around beta at reduced depth; if that still fails high, the node is almost surely a cutoff and returns early. Here: reduction R = 2 + depth/4, only at depth ≥ 3, not in check, not twice in a row, beta not a mate score, the side to move has a non-pawn piece (zugzwang guard) and static eval ≥ beta. A mate score found after the pass returns beta instead. Only active when `Quiescence` is on; no option of its own. |
| **LMR (late move reductions)** | Search moves that come late in the ordered list at reduced depth; re-search at full depth only if they look good. Here the simple form: a quiet move searched after ≥ 4 legal moves were already tried, at depth ≥ 3, with neither side in check, first gets a null-window search at depth − 2; only if it scores above alpha is it re-searched at depth − 1 with the full window. Only active when `Quiescence` is on; no option of its own. |
| **Not in v2: history heuristic, delta pruning, futility / reverse futility pruning, late move pruning, razoring, check extension** | Standard tricks the `master` branch had (each with its own UCI option). `chess-engine-v2` removed them to keep the search easy to explain; the only search switches left are `TranspositionTable`, `Quiescence` and `RepetitionDetection`. See [03_search.md](03_search.md). |
| **Mate score** | A score that means "forced mate". Here `MateScore = 100000`; a mate found *n* plies from the root scores `100000 − n`, and anything with absolute value above `MateThreshold = 99000` is a mate score. UCI prints these as `score mate N` (moves, not plies). |
| **Draw score** | 0. |
| **Soft / hard time limit** | Soft: do not start a new iteration after this. Hard: abort the running iteration. Computed by `computeTimeBudget()` in `search/src/uci.cpp`. See [05_uci_and_options.md](05_uci_and_options.md). |
| **MultiPV** | Showing several best lines at once. **Not supported** by this engine; move variety uses its own root pass instead (see [09_move_variety.md](09_move_variety.md)). |

## Evaluation

| Term | Meaning |
|---|---|
| **cp (centipawn)** | 1/100 of a pawn. +100 cp ≈ the side is one pawn up. Scores are from the side to move's point of view in the search and in UCI output. |
| **Static evaluation** | The score of a position without searching (the evaluation function itself). |
| **psq (piece-square) evaluation** | The default hand-written evaluation: each piece's value (P 100, N 320, B 330, R 500, Q 900, K 0) times a square weight in percent (90 % in corners up to 110 % in the centre). See [04_evaluation.md](04_evaluation.md). |
| **Tapered evaluation** | Mixing a middlegame and an endgame score by game phase. **Not used** by the psq evaluation here (one table for every piece and every phase). |
| **NNUE** | "Efficiently Updatable Neural Network": a small neural net whose first layer is updated incrementally move by move, so it is cheap enough to call at every search node. |
| **Feature / input** | One input neuron of the net. Here, "a piece of colour c and type t on square s" (768 of them, or 768 × 8 with king buckets). |
| **Perspective** | The net is evaluated from both White's and Black's point of view; Black's view uses vertically flipped squares. |
| **Accumulator** | The 512 hidden-layer sums for one perspective: bias plus the weight rows of all active features. Updated incrementally (add rows for pieces that arrive, subtract for pieces that leave) instead of recomputed. |
| **King bucket** | The king-bucket net (`nn_hka512_v1`) has 8 different first-layer weight sets; which one is used depends on where the perspective's own king stands. When the king moves to another bucket (or across the d/e mirror line) that perspective's accumulator is rebuilt from scratch: bias plus one row per piece. |
| **Mirroring (horizontal)** | In the king-bucket net, if the own king is on files e–h the board is flipped left–right, so only 32 king squares need buckets. |
| **HalfKA / HalfKA-lite** | Feature sets that combine "own king square" with each piece. "Lite" here means 8 coarse buckets instead of all 64 king squares. |
| **SCReLU** | Squared Clipped ReLU activation: `clamp(x, 0, 1)²` (in integers: `clamp(acc, 0, QA)²`). |
| **Quantisation** | Storing the trained float weights as integers so inference is fast. |
| **QA** | The scale of the first layer: weights and biases are multiplied by `QA = 255`. |
| **QB** | The scale of the output weights: multiplied by `QB = 64`. The output bias is scaled by `QA × QB`. |
| **Scale (400)** | The net predicts a score that is multiplied by 400 to get centipawns. |
| **SIMD / AVX2** | CPU instructions that process many numbers at once (AVX2: 256-bit registers = 16 × int16). v2 has no hand-written SIMD kernels: the NNUE code is plain scalar loops that the compiler auto-vectorises at `-O3`; Windows Release builds add `-mavx2` so it can use AVX2. |
| **`.nnue` file** | The net file format of this project: little-endian header with magic `0x45554E4E` ("NNUE"), version 1, feature set 1 or 2, sizes, weights, and an FNV-1a 32-bit checksum. See [04_evaluation.md](04_evaluation.md). |
| **FNV-1a** | A simple, fast hash used here as the `.nnue` file checksum. |
| **WDL** | Win/Draw/Loss: game result used (optionally mixed with the eval) as a training target. |
| **Win probability / expected points** | Turning a cp score into a 0–1 chance. The classifier uses `W = 1 / (1 + e^(−0.00368208 × cp))`. See [07_move_classifier.md](07_move_classifier.md). |

## Protocols, tools and data

| Term | Meaning |
|---|---|
| **UCI** | Universal Chess Interface: the text protocol between a chess GUI and an engine (`uci`, `isready`, `position`, `go`, `bestmove` …). See [05_uci_and_options.md](05_uci_and_options.md). |
| **UCI option** | A setting the GUI changes with `setoption name <Name> value <v>`. Types: `check` (boolean), `spin` (integer with min/max), `string`. |
| **cutechess(-cli)** | A tool for running engine-vs-engine matches. Lives in `tools/cutechess/` (not committed). |
| **Stockfish / UCI_Elo** | The strongest open-source engine; with `UCI_LimitStrength` and `UCI_Elo` it plays at a chosen strength. Used as a sparring partner (`tools/stockfish/`, not committed). |
| **lichess-bot** | The bridge program that lets a UCI engine play on lichess.org as a bot account. It lives outside this repository. |
| **Lichess eval DB** | `lichess_db_eval.jsonl.zst`: millions of positions with Stockfish evaluations, used as NNUE training data. Huge when decompressed, so it is always **streamed** through `zstd -dc` into the converter. See [11_tools_and_nnue_training.md](11_tools_and_nnue_training.md). |
| **zstd** | Zstandard compression; `zstd -dc file.zst` decompresses to stdout (a pipe) without writing a file. |
| **JSONL** | JSON Lines: one JSON object per line. |
| **TSV** | Tab-separated values. The opening files are TSV with columns `eco`, `name`, `pgn`. |
| **CC0** | "No rights reserved" public-domain dedication; the opening data uses it. |
| **CC BY-SA 3.0** | Licence of the cburnett piece images (attribution, share-alike). |
| **CMake / CTest** | The build system generator and its test runner. See [10_testing_and_build.md](10_testing_and_build.md). |
| **MinGW-w64** | The GCC compiler for Windows used to build this project. |
| **GDI+ / Win32** | The Windows drawing library and the native Windows API the app is written with. |
| **Child process / pipe** | The app starts `basic_search.exe` as a separate program and talks to it by writing to its standard input and reading its standard output. The macOS browser GUI (`mac/app.py`) does the same with `mac/build/basic_search`. |
| **python-chess** | The Python chess library (`pip install chess`). Used by `mac/app.py` for the board, legal moves, SAN and game end (listed in `pyproject.toml`, but no script in `tools/` imports it). |
