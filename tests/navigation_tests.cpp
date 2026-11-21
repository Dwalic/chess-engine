// Tests for the GUI's view-only move navigation (engine_ui/move_navigator.hpp):
// stepping back / forward, jumping to a clicked move, Home / End, rejecting
// new moves while an older position is shown, and how the view reacts when
// the engine appends a move to the live game.

#include "move_navigator.hpp"

#include "chess/game.hpp"
#include "chess/notation.hpp"

#include <iostream>
#include <string>

namespace
{

    int failures = 0;

    void check(bool condition, const std::string &message)
    {
        if (!condition)
        {
            ++failures;
            std::cerr << "FAIL: " << message << "\n";
        }
    }

    chess::Game playGame(const std::string &startFen, const std::string &moves)
    {
        chess::Game game(startFen);
        std::string token;

        for (char c : moves + " ")
        {
            if (c == ' ')
            {
                if (!token.empty() && !game.makeMove(token))
                {
                    std::cerr << "test setup: illegal move " << token << "\n";
                }

                token.clear();
            }
            else
            {
                token += c;
            }
        }

        return game;
    }

} // namespace

int main()
{
    using chess_ui::MoveNavigator;

    const std::string start = chess::Game().getFEN();
    chess::Game game = playGame(start, "e2e4 e7e5 g1f3 b8c6 f1b5");
    const int live = static_cast<int>(game.history().size());

    // Starts on the latest position, moves allowed.
    {
        MoveNavigator nav;
        check(!nav.isBrowsing(live), "starts live");
        check(nav.viewedPly(live) == live, "starts on latest ply");
        check(nav.canPlayMove(live), "moves allowed on latest");
        check(!nav.stepForward(live), "Right on latest does nothing");
    }

    // Step back and forward.
    {
        MoveNavigator nav;
        check(nav.stepBack(live), "Left from latest changes view");
        check(nav.isBrowsing(live), "browsing after Left");
        check(nav.viewedPly(live) == live - 1, "Left shows one ply earlier");
        check(nav.viewedMoveIndex(live) == live - 2, "highlighted move after Left");
        check(!nav.canPlayMove(live), "move rejected while browsing");

        check(nav.stepBack(live), "second Left");
        check(nav.viewedPly(live) == live - 2, "two plies back");

        check(nav.stepForward(live), "Right while browsing");
        check(nav.viewedPly(live) == live - 1, "Right steps one ply forward");
        check(nav.isBrowsing(live), "still browsing one ply behind");

        check(nav.stepForward(live), "Right reaching the end");
        check(!nav.isBrowsing(live), "Right at the end returns to live");
        check(nav.canPlayMove(live), "moves allowed again after returning");
        check(!nav.stepForward(live), "Right on live does nothing");
    }

    // Back to the start and no further.
    {
        MoveNavigator nav;

        for (int i = 0; i < live; ++i)
        {
            check(nav.stepBack(live), "Left " + std::to_string(i));
        }

        check(nav.viewedPly(live) == 0, "start position reached");
        check(nav.viewedMoveIndex(live) == -1, "no move highlighted at start");
        check(!nav.stepBack(live), "Left at the start does nothing");
    }

    // Home / End.
    {
        MoveNavigator nav;
        check(nav.goToStart(live), "Home changes view");
        check(nav.viewedPly(live) == 0, "Home shows the start");
        check(!nav.canPlayMove(live), "move rejected at Home");
        check(nav.goToLatest(live), "End changes view");
        check(!nav.isBrowsing(live), "End returns to live");
        check(!nav.goToLatest(live), "End on live does nothing");
    }

    // Clicking moves in the list.
    {
        MoveNavigator nav;
        check(nav.selectMove(1, live), "click second move");
        check(nav.viewedPly(live) == 2, "position right after the clicked move");
        check(nav.viewedMoveIndex(live) == 1, "clicked move highlighted");
        check(!nav.canPlayMove(live), "move rejected after clicking an old move");

        check(!nav.selectMove(1, live), "clicking the shown move again is a no-op");
        check(!nav.selectMove(-1, live), "invalid index ignored");
        check(!nav.selectMove(live, live), "index past the end ignored");
        check(nav.viewedPly(live) == 2, "view unchanged by invalid clicks");

        check(nav.selectMove(live - 1, live), "click the last move");
        check(!nav.isBrowsing(live), "clicking the last move returns to live");
        check(nav.canPlayMove(live), "moves allowed after clicking the last move");
    }

    // Empty game: nothing to browse.
    {
        MoveNavigator nav;
        check(!nav.stepBack(0), "Left in an empty game does nothing");
        check(!nav.goToStart(0), "Home in an empty game does nothing");
        check(nav.canPlayMove(0), "moves allowed in an empty game");
    }

    // Engine appends a move while browsing: the view stays put.
    {
        MoveNavigator nav;
        nav.selectMove(2, live);
        const int grown = live + 1;
        check(nav.isBrowsing(grown), "still browsing after the engine moved");
        check(nav.viewedPly(grown) == 3, "view kept on the browsed ply");
        check(!nav.canPlayMove(grown), "still no moves while browsing");
        check(nav.goToLatest(grown), "End after the engine moved");
        check(nav.viewedPly(grown) == grown, "End shows the engine's move");
    }

    // Engine appends a move while on the latest position: follow it.
    {
        MoveNavigator nav;
        const int grown = live + 1;
        check(!nav.isBrowsing(grown), "live view follows the engine move");
        check(nav.viewedPly(grown) == grown, "live view on the newest ply");
    }

    // followLatest (new game, undo, opponent change) ends browsing.
    {
        MoveNavigator nav;
        nav.goToStart(live);
        nav.followLatest();
        check(!nav.isBrowsing(live), "followLatest returns to live");
        check(!nav.isBrowsing(live + 4), "and stays live as the game grows");
    }

    // The game shrinking under a browsed ply (e.g. undo) counts as live.
    {
        MoveNavigator nav;
        nav.selectMove(3, live);
        check(!nav.isBrowsing(3), "browsed ply no longer behind the game");
        check(nav.canPlayMove(3), "moves allowed when the game is not ahead");
    }

    // gameAtPly rebuilds the shown position without touching the game.
    {
        const std::string fenBefore = game.getFEN();

        const chess::Game atStart = chess_ui::gameAtPly(start, game.history(), 0);
        check(atStart.getFEN() == start, "ply 0 is the start position");

        const chess::Game afterTwo = chess_ui::gameAtPly(start, game.history(), 2);
        check(afterTwo.getFEN() == playGame(start, "e2e4 e7e5").getFEN(),
              "ply 2 is the position after e4 e5");
        check(afterTwo.lastMove().has_value() &&
                  chess::moveToUci(*afterTwo.lastMove()) == "e7e5",
              "last move at ply 2 is e7e5");

        const chess::Game atLive = chess_ui::gameAtPly(start, game.history(), live);
        check(atLive.getFEN() == game.getFEN(), "ply == live is the live position");

        const chess::Game clamped = chess_ui::gameAtPly(start, game.history(), live + 10);
        check(clamped.getFEN() == game.getFEN(), "ply past the end is clamped");

        check(game.getFEN() == fenBefore, "live game unchanged by browsing");
    }

    // Works from a FEN where Black moves first.
    {
        const std::string fen = "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1";
        const chess::Game fromFen = playGame(fen, "c7c5 g1f3");
        const chess::Game atOne = chess_ui::gameAtPly(fen, fromFen.history(), 1);
        check(atOne.getFEN() == playGame(fen, "c7c5").getFEN(),
              "ply 1 from a Black-to-move FEN");
    }

    if (failures != 0)
    {
        std::cerr << failures << " navigation test(s) failed\n";
        return 1;
    }

    std::cout << "All navigation tests passed\n";
    return 0;
}
