#pragma once

// Search depth, node count and score of the engine's last move, read from
// the UCI "info depth N ... score cp|mate N ... nodes N ..." lines that come
// before "bestmove". Shown in the GUI's move list header after every engine
// move. Header-only and free of Win32 so it can be unit tested
// (tests/engine_play_tests.cpp).

#include <cstdint>
#include <sstream>
#include <string>

namespace chess_ui
{

    struct SearchInfo
    {
        int depth{0};
        std::uint64_t nodes{0};
        // Score from the same info line. As parsed it is from the point of
        // view of the side that searched (UCI convention); toWhiteView()
        // turns it into white's point of view for display.
        bool hasScore{false};
        bool mate{false}; // score is "mate N" (moves) instead of centipawns
        int score{0};
    };

    // Reads depth, nodes and score from an "info ..." line. Returns true and
    // fills info only when the line has depth and nodes (so "info string
    // ..." lines and lines without a node count leave the previous value
    // alone). The score is optional and comes from the same line.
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
        bool hasScore = false;
        bool mate = false;
        long long score = 0;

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

            if (token == "score")
            {
                std::string kind;

                if (!(in >> kind >> score) || (kind != "cp" && kind != "mate"))
                {
                    return false;
                }

                hasScore = true;
                mate = kind == "mate";
            }
        }

        if (depth < 0 || nodes < 0)
        {
            return false;
        }

        info.depth = static_cast<int>(depth);
        info.nodes = static_cast<std::uint64_t>(nodes);
        info.hasScore = hasScore;
        info.mate = hasScore && mate;
        info.score = hasScore ? static_cast<int>(score) : 0;
        return true;
    }

    // UCI scores are from the searching side's point of view. Flips the
    // score so that + means white is better, given which side searched.
    inline SearchInfo toWhiteView(SearchInfo info, bool searcherIsWhite)
    {
        if (info.hasScore && !searcherIsWhite)
        {
            info.score = -info.score;
        }

        return info;
    }

    // White-view score text: centipawns as pawns with 2 decimals and a sign
    // ("+0.35", "-1.20", "0.00"), mates as "M3" (white mates in 3) or "-M3"
    // (black mates in 3).
    inline std::wstring evalText(const SearchInfo &info)
    {
        if (info.mate)
        {
            return (info.score < 0 ? L"-M" : L"M") +
                   std::to_wstring(info.score < 0 ? -static_cast<long long>(info.score)
                                                  : static_cast<long long>(info.score));
        }

        const long long cp = info.score;
        const long long magnitude = cp < 0 ? -cp : cp;
        const long long fraction = magnitude % 100;
        std::wstring text = cp > 0 ? L"+" : (cp < 0 ? L"-" : L"");
        text += std::to_wstring(magnitude / 100) + L"." + (fraction < 10 ? L"0" : L"") +
                std::to_wstring(fraction);
        return text;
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

    // "depth 9  nodes 1,234,567  eval +0.35". The score must already be in
    // white's point of view (see toWhiteView); it is left out when the
    // engine did not report one.
    inline std::wstring searchInfoLabel(const SearchInfo &info)
    {
        std::wstring text = L"depth " + std::to_wstring(info.depth) + L"  nodes " +
                            groupThousands(info.nodes);

        if (info.hasScore)
        {
            text += L"  eval " + evalText(info);
        }

        return text;
    }

} // namespace chess_ui
