#pragma once

// Move variety for the GUI's "Variety" button (engine opponent only).
//
// The button cycles Off -> 5 -> 10 -> Off. The value is sent to the
// basic_search process as "setoption name MoveVarietyCp value <cp>" right
// before the next engine move, only when it differs from what the engine
// has (a fresh engine process starts at 0 = off), so with Variety Off
// nothing extra is ever sent. The engine then plays a random move among
// its root moves within that many centipawns of the best one, never away
// from a mate score. Header-only and free of Win32 so it can be unit tested
// (tests/move_variety_tests.cpp).

#include <array>
#include <string>

namespace chess_ui
{

    constexpr std::array<int, 3> kVarietyPresetsCp{0, 5, 10};

    // Default: off (the engine always plays its best move).
    constexpr int kDefaultVarietyCp = kVarietyPresetsCp[0];

    // The preset after current, wrapping back to Off. A value that is not a
    // preset goes back to Off.
    inline int nextVarietyCp(int current)
    {
        for (std::size_t i = 0; i < kVarietyPresetsCp.size(); ++i)
        {
            if (kVarietyPresetsCp[i] == current)
            {
                return kVarietyPresetsCp[(i + 1) % kVarietyPresetsCp.size()];
            }
        }

        return kVarietyPresetsCp[0];
    }

    // "setoption name MoveVarietyCp value <cp>" for the UCI engine.
    inline std::string varietyOptionCommand(int cp)
    {
        return "setoption name MoveVarietyCp value " + std::to_string(cp);
    }

    // Button label: "Variety: Off", "Variety: 5", "Variety: 10".
    inline std::wstring varietyLabel(int cp)
    {
        return cp <= 0 ? std::wstring(L"Variety: Off")
                       : L"Variety: " + std::to_wstring(cp);
    }

} // namespace chess_ui
