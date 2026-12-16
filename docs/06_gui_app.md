# 06 – The chess GUI app (`chess_engine.exe`)

This chapter explains the desktop chess app in `engine_ui/`: what you see on
screen, every button and key, how a game is played against the engine, how
the depth / nodes / eval line is produced, how the move classifier and the
opening strip are drawn, and how the code is organised (Win32 + GDI+,
threads, child process).

Everything here was checked against the source on branch
`chess-engine-v2`. File references use the form `engine_ui/chess_app.cpp`
(function names are given so you can search for them). The macOS browser
GUI in `mac/`, which plays the same role on a Mac, is described in §13.

Related chapters: [01_overview.md](01_overview.md) (architecture),
[02_board_and_movegen.md](02_board_and_movegen.md) (`chess::Game`, legal
moves, draw rules), [03_search.md](03_search.md) (the engine that answers),
[04_evaluation.md](04_evaluation.md) (psq and NNUE eval),
[05_uci_and_options.md](05_uci_and_options.md) (the UCI commands the app
sends), [07_move_classifier.md](07_move_classifier.md) (how a label is
computed), [08_opening_book.md](08_opening_book.md) (book data and rules),
[09_move_variety.md](09_move_variety.md) (MoveVarietyCp),
[10_testing_and_build.md](10_testing_and_build.md) (how to build and run the
GUI tests), [12_known_limits.md](12_known_limits.md),
[13_glossary.md](13_glossary.md).

---

## 1. Files that make up the app

| File | What it contains |
|------|------------------|
| `engine_ui/main.cpp` | `WinMain`: calls `SetProcessDPIAware()`, creates `chess_ui::ChessApp`, shows the error box "Failed to create the chess engine window." if `create()` fails, then runs the message loop. |
| `engine_ui/chess_app.hpp` / `.cpp` | The whole GUI: window, layout, painting, mouse and keyboard, game actions, engine opponent, classifier thread, animations (≈4600 lines). |
| `engine_ui/engine_process.hpp` / `.cpp` | `EngineProcess`: starts `basic_search.exe` as a child process and talks UCI to it over pipes. Also `defaultEnginePath()` and `defaultNnuePath()`. No GUI code (also used by `tests/engine_play_tests.cpp`). |
| `engine_ui/move_navigator.hpp` | `MoveNavigator` (view-only browsing of old positions) and `gameAtPly()`. Header only, unit tested by `tests/navigation_tests.cpp`. |
| `engine_ui/think_time.hpp` | Think-time presets, `nextThinkTimeMs`, `goMoveTimeCommand`, `thinkTimeLabel`. Header only, tested by `tests/engine_play_tests.cpp`. |
| `engine_ui/move_variety.hpp` | Variety presets, `nextVarietyCp`, `varietyOptionCommand`, `varietyLabel`. Header only, tested by `tests/move_variety_tests.cpp`. |
| `engine_ui/search_info.hpp` | `SearchInfo`, `parseSearchInfo`, `toWhiteView`, `evalText`, `groupThousands`, `searchInfoLabel` (the "depth … nodes … eval …" text). Header only, tested by `tests/engine_play_tests.cpp`. |
| `engine_ui/gdiplus_include.hpp` | Includes `<gdiplus.h>` so it works with `NOMINMAX` (puts `std::min`/`std::max` into the `Gdiplus` namespace). |
| `engine_ui/resource.h`, `engine_ui/resources.rc` | Embeds the 12 piece PNGs as `RCDATA` resources, ids 200–211. |
| `engine_ui/assets/pieces/*.png` + `LICENSE.txt` | "cburnett" piece set by Colin M.L. Burnett, CC BY-SA 3.0 (500×500 PNG renders of the Wikimedia SVGs, renamed to `wK.png`, `bN.png`, …). |

Build target (from `CMakeLists.txt`): `add_executable(chess_engine WIN32 …)`
with `main.cpp`, `chess_app.cpp`, `engine_process.cpp`, `resources.rc`. It
links `chess_engine_core`, `chess_search` (for the in-process move classifier
and opening book), `user32 gdi32 gdiplus dwmapi shlwapi ole32`, and defines
`_WIN32_WINNT=0x0601 UNICODE _UNICODE NOMINMAX` and
`CHESS_SOURCE_DIR="<source dir>"`. `add_dependencies(chess_engine
basic_search)` makes sure `basic_search.exe` is built into the same folder,
because the app runs it from its own directory.

Resource ids: `IDR_PIECE_BASE + colour*6 + (type-1)` where colour 0 = White,
1 = Black and type follows `chess::PieceType` (Pawn = 1 … King = 6). So
`IDR_PIECE_WP = 200` … `IDR_PIECE_WK = 205`, `IDR_PIECE_BP = 206` …
`IDR_PIECE_BK = 211`.

---

## 2. Screen layout

All sizes below are in pixels at 96 DPI and are multiplied by the DPI scale
(`dpiScale_ = clamp(screen DPI / 96, 1.0, 3.0)`, read once in the
constructor; the app is *system* DPI aware via `SetProcessDPIAware`).

```
+--------------------------------------------------------------------------+
|  [Black king] Black   captured icons  +N                    [To move]    |  <- top player bar (40 px)
|  +--------------------------------------+   +--------------------------+ |
|  |                                      |   | [K] White to move        | |  <- status card (76 px)
|  |                                      |   |     Move 1               | |
|  |                                      |   +--------------------------+ |
|  |              BOARD                   |   | Moves     depth 9 nodes..| |  <- moves header (44 px)
|  |          8 x 8 squares               |   | [book] C60 Ruy Lopez     | |  <- opening strip (30 px)
|  |    (rank numbers left, file          |   | 1.  e4        e5         | |
|  |     letters bottom, drawn in         |   | 2.  Nf3       Nc6        | |  <- move list (30 px rows)
|  |     the squares)                     |   | ...                      | |
|  |                                      |   +--------------------------+ |
|  |                                      |   | Opponent: Human  |Think:1s| |  <- button row 1
|  |                                      |   | New game | Undo |Classify | |  <- button row 2
|  +--------------------------------------+   | Flip board|Board:|Variety | |  <- button row 3
|  [White king] White   captured icons  +N    +--------------------------+ |
|                                             | Position (FEN) Enter to.. | |  <- FEN card (132 px)
|                                             | [ FEN text box         ]  | |
|                                             | [  Copy  ] [  Load  ]     | |
|                                             +--------------------------+ |
+--------------------------------------------------------------------------+
```

Layout constants (`chess_app.cpp`, anonymous namespace):

| Constant | Value | Meaning |
|----------|-------|---------|
| `kMargin` | 20 | outer margin |
| `kBarHeight` | 40 | height of each player bar |
| `kBarGap` | 8 | gap between bar and board |
| `kPanelGap` | 24 | gap between board and right panel |
| `kPanelWidth` | 340 | width of the right panel |
| `kCardGap` | 12 | gap between cards |
| `kStatusHeight` | 76 | status card height |
| `kButtonHeight` | 40 | main button height (FEN buttons are 36) |
| `kFenCardHeight` | 132 | FEN card height |
| `kMovesHeaderHeight` | 44 | "Moves" header |
| `kMoveRowHeight` | 30 | one row in the move list |
| `kOpeningStripHeight` | 30 | the opening name strip |
| `kMinSquare` | 40 | minimum square size used for the minimum window size |
| `kMinPanelHeight` | 560 | minimum height of the right panel |

How `updateLayout()` sizes things:

* Square size = `max(24 px scaled, floor(min(availableHeight, availableWidth) / 8))`
  where the available height is the client height minus margins and both
  player bars, and the available width is the client width minus margins,
  the panel gap and the panel width. The board is `8 × square` pixels and
  the whole block is centred in the window.
* The panel is placed right of the board. From top to bottom: status card,
  moves card (fills the remaining space, at least 80 px), three button rows,
  FEN card (pinned to the bottom of the panel).
* Inside the moves card: the 44 px header, then the 30 px opening strip,
  then the scrollable move area.
* Button rows (`buttonGap` = 8 px):
  * Row 1: **Opponent** (panel width − 104 − 8) and **Think** (104 px wide) on the right.
  * Row 2: **New game**, **Undo**, **Classify** – three equal thirds.
  * Row 3: **Flip board**, **Board: …** (theme), **Variety** – three equal thirds (Variety is under Classify).
  * FEN card: text box (34 px high), then **Copy** and **Load** side by side.

Initial window size (`create()`): board size =
`min(workAreaHeight × 0.84 − chromeHeight, workAreaWidth × 0.92 − chromeWidth)`,
clamped to `[8 × 40, 800]` (scaled). The window is centred on the work area.
`WM_GETMINMAXINFO` sets the minimum window size to a board of 8 × 40 px plus
the panel, and a height of `2 × margin + 560`.

Window details: class `ChessEngineWindow`, title **Chess Engine**, style
`WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN`. `applyWindowTheme()` asks DWM for a
dark title bar (attribute 20, falling back to the legacy 19), caption colour
RGB(48,46,43) (attribute 35) and caption text RGB(230,230,230) (attribute
36). The window icon is the white knight image scaled to the system icon
sizes (`createWindowIcon()`).

### Colours

Dark interface palette (ARGB): background (48,46,43), cards (38,37,34),
alternate move rows (44,43,40), dividers (60,58,55), primary text white,
secondary text (170,169,165), muted text (120,118,114), buttons (64,62,59) /
hover (80,78,75), the primary green button (129,182,76) / hover
(150,200,96), danger red (236,104,98), FEN input (30,29,27).

Board themes (`kThemes`, the **Board** button cycles them):

| Name | Light squares (RGB) | Dark squares (RGB) |
|------|---------------------|--------------------|
| Green (default, index 0) | 235,236,208 | 115,149,82 |
| Brown | 240,217,181 | 181,136,99 |
| Blue | 222,227,230 | 140,162,173 |

Board overlays: last-move and selected-square highlight = yellow
(255,255,51) at alpha 128; legal move hints = black at alpha 38; hover
outline while dragging = white at alpha 175.

---

## 3. The board area

### 3.1 What is drawn (in this order, `drawBoard()`)

1. A soft drop shadow, then the cached board bitmap (squares + coordinates).
2. `drawHighlights()`:
   * from- and to-square of the last move of the **shown** position,
   * the selected square,
   * a red radial glow behind the king of the side to move when it is in check,
   * while dragging, a white outline around the square under the cursor.
3. `drawLegalMarkers()` (only when a square is selected, the board is
   interactive and no promotion chooser is open): a dot (radius 0.165 ×
   square) on empty target squares and a ring (pen width 0.09 × square) on
   capture squares (including en passant).
4. `drawPieces()`: every piece of the shown position, then the animations.
   The piece being dragged is drawn at 35 % opacity on its origin square.
5. `drawClassificationIcons()` – the classifier badges (section 8).
6. `drawPromotionChooser()` – the promotion popup.
7. `drawGameOverOverlay()` – the end-of-game card.
8. `drawDraggedPiece()` – the dragged piece, centred on the cursor and
   clamped to the board.

Coordinates: rank numbers are drawn in the top-left corner of the squares
of the left column and file letters in the bottom-right corner of the
squares of the bottom row, in the opposite square colour, font size
`max(9 px, 0.17 × square)`. They follow the board orientation.

### 3.2 Player bars (above and below the board)

`drawPlayerBar()` – the top bar shows Black and the bottom bar White, or the
opposite when the board is flipped. Each bar has:

* an avatar tile with the side's king,
* the side name ("White" / "Black"),
* small icons of the enemy pieces this side has captured, grouped by type
  (pawns, knights, bishops, rooks, queens). "Captured" is computed as
  `starting count − pieces of that type still on the board` (8 pawns, 2
  knights/bishops/rooks, 1 queen), never below 0,
* a material lead `+N` when this side is ahead, using P = 1, N = 3, B = 3,
  R = 5, Q = 9,
* a **To move** pill on the right for the side to move (unless the game is
  over).

Everything here is computed from the position currently *shown* (so it
follows move browsing).

### 3.3 Mouse interaction on the board

There are two ways to move, both handled in `onMouseDown`, `onMouseMove`,
`onMouseUp`:

* **Click – click**: click one of your pieces to select it (it is
  highlighted and its legal targets get dots/rings). Then click a target
  square. If the target is not legal, the click is treated as a new
  selection (your own piece) or clears the selection (anything else).
  Clicking the already selected piece again (without dragging) deselects it.
* **Drag and drop**: press on your piece and move more than 4 px (scaled);
  the piece follows the cursor. Releasing on a legal square plays the move
  (a short 110 ms "drop" animation from where you let go). Releasing on an
  illegal square makes the piece glide back (150 ms snap-back).

You can only pick up pieces of the side to move, and only when the board is
*interactive* (`isInteractive()`):

* the game is not over (checkmate, stalemate or draw), **and**
* it is not the engine's turn when playing against the engine, **and**
* you are not browsing an older position.

Clicking outside the board clears the selection. Pressing on the board
first finishes any running animation.

**Promotion**: when more than one legal move goes between the same two
squares, it must be a promotion (`tryMove()`), so a chooser opens instead
of playing a move. The board is dimmed and a white column of four cells is
shown on the promotion file, starting at the promotion square and going
toward the centre, in this order: **Queen, Knight, Rook, Bishop**
(`kPromotionChoices`). Hovering a cell shows a grey circle. Clicking a cell
plays that promotion; clicking anywhere else (or pressing Esc) cancels and
clears the selection.

**Cursor** (`onSetCursor`): a hand over enabled buttons, clickable moves in
the list, the overlay button, promotion choices, your own pieces and legal
targets of the selected piece, and while dragging; an I-beam over the FEN
box; the normal arrow elsewhere.

### 3.4 Animations

`startTransition(before, after, duration)` compares two positions square by
square, then pairs every piece that appeared with the nearest disappeared
piece of the same colour – first requiring the same type, then allowing a
type change (promotion or un-promotion). Paired pieces **slide**, unpaired
disappeared pieces **fade out**, unpaired new pieces **fade in**. Drawing
order is fade-out, fade-in, then slides on top. Progress uses an ease-out
cubic curve `1 − (1 − t)³`; a 10 ms Win32 timer (`kAnimationTimer = 1`)
repaints the board until the duration is over.

| Constant | Value | Used for |
|----------|-------|----------|
| `kMoveDurationMs` | 170 ms | a clicked move, engine move, undo, browsing |
| `kDropDurationMs` | 110 ms | a drag-and-drop move (starts where you dropped it) |
| `kSnapBackDurationMs` | 150 ms | illegal drop gliding back |
| `kResetDurationMs` | 330 ms | New game and Load FEN |

Because this is a generic "diff of two positions", the same code animates
normal moves, castling (two slides), captures (slide + fade out), undo, new
game, FEN load and jumping around in the move list.

### 3.5 Game-over overlay

When the live game is over (`isTerminal(status)`: Checkmate, Stalemate or
Draw) and the overlay was not dismissed, no animation or promotion is
running and you are not browsing, the board is dimmed and a card is shown
(`drawGameOverOverlay`):

| Situation | Title | Subtitle |
|-----------|-------|----------|
| Checkmate, White won | White wins | by checkmate |
| Checkmate, Black won | Black wins | by checkmate |
| Stalemate | Draw | by stalemate |
| Fifty-move rule | Draw | by the fifty-move rule |
| Threefold repetition | Draw | by threefold repetition |
| Insufficient material | Draw | by insufficient material |
| any other draw reason | Draw | by agreement (fallback text; `chess::DrawReason` has no "agreement" value, so it is not reached in practice) |

Below it is a green **New game** button and the hint "Click outside to
review the board". Clicking the button starts a new game. Clicking anywhere
else on the board, or pressing **Esc**, hides the card (`gameOverDismissed_`)
so you can look at the final position. The card comes back after New game,
Undo or loading a FEN (they reset `gameOverDismissed_`).

---

## 4. The right panel

### 4.1 Status card

A king icon (the side to move, or the winner after checkmate) plus two
lines from `statusTitle()` and `statusSubtitle()`:

**Title**

| State | Title |
|-------|-------|
| browsing the start position | Viewing start position |
| browsing after a move | `Viewing 12. Nf3` (White move) or `Viewing 12... Nc6` (Black move) |
| ongoing or check | `White to move` / `Black to move` |
| checkmate | Checkmate |
| stalemate | Stalemate |
| other draw | Draw |

**Subtitle**

| State | Subtitle |
|-------|----------|
| browsing | End or click last move to return (shown in green) |
| an engine notice is set (NNUE failed to load) | the notice, e.g. `NNUE net failed to load` (red) |
| ongoing | `Move N` (full move number of the live position) |
| in check | `Check!` (red) |
| … plus, while the engine searches | ` · engine thinking...` or ` · NNUE thinking...` |
| … plus, vs engine and not thinking | ` · you play White` / ` · you play Black`, and ` vs NNUE` in NNUE mode |
| checkmate | White wins / Black wins |
| stalemate | The game is drawn |
| draw | Fifty-move rule / Threefold repetition / Insufficient material / The game is drawn |

### 4.2 Moves card

* **Header**: the word "Moves" on the left. On the right:
  * after an engine move: the search info line, e.g.
    `depth 9  nodes 1,234,567  eval +0.35` (see section 6),
  * otherwise, if any moves were played: `1 move` / `N moves`, where
    `N = (plies + 1) / 2`,
  * nothing for an empty game.
* **Opening strip** (section 9) just under the header.
* **Move list**: one row per full move: number (`12.`), White's move, Black's
  move, in SAN. Odd rows have a slightly lighter background. If the game
  started with Black to move (loaded from FEN), the first row shows `...` in
  the White column. The move that led to the shown position is drawn bold
  on a grey pill. A classification badge (section 8) appears right after
  the move text when that move has a label. "No moves yet" is shown for an
  empty game.
* **Scrolling**: the mouse wheel over the moves card scrolls by 2 rows per
  wheel notch. A thin scroll thumb appears when the list overflows. After
  each new move the list scrolls to the end (unless you are browsing); while
  browsing, the shown move is scrolled into view.
* **Clicking a move** shows the position right after that move (browsing,
  section 5). Clicking the last move returns to the live position.

### 4.3 Buttons

Every button is drawn by `drawButton()` as a rounded rectangle with a 3 px
"3D" bottom edge; it lightens on hover and sinks on press. A button only
fires when the mouse is pressed **and** released on it (`onMouseUp`).
Only **Undo** can be disabled (when `game_.canUndo()` is false); a disabled
button has faded text and no hover.

| Button (label) | Default | What it does (function) |
|----------------|---------|--------------------------|
| **Opponent: Human / Opponent: Basic search / Opponent: NNUE** | Human | Cycles Human → Basic search → NNUE → Human (`toggleOpponent`). See section 6. |
| **Think: 1s** | 1 s | Cycles the engine's time per move: 1 s → 2 s → 5 s → 10 s → 30 s → 1 s (`cycleThinkTime`, presets `kThinkTimePresetsMs = {1000, 2000, 5000, 10000, 30000}`, default `kDefaultThinkTimeMs = 1000`). Only changes the stored value; a running search keeps its old time, the new time is used from the next engine move. Label = `Think: ` + seconds. |
| **New game** (green, "primary") | – | `newGame()`: cancels a running engine search, cancels the current interaction, stops browsing, resets the game to the start position, cancels/clears all classifications, clears the search info line, sends `ucinewgame` to a running engine, animates (330 ms). If the engine plays White (board flipped) it starts thinking at once. |
| **Undo** | disabled at start | `undoMove()`: cancels the engine search, takes back one move. Against the engine, if after that it is the engine's turn and another undo is possible, it takes back one more move so it is your turn again. Clears the search info line, trims labels of removed moves, stops browsing, re-enables the game-over overlay. |
| **Classify: Off / Classify: On** | Off (`search::kMoveClassifiersDefault = false`) | `toggleClassifiers()`. On: every move you play from now on gets a label. Off: cancels pending work, stops the classifier thread and forgets **all** labels. Switching on again does not re-label old moves. See section 8. |
| **Flip board** | not flipped (White at the bottom) | `flipBoard()`: cancels the engine search and interaction, flips the view, rebuilds the board bitmap. The engine always plays the side at the **top**, so flipping also swaps sides with the engine; if it is now the engine's turn it starts thinking. |
| **Board: Green / Brown / Blue** | Green | `cycleTheme()`: next board colour theme. |
| **Variety: Off / Variety: 5 / Variety: 10** | Off (`kDefaultVarietyCp = 0`) | `cycleVariety()`: cycles Off → 5 → 10 → Off (`kVarietyPresetsCp = {0, 5, 10}`). Only stores the value; it is sent to the engine before its next move (section 6.4). Does not affect the classifier. |
| **Copy** (FEN card) | – | `copyFen()`: puts the FEN of the **live** game on the clipboard as Unicode text; the label changes to **Copied!** for 1200 ms (timer `kCopiedTimer = 2`). |
| **Load** (FEN card) | – | `loadFenFromEdit()`: same as pressing Enter in the FEN box. |

### 4.4 FEN card

Header "Position (FEN)" with the hint "Enter to load" on the right, a text
box (`EDIT` control, Consolas 14 px, max 512 characters, id 1006) and the
Copy / Load buttons.

* The box always shows the FEN of the live game (`onGameChanged()` updates it
  unless you are typing in it). If you click away without loading, the text
  is reset to the current FEN (on `WM_KILLFOCUS`).
* The box border turns green while focused.
* Keys inside the box (`fenEditProc`): **Enter** loads the FEN, **Esc**
  gives focus back to the main window, **Ctrl+A** selects all (and the
  usual system beeps for these keys are suppressed).
* Loading (`loadFenFromEdit`): empty text is ignored. The engine search is
  cancelled, then `game_.loadFEN()` is called. On success: labels are
  cleared, `startFen_` becomes the loaded FEN, the search info line is
  cleared, browsing stops, the change is animated (330 ms), focus returns
  to the board and, if it is now the engine's turn, the engine starts. On
  failure: a message box titled **Invalid FEN** shows the parser's error
  text and nothing changes.

---

## 5. Move navigation (browsing old positions)

Implemented by `MoveNavigator` (`engine_ui/move_navigator.hpp`) plus
`showNavigation`, `returnToLatest`, `moveIndexAt`, `scrollMoveIntoView` in
`chess_app.cpp`.

Key idea: **browsing never changes the game**. The live game `game_` stays
as it is; the navigator only remembers which ply the board shows. While
browsing, `viewGame_ = gameAtPly(startFen_, game_.history(), ply)` replays
the first `ply` moves from the start FEN, and `shownGame()` returns
`viewGame_` instead of `game_`. Everything that is drawn (pieces,
highlights, player bars, status, opening strip, badges) uses `shownGame()`.

| Action | Effect |
|--------|--------|
| Click a move in the list | Show the position right after that move (`selectMove`). Clicking the last move = back to live. |
| **Left arrow** | One ply back (`stepBack`). Works from the live position too. |
| **Right arrow** | One ply forward (`stepForward`); does nothing when already live. Reaching the end returns to live. |
| **Home** | Start position (`goToStart`). |
| **End** | Back to the live position (`goToLatest`). |

Rules:

* Ply numbering: 0 = start position, `n` = position after the move with
  history index `n − 1`. Going to a ply ≥ the number of played plies means
  "follow the latest position" again.
* **No new moves while browsing**: `isInteractive()` is false and
  `tryMove()` checks `nav_.canPlayMove()`. The status card says "Viewing …"
  and "End or click last move to return".
* An engine reply that arrives while you browse is appended to the live
  game; the view stays where it is (`playMove` skips the animation when
  browsing).
* New game, Undo, Load FEN and Opponent change all return to the live
  position (`followLatest()` / `returnToLatest()`). Think, Variety, Theme,
  Classify and Flip leave the browsed position alone (Flip cancels the
  current interaction but not the browsing).
* Each jump is animated with the generic 170 ms transition.
* The FEN box and **Copy** always use the live game, not the browsed one.

---

## 6. Playing against the engine

### 6.1 The engine process

The app does **not** run the opponent's search in its own process. It
starts `basic_search.exe` as a child process and speaks UCI to it
(`EngineProcess`, `engine_ui/engine_process.cpp`):

* `defaultEnginePath()` = the folder of the running `chess_engine.exe` +
  `basic_search.exe`. (That is why CMake builds `basic_search` together
  with `chess_engine`.)
* `EngineProcess::start()` creates two anonymous pipes, starts the exe with
  `CreateProcessW(..., CREATE_NO_WINDOW, ...)` with stdin/stdout redirected
  (stderr goes to the same pipe as stdout), then does the UCI handshake:
  `uci` → wait for `uciok`, `isready` → wait for `readyok`. If anything
  fails, the error is "cannot create pipes", "cannot start engine (Win32
  error N)" or "engine did not answer the UCI handshake".
* `send()` writes one line + `\n` under a mutex, so the UI thread can send
  `stop` while the worker thread is waiting for `bestmove`.
* `readLine()` reads 4096-byte chunks, splits on `\n`, strips `\r`.
* `bestMove(position, go, info)` sends the two commands, reads lines until
  one starts with `bestmove`, feeding every earlier line to
  `parseSearchInfo()`. It returns the move text, or an empty string for
  failure, `(none)` or `0000`.
* `shutdown()` sends `quit`, waits up to 1000 ms, then calls
  `TerminateProcess` if the engine is still alive, and closes the handles.

If the exe cannot be started, a message box **Engine not available** says
"Could not start the basic_search engine: <path> … Build the basic_search
target; it must be next to chess_engine.exe." and the opponent stays Human.

### 6.2 The Opponent button and the NNUE mode

`toggleOpponent()` cancels any search, cancels the interaction, returns to
the live position, clears the engine notice and the search info line, then:

| Current | Next | How |
|---------|------|-----|
| Human | Basic search | `startEngine(false)`: fresh `basic_search.exe`, `ucinewgame`. Default engine settings, i.e. the piece-square evaluation. |
| Basic search | NNUE | `startEngine(true)`: **a fresh process again** (so a net can never leak into Basic search mode), then the net is loaded, then `ucinewgame`. |
| NNUE | Human | Just sets `vsEngine_ = false` (the process stays running but idle until the next `startEngine`, which shuts it down first). |

How the NNUE net is found and loaded:

* `defaultNnuePath()` looks for `nets\nn_hka512_v1.nnue` in the exe's folder
  and up to four parent folders (5 levels total), so a build folder inside
  the project such as `<project>/cmake-build-xxx/` finds `<project>/nets/`.
  If none exists it tries `CHESS_SOURCE_DIR\nets\nn_hka512_v1.nnue` (the source
  folder baked in at compile time). The first existing file is turned into
  an **absolute** path with forward slashes.
* `EngineProcess::loadEvalFile(path)` sends
  `setoption name EvalFile value <path>` and `isready`, then reads until
  `readyok`. It returns true **only** if the engine printed a line starting
  with `info string NNUE network loaded`. Any other `info string …` line is
  kept as the error message.
* The path must be absolute because the engine resolves a relative path
  against its own working directory and, when the file is not found,
  silently keeps using the piece-square evaluation (see
  [04_evaluation.md](04_evaluation.md)). The app refuses to play in that
  case: it shuts the process down, sets the status notice
  `NNUE net failed to load` and shows a message box **NNUE net not loaded**
  ("The NNUE opponent is not available. … Not playing: the engine would only
  fall back to the piece-square evaluation."). The opponent becomes Human,
  so the next click goes to Basic search again.

> **Note:** on `chess-engine-v2` the app's NNUE mode uses the king-bucket
> net `nets/nn_hka512_v1.nnue` (768×8 → 512×2 → 1). On `master` it used
> the first net `nets/nn512_v1.nnue`. The plain net is **not** wired into
> the Windows app any more; it can only be used through the UCI `EvalFile`
> option (for example by cutechess or the Lichess bot) or with the *Eval*
> button of the macOS browser GUI (§13). If the king-bucket net is
> missing, the message box says "nets/nn_hka512_v1.nnue was not found next
> to chess_engine.exe or in its parent folders." See
> [12_known_limits.md](12_known_limits.md).

### 6.3 Which side the engine plays and when it moves

* `engineColor()` = Black normally, White when the board is flipped. The
  engine always plays the side shown at the **top** of the board.
* `maybeStartEngine()` is called after every game change
  (`onGameChanged()`), after Flip and after switching the opponent on. It
  starts a search only if: an engine opponent is active, no search is
  already running, the process is running, the game is not over, and it is
  the engine's turn.
* The UCI position is always sent from the stored start FEN
  (`enginePositionCommand()`):

  ```
  position fen <startFen_> moves e2e4 e7e5 g1f3 ...
  ```

  (`startFen_` is the start position after New game, or the FEN you
  loaded). This also lets the engine see repetitions.
* The go command is `go movetime <ms>` with the Think value
  (`goMoveTimeCommand`).

### 6.4 The engine worker thread and stale answers

For each engine move a new `std::thread` (`engineThread_`) is created. It:

1. sends `setoption name MoveVarietyCp value <cp>` **only if** the Variety
   value differs from what this engine process already has
   (`engineVarietySent_`; a fresh process starts at 0). So with Variety Off
   nothing extra is ever sent;
2. calls `engine_.bestMove(position, go, &info)` (blocks until `bestmove`);
3. stores the move, the search info (converted to White's point of view) and
   the generation number under `engineMutex_`;
4. posts `kEngineMoveMessage` (`WM_APP + 1`) to the window.

On the UI thread `onEngineMove()` takes the result, joins the thread, and:

* if the generation number is old (the game changed during the search) or
  the opponent was switched off, the answer is thrown away and
  `maybeStartEngine()` is tried again;
* if the move cannot be parsed or is illegal, the app switches back to a
  Human opponent, shuts the engine down and shows **Engine error**:
  `basic_search did not return a legal move (got "..."). Switched back to a
  human opponent.`;
* otherwise it stores the search info in `lastSearch_` and plays the move
  with `humanMove = false` (so it is never classified).

`cancelEngine()` (used by New game, Undo, Flip, Load FEN, Opponent and on
exit) increments `engineGeneration_`, sends `stop` if a search is running,
joins the thread and clears any pending result. Because the engine answers
`stop` with a `bestmove`, the join returns quickly.

### 6.5 Depth, nodes and eval display

Implemented in `engine_ui/search_info.hpp`:

* `parseSearchInfo(line, info)` accepts a line only if it starts with
  `info`, has both `depth` and `nodes`, and is not an `info string` line.
  It also reads an optional `score cp N` or `score mate N` from the same
  line. Each accepted line overwrites the previous value, so the result is
  the **last** `info … depth … nodes …` line before `bestmove` (the deepest
  completed iteration as reported by the engine; see
  [05_uci_and_options.md](05_uci_and_options.md) for what the engine
  prints).
* The worker starts with `info.depth = -1`; if no info line was accepted,
  no search info is shown.
* `toWhiteView(info, searcherIsWhite)`: UCI scores are from the side to
  move's point of view; if the engine played Black the sign is flipped, so
  **+ always means White is better**.
* `evalText()`:
  * centipawns as pawns with two decimals and a sign: `+0.35`, `-1.20`,
    `0.00` (zero has no sign);
  * mates: `M3` (White mates in 3 moves) or `-M3` (Black mates in 3).
* `groupThousands()` → `1,234,567`.
* `searchInfoLabel()` → `depth 9  nodes 1,234,567  eval +0.35` (two spaces
  between parts; the eval part is left out if the engine sent no score).

The line is shown right-aligned in the Moves header after every engine move
and stays until it is replaced by the next engine move or cleared by New
game, Undo, Load FEN or an Opponent change. In Human mode it is never shown.
The node count is the engine's own count for that search (see
[03_search.md](03_search.md)).

---

## 7. Keyboard shortcuts

Handled by `onKeyDown()` (main window) and `fenEditProc()` (FEN box).

| Key | Where | Action |
|-----|-------|--------|
| **Ctrl+Z** | main window | Undo (same as the Undo button, including the double undo vs the engine). |
| **Ctrl+N** | main window | New game. |
| **F** (without Ctrl) | main window | Flip board. |
| **Left** | main window | One ply back (browse). |
| **Right** | main window | One ply forward (browse). |
| **Home** | main window | Start position. |
| **End** | main window | Live position. |
| **Esc** | main window | Hide the game-over card if it is shown; otherwise cancel the current interaction (drag, promotion chooser, selection). |
| **Enter** | FEN box | Load the FEN. |
| **Esc** | FEN box | Leave the box (focus back to the board; the text resets to the current FEN). |
| **Ctrl+A** | FEN box | Select all text. |

Clicking inside the FEN box area focuses it; any other left click gives
focus back to the main window.

---

## 8. Move classifier in the app

The classification rules themselves are in
[07_move_classifier.md](07_move_classifier.md). This section is about how
the app runs it and draws it.

### 8.1 When a move is classified

In `playMove(move, dropPoint, humanMove)`, after the move is made, if
**Classify is On** and `humanMove` is true:

1. **Book first**: `bookTrace(game_)` replays the whole game from
   `startFen_` through `search::traceBook()`. If `moveInBook[ply]` is true
   the label is set to **Book** immediately, with no search.
2. Otherwise `queueClassification(ply, before, move)` sends a job to the
   classifier thread.

`humanMove` is false only for moves coming from the engine opponent. So in
**Human vs Human** mode both sides' moves are classified; against the engine
only your moves are.

### 8.2 The classifier worker thread

* One long-lived `std::thread` (`classifyThread_`), started lazily by the
  first job, with a queue (`std::deque<ClassifyJob>`), a mutex and a
  condition variable.
* A `ClassifyJob` holds: generation number, ply index, position before the
  move, the move, the history of positions since the last capture or pawn
  move (for repetition detection; built by replaying from `startFen_` and
  clearing whenever the halfmove clock becomes 0) and the full move list up
  to and including this move.
* `classifierLoop()` takes one job at a time and calls
  `search::analyzeMove(before, move, history, limits)` **in the GUI
  process** with default `AnalyzeLimits` (depth `kClassifyDepth = 6`,
  safety cap `kClassifyMaxTimeMs = 5000` ms) and `limits.stop =
  &classifyAbort_`. This is 1 or 2 fixed-depth `basic_search` searches with
  the default (piece-square) evaluation and default search settings,
  independent of the opponent process and of Variety.
* The result is pushed to `classifyDone_` and `kClassifyDoneMessage`
  (`WM_APP + 2`) is posted.
* `onClassificationDone()` (UI thread) accepts a result only if the analysis
  succeeded, Classify is still On, the generation matches, the ply still
  exists and the game still has **exactly the same moves** up to that ply
  (so an undo or a different line drops stale labels). Then it stores the
  label in `classifications_[ply]` and repaints.
* `cancelClassifications()` (New game, Load FEN, switching Off) bumps the
  generation, clears the queue and pending results, sets `classifyAbort_`
  (abandons the running search) and clears all labels.
  `trimClassifications()` (Undo) drops labels of moves that no longer exist.
  `stopClassifier()` (switching Off, window close) tells the thread to quit
  and joins it.

### 8.3 How the badges look

`drawClassBadge(g, cx, cy, radius, cls)` draws a small drop shadow, a filled
circle in the class colour, a thin white ring, and a white symbol:

| Class | Colour (RGB) | Symbol |
|-------|--------------|--------|
| Brilliant | teal 38,194,163 | `!!` |
| Best | green 129,182,76 | five-pointed white star (shape) |
| Excellent | light green 150,188,75 | `!` |
| Good | grey-green 150,175,139 | white tick (shape) |
| Inaccuracy | yellow 247,198,49 | `?!` |
| Mistake | orange 255,164,89 | `?` |
| Blunder | red 250,65,45 | `??` |
| Book | book brown 168,136,101 | open book, two white pages (shape) |

Text symbols use bold Segoe UI at 1.05 × radius (two characters) or 1.30 ×
radius (one character).

Where badges appear:

* **On the board** (`drawClassificationIcons`): only for the last two plies
  of the shown position (so your move keeps its badge while the engine's
  reply is on the board). The badge sits in the **top-right corner of the
  destination square** (radius 0.19 × square, inset 0.02 × square). It is
  skipped if the next move moved from or to that square (the piece left or
  was captured), while the piece is still sliding in, or while that piece is
  being dragged.
* **In the move list**: right after the move's SAN text (radius 0.26 × row
  height).
* With Classify Off nothing is drawn (`classificationAt()` returns nothing).

---

## 9. The opening strip

`drawOpeningStrip()` draws a 30 px strip under the Moves header. It calls
`bookTrace(shownGame())` on every paint, i.e. the book state is always
recomputed from the move list of the position being shown, so Undo, New
game, Load FEN and browsing are always consistent. This runs whether
Classify is On or Off.

Display rules:

| Book state of the shown game | Strip shows |
|------------------------------|-------------|
| no moves played and no book position | nothing (empty) |
| moves played, but no book position was ever reached | `Out of book` (muted grey) |
| still in book | brown book badge + `ECO name`, e.g. `C60 Ruy Lopez` (white text) |
| left the book after reaching at least one book position | book badge + the last matched `ECO name` in grey, and a muted `out of book` on the right |

The text comes from `search::openingText()` = `<eco> <name>` of the most
specific opening of the last book position reached (`BookTrace::lastOpening`).
How the book, the position key and the "leaving book" rule work is in
[08_opening_book.md](08_opening_book.md). The book itself is built once at
start-up: `ChessApp::create()` calls `search::OpeningBook::instance()` so
the first move does not pay for it.

Engine moves are not labelled, but they do move the opening name along,
because the strip uses the whole move list.

---

## 10. Architecture: Win32, GDI+ and threads

### 10.1 Start-up sequence

1. `WinMain` → `SetProcessDPIAware()` → `ChessApp app(instance)`.
2. Constructor: the `GdiplusSession` member starts GDI+ first (and shuts it
   down last). DPI scale is read, the 10 buttons are registered
   (`NewGame` is the only `primary` one), `startFen_` = start position,
   fonts are created (Segoe UI / Segoe UI Semibold, with a fallback to
   Segoe UI and then a generic sans-serif) and the 12 piece PNGs are decoded
   from the resources (`loadPieceImages()` via `SHCreateMemStream` and a
   copy into a 32-bit PARGB bitmap).
3. `create()`: builds the opening book, fails if GDI+ or any piece image is
   missing, registers the window class, computes the size, creates the
   window, applies the dark title bar, shows it.
4. `WM_CREATE`: creates the FEN edit box, the window icon, the layout, and
   calls `onGameChanged()`.
5. `run()`: standard `GetMessageW` / `TranslateMessage` /
   `DispatchMessageW` loop.

### 10.2 Painting

* **Double buffering**: `ensureBackBuffer()` keeps a 32-bit top-down DIB
  section as large as the biggest client size seen so far. `onPaint()`
  draws only the dirty rectangle into it with GDI+ (antialiasing, ClearType
  text, bicubic scaling) and then `BitBlt`s that rectangle to the window.
  `WM_ERASEBKGND` returns 1 to avoid flicker.
* **Caches**: the board (squares + coordinates) is rendered once into
  `boardSprite_` and rebuilt only when the square size, the theme or the
  orientation changes (`boardCacheValid_`). Pieces are pre-scaled to the
  square size (`pieceSprites_`) and to a small 19 px size for the captured
  icons (`smallPieceSprites_`). Fully opaque sprites are drawn through a
  `Gdiplus::CachedBitmap` (device-optimised, created lazily, reset when the
  back buffer changes); semi-transparent ones use a colour matrix.
* **Partial invalidation**: `invalidateBoard()` repaints only the board
  block (board + player bars), `invalidatePanel()` only the right panel;
  full `InvalidateRect` is used for bigger changes.

### 10.3 Window messages handled (`handleMessage`)

| Message | Handling |
|---------|----------|
| `WM_CREATE` | create FEN box, icon, layout, first `onGameChanged()` |
| `WM_SIZE` | `updateLayout()` + repaint |
| `WM_GETMINMAXINFO` | minimum window size |
| `WM_PAINT` / `WM_ERASEBKGND` | double-buffered painting / no erase |
| `WM_CTLCOLOREDIT` | dark colours for the FEN box |
| `WM_LBUTTONDOWN` / `WM_MOUSEMOVE` / `WM_LBUTTONUP` | focus handling, then `onMouseDown/Move/Up` |
| `WM_MOUSELEAVE` | clears hover state (via `TrackMouseEvent`) |
| `WM_CAPTURECHANGED` | aborts a drag or a pressed button if capture is lost |
| `WM_MOUSEWHEEL` | `onMouseWheel` (move list scroll) |
| `WM_SETCURSOR` | `onSetCursor` |
| `WM_KEYDOWN` | `onKeyDown` |
| `WM_TIMER` | timer 1 = animation tick, timer 2 = end of "Copied!" |
| `kEngineMoveMessage` (`WM_APP + 1`) | `onEngineMove()` |
| `kClassifyDoneMessage` (`WM_APP + 2`) | `onClassificationDone()` |
| `WM_DESTROY` | stop classifier, cancel engine, shut down the engine process, kill timers, `PostQuitMessage(0)` |

### 10.4 Threads and processes

```
 chess_engine.exe
 ├── UI thread ─────────── message loop, all drawing, all game state (game_)
 │     ▲  PostMessage(WM_APP+1)        ▲  PostMessage(WM_APP+2)
 │     │                               │
 ├── engine worker thread          classifier worker thread
 │   (one per engine move)          (long-lived, job queue)
 │   talks to the child  ──────┐    runs search::analyzeMove in-process
 │                             │    (depth 6 / 5, default psq eval)
 └─────────────────────────────┼──────────────────────────────────────
                               ▼  stdin/stdout pipes (UCI)
                      basic_search.exe (child process, no window)
                      Basic search: default psq eval
                      NNUE: EvalFile = <abs path>/nets/nn_hka512_v1.nnue
```

* Only the UI thread touches `game_` and the drawing state. Workers get
  copies of what they need (position strings, positions, move lists) and
  hand results back under a mutex, then post a message.
* The opponent search runs in a **separate process**, so it never shares
  the global search state (transposition table etc.) with the in-process
  classifier search. `analyzeMove` uses global search state, which is why
  the classifier has exactly one worker thread.
* Stale results are dropped with generation counters
  (`engineGeneration_`, `classifyGeneration_`) plus the "same move list"
  check for labels.

### 10.5 Key functions (quick reference)

| Function | Role |
|----------|------|
| `ChessApp::create`, `run`, `handleMessage` | window life cycle and message dispatch |
| `updateLayout` | computes every rectangle (board, bars, cards, buttons, FEN box) |
| `onPaint`, `drawBoard`, `drawPanel` | painting entry points |
| `onMouseDown/Move/Up`, `onKeyDown`, `onMouseWheel` | input |
| `tryMove` | finds legal moves between two squares; opens the promotion chooser if needed |
| `playMove` | makes the move on `game_`, book check / queues classification, animates, calls `onGameChanged` |
| `onGameChanged` | refreshes the FEN box, scrolls the move list, repaints, `maybeStartEngine` |
| `newGame`, `undoMove`, `flipBoard`, `cycleTheme`, `copyFen`, `loadFenFromEdit` | button actions |
| `toggleOpponent`, `startEngine`, `maybeStartEngine`, `cancelEngine`, `onEngineMove`, `enginePositionCommand` | engine opponent |
| `cycleThinkTime`, `cycleVariety` | Think and Variety buttons |
| `toggleClassifiers`, `queueClassification`, `classifierLoop`, `onClassificationDone`, `cancelClassifications`, `stopClassifier`, `trimClassifications`, `classificationAt` | move classifier |
| `bookTrace`, `drawOpeningStrip` | opening book state and strip |
| `drawClassificationIcons`, `drawClassBadge` | badges on the board and in the list |
| `showNavigation`, `returnToLatest`, `moveIndexAt`, `scrollMoveIntoView`, `shownGame` | browsing |
| `startTransition`, `startSnapBack`, `finishAnimation`, `onAnimationTick` | animations |
| `statusTitle`, `statusSubtitle`, `moveRows` | text for the status card and move list |
| `EngineProcess::start/send/bestMove/loadEvalFile/shutdown` | UCI child process client |
| `defaultEnginePath`, `defaultNnuePath` | where `basic_search.exe` and the net are found |

---

## 11. Example: what happens in one move against the engine

Opponent = Basic search, Think = 1 s, Variety = Off, Classify = On, you play
White and drag `e2` to `e4`:

1. `onMouseDown` on e2 selects the pawn and starts a possible drag;
   `onMouseMove` passes 4 px → dragging; `onMouseUp` on e4 →
   `tryMove(e2, e4, dropPoint)` → exactly one legal move → `playMove`.
2. `playMove` makes the move. Classify is on and this is a human move:
   `bookTrace` says 1.e4 is in the book → the label is **Book** right away
   (no search). The 110 ms drop animation starts. `onGameChanged` updates
   the FEN box, the opening strip now shows the book badge and
   `B00 King's Pawn Game` (the book line `1. e4`), and `maybeStartEngine` sees it is Black's (the engine's) turn.
3. The engine thread sends
   `position fen rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1 moves e2e4`
   and `go movetime 1000`. Nothing about variety is sent because it is
   still 0. The status line reads `Move 1 · engine thinking...`.
4. After about one second the engine prints its last
   `info depth … score cp … nodes …` line and (in a run for this document)
   `bestmove d7d5`. The worker
   stores the move and the info (score flipped to White's view because the
   engine played Black) and posts `WM_APP + 1`.
5. `onEngineMove` checks the generation, parses `d7d5`, checks it is legal,
   sets `lastSearch_` and calls `playMove(..., humanMove = false)`. The
   Moves header now shows something like `depth 12  nodes 8,508,626  eval
   0.00` (depth and nodes depend on the PC). Your e4 badge stays on the
   board next to the engine's d5, and the strip changes to `B01
   Scandinavian Defense` (the book line `1. e4 d5`).

---

## 12. Things to know (limitations visible in the GUI)

These are also collected in [12_known_limits.md](12_known_limits.md).

* The NNUE opponent always uses `nets/nn_hka512_v1.nnue`; there is no button
  or file picker for the plain net `nn512_v1.nnue` or any other net (the
  macOS browser GUI has one, see §13).
* No game clock: the engine gets a fixed `go movetime` per move (1–30 s);
  the human has unlimited time.
* The engine always plays the side at the top of the board; to play Black,
  flip the board.
* The eval shown is the engine's own score of its last move (from its last
  info line), not a live evaluation of the current position, and it is
  only shown when playing against the engine.
* The classifier always uses the default piece-square evaluation at depth
  6/5, even when the opponent is the NNUE engine.
* Turning Classify off deletes all labels, and turning it on again only
  labels new moves (old moves are not re-analysed).
* In Human vs Human mode both sides' moves are classified.
* The FEN box and **Copy** show the live position even while you browse an
  older one.
* No PGN import/export, no resign / draw offer, no sound, no arrows or
  analysis lines in the GUI.
* The captured-piece icons are computed from the starting piece counts, so
  after a promotion the promoted pawn shows as "captured" and the extra
  queen is simply not shown.
* The app is system-DPI aware only (`SetProcessDPIAware`), so moving it to a
  monitor with a different DPI scales it by Windows rather than re-laying
  it out.
* The "by agreement" draw text exists in the code but cannot be reached.

---

## 13. The macOS browser GUI (`mac/`)

The Windows app needs Win32 and GDI+, so on macOS a small local web app
plays its role. It uses the same engine (`basic_search`, built natively
with `mac/CMakeLists.txt`), the same nets, the same piece images
(`engine_ui/assets/pieces/*.png`) and the engine's own move classifier and
opening book through the `MoveClassifiers` UCI option. It is **not** a port
of `chess_app.cpp`: the game state lives in a `python-chess` board.

| File | What it does |
|------|--------------|
| `mac/CMakeLists.txt` | Builds `chess_engine_core`, `chess_nnue`, `chess_search` and the `basic_search` program from the repo sources (Release by default). Output: `mac/build/basic_search`. |
| `mac/app.py` | Python `ThreadingHTTPServer` on `127.0.0.1:8777` (env `CHESS_HOST`, `CHESS_PORT`). Keeps the game in `chess.Board()`, drives `mac/build/basic_search` over UCI, serves the page, the piece PNGs and a JSON API. Opens the browser after 0.5 s unless started with `--no-browser`. Exits with `engine not built: <path>` if the engine is missing. |
| `mac/index.html` | The page: board (drag-and-drop or click-click, legal-move dots/rings, promotion chooser), eval bar, player bars with captured pieces and material difference, status card, move list with label icons, opening strip and 9 buttons. Polls `GET /api/state` every 250 ms. |
| `mac/launch.sh` | zsh: if nothing answers on `http://127.0.0.1:8777/api/state`, starts `./venv/bin/python app.py --no-browser` in the background (log in `/tmp/chessapp.log`), waits up to 10 s, then opens the page. The folder is hard-coded as `$HOME/Development/chess-engine/mac`. |
| `mac/stop.sh` | zsh: `pkill`s the server and the `mac/build/basic_search` processes. |

Setup (Python with `python-chess` in `mac/venv`, the path `launch.sh`
expects):

```sh
cmake -S mac -B mac/build && cmake --build mac/build
python3 -m venv mac/venv && mac/venv/bin/pip install chess
mac/venv/bin/python mac/app.py
```

### 13.1 Buttons and keys (`mac/index.html`)

Three rows of three buttons under the move list:

| Button | What it does |
|--------|--------------|
| **Opponent: Human / Engine (Black) / Engine (White)** | Cycles Human → Engine (Black) → Engine (White). Choosing *Engine (White)* also flips the board so you play from the bottom. Default: Engine (Black). |
| **Think: 1s / 2s / 5s / 10s / 30s** | `go movetime` for the engine (default 1 s). |
| **Eval: HKA NNUE / NNUE v1 / PSQ** | Which evaluation both engine processes use: `nets/nn_hka512_v1.nnue` (default), `nets/nn512_v1.nnue`, or the piece-square eval (`EvalFile` `<empty>`). |
| **New game** | Start position, clears labels, opening and search info. |
| **Undo** | Takes back moves until it is a human's turn again (your move and the engine reply). |
| **Classify: Off / On** | Labels moves through the classifier process (default Off). |
| **Flip board** | Turns the board. |
| **Variety: Off / 10cp / 25cp / 50cp** | Sent as `MoveVarietyCp` before every engine move. |
| **Switch sides** | Engine White ↔ Black (and flips the board). Disabled with Opponent Human. |

Keys: `f` flip, `n` new game, `Cmd+Z` / `Ctrl+Z` undo.

### 13.2 HTTP endpoints (`mac/app.py`)

| Method and path | Body | Effect |
|-----------------|------|--------|
| `GET /`, `GET /index.html` | – | The page |
| `GET /pieces/<name>.png` | – | A piece image from `engine_ui/assets/pieces/` |
| `GET /api/state` | – | The state as JSON: `fen`, `turn`, `moves` (SAN), `last` (UCI), `check` (square), `legal` (from-square → list of target squares + promotion letter), `result` (`score`, `why`), `labels` (ply → `cls`, `best`), `opening`, `opponent`, `think_ms`, `classify`, `variety`, `net`, `net_label`, `flipped`, `thinking`, `info` (`depth`, `nodes`, `nps`, `kind`, `value` from White's view, `pv`), `fullmove`, `captured` |
| `POST /api/move` | `{"uci": "e2e4"}` | Plays a human move. Refused with `error` "engine is thinking", "bad move" or "illegal move" |
| `POST /api/new` | `{}` | New game |
| `POST /api/undo` | `{}` | Undo (see above) |
| `POST /api/settings` | any of `opponent` (`none`/`white`/`black`), `think_ms` (clamped 100–60000), `classify`, `flipped`, `variety` (clamped 0–200; the engine itself caps it at 50), `net` (`hka`/`v1`/`psq`) | Changes settings and starts the engine if it is now its turn |

Every `POST` answers with the full state plus an `error` field (null when
there was no error). Other paths give 404.

### 13.3 How it plays and classifies

* **Engine process.** One `basic_search` process (`uci` → `uciok`). For
  each engine move a worker thread sends `setoption name EvalFile value
  <path>` + `isready` when the net changed, `setoption name MoveVarietyCp
  value N`, `position startpos moves …` and `go movetime N`, then reads
  until `bestmove`. Each `info … depth …` line updates `info` (score
  flipped to White's view). New game, Undo and an Opponent change bump a
  generation counter and send `stop`, so a stale `bestmove` is dropped. If
  the engine dies it is restarted.
* **Classifier process.** A second `basic_search`, started on the first
  classified move with `setoption name MoveClassifiers value true`. Each
  human move played with Classify on is queued; a worker sends
  `position startpos moves …` and reads the `info string classify …`
  line: `class` becomes the label, `bestmove` is stored, and the text after
  ` opening ` becomes the opening name. So the opening name and the
  *book* label both come from the engine's opening book
  ([08_opening_book.md](08_opening_book.md)) and the label rules are those
  of [07_move_classifier.md](07_move_classifier.md) (depth 6/5).
* The classifier process uses the **same net as the Eval button**, unlike
  the Windows app, whose classifier always uses psq.

### 13.4 Differences from the Windows app

* Always starts from the start position: no FEN box, no FEN copy/load.
* No move navigation (browsing old positions), no board themes, no
  animations.
* Game end comes from `python-chess` with `claim_draw=True`, so threefold
  repetition and the fifty-move rule end the game as soon as they can be
  claimed.
* The label badge is drawn only on the destination square of the last
  move (all labels are shown in the move list). The opening name comes
  only from the classifier output, so the strip stays empty (with a hint)
  until a move is classified.
* Has an eval bar and a net picker, which the Windows app does not.
* Only human moves are classified (as in the Windows app); with Opponent
  Human both sides are.
