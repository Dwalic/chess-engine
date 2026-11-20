#include "chess_app.hpp"

#include <windows.h>

int WINAPI WinMain(
    HINSTANCE instance,
    HINSTANCE,
    LPSTR,
    int showCommand)
{
    SetProcessDPIAware();

    chess_ui::ChessApp app(instance);

    if (!app.create(showCommand))
    {
        MessageBoxW(
            nullptr,
            L"Failed to create the chess engine window.",
            L"Chess Engine",
            MB_OK | MB_ICONERROR);

        return 1;
    }

    return app.run();
}
