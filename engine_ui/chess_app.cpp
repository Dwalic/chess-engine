#include "chess_app.hpp"

#include "resource.h"

#include "chess/game.hpp"
#include "chess/notation.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dwmapi.h>
#include <shlwapi.h>
#include <windowsx.h>

namespace chess_ui
{

    namespace
    {

        using Gdiplus::Color;
        using Gdiplus::RectF;

        constexpr wchar_t kWindowClass[] = L"ChessEngineWindow";
        constexpr wchar_t kWindowTitle[] = L"Chess Engine";

        constexpr UINT_PTR kAnimationTimer = 1;
        constexpr UINT_PTR kCopiedTimer = 2;
        constexpr int kFenEditId = 1006;

        // Posted by the engine worker thread when a search has finished.
        constexpr UINT kEngineMoveMessage = WM_APP + 1;

        // Posted by the move classifier thread when a human move has been
        // classified.
        constexpr UINT kClassifyDoneMessage = WM_APP + 2;

        // chess.com game review colours for the classification badges.
        Color classColour(search::MoveClass cls)
        {
            switch (cls)
            {
            case search::MoveClass::Brilliant:
                return Color(255, 38, 194, 163); // teal
            case search::MoveClass::Best:
                return Color(255, 129, 182, 76); // green
            case search::MoveClass::Excellent:
                return Color(255, 150, 188, 75); // light green
            case search::MoveClass::Good:
                return Color(255, 150, 175, 139); // grey green
            case search::MoveClass::Inaccuracy:
                return Color(255, 247, 198, 49); // yellow
            case search::MoveClass::Mistake:
                return Color(255, 255, 164, 89); // orange
            case search::MoveClass::Blunder:
                return Color(255, 250, 65, 45); // red
            case search::MoveClass::Book:
                return Color(255, 168, 136, 101); // book brown
            }

            return Color(255, 128, 128, 128);
        }

        // Text glyph of a badge; Best (star), Good (tick) and Book (open
        // book) are drawn as shapes and have none.
        const wchar_t *classGlyph(search::MoveClass cls)
        {
            switch (cls)
            {
            case search::MoveClass::Brilliant:
                return L"!!";
            case search::MoveClass::Excellent:
                return L"!";
            case search::MoveClass::Inaccuracy:
                return L"?!";
            case search::MoveClass::Mistake:
                return L"?";
            case search::MoveClass::Blunder:
                return L"??";
            default:
                return L"";
            }
        }

        constexpr double kMoveDurationMs = 170.0;
        constexpr double kDropDurationMs = 110.0;
        constexpr double kSnapBackDurationMs = 150.0;
        constexpr double kResetDurationMs = 330.0;

        // Layout metrics at 96 DPI.
        constexpr float kMargin = 20.0f;
        constexpr float kBarHeight = 40.0f;
        constexpr float kBarGap = 8.0f;
        constexpr float kPanelGap = 24.0f;
        constexpr float kPanelWidth = 340.0f;
        constexpr float kCardGap = 12.0f;
        constexpr float kStatusHeight = 76.0f;
        constexpr float kButtonHeight = 40.0f;
        constexpr float kFenCardHeight = 132.0f;
        constexpr float kMovesHeaderHeight = 44.0f;
        constexpr float kMoveRowHeight = 30.0f;
        // Opening name strip under the moves header.
        constexpr float kOpeningStripHeight = 30.0f;
        constexpr float kMinSquare = 40.0f;
        constexpr float kMinPanelHeight = 560.0f;

        // Dark interface palette.
        const Color kBackground(255, 48, 46, 43);
        const Color kCard(255, 38, 37, 34);
        const Color kCardAlt(255, 44, 43, 40);
        const Color kDivider(255, 60, 58, 55);
        const Color kTextPrimary(255, 255, 255, 255);
        const Color kTextSecondary(255, 170, 169, 165);
        const Color kTextMuted(255, 120, 118, 114);
        const Color kButton(255, 64, 62, 59);
        const Color kButtonHover(255, 80, 78, 75);
        const Color kButtonShadow(255, 33, 32, 30);
        const Color kPrimary(255, 129, 182, 76);
        const Color kPrimaryHover(255, 150, 200, 96);
        const Color kPrimaryShadow(255, 69, 117, 60);
        const Color kDanger(255, 236, 104, 98);
        const Color kInput(255, 30, 29, 27);
        const Color kInputBorder(255, 70, 68, 65);
        const Color kAvatar(255, 70, 68, 65);
        const Color kSelectionPill(255, 78, 76, 72);

        // Board overlays.
        const Color kHighlight(128, 255, 255, 51);
        const Color kMoveHint(38, 0, 0, 0);
        const Color kHoverOutline(175, 255, 255, 255);

        constexpr COLORREF kInputColourRef = RGB(30, 29, 27);
        constexpr COLORREF kInputTextRef = RGB(228, 228, 228);
        constexpr COLORREF kCaptionRef = RGB(48, 46, 43);
        constexpr COLORREF kCaptionTextRef = RGB(230, 230, 230);

        struct ThemeDef
        {
            const wchar_t *name;
            Color light;
            Color dark;
        };

        const ThemeDef kThemes[] = {
            {L"Green", Color(255, 235, 236, 208), Color(255, 115, 149, 82)},
            {L"Brown", Color(255, 240, 217, 181), Color(255, 181, 136, 99)},
            {L"Blue", Color(255, 222, 227, 230), Color(255, 140, 162, 173)},
        };

        constexpr std::size_t kThemeCount = sizeof(kThemes) / sizeof(kThemes[0]);

        constexpr chess::PieceType kPromotionChoices[] = {
            chess::PieceType::Queen,
            chess::PieceType::Knight,
            chess::PieceType::Rook,
            chess::PieceType::Bishop,
        };

        int pieceIndex(chess::Piece piece)
        {
            return (piece.color == chess::Color::Black ? 6 : 0) +
                   (static_cast<int>(piece.type) - 1);
        }

        int pieceValue(chess::PieceType type)
        {
            switch (type)
            {
            case chess::PieceType::Pawn:
                return 1;
            case chess::PieceType::Knight:
            case chess::PieceType::Bishop:
                return 3;
            case chess::PieceType::Rook:
                return 5;
            case chess::PieceType::Queen:
                return 9;
            default:
                return 0;
            }
        }

        int startingCount(chess::PieceType type)
        {
            switch (type)
            {
            case chess::PieceType::Pawn:
                return 8;
            case chess::PieceType::Knight:
            case chess::PieceType::Bishop:
            case chess::PieceType::Rook:
                return 2;
            case chess::PieceType::Queen:
                return 1;
            default:
                return 0;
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

        double easeOutCubic(double t)
        {
            const double inverse = 1.0 - t;
            return 1.0 - inverse * inverse * inverse;
        }

        RectF inflated(const RectF &rect, float amount)
        {
            return RectF(
                rect.X - amount,
                rect.Y - amount,
                rect.Width + 2.0f * amount,
                rect.Height + 2.0f * amount);
        }

        bool contains(const RectF &rect, int x, int y)
        {
            return rect.Contains(
                static_cast<Gdiplus::REAL>(x),
                static_cast<Gdiplus::REAL>(y));
        }

        RECT toRect(const RectF &rect)
        {
            RECT result{
                static_cast<LONG>(std::floor(rect.X)),
                static_cast<LONG>(std::floor(rect.Y)),
                static_cast<LONG>(std::ceil(rect.X + rect.Width)),
                static_cast<LONG>(std::ceil(rect.Y + rect.Height))};
            return result;
        }

        void addRoundedRect(
            Gdiplus::GraphicsPath &path,
            const RectF &rect,
            float radius)
        {
            const float diameter = std::min(
                radius * 2.0f,
                std::min(rect.Width, rect.Height));

            if (diameter <= 0.5f)
            {
                path.AddRectangle(rect);
                return;
            }

            const float right = rect.X + rect.Width - diameter;
            const float bottom = rect.Y + rect.Height - diameter;

            path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
            path.AddArc(right, rect.Y, diameter, diameter, 270.0f, 90.0f);
            path.AddArc(right, bottom, diameter, diameter, 0.0f, 90.0f);
            path.AddArc(rect.X, bottom, diameter, diameter, 90.0f, 90.0f);
            path.CloseFigure();
        }

        void fillRoundedRect(
            Gdiplus::Graphics &g,
            const RectF &rect,
            float radius,
            const Color &color)
        {
            Gdiplus::GraphicsPath path;
            addRoundedRect(path, rect, radius);
            Gdiplus::SolidBrush brush(color);
            g.FillPath(&brush, &path);
        }

        void strokeRoundedRect(
            Gdiplus::Graphics &g,
            const RectF &rect,
            float radius,
            const Color &color,
            float width)
        {
            Gdiplus::GraphicsPath path;
            addRoundedRect(path, rect, radius);
            Gdiplus::Pen pen(color, width);
            g.DrawPath(&pen, &path);
        }

        // Soft drop shadow made of a few expanding translucent rounded rects.
        void drawShadow(
            Gdiplus::Graphics &g,
            const RectF &rect,
            float radius,
            float spread,
            float offsetY)
        {
            const int steps = 6;

            for (int i = steps; i >= 1; --i)
            {
                const float grow = spread * static_cast<float>(i) / steps;
                RectF layer = inflated(rect, grow);
                layer.Y += offsetY;

                fillRoundedRect(
                    g,
                    layer,
                    radius + grow,
                    Color(static_cast<BYTE>(10 + (steps - i) * 3), 0, 0, 0));
            }
        }

        std::unique_ptr<Gdiplus::Bitmap> scaleImage(
            Gdiplus::Bitmap *source,
            int size)
        {
            if (source == nullptr || size <= 0)
            {
                return nullptr;
            }

            auto bitmap = std::make_unique<Gdiplus::Bitmap>(
                size,
                size,
                PixelFormat32bppPARGB);

            Gdiplus::Graphics g(bitmap.get());
            g.Clear(Color(0, 0, 0, 0));
            g.SetCompositingQuality(Gdiplus::CompositingQualityHighQuality);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);

            Gdiplus::ImageAttributes attributes;
            attributes.SetWrapMode(Gdiplus::WrapModeTileFlipXY);

            g.DrawImage(
                source,
                Gdiplus::Rect(0, 0, size, size),
                0,
                0,
                static_cast<INT>(source->GetWidth()),
                static_cast<INT>(source->GetHeight()),
                Gdiplus::UnitPixel,
                &attributes);

            return bitmap;
        }

        std::unique_ptr<Gdiplus::Font> makeFont(
            const wchar_t *family,
            float pixels,
            INT style)
        {
            Gdiplus::FontFamily preferred(family);

            if (preferred.GetLastStatus() == Gdiplus::Ok &&
                preferred.IsStyleAvailable(style))
            {
                return std::make_unique<Gdiplus::Font>(
                    &preferred,
                    pixels,
                    style,
                    Gdiplus::UnitPixel);
            }

            Gdiplus::FontFamily fallback(L"Segoe UI");

            if (fallback.GetLastStatus() == Gdiplus::Ok)
            {
                return std::make_unique<Gdiplus::Font>(
                    &fallback,
                    pixels,
                    style,
                    Gdiplus::UnitPixel);
            }

            return std::make_unique<Gdiplus::Font>(
                Gdiplus::FontFamily::GenericSansSerif(),
                pixels,
                style,
                Gdiplus::UnitPixel);
        }

    } // namespace

    // --------------------------------------------------------------------
    // GDI+ session
    // --------------------------------------------------------------------

    GdiplusSession::GdiplusSession()
    {
        Gdiplus::GdiplusStartupInput input;
        ok_ = Gdiplus::GdiplusStartup(&token_, &input, nullptr) == Gdiplus::Ok;
    }

    GdiplusSession::~GdiplusSession()
    {
        if (ok_)
        {
            Gdiplus::GdiplusShutdown(token_);
        }
    }

    // --------------------------------------------------------------------
    // Construction
    // --------------------------------------------------------------------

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

        dpiScale_ = std::clamp(dpi / 96.0, 1.0, 3.0);

        fenBrush_ = CreateSolidBrush(kInputColourRef);

        buttons_[static_cast<int>(ButtonId::NewGame)] = {ButtonId::NewGame, {}, true};
        buttons_[static_cast<int>(ButtonId::Undo)] = {ButtonId::Undo, {}, false};
        buttons_[static_cast<int>(ButtonId::Flip)] = {ButtonId::Flip, {}, false};
        buttons_[static_cast<int>(ButtonId::Theme)] = {ButtonId::Theme, {}, false};
        buttons_[static_cast<int>(ButtonId::CopyFen)] = {ButtonId::CopyFen, {}, false};
        buttons_[static_cast<int>(ButtonId::LoadFen)] = {ButtonId::LoadFen, {}, false};
        buttons_[static_cast<int>(ButtonId::Opponent)] = {ButtonId::Opponent, {}, false};
        buttons_[static_cast<int>(ButtonId::ThinkTime)] = {ButtonId::ThinkTime, {}, false};
        buttons_[static_cast<int>(ButtonId::Classify)] = {ButtonId::Classify, {}, false};
        buttons_[static_cast<int>(ButtonId::Variety)] = {ButtonId::Variety, {}, false};

        startFen_ = game_.getFEN();

        if (gdiplus_.ok())
        {
            createFonts();
            loadPieceImages();
        }
    }

    ChessApp::~ChessApp()
    {
        stopClassifier();
        cancelEngine();
        engine_.shutdown();

        if (backDc_ != nullptr)
        {
            SelectObject(backDc_, backOldBitmap_);
            DeleteDC(backDc_);
        }

        if (backBitmap_ != nullptr)
        {
            DeleteObject(backBitmap_);
        }

        if (fenFont_ != nullptr)
        {
            DeleteObject(fenFont_);
        }

        if (fenBrush_ != nullptr)
        {
            DeleteObject(fenBrush_);
        }

        if (bigIcon_ != nullptr)
        {
            DestroyIcon(bigIcon_);
        }

        if (smallIcon_ != nullptr)
        {
            DestroyIcon(smallIcon_);
        }
    }

    int ChessApp::scale(int value) const
    {
        return static_cast<int>(std::lround(value * dpiScale_));
    }

    float ChessApp::scalef(float value) const
    {
        return static_cast<float>(value * dpiScale_);
    }

    void ChessApp::createFonts()
    {
        titleFont_ = makeFont(L"Segoe UI Semibold", scalef(19.0f), Gdiplus::FontStyleRegular);
        bodyFont_ = makeFont(L"Segoe UI", scalef(14.0f), Gdiplus::FontStyleRegular);
        bodyBoldFont_ = makeFont(L"Segoe UI Semibold", scalef(14.0f), Gdiplus::FontStyleRegular);
        smallFont_ = makeFont(L"Segoe UI", scalef(12.5f), Gdiplus::FontStyleRegular);
        buttonFont_ = makeFont(L"Segoe UI Semibold", scalef(14.5f), Gdiplus::FontStyleRegular);
        overlayTitleFont_ = makeFont(L"Segoe UI", scalef(28.0f), Gdiplus::FontStyleBold);
    }

    void ChessApp::loadPieceImages()
    {
        for (int index = 0; index < 12; ++index)
        {
            HRSRC resource = FindResourceW(
                instance_,
                MAKEINTRESOURCEW(IDR_PIECE_BASE + index),
                RT_RCDATA);

            if (resource == nullptr)
            {
                continue;
            }

            HGLOBAL handle = LoadResource(instance_, resource);
            const void *data = handle != nullptr ? LockResource(handle) : nullptr;
            const DWORD size = SizeofResource(instance_, resource);

            if (data == nullptr || size == 0)
            {
                continue;
            }

            IStream *stream = SHCreateMemStream(
                static_cast<const BYTE *>(data),
                size);

            if (stream == nullptr)
            {
                continue;
            }

            {
                // GDI+ requires the stream to outlive a bitmap created from
                // it, so decode into an independent copy.
                Gdiplus::Bitmap decoded(stream);

                if (decoded.GetLastStatus() == Gdiplus::Ok)
                {
                    const INT width = static_cast<INT>(decoded.GetWidth());
                    const INT height = static_cast<INT>(decoded.GetHeight());

                    auto copy = std::make_unique<Gdiplus::Bitmap>(
                        width,
                        height,
                        PixelFormat32bppPARGB);

                    Gdiplus::Graphics g(copy.get());
                    g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
                    g.DrawImage(&decoded, 0, 0, width, height);

                    pieceImages_[index] = std::move(copy);
                }
            }

            stream->Release();
        }
    }

    // --------------------------------------------------------------------
    // Window setup
    // --------------------------------------------------------------------

    bool ChessApp::registerWindowClass()
    {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.lpfnWndProc = &ChessApp::windowProc;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hIconSm = LoadIconW(nullptr, IDI_APPLICATION);
        windowClass.hbrBackground = nullptr;
        windowClass.lpszClassName = kWindowClass;

        if (RegisterClassExW(&windowClass) != 0)
        {
            return true;
        }

        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }

    bool ChessApp::create(int showCommand)
    {
        // Opening book (search/opening_book.hpp): built once here so the
        // first move does not pay for it.
        search::OpeningBook::instance();

        if (!gdiplus_.ok())
        {
            return false;
        }

        for (const auto &image : pieceImages_)
        {
            if (!image)
            {
                return false;
            }
        }

        if (!registerWindowClass())
        {
            return false;
        }

        RECT workArea{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);

        const int workWidth = workArea.right - workArea.left;
        const int workHeight = workArea.bottom - workArea.top;

        const float chromeHeight =
            2.0f * scalef(kMargin) + 2.0f * (scalef(kBarHeight) + scalef(kBarGap));
        const float chromeWidth =
            2.0f * scalef(kMargin) + scalef(kPanelGap) + scalef(kPanelWidth);

        float boardSize = std::min(
            workHeight * 0.84f - chromeHeight,
            workWidth * 0.92f - chromeWidth);

        boardSize = std::clamp(boardSize, 8.0f * scalef(kMinSquare), scalef(800.0f));

        const int clientWidth = static_cast<int>(boardSize + chromeWidth);
        const int clientHeight = static_cast<int>(
            std::max(boardSize + chromeHeight, scalef(kMinPanelHeight) + 2.0f * scalef(kMargin)));

        const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;

        RECT windowRect{0, 0, clientWidth, clientHeight};
        AdjustWindowRectEx(&windowRect, style, FALSE, 0);

        const int width = windowRect.right - windowRect.left;
        const int height = windowRect.bottom - windowRect.top;

        const int x = workArea.left + std::max(0, (workWidth - width) / 2);
        const int y = workArea.top + std::max(0, (workHeight - height) / 2);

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

        applyWindowTheme();

        ShowWindow(window_, showCommand);
        UpdateWindow(window_);

        return true;
    }

    void ChessApp::applyWindowTheme()
    {
        // Attribute values from dwmapi.h on recent SDKs; older MinGW headers
        // do not define them all.
        constexpr DWORD kUseImmersiveDarkMode = 20;
        constexpr DWORD kUseImmersiveDarkModeLegacy = 19;
        constexpr DWORD kCaptionColour = 35;
        constexpr DWORD kTextColour = 36;

        BOOL dark = TRUE;

        if (FAILED(DwmSetWindowAttribute(window_, kUseImmersiveDarkMode, &dark, sizeof(dark))))
        {
            DwmSetWindowAttribute(window_, kUseImmersiveDarkModeLegacy, &dark, sizeof(dark));
        }

        COLORREF caption = kCaptionRef;
        DwmSetWindowAttribute(window_, kCaptionColour, &caption, sizeof(caption));

        COLORREF text = kCaptionTextRef;
        DwmSetWindowAttribute(window_, kTextColour, &text, sizeof(text));
    }

    void ChessApp::createFenEdit()
    {
        fenFont_ = CreateFontW(
            -scale(14),
            0,
            0,
            0,
            FW_NORMAL,
            FALSE,
            FALSE,
            FALSE,
            DEFAULT_CHARSET,
            OUT_TT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            FIXED_PITCH | FF_MODERN,
            L"Consolas");

        fenEdit_ = CreateWindowExW(
            0,
            L"EDIT",
            L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0,
            0,
            10,
            10,
            window_,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(kFenEditId)),
            instance_,
            nullptr);

        if (fenEdit_ == nullptr)
        {
            return;
        }

        SendMessageW(fenEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(fenFont_), TRUE);
        SendMessageW(fenEdit_, EM_SETLIMITTEXT, 512, 0);

        SetWindowLongPtrW(fenEdit_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        fenEditOriginalProc_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
            fenEdit_,
            GWLP_WNDPROC,
            reinterpret_cast<LONG_PTR>(&ChessApp::fenEditProc)));
    }

    void ChessApp::createWindowIcon()
    {
        Gdiplus::Bitmap *knight =
            pieceImages_[pieceIndex({chess::PieceType::Knight, chess::Color::White})].get();

        auto makeIcon = [knight](int size) -> HICON
        {
            auto scaled = scaleImage(knight, size);
            HICON icon = nullptr;

            if (scaled)
            {
                scaled->GetHICON(&icon);
            }

            return icon;
        };

        bigIcon_ = makeIcon(GetSystemMetrics(SM_CXICON));
        smallIcon_ = makeIcon(GetSystemMetrics(SM_CXSMICON));

        if (bigIcon_ != nullptr)
        {
            SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon_));
        }

        if (smallIcon_ != nullptr)
        {
            SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon_));
        }
    }

    int ChessApp::run()
    {
        MSG message{};

        while (GetMessageW(&message, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        return static_cast<int>(message.wParam);
    }

    // --------------------------------------------------------------------
    // Message handling
    // --------------------------------------------------------------------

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

    LRESULT CALLBACK ChessApp::fenEditProc(
        HWND window,
        UINT message,
        WPARAM wParam,
        LPARAM lParam)
    {
        ChessApp *app = reinterpret_cast<ChessApp *>(
            GetWindowLongPtrW(window, GWLP_USERDATA));

        if (app == nullptr || app->fenEditOriginalProc_ == nullptr)
        {
            return DefWindowProcW(window, message, wParam, lParam);
        }

        switch (message)
        {
        case WM_KEYDOWN:
            if (wParam == VK_RETURN)
            {
                app->loadFenFromEdit();
                return 0;
            }

            if (wParam == VK_ESCAPE)
            {
                SetFocus(app->window_);
                return 0;
            }

            if (wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000) != 0)
            {
                SendMessageW(window, EM_SETSEL, 0, -1);
                return 0;
            }
            break;

        case WM_CHAR:
            // Suppress the default beep for Enter, Escape and Ctrl+A.
            if (wParam == L'\r' || wParam == L'\n' || wParam == 0x1B || wParam == 0x01)
            {
                return 0;
            }
            break;

        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        {
            const LRESULT result = CallWindowProcW(
                app->fenEditOriginalProc_, window, message, wParam, lParam);

            if (message == WM_KILLFOCUS)
            {
                // Show the current position again if editing was abandoned.
                const std::wstring fen = toWide(app->game_.getFEN());
                SetWindowTextW(window, fen.c_str());
            }

            app->invalidatePanel();
            return result;
        }

        default:
            break;
        }

        return CallWindowProcW(app->fenEditOriginalProc_, window, message, wParam, lParam);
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
            createFenEdit();
            createWindowIcon();
            updateLayout();
            onGameChanged();
            return 0;

        case WM_SIZE:
            updateLayout();
            InvalidateRect(window_, nullptr, FALSE);
            return 0;

        case WM_GETMINMAXINFO:
        {
            MINMAXINFO *info = reinterpret_cast<MINMAXINFO *>(lParam);

            RECT minimum{
                0,
                0,
                static_cast<LONG>(2.0f * scalef(kMargin) + 8.0f * scalef(kMinSquare) +
                                  scalef(kPanelGap) + scalef(kPanelWidth)),
                static_cast<LONG>(2.0f * scalef(kMargin) + scalef(kMinPanelHeight))};

            AdjustWindowRectEx(&minimum, WS_OVERLAPPEDWINDOW, FALSE, 0);

            info->ptMinTrackSize.x = minimum.right - minimum.left;
            info->ptMinTrackSize.y = minimum.bottom - minimum.top;
            return 0;
        }

        case WM_PAINT:
        {
            PAINTSTRUCT paint{};
            HDC deviceContext = BeginPaint(window, &paint);
            onPaint(deviceContext, paint.rcPaint);
            EndPaint(window, &paint);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLOREDIT:
            if (reinterpret_cast<HWND>(lParam) == fenEdit_)
            {
                HDC deviceContext = reinterpret_cast<HDC>(wParam);
                SetTextColor(deviceContext, kInputTextRef);
                SetBkColor(deviceContext, kInputColourRef);
                return reinterpret_cast<LRESULT>(fenBrush_);
            }
            break;

        case WM_LBUTTONDOWN:
        {
            const int x = GET_X_LPARAM(lParam);
            const int y = GET_Y_LPARAM(lParam);

            if (fenEdit_ != nullptr && contains(layout_.fenBox, x, y))
            {
                SetFocus(fenEdit_);
                return 0;
            }

            SetFocus(window_);
            onMouseDown(x, y);
            return 0;
        }

        case WM_MOUSEMOVE:
            if (!trackingMouse_)
            {
                TRACKMOUSEEVENT track{};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE;
                track.hwndTrack = window_;
                trackingMouse_ = TrackMouseEvent(&track) != FALSE;
            }

            onMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;

        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            mouse_ = POINT{-1, -1};

            if (hoveredButton_ || overlayButtonHovered_)
            {
                hoveredButton_.reset();
                overlayButtonHovered_ = false;
                InvalidateRect(window_, nullptr, FALSE);
            }
            else if (promotion_)
            {
                invalidateBoard();
            }
            return 0;

        case WM_LBUTTONUP:
            onMouseUp(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;

        case WM_CAPTURECHANGED:
            if (reinterpret_cast<HWND>(lParam) != window_)
            {
                if (drag_.pressed)
                {
                    drag_ = DragState{};
                    invalidateBoard();
                }

                if (pressedButton_)
                {
                    pressedButton_.reset();
                    invalidatePanel();
                }
            }
            return 0;

        case WM_MOUSEWHEEL:
        {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(window_, &point);
            onMouseWheel(point.x, point.y, GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT &&
                reinterpret_cast<HWND>(wParam) == window_ &&
                onSetCursor())
            {
                return TRUE;
            }
            break;

        case WM_KEYDOWN:
            onKeyDown(wParam);
            return 0;

        case WM_TIMER:
            if (wParam == kAnimationTimer)
            {
                onAnimationTick();
            }
            else if (wParam == kCopiedTimer)
            {
                KillTimer(window_, kCopiedTimer);
                showCopied_ = false;
                invalidatePanel();
            }
            return 0;

        case kEngineMoveMessage:
            onEngineMove();
            return 0;

        case kClassifyDoneMessage:
            onClassificationDone();
            return 0;

        case WM_DESTROY:
            stopClassifier();
            cancelEngine();
            engine_.shutdown();
            KillTimer(window_, kAnimationTimer);
            KillTimer(window_, kCopiedTimer);
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }

        return DefWindowProcW(window, message, wParam, lParam);
    }

    // --------------------------------------------------------------------
    // Layout
    // --------------------------------------------------------------------

    void ChessApp::updateLayout()
    {
        if (window_ == nullptr)
        {
            return;
        }

        RECT client{};
        GetClientRect(window_, &client);

        const float width = static_cast<float>(client.right);
        const float height = static_cast<float>(client.bottom);

        const float margin = scalef(kMargin);
        const float barHeight = scalef(kBarHeight);
        const float barGap = scalef(kBarGap);
        const float panelGap = scalef(kPanelGap);
        const float panelWidth = scalef(kPanelWidth);

        const float availableHeight = height - 2.0f * margin - 2.0f * (barHeight + barGap);
        const float availableWidth = width - 2.0f * margin - panelGap - panelWidth;

        const int square = std::max(
            scale(24),
            static_cast<int>(std::floor(std::min(availableHeight, availableWidth) / 8.0f)));

        const float boardPixels = static_cast<float>(square * 8);
        const float contentWidth = boardPixels + panelGap + panelWidth;
        const float blockHeight = boardPixels + 2.0f * (barHeight + barGap);

        const float left = std::max(margin, std::floor((width - contentWidth) / 2.0f));
        const float top = std::max(margin, std::floor((height - blockHeight) / 2.0f));

        Layout layout;
        layout.square = square;
        layout.topBar = RectF(left, top, boardPixels, barHeight);
        layout.board = RectF(left, top + barHeight + barGap, boardPixels, boardPixels);
        layout.bottomBar = RectF(
            left,
            layout.board.Y + boardPixels + barGap,
            boardPixels,
            barHeight);
        layout.leftArea = RectF(
            left - scalef(18.0f),
            top - scalef(8.0f),
            boardPixels + scalef(36.0f),
            blockHeight + scalef(26.0f));

        const float panelHeight = std::max(blockHeight, scalef(kMinPanelHeight));
        layout.panel = RectF(left + boardPixels + panelGap, top, panelWidth, panelHeight);

        const float px = layout.panel.X;
        const float gap = scalef(kCardGap);

        layout.statusCard = RectF(px, top, panelWidth, scalef(kStatusHeight));

        const float fenHeight = scalef(kFenCardHeight);
        layout.fenCard = RectF(
            px,
            layout.panel.Y + layout.panel.Height - fenHeight,
            panelWidth,
            fenHeight);

        const float buttonHeight = scalef(kButtonHeight);
        const float buttonGap = scalef(8.0f);
        const float opponentTop = layout.fenCard.Y - gap - (3.0f * buttonHeight + 2.0f * buttonGap);
        const float buttonsTop = opponentTop + buttonHeight + buttonGap;

        const float movesTop = layout.statusCard.Y + layout.statusCard.Height + gap;
        layout.movesCard = RectF(
            px,
            movesTop,
            panelWidth,
            std::max(scalef(80.0f), opponentTop - gap - movesTop));

        const float headerHeight = scalef(kMovesHeaderHeight);
        const float openingHeight = scalef(kOpeningStripHeight);
        layout.openingStrip = RectF(
            layout.movesCard.X,
            layout.movesCard.Y + headerHeight,
            layout.movesCard.Width,
            openingHeight);
        layout.movesArea = RectF(
            layout.movesCard.X,
            layout.movesCard.Y + headerHeight + openingHeight,
            layout.movesCard.Width,
            std::max(0.0f, layout.movesCard.Height - headerHeight - openingHeight - scalef(6.0f)));

        auto setButton = [this](ButtonId id, RectF rect)
        {
            buttons_[static_cast<int>(id)].rect = rect;
        };

        // The opponent row is shared with the narrower Think button on the right.
        const float thinkWidth = scalef(104.0f);
        setButton(ButtonId::Opponent, RectF(px, opponentTop, panelWidth - thinkWidth - buttonGap, buttonHeight));
        setButton(ButtonId::ThinkTime, RectF(px + panelWidth - thinkWidth, opponentTop, thinkWidth, buttonHeight));
        // New game | Undo | Classify share the second row.
        const float thirdWidth = (panelWidth - 2.0f * buttonGap) / 3.0f;
        setButton(ButtonId::NewGame, RectF(px, buttonsTop, thirdWidth, buttonHeight));
        setButton(ButtonId::Undo, RectF(px + thirdWidth + buttonGap, buttonsTop, thirdWidth, buttonHeight));
        setButton(ButtonId::Classify, RectF(px + 2.0f * (thirdWidth + buttonGap), buttonsTop, thirdWidth, buttonHeight));
        // Flip | Theme | Variety share the third row (Variety under Classify).
        const float thirdRowTop = buttonsTop + buttonHeight + buttonGap;
        setButton(ButtonId::Flip, RectF(px, thirdRowTop, thirdWidth, buttonHeight));
        setButton(ButtonId::Theme, RectF(px + thirdWidth + buttonGap, thirdRowTop, thirdWidth, buttonHeight));
        setButton(ButtonId::Variety, RectF(px + 2.0f * (thirdWidth + buttonGap), thirdRowTop, thirdWidth, buttonHeight));

        const float pad = scalef(14.0f);
        layout.fenBox = RectF(
            layout.fenCard.X + pad,
            layout.fenCard.Y + pad + scalef(24.0f),
            panelWidth - 2.0f * pad,
            scalef(34.0f));

        const float fenButtonsTop = layout.fenBox.Y + layout.fenBox.Height + scalef(10.0f);
        const float fenButtonHeight = scalef(36.0f);
        const float fenButtonWidth = (layout.fenBox.Width - buttonGap) / 2.0f;

        setButton(ButtonId::CopyFen, RectF(layout.fenBox.X, fenButtonsTop, fenButtonWidth, fenButtonHeight));
        setButton(ButtonId::LoadFen, RectF(layout.fenBox.X + fenButtonWidth + buttonGap, fenButtonsTop, fenButtonWidth, fenButtonHeight));

        if (square != layout_.square)
        {
            boardCacheValid_ = false;
        }

        layout_ = layout;
        scrollMovesToEnd();

        if (fenEdit_ != nullptr)
        {
            const int editHeight = scale(18);
            const RECT box = toRect(layout_.fenBox);
            const int inset = scale(10);

            MoveWindow(
                fenEdit_,
                box.left + inset,
                box.top + ((box.bottom - box.top) - editHeight) / 2,
                (box.right - box.left) - 2 * inset,
                editHeight,
                TRUE);
        }
    }

    void ChessApp::ensureBackBuffer(int width, int height)
    {
        if (backDc_ != nullptr && width <= backWidth_ && height <= backHeight_)
        {
            return;
        }

        const int newWidth = std::max(width, backWidth_);
        const int newHeight = std::max(height, backHeight_);

        if (backDc_ == nullptr)
        {
            HDC screen = GetDC(window_);
            backDc_ = CreateCompatibleDC(screen);
            ReleaseDC(window_, screen);
        }

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = newWidth;
        info.bmiHeader.biHeight = -newHeight;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void *bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(backDc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);

        if (bitmap == nullptr)
        {
            return;
        }

        HGDIOBJ previous = SelectObject(backDc_, bitmap);

        if (backBitmap_ == nullptr)
        {
            backOldBitmap_ = previous;
        }
        else
        {
            DeleteObject(backBitmap_);
        }

        backBitmap_ = bitmap;
        backWidth_ = newWidth;
        backHeight_ = newHeight;

        // Device-optimised bitmaps are tied to the target surface.
        boardSprite_.cached.reset();

        for (Sprite &sprite : pieceSprites_)
        {
            sprite.cached.reset();
        }

        for (Sprite &sprite : smallPieceSprites_)
        {
            sprite.cached.reset();
        }
    }

    void ChessApp::rebuildPieceCache()
    {
        const int square = layout_.square;
        const int small = std::max(8, static_cast<int>(std::lround(scalef(19.0f))));

        if (square != cachedSquareSize_)
        {
            for (int index = 0; index < 12; ++index)
            {
                pieceSprites_[index].bitmap = scaleImage(pieceImages_[index].get(), square);
                pieceSprites_[index].cached.reset();
            }

            cachedSquareSize_ = square;
        }

        if (small != cachedSmallSize_)
        {
            for (int index = 0; index < 12; ++index)
            {
                smallPieceSprites_[index].bitmap = scaleImage(pieceImages_[index].get(), small);
                smallPieceSprites_[index].cached.reset();
            }

            cachedSmallSize_ = small;
        }
    }

    void ChessApp::rebuildBoardCache()
    {
        const int square = layout_.square;
        const int size = square * 8;

        if (size <= 0)
        {
            return;
        }

        const ThemeDef &theme = kThemes[themeIndex_ % kThemeCount];

        auto bitmap = std::make_unique<Gdiplus::Bitmap>(size, size, PixelFormat32bppPARGB);
        Gdiplus::Graphics g(bitmap.get());
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

        Gdiplus::SolidBrush lightBrush(theme.light);
        Gdiplus::SolidBrush darkBrush(theme.dark);

        g.FillRectangle(&lightBrush, 0, 0, size, size);

        for (int row = 0; row < 8; ++row)
        {
            for (int column = 0; column < 8; ++column)
            {
                if ((row + column) % 2 == 1)
                {
                    g.FillRectangle(&darkBrush, column * square, row * square, square, square);
                }
            }
        }

        coordinateFont_ = makeFont(
            L"Segoe UI Semibold",
            std::max(scalef(9.0f), square * 0.17f),
            Gdiplus::FontStyleRegular);

        const float pad = square * 0.06f;

        for (int index = 0; index < 8; ++index)
        {
            // Rank numbers down the left edge.
            {
                const int row = index;
                const int rank = flipped_ ? row : 7 - row;
                const bool darkSquare = row % 2 == 1;
                const wchar_t label[2] = {static_cast<wchar_t>(L'1' + rank), L'\0'};

                drawText(
                    g,
                    label,
                    coordinateFont_.get(),
                    darkSquare ? theme.light : theme.dark,
                    RectF(pad, row * square + pad * 0.5f, square, square),
                    Gdiplus::StringAlignmentNear,
                    Gdiplus::StringAlignmentNear);
            }

            // File letters along the bottom edge.
            {
                const int column = index;
                const int file = flipped_ ? 7 - column : column;
                const bool darkSquare = (7 + column) % 2 == 1;
                const wchar_t label[2] = {static_cast<wchar_t>(L'a' + file), L'\0'};

                drawText(
                    g,
                    label,
                    coordinateFont_.get(),
                    darkSquare ? theme.light : theme.dark,
                    RectF(column * square, 7 * square, square - pad, square - pad * 0.3f),
                    Gdiplus::StringAlignmentFar,
                    Gdiplus::StringAlignmentFar);
            }
        }

        boardSprite_.bitmap = std::move(bitmap);
        boardSprite_.cached.reset();
        boardCacheValid_ = true;
    }

    void ChessApp::invalidateBoard()
    {
        if (window_ == nullptr)
        {
            return;
        }

        const RECT rect = toRect(layout_.leftArea);
        InvalidateRect(window_, &rect, FALSE);
    }

    void ChessApp::invalidatePanel()
    {
        if (window_ == nullptr)
        {
            return;
        }

        const RECT rect = toRect(inflated(layout_.panel, scalef(4.0f)));
        InvalidateRect(window_, &rect, FALSE);
    }

    int ChessApp::visualColumn(int file) const
    {
        return flipped_ ? 7 - file : file;
    }

    int ChessApp::visualRow(int rank) const
    {
        return flipped_ ? rank : 7 - rank;
    }

    chess::Square ChessApp::squareAt(int x, int y) const
    {
        if (!contains(layout_.board, x, y) || layout_.square <= 0)
        {
            return chess::NoSquare;
        }

        const int column = std::clamp(
            static_cast<int>((x - layout_.board.X) / layout_.square), 0, 7);
        const int row = std::clamp(
            static_cast<int>((y - layout_.board.Y) / layout_.square), 0, 7);

        const int file = flipped_ ? 7 - column : column;
        const int rank = flipped_ ? row : 7 - row;

        return chess::makeSquare(
            static_cast<std::uint8_t>(file),
            static_cast<std::uint8_t>(rank));
    }

    RectF ChessApp::squareRect(chess::Square square) const
    {
        const float size = static_cast<float>(layout_.square);

        return RectF(
            layout_.board.X + visualColumn(chess::fileOf(square)) * size,
            layout_.board.Y + visualRow(chess::rankOf(square)) * size,
            size,
            size);
    }

    Gdiplus::PointF ChessApp::toPixels(BoardPoint point) const
    {
        const float size = static_cast<float>(layout_.square);
        const float column = flipped_ ? 7.0f - point.file : point.file;
        const float row = flipped_ ? point.rank : 7.0f - point.rank;

        return Gdiplus::PointF(
            layout_.board.X + column * size,
            layout_.board.Y + row * size);
    }

    ChessApp::BoardPoint ChessApp::toBoardPoint(float left, float top) const
    {
        const float size = static_cast<float>(std::max(1, layout_.square));
        const float column = (left - layout_.board.X) / size;
        const float row = (top - layout_.board.Y) / size;

        BoardPoint point;
        point.file = flipped_ ? 7.0f - column : column;
        point.rank = flipped_ ? row : 7.0f - row;
        return point;
    }

    ChessApp::BoardPoint ChessApp::squarePoint(chess::Square square)
    {
        BoardPoint point;
        point.file = static_cast<float>(chess::fileOf(square));
        point.rank = static_cast<float>(chess::rankOf(square));
        return point;
    }

    // --------------------------------------------------------------------
    // Painting
    // --------------------------------------------------------------------

    void ChessApp::onPaint(HDC deviceContext, const RECT &dirty)
    {
        RECT client{};
        GetClientRect(window_, &client);

        if (client.right <= 0 || client.bottom <= 0 ||
            dirty.right <= dirty.left || dirty.bottom <= dirty.top)
        {
            return;
        }

        ensureBackBuffer(client.right, client.bottom);

        if (backDc_ == nullptr || backBitmap_ == nullptr)
        {
            return;
        }

        rebuildPieceCache();

        if (!boardCacheValid_)
        {
            rebuildBoardCache();
        }

        {
            Gdiplus::Graphics g(backDc_);
            g.SetClip(Gdiplus::Rect(
                dirty.left,
                dirty.top,
                dirty.right - dirty.left,
                dirty.bottom - dirty.top));
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);

            drawBackground(g, dirty);

            const RectF dirtyRect(
                static_cast<float>(dirty.left),
                static_cast<float>(dirty.top),
                static_cast<float>(dirty.right - dirty.left),
                static_cast<float>(dirty.bottom - dirty.top));

            if (dirtyRect.IntersectsWith(layout_.leftArea))
            {
                const chess::Color top = flipped_ ? chess::Color::White : chess::Color::Black;
                drawPlayerBar(g, layout_.topBar, top);
                drawPlayerBar(g, layout_.bottomBar, chess::opposite(top));
                drawBoard(g);
            }

            if (dirtyRect.IntersectsWith(inflated(layout_.panel, scalef(4.0f))))
            {
                drawPanel(g);
            }
        }

        BitBlt(
            deviceContext,
            dirty.left,
            dirty.top,
            dirty.right - dirty.left,
            dirty.bottom - dirty.top,
            backDc_,
            dirty.left,
            dirty.top,
            SRCCOPY);
    }

    void ChessApp::drawBackground(Gdiplus::Graphics &g, const RECT &dirty)
    {
        Gdiplus::SolidBrush brush(kBackground);
        g.FillRectangle(
            &brush,
            Gdiplus::Rect(dirty.left, dirty.top, dirty.right - dirty.left, dirty.bottom - dirty.top));
    }

    void ChessApp::drawSprite(
        Gdiplus::Graphics &g,
        const Sprite &sprite,
        float x,
        float y,
        float alpha)
    {
        if (!sprite.bitmap || alpha <= 0.0f)
        {
            return;
        }

        const INT left = static_cast<INT>(std::lround(x));
        const INT top = static_cast<INT>(std::lround(y));
        const INT width = static_cast<INT>(sprite.bitmap->GetWidth());
        const INT height = static_cast<INT>(sprite.bitmap->GetHeight());

        if (alpha >= 0.999f)
        {
            if (!sprite.cached)
            {
                sprite.cached = std::make_unique<Gdiplus::CachedBitmap>(sprite.bitmap.get(), &g);
            }

            if (sprite.cached && sprite.cached->GetLastStatus() == Gdiplus::Ok &&
                g.DrawCachedBitmap(sprite.cached.get(), left, top) == Gdiplus::Ok)
            {
                return;
            }

            g.DrawImage(sprite.bitmap.get(), left, top, width, height);
            return;
        }

        Gdiplus::ColorMatrix matrix{};

        for (int i = 0; i < 5; ++i)
        {
            matrix.m[i][i] = 1.0f;
        }

        matrix.m[3][3] = std::clamp(alpha, 0.0f, 1.0f);

        Gdiplus::ImageAttributes attributes;
        attributes.SetColorMatrix(&matrix);

        g.DrawImage(
            sprite.bitmap.get(),
            Gdiplus::Rect(left, top, width, height),
            0,
            0,
            width,
            height,
            Gdiplus::UnitPixel,
            &attributes);
    }

    void ChessApp::drawText(
        Gdiplus::Graphics &g,
        const std::wstring &text,
        const Gdiplus::Font *font,
        Color color,
        const RectF &rect,
        Gdiplus::StringAlignment horizontal,
        Gdiplus::StringAlignment vertical)
    {
        if (font == nullptr || text.empty())
        {
            return;
        }

        Gdiplus::StringFormat format;
        format.SetAlignment(horizontal);
        format.SetLineAlignment(vertical);
        format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

        Gdiplus::SolidBrush brush(color);
        g.DrawString(text.c_str(), static_cast<INT>(text.size()), font, rect, &format, &brush);
    }

    const Sprite *ChessApp::pieceSprite(chess::Piece piece) const
    {
        if (piece.isEmpty())
        {
            return nullptr;
        }

        return &pieceSprites_[pieceIndex(piece)];
    }

    const Sprite *ChessApp::smallPieceSprite(chess::Piece piece) const
    {
        if (piece.isEmpty())
        {
            return nullptr;
        }

        return &smallPieceSprites_[pieceIndex(piece)];
    }

    void ChessApp::drawBoard(Gdiplus::Graphics &g)
    {
        drawShadow(g, layout_.board, scalef(4.0f), scalef(10.0f), scalef(4.0f));

        drawSprite(g, boardSprite_, layout_.board.X, layout_.board.Y);

        drawHighlights(g);
        drawLegalMarkers(g);
        drawPieces(g);
        drawClassificationIcons(g);
        drawPromotionChooser(g);
        drawGameOverOverlay(g);
        drawDraggedPiece(g);
    }

    void ChessApp::drawHighlights(Gdiplus::Graphics &g)
    {
        Gdiplus::SolidBrush highlight(kHighlight);
        const chess::Game &shown = shownGame();

        if (const std::optional<chess::Move> last = shown.lastMove())
        {
            g.FillRectangle(&highlight, squareRect(last->from));
            g.FillRectangle(&highlight, squareRect(last->to));
        }

        if (chess::isValidSquare(selectedSquare_))
        {
            g.FillRectangle(&highlight, squareRect(selectedSquare_));
        }

        if (shown.isInCheck())
        {
            const chess::Piece king{chess::PieceType::King, shown.sideToMove()};

            for (chess::Square square = 0; square < 64; ++square)
            {
                if (shown.position().pieceAt(square) != king)
                {
                    continue;
                }

                // Radial red glow behind the king in check.
                const RectF rect = squareRect(square);
                const RectF glow = inflated(rect, rect.Width * 0.08f);

                Gdiplus::GraphicsPath path;
                path.AddEllipse(glow);

                Gdiplus::PathGradientBrush brush(&path);

                Color colours[] = {
                    Color(0, 158, 0, 0),
                    Color(0, 169, 0, 0),
                    Color(255, 231, 0, 0),
                    Color(255, 255, 0, 0),
                };
                Gdiplus::REAL positions[] = {0.0f, 0.11f, 0.75f, 1.0f};
                brush.SetInterpolationColors(colours, positions, 4);

                const Gdiplus::GraphicsState state = g.Save();
                g.IntersectClip(rect);
                g.FillPath(&brush, &path);
                g.Restore(state);
                break;
            }
        }

        if (drag_.dragging)
        {
            const chess::Square hover = squareAt(drag_.cursor.x, drag_.cursor.y);

            if (chess::isValidSquare(hover))
            {
                const RectF rect = squareRect(hover);
                const float width = std::max(2.0f, rect.Width * 0.055f);
                Gdiplus::Pen pen(kHoverOutline, width);
                g.DrawRectangle(
                    &pen,
                    RectF(
                        rect.X + width / 2.0f,
                        rect.Y + width / 2.0f,
                        rect.Width - width,
                        rect.Height - width));
            }
        }
    }

    void ChessApp::drawLegalMarkers(Gdiplus::Graphics &g)
    {
        if (!chess::isValidSquare(selectedSquare_) || !isInteractive() || promotion_)
        {
            return;
        }

        std::array<bool, 64> targets{};
        std::array<bool, 64> captures{};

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

        Gdiplus::SolidBrush dotBrush(kMoveHint);

        for (chess::Square square = 0; square < 64; ++square)
        {
            if (!targets[square])
            {
                continue;
            }

            const RectF rect = squareRect(square);

            if (captures[square])
            {
                const float width = rect.Width * 0.09f;
                Gdiplus::Pen pen(kMoveHint, width);
                g.DrawEllipse(
                    &pen,
                    RectF(
                        rect.X + width / 2.0f,
                        rect.Y + width / 2.0f,
                        rect.Width - width,
                        rect.Height - width));
            }
            else
            {
                const float radius = rect.Width * 0.165f;
                g.FillEllipse(
                    &dotBrush,
                    RectF(
                        rect.X + rect.Width / 2.0f - radius,
                        rect.Y + rect.Height / 2.0f - radius,
                        radius * 2.0f,
                        radius * 2.0f));
            }
        }
    }

    void ChessApp::drawPieces(Gdiplus::Graphics &g)
    {
        const chess::Position &position = shownGame().position();

        for (chess::Square square = 0; square < 64; ++square)
        {
            const chess::Piece piece = position.pieceAt(square);

            if (piece.isEmpty() || hiddenSquares_[square])
            {
                continue;
            }

            const Sprite *sprite = pieceSprite(piece);

            if (sprite == nullptr)
            {
                continue;
            }

            const float alpha =
                drag_.dragging && square == drag_.from ? 0.35f : 1.0f;

            const RectF rect = squareRect(square);
            drawSprite(g, *sprite, rect.X, rect.Y, alpha);
        }

        if (animations_.empty())
        {
            return;
        }

        const float t = static_cast<float>(easeOutCubic(animationProgress()));

        // Captured pieces fade out underneath, restored pieces fade in, and
        // moving pieces are drawn on top of both.
        for (const AnimationKind pass : {AnimationKind::FadeOut, AnimationKind::FadeIn, AnimationKind::Slide})
        {
            for (const PieceAnimation &animation : animations_)
            {
                if (animation.kind != pass)
                {
                    continue;
                }

                const Sprite *sprite = pieceSprite(animation.piece);

                if (sprite == nullptr)
                {
                    continue;
                }

                BoardPoint point = animation.to;
                float alpha = 1.0f;

                switch (animation.kind)
                {
                case AnimationKind::Slide:
                    point.file = animation.from.file + (animation.to.file - animation.from.file) * t;
                    point.rank = animation.from.rank + (animation.to.rank - animation.from.rank) * t;
                    break;
                case AnimationKind::FadeOut:
                    alpha = 1.0f - t;
                    break;
                case AnimationKind::FadeIn:
                    alpha = t;
                    break;
                }

                const Gdiplus::PointF pixels = toPixels(point);
                drawSprite(g, *sprite, pixels.X, pixels.Y, alpha);
            }
        }
    }

    void ChessApp::drawDraggedPiece(Gdiplus::Graphics &g)
    {
        if (!drag_.dragging)
        {
            return;
        }

        const Sprite *sprite = pieceSprite(game_.position().pieceAt(drag_.from));

        if (sprite == nullptr)
        {
            return;
        }

        const float half = layout_.square / 2.0f;
        const float x = std::clamp(
            static_cast<float>(drag_.cursor.x),
            layout_.board.X,
            layout_.board.X + layout_.board.Width);
        const float y = std::clamp(
            static_cast<float>(drag_.cursor.y),
            layout_.board.Y,
            layout_.board.Y + layout_.board.Height);

        drawSprite(g, *sprite, x - half, y - half);
    }

    RectF ChessApp::promotionRect() const
    {
        if (!promotion_)
        {
            return RectF();
        }

        const float size = static_cast<float>(layout_.square);
        const int column = visualColumn(chess::fileOf(promotion_->to));
        const int row = visualRow(chess::rankOf(promotion_->to));
        const int topRow = row == 0 ? 0 : row - 3;

        return RectF(
            layout_.board.X + column * size,
            layout_.board.Y + topRow * size,
            size,
            4.0f * size);
    }

    std::optional<int> ChessApp::promotionChoiceAt(int x, int y) const
    {
        if (!promotion_)
        {
            return std::nullopt;
        }

        const RectF rect = promotionRect();

        if (!contains(rect, x, y))
        {
            return std::nullopt;
        }

        const int row = visualRow(chess::rankOf(promotion_->to));
        const int offset = std::clamp(
            static_cast<int>((y - rect.Y) / layout_.square), 0, 3);

        // Choices start at the promotion square and extend towards the centre.
        return row == 0 ? offset : 3 - offset;
    }

    void ChessApp::drawPromotionChooser(Gdiplus::Graphics &g)
    {
        if (!promotion_)
        {
            return;
        }

        Gdiplus::SolidBrush dim(Color(110, 0, 0, 0));
        g.FillRectangle(&dim, layout_.board);

        const RectF rect = promotionRect();
        const float size = static_cast<float>(layout_.square);
        const int row = visualRow(chess::rankOf(promotion_->to));

        drawShadow(g, rect, scalef(6.0f), scalef(10.0f), scalef(3.0f));
        fillRoundedRect(g, rect, scalef(6.0f), Color(255, 250, 250, 248));

        const std::optional<int> hovered = promotionChoiceAt(mouse_.x, mouse_.y);
        const chess::Color color = game_.sideToMove();

        for (int choice = 0; choice < 4; ++choice)
        {
            const int offset = row == 0 ? choice : 3 - choice;
            const RectF cell(rect.X, rect.Y + offset * size, size, size);

            if (hovered && *hovered == choice)
            {
                Gdiplus::SolidBrush hoverBrush(Color(255, 222, 222, 216));
                g.FillEllipse(&hoverBrush, inflated(cell, -size * 0.04f));
            }

            const Sprite *sprite = pieceSprite({kPromotionChoices[choice], color});

            if (sprite != nullptr)
            {
                drawSprite(g, *sprite, cell.X, cell.Y);
            }
        }
    }

    bool ChessApp::gameOverOverlayVisible() const
    {
        return isTerminal(game_.status()) && !gameOverDismissed_ &&
               animations_.empty() && !promotion_ && !isBrowsing();
    }

    void ChessApp::drawGameOverOverlay(Gdiplus::Graphics &g)
    {
        overlayButton_ = RectF();

        if (!gameOverOverlayVisible())
        {
            return;
        }

        Gdiplus::SolidBrush dim(Color(120, 0, 0, 0));
        g.FillRectangle(&dim, layout_.board);

        const float width = std::min(layout_.board.Width * 0.8f, scalef(300.0f));
        const float height = scalef(206.0f);

        const RectF card(
            layout_.board.X + (layout_.board.Width - width) / 2.0f,
            layout_.board.Y + (layout_.board.Height - height) / 2.0f,
            width,
            height);

        drawShadow(g, card, scalef(12.0f), scalef(14.0f), scalef(5.0f));
        fillRoundedRect(g, card, scalef(12.0f), kCard);

        std::wstring title;
        std::wstring subtitle;

        switch (game_.status())
        {
        case chess::GameStatus::Checkmate:
            title = game_.result() == chess::GameResult::WhiteWin ? L"White wins" : L"Black wins";
            subtitle = L"by checkmate";
            break;

        case chess::GameStatus::Stalemate:
            title = L"Draw";
            subtitle = L"by stalemate";
            break;

        default:
            title = L"Draw";

            switch (game_.drawReason())
            {
            case chess::DrawReason::FiftyMove:
                subtitle = L"by the fifty-move rule";
                break;
            case chess::DrawReason::ThreefoldRepetition:
                subtitle = L"by threefold repetition";
                break;
            case chess::DrawReason::InsufficientMaterial:
                subtitle = L"by insufficient material";
                break;
            default:
                subtitle = L"by agreement";
                break;
            }
            break;
        }

        const float pad = scalef(20.0f);
        float y = card.Y + pad;

        drawText(g, title, overlayTitleFont_.get(), kTextPrimary,
                 RectF(card.X, y, card.Width, scalef(40.0f)),
                 Gdiplus::StringAlignmentCenter);
        y += scalef(40.0f);

        drawText(g, subtitle, bodyFont_.get(), kTextSecondary,
                 RectF(card.X, y, card.Width, scalef(22.0f)),
                 Gdiplus::StringAlignmentCenter);
        y += scalef(22.0f) + scalef(18.0f);

        overlayButton_ = RectF(card.X + pad, y, card.Width - 2.0f * pad, scalef(44.0f));

        Button button;
        button.id = ButtonId::NewGame;
        button.rect = overlayButton_;
        button.primary = true;

        // Reuse the regular button renderer with the overlay hover state.
        const std::optional<ButtonId> savedHover = hoveredButton_;
        const std::optional<ButtonId> savedPressed = pressedButton_;
        hoveredButton_ = overlayButtonHovered_ ? std::optional<ButtonId>(ButtonId::NewGame) : std::nullopt;
        pressedButton_.reset();
        drawButton(g, button);
        hoveredButton_ = savedHover;
        pressedButton_ = savedPressed;

        y += scalef(44.0f) + scalef(12.0f);

        drawText(g, L"Click outside to review the board", smallFont_.get(), kTextMuted,
                 RectF(card.X, y, card.Width, scalef(20.0f)),
                 Gdiplus::StringAlignmentCenter);
    }

    void ChessApp::drawPlayerBar(
        Gdiplus::Graphics &g,
        const RectF &rect,
        chess::Color color)
    {
        const chess::Game &shown = shownGame();
        const chess::Position &position = shown.position();

        // Count material on the board for both sides.
        std::array<std::array<int, 7>, 2> counts{};
        int material[2] = {0, 0};

        for (chess::Square square = 0; square < 64; ++square)
        {
            const chess::Piece piece = position.pieceAt(square);

            if (piece.isEmpty())
            {
                continue;
            }

            const int side = piece.color == chess::Color::White ? 0 : 1;
            counts[side][static_cast<int>(piece.type)]++;
            material[side] += pieceValue(piece.type);
        }

        const int self = color == chess::Color::White ? 0 : 1;
        const int other = 1 - self;
        const chess::Color opponent = chess::opposite(color);

        // Avatar: the side's king on a rounded tile.
        const float avatarSize = rect.Height;
        const RectF avatar(rect.X, rect.Y, avatarSize, avatarSize);
        fillRoundedRect(g, avatar, scalef(6.0f), kAvatar);

        if (const Sprite *king = pieceSprite({chess::PieceType::King, color}))
        {
            if (king->bitmap)
            {
                g.DrawImage(king->bitmap.get(), inflated(avatar, -avatarSize * 0.1f));
            }
        }

        const float textX = avatar.X + avatarSize + scalef(10.0f);
        const float textWidth = rect.X + rect.Width - textX;

        drawText(g, sideName(color), bodyBoldFont_.get(), kTextPrimary,
                 RectF(textX, rect.Y - scalef(1.0f), textWidth, rect.Height * 0.5f),
                 Gdiplus::StringAlignmentNear);

        // Pieces this side has captured, grouped by type, slightly overlapped.
        const float iconSize = static_cast<float>(cachedSmallSize_);
        float x = textX - scalef(2.0f);
        const float iconY = rect.Y + rect.Height - iconSize;

        for (const chess::PieceType type : {chess::PieceType::Pawn,
                                            chess::PieceType::Knight,
                                            chess::PieceType::Bishop,
                                            chess::PieceType::Rook,
                                            chess::PieceType::Queen})
        {
            const int missing = std::max(
                0,
                startingCount(type) - counts[other][static_cast<int>(type)]);

            if (missing == 0)
            {
                continue;
            }

            const Sprite *sprite = smallPieceSprite({type, opponent});

            for (int i = 0; i < missing && sprite != nullptr; ++i)
            {
                drawSprite(g, *sprite, x, iconY);
                x += iconSize * 0.5f;
            }

            x += iconSize * 0.55f;
        }

        const int advantage = material[self] - material[other];

        if (advantage > 0)
        {
            drawText(g, L"+" + std::to_wstring(advantage), smallFont_.get(), kTextSecondary,
                     RectF(x + scalef(2.0f), iconY, scalef(40.0f), iconSize),
                     Gdiplus::StringAlignmentNear);
        }

        // "To move" pill on the right.
        if (!isTerminal(shown.status()) && shown.sideToMove() == color)
        {
            const float pillWidth = scalef(70.0f);
            const float pillHeight = scalef(24.0f);
            const RectF pill(
                rect.X + rect.Width - pillWidth,
                rect.Y + (rect.Height - pillHeight) / 2.0f,
                pillWidth,
                pillHeight);

            fillRoundedRect(g, pill, pillHeight / 2.0f,
                            color == chess::Color::White ? Color(255, 236, 236, 232) : Color(255, 22, 21, 19));

            drawText(g, L"To move", smallFont_.get(),
                     color == chess::Color::White ? Color(255, 40, 40, 38) : kTextPrimary,
                     pill, Gdiplus::StringAlignmentCenter);
        }
    }

    void ChessApp::drawPanel(Gdiplus::Graphics &g)
    {
        drawStatusCard(g);
        drawMovesCard(g);

        for (const ButtonId id : {ButtonId::Opponent, ButtonId::ThinkTime, ButtonId::NewGame, ButtonId::Undo, ButtonId::Classify, ButtonId::Flip, ButtonId::Theme, ButtonId::Variety})
        {
            drawButton(g, buttons_[static_cast<int>(id)]);
        }

        drawFenCard(g);
    }

    void ChessApp::drawStatusCard(Gdiplus::Graphics &g)
    {
        const RectF &card = layout_.statusCard;
        fillRoundedRect(g, card, scalef(10.0f), kCard);

        const chess::Game &shown = shownGame();
        const chess::GameStatus status = shown.status();

        chess::Color iconColour = shown.sideToMove();

        if (status == chess::GameStatus::Checkmate)
        {
            iconColour = shown.result() == chess::GameResult::WhiteWin
                             ? chess::Color::White
                             : chess::Color::Black;
        }

        const float pad = scalef(14.0f);
        const float iconSize = card.Height - 2.0f * pad;
        const RectF icon(card.X + pad, card.Y + pad, iconSize, iconSize);

        fillRoundedRect(g, icon, scalef(8.0f), kAvatar);

        if (const Sprite *king = pieceSprite({chess::PieceType::King, iconColour}))
        {
            if (king->bitmap)
            {
                g.DrawImage(king->bitmap.get(), inflated(icon, -iconSize * 0.1f));
            }
        }

        const float textX = icon.X + iconSize + scalef(14.0f);
        const float textWidth = card.X + card.Width - textX - pad;

        drawText(g, statusTitle(), titleFont_.get(), kTextPrimary,
                 RectF(textX, card.Y + pad - scalef(2.0f), textWidth, iconSize * 0.55f),
                 Gdiplus::StringAlignmentNear);

        const Color subtitleColour =
            isBrowsing() ? kPrimary
            : status == chess::GameStatus::Check || !engineNotice_.empty()
                ? kDanger
                : kTextSecondary;

        drawText(g, statusSubtitle(), bodyFont_.get(), subtitleColour,
                 RectF(textX, card.Y + pad + iconSize * 0.5f, textWidth, iconSize * 0.5f),
                 Gdiplus::StringAlignmentNear);
    }

    void ChessApp::drawMovesCard(Gdiplus::Graphics &g)
    {
        const RectF &card = layout_.movesCard;
        fillRoundedRect(g, card, scalef(10.0f), kCard);

        const float pad = scalef(14.0f);
        const float headerHeight = scalef(kMovesHeaderHeight);

        drawText(g, L"Moves", bodyBoldFont_.get(), kTextPrimary,
                 RectF(card.X + pad, card.Y, card.Width - 2.0f * pad, headerHeight),
                 Gdiplus::StringAlignmentNear);

        const std::vector<MoveRow> rows = moveRows();
        const int plies = static_cast<int>(game_.history().size());

        if (lastSearch_)
        {
            // "depth 9  nodes 1,234,567  eval +0.35" for the engine's last
            // move (eval from white's view).
            drawText(g, searchInfoLabel(*lastSearch_), smallFont_.get(), kTextSecondary,
                     RectF(card.X + pad, card.Y, card.Width - 2.0f * pad, headerHeight),
                     Gdiplus::StringAlignmentFar);
        }
        else if (plies > 0)
        {
            const int fullMoves = (plies + 1) / 2;
            drawText(g, std::to_wstring(fullMoves) + (fullMoves == 1 ? L" move" : L" moves"),
                     smallFont_.get(), kTextMuted,
                     RectF(card.X + pad, card.Y, card.Width - 2.0f * pad, headerHeight),
                     Gdiplus::StringAlignmentFar);
        }

        Gdiplus::SolidBrush divider(kDivider);
        g.FillRectangle(&divider, RectF(card.X, card.Y + headerHeight - 1.0f, card.Width, 1.0f));

        drawOpeningStrip(g);
        const RectF &strip = layout_.openingStrip;
        g.FillRectangle(&divider, RectF(card.X, strip.Y + strip.Height - 1.0f, card.Width, 1.0f));

        const RectF &area = layout_.movesArea;

        if (rows.empty())
        {
            drawText(g, L"No moves yet", bodyFont_.get(), kTextMuted, area,
                     Gdiplus::StringAlignmentCenter);
            return;
        }

        const Gdiplus::GraphicsState state = g.Save();
        g.IntersectClip(area);

        const float rowHeight = scalef(kMoveRowHeight);
        const float numberWidth = scalef(46.0f);
        const float columnWidth = (area.Width - 2.0f * pad - numberWidth) / 2.0f;
        // The highlighted move is the one that led to the shown position
        // (the last move unless an older position is being viewed).
        const int lastIndex = nav_.viewedMoveIndex(plies);

        Gdiplus::SolidBrush altBrush(kCardAlt);

        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            const float y = area.Y + static_cast<float>(i) * rowHeight - moveScroll_;

            if (y + rowHeight < area.Y || y > area.Y + area.Height)
            {
                continue;
            }

            const MoveRow &row = rows[i];

            if (i % 2 == 1)
            {
                g.FillRectangle(&altBrush, RectF(area.X, y, area.Width, rowHeight));
            }

            drawText(g, std::to_wstring(row.number) + L".", bodyFont_.get(), kTextMuted,
                     RectF(area.X + pad, y, numberWidth, rowHeight),
                     Gdiplus::StringAlignmentNear);

            auto drawCell = [&](const std::wstring &text, int index, float x)
            {
                if (text.empty())
                {
                    return;
                }

                const bool current = index == lastIndex;
                const Gdiplus::Font *font = current ? bodyBoldFont_.get() : bodyFont_.get();

                if (current)
                {
                    Gdiplus::RectF bounds;
                    g.MeasureString(text.c_str(), static_cast<INT>(text.size()), font,
                                    Gdiplus::PointF(0.0f, 0.0f), &bounds);

                    const RectF pill(
                        x - scalef(6.0f),
                        y + scalef(4.0f),
                        std::min(bounds.Width + scalef(10.0f), columnWidth),
                        rowHeight - scalef(8.0f));

                    fillRoundedRect(g, pill, scalef(4.0f), kSelectionPill);
                }

                drawText(g, text, font, current ? kTextPrimary : Color(255, 222, 221, 218),
                         RectF(x, y, columnWidth, rowHeight),
                         Gdiplus::StringAlignmentNear);

                // Classification badge right after the move text.
                if (const std::optional<search::MoveClass> cls = classificationAt(index))
                {
                    Gdiplus::RectF bounds;
                    g.MeasureString(text.c_str(), static_cast<INT>(text.size()), font,
                                    Gdiplus::PointF(0.0f, 0.0f), &bounds);

                    const float radius = rowHeight * 0.26f;
                    const float cx = std::min(x + bounds.Width + scalef(4.0f) + radius,
                                              x + columnWidth - radius - scalef(2.0f));
                    drawClassBadge(g, cx, y + rowHeight / 2.0f, radius, *cls);
                }
            };

            const float whiteX = area.X + pad + numberWidth;
            drawCell(row.white, row.whiteIndex, whiteX);
            drawCell(row.black, row.blackIndex, whiteX + columnWidth);
        }

        // Thin scroll indicator when the list overflows.
        const float content = static_cast<float>(rows.size()) * rowHeight;

        if (content > area.Height + 0.5f)
        {
            const float thumbHeight = std::max(scalef(24.0f), area.Height * area.Height / content);
            const float maxScroll = content - area.Height;
            const float thumbY = area.Y + (area.Height - thumbHeight) * (moveScroll_ / maxScroll);

            fillRoundedRect(g,
                            RectF(area.X + area.Width - scalef(7.0f), thumbY, scalef(4.0f), thumbHeight),
                            scalef(2.0f), Color(70, 255, 255, 255));
        }

        g.Restore(state);
    }

    void ChessApp::drawFenCard(Gdiplus::Graphics &g)
    {
        const RectF &card = layout_.fenCard;
        fillRoundedRect(g, card, scalef(10.0f), kCard);

        const float pad = scalef(14.0f);

        drawText(g, L"Position (FEN)", bodyBoldFont_.get(), kTextPrimary,
                 RectF(card.X + pad, card.Y + pad - scalef(2.0f), card.Width - 2.0f * pad, scalef(22.0f)),
                 Gdiplus::StringAlignmentNear, Gdiplus::StringAlignmentNear);

        drawText(g, L"Enter to load", smallFont_.get(), kTextMuted,
                 RectF(card.X + pad, card.Y + pad - scalef(1.0f), card.Width - 2.0f * pad, scalef(22.0f)),
                 Gdiplus::StringAlignmentFar, Gdiplus::StringAlignmentNear);

        const bool focused = fenEdit_ != nullptr && GetFocus() == fenEdit_;

        fillRoundedRect(g, layout_.fenBox, scalef(6.0f), kInput);
        strokeRoundedRect(g, inflated(layout_.fenBox, -0.5f), scalef(6.0f),
                          focused ? kPrimary : kInputBorder,
                          focused ? scalef(1.5f) : 1.0f);

        drawButton(g, buttons_[static_cast<int>(ButtonId::CopyFen)]);
        drawButton(g, buttons_[static_cast<int>(ButtonId::LoadFen)]);
    }

    void ChessApp::drawButton(Gdiplus::Graphics &g, const Button &button)
    {
        const bool enabled = isButtonEnabled(button.id);
        const bool hovered = enabled && hoveredButton_ && *hoveredButton_ == button.id;
        const bool pressed = hovered && pressedButton_ && *pressedButton_ == button.id;

        const float radius = scalef(8.0f);
        const float depth = scalef(3.0f);

        RectF face(button.rect.X, button.rect.Y, button.rect.Width, button.rect.Height - depth);
        const RectF shadow(button.rect.X, button.rect.Y + depth, button.rect.Width, button.rect.Height - depth);

        const Color base = button.primary ? kPrimary : kButton;
        const Color hover = button.primary ? kPrimaryHover : kButtonHover;
        const Color edge = button.primary ? kPrimaryShadow : kButtonShadow;

        if (pressed)
        {
            face.Y += depth * 0.67f;
        }

        fillRoundedRect(g, shadow, radius, edge);
        fillRoundedRect(g, face, radius, hovered ? hover : base);

        std::wstring label;

        switch (button.id)
        {
        case ButtonId::NewGame:
            label = L"New game";
            break;
        case ButtonId::Undo:
            label = L"Undo";
            break;
        case ButtonId::Flip:
            label = L"Flip board";
            break;
        case ButtonId::Theme:
            label = std::wstring(L"Board: ") + kThemes[themeIndex_ % kThemeCount].name;
            break;
        case ButtonId::CopyFen:
            label = showCopied_ ? L"Copied!" : L"Copy";
            break;
        case ButtonId::LoadFen:
            label = L"Load";
            break;
        case ButtonId::Opponent:
            label = !vsEngine_    ? L"Opponent: Human"
                    : engineNnue_ ? L"Opponent: NNUE"
                                  : L"Opponent: Basic search";
            break;
        case ButtonId::ThinkTime:
            label = thinkTimeLabel(engineMoveTimeMs_);
            break;
        case ButtonId::Classify:
            label = classifyMoves_ ? L"Classify: On" : L"Classify: Off";
            break;
        case ButtonId::Variety:
            label = varietyLabel(engineVarietyCp_);
            break;
        default:
            break;
        }

        drawText(g, label, buttonFont_.get(),
                 enabled ? kTextPrimary : Color(90, 255, 255, 255),
                 face, Gdiplus::StringAlignmentCenter);
    }

    // --------------------------------------------------------------------
    // Input
    // --------------------------------------------------------------------

    std::optional<ChessApp::ButtonId> ChessApp::buttonAt(int x, int y) const
    {
        for (const Button &button : buttons_)
        {
            if (contains(button.rect, x, y))
            {
                return button.id;
            }
        }

        return std::nullopt;
    }

    bool ChessApp::isButtonEnabled(ButtonId id) const
    {
        if (id == ButtonId::Undo)
        {
            return game_.canUndo();
        }

        return true;
    }

    void ChessApp::activateButton(ButtonId id)
    {
        switch (id)
        {
        case ButtonId::NewGame:
            newGame();
            break;
        case ButtonId::Undo:
            undoMove();
            break;
        case ButtonId::Flip:
            flipBoard();
            break;
        case ButtonId::Theme:
            cycleTheme();
            break;
        case ButtonId::CopyFen:
            copyFen();
            break;
        case ButtonId::LoadFen:
            loadFenFromEdit();
            break;
        case ButtonId::Opponent:
            toggleOpponent();
            break;
        case ButtonId::ThinkTime:
            cycleThinkTime();
            break;
        case ButtonId::Classify:
            toggleClassifiers();
            break;
        case ButtonId::Variety:
            cycleVariety();
            break;
        default:
            break;
        }
    }

    void ChessApp::onMouseDown(int x, int y)
    {
        mouse_ = POINT{x, y};

        if (const std::optional<ButtonId> button = buttonAt(x, y))
        {
            if (isButtonEnabled(*button))
            {
                pressedButton_ = button;
                hoveredButton_ = button;
                SetCapture(window_);
                invalidatePanel();
            }

            return;
        }

        if (contains(layout_.movesArea, x, y))
        {
            // Clicking a move shows the position right after it (view
            // only); clicking the last move returns to the live position.
            if (const std::optional<int> index = moveIndexAt(x, y))
            {
                const chess::Position before = shownGame().position();

                if (nav_.selectMove(*index, livePlies()))
                {
                    showNavigation(before);
                }
            }

            return;
        }

        if (gameOverOverlayVisible())
        {
            if (contains(overlayButton_, x, y))
            {
                newGame();
            }
            else if (contains(layout_.board, x, y))
            {
                gameOverDismissed_ = true;
                overlayButtonHovered_ = false;
                invalidateBoard();
            }

            return;
        }

        if (promotion_)
        {
            handlePromotionClick(x, y);
            return;
        }

        const chess::Square square = squareAt(x, y);

        if (!chess::isValidSquare(square))
        {
            if (chess::isValidSquare(selectedSquare_))
            {
                selectedSquare_ = chess::NoSquare;
                invalidateBoard();
            }

            return;
        }

        if (!isInteractive())
        {
            return;
        }

        finishAnimation();

        if (chess::isValidSquare(selectedSquare_) &&
            square != selectedSquare_ &&
            tryMove(selectedSquare_, square, std::nullopt))
        {
            return;
        }

        if (isOwnPiece(square))
        {
            drag_ = DragState{};
            drag_.pressed = true;
            drag_.wasSelected = selectedSquare_ == square;
            drag_.from = square;
            drag_.press = POINT{x, y};
            drag_.cursor = POINT{x, y};

            selectedSquare_ = square;
            SetCapture(window_);
            invalidateBoard();
            return;
        }

        selectedSquare_ = chess::NoSquare;
        invalidateBoard();
    }

    void ChessApp::onMouseMove(int x, int y)
    {
        mouse_ = POINT{x, y};

        if (drag_.pressed)
        {
            drag_.cursor = POINT{x, y};

            const int threshold = scale(4);

            if (!drag_.dragging &&
                (std::abs(x - drag_.press.x) > threshold ||
                 std::abs(y - drag_.press.y) > threshold))
            {
                drag_.dragging = true;
            }

            if (drag_.dragging)
            {
                invalidateBoard();
            }

            return;
        }

        const std::optional<ButtonId> hovered = buttonAt(x, y);

        if (hovered != hoveredButton_)
        {
            hoveredButton_ = hovered;
            invalidatePanel();
        }

        const bool overlayHovered = gameOverOverlayVisible() && contains(overlayButton_, x, y);

        if (overlayHovered != overlayButtonHovered_)
        {
            overlayButtonHovered_ = overlayHovered;
            invalidateBoard();
        }

        if (promotion_)
        {
            invalidateBoard();
        }
    }

    void ChessApp::onMouseUp(int x, int y)
    {
        mouse_ = POINT{x, y};

        if (pressedButton_)
        {
            const ButtonId id = *pressedButton_;
            pressedButton_.reset();
            ReleaseCapture();

            const std::optional<ButtonId> released = buttonAt(x, y);

            if (released && *released == id && isButtonEnabled(id))
            {
                activateButton(id);
            }

            hoveredButton_ = released;
            invalidatePanel();
            return;
        }

        if (!drag_.pressed)
        {
            return;
        }

        const DragState drag = drag_;
        drag_ = DragState{};
        ReleaseCapture();

        if (drag.dragging)
        {
            const float half = layout_.square / 2.0f;
            const float cx = std::clamp(static_cast<float>(x), layout_.board.X,
                                        layout_.board.X + layout_.board.Width);
            const float cy = std::clamp(static_cast<float>(y), layout_.board.Y,
                                        layout_.board.Y + layout_.board.Height);
            const BoardPoint dropPoint = toBoardPoint(cx - half, cy - half);

            const chess::Square target = squareAt(x, y);

            if (chess::isValidSquare(target) &&
                target != drag.from &&
                tryMove(drag.from, target, dropPoint))
            {
                return;
            }

            // Illegal drop: glide back to where the piece came from.
            startSnapBack(drag.from, dropPoint);
            return;
        }

        // A plain click on an already selected piece toggles the selection.
        if (drag.wasSelected)
        {
            selectedSquare_ = chess::NoSquare;
        }

        invalidateBoard();
    }

    void ChessApp::onMouseWheel(int x, int y, int delta)
    {
        if (!contains(layout_.movesCard, x, y))
        {
            return;
        }

        const float rowHeight = scalef(kMoveRowHeight);
        const float content = static_cast<float>(moveRows().size()) * rowHeight;
        const float maxScroll = std::max(0.0f, content - layout_.movesArea.Height);

        moveScroll_ = std::clamp(
            moveScroll_ - static_cast<float>(delta) / WHEEL_DELTA * rowHeight * 2.0f,
            0.0f,
            maxScroll);

        invalidatePanel();
    }

    bool ChessApp::onSetCursor()
    {
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(window_, &point);

        const int x = point.x;
        const int y = point.y;

        LPCWSTR cursor = nullptr;

        if (drag_.dragging || pressedButton_)
        {
            cursor = IDC_HAND;
        }
        else if (const std::optional<ButtonId> button = buttonAt(x, y))
        {
            cursor = isButtonEnabled(*button) ? IDC_HAND : nullptr;
        }
        else if (contains(layout_.fenBox, x, y))
        {
            cursor = IDC_IBEAM;
        }
        else if (moveIndexAt(x, y))
        {
            cursor = IDC_HAND;
        }
        else if (gameOverOverlayVisible())
        {
            cursor = contains(overlayButton_, x, y) ? IDC_HAND : nullptr;
        }
        else if (promotion_)
        {
            cursor = promotionChoiceAt(x, y) ? IDC_HAND : nullptr;
        }
        else if (isInteractive())
        {
            const chess::Square square = squareAt(x, y);

            if (chess::isValidSquare(square) &&
                (isOwnPiece(square) ||
                 (chess::isValidSquare(selectedSquare_) &&
                  !movesBetween(selectedSquare_, square).empty())))
            {
                cursor = IDC_HAND;
            }
        }

        if (cursor == nullptr)
        {
            return false;
        }

        SetCursor(LoadCursorW(nullptr, cursor));
        return true;
    }

    void ChessApp::onKeyDown(WPARAM key)
    {
        const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

        if (control && key == 'Z')
        {
            undoMove();
        }
        else if (control && key == 'N')
        {
            newGame();
        }
        else if (!control && key == 'F')
        {
            flipBoard();
        }
        else if (key == VK_LEFT || key == VK_RIGHT ||
                 key == VK_HOME || key == VK_END)
        {
            const int plies = livePlies();
            const chess::Position before = shownGame().position();
            bool changed = false;

            switch (key)
            {
            case VK_LEFT:
                changed = nav_.stepBack(plies);
                break;
            case VK_RIGHT:
                changed = nav_.stepForward(plies);
                break;
            case VK_HOME:
                changed = nav_.goToStart(plies);
                break;
            default:
                changed = nav_.goToLatest(plies);
                break;
            }

            if (changed)
            {
                showNavigation(before);
            }
        }
        else if (key == VK_ESCAPE)
        {
            if (gameOverOverlayVisible())
            {
                gameOverDismissed_ = true;
                invalidateBoard();
            }
            else
            {
                cancelInteraction();
            }
        }
    }

    void ChessApp::cancelInteraction()
    {
        if (drag_.pressed)
        {
            drag_ = DragState{};
            ReleaseCapture();
        }

        promotion_.reset();
        selectedSquare_ = chess::NoSquare;
        invalidateBoard();
    }

    bool ChessApp::handlePromotionClick(int x, int y)
    {
        if (!promotion_)
        {
            return false;
        }

        const std::optional<int> choice = promotionChoiceAt(x, y);
        const PendingPromotion pending = *promotion_;
        promotion_.reset();

        if (choice)
        {
            const chess::PieceType type = kPromotionChoices[*choice];

            for (const chess::Move &move : movesBetween(pending.from, pending.to))
            {
                if (move.promotion == type)
                {
                    playMove(move, pending.dropPoint);
                    return true;
                }
            }
        }

        selectedSquare_ = chess::NoSquare;
        invalidateBoard();
        return true;
    }

    // --------------------------------------------------------------------
    // Game actions
    // --------------------------------------------------------------------

    bool ChessApp::isInteractive() const
    {
        // No new moves while an older position is shown.
        return !isTerminal(game_.status()) && !(vsEngine_ && isEngineTurn()) &&
               !isBrowsing();
    }

    bool ChessApp::isOwnPiece(chess::Square square) const
    {
        if (!chess::isValidSquare(square))
        {
            return false;
        }

        const chess::Piece piece = game_.position().pieceAt(square);
        return !piece.isEmpty() && piece.color == game_.sideToMove();
    }

    std::vector<chess::Move> ChessApp::movesBetween(
        chess::Square from,
        chess::Square to) const
    {
        std::vector<chess::Move> moves;

        for (const chess::Move &move : game_.legalMoves())
        {
            if (move.from == from && move.to == to)
            {
                moves.push_back(move);
            }
        }

        return moves;
    }

    bool ChessApp::tryMove(
        chess::Square from,
        chess::Square to,
        std::optional<BoardPoint> dropPoint)
    {
        if (!nav_.canPlayMove(livePlies()))
        {
            return false;
        }

        const std::vector<chess::Move> candidates = movesBetween(from, to);

        if (candidates.empty())
        {
            return false;
        }

        if (candidates.size() == 1)
        {
            playMove(candidates.front(), dropPoint);
            return true;
        }

        // Several moves between the same squares means a promotion.
        promotion_ = PendingPromotion{from, to, dropPoint};
        selectedSquare_ = from;
        invalidateBoard();
        return true;
    }

    void ChessApp::playMove(
        const chess::Move &move,
        std::optional<BoardPoint> dropPoint,
        bool humanMove)
    {
        // Human moves only reach here on the latest position. An engine
        // reply can arrive while an older position is shown: it is appended
        // to the live game and the view stays where it is.
        const bool browsing = isBrowsing();
        const chess::Position before = game_.position();
        const int ply = livePlies();

        if (!game_.makeMove(move))
        {
            return;
        }

        if (classifyMoves_ && humanMove)
        {
            // Opening book first: a move that keeps the game in book is
            // labelled Book at once and never searched or judged by eval.
            const search::BookTrace book = bookTrace(game_);
            const std::size_t index = static_cast<std::size_t>(ply);

            if (index < book.moveInBook.size() && book.moveInBook[index])
            {
                if (classifications_.size() <= index)
                {
                    classifications_.resize(index + 1);
                }

                classifications_[index] = search::MoveClass::Book;
            }
            else
            {
                queueClassification(ply, before, move);
            }
        }

        if (!browsing)
        {
            selectedSquare_ = chess::NoSquare;
            promotion_.reset();

            startTransition(
                before,
                game_.position(),
                dropPoint ? kDropDurationMs : kMoveDurationMs,
                move.from,
                dropPoint);
        }

        onGameChanged();
    }

    void ChessApp::newGame()
    {
        const chess::Position before = shownGame().position();

        cancelEngine();
        cancelInteraction();
        nav_.followLatest();
        game_.reset();
        cancelClassifications();
        lastSearch_.reset();
        startFen_ = game_.getFEN();
        gameOverDismissed_ = false;

        if (engine_.running())
        {
            engine_.send("ucinewgame");
        }

        startTransition(before, game_.position(), kResetDurationMs);
        onGameChanged();
    }

    void ChessApp::undoMove()
    {
        const chess::Position before = shownGame().position();

        cancelEngine();

        if (!game_.undo())
        {
            return;
        }

        lastSearch_.reset();

        // Undo always changes the live game, so show the latest position.
        nav_.followLatest();

        // Against the engine take back the engine's reply as well, so it is
        // the human's turn again.
        if (vsEngine_ && isEngineTurn() && game_.canUndo())
        {
            game_.undo();
        }

        trimClassifications();

        cancelInteraction();
        gameOverDismissed_ = false;

        startTransition(before, game_.position(), kMoveDurationMs);
        onGameChanged();
    }

    void ChessApp::flipBoard()
    {
        // The engine plays the top side, so flipping swaps sides with it.
        cancelEngine();
        cancelInteraction();
        flipped_ = !flipped_;
        boardCacheValid_ = false;
        InvalidateRect(window_, nullptr, FALSE);
        maybeStartEngine();
    }

    void ChessApp::cycleTheme()
    {
        themeIndex_ = (themeIndex_ + 1) % kThemeCount;
        boardCacheValid_ = false;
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
        const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);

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

        showCopied_ = true;
        SetTimer(window_, kCopiedTimer, 1200, nullptr);
        invalidatePanel();
    }

    void ChessApp::loadFenFromEdit()
    {
        if (fenEdit_ == nullptr)
        {
            return;
        }

        const int length = GetWindowTextLengthW(fenEdit_);

        std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');

        const int copied = GetWindowTextW(fenEdit_, text.data(), length + 1);

        text.resize(static_cast<std::size_t>(std::max(0, copied)));

        if (text.empty())
        {
            return;
        }

        const chess::Position before = shownGame().position();

        cancelEngine();

        try
        {
            game_.loadFEN(toUtf8(text));
            cancelClassifications();
            startFen_ = game_.getFEN();
            lastSearch_.reset();
            nav_.followLatest();
        }
        catch (const std::exception &error)
        {
            MessageBoxW(
                window_,
                toWide(error.what()).c_str(),
                L"Invalid FEN",
                MB_OK | MB_ICONERROR);
            return;
        }

        cancelInteraction();
        gameOverDismissed_ = false;
        SetFocus(window_);

        startTransition(before, game_.position(), kResetDurationMs);
        onGameChanged();
    }

    void ChessApp::onGameChanged()
    {
        if (fenEdit_ != nullptr && GetFocus() != fenEdit_)
        {
            const std::wstring fen = toWide(game_.getFEN());
            SetWindowTextW(fenEdit_, fen.c_str());
        }

        // While browsing keep the list where the user is looking.
        if (!isBrowsing())
        {
            scrollMovesToEnd();
        }

        overlayButtonHovered_ = false;

        if (window_ != nullptr)
        {
            InvalidateRect(window_, nullptr, FALSE);
        }

        maybeStartEngine();
    }

    // --------------------------------------------------------------------
    // Move navigation
    // --------------------------------------------------------------------

    int ChessApp::livePlies() const
    {
        return static_cast<int>(game_.history().size());
    }

    bool ChessApp::isBrowsing() const
    {
        return nav_.isBrowsing(livePlies());
    }

    const chess::Game &ChessApp::shownGame() const
    {
        return isBrowsing() ? viewGame_ : game_;
    }

    // Called after nav_ changed the shown ply; `before` is the position
    // that was on the board.
    void ChessApp::showNavigation(const chess::Position &before)
    {
        cancelInteraction();

        if (isBrowsing())
        {
            viewGame_ = gameAtPly(startFen_, game_.history(), nav_.viewedPly(livePlies()));
            scrollMoveIntoView(nav_.viewedMoveIndex(livePlies()));
        }
        else
        {
            scrollMovesToEnd();
        }

        overlayButtonHovered_ = false;
        startTransition(before, shownGame().position(), kMoveDurationMs);

        if (window_ != nullptr)
        {
            InvalidateRect(window_, nullptr, FALSE);
        }
    }

    void ChessApp::returnToLatest()
    {
        if (!isBrowsing())
        {
            return;
        }

        const chess::Position before = shownGame().position();
        nav_.followLatest();
        showNavigation(before);
    }

    std::optional<int> ChessApp::moveIndexAt(int x, int y) const
    {
        const RectF &area = layout_.movesArea;

        if (!contains(area, x, y))
        {
            return std::nullopt;
        }

        // Same geometry as drawMovesCard.
        const float rowHeight = scalef(kMoveRowHeight);
        const float pad = scalef(14.0f);
        const float numberWidth = scalef(46.0f);
        const float columnWidth = (area.Width - 2.0f * pad - numberWidth) / 2.0f;
        const float whiteX = area.X + pad + numberWidth;

        const float offset = static_cast<float>(y) - area.Y + moveScroll_;

        if (offset < 0.0f || rowHeight <= 0.0f)
        {
            return std::nullopt;
        }

        const std::vector<MoveRow> rows = moveRows();
        const std::size_t row = static_cast<std::size_t>(offset / rowHeight);

        if (row >= rows.size())
        {
            return std::nullopt;
        }

        const float fx = static_cast<float>(x);
        const float cellStart = whiteX - scalef(6.0f);
        int index = -1;

        if (fx >= cellStart && fx < cellStart + columnWidth)
        {
            index = rows[row].whiteIndex;
        }
        else if (fx >= cellStart + columnWidth)
        {
            index = rows[row].blackIndex;
        }

        if (index < 0)
        {
            return std::nullopt;
        }

        return index;
    }

    void ChessApp::scrollMoveIntoView(int moveIndex)
    {
        const float rowHeight = scalef(kMoveRowHeight);
        const std::vector<MoveRow> rows = moveRows();
        const float content = static_cast<float>(rows.size()) * rowHeight;
        const float maxScroll = std::max(0.0f, content - layout_.movesArea.Height);

        int rowIndex = 0;

        for (std::size_t i = 0; i < rows.size(); ++i)
        {
            if (rows[i].whiteIndex == moveIndex || rows[i].blackIndex == moveIndex)
            {
                rowIndex = static_cast<int>(i);
                break;
            }
        }

        const float top = static_cast<float>(rowIndex) * rowHeight;

        if (top < moveScroll_)
        {
            moveScroll_ = top;
        }
        else if (top + rowHeight > moveScroll_ + layout_.movesArea.Height)
        {
            moveScroll_ = top + rowHeight - layout_.movesArea.Height;
        }

        moveScroll_ = std::clamp(moveScroll_, 0.0f, maxScroll);
    }

    // --------------------------------------------------------------------
    // Engine opponent
    // --------------------------------------------------------------------

    void ChessApp::toggleOpponent()
    {
        cancelEngine();
        cancelInteraction();
        returnToLatest();
        engineNotice_.clear();
        lastSearch_.reset();

        // Human -> Basic search -> NNUE -> Human.
        if (vsEngine_ && engineNnue_)
        {
            vsEngine_ = false;
            engineNnue_ = false;
            InvalidateRect(window_, nullptr, FALSE);
            return;
        }

        const bool withNnue = vsEngine_;
        vsEngine_ = false;
        engineNnue_ = false;

        if (!startEngine(withNnue))
        {
            InvalidateRect(window_, nullptr, FALSE);
            return;
        }

        vsEngine_ = true;
        engineNnue_ = withNnue;
        InvalidateRect(window_, nullptr, FALSE);
        maybeStartEngine();
    }

    void ChessApp::cycleThinkTime()
    {
        // Only changes the value: it never starts or stops a search and
        // leaves the browsed position alone. A search already running keeps
        // its old time; the new one is used from the next engine move.
        engineMoveTimeMs_ = nextThinkTimeMs(engineMoveTimeMs_);
        invalidatePanel();
    }

    void ChessApp::cycleVariety()
    {
        // Like Think: only changes the value, which is sent to the engine
        // (MoveVarietyCp) right before its next move. The move classifier
        // is not affected: it runs its own in-process searches and always
        // judges against the engine's true best move.
        engineVarietyCp_ = nextVarietyCp(engineVarietyCp_);
        invalidatePanel();
    }

    bool ChessApp::startEngine(bool withNnue)
    {
        // A fresh process for every engine mode, so a net loaded for the
        // NNUE mode can never leak into "Basic search" (piece-square eval,
        // the engine default).
        engine_.shutdown();
        // A fresh process starts with MoveVarietyCp 0 (off).
        engineVarietySent_ = 0;

        const std::wstring path = defaultEnginePath();
        std::string error;

        if (!engine_.start(path, error))
        {
            const std::wstring message =
                L"Could not start the basic_search engine:\n" + path +
                L"\n\n" + toWide(error) +
                L"\n\nBuild the basic_search target; it must be next to "
                L"chess_engine.exe.";
            MessageBoxW(window_, message.c_str(), L"Engine not available",
                        MB_OK | MB_ICONERROR);
            return false;
        }

        if (withNnue)
        {
            // EvalFile must be an absolute path: a relative one is resolved
            // against the engine's working directory and, when not found,
            // the engine silently plays with the piece-square evaluation.
            const std::wstring net = defaultNnuePath();
            std::string info;

            if (net.empty() || !engine_.loadEvalFile(toUtf8(net), info))
            {
                engine_.shutdown();
                engineNotice_ = L"NNUE net failed to load";

                const std::wstring detail =
                    net.empty()
                        ? std::wstring(L"nets/nn_hka512_v1.nnue was not found next to "
                                       L"chess_engine.exe or in its parent folders.")
                        : L"Net: " + net + L"\n\nEngine said:\n" + toWide(info);
                const std::wstring message =
                    L"The NNUE opponent is not available.\n\n" + detail +
                    L"\n\nNot playing: the engine would only fall back to the "
                    L"piece-square evaluation.";
                MessageBoxW(window_, message.c_str(), L"NNUE net not loaded",
                            MB_OK | MB_ICONERROR);
                return false;
            }
        }

        engine_.send("ucinewgame");
        return true;
    }

    chess::Color ChessApp::engineColor() const
    {
        return flipped_ ? chess::Color::White : chess::Color::Black;
    }

    bool ChessApp::isEngineTurn() const
    {
        return game_.sideToMove() == engineColor();
    }

    std::string ChessApp::enginePositionCommand() const
    {
        std::string command = "position fen " + startFen_;

        if (!game_.history().empty())
        {
            command += " moves";

            for (const chess::MoveRecord &record : game_.history())
            {
                command += " " + chess::moveToUci(record.move);
            }
        }

        return command;
    }

    void ChessApp::maybeStartEngine()
    {
        if (!vsEngine_ || engineThinking_ || !engine_.running() ||
            isTerminal(game_.status()) || !isEngineTurn())
        {
            return;
        }

        if (engineThread_.joinable())
        {
            engineThread_.join();
        }

        const unsigned generation = engineGeneration_;
        const std::string position = enginePositionCommand();
        const std::string go = goMoveTimeCommand(engineMoveTimeMs_);
        // Only sent when the Variety setting changed since the engine last
        // got it (never with Variety left Off).
        std::string variety;

        if (engineVarietyCp_ != engineVarietySent_)
        {
            variety = varietyOptionCommand(engineVarietyCp_);
            engineVarietySent_ = engineVarietyCp_;
        }

        const HWND window = window_;
        // The UCI score is from the searching side's view; the GUI shows it
        // from white's view.
        const bool searcherIsWhite = game_.sideToMove() == chess::Color::White;

        engineThinking_ = true;
        engineThread_ = std::thread([this, generation, position, go, variety, window, searcherIsWhite]
        {
            if (!variety.empty())
            {
                engine_.send(variety);
            }

            SearchInfo info;
            info.depth = -1;
            const std::string move = engine_.bestMove(position, go, &info);

            {
                std::lock_guard<std::mutex> lock(engineMutex_);
                engineResult_ = move;
                engineResultInfo_ =
                    info.depth >= 0 ? std::optional<SearchInfo>(toWhiteView(info, searcherIsWhite))
                                    : std::nullopt;
                engineResultGeneration_ = generation;
            }

            PostMessageW(window, kEngineMoveMessage, 0, 0);
        });

        invalidatePanel();
    }

    void ChessApp::cancelEngine()
    {
        if (engineThinking_)
        {
            ++engineGeneration_;
            engine_.send("stop");
        }

        if (engineThread_.joinable())
        {
            engineThread_.join();
        }

        engineThinking_ = false;

        std::lock_guard<std::mutex> lock(engineMutex_);
        engineResult_.reset();
        engineResultInfo_.reset();
    }

    void ChessApp::onEngineMove()
    {
        std::optional<std::string> result;
        std::optional<SearchInfo> info;
        unsigned generation = 0;

        {
            std::lock_guard<std::mutex> lock(engineMutex_);
            result.swap(engineResult_);
            info.swap(engineResultInfo_);
            generation = engineResultGeneration_;
        }

        if (!result)
        {
            return; // Already handled or cancelled.
        }

        if (engineThread_.joinable())
        {
            engineThread_.join();
        }

        engineThinking_ = false;

        if (generation != engineGeneration_ || !vsEngine_)
        {
            maybeStartEngine();
            return;
        }

        const std::optional<chess::Move> move =
            result->empty() ? std::nullopt
                            : chess::parseUciMove(game_.position(), *result);

        if (!move || !game_.isLegalMove(*move))
        {
            vsEngine_ = false;
            engineNnue_ = false;
            engine_.shutdown();
            const std::wstring message =
                L"basic_search did not return a legal move (got \"" +
                toWide(*result) + L"\"). Switched back to a human opponent.";
            MessageBoxW(window_, message.c_str(), L"Engine error",
                        MB_OK | MB_ICONWARNING);
            InvalidateRect(window_, nullptr, FALSE);
            return;
        }

        lastSearch_ = info;
        playMove(*move, std::nullopt, false);
    }

    // --------------------------------------------------------------------
    // Move classifier (human moves, "Classify" button, default off)
    // --------------------------------------------------------------------

    void ChessApp::toggleClassifiers()
    {
        classifyMoves_ = !classifyMoves_;

        if (!classifyMoves_)
        {
            // Off: stop the worker and forget every label, so the app is
            // exactly as without the feature. Switching on again classifies
            // the moves played from then on.
            cancelClassifications();
            stopClassifier();
        }

        InvalidateRect(window_, nullptr, FALSE);
    }

    void ChessApp::queueClassification(
        int ply,
        const chess::Position &before,
        const chess::Move &move)
    {
        ClassifyJob job;
        job.generation = classifyGeneration_;
        job.ply = ply;
        job.before = before;
        job.move = move;

        // Positions before `before` since the last capture or pawn move,
        // for repetition detection in the classification searches.
        chess::Position position = chess::Position::fromFEN(startFen_);
        const std::vector<chess::MoveRecord> &records = game_.history();

        for (const chess::MoveRecord &record : records)
        {
            job.line.push_back(record.move);

            if (static_cast<int>(job.line.size()) > ply)
            {
                break;
            }
        }

        for (int i = 0; i < ply && i < static_cast<int>(records.size()); ++i)
        {
            job.history.push_back(position);
            position.makeMove(records[static_cast<std::size_t>(i)].move);

            if (position.halfmoveClock() == 0)
            {
                job.history.clear();
            }
        }

        if (!classifyThread_.joinable())
        {
            {
                std::lock_guard<std::mutex> lock(classifyMutex_);
                classifyQuit_ = false;
            }

            classifyThread_ = std::thread([this] { classifierLoop(); });
        }

        {
            std::lock_guard<std::mutex> lock(classifyMutex_);
            classifyQueue_.push_back(std::move(job));
        }

        classifyWake_.notify_one();
    }

    void ChessApp::classifierLoop()
    {
        const HWND window = window_;

        for (;;)
        {
            ClassifyJob job;

            {
                std::unique_lock<std::mutex> lock(classifyMutex_);
                classifyWake_.wait(lock, [this]
                                   { return classifyQuit_ || !classifyQueue_.empty(); });

                if (classifyQuit_)
                {
                    return;
                }

                job = std::move(classifyQueue_.front());
                classifyQueue_.pop_front();
                classifyAbort_ = false;
            }

            // 1 or 2 fixed-depth searches (search::kClassifyDepth) in this
            // process; this thread is the only user of the search in the GUI.
            search::AnalyzeLimits limits;
            limits.stop = &classifyAbort_;
            const search::MoveAnalysis analysis =
                search::analyzeMove(job.before, job.move, job.history, limits);

            {
                std::lock_guard<std::mutex> lock(classifyMutex_);
                ClassifyDone done;
                done.generation = job.generation;
                done.ply = job.ply;
                done.line = std::move(job.line);
                done.ok = analysis.ok;
                done.cls = analysis.result.cls;
                classifyDone_.push_back(done);
            }

            PostMessageW(window, kClassifyDoneMessage, 0, 0);
        }
    }

    void ChessApp::cancelClassifications()
    {
        ++classifyGeneration_;

        {
            std::lock_guard<std::mutex> lock(classifyMutex_);
            classifyQueue_.clear();
            classifyDone_.clear();
            classifyAbort_ = true; // abandons the running analysis
        }

        classifications_.clear();
    }

    void ChessApp::stopClassifier()
    {
        if (!classifyThread_.joinable())
        {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(classifyMutex_);
            classifyQuit_ = true;
            classifyQueue_.clear();
            classifyAbort_ = true;
        }

        classifyWake_.notify_all();
        classifyThread_.join();

        std::lock_guard<std::mutex> lock(classifyMutex_);
        classifyQuit_ = false;
        classifyDone_.clear();
    }

    void ChessApp::onClassificationDone()
    {
        std::vector<ClassifyDone> done;

        {
            std::lock_guard<std::mutex> lock(classifyMutex_);
            done.swap(classifyDone_);
        }

        const std::vector<chess::MoveRecord> &records = game_.history();
        bool changed = false;

        for (const ClassifyDone &result : done)
        {
            // Dropped when cancelled, switched off, or when the game no
            // longer has the same moves up to this one (undo, other line).
            if (!result.ok || !classifyMoves_ || result.generation != classifyGeneration_ ||
                result.ply < 0 || result.ply >= static_cast<int>(records.size()) ||
                result.line.size() != static_cast<std::size_t>(result.ply) + 1)
            {
                continue;
            }

            bool sameLine = true;

            for (std::size_t i = 0; i < result.line.size(); ++i)
            {
                if (!(records[i].move == result.line[i]))
                {
                    sameLine = false;
                    break;
                }
            }

            if (!sameLine)
            {
                continue;
            }

            if (classifications_.size() < records.size())
            {
                classifications_.resize(records.size());
            }

            classifications_[static_cast<std::size_t>(result.ply)] = result.cls;
            changed = true;
        }

        if (changed && window_ != nullptr)
        {
            InvalidateRect(window_, nullptr, FALSE);
        }
    }

    void ChessApp::trimClassifications()
    {
        if (classifications_.size() > game_.history().size())
        {
            classifications_.resize(game_.history().size());
        }
    }

    std::optional<search::MoveClass> ChessApp::classificationAt(int ply) const
    {
        if (!classifyMoves_ || ply < 0 || ply >= static_cast<int>(classifications_.size()))
        {
            return std::nullopt;
        }

        return classifications_[static_cast<std::size_t>(ply)];
    }

    search::BookTrace ChessApp::bookTrace(const chess::Game &game) const
    {
        std::vector<chess::Move> moves;
        moves.reserve(game.history().size());

        for (const chess::MoveRecord &record : game.history())
        {
            moves.push_back(record.move);
        }

        chess::Position start = chess::Position::startingPosition();

        try
        {
            if (!startFen_.empty())
            {
                start = chess::Position::fromFEN(startFen_);
            }
        }
        catch (const std::exception &)
        {
            return {};
        }

        return search::traceBook(start, moves);
    }

    void ChessApp::drawOpeningStrip(Gdiplus::Graphics &g)
    {
        // Last matched opening of the shown position (the most specific
        // book name reached so far): book icon + "ECO name", with a muted
        // "out of book" on the right once the game has left the book.
        // "Out of book" alone when moves were played but no book position
        // was reached; empty before the first move.
        const RectF &strip = layout_.openingStrip;
        const chess::Game &shown = shownGame();
        const search::BookTrace book = bookTrace(shown);
        const float pad = scalef(14.0f);
        const float radius = strip.Height * 0.28f;

        if (book.lastOpening == nullptr && shown.history().empty())
        {
            return;
        }

        if (book.lastOpening == nullptr)
        {
            drawText(g, L"Out of book", smallFont_.get(), kTextMuted,
                     RectF(strip.X + pad, strip.Y, strip.Width - 2.0f * pad, strip.Height),
                     Gdiplus::StringAlignmentNear);
            return;
        }

        drawClassBadge(g, strip.X + pad + radius, strip.Y + strip.Height / 2.0f, radius,
                       search::MoveClass::Book);

        const float textX = strip.X + pad + 2.0f * radius + scalef(8.0f);
        const std::wstring status = book.inBook ? L"" : L"out of book";
        const float statusWidth = status.empty() ? 0.0f : scalef(78.0f);

        drawText(g, toWide(search::openingText(book.lastOpening)), smallFont_.get(),
                 book.inBook ? kTextPrimary : kTextSecondary,
                 RectF(textX, strip.Y, strip.X + strip.Width - pad - statusWidth - textX, strip.Height),
                 Gdiplus::StringAlignmentNear);

        if (!status.empty())
        {
            drawText(g, status, smallFont_.get(), kTextMuted,
                     RectF(strip.X + strip.Width - pad - statusWidth, strip.Y, statusWidth, strip.Height),
                     Gdiplus::StringAlignmentFar);
        }
    }

    void ChessApp::drawClassificationIcons(Gdiplus::Graphics &g)
    {
        if (!classifyMoves_)
        {
            return;
        }

        // The badge sits on the piece that made the move, for the last move
        // of each side in the shown position (so a human move keeps its
        // badge while the engine's reply is on the board), unless that
        // piece has moved on or been captured since.
        const std::vector<chess::MoveRecord> &records = shownGame().history();
        const int plies = static_cast<int>(records.size());

        for (int ply = std::max(0, plies - 2); ply < plies; ++ply)
        {
            const std::optional<search::MoveClass> cls = classificationAt(ply);

            if (!cls)
            {
                continue;
            }

            const chess::Square to = records[static_cast<std::size_t>(ply)].move.to;

            if (ply + 1 < plies)
            {
                const chess::Move &next = records[static_cast<std::size_t>(ply + 1)].move;

                if (next.from == to || next.to == to)
                {
                    continue;
                }
            }

            // Still sliding in, or being dragged away.
            if (hiddenSquares_[to] || (drag_.dragging && drag_.from == to))
            {
                continue;
            }

            // Top-right corner of the destination square, inside the board.
            const RectF rect = squareRect(to);
            const float radius = rect.Width * 0.19f;
            const float inset = rect.Width * 0.02f;
            drawClassBadge(g, rect.X + rect.Width - radius - inset, rect.Y + radius + inset,
                           radius, *cls);
        }
    }

    void ChessApp::drawClassBadge(
        Gdiplus::Graphics &g,
        float cx,
        float cy,
        float radius,
        search::MoveClass cls) const
    {
        const Gdiplus::SmoothingMode oldSmoothing = g.GetSmoothingMode();
        const Gdiplus::TextRenderingHint oldHint = g.GetTextRenderingHint();
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);

        // Drop shadow, coloured disc and a thin white ring (keeps the green
        // badges visible on the green board theme).
        Gdiplus::SolidBrush shadow(Color(90, 0, 0, 0));
        g.FillEllipse(&shadow, RectF(cx - radius, cy - radius + radius * 0.12f,
                                     2.0f * radius, 2.0f * radius));

        Gdiplus::SolidBrush fill(classColour(cls));
        const RectF disc(cx - radius, cy - radius, 2.0f * radius, 2.0f * radius);
        g.FillEllipse(&fill, disc);

        Gdiplus::Pen ring(Color(230, 255, 255, 255), std::max(1.0f, radius * 0.12f));
        g.DrawEllipse(&ring, disc);

        Gdiplus::SolidBrush white(Color(255, 255, 255, 255));

        if (cls == search::MoveClass::Best)
        {
            // Five-pointed star.
            constexpr double kPi = 3.14159265358979323846;
            Gdiplus::PointF points[10];

            for (int i = 0; i < 10; ++i)
            {
                const double angle = -kPi / 2.0 + i * kPi / 5.0;
                const float r = radius * (i % 2 == 0 ? 0.66f : 0.28f);
                points[i] = Gdiplus::PointF(
                    cx + r * static_cast<float>(std::cos(angle)),
                    cy + r * static_cast<float>(std::sin(angle)) + radius * 0.04f);
            }

            g.FillPolygon(&white, points, 10);
        }
        else if (cls == search::MoveClass::Book)
        {
            // Open book: two white pages with a gap for the spine.
            const float gap = radius * 0.05f;
            const Gdiplus::PointF left[4] = {
                Gdiplus::PointF(cx - gap, cy - radius * 0.30f),
                Gdiplus::PointF(cx - radius * 0.60f, cy - radius * 0.44f),
                Gdiplus::PointF(cx - radius * 0.60f, cy + radius * 0.34f),
                Gdiplus::PointF(cx - gap, cy + radius * 0.48f),
            };
            const Gdiplus::PointF right[4] = {
                Gdiplus::PointF(cx + gap, cy - radius * 0.30f),
                Gdiplus::PointF(cx + radius * 0.60f, cy - radius * 0.44f),
                Gdiplus::PointF(cx + radius * 0.60f, cy + radius * 0.34f),
                Gdiplus::PointF(cx + gap, cy + radius * 0.48f),
            };
            g.FillPolygon(&white, left, 4);
            g.FillPolygon(&white, right, 4);
        }
        else if (cls == search::MoveClass::Good)
        {
            // Tick.
            Gdiplus::Pen tick(Color(255, 255, 255, 255), radius * 0.26f);
            tick.SetStartCap(Gdiplus::LineCapRound);
            tick.SetEndCap(Gdiplus::LineCapRound);
            tick.SetLineJoin(Gdiplus::LineJoinRound);
            const Gdiplus::PointF points[3] = {
                Gdiplus::PointF(cx - radius * 0.42f, cy + radius * 0.02f),
                Gdiplus::PointF(cx - radius * 0.10f, cy + radius * 0.34f),
                Gdiplus::PointF(cx + radius * 0.44f, cy - radius * 0.32f),
            };
            g.DrawLines(&tick, points, 3);
        }
        else
        {
            // "!!", "!", "?!", "?" or "??" in bold white.
            const std::wstring glyph = classGlyph(cls);
            const float size = radius * (glyph.size() > 1 ? 1.05f : 1.30f);
            Gdiplus::Font font(L"Segoe UI", size, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

            Gdiplus::StringFormat format;
            format.SetAlignment(Gdiplus::StringAlignmentCenter);
            format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap |
                                  Gdiplus::StringFormatFlagsNoClip);

            const RectF box(cx - radius * 1.5f, cy - radius * 1.5f, radius * 3.0f,
                            radius * 3.0f);
            g.DrawString(glyph.c_str(), static_cast<INT>(glyph.size()), &font, box, &format,
                         &white);
        }

        g.SetSmoothingMode(oldSmoothing);
        g.SetTextRenderingHint(oldHint);
    }

    // --------------------------------------------------------------------
    // Animation
    // --------------------------------------------------------------------

    void ChessApp::startTransition(
        const chess::Position &before,
        const chess::Position &after,
        double durationMs,
        std::optional<chess::Square> dropSquare,
        std::optional<BoardPoint> dropPoint)
    {
        animations_.clear();
        hiddenSquares_.fill(false);

        struct Change
        {
            chess::Square square;
            chess::Piece piece;
            bool matched;
        };

        std::vector<Change> removed;
        std::vector<Change> added;

        for (chess::Square square = 0; square < 64; ++square)
        {
            const chess::Piece was = before.pieceAt(square);
            const chess::Piece now = after.pieceAt(square);

            if (was == now)
            {
                continue;
            }

            if (!was.isEmpty())
            {
                removed.push_back({square, was, false});
            }

            if (!now.isEmpty())
            {
                added.push_back({square, now, false});
            }
        }

        auto distance = [](chess::Square a, chess::Square b)
        {
            const int files = chess::fileOf(a) - chess::fileOf(b);
            const int ranks = chess::rankOf(a) - chess::rankOf(b);
            return files * files + ranks * ranks;
        };

        // Pair each piece that appeared with the nearest piece of the same
        // colour that disappeared: first by identical type, then allowing a
        // type change (promotion, or undoing one).
        auto pair = [&](bool sameType)
        {
            for (Change &arrival : added)
            {
                if (arrival.matched)
                {
                    continue;
                }

                Change *best = nullptr;
                int bestDistance = INT_MAX;

                for (Change &departure : removed)
                {
                    if (departure.matched ||
                        departure.piece.color != arrival.piece.color ||
                        (sameType && departure.piece.type != arrival.piece.type))
                    {
                        continue;
                    }

                    const int d = distance(departure.square, arrival.square);

                    if (d < bestDistance)
                    {
                        bestDistance = d;
                        best = &departure;
                    }
                }

                if (best == nullptr)
                {
                    continue;
                }

                best->matched = true;
                arrival.matched = true;

                PieceAnimation animation;
                animation.kind = AnimationKind::Slide;
                animation.piece = best->piece;
                animation.from = dropSquare && dropPoint && *dropSquare == best->square
                                     ? *dropPoint
                                     : squarePoint(best->square);
                animation.to = squarePoint(arrival.square);

                animations_.push_back(animation);
                hiddenSquares_[arrival.square] = true;
            }
        };

        pair(true);
        pair(false);

        for (const Change &departure : removed)
        {
            if (!departure.matched)
            {
                PieceAnimation animation;
                animation.kind = AnimationKind::FadeOut;
                animation.piece = departure.piece;
                animation.from = squarePoint(departure.square);
                animation.to = animation.from;
                animations_.push_back(animation);
            }
        }

        for (const Change &arrival : added)
        {
            if (!arrival.matched)
            {
                PieceAnimation animation;
                animation.kind = AnimationKind::FadeIn;
                animation.piece = arrival.piece;
                animation.from = squarePoint(arrival.square);
                animation.to = animation.from;
                animations_.push_back(animation);
                hiddenSquares_[arrival.square] = true;
            }
        }

        if (animations_.empty())
        {
            return;
        }

        animationStart_ = std::chrono::steady_clock::now();
        animationDurationMs_ = durationMs;
        SetTimer(window_, kAnimationTimer, 10, nullptr);
        invalidateBoard();
    }

    void ChessApp::startSnapBack(chess::Square square, BoardPoint dropPoint)
    {
        animations_.clear();
        hiddenSquares_.fill(false);

        const chess::Piece piece = game_.position().pieceAt(square);

        if (piece.isEmpty())
        {
            invalidateBoard();
            return;
        }

        PieceAnimation animation;
        animation.kind = AnimationKind::Slide;
        animation.piece = piece;
        animation.from = dropPoint;
        animation.to = squarePoint(square);

        animations_.push_back(animation);
        hiddenSquares_[square] = true;

        animationStart_ = std::chrono::steady_clock::now();
        animationDurationMs_ = kSnapBackDurationMs;
        SetTimer(window_, kAnimationTimer, 10, nullptr);
        invalidateBoard();
    }

    void ChessApp::finishAnimation()
    {
        if (animations_.empty())
        {
            return;
        }

        animations_.clear();
        hiddenSquares_.fill(false);
        KillTimer(window_, kAnimationTimer);
        invalidateBoard();
    }

    double ChessApp::animationProgress() const
    {
        if (animationDurationMs_ <= 0.0)
        {
            return 1.0;
        }

        const double elapsed = std::chrono::duration<double, std::milli>(
                                   std::chrono::steady_clock::now() - animationStart_)
                                   .count();

        return std::clamp(elapsed / animationDurationMs_, 0.0, 1.0);
    }

    bool ChessApp::isAnimating() const
    {
        return !animations_.empty();
    }

    void ChessApp::onAnimationTick()
    {
        if (!isAnimating() || animationProgress() >= 1.0)
        {
            finishAnimation();
            KillTimer(window_, kAnimationTimer);
            return;
        }

        invalidateBoard();
    }

    // --------------------------------------------------------------------
    // Text helpers
    // --------------------------------------------------------------------

    std::wstring ChessApp::statusTitle() const
    {
        if (isBrowsing())
        {
            const int index = nav_.viewedMoveIndex(livePlies());

            if (index < 0)
            {
                return L"Viewing start position";
            }

            const chess::MoveRecord &record =
                game_.history()[static_cast<std::size_t>(index)];

            return L"Viewing " + std::to_wstring(record.moveNumber) +
                   (record.color == chess::Color::White ? L". " : L"... ") +
                   toWide(record.san);
        }

        switch (game_.status())
        {
        case chess::GameStatus::Ongoing:
        case chess::GameStatus::Check:
            return sideName(game_.sideToMove()) + L" to move";
        case chess::GameStatus::Checkmate:
            return L"Checkmate";
        case chess::GameStatus::Stalemate:
            return L"Stalemate";
        case chess::GameStatus::Draw:
            return L"Draw";
        }

        return L"";
    }

    std::wstring ChessApp::statusSubtitle() const
    {
        if (isBrowsing())
        {
            return L"End or click last move to return";
        }

        switch (game_.status())
        {
        case chess::GameStatus::Ongoing:
        case chess::GameStatus::Check:
        {
            std::wstring text = game_.status() == chess::GameStatus::Check
                                    ? std::wstring(L"Check!")
                                    : L"Move " + std::to_wstring(game_.position().fullmoveNumber());

            if (!engineNotice_.empty())
            {
                return engineNotice_;
            }

            if (engineThinking_)
            {
                text += engineNnue_ ? L" · NNUE thinking..."
                                    : L" · engine thinking...";
            }
            else if (vsEngine_)
            {
                text += engineColor() == chess::Color::Black
                            ? L" · you play White"
                            : L" · you play Black";

                if (engineNnue_)
                {
                    text += L" vs NNUE";
                }
            }

            return text;
        }

        case chess::GameStatus::Checkmate:
            return game_.result() == chess::GameResult::WhiteWin
                       ? L"White wins"
                       : L"Black wins";

        case chess::GameStatus::Stalemate:
            return L"The game is drawn";

        case chess::GameStatus::Draw:
            switch (game_.drawReason())
            {
            case chess::DrawReason::FiftyMove:
                return L"Fifty-move rule";
            case chess::DrawReason::ThreefoldRepetition:
                return L"Threefold repetition";
            case chess::DrawReason::InsufficientMaterial:
                return L"Insufficient material";
            default:
                return L"The game is drawn";
            }
        }

        return L"";
    }

    std::vector<ChessApp::MoveRow> ChessApp::moveRows() const
    {
        std::vector<MoveRow> rows;
        const std::vector<chess::MoveRecord> &history = game_.history();

        for (std::size_t i = 0; i < history.size(); ++i)
        {
            const chess::MoveRecord &record = history[i];
            const int index = static_cast<int>(i);

            if (record.color == chess::Color::White)
            {
                MoveRow row;
                row.number = record.moveNumber;
                row.white = toWide(record.san);
                row.whiteIndex = index;
                rows.push_back(row);
                continue;
            }

            if (!rows.empty() &&
                rows.back().blackIndex < 0 &&
                rows.back().number == record.moveNumber)
            {
                rows.back().black = toWide(record.san);
                rows.back().blackIndex = index;
                continue;
            }

            // The game started with Black to move (loaded from FEN).
            MoveRow row;
            row.number = record.moveNumber;
            row.white = L"...";
            row.black = toWide(record.san);
            row.blackIndex = index;
            rows.push_back(row);
        }

        return rows;
    }

    void ChessApp::scrollMovesToEnd()
    {
        const float content =
            static_cast<float>(moveRows().size()) * scalef(kMoveRowHeight);

        moveScroll_ = std::max(0.0f, content - layout_.movesArea.Height);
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

        std::wstring result(static_cast<std::size_t>(needed), L'\0');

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

        std::string result(static_cast<std::size_t>(needed), '\0');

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
