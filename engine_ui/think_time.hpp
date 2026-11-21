#pragma once

// Engine thinking time per move for the GUI's "Think" button.
//
// The button cycles through kThinkTimePresetsMs; the chosen value is sent
// as "go movetime <ms>" on the next engine move (Basic search and NNUE
// alike). Header-only and free of Win32 so it can be unit tested
// (tests/engine_play_tests.cpp).

#include <array>
#include <string>

namespace chess_ui
{

    constexpr std::array<int, 5> kThinkTimePresetsMs{1000, 2000, 5000, 10000, 30000};

    // Default: 1 second per move.
    constexpr int kDefaultThinkTimeMs = kThinkTimePresetsMs[0];

    // The preset after current, wrapping back to the first. A value that is
    // not a preset goes back to the first preset.
    inline int nextThinkTimeMs(int current)
    {
        for (std::size_t i = 0; i < kThinkTimePresetsMs.size(); ++i)
        {
            if (kThinkTimePresetsMs[i] == current)
            {
                return kThinkTimePresetsMs[(i + 1) % kThinkTimePresetsMs.size()];
            }
        }

        return kThinkTimePresetsMs[0];
    }

    // "go movetime <ms>" for the UCI engine.
    inline std::string goMoveTimeCommand(int ms)
    {
        return "go movetime " + std::to_string(ms);
    }

    // Button label, for example "Think: 1s" (presets are whole seconds).
    inline std::wstring thinkTimeLabel(int ms)
    {
        return L"Think: " + std::to_wstring(ms / 1000) + L"s";
    }

} // namespace chess_ui
