#include "chess_app.hpp"

#include "chess/game.hpp"
#include "chess/notation.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <windowsx.h>

namespace chess_ui
{

    namespace
    {

        constexpr wchar_t kWindowClass[] = L"ChessEngineWindow";
        constexpr wchar_t kWindowTitle[] = L"Chess Engine";

        constexpr int ID_NEW_GAME = 1001;
        constexpr int ID_UNDO = 1002;
        constexpr int ID_FLIP = 1003;
        constexpr int ID_COPY_FEN = 1004;
        constexpr int ID_LOAD_FEN = 1005;
        constexpr int ID_FEN_EDIT = 1006;

        constexpr int kBoardX = 28;
        constexpr int kBoardY = 36;
        constexpr int kSquareSize = 64;
        constexpr int kPanelGap = 28;
        constexpr int kPanelWidth = 360;
        constexpr int kRightMargin = 24;
        constexpr int kBottomMargin = 28;

        constexpr int kBaseClientWidth =
            kBoardX + 8 * kSquareSize + kPanelGap + kPanelWidth + kRightMargin;

        constexpr int kBaseClientHeight =
            kBoardY + 8 * kSquareSize + kBottomMargin;

        constexpr COLORREF kBackgroundColour = RGB(244, 244, 244);
        constexpr COLORREF kLightSquareColour = RGB(240, 217, 181);
        constexpr COLORREF kDarkSquareColour = RGB(181, 136, 99);
        constexpr COLORREF kSelectedSquareColour = RGB(246, 246, 105);
        constexpr COLORREF kLastMoveColour = RGB(205, 210, 106);
        constexpr COLORREF kCheckSquareColour = RGB(231, 100, 100);
        constexpr COLORREF kLegalMoveColour = RGB(50, 130, 70);
        constexpr COLORREF kBorderColour = RGB(70, 70, 70);
        constexpr COLORREF kOutlineColour = RGB(35, 35, 35);
        constexpr COLORREF kWhitePieceColour = RGB(250, 250, 250);
        constexpr COLORREF kBlackPieceColour = RGB(25, 25, 25);
        constexpr COLORREF kBlackPieceOutline = RGB(235, 235, 235);

        wchar_t pieceGlyph(chess::PieceType type)
        {
            // The filled (black) chess glyphs are used for both colours. White
            // pieces are drawn with a dark outline and a white fill.
            switch (type)
            {
            case chess::PieceType::King:
                return 0x265A;
            case chess::PieceType::Queen:
                return 0x265B;
            case chess::PieceType::Rook:
                return 0x265C;
            case chess::PieceType::Bishop:
                return 0x265D;
            case chess::PieceType::Knight:
                return 0x265E;
            case chess::PieceType::Pawn:
                return 0x265F;
            default:
                return L'\0';
            }
        }

        std::wstring sideName(chess::Color color)
        {
            return color == chess::Color::White ? L"White" : L"Black";
        }

        bool isTerminal(chess::GameStatus status)
        {
            return status == chess::GameStatus::Checkmate ||
                   status == chess::GameStatus::Stalemate ||
                   status == chess::GameStatus::Draw;
        }

    } // namespace

    ChessApp::ChessApp(HINSTANCE instance)
        : instance_(instance)
    {
        HDC screen = GetDC(nullptr);
        const int dpi = screen != nullptr
                            ? GetDeviceCaps(screen, LOGPIXELSX)
                            : 96;

        if (screen != nullptr)
        {
            ReleaseDC(nullptr, screen);
        }

        dpiScale_ = std::clamp(dpi / 96.0, 0.75, 2.0);

        RECT workArea{};

        if (SystemParametersInfoW(
                SPI_GETWORKAREA,
                0,
                &workArea,
                0))
        {
            const double availableWidth =
                static_cast<double>(workArea.right - workArea.left) * 0.92;
            const double availableHeight =
                static_cast<double>(workArea.bottom - workArea.top) * 0.92;

            dpiScale_ = std::min(
                {dpiScale_,
                 availableWidth / kBaseClientWidth,
                 availableHeight / kBaseClientHeight});

            dpiScale_ = std::max(0.75, dpiScale_);
        }

        backgroundBrush_ = CreateSolidBrush(kBackgroundColour);
        lightSquareBrush_ = CreateSolidBrush(kLightSquareColour);
        darkSquareBrush_ = CreateSolidBrush(kDarkSquareColour);
        selectedSquareBrush_ = CreateSolidBrush(kSelectedSquareColour);
        lastMoveBrush_ = CreateSolidBrush(kLastMoveColour);
        checkSquareBrush_ = CreateSolidBrush(kCheckSquareColour);
        legalMoveBrush_ = CreateSolidBrush(kLegalMoveColour);

        borderPen_ = CreatePen(
            PS_SOLID,
            std::max(1, scale(2)),
            kBorderColour);

        legalMovePen_ = CreatePen(
            PS_SOLID,
            std::max(1, scale(3)),
            kLegalMoveColour);
    }

    ChessApp::~ChessApp()
    {
        destroyResources();
    }

    int ChessApp::scale(int value) const
    {
        return std::max(
            1,
            static_cast<int>(std::lround(value * dpiScale_)));
    }

    bool ChessApp::registerWindowClass()
    {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.style = CS_HREDRAW | CS_VREDRAW;
        windowClass.lpfnWndProc = &ChessApp::windowProc;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hbrBackground = backgroundBrush_;
        windowClass.lpszClassName = kWindowClass;

        if (RegisterClassExW(&windowClass) != 0)
        {
            return true;
        }

        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }

    bool ChessApp::create(int showCommand)
    {
        if (!registerWindowClass())
        {
            return false;
        }

        RECT windowRect{0, 0, clientWidth(), clientHeight()};

        const DWORD style =
            WS_OVERLAPPED |
            WS_CAPTION |
            WS_SYSMENU |
            WS_MINIMIZEBOX |
            WS_CLIPCHILDREN;

        AdjustWindowRectEx(&windowRect, style, FALSE, 0);

        const int width = windowRect.right - windowRect.left;
        const int height = windowRect.bottom - windowRect.top;

        const int x = std::max(
            0,
            (GetSystemMetrics(SM_CXSCREEN) - width) / 2);
        const int y = std::max(
            0,
            (GetSystemMetrics(SM_CYSCREEN) - height) / 2);

        window_ = CreateWindowExW(
            0,
            kWindowClass,
            kWindowTitle,
            style,
            x,
            y,
            width,
            height,
            nullptr,
            nullptr,
            instance_,
            this);

        if (window_ == nullptr)
        {
            return false;
        }

        ShowWindow(window_, showCommand);
        UpdateWindow(window_);

        return true;
    }

    int ChessApp::run()
    {
        MSG message{};

        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            if (IsDialogMessageW(window_, &message) == 0)
            {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }

        return static_cast<int>(message.wParam);
    }

    LRESULT CALLBACK ChessApp::windowProc(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        ChessApp *app = reinterpret_cast<ChessApp *>(
            GetWindowLongPtrW(window, GWLP_USERDATA));

        if (message == WM_NCCREATE)
        {
            const CREATESTRUCTW *create =
                reinterpret_cast<const CREATESTRUCTW *>(lParam);

            app = static_cast<ChessApp *>(create->lpCreateParams);

            SetWindowLongPtrW(
                window,
                GWLP_USERDATA,
                reinterpret_cast<LONG_PTR>(app));
        }

        if (app != nullptr)
        {
            return app->handleMessage(window, message, wParam, lParam);
        }

        return DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT ChessApp::handleMessage(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        switch (message)
        {
        case WM_CREATE:
            window_ = window;
            createFonts();
            createControls();
            refresh();
            return 0;

        case WM_PAINT:
        {
            PAINTSTRUCT paint{};
            HDC deviceContext = BeginPaint(window, &paint);
            onPaint(deviceContext);
            EndPaint(window, &paint);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLORSTATIC:
        {
            HDC deviceContext = reinterpret_cast<HDC>(wParam);
            SetBkMode(deviceContext, TRANSPARENT);
            return reinterpret_cast<LRESULT>(backgroundBrush_);
        }

        case WM_LBUTTONDOWN:
            onLeftButtonDown(
                GET_X_LPARAM(lParam),
                GET_Y_LPARAM(lParam));
            return 0;

        case WM_COMMAND:
            onCommand(LOWORD(wParam));
            return 0;

        case WM_KEYDOWN:
        {
            const bool controlDown =
                (GetKeyState(VK_CONTROL) & 0x8000) != 0;

            if (controlDown && wParam == 'Z')
            {
                undoMove();
            }
            else if (controlDown && wParam == 'N')
            {
                newGame();
            }
            else if (wParam == VK_ESCAPE)
            {
                selectedSquare_ = chess::NoSquare;
                InvalidateRect(window_, nullptr, FALSE);
            }

            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(window, message, wParam, lParam);
        }
    }

    void ChessApp::createFonts()
    {
        auto makeFont = [this](
                            int height,
                            int weight,
                            const wchar_t *face)
        {
            return CreateFontW(
                -scale(height),
                0,
                0,
                0,
                weight,
                FALSE,
                FALSE,
                FALSE,
                DEFAULT_CHARSET,
                OUT_TT_PRECIS,
                CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY,
                DEFAULT_PITCH | FF_DONTCARE,
                face);
        };

        pieceFont_ = makeFont(48, FW_NORMAL, L"Segoe UI Symbol");
        uiFont_ = makeFont(15, FW_NORMAL, L"Segoe UI");
        statusFont_ = makeFont(16, FW_SEMIBOLD, L"Segoe UI");
        smallFont_ = makeFont(13, FW_NORMAL, L"Segoe UI");
        monoFont_ = makeFont(13, FW_NORMAL, L"Consolas");
    }

    HWND ChessApp::createControl(
        const wchar_t *className,
        const wchar_t *text,
        DWORD style,
        DWORD extendedStyle,
        int x,
        int y,
        int width,
        int height,
        int id,
        HFONT font)
    {
        HWND control = CreateWindowExW(
            extendedStyle,
            className,
            text,
            WS_CHILD | WS_VISIBLE | style,
            x,
            y,
            width,
            height,
            window_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            instance_,
            nullptr);

        if (control != nullptr && font != nullptr)
        {
            SendMessageW(
                control,
                WM_SETFONT,
                reinterpret_cast<WPARAM>(font),
                TRUE);
        }

        return control;
    }

    void ChessApp::createControls()
    {
        const int px = panelX();
        const int pw = panelWidth();
        const int gap = scale(8);
        const int buttonWidth = (pw - gap) / 2;
        const int buttonHeight = scale(30);

        statusLabel_ = createControl(
            L"STATIC",
            L"",
            SS_LEFT | SS_NOPREFIX,
            0,
            px,
            boardY(),
            pw,
            scale(48),
            0,
            statusFont_);

        newButton_ = createControl(
            L"BUTTON",
            L"New Game",
            BS_PUSHBUTTON | WS_TABSTOP,
            0,
            px,
            scale(92),
            buttonWidth,
            buttonHeight,
            ID_NEW_GAME,
            uiFont_);

        undoButton_ = createControl(
            L"BUTTON",
            L"Undo",
            BS_PUSHBUTTON | WS_TABSTOP,
            0,
            px + buttonWidth + gap,
            scale(92),
            buttonWidth,
            buttonHeight,
            ID_UNDO,
            uiFont_);

        flipButton_ = createControl(
            L"BUTTON",
            L"Flip Board",
            BS_PUSHBUTTON | WS_TABSTOP,
            0,
            px,
            scale(130),
            buttonWidth,
            buttonHeight,
            ID_FLIP,
            uiFont_);

        copyFenButton_ = createControl(
            L"BUTTON",
            L"Copy FEN",
            BS_PUSHBUTTON | WS_TABSTOP,
            0,
            px + buttonWidth + gap,
            scale(130),
            buttonWidth,
            buttonHeight,
            ID_COPY_FEN,
            uiFont_);

        fenLabel_ = createControl(
            L"STATIC",
            L"Position (FEN)",
            SS_LEFT | SS_NOPREFIX,
            0,
            px,
            scale(172),
            pw,
            scale(18),
            0,
            uiFont_);

        fenEdit_ = createControl(
            L"EDIT",
            L"",
            ES_MULTILINE | ES_AUTOVSCROLL | WS_TABSTOP,
            WS_EX_CLIENTEDGE,
            px,
            scale(192),
            pw,
            scale(40),
            ID_FEN_EDIT,
            monoFont_);

        loadFenButton_ = createControl(
            L"BUTTON",
            L"Load FEN",
            BS_PUSHBUTTON | WS_TABSTOP,
            0,
            px,
            scale(240),
            pw,
            buttonHeight,
            ID_LOAD_FEN,
            uiFont_);

        movesLabel_ = createControl(
            L"STATIC",
            L"Move history",
            SS_LEFT | SS_NOPREFIX,
            0,
            px,
            scale(282),
            pw,
            scale(18),
            0,
            uiFont_);

        moveList_ = createControl(
            L"EDIT",
            L"",
            ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY |
                WS_VSCROLL | WS_TABSTOP,
            WS_EX_CLIENTEDGE,
            px,
            scale(302),
            pw,
            clientHeight() - scale(302) - scale(28),
            0,
            monoFont_);

        if (fenEdit_ != nullptr)
        {
            SendMessageW(fenEdit_, EM_SETLIMITTEXT, 512, 0);
        }
    }

    void ChessApp::destroyResources()
    {
        auto deleteFont = [](HFONT &font)
        {
            if (font != nullptr)
            {
                DeleteObject(font);
                font = nullptr;
            }
        };

        auto deleteBrush = [](HBRUSH &brush)
        {
            if (brush != nullptr)
            {
                DeleteObject(brush);
                brush = nullptr;
            }
        };

        auto deletePen = [](HPEN &pen)
        {
            if (pen != nullptr)
            {
                DeleteObject(pen);
                pen = nullptr;
            }
        };

        deleteFont(uiFont_);
        deleteFont(statusFont_);
        deleteFont(pieceFont_);
        deleteFont(smallFont_);
        deleteFont(monoFont_);

        deleteBrush(backgroundBrush_);
        deleteBrush(lightSquareBrush_);
        deleteBrush(darkSquareBrush_);
        deleteBrush(selectedSquareBrush_);
        deleteBrush(lastMoveBrush_);
        deleteBrush(checkSquareBrush_);
        deleteBrush(legalMoveBrush_);

        deletePen(borderPen_);
        deletePen(legalMovePen_);
    }

    int ChessApp::boardX() const
    {
        return scale(kBoardX);
    }

    int ChessApp::boardY() const
    {
        return scale(kBoardY);
    }

    int ChessApp::squareSize() const
    {
        return scale(kSquareSize);
    }

    int ChessApp::boardPixels() const
    {
        return squareSize() * 8;
    }

    int ChessApp::panelX() const
    {
        return boardX() + boardPixels() + scale(kPanelGap);
    }

    int ChessApp::panelWidth() const
    {
        return scale(kPanelWidth);
    }

    int ChessApp::clientWidth() const
    {
        return panelX() + panelWidth() + scale(kRightMargin);
    }

    int ChessApp::clientHeight() const
    {
        return boardY() + boardPixels() + scale(kBottomMargin);
    }

    int ChessApp::visualColumn(chess::Square square) const
    {
        return flipped_
                   ? 7 - static_cast<int>(chess::fileOf(square))
                   : static_cast<int>(chess::fileOf(square));
    }

    int ChessApp::visualRow(chess::Square square) const
    {
        return flipped_
                   ? static_cast<int>(chess::rankOf(square))
                   : 7 - static_cast<int>(chess::rankOf(square));
    }

    chess::Square ChessApp::squareAt(int x, int y) const
    {
        const int size = squareSize();
        const int left = boardX();
        const int top = boardY();

        if (x < left || y < top ||
            x >= left + boardPixels() ||
            y >= top + boardPixels())
        {
            return chess::NoSquare;
        }

        const int column = (x - left) / size;
        const int row = (y - top) / size;

        const int file = flipped_ ? 7 - column : column;
        const int rank = flipped_ ? row : 7 - row;

        return chess::makeSquare(
            static_cast<std::uint8_t>(file),
            static_cast<std::uint8_t>(rank));
    }

    RECT ChessApp::squareRect(chess::Square square) const
    {
        const int size = squareSize();
        const int left = boardX() + visualColumn(square) * size;
        const int top = boardY() + visualRow(square) * size;

        RECT rect{left, top, left + size, top + size};
        return rect;
    }

    void ChessApp::onPaint(HDC deviceContext)
    {
        RECT client{};
        GetClientRect(window_, &client);

        if (client.right <= 0 || client.bottom <= 0)
        {
            return;
        }

        HDC memoryContext = CreateCompatibleDC(deviceContext);
        HBITMAP bitmap = CreateCompatibleBitmap(
            deviceContext,
            client.right,
            client.bottom);

        if (memoryContext == nullptr || bitmap == nullptr)
        {
            if (bitmap != nullptr)
            {
                DeleteObject(bitmap);
            }

            if (memoryContext != nullptr)
            {
                DeleteDC(memoryContext);
            }

            return;
        }

        HGDIOBJ oldBitmap = SelectObject(memoryContext, bitmap);

        FillRect(memoryContext, &client, backgroundBrush_);
        drawBoard(memoryContext);

        BitBlt(
            deviceContext,
            0,
            0,
            client.right,
            client.bottom,
            memoryContext,
            0,
            0,
            SRCCOPY);

        SelectObject(memoryContext, oldBitmap);
        DeleteObject(bitmap);
        DeleteDC(memoryContext);
    }

    void ChessApp::drawBoard(HDC hdc)
    {
        for (int row = 0; row < 8; ++row)
        {
            for (int column = 0; column < 8; ++column)
            {
                const int file = flipped_ ? 7 - column : column;
                const int rank = flipped_ ? row : 7 - row;

                const chess::Square square = chess::makeSquare(
                    static_cast<std::uint8_t>(file),
                    static_cast<std::uint8_t>(rank));

                RECT rect = squareRect(square);

                const bool dark = (file + rank) % 2 == 0;

                FillRect(
                    hdc,
                    &rect,
                    dark ? darkSquareBrush_ : lightSquareBrush_);
            }
        }

        drawHighlights(hdc);
        drawPieces(hdc);
        drawLegalMarkers(hdc);

        HGDIOBJ oldPen = SelectObject(hdc, borderPen_);
        HGDIOBJ oldBrush = SelectObject(
            hdc,
            GetStockObject(NULL_BRUSH));

        Rectangle(
            hdc,
            boardX(),
            boardY(),
            boardX() + boardPixels() + 1,
            boardY() + boardPixels() + 1);

        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);

        drawCoordinates(hdc);
    }

    void ChessApp::drawHighlights(HDC hdc)
    {
        auto fillSquare = [this, hdc](
                              chess::Square square,
                              HBRUSH brush)
        {
            RECT rect = squareRect(square);
            FillRect(hdc, &rect, brush);
        };

        if (const std::optional<chess::Move> last = game_.lastMove())
        {
            fillSquare(last->from, lastMoveBrush_);
            fillSquare(last->to, lastMoveBrush_);
        }

        if (game_.isInCheck())
        {
            chess::Square kingSquare = chess::NoSquare;

            for (chess::Square square = 0; square < 64; ++square)
            {
                const chess::Piece piece =
                    game_.position().pieceAt(square);

                if (piece.type == chess::PieceType::King &&
                    piece.color == game_.sideToMove())
                {
                    kingSquare = square;
                    break;
                }
            }

            if (chess::isValidSquare(kingSquare))
            {
                fillSquare(kingSquare, checkSquareBrush_);
            }
        }

        if (chess::isValidSquare(selectedSquare_))
        {
            fillSquare(selectedSquare_, selectedSquareBrush_);
        }
    }

    void ChessApp::drawPieces(HDC hdc)
    {
        HGDIOBJ oldFont = SelectObject(hdc, pieceFont_);
        const int oldBackgroundMode = SetBkMode(hdc, TRANSPARENT);

        const int outline = std::max(1, scale(1));

        for (chess::Square square = 0; square < 64; ++square)
        {
            const chess::Piece piece =
                game_.position().pieceAt(square);

            if (piece.isEmpty())
            {
                continue;
            }

            const wchar_t glyph = pieceGlyph(piece.type);

            if (glyph == L'\0')
            {
                continue;
            }

            const RECT base = squareRect(square);

            auto drawAt = [&](int dx, int dy)
            {
                RECT rect = base;
                OffsetRect(&rect, dx, dy);

                DrawTextW(
                    hdc,
                    &glyph,
                    1,
                    &rect,
                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            };

            const COLORREF outlineColour =
                piece.color == chess::Color::White
                    ? kOutlineColour
                    : kBlackPieceOutline;

            SetTextColor(hdc, outlineColour);

            for (int dx = -outline; dx <= outline; dx += outline)
            {
                for (int dy = -outline; dy <= outline; dy += outline)
                {
                    if (dx != 0 || dy != 0)
                    {
                        drawAt(dx, dy);
                    }
                }
            }

            SetTextColor(
                hdc,
                piece.color == chess::Color::White
                    ? kWhitePieceColour
                    : kBlackPieceColour);

            drawAt(0, 0);
        }

        SetBkMode(hdc, oldBackgroundMode);
        SelectObject(hdc, oldFont);
    }

    void ChessApp::drawLegalMarkers(HDC hdc)
    {
        if (!chess::isValidSquare(selectedSquare_))
        {
            return;
        }

        if (isTerminal(game_.status()))
        {
            return;
        }

        bool targets[64]{};
        bool captures[64]{};

        for (const chess::Move &move : game_.legalMoves())
        {
            if (move.from != selectedSquare_)
            {
                continue;
            }

            targets[move.to] = true;

            if (!game_.position().pieceAt(move.to).isEmpty() ||
                move.type == chess::MoveType::EnPassant)
            {
                captures[move.to] = true;
            }
        }

        HGDIOBJ oldBrush = SelectObject(hdc, legalMoveBrush_);
        HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(NULL_PEN));

        for (chess::Square square = 0; square < 64; ++square)
        {
            if (!targets[square])
            {
                continue;
            }

            const RECT rect = squareRect(square);
            const int centerX = (rect.left + rect.right) / 2;
            const int centerY = (rect.top + rect.bottom) / 2;

            if (captures[square])
            {
                const int radius = squareSize() / 2 - scale(6);

                SelectObject(hdc, GetStockObject(NULL_BRUSH));
                SelectObject(hdc, legalMovePen_);

                Ellipse(
                    hdc,
                    centerX - radius,
                    centerY - radius,
                    centerX + radius,
                    centerY + radius);
            }
            else
            {
                const int radius = scale(7);

                SelectObject(hdc, legalMoveBrush_);
                SelectObject(hdc, GetStockObject(NULL_PEN));

                Ellipse(
                    hdc,
                    centerX - radius,
                    centerY - radius,
                    centerX + radius,
                    centerY + radius);
            }
        }

        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBrush);
    }

    void ChessApp::drawCoordinates(HDC hdc)
    {
        HGDIOBJ oldFont = SelectObject(hdc, smallFont_);
        const int oldBackgroundMode = SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(90, 90, 90));

        for (int index = 0; index < 8; ++index)
        {
            const wchar_t file = static_cast<wchar_t>(
                flipped_ ? L'h' - index : L'a' + index);
            const wchar_t rank = static_cast<wchar_t>(
                flipped_ ? L'1' + index : L'8' - index);

            RECT rankRect{
                scale(2),
                boardY() + index * squareSize(),
                boardX() - scale(4),
                boardY() + (index + 1) * squareSize()};

            DrawTextW(
                hdc,
                &rank,
                1,
                &rankRect,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

            RECT fileRect{
                boardX() + index * squareSize(),
                boardY() + boardPixels() + scale(2),
                boardX() + (index + 1) * squareSize(),
                boardY() + boardPixels() + scale(20)};

            DrawTextW(
                hdc,
                &file,
                1,
                &fileRect,
                DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        }

        SetBkMode(hdc, oldBackgroundMode);
        SelectObject(hdc, oldFont);
    }

    void ChessApp::onLeftButtonDown(int x, int y)
    {
        if (isTerminal(game_.status()))
        {
            return;
        }

        const chess::Square square = squareAt(x, y);

        if (!chess::isValidSquare(square))
        {
            selectedSquare_ = chess::NoSquare;
            InvalidateRect(window_, nullptr, FALSE);
            return;
        }

        handleSquareClick(square);
    }

    void ChessApp::handleSquareClick(chess::Square square)
    {
        const chess::Piece clicked =
            game_.position().pieceAt(square);

        if (chess::isValidSquare(selectedSquare_))
        {
            if (square == selectedSquare_)
            {
                selectedSquare_ = chess::NoSquare;
                InvalidateRect(window_, nullptr, FALSE);
                return;
            }

            std::vector<chess::Move> candidates;

            for (const chess::Move &move : game_.legalMoves())
            {
                if (move.from == selectedSquare_ && move.to == square)
                {
                    candidates.push_back(move);
                }
            }

            if (!candidates.empty())
            {
                if (candidates.size() == 1)
                {
                    playMove(candidates.front());
                    return;
                }

                const int choice = choosePromotionPiece();

                if (choice == 0)
                {
                    return;
                }

                chess::PieceType promotion = chess::PieceType::Queen;

                switch (choice)
                {
                case 2:
                    promotion = chess::PieceType::Rook;
                    break;
                case 3:
                    promotion = chess::PieceType::Bishop;
                    break;
                case 4:
                    promotion = chess::PieceType::Knight;
                    break;
                default:
                    promotion = chess::PieceType::Queen;
                    break;
                }

                for (const chess::Move &move : candidates)
                {
                    if (move.promotion == promotion)
                    {
                        playMove(move);
                        return;
                    }
                }

                return;
            }

            if (!clicked.isEmpty() &&
                clicked.color == game_.sideToMove())
            {
                selectedSquare_ = square;
                InvalidateRect(window_, nullptr, FALSE);
                return;
            }

            selectedSquare_ = chess::NoSquare;
            InvalidateRect(window_, nullptr, FALSE);
            return;
        }

        if (!clicked.isEmpty() &&
            clicked.color == game_.sideToMove())
        {
            selectedSquare_ = square;
            InvalidateRect(window_, nullptr, FALSE);
        }
    }

    int ChessApp::choosePromotionPiece()
    {
        HMENU menu = CreatePopupMenu();

        if (menu == nullptr)
        {
            return 0;
        }

        AppendMenuW(menu, MF_STRING, 1, L"Queen");
        AppendMenuW(menu, MF_STRING, 2, L"Rook");
        AppendMenuW(menu, MF_STRING, 3, L"Bishop");
        AppendMenuW(menu, MF_STRING, 4, L"Knight");

        POINT cursor{};
        GetCursorPos(&cursor);

        SetForegroundWindow(window_);

        const int command = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_NONOTIFY |
                TPM_LEFTALIGN | TPM_TOPALIGN,
            cursor.x,
            cursor.y,
            0,
            window_,
            nullptr);

        DestroyMenu(menu);
        PostMessageW(window_, WM_NULL, 0, 0);

        return command;
    }

    void ChessApp::playMove(const chess::Move &move)
    {
        if (!game_.makeMove(move))
        {
            return;
        }

        selectedSquare_ = chess::NoSquare;
        refresh();
        announceGameOver();
    }

    void ChessApp::onCommand(int id)
    {
        switch (id)
        {
        case ID_NEW_GAME:
            newGame();
            break;

        case ID_UNDO:
            undoMove();
            break;

        case ID_FLIP:
            flipBoard();
            break;

        case ID_COPY_FEN:
            copyFen();
            break;

        case ID_LOAD_FEN:
            loadFenFromEdit();
            break;

        default:
            break;
        }
    }

    void ChessApp::newGame()
    {
        game_.reset();
        selectedSquare_ = chess::NoSquare;
        announcedGameOver_ = false;
        refresh();
    }

    void ChessApp::undoMove()
    {
        if (!game_.undo())
        {
            return;
        }

        selectedSquare_ = chess::NoSquare;
        announcedGameOver_ = false;
        refresh();
    }

    void ChessApp::flipBoard()
    {
        flipped_ = !flipped_;
        selectedSquare_ = chess::NoSquare;
        InvalidateRect(window_, nullptr, FALSE);
    }

    void ChessApp::copyFen()
    {
        if (window_ == nullptr || !OpenClipboard(window_))
        {
            return;
        }

        EmptyClipboard();

        const std::wstring text = toWide(game_.getFEN());
        const SIZE_T bytes =
            (text.size() + 1) * sizeof(wchar_t);

        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);

        if (memory != nullptr)
        {
            void *data = GlobalLock(memory);

            if (data != nullptr)
            {
                std::memcpy(data, text.c_str(), bytes);
                GlobalUnlock(memory);

                if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr)
                {
                    GlobalFree(memory);
                }
            }
            else
            {
                GlobalFree(memory);
            }
        }

        CloseClipboard();
    }

    void ChessApp::loadFenFromEdit()
    {
        if (fenEdit_ == nullptr)
        {
            return;
        }

        const int length = GetWindowTextLengthW(fenEdit_);

        std::wstring text(
            static_cast<std::size_t>(length) + 1,
            L'\0');

        const int copied = GetWindowTextW(
            fenEdit_,
            text.data(),
            length + 1);

        text.resize(static_cast<std::size_t>(std::max(0, copied)));

        if (text.empty())
        {
            return;
        }

        try
        {
            game_.loadFEN(toUtf8(text));
            selectedSquare_ = chess::NoSquare;
            announcedGameOver_ = false;
            refresh();
        }
        catch (const std::exception &error)
        {
            MessageBoxW(
                window_,
                toWide(error.what()).c_str(),
                L"Invalid FEN",
                MB_OK | MB_ICONERROR);
        }
    }

    void ChessApp::refresh()
    {
        updateStatusText();
        updateMoveList();
        updateFenText();

        if (undoButton_ != nullptr)
        {
            EnableWindow(
                undoButton_,
                game_.canUndo() ? TRUE : FALSE);
        }

        if (window_ != nullptr)
        {
            InvalidateRect(window_, nullptr, FALSE);
        }
    }

    std::wstring ChessApp::statusText() const
    {
        const chess::GameStatus status = game_.status();
        const std::wstring side = sideName(game_.sideToMove());

        switch (status)
        {
        case chess::GameStatus::Ongoing:
            return side + L" to move";

        case chess::GameStatus::Check:
            return side + L" to move - in check";

        case chess::GameStatus::Checkmate:
            return game_.result() == chess::GameResult::WhiteWin
                       ? L"Checkmate - White wins"
                       : L"Checkmate - Black wins";

        case chess::GameStatus::Stalemate:
            return L"Stalemate - draw";

        case chess::GameStatus::Draw:
            switch (game_.drawReason())
            {
            case chess::DrawReason::FiftyMove:
                return L"Draw - fifty-move rule";

            case chess::DrawReason::ThreefoldRepetition:
                return L"Draw - threefold repetition";

            case chess::DrawReason::InsufficientMaterial:
                return L"Draw - insufficient material";

            default:
                return L"Draw";
            }
        }

        return L"";
    }

    void ChessApp::updateStatusText()
    {
        if (statusLabel_ == nullptr)
        {
            return;
        }

        const std::wstring text = statusText();
        SetWindowTextW(statusLabel_, text.c_str());

        if (window_ != nullptr)
        {
            std::wstring title = kWindowTitle;
            title += L" - ";
            title += text;
            SetWindowTextW(window_, title.c_str());
        }
    }

    std::wstring ChessApp::moveListText() const
    {
        std::wstring text;
        bool lineOpen = false;
        chess::Color lastColour = chess::Color::White;

        for (const chess::MoveRecord &record : game_.history())
        {
            const std::wstring san = toWide(record.san);

            if (record.color == chess::Color::White)
            {
                if (lineOpen)
                {
                    text += L'\n';
                }

                text += std::to_wstring(record.moveNumber);
                text += L". ";
                text += san;
                lineOpen = true;
            }
            else
            {
                if (lineOpen &&
                    lastColour == chess::Color::White)
                {
                    text += L' ';
                    text += san;
                }
                else
                {
                    if (lineOpen)
                    {
                        text += L'\n';
                    }

                    text += std::to_wstring(record.moveNumber);
                    text += L"... ";
                    text += san;
                    lineOpen = true;
                }
            }

            lastColour = record.color;
        }

        return text;
    }

    void ChessApp::updateMoveList()
    {
        if (moveList_ == nullptr)
        {
            return;
        }

        const std::wstring text = moveListText();
        SetWindowTextW(moveList_, text.c_str());

        const LRESULT end =
            static_cast<LRESULT>(text.size());

        SendMessageW(
            moveList_,
            EM_SETSEL,
            static_cast<WPARAM>(end),
            static_cast<LPARAM>(end));

        SendMessageW(moveList_, EM_SCROLLCARET, 0, 0);
    }

    void ChessApp::updateFenText()
    {
        if (fenEdit_ == nullptr || GetFocus() == fenEdit_)
        {
            return;
        }

        const std::wstring fen = toWide(game_.getFEN());
        SetWindowTextW(fenEdit_, fen.c_str());
    }

    void ChessApp::announceGameOver()
    {
        if (announcedGameOver_)
        {
            return;
        }

        const chess::GameStatus status = game_.status();

        if (isTerminal(status))
        {
            announcedGameOver_ = true;

            MessageBoxW(
                window_,
                statusText().c_str(),
                L"Game over",
                MB_OK | MB_ICONINFORMATION);
        }
    }

    std::wstring ChessApp::toWide(const std::string &text)
    {
        if (text.empty())
        {
            return std::wstring();
        }

        const int needed = MultiByteToWideChar(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0);

        if (needed <= 0)
        {
            return std::wstring();
        }

        std::wstring result(
            static_cast<std::size_t>(needed),
            L'\0');

        MultiByteToWideChar(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            result.data(),
            needed);

        return result;
    }

    std::string ChessApp::toUtf8(const std::wstring &text)
    {
        if (text.empty())
        {
            return std::string();
        }

        const int needed = WideCharToMultiByte(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            nullptr,
            0,
            nullptr,
            nullptr);

        if (needed <= 0)
        {
            return std::string();
        }

        std::string result(
            static_cast<std::size_t>(needed),
            '\0');

        WideCharToMultiByte(
            CP_UTF8,
            0,
            text.data(),
            static_cast<int>(text.size()),
            result.data(),
            needed,
            nullptr,
            nullptr);

        return result;
    }

} // namespace chess_ui
