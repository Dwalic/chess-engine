#pragma once

// View-only move navigation for the GUI's move list.
//
// The live game (chess::Game) is never changed by browsing. MoveNavigator
// only remembers which ply the board shows: "following the latest position"
// or a fixed ply 0..livePlies-1 (0 = the start position, n = the position
// right after the move with history index n-1). Header-only and free of
// Win32 so it can be unit tested (tests/navigation_tests.cpp).

#include "chess/game.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace chess_ui
{

    class MoveNavigator
    {
    public:
        // True while an older position is shown. A fixed ply that is no
        // longer behind the live game counts as live.
        bool isBrowsing(int livePlies) const
        {
            return browsing_ && ply_ < livePlies;
        }

        // New moves (board clicks / drags) are only allowed on the latest
        // position.
        bool canPlayMove(int livePlies) const
        {
            return !isBrowsing(livePlies);
        }

        // Number of plies played in the position the board shows.
        int viewedPly(int livePlies) const
        {
            return isBrowsing(livePlies) ? std::max(0, ply_) : livePlies;
        }

        // History index of the move that led to the shown position, or -1
        // for the start position.
        int viewedMoveIndex(int livePlies) const
        {
            return viewedPly(livePlies) - 1;
        }

        // Show the position after `ply` plies. Anything at or past the live
        // game returns to following the latest position. Returns true when
        // the shown position changed.
        bool goToPly(int ply, int livePlies)
        {
            const int before = viewedPly(livePlies);
            const bool wasBrowsing = isBrowsing(livePlies);

            ply = std::clamp(ply, 0, std::max(0, livePlies));

            if (ply >= livePlies)
            {
                browsing_ = false;
                ply_ = 0;
            }
            else
            {
                browsing_ = true;
                ply_ = ply;
            }

            return viewedPly(livePlies) != before ||
                   isBrowsing(livePlies) != wasBrowsing;
        }

        // Clicking a move in the list: show the position right after it.
        bool selectMove(int moveIndex, int livePlies)
        {
            if (moveIndex < 0 || moveIndex >= livePlies)
            {
                return false;
            }

            return goToPly(moveIndex + 1, livePlies);
        }

        bool stepBack(int livePlies)
        {
            const int current = viewedPly(livePlies);

            if (current <= 0)
            {
                return false;
            }

            return goToPly(current - 1, livePlies);
        }

        bool stepForward(int livePlies)
        {
            if (!isBrowsing(livePlies))
            {
                return false;
            }

            return goToPly(viewedPly(livePlies) + 1, livePlies);
        }

        bool goToStart(int livePlies)
        {
            return goToPly(0, livePlies);
        }

        bool goToLatest(int livePlies)
        {
            return goToPly(livePlies, livePlies);
        }

        // Back to following the latest position (new game, undo, opponent
        // change, FEN load). Unlike goToLatest it needs no ply count.
        void followLatest()
        {
            browsing_ = false;
            ply_ = 0;
        }

    private:
        bool browsing_{false};
        int ply_{0};
    };

    // Replays the first `plies` moves of `history` from `startFen`. Used to
    // rebuild the position shown while browsing.
    inline chess::Game gameAtPly(
        const std::string &startFen,
        const std::vector<chess::MoveRecord> &history,
        int plies)
    {
        chess::Game game(startFen);
        const int count = std::clamp(plies, 0, static_cast<int>(history.size()));

        for (int i = 0; i < count; ++i)
        {
            if (!game.makeMove(history[static_cast<std::size_t>(i)].move))
            {
                break;
            }
        }

        return game;
    }

} // namespace chess_ui
