# 02 — Board Representation, Move Generation and Game Rules

This document explains how the project represents a chess position, how it
generates moves, how moves are made and taken back, how legality is checked,
how notation (UCI and SAN) and FEN work, how the end of a game is detected,
and how all of this is tested with perft.

There are **two** board implementations in the project, and it is important
to understand why:

| | `chess::Position` + `chess::MoveGenerator` + `chess::Game` | `search::SearchBoard` |
|---|---|---|
| Where | `engine/` (library `chess_engine_core`) | `search/include/search/search_board.hpp` (header only) |
| Purpose | Rules reference: simple, safe, easy to read. Used by the GUI, the UCI layer, notation, the opening book and the tests | Speed inside the search (alpha-beta) |
| Board | 64-entry array of `Piece` structs ("mailbox") | 64-byte mailbox **plus** bitboards (one per piece code and per colour) |
| Make a move | `Position::makeMove` changes a copy; there is no unmake (you keep the old copy) | `make()` changes the board in place, `unmake()` restores it |
| Move list | `std::vector<Move>` (heap allocated) | `MoveList`, a fixed array of 320 moves on the stack |
| Legality | Make the move on a copy, then ask "is my king attacked?" | Pin / check test **without** making the move |
| Hashing | Text key built from the FEN (for repetitions) | 64-bit Zobrist key, updated incrementally |

`SearchBoard` was written to give **exactly** the same legal moves in
**exactly** the same order as `MoveGenerator`, so the faster search visits
the same nodes as the old copy-per-node search. A test (see
[Perft and tests](#9-perft-and-correctness-tests)) checks this at every node.

Related documents: [01_overview.md](01_overview.md) (architecture),
[03_search.md](03_search.md) (how the search uses `SearchBoard`),
[04_evaluation.md](04_evaluation.md) (piece-square tables and NNUE),
[05_uci_and_options.md](05_uci_and_options.md),
[08_opening_book.md](08_opening_book.md) (uses the same position key as the
repetition rule), [10_testing_and_build.md](10_testing_and_build.md),
[12_known_limits.md](12_known_limits.md), [13_glossary.md](13_glossary.md).

---

## 1. Basic types (`engine/include/chess/types.hpp`)

Everything lives in `namespace chess`.

### 1.1 Colour and piece type

```cpp
enum class Color : std::uint8_t { White, Black };            // White = 0, Black = 1

enum class PieceType : std::uint8_t {
    None,    // 0
    Pawn,    // 1
    Knight,  // 2
    Bishop,  // 3
    Rook,    // 4
    Queen,   // 5
    King     // 6
};
```

The numeric values matter: they are used as array indices (for example
`PieceValue[type]` in the evaluation, `OrderValue[type]` in move ordering)
and they are the low three bits of the `SearchBoard` piece codes.

### 1.2 Piece

```cpp
struct Piece {
    PieceType type{PieceType::None};
    Color color{Color::White};
    constexpr bool isEmpty() const noexcept;   // type == None
    friend constexpr bool operator==(const Piece&, const Piece&) = default;
};
```

An empty square is a `Piece` whose `type` is `None` (its colour is then
meaningless; it defaults to White).

### 1.3 Squares

```cpp
using Square = std::uint8_t;
inline constexpr Square NoSquare = 64;      // "no square" (e.g. no en passant)

constexpr bool isValidSquare(Square s);      // s < 64
constexpr std::uint8_t fileOf(Square s);     // s % 8   (0 = a ... 7 = h)
constexpr std::uint8_t rankOf(Square s);     // s / 8   (0 = rank 1 ... 7 = rank 8)
constexpr Square makeSquare(file, rank);     // rank * 8 + file
constexpr Color opposite(Color c);
```

**Square numbering** (this "little-endian rank-file" layout is used
everywhere in the project, including the NNUE features and the
piece-square table):

```
        a   b   c   d   e   f   g   h
  8  | 56  57  58  59  60  61  62  63 |
  7  | 48  49  50  51  52  53  54  55 |
  6  | 40  41  42  43  44  45  46  47 |
  5  | 32  33  34  35  36  37  38  39 |
  4  | 24  25  26  27  28  29  30  31 |
  3  | 16  17  18  19  20  21  22  23 |
  2  |  8   9  10  11  12  13  14  15 |
  1  |  0   1   2   3   4   5   6   7 |
```

Useful facts that the code relies on:

* a1 = 0, h1 = 7, e1 = 4, e8 = 60, a8 = 56, h8 = 63.
* One rank "up" (towards Black) is `+8`; one file right is `+1`.
* A two-square pawn push changes the square by exactly 16.
* `square ^ 56` mirrors a square vertically (a1 <-> a8, e2 <-> e7). This is
  how Black uses White's tables.
* `(file + rank) % 2 == 0` means a **dark** square (a1 is dark). This is used
  in the insufficient-material rule.

---

## 2. Moves (`engine/include/chess/move.hpp`)

```cpp
enum class MoveType : std::uint8_t { Normal, Promotion, EnPassant, Castling };

struct Move {
    Square from{NoSquare};
    Square to{NoSquare};
    MoveType type{MoveType::Normal};
    PieceType promotion{PieceType::None};
    friend constexpr bool operator==(const Move&, const Move&) = default;
};
```

* A move is **not** packed into bits; it is a plain 4-byte struct (four
  `uint8_t` fields). A default `Move{}` has `from = to = 64` and is used as
  "no move".
* `type` tells `makeMove` which special rule to apply:
  * `Normal` — any ordinary move or capture (including a two-square pawn push).
  * `Promotion` — a pawn reaching the last rank; `promotion` is Queen, Rook,
    Bishop or Knight.
  * `EnPassant` — the pawn moves to the en passant square and the captured
    pawn is removed from **behind** it.
  * `Castling` — encoded as the **king's** move: e1g1, e1c1, e8g8, e8c8. The
    rook move is implied.
* Equality compares all four fields. That means `{e7, e8, Promotion, Queen}`
  and `{e7, e8, Promotion, Knight}` are different moves, and a castling move
  written with `type = Normal` is **not** equal to the generated castling
  move. Always obtain a `Move` from the move generator or from
  `parseUciMove` (which infers the type) rather than building it by hand.

---

## 3. The position (`engine/include/chess/position.hpp`, `engine/src/position.cpp`)

### 3.1 Data

```cpp
struct CastlingRights {
    bool whiteKingSide{true};
    bool whiteQueenSide{true};
    bool blackKingSide{true};
    bool blackQueenSide{true};
};

class Position {
    std::array<Piece, 64> board_{};        // mailbox, indexed by Square
    Color sideToMove_{Color::White};
    CastlingRights castlingRights_{};      // all four true by default
    Square enPassantSquare_{NoSquare};     // square *behind* a pawn that just moved two
    std::uint16_t halfmoveClock_{0};       // plies since last capture or pawn move
    std::uint16_t fullmoveNumber_{1};      // starts at 1, +1 after each Black move
};
```

A default-constructed `Position()` has an **empty board** (but all castling
rights set). Use `Position::startingPosition()` or `Position::fromFEN()` to
get a real position.

### 3.2 Public functions

| Function | What it does |
|---|---|
| `Position()` | Empty board, White to move, all castling rights true, no en passant, clocks 0 / 1. |
| `static Position startingPosition()` | Fills the standard start: back rank `R N B Q K B N R` on ranks 1 and 8, pawns on ranks 2 and 7. |
| `Piece pieceAt(Square)` | Returns the piece on a square. **Throws** `std::out_of_range("Invalid chess square")` if the square is ≥ 64. Inline for speed. |
| `void setPiece(Square, Piece)` | Writes a square (same range check). Does not touch any other state. |
| `Color sideToMove()` / `void setSideToMove(Color)` | Get / set the side to move. |
| `CastlingRights castlingRights()` | Copy of the four rights. |
| `Square enPassantSquare()` | The en passant target or `NoSquare`. |
| `uint16_t halfmoveClock()` / `fullmoveNumber()` | The two FEN counters. |
| `static Position fromFEN(const std::string&)` | Parse and validate FEN (section 4). Throws `std::invalid_argument` on any error. |
| `std::string toFEN() const` | Write FEN (section 4.3). |
| `void makeMove(const Move&)` | Apply a move in place (section 3.3). |

### 3.3 `Position::makeMove` step by step

`makeMove` applies a move that is assumed to be **pseudo-legal** (it follows
the piece rules). It does sanity checks and throws
`std::invalid_argument` if something is clearly wrong, but it does **not**
check that the piece can really move that way (a rook "jumping" would be
accepted) and it does **not** check whether the mover's own king is left in
check. Those checks belong to the move generator / `Game`.

1. **Sanity checks**
   * `from` and `to` must be valid and different ("Invalid move squares").
   * There must be a piece of the side to move on `from` ("No moving piece of
     the correct color").
   * The target may not hold an own piece or **any king** ("Invalid capture
     target"). Kings are never captured in this engine.
2. **Per move type checks**
   * `Normal`: `promotion` must be `None`; a pawn may not reach rank 1 or 8
     with a normal move ("Pawn reaching last rank must promote").
   * `Promotion`: must be a pawn, the promotion piece must be N/B/R/Q, and it
     must land on rank 8 (White) or rank 1 (Black).
   * `EnPassant`: must be a pawn, `to` must equal the stored en passant square
     and must be empty. The captured square is `to - 8` for White or `to + 8`
     for Black and must hold an enemy pawn.
   * `Castling`: must be a king, `to` must be empty, `from` must be e1/e8, and
     `to` must be g-file (rook h→f) or c-file (rook a→d). The rook must be in
     the corner.
3. **Castling rights**
   * A king move clears both rights of that colour.
   * A rook leaving a1 / h1 / a8 / h8 clears the matching right.
   * Capturing a rook standing on its original corner clears the opponent's
     matching right.
4. **Move the pieces**: clear `from` and the captured square, place the
   moving piece (or the promotion piece) on `to`; for castling also move the
   rook (`h→f` or `a→d`).
5. **En passant square**: reset to `NoSquare`; after a two-square pawn push it
   becomes the square in between, `(from + to) / 2`. Note that the engine
   library always sets it after a double push, even when no enemy pawn can
   capture (FEN style). The repetition key and `SearchBoard` handle the
   "useless" en passant square separately (see 7.4 and 8.7).
6. **Counters**: the halfmove clock is reset to 0 after a pawn move or a
   capture, otherwise it increases by 1. The fullmove number increases after
   Black moves. Both **saturate** at 65535 instead of overflowing (only an
   extreme FEN could get there).
7. Switch the side to move.

There is no `unmakeMove` in `Position`. Code that needs to go back keeps the
previous `Position` (it is only about 70 bytes): `Game` keeps a vector of
previous positions, perft and `generateLegalMoves` make a copy per move.

---

## 4. FEN (`engine/src/fen.cpp`)

FEN (Forsyth–Edwards Notation) describes a position in one text line with
six space-separated fields, for example the start position:

```
rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1
   1 board (rank 8 first)                  2 3    4 5 6
```

1. Piece placement from rank 8 down to rank 1, ranks separated by `/`.
   Uppercase = White (`P N B R Q K`), lowercase = Black, digits 1–8 = that
   many empty squares.
2. Side to move: `w` or `b`.
3. Castling rights: any of `K Q k q`, or `-`.
4. En passant target square (for example `e3`) or `-`.
5. Halfmove clock (plies since last capture or pawn move).
6. Fullmove number (starts at 1).

### 4.1 Parsing rules in `Position::fromFEN`

The parser is strict. It throws `std::invalid_argument` with a message when:

| Check | Error message |
|---|---|
| Not exactly six fields (more or fewer) | `FEN must contain six fields` |
| A rank does not add up to 8 squares, too many ranks, a `/` in the wrong place | `Invalid FEN board` / `Invalid FEN rank` |
| Unknown piece letter | `Invalid FEN piece` |
| Not exactly one white king and one black king | `Invalid FEN board` |
| Side to move not `w` / `b` | `Invalid FEN active color` |
| Unknown castling letter / the same letter twice | `Invalid castling rights` / `Duplicate castling right` |
| En passant not `-` and not a file a–h followed by rank 3 or 6 | `Invalid en passant square` |
| A counter that is not a whole number from 0 to 65535 | `Invalid FEN counter` |
| Fullmove number 0 | `Invalid fullmove number` |

### 4.2 Extra validation (`validate()`)

After parsing, positions that are valid text but could never happen in a game
are rejected, because move generation and `makeMove` rely on these facts:

* **No pawns on rank 1 or rank 8.**
* **Castling rights must match the pieces**: `K` needs the white king on e1
  and a white rook on h1, `Q` needs king e1 + rook a1, `k` needs king e8 +
  rook h8, `q` needs king e8 + rook a8.
* **En passant must make sense**: the square must be on rank 6 when White is
  to move (rank 3 when Black is to move), it must be empty, the square the
  pawn came from must be empty, and an enemy pawn must stand directly in
  front of it (on rank 5 for White to move, rank 4 for Black to move).
* **The side that just moved may not be in check** (otherwise the side to
  move could "capture the king").

`Game::loadFEN` parses first and only then replaces the current game, so a
bad FEN leaves the game unchanged.

### 4.3 Writing FEN (`Position::toFEN`)

Walks ranks 8 → 1, files a → h, compressing empty runs into digits, then
writes ` w `/` b `, the castling letters in the order `KQkq` (or `-`), the en
passant square (or `-`) and both counters. The en passant square is written
exactly as stored, i.e. after every double pawn push.

---

## 5. Move generation (`engine/include/chess/move_generator.hpp`, `engine/src/move_generator.cpp`)

`MoveGenerator` is a class with only static functions:

```cpp
static std::vector<Move> generatePseudoLegalMoves(const Position&);
static std::vector<Move> generateLegalMoves(const Position&);
static bool isSquareAttacked(const Position&, Square square, Color attacker);
static bool isKingInCheck(const Position&, Color color);
```

### 5.1 Pseudo-legal vs legal

* **Pseudo-legal** moves follow the movement rules of the pieces but may
  leave the mover's own king in check (for example moving a pinned piece).
* **Legal** moves are the pseudo-legal moves that do not leave the own king
  in check.

### 5.2 Direction and offset tables (order matters)

```
knightOffsets   (file, rank): (1,2) (2,1) (2,-1) (1,-2) (-1,-2) (-2,-1) (-2,1) (-1,2)
kingOffsets     : (1,0) (1,1) (0,1) (-1,1) (-1,0) (-1,-1) (0,-1) (1,-1)
bishopDirections: (1,1) (1,-1) (-1,1) (-1,-1)
rookDirections  : (1,0) (-1,0) (0,1) (0,-1)
queenDirections : (1,0) (-1,0) (0,1) (0,-1) (1,1) (1,-1) (-1,1) (-1,-1)
```

Board edges are handled with an explicit `insideBoard(file, rank)` test on
file/rank coordinates (no padding, no 0x88).

### 5.3 `generatePseudoLegalMoves`

Loops over squares 0..63 (a1, b1, ..., h8). For every piece of the side to
move it calls the matching generator. The result vector reserves 64 entries.
So the move order is: **by origin square ascending, then by the piece's own
direction order**. This order is important because the search's stable sort
keeps it for equal ordering keys, and `SearchBoard` reproduces it exactly.

**Pawns** (`generatePawnMoves`): direction +1 rank for White, −1 for Black;
start rank 2 / 7; promotion rank 8 / 1.

1. One step forward if the square is empty. If it reaches the last rank,
   four promotion moves are added in the order **Queen, Rook, Bishop,
   Knight**; otherwise one normal move.
2. Two steps forward from the start rank if both squares are empty.
3. For the left (file −1) then right (file +1) diagonal: a capture if an enemy
   piece that is **not a king** stands there (again four promotions if on the
   last rank); and an `EnPassant` move if the diagonal square equals the
   position's en passant square.

**Knights**: the eight offsets above; a target is allowed if it is empty or
holds an enemy non-king.

**Bishops / rooks / queens** (`generateSlidingMoves`): walk each direction
until the edge; empty squares are added, the first occupied square is added
only if it holds an enemy non-king, then the ray stops.

**Kings** (`generateKingMoves`): the eight neighbouring squares (empty or
enemy non-king), then castling, which needs all of:

* the king is **not** in check right now,
* the king stands on e1 / e8,
* the right is still held,
* the own rook stands on h1/h8 (king side) or a1/a8 (queen side),
* the squares between are empty (f, g for king side; d, c, b for queen side),
* the square the king passes over (f or d) is not attacked — tested with the
  king already moved onto that square in a temporary copy — and the landing
  square (g or c) is not attacked.

The generated castling move is the king's move e1→g1 etc. with
`MoveType::Castling`.

> **Kings are never captured.** Every generator refuses to capture a king.
> Positions where a king could be captured cannot arise because the legal
> filter and FEN validation forbid them.

### 5.4 `isSquareAttacked(position, square, attacker)`

Looks "backwards" from the square to find an attacker of colour `attacker`:

1. **Pawns**: a pawn of the attacker one rank behind (rank −1 for a White
   attacker, +1 for Black) on an adjacent file.
2. **Knights** on the eight knight offsets.
3. **King** on the eight neighbouring squares.
4. **Sliders**: walk the eight directions; the first piece met counts if it
   is the attacker's queen, a rook on a straight ray or a bishop on a
   diagonal ray.

Returns `false` for an invalid square.

### 5.5 `isKingInCheck(position, color)`

Scans the 64 squares for that colour's king (throws
`std::logic_error("Position does not contain the specified king")` if none)
and returns `isSquareAttacked(kingSquare, opposite(color))`.

### 5.6 `generateLegalMoves`

```cpp
for each pseudo-legal move:
    Position next = position;   // copy
    next.makeMove(move);
    if (!isKingInCheck(next, mover)) keep it;
```

Simple and obviously correct, but slow (one full position copy and one king
scan per move), which is why the search uses `SearchBoard`.

---

## 6. Notation (`engine/include/chess/notation.hpp`, `engine/src/notation.cpp`)

| Function | Example | Notes |
|---|---|---|
| `std::string squareToString(Square)` | `12 → "e2"` | Returns `"??"` for an invalid square. |
| `std::optional<Square> parseSquare(std::string_view)` | `"e2" → 12` | Exactly two characters; the file letter may be upper or lower case. |
| `std::string moveToUci(const Move&)` | `e2e4`, `e7e8q`, `e1g1` | Promotion letter is lower case. Castling is the king's move. |
| `std::optional<Move> parseUciMove(const Position&, std::string_view)` | `"e1g1"` → the castling move | See below. |
| `std::string moveToSan(const Position&, const Move&)` | `Nf3`, `exd5`, `O-O`, `e8=Q#` | Standard Algebraic Notation. |
| `std::string moveToLongAlgebraic(const Position&, const Move&)` | `e2-e4`, `e7-e8=Q` | Ignores the position. |

### 6.1 `parseUciMove`

1. Trims spaces; the text must be 4 or 5 characters.
2. Parses `from` and `to`; an optional fifth character `q r b n` (any case)
   selects the promotion piece. Any other fifth character → no move.
3. Generates the **legal** moves of the position and returns the one with the
   same from/to. If it is a promotion, the promotion piece must match; a
   non-promotion move must have no fifth letter. So `e7e8` (missing piece)
   and `e2e4q` (piece on a normal move) both fail.
4. The move type (castling, en passant, promotion) is therefore **inferred
   from the position** — this is how the UCI `position ... moves ...` command
   and the GUI turn text into correct `Move` structs.

Returns `std::nullopt` for illegal or malformed moves.

### 6.2 `moveToSan`

* Castling: `O-O` if the king lands on the g-file, else `O-O-O`.
* Pawn moves: destination square; a capture (including en passant) is
  written as `<from-file>x<to>` (for example `exd5`); a promotion adds
  `=Q` / `=R` / `=B` / `=N`.
* Piece moves: piece letter `N B R Q K`, then **disambiguation**, then `x` for
  a capture, then the destination. Disambiguation looks at all other legal
  moves of the **same piece type** to the **same square**:
  * if none: nothing is added;
  * if none of them share the moving piece's file: add the file (`Nbd2`);
  * else if none share its rank: add the rank (`R1a2`);
  * else add both (`Qh4e1`).
* Check suffix: the move is played on a copy; if the opponent is in check,
  `#` is added when the opponent has no legal reply, otherwise `+`.
* If there is no piece on `from`, it falls back to the UCI string.

SAN is what the GUI move list and PGN-style records show
(`MoveRecord::san`).

---

## 7. The game (`engine/include/chess/game.hpp`, `engine/src/game.cpp`)

`Game` wraps a `Position` with history, undo and end-of-game rules. The GUI
app uses it to hold the real game.

### 7.1 Data

```cpp
struct MoveRecord {
    Move move;
    std::string san;       // SAN computed before the move was made
    int moveNumber{1};     // fullmove number when the move was played
    Color color{Color::White};
};

class Game {
    Position position_;
    std::vector<Position> previousPositions_;   // for undo
    std::vector<MoveRecord> history_;           // move list
    std::vector<std::string> positionKeys_;     // repetition keys, one per position
};
```

### 7.2 Enums

| Enum | Values |
|---|---|
| `GameStatus` | `Ongoing`, `Check`, `Checkmate`, `Stalemate`, `Draw` |
| `GameResult` | `None`, `WhiteWin`, `BlackWin`, `Draw` |
| `DrawReason` | `None`, `FiftyMove`, `ThreefoldRepetition`, `InsufficientMaterial` |

### 7.3 Functions

| Function | What it does |
|---|---|
| `Game()` | `reset()`: start position, empty history. |
| `explicit Game(const std::string& fen)` | `loadFEN(fen)`. |
| `bool makeMove(const Move&)` | If the move is in the legal move list (exact `==` comparison), records its SAN, saves the old position, plays it, appends a `MoveRecord` and the new repetition key. Returns `false` (and changes nothing) for an illegal move. |
| `bool makeMove(std::string_view uci)` | `parseUciMove` then `makeMove`. |
| `bool isLegalMove(const Move&) const` | Generates legal moves and searches for an exact match. |
| `std::vector<Move> legalMoves() const` | `MoveGenerator::generateLegalMoves(position_)`. |
| `Color sideToMove() const`, `bool isInCheck() const` | As named. |
| `GameStatus status() const` | See 7.5. |
| `GameResult result() const` | `Checkmate` → the side **not** to move wins; `Stalemate` or `Draw` → `Draw`; otherwise `None`. |
| `DrawReason drawReason() const` | The reason if `status()` is `Draw`, else `None`. Stalemate is **not** a `DrawReason` (it has its own status). |
| `std::string getFEN() const`, `const Position& position() const` | Current position. |
| `void reset()` | Start position, clear history. |
| `void loadFEN(const std::string&)` | Parse first (throws on bad FEN, game untouched), then replace and clear history. |
| `bool canUndo() const`, `bool undo()` | Pops the last position, move record and repetition key. Returns `false` at the start (or right after a FEN load). |
| `const std::vector<MoveRecord>& history() const` | The move list. |
| `std::optional<Move> lastMove() const` | Last move or `nullopt`. |

### 7.4 The repetition key

```cpp
std::string repetitionKey(const Position&);
// = "<board> <side> <castling> <ep>"   (the first four FEN fields)
```

Following FIDE Article 9.2, two positions are "the same" when piece
placement, side to move, castling rights and en passant rights are equal.
The move counters are **not** part of the key. The en passant field is
replaced by `-` unless an en passant capture is actually **legal** (checked
with `generateLegalMoves`), because after most double pawn pushes no capture
is possible and keeping the square would hide real repetitions.

The opening book (`search/src/opening_book.cpp`, function `bookKey`) uses a
copy of exactly the same definition — see [08_opening_book.md](08_opening_book.md).

### 7.5 End-of-game detection (`computeStatus`)

Checked in this order:

1. **No legal moves** → `Checkmate` if the side to move is in check, otherwise
   `Stalemate`.
2. **Fifty-move rule**: `halfmoveClock() >= 100` (100 plies = 50 moves by
   each side) → `Draw` / `FiftyMove`. This is applied automatically (as a
   claimed draw), not only on request.
3. **Threefold repetition**: the current key occurs **3 or more times** in
   `positionKeys_` → `Draw` / `ThreefoldRepetition`. The list starts with the
   key of the starting / loaded position, so the start position counts too.
   Undo removes keys again.
4. **Insufficient material** → `Draw` / `InsufficientMaterial`:
   * any pawn, rook or queen on the board → not insufficient;
   * only kings → draw;
   * only bishops (any number, both colours) and **all of them on the same
     square colour** → draw (K+B vs K, K+B vs K+B with same-coloured bishops);
   * exactly one knight and no bishops → draw (K+N vs K);
   * everything else (K+N+N, K+B vs K+N, bishops of both colours, ...) → not
     drawn.
5. Side to move in check → `Check`; otherwise `Ongoing`.

Note: checkmate wins over the fifty-move rule here because it is tested
first.

---

## 8. `SearchBoard` — the fast board used in the search (`search/include/search/search_board.hpp`)

`search::SearchBoard` keeps the same chess rules as the engine library but is
built for speed. The comment at the top of the file sums up what it changes:

* one board, changed in place with `make()` and restored with `unmake()`;
* a 64-square mailbox **plus** one bitboard per piece code and per colour;
* cached king squares;
* pseudo-legal moves written into a caller-provided fixed array;
* legality checked **without making the move** (pin / check tests);
* attack tests with precomputed rays and bitboards;
* incremental Zobrist hash key and incremental piece-square score;
* an optional NNUE accumulator stack.

### 8.1 Piece codes

```
code = type | colour << 3        (0 = empty)

          Pawn Knight Bishop Rook Queen King
White       1     2      3     4    5     6
Black       9    10     11    12   13    14
```

So `code & 7` is the `PieceType` number and `code >> 3` is the colour
(0 = White, 1 = Black). Constants in the class: `Empty = 0`, `Pawn = 1`,
`Knight = 2`, `Bishop = 3`, `Rook = 4`, `Queen = 5`, `King = 6`.

Castling rights are a 4-bit mask: `CastleWK = 1`, `CastleWQ = 2`,
`CastleBK = 4`, `CastleBQ = 8`.

### 8.2 State (private members)

| Member | Meaning |
|---|---|
| `uint8_t board_[64]` | Mailbox of piece codes. |
| `uint64_t pieces_[16]` | One bitboard per piece code (bit *n* = square *n*). |
| `uint64_t occupied_[2]` | All White / all Black pieces. |
| `uint8_t kingSquare_[2]` | Cached king squares. |
| `uint8_t stm_` | Side to move (0 White, 1 Black). |
| `uint8_t castling_` | Castling mask (above). |
| `int enPassant_` | Capturable en passant square or `NoSquare` (64). |
| `uint16_t halfmove_` | Fifty-move counter. |
| `int psq_` | Piece-square evaluation, White's point of view, kept incrementally. |
| `uint64_t key_` | Zobrist key of the current position. |
| `uint64_t keyHistory_[2048]`, `int historyCount_` | Keys of earlier positions: game history (`MaxGameHistory = 1024`) then the search path (`MaxSearchPly = 1024`). |
| `chess::Position mirror_` | A `chess::Position` copy kept in sync — **pieces and side to move only**; clocks, castling and en passant are not updated in the mirror. |
| NNUE stack: `net_`, `nnueStack_`, `nnuePly_` | See 8.10. |

### 8.3 Precomputed tables (`board_detail::Tables`, built at compile time by `makeTables()`)

Directions are numbered in the queen order of `MoveGenerator`:

| Index | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| Direction | E | W | N | S | NE | SE | NW | SW |
| (file, rank) step | (1,0) | (−1,0) | (0,1) | (0,−1) | (1,1) | (1,−1) | (−1,1) | (−1,−1) |
| `DirPositive` | yes | no | yes | no | yes | no | yes | no |

Rooks use directions 0..3 and bishops 4..7, matching the original
generator. "Positive" directions go to higher square numbers, so the nearest
blocker on such a ray is the **lowest** set bit (`std::countr_zero`), on a
negative ray the **highest** set bit (`63 - std::countl_zero`).

| Table | Content |
|---|---|
| `knight[64][8]`, `knightCount[64]` | Knight targets per square, in `MoveGenerator` offset order. |
| `king[64][8]`, `kingCount[64]` | King targets per square, same idea. |
| `ray[64][8][7]`, `rayLength[64][8]` | Squares along each direction, nearest first. |
| `rayMask[64][8]` | The same ray as a bitboard. |
| `knightMask[64]`, `kingMask[64]` | Target bitboards. |
| `pawnAttack[2][64]` | Squares a pawn of colour *c* on *sq* attacks. |
| `orthogonalMask[64]`, `diagonalMask[64]` | Union of rook rays / bishop rays from a square. |
| `direction[64][64]` | Direction index from *a* to *b* if they share a line, else −1. |
| `rookRightsMask[64]` | Castling mask to AND in when a rook leaves / is captured on a square: `0xF` everywhere except h1 = `~1`, a1 = `~2`, h8 = `~4`, a8 = `~8`. |

### 8.4 Zobrist hashing

`board_detail::ZobristKeys` (built at compile time by `makeZobrist()`):

* `piece[16][64]` — one random 64-bit number per piece code and square,
* `castling[16]` — one per castling **mask value** (the whole 4-bit mask
  selects one key),
* `enPassantFile[8]` — one per file of a capturable en passant square,
* `blackToMove` — XORed in when Black is to move.

The numbers come from the **splitmix64** generator with the state starting at
`0x9E3779B97F4A7C15` and step `0x9E3779B97F4A7C15`, mixing constants
`0xBF58476D1CE4E5B9` and `0x94D049BB133111EB`. They are fixed, so the same
position always has the same key on every run.

```
key = castling[castlingMask]
    XOR piece[code][sq] for every occupied square
    XOR enPassantFile[file]  if a capturable en passant square exists
    XOR blackToMove          if Black is to move
```

`computeKey()` builds this from scratch (constructor); `make()`, `unmake()`,
`put()`, `remove()` and the null move keep it up to date incrementally (XOR
is its own inverse). `unmake()` simply restores the previous key from
`keyHistory_`. The key is used for the transposition table and for
repetition detection (see [03_search.md](03_search.md)).

### 8.5 Incremental piece-square score

`board_detail::PsqTable` holds, for every piece code and square, the value
the classic evaluation would add:

```
value[type][sq]     =  PieceValue[type] * SquareWeight[sq]      / 100   (White)
value[type | 8][sq] = -(PieceValue[type] * SquareWeight[sq ^ 56] / 100)  (Black)
```

`put()` adds and `remove()` subtracts these, so `psqScore()` always equals
`search::evaluate(mirror())` (White's view) and `psqForSideToMove()` equals
`evaluateForSideToMove`. The tables `PieceValue` and `SquareWeight` are in
`search/include/search/basic_search.hpp` and explained in
[04_evaluation.md](04_evaluation.md).

### 8.6 Constructor

`explicit SearchBoard(const chess::Position&)`:

1. copies the position into `mirror_`, then `put()`s every piece (filling
   mailbox, bitboards, king squares and psq);
2. sets side to move, castling mask, halfmove clock;
3. keeps the en passant square **only if an enemy pawn actually attacks it**
   (`pawnAttack[stm ^ 1][ep] & our pawns`). Move generation is unchanged by
   this (a pawn must stand next to the square anyway) but positions that
   differ only by a useless en passant square get the same hash key, which
   repetition detection needs;
4. computes the key.

### 8.7 Move generation

```cpp
struct MoveList {                // fixed capacity, no heap
    static constexpr int Capacity = 320;
    chess::Move moves[Capacity];  // in a union so 320 default ctors don't run
    int keys[Capacity];           // move-ordering key per move
    int count{0};
};

enum class GenMode { All, Noisy, Quiet };

void generate(MoveList&, bool inCheck) const;        // all pseudo-legal moves
void generateNoisy(MoveList&) const;                 // key > 0: captures, en passant, promotions
void generateQuiet(MoveList&, bool inCheck) const;   // key 0: quiet moves and castling
```

* Pieces are visited by popping the lowest bit of `occupied_[stm]`, i.e. in
  ascending square order — the same order as `MoveGenerator`.
* Per piece (`generatePiece<Mode>`) the moves are produced in the same order
  as `MoveGenerator` (pawn: push, double push, left capture/en passant, right
  capture/en passant; promotions Q, R, B, N; knights and kings by the offset
  tables; sliders ray by ray using the `ray` tables).
* Castling (`castle()`) is only tried in `All`/`Quiet` mode and only when
  `inCheck` is false; the conditions are identical to section 5.3 (crossed
  square tested with the king moved onto it, landing square tested on the
  normal occupancy).
* `generateNoisy` + `generateQuiet` together are exactly `generate`, split by
  key. Because the search sorts with a **stable** sort by key, "sorted noisy
  moves, then quiet moves in generation order" equals sorting the full list.
  This lets the search generate quiet moves only when it needs them (staged
  move generation).

**Move-ordering keys** written with each move (`OrderValue = {0, 100, 320, 330, 500, 900, 0}` indexed by piece type):

| Move | Key |
|---|---|
| Quiet move, double push, castling | `0` |
| Capture by a piece | `10 * OrderValue[victim] - attackerType` (MVV-LVA: most valuable victim, then least valuable attacker) |
| Pawn capture | `10 * OrderValue[victim] - 1` |
| En passant | `10 * 100 - 1 = 999` |
| Promotion (push) | `OrderValue[promotion piece]` (Q 900, R 500, B 330, N 320) |
| Promotion with capture | `10 * OrderValue[victim] - 1 + OrderValue[promotion piece]` |

Examples: pawn takes queen = 8999, queen takes pawn = 995, knight takes rook
= 4998. The search tries the hash move first, then the noisy moves sorted by
these keys (MVV-LVA), then up to two killer moves, then the remaining quiet
moves in generation order; details in [03_search.md](03_search.md).

### 8.8 Legality and attack tests

`bool attacked(int sq, int by, uint64_t occ, uint64_t removed) const` asks
"is `sq` attacked by colour `by`" for a **hypothetical** occupancy `occ`,
ignoring pieces on `removed` (pieces captured by the hypothetical move). It
tests pawns, knights and king with the masks, then rooks/queens on rays 0..3
and bishops/queens on rays 4..7 with `rayHits()` (nearest blocker on the
ray is one of the sliders).

`bool isLegal(const Move&, bool inCheck) const` — for a pseudo-legal move:

1. **King moves** (including castling): legal if the target square is not
   attacked with the king removed from `from` and placed on `to`.
2. **En passant**: legal if the own king is not attacked with the moving
   pawn and the captured pawn both removed and the pawn placed on `to` (this
   catches the rare "en passant exposes the king along the rank" case).
3. **In check**: legal if the king is not attacked after the move (full test
   with the new occupancy, the captured piece ignored).
4. **Not in check, normal move**: only a **pinned** piece can expose the
   king, and only along the line from the king through `from`.
   * If `from` is not on a line with the king → legal.
   * Find the nearest piece on that ray after the move. If there is none, or
     it is the moved piece itself on `to` (moving along the pin line) →
     legal.
   * If it is an enemy queen, or an enemy rook on a straight line / bishop on
     a diagonal → **illegal**; otherwise legal.

`bool inCheck() const` = own king attacked with the current occupancy.

`bool hasLegalMove(bool inCheck) const` stops at the first legal move. When
not in check it first runs `hasUnpinnedMove()`: a piece that does not share
any line with its own king cannot be pinned, so if such a piece has any
ordinary move (pawn push / pawn capture, knight jump, first step of a
slider) a legal move exists — found without building a move list. Otherwise
it generates piece by piece and tests `isLegal`. The search uses this for
checkmate / stalemate detection at leaf nodes.

`bool isPseudoLegal(const Move&, bool inCheck) const` regenerates the moves
of the piece on `move.from` and checks the move is among them. It is used to
validate a hash-table move or killer move before playing it (they come from
other positions and may be invalid here). Killer moves (two per ply, quiet
moves that caused a cutoff) are only used when the `TranspositionTable`
option is on.

`bool isQuiet(const Move&) const` — a `Normal` or `Castling` move to an empty
square (no capture, no promotion).

`bool hasNonPawnMaterial() const` — the side to move has a knight, bishop,
rook or queen (null move pruning is switched off without one, because of
zugzwang in pawn endings).

### 8.9 `make()` and `unmake()`

```cpp
struct Undo { uint8_t captured; uint8_t castling; uint8_t enPassant; uint16_t halfmove; };
Undo make(const chess::Move&) noexcept;
void unmake(const chess::Move&, const Undo&) noexcept;
```

`make(move)`:

1. Work out the captured square (behind `to` for en passant) and save
   `Undo{captured piece, castling mask, en passant, halfmove}`.
2. Push the current key onto `keyHistory_`; XOR out the old castling key and
   old en passant file key.
3. Castling rights exactly like `Position::makeMove`: king move clears both
   rights of the mover (and updates the cached king square); a rook move ANDs
   `rookRightsMask[from]`; capturing a rook ANDs `rookRightsMask[captured square]`.
4. `remove(from)`, `remove(captured square)` if any, then `put(to, piece)` —
   or the promotion piece, or for castling the king on `to` plus the rook
   moved from `from + 3` to `from + 1` (king side) or `from - 4` to
   `from - 1` (queen side).
5. If NNUE is on, push an accumulator stack entry recording which features
   were added / removed (lazy update, see 8.10).
6. New en passant square only after a double push **and** only if an enemy
   pawn attacks the skipped square; XOR its file key in.
7. XOR in the new castling key and `blackToMove` (toggles side).
8. Halfmove clock: 0 after a pawn move or capture, else +1 (saturating at
   0xFFFF).
9. Switch side to move (also in the mirror).

`unmake(move, undo)` pops the NNUE ply, switches the side back, moves the
piece(s) back with `put<false>` / `remove<false>` (the `false` template
argument skips key updates), puts back the captured piece, restores
castling / en passant / halfmove from `Undo`, and restores the key from
`keyHistory_` (one array read instead of recomputing).

**Null move** (search only, never in check): `makeNull()` pushes the key,
removes the en passant square, toggles `blackToMove`, sets the halfmove
clock to 0 (so repetition detection does not look back across the null
move) and switches the side. `unmakeNull()` reverses it. The NNUE stack is
not touched because no piece moves. The search uses it for null-move pruning
(reduction `R = 2 + depth / 4`, only at depth ≥ 3, not in check, not twice in
a row, with non-pawn material and a static eval ≥ beta; active only when the
`Quiescence` option is on) — see [03_search.md](03_search.md).

### 8.10 NNUE accumulator stack (only when a net is loaded)

`enableNnue(const nnue::Network*)` (called by the search with
`nnue::activeNetwork()`; with `nullptr` nothing happens) allocates a stack of
`NnueCapacity = MaxSearchPly + 1 = 1025` entries (only the first time) and
fully refreshes both perspectives of the root.

Each `NnueEntry` holds the accumulator (both perspectives), up to two added
and two removed features (`packFeature(code, square) = code << 8 | square`),
the king key per perspective and a `computed` flag per perspective.

* `make()` only **records** the changed features (a normal move: 1 added,
  1 or 2 removed; castling: 2 added, 2 removed). If a king move changes that
  side's king bucket / mirror ("king key"), that perspective is rebuilt
  immediately with a full refresh (`nnue::refreshPerspective`: `ftBias` plus
  one weight row per piece, read from the piece bitboards). The opponent's
  perspective is still updated lazily.
* `nnueAccumulator()` brings the current ply up to date **lazily**: it walks
  back to the last computed ply and applies each recorded move as one fused
  "parent + added − removed" pass.
* `evaluateNnue()` = `nnue::evaluate(net, accumulator, sideToMove)` in
  centipawns from the side to move's view.
* `unmake()` just pops the ply.

All details of feature indexing, buckets and the network are in
[04_evaluation.md](04_evaluation.md).

### 8.11 Repetition detection in the search

```cpp
void addHistory(std::uint64_t key);   // earlier game positions, oldest first
bool isRepetition() const;
```

* Before searching, the search adds the key of every earlier game position
  (`SearchBoard(earlier).key()` for each position in the history the UCI
  layer passes in). The UCI layer only keeps positions since the last
  capture or pawn move, because older ones can never repeat.
  `addHistory` silently ignores keys beyond 1024.
* During the search `make()` pushes each key, so `keyHistory_` holds the
  game history followed by the current search path.
* `isRepetition()` compares the current key with the keys 4, 6, 8, ... plies
  back (same side to move), but never further back than the halfmove clock
  allows (`historyCount_ - halfmove_`), since a capture or pawn move makes
  older positions impossible to repeat.
* **One earlier occurrence is enough** (a "twofold" repetition) for the
  search to score the position as a draw (0). This is deliberately different
  from the real game rule (threefold, section 7.5): if a side can repeat once
  it can usually repeat again, and treating the first repetition as a draw
  saves search effort.

### 8.12 Other accessors

| Function | Returns |
|---|---|
| `key()` | Current Zobrist key. |
| `mirror()` | The `chess::Position` copy (pieces + side to move only). |
| `sideToMove()` | 0 / 1. |
| `halfmoveClock()` | Fifty-move counter (the search returns 0 at ≥ 100). |
| `psqScore()`, `psqForSideToMove()` | Incremental psq evaluation. |
| `nnueEnabled()`, `nnueRefresh(net, acc)` | NNUE helpers (refresh is for tests). |

---

## 9. Perft and correctness tests

**Perft** ("performance test") counts every leaf node of the legal move tree
to a fixed depth. The counts for standard positions are known exactly, so
any move generation bug (castling, en passant, promotion, pins, checks)
changes the number.

### 9.1 `tests/perft.cpp` (CTest name `chess_perft`, executable `chess_tests`)

Uses `chess::Position` + `MoveGenerator::generateLegalMoves` with a copy per
node:

```cpp
std::uint64_t perft(const Position& position, int depth) {
    if (depth == 0) return 1;
    nodes = 0;
    for (move : generateLegalMoves(position)) {
        Position next = position; next.makeMove(move);
        nodes += perft(next, depth - 1);
    }
    return nodes;
}
```

| Name | FEN | Depth → expected nodes |
|---|---|---|
| Starting position | `rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1` | 1 → 20, 2 → 400, 3 → 8902 |
| Kiwipete | `r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1` | 1 → 48, 2 → 2039, 3 → 97862 |
| Endgame | `8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1` | 1 → 14, 2 → 191, 3 → 2812, 4 → 43238 |
| Promotions | `r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1` | 3 → 9467 |
| Promotions (mirrored) | `r2q1rk1/pP1p2pp/Q4n2/bbp1p3/Np6/1B3NBn/pPPP1PPP/R3K2R b KQ - 0 1` | 3 → 9467 |
| Position 5 | `rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8` | 3 → 62379 |
| Position 6 | `r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10` | 3 → 89890 |

Positions 4–6 are from the Chess Programming Wiki perft suite. For
Kiwipete at depth 1 the test also prints a diagnostic (pseudo-legal count,
legal count and every legal move with its type). Each line prints
`expected` / `actual` and `PASSED`, or throws on `FAILED` (non-zero exit).

### 9.2 `SearchBoard` perft in `tests/search_tests.cpp` (`testSearchBoard`)

`searchBoardPerft()` walks the tree on **both** boards at once and, at every
node, requires:

* `inCheck()` equals `MoveGenerator::isKingInCheck`;
* `hasLegalMove()` equals "legal list not empty";
* the `SearchBoard` legal moves (`generate` + `isLegal`) are **exactly** the
  `generateLegalMoves` list in the **same order**;
* `generateNoisy` / `generateQuiet` split the full list exactly by key
  (key > 0 / key 0), each in generation order, and no key is negative;
* every legal move passes `isPseudoLegal`;
* after `make()`: the mirror matches `Position::makeMove` square by square,
  the halfmove clock matches, the incremental key equals a freshly computed
  key, and `psqScore()` equals `search::evaluate()`;
* after `unmake()`: key, psq score and every square are restored;
* the null move changes side and key and is undone exactly.

| Case | Depth | Expected |
|---|---|---|
| start | 4 | 197281 |
| kiwipete | 3 | 97862 |
| endgame | 5 | 674624 |
| promotions | 3 | 9467 |
| promotions mirrored | 3 | 9467 |
| position 5 | 3 | 62379 |
| position 6 | 3 | 89890 |
| ep pin `8/8/8/K2pP2r/8/8/8/7k w - d6 0 1` (en passant would expose the king along the rank) | 3 | 528 |

The same file also checks repetition: after `g1f3 g8f6 f3g1 f6g8` the board
reports `isRepetition()` and has the start position's key, and the same
works when the earlier positions are passed in through `addHistory`.

### 9.3 Other rule tests

* `tests/game_tests.cpp` (CTest `chess_game`): legal / illegal moves, UCI
  input, undo, check, fool's mate (f3 e5 g4 Qh4#), stalemate, fifty-move
  rule, repetition, castling both sides, en passant, promotion, FEN loading
  clears history, invalid and impossible FENs rejected, huge counters, a
  "phantom" en passant square that must not block a repetition (after
  1.e4 e5 and two knight shuffles the game is a threefold draw), and a
  **real** en passant right that does make positions different (after 1.a4
  in `4k3/8/8/8/1p6/8/P7/4K3 w - - 0 1`, where ...bxa3 is possible).
* `tests/notation_tests.cpp` (CTest `chess_notation`): square names and
  parsing, UCI/SAN of normal moves, castling, en passant, promotions
  (including missing / wrong promotion letters), pawn captures, file and
  rank disambiguation, `+` and `#` suffixes.

How to build and run them is in [10_testing_and_build.md](10_testing_and_build.md).

---

## 10. Who uses which board

| User | Board used |
|---|---|
| GUI app (`engine_ui/`) — real game, move list, undo, result | `chess::Game` |
| macOS browser GUI (`mac/app.py`) | none of the C++ boards: the game is kept in Python with `python-chess` (`chess.Board`); the engine only sees UCI `position startpos moves ...` |
| UCI `position` command (`search/src/uci.cpp`) | `chess::Position` + `parseUciMove`, plus a history vector of positions since the last capture / pawn move |
| Search (`search/src/basic_search.cpp`) | `search::SearchBoard` built from the root `Position`; history keys added with `addHistory` |
| UCI `eval` command | psq part from `evaluate(position_)` on the `chess::Position`; the extra NNUE line (only when a net is loaded) from a `SearchBoard` with `enableNnue` |
| Opening book, move classifier | `chess::Position` / `MoveGenerator` (book key = repetition key) |
| Perft test | `chess::Position` |

---

## 11. Points worth knowing (limitations and subtleties)

* `Position::makeMove` trusts its caller: it does not test piece movement
  rules or king safety. Only `Game::makeMove`, `parseUciMove` and the move
  generator guarantee legality.
* `Move` equality includes `type` and `promotion`; hand-built moves with the
  wrong type are rejected by `Game::makeMove`.
* The engine library's legal move generation copies the whole position per
  pseudo-legal move and scans for the king, which is slow; that is why the
  search uses `SearchBoard`.
* `SearchBoard::mirror()` only tracks pieces and side to move; its castling
  rights, en passant square and clocks are stale.
* The search treats a **single** repetition as a draw, while the game (and
  GUI) needs a **threefold** repetition. The search also has no
  insufficient-material rule; only the `Game` class detects it.
* The `SearchBoard` keeps an en passant square when an enemy pawn
  **attacks** it (pseudo-legal), while the `Game` repetition key keeps it
  only when the capture is **legal**. They differ only in the rare case
  where the capturing pawn is pinned; the effect is at most a missed
  repetition inside the search.
* `addHistory` keeps at most 1024 earlier positions (far more than the
  fifty-move window of 100 plies that can matter).
* The fifty-move rule in `Game` is applied automatically at 100 plies (no
  claim needed), and threefold repetition is applied automatically too.

See also [12_known_limits.md](12_known_limits.md).
