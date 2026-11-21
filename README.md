# Chess Engine

A native Windows chess application built from scratch in C++20. The project implements a chess engine core, complete game-state management, move validation, and a graphical chessboard using the Win32 API and GDI.

The long-term objective is to extend the engine with game-tree search and a custom NNUE neural network evaluator.

## Features

### Chess Engine Core

- 64-square board representation.
- Legal move generation and validation.
- Pawn, knight, bishop, rook, queen, and king movement.
- Castling (kingside and queenside).
- En passant.
- Pawn promotion.
- Check and checkmate detection.
- Stalemate detection.
- FEN parsing and serialization.
- UCI move notation parsing and serialization.
- Standard Algebraic Notation (SAN) generation.
- Move history and undo.
- Threefold repetition detection.
- Fifty-move rule handling.
- Insufficient material detection.

### Graphical User Interface

A native Windows desktop application implemented using the Win32 API and GDI+, without external GUI frameworks. Everything is custom-drawn in a dark theme with anti-aliased graphics.

- Resizable window; the board scales to fit.
- Drag-and-drop and click-to-move controls.
- Smooth piece animations for moves, castling, captures, undo, and new games.
- Legal-move indicators (dots for quiet moves, rings for captures).
- Selected-square, last-move, and check highlighting.
- Player bars with captured pieces and material balance.
- Move history panel.
- On-board promotion picker.
- Game-over overlay.
- New Game, Undo, Flip Board, and board colour themes (Green, Brown, Blue).
- Copy FEN and Load FEN (press Enter in the FEN box to load).
- Play against the basic search engine (`Opponent` button, see below).

Keyboard shortcuts: `Ctrl+Z` undo, `Ctrl+N` new game, `F` flip board, `Esc` cancel selection.

Piece images are the "cburnett" set by Colin M.L. Burnett (CC BY-SA 3.0), embedded into the executable as resources. See `engine_ui/assets/pieces/LICENSE.txt`.

### Game Management

The `Game` class manages the current position and game state independently of the graphical interface.

It provides:
- Move execution and legality validation.
- Side-to-move tracking.
- Game status and result reporting.
- Game history.
- Undo functionality.
- FEN loading and exporting.
- Draw detection.

For this course project, the fifty-move and threefold repetition conditions are treated as automatic draws rather than claimable draws.

## Architecture

The project is organized into independent modules:

```text
chess-engine/
├── engine/
│   ├── include/chess/
│   └── src/
├── engine_ui/
│   ├── main.cpp
│   ├── chess_app.hpp
│   ├── chess_app.cpp
│   ├── resources.rc
│   └── assets/pieces/
├── search/
│   ├── include/search/
│   └── src/
├── nnue/
│   ├── include/nnue/
│   └── src/
├── training/
├── tests/
├── data/
├── models/
├── experiments/
├── scripts/
├── docs/
├── logs/
├── .vscode/
├── CMakeLists.txt
└── README.md
```

| Module | Responsibility |
|---|---|
| `engine/` | Board representation, move generation, chess rules, and game state |
| `engine_ui/` | Native Windows graphical interface |
| `search/` | Reserved for search algorithms |
| `nnue/` | Reserved for neural network inference |
| `training/` | Reserved for model training |
| `tests/` | Automated correctness tests |
| `data/` | Training datasets |
| `models/` | Trained neural network weights |
| `experiments/` | Experimental configurations and results |

The chess engine core is independent of the GUI, search, and NNUE modules.

## Technologies

- **C++20**
- **GCC 16.1.0**
- **CMake 4.5.1**
- **MinGW-w64**
- **Win32 API**
- **GDI+**
- **Python 3.14.7** (planned training pipeline)
- **PyTorch** (planned neural network training)

## Building

### Requirements

- Windows
- C++20-compatible compiler
- CMake 3.20 or newer
- MinGW-w64 or another compatible compiler toolchain

### Configure

From the project root:

```powershell
cmake -S . -B build -G "MinGW Makefiles"
```

### Build

```powershell
cmake --build build
```

### Run the application

```powershell
.\build\chess_engine.exe
```

### Basic search (UCI engine)

A first, deliberately simple search lives in `search/`: the evaluation is
`sum(pieceValue * squareWeight)` for White minus the same for Black (piece
values P100 N320 B330 R500 Q900, king excluded; a 64-entry centre-heavy weight
table, mirrored for Black), searched with negamax + alpha-beta and iterative
deepening.

The search runs on its own make/unmake board (`search/include/search/search_board.hpp`:
mailbox + bitboards, no heap allocation per node, legality by pin/check tests)
at roughly 9-10 million nodes per second on a desktop CPU. On top of plain
alpha-beta it has MVV-LVA capture ordering, killer moves, a history heuristic,
a transposition table (Zobrist keys), principal variation search, a quiescence
search with delta pruning and repetition detection. Each of these can be
switched off with `setoption` (`KillerMoves`, `HistoryHeuristic`,
`TranspositionTable`, `PVS`, `Quiescence`, `DeltaPruning`,
`RepetitionDetection`, all `true` by default; `Hash` sets the table size in MB).
With all of them off it is exactly the original fixed-depth search (same
moves, scores and node counts), which the tests check.

`basic_search.exe` is a UCI engine, so it can be loaded into cutechess, Arena
and other GUIs. It supports `uci`, `isready`, `ucinewgame`, `setoption`
(see above), `position startpos|fen <fen> [moves ...]`, `stop`, `quit` and
`go depth <n>`, `go movetime <ms>`, `go wtime .. btime .. winc .. binc ..
movestogo ..` (about remaining/30 + 3/4 of the increment, never more than half
the clock) and `go infinite`. A bare `go` searches to depth 4.

```powershell
cmake -S . -B cmake-build-search -G "MinGW Makefiles"
cmake --build cmake-build-search
.\cmake-build-search\basic_search.exe "position startpos; basic_go depth 3"
```

#### Playing against basic search in the app

Build everything (the GUI target also builds `basic_search.exe` next to it),
start the app and click **Opponent: Human** so it reads
**Opponent: Basic search**:

```powershell
cmake -S . -B cmake-build-release -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build cmake-build-release
.\cmake-build-release\chess_engine.exe
```

The engine plays the side at the top of the board: you are White by default;
press **Flip board** (or `F`) to play Black and the engine moves first. It
thinks for 1 second per move (`go movetime 1000`). The status card shows
"engine thinking..." while it searches. **Undo** takes back your last move and
the engine's reply; **New game** and **Load** (FEN) work as usual. Click the
button again to go back to two human players. The app runs `basic_search.exe`
from its own folder as a UCI engine (`uci`, `isready`, `ucinewgame`,
`position fen <start> moves ...`, `go movetime`, reading `bestmove`), so the
two executables must stay together.

`engine_play_tests` (CTest `chess_engine_play`) drives the same UCI client
without the window and checks every engine reply is legal. Human moves can be
piped in:

```powershell
echo e2e4 g1f3 f1c4 | .\cmake-build-release\engine_play_tests.exe .\cmake-build-release\basic_search.exe --stdin
```

Run without arguments to type commands. Besides UCI it keeps a few console
extras: `basic_go depth <n>` (also prints the SAN), `eval`, `d` (FEN), `help`.

Match against Stockfish at its lowest strength with cutechess-cli (see
`matches/`):

```powershell
cutechess-cli.exe -engine cmd=cmake-build-search\basic_search.exe name=BasicSearch proto=uci `
  -engine cmd=tools\stockfish\stockfish.exe name=Stockfish_1320 proto=uci `
    option.UCI_LimitStrength=true option.UCI_Elo=1320 `
  -each tc=10+0.1 -games 2 -repeat -recover -pgnout matches\basic_vs_sf1320.pgn
```

## Testing

The project uses CTest.

Run all tests:

```powershell
ctest --test-dir build --output-on-failure
```

Current test suites:

| Test suite | Coverage |
|---|---|
| `chess_perft` | Move-generation correctness using standard perft positions |
| `chess_game` | Game state, move execution, history, and game-ending conditions |
| `chess_notation` | UCI and SAN notation functionality |
| `chess_search` | Basic search: evaluation symmetry, mate in one, stalemate, UCI protocol, search board perft/hash checks, search feature switches |
| `chess_engine_play` | Plays against `basic_search.exe` through the GUI's UCI client and checks every reply is legal |

Perft tests currently cover:

| Position | Depth 1 | Depth 2 | Depth 3 |
|---|---:|---:|---:|
| Starting position | 20 | 400 | 8,902 |
| Kiwipete | 48 | 2,039 | 97,862 |
| Endgame position | 14 | 191 | 2,812 |

All current automated test suites pass.

## Development Roadmap

The current implementation focuses on chess correctness, game-state management, and the graphical interface.

Planned development:

### 1. Search Engine

- Material-based evaluation.
- Negamax.
- Alpha-beta pruning.
- Move ordering.
- Iterative deepening.
- Quiescence search.
- Transposition tables.
- Time management.

### 2. Custom NNUE Evaluator

The planned neural network will use a HalfKP-style feature representation.

Proposed architecture:

- 40,960 input features.
- Two 256-dimensional accumulators.
- 512-dimensional concatenated input.
- Clipped ReLU activation.
- Dense layers.
- Centipawn evaluation output.

### 3. Training Pipeline

A Python-based training pipeline using PyTorch and Stockfish evaluation data.

Planned workflow:

1. Dataset processing.
2. Position feature extraction.
3. Training and validation dataset preparation.
4. Neural network training.
5. Model evaluation.
6. Exporting trained weights for C++ inference.

### 4. Engine Integration

- Integrate NNUE evaluation into search.
- Implement efficient incremental accumulator updates.
- Add UCI protocol support.
- Benchmark search performance and playing strength.

## Project Status

**Implemented:** Chess engine core, game management, native Windows GUI, move notation, and automated tests.

**In development:** Search algorithms and position evaluation.

**Planned:** Custom NNUE architecture, training pipeline, and UCI integration.

The project is being developed incrementally, prioritizing correctness and modularity before optimization and neural network integration.