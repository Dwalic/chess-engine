#pragma once

#include "chess/game.hpp"

#include <windows.h>

#include <string>

namespace chess_ui
{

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
        static LRESULT CALLBACK windowProc(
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

        void createFonts();
        void createControls();
        void destroyResources();

        void onPaint(HDC hdc);
        void onLeftButtonDown(int x, int y);
        void onCommand(int id);

        void newGame();
        void undoMove();
        void flipBoard();
        void copyFen();
        void loadFenFromEdit();
        void playMove(const chess::Move &move);

        void handleSquareClick(chess::Square square);
        int choosePromotionPiece();

        void refresh();
        void updateStatusText();
        void updateMoveList();
        void updateFenText();
        void announceGameOver();

        int scale(int value) const;

        int boardX() const;
        int boardY() const;
        int squareSize() const;
        int boardPixels() const;
        int panelX() const;
        int panelWidth() const;
        int clientWidth() const;
        int clientHeight() const;

        int visualColumn(chess::Square square) const;
        int visualRow(chess::Square square) const;
        chess::Square squareAt(int x, int y) const;
        RECT squareRect(chess::Square square) const;

        void drawBoard(HDC hdc);
        void drawHighlights(HDC hdc);
        void drawPieces(HDC hdc);
        void drawLegalMarkers(HDC hdc);
        void drawCoordinates(HDC hdc);

        HWND createControl(
            const wchar_t *className,
            const wchar_t *text,
            DWORD style,
            DWORD extendedStyle,
            int x,
            int y,
            int width,
            int height,
            int id,
            HFONT font);

        std::wstring statusText() const;
        std::wstring moveListText() const;

        static std::wstring toWide(const std::string &text);
        static std::string toUtf8(const std::wstring &text);

        HINSTANCE instance_{};

        HWND window_{};
        HWND statusLabel_{};
        HWND newButton_{};
        HWND undoButton_{};
        HWND flipButton_{};
        HWND copyFenButton_{};
        HWND loadFenButton_{};
        HWND fenEdit_{};
        HWND moveList_{};
        HWND fenLabel_{};
        HWND movesLabel_{};

        HFONT uiFont_{};
        HFONT statusFont_{};
        HFONT pieceFont_{};
        HFONT smallFont_{};
        HFONT monoFont_{};

        HBRUSH backgroundBrush_{};
        HBRUSH lightSquareBrush_{};
        HBRUSH darkSquareBrush_{};
        HBRUSH selectedSquareBrush_{};
        HBRUSH lastMoveBrush_{};
        HBRUSH checkSquareBrush_{};
        HBRUSH legalMoveBrush_{};
        HPEN borderPen_{};
        HPEN legalMovePen_{};

        chess::Game game_;
        chess::Square selectedSquare_{chess::NoSquare};
        bool flipped_{false};
        bool announcedGameOver_{false};
        double dpiScale_{1.0};
    };

} // namespace chess_ui
