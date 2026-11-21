#pragma once

#include "chess/game.hpp"

#include "engine_process.hpp"
#include "move_navigator.hpp"
#include "think_time.hpp"
#include "gdiplus_include.hpp"

#include <array>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace chess_ui
{

    // Starts GDI+ before any other member is constructed and shuts it down
    // after every GDI+ object owned by the application has been destroyed.
    class GdiplusSession
    {
    public:
        GdiplusSession();
        ~GdiplusSession();

        GdiplusSession(const GdiplusSession &) = delete;
        GdiplusSession &operator=(const GdiplusSession &) = delete;

        bool ok() const { return ok_; }

    private:
        ULONG_PTR token_{};
        bool ok_{false};
    };

    // A bitmap plus an optional device-optimised copy for fast opaque blits.
    struct Sprite
    {
        std::unique_ptr<Gdiplus::Bitmap> bitmap;

        // Created lazily against the back buffer the first time it is drawn.
        mutable std::unique_ptr<Gdiplus::CachedBitmap> cached;
    };

    class ChessApp
    {
    public:
        explicit ChessApp(HINSTANCE instance);
        ~ChessApp();

        ChessApp(const ChessApp &) = delete;
        ChessApp &operator=(const ChessApp &) = delete;

        bool create(int showCommand);
        int run();

    private:
        // ----------------------------------------------------------------
        // Types
        // ----------------------------------------------------------------

        enum class ButtonId
        {
            NewGame,
            Undo,
            Flip,
            Theme,
            CopyFen,
            LoadFen,
            Opponent,
            ThinkTime,
            Count
        };

        struct Button
        {
            ButtonId id{};
            Gdiplus::RectF rect;
            bool primary{false};
        };

        struct Layout
        {
            Gdiplus::RectF board;
            Gdiplus::RectF topBar;
            Gdiplus::RectF bottomBar;
            Gdiplus::RectF panel;
            Gdiplus::RectF statusCard;
            Gdiplus::RectF movesCard;
            Gdiplus::RectF movesArea;
            Gdiplus::RectF fenCard;
            Gdiplus::RectF fenBox;
            Gdiplus::RectF leftArea;
            int square{0};
        };

        // Positions of animated pieces are stored in board coordinates
        // (file, rank) so that they survive resizing and board flips.
        struct BoardPoint
        {
            float file{0.0f};
            float rank{0.0f};
        };

        enum class AnimationKind
        {
            Slide,
            FadeOut,
            FadeIn
        };

        struct PieceAnimation
        {
            AnimationKind kind{AnimationKind::Slide};
            chess::Piece piece;
            BoardPoint from;
            BoardPoint to;
        };

        struct DragState
        {
            bool pressed{false};
            bool dragging{false};
            bool wasSelected{false};
            chess::Square from{chess::NoSquare};
            POINT press{};
            POINT cursor{};
        };

        struct PendingPromotion
        {
            chess::Square from{chess::NoSquare};
            chess::Square to{chess::NoSquare};
            std::optional<BoardPoint> dropPoint;
        };

        struct MoveRow
        {
            int number{0};
            std::wstring white;
            std::wstring black;
            int whiteIndex{-1};
            int blackIndex{-1};
        };

        // ----------------------------------------------------------------
        // Window plumbing
        // ----------------------------------------------------------------

        static LRESULT CALLBACK windowProc(
            HWND window,
            UINT message,
            WPARAM wParam,
            LPARAM lParam);

        static LRESULT CALLBACK fenEditProc(
            HWND window,
            UINT message,
            WPARAM wParam,
            LPARAM lParam);

        LRESULT handleMessage(
            HWND window,
            UINT message,
            WPARAM wParam,
            LPARAM lParam);

        bool registerWindowClass();
        void applyWindowTheme();
        void createFonts();
        void createFenEdit();
        void loadPieceImages();
        void createWindowIcon();

        // ----------------------------------------------------------------
        // Layout and caches
        // ----------------------------------------------------------------

        int scale(int value) const;
        float scalef(float value) const;

        void updateLayout();
        void ensureBackBuffer(int width, int height);
        void rebuildBoardCache();
        void rebuildPieceCache();
        void invalidateBoard();
        void invalidatePanel();

        int visualColumn(int file) const;
        int visualRow(int rank) const;
        chess::Square squareAt(int x, int y) const;
        Gdiplus::RectF squareRect(chess::Square square) const;
        Gdiplus::PointF toPixels(BoardPoint point) const;
        BoardPoint toBoardPoint(float left, float top) const;
        static BoardPoint squarePoint(chess::Square square);

        // ----------------------------------------------------------------
        // Painting
        // ----------------------------------------------------------------

        void onPaint(HDC deviceContext, const RECT &dirty);

        void drawBackground(Gdiplus::Graphics &g, const RECT &dirty);
        void drawBoard(Gdiplus::Graphics &g);
        void drawHighlights(Gdiplus::Graphics &g);
        void drawLegalMarkers(Gdiplus::Graphics &g);
        void drawPieces(Gdiplus::Graphics &g);
        void drawDraggedPiece(Gdiplus::Graphics &g);
        void drawPromotionChooser(Gdiplus::Graphics &g);
        void drawGameOverOverlay(Gdiplus::Graphics &g);
        bool gameOverOverlayVisible() const;
        void drawPlayerBar(
            Gdiplus::Graphics &g,
            const Gdiplus::RectF &rect,
            chess::Color color);

        void drawPanel(Gdiplus::Graphics &g);
        void drawStatusCard(Gdiplus::Graphics &g);
        void drawMovesCard(Gdiplus::Graphics &g);
        void drawFenCard(Gdiplus::Graphics &g);
        void drawButton(Gdiplus::Graphics &g, const Button &button);

        void drawSprite(
            Gdiplus::Graphics &g,
            const Sprite &sprite,
            float x,
            float y,
            float alpha = 1.0f);

        void drawText(
            Gdiplus::Graphics &g,
            const std::wstring &text,
            const Gdiplus::Font *font,
            Gdiplus::Color color,
            const Gdiplus::RectF &rect,
            Gdiplus::StringAlignment horizontal,
            Gdiplus::StringAlignment vertical =
                Gdiplus::StringAlignmentCenter);

        const Sprite *pieceSprite(chess::Piece piece) const;
        const Sprite *smallPieceSprite(chess::Piece piece) const;

        // ----------------------------------------------------------------
        // Input
        // ----------------------------------------------------------------

        void onMouseDown(int x, int y);
        void onMouseMove(int x, int y);
        void onMouseUp(int x, int y);
        void onMouseWheel(int x, int y, int delta);
        bool onSetCursor();
        void onKeyDown(WPARAM key);

        void cancelInteraction();
        bool handlePromotionClick(int x, int y);
        std::optional<int> promotionChoiceAt(int x, int y) const;
        Gdiplus::RectF promotionRect() const;

        std::optional<ButtonId> buttonAt(int x, int y) const;
        bool isButtonEnabled(ButtonId id) const;
        void activateButton(ButtonId id);

        // ----------------------------------------------------------------
        // Game actions
        // ----------------------------------------------------------------

        bool isInteractive() const;
        bool isOwnPiece(chess::Square square) const;
        std::vector<chess::Move> movesBetween(
            chess::Square from,
            chess::Square to) const;
        bool tryMove(
            chess::Square from,
            chess::Square to,
            std::optional<BoardPoint> dropPoint);
        void playMove(
            const chess::Move &move,
            std::optional<BoardPoint> dropPoint);

        void newGame();
        void undoMove();
        void flipBoard();
        void cycleTheme();
        void copyFen();
        void loadFenFromEdit();

        void onGameChanged();

        // ----------------------------------------------------------------
        // Move navigation (view only; see move_navigator.hpp)
        // ----------------------------------------------------------------

        // Clicking a move in the list or Left / Right / Home / End shows an
        // older position. The live game_ is not changed; new moves on the
        // board are only accepted on the latest position.
        int livePlies() const;
        bool isBrowsing() const;
        const chess::Game &shownGame() const;
        void showNavigation(const chess::Position &before);
        void returnToLatest();
        std::optional<int> moveIndexAt(int x, int y) const;
        void scrollMoveIntoView(int moveIndex);

        // ----------------------------------------------------------------
        // Playing against the basic_search UCI engine
        // ----------------------------------------------------------------

        // The engine plays the side at the top of the board (Black unless
        // the board is flipped). The search runs on a worker thread; the
        // result comes back to the UI thread as kEngineMoveMessage.
        void toggleOpponent();
        void cycleThinkTime();
        bool startEngine(bool withNnue);
        chess::Color engineColor() const;
        bool isEngineTurn() const;
        void maybeStartEngine();
        void cancelEngine();
        void onEngineMove();
        std::string enginePositionCommand() const;

        // ----------------------------------------------------------------
        // Animation
        // ----------------------------------------------------------------

        void startTransition(
            const chess::Position &before,
            const chess::Position &after,
            double durationMs,
            std::optional<chess::Square> dropSquare = std::nullopt,
            std::optional<BoardPoint> dropPoint = std::nullopt);
        void startSnapBack(chess::Square square, BoardPoint dropPoint);
        void finishAnimation();
        double animationProgress() const;
        bool isAnimating() const;
        void onAnimationTick();

        // ----------------------------------------------------------------
        // Text helpers
        // ----------------------------------------------------------------

        std::wstring statusTitle() const;
        std::wstring statusSubtitle() const;
        std::vector<MoveRow> moveRows() const;
        void scrollMovesToEnd();

        static std::wstring toWide(const std::string &text);
        static std::string toUtf8(const std::wstring &text);

        // ----------------------------------------------------------------
        // State
        // ----------------------------------------------------------------

        GdiplusSession gdiplus_;

        HINSTANCE instance_{};
        HWND window_{};
        HWND fenEdit_{};
        WNDPROC fenEditOriginalProc_{};

        HFONT fenFont_{};
        HBRUSH fenBrush_{};
        HICON bigIcon_{};
        HICON smallIcon_{};

        HDC backDc_{};
        HBITMAP backBitmap_{};
        HGDIOBJ backOldBitmap_{};
        int backWidth_{0};
        int backHeight_{0};

        std::unique_ptr<Gdiplus::Font> titleFont_;
        std::unique_ptr<Gdiplus::Font> bodyFont_;
        std::unique_ptr<Gdiplus::Font> bodyBoldFont_;
        std::unique_ptr<Gdiplus::Font> smallFont_;
        std::unique_ptr<Gdiplus::Font> buttonFont_;
        std::unique_ptr<Gdiplus::Font> overlayTitleFont_;
        std::unique_ptr<Gdiplus::Font> coordinateFont_;

        std::array<std::unique_ptr<Gdiplus::Bitmap>, 12> pieceImages_;
        std::array<Sprite, 12> pieceSprites_;
        std::array<Sprite, 12> smallPieceSprites_;
        Sprite boardSprite_;
        int cachedSquareSize_{0};
        int cachedSmallSize_{0};
        bool boardCacheValid_{false};

        Layout layout_;
        std::array<Button, static_cast<int>(ButtonId::Count)> buttons_{};
        Gdiplus::RectF overlayButton_;

        chess::Game game_;
        chess::Square selectedSquare_{chess::NoSquare};
        DragState drag_;
        std::optional<PendingPromotion> promotion_;

        std::vector<PieceAnimation> animations_;
        std::array<bool, 64> hiddenSquares_{};
        std::chrono::steady_clock::time_point animationStart_{};
        double animationDurationMs_{0.0};

        POINT mouse_{-1, -1};
        std::optional<ButtonId> hoveredButton_;
        std::optional<ButtonId> pressedButton_;
        bool overlayButtonHovered_{false};
        bool trackingMouse_{false};

        bool flipped_{false};
        bool gameOverDismissed_{false};
        bool showCopied_{false};
        std::size_t themeIndex_{0};
        float moveScroll_{0.0f};
        double dpiScale_{1.0};

        // Engine opponent state. engineGeneration_ is bumped whenever the
        // game changes under a running search so a stale answer is dropped.
        // The Opponent button cycles Human -> Basic search (piece-square
        // eval) -> NNUE (same engine with nets/nn512_v1.nnue loaded through
        // EvalFile) -> Human. engineNnue_ is only true while vsEngine_ is.
        // engineNotice_ is a short error shown in the status line (for
        // example when the net failed to load); cleared on the next toggle.
        EngineProcess engine_;
        bool vsEngine_{false};
        bool engineNnue_{false};
        std::wstring engineNotice_;
        bool engineThinking_{false};
        // Thinking time per engine move, picked with the Think button. Read
        // when a search starts, so a change applies from the next move.
        int engineMoveTimeMs_{kDefaultThinkTimeMs};
        unsigned engineGeneration_{0};
        std::thread engineThread_;
        std::mutex engineMutex_;
        std::optional<std::string> engineResult_;
        std::optional<SearchInfo> engineResultInfo_;
        unsigned engineResultGeneration_{0};
        // Depth and nodes of the engine's last move, shown in the move list
        // header. Cleared on new game, undo, FEN load and opponent change.
        std::optional<SearchInfo> lastSearch_;
        std::string startFen_;

        // Browsing state. viewGame_ is the live game replayed up to the
        // shown ply and is only meaningful while isBrowsing() is true.
        MoveNavigator nav_;
        chess::Game viewGame_;
    };

} // namespace chess_ui
