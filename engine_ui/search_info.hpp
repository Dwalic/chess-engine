#pragma once

// Search depth and node count of the engine's last move, read from the UCI
// "info depth N ... nodes N ..." lines that come before "bestmove". Shown
// in the GUI's move list header after every engine move. Header-only and
// free of Win32 so it can be unit tested (tests/engine_play_tests.cpp).

#include <cstdint>
#include <sstream>
#include <string>

namespace chess_ui
{

    struct SearchInfo
    {
        int depth{0};
        std::uint64_t nodes{0};
    };

    // Reads depth and nodes from an "info ..." line. Returns true and fills
    // info only when the line has both (so "info string ..." lines and
    // lines without a node count leave the previous value alone).
    inline bool parseSearchInfo(const std::string &line, SearchInfo &info)
    {
        std::istringstream in(line);
        std::string token;

        if (!(in >> token) || token != "info")
        {
            return false;
        }

        long long depth = -1;
        long long nodes = -1;

        while (in >> token)
        {
            if (token == "string")
            {
                return false; // The rest is free text.
            }

            if (token == "depth" && !(in >> depth))
            {
                return false;
            }

            if (token == "nodes" && !(in >> nodes))
            {
                return false;
            }
        }

        if (depth < 0 || nodes < 0)
        {
            return false;
        }

        info.depth = static_cast<int>(depth);
        info.nodes = static_cast<std::uint64_t>(nodes);
        return true;
    }

    // 1234567 -> "1,234,567".
    inline std::wstring groupThousands(std::uint64_t value)
    {
        const std::wstring digits = std::to_wstring(value);
        std::wstring text;

        for (std::size_t i = 0; i < digits.size(); ++i)
        {
            if (i > 0 && (digits.size() - i) % 3 == 0)
            {
                text += L',';
            }

            text += digits[i];
        }

        return text;
    }

    // "depth 9  nodes 1,234,567".
    inline std::wstring searchInfoLabel(const SearchInfo &info)
    {
        return L"depth " + std::to_wstring(info.depth) + L"  nodes " +
               groupThousands(info.nodes);
    }

} // namespace chess_ui
