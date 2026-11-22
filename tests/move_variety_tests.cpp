// Tests for move variety (SearchLimits::varietyCp, UCI MoveVarietyCp /
// MoveVarietySeed, GUI "Variety" button helpers):
//  - variety 0 gives exactly the normal search (move, score, nodes),
//  - with variety 5 every pick is within 5 cp of the best score. Checked
//    against exact per-move scores from a plain fixed-depth alpha-beta
//    (all selective features off, so every root move can be scored
//    independently), over many seeds, and every candidate gets picked,
//  - mate scores (for or against) always give the normal best move,
//  - the UCI options (defaults 0, a fixed seed is reproducible),
//  - the GUI preset helpers (engine_ui/move_variety.hpp).
// All searches are shallow fixed depths, so the whole suite runs in well
// under a second.

#include "search/basic_search.hpp"
#include "search/uci.hpp"

#include "move_variety.hpp"

#include "chess/move_generator.hpp"
#include "chess/notation.hpp"
#include "chess/position.hpp"

#include <algorithm>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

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

    search::SearchResult runSearch(const chess::Position &position, int depth,
                                   int varietyCp = 0, std::mt19937_64 *rng = nullptr)
    {
        search::clearSearchState();
        search::SearchLimits limits;
        limits.maxDepth = depth;
        limits.varietyCp = varietyCp;
        limits.varietyRng = rng;
        return search::searchIterative(position, limits);
    }

    const char *const kQuietFens[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "rnbqkb1r/ppp2ppp/4pn2/3p4/2PP4/2N5/PP2PPPP/R1BQKBNR w KQkq - 2 4",
        "r1bqkbnr/1ppp1ppp/p1n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 0 4",
        "r1bq1rk1/pp2bppp/2n1pn2/2pp4/3P4/2PBPN2/PP1N1PPP/R1BQ1RK1 w - - 0 8",
        "4k3/pp3ppp/8/8/8/8/PP3PPP/4K3 w - - 0 1",
        "4k3/8/8/8/8/8/8/1N2K1N1 w - - 0 1",
        "8/8/4k3/8/8/4K3/8/8 w - - 0 1",
    };

    // 1. Variety 0 is the normal search.
    void varietyOffTests()
    {
        for (const char *fen : kQuietFens)
        {
            const chess::Position position = chess::Position::fromFEN(fen);

            search::clearSearchState();
            search::SearchLimits plain;
            plain.maxDepth = 6;
            const search::SearchResult normal = search::searchIterative(position, plain);

            const search::SearchResult off = runSearch(position, 6, 0);

            check(off.bestMove == normal.bestMove && off.score == normal.score &&
                      off.nodes == normal.nodes && off.depth == normal.depth,
                  std::string("variety 0 differs from the normal search: ") + fen);
            check(off.varietyCandidates == 0, std::string("variety 0 reported candidates: ") + fen);
            check(off.trueBestMove == off.bestMove, std::string("variety 0 trueBestMove: ") + fen);

            // Variety on: the normal search part is unchanged (no deadline
            // here), so score and true best move stay the same.
            std::mt19937_64 rng(1);
            const search::SearchResult on = runSearch(position, 6, 5, &rng);
            check(on.trueBestMove == normal.bestMove && on.score == normal.score,
                  std::string("variety 5 changed the true best move or score: ") + fen);
            check(search::isMateScore(normal.score) || on.varietyCandidates >= 1,
                  std::string("variety 5 not applied: ") + fen);
        }
    }

    // 2. Picks stay inside the window (exact scores, plain alpha-beta).
    void windowTests()
    {
        const search::SearchOptions saved = search::searchOptions();
        // Plain fixed-depth alpha-beta: no TT, no quiescence, no pruning or
        // extensions, so a root move's score equals minus the child's own
        // fixed-depth score.
        search::SearchOptions plain;
        plain.killerMoves = false;
        plain.historyHeuristic = false;
        plain.transpositionTable = false;
        plain.principalVariationSearch = false;
        plain.quiescence = false;
        plain.deltaPruning = false;
        plain.repetitionDetection = false;
        plain.nullMove = false;
        plain.lateMoveReductions = false;
        plain.lateMovePruning = false;
        plain.futilityPruning = false;
        plain.reverseFutility = false;
        plain.razoring = false;
        plain.checkExtension = false;
        search::setSearchOptions(plain);

        constexpr int depth = 3;
        constexpr int window = 5;
        int positionsWithChoice = 0;

        for (const char *fen : kQuietFens)
        {
            const chess::Position position = chess::Position::fromFEN(fen);
            const std::vector<chess::Move> moves =
                chess::MoveGenerator::generateLegalMoves(position);

            // Exact score of every root move at this depth.
            std::vector<int> scores;
            int best = -search::MateScore;

            for (const chess::Move &move : moves)
            {
                chess::Position child = position;
                child.makeMove(move);
                const int score = -search::searchBestMove(child, depth - 1).score;
                scores.push_back(score);
                best = std::max(best, score);
            }

            if (search::isMateScore(best))
            {
                continue; // Mate scores are covered by mateTests().
            }

            std::set<std::string> expected;

            for (std::size_t i = 0; i < moves.size(); ++i)
            {
                if (scores[i] >= best - window)
                {
                    expected.insert(chess::moveToUci(moves[i]));
                }
            }

            const auto scoreOf = [&](const chess::Move &move)
            {
                const auto it = std::find(moves.begin(), moves.end(), move);
                return it == moves.end() ? -search::MateScore
                                         : scores[static_cast<std::size_t>(it - moves.begin())];
            };

            std::set<std::string> picked;

            for (std::uint64_t seed = 1; seed <= 200; ++seed)
            {
                std::mt19937_64 rng(seed);
                const search::SearchResult result = runSearch(position, depth, window, &rng);

                check(result.score == best,
                      std::string("search score != exact best: ") + fen);
                check(scoreOf(result.trueBestMove) == best,
                      std::string("true best move is not a best move: ") + fen);
                check(scoreOf(result.bestMove) >= best - window,
                      std::string("pick outside the window: ") + fen + " move " +
                          chess::moveToUci(result.bestMove) + " score " +
                          std::to_string(scoreOf(result.bestMove)) + " best " +
                          std::to_string(best));
                check(result.varietyCandidates == static_cast<int>(expected.size()),
                      std::string("candidate count ") + std::to_string(result.varietyCandidates) +
                          " != exact " + std::to_string(expected.size()) + ": " + fen);
                picked.insert(chess::moveToUci(result.bestMove));
            }

            check(picked == expected,
                  std::string("not every candidate was picked over 200 seeds: ") + fen);

            if (expected.size() > 1)
            {
                ++positionsWithChoice;
            }
        }

        // The test must actually exercise a choice somewhere.
        check(positionsWithChoice >= 2,
              "fewer than 2 test positions have more than one candidate");

        search::setSearchOptions(saved);
    }

    // 3. Mate scores: always the normal best move.
    void mateTests()
    {
        const char *const fens[] = {
            // White mates in 1 (Ra8#).
            "6k1/5ppp/8/8/8/8/5PPP/R5K1 w - - 0 1",
            // White mates in 1 (Qxf7#, scholar's mate), with many quiet
            // alternatives.
            "r1bqkbnr/pppp1ppp/2n5/4p3/2B1P3/5Q2/PPPP1PPP/RNB1K1NR w KQkq - 2 3",
            // White mates in 2 (Kc7 then Ra1#/Rh8#).
            "k7/8/2K5/8/8/8/8/7R w - - 0 1",
            // Black to move gets mated in 2 whatever it does.
            "7k/8/6K1/8/8/8/8/6Q1 b - - 0 1",
        };

        int mateScores = 0;

        for (const char *fen : fens)
        {
            const chess::Position position = chess::Position::fromFEN(fen);
            const search::SearchResult normal = runSearch(position, 6, 0);
            mateScores += search::isMateScore(normal.score) ? 1 : 0;

            for (const int cp : {5, 10, 50})
            {
                for (std::uint64_t seed = 1; seed <= 8; ++seed)
                {
                    std::mt19937_64 rng(seed);
                    const search::SearchResult result = runSearch(position, 6, cp, &rng);

                    if (search::isMateScore(normal.score))
                    {
                        check(result.bestMove == normal.bestMove,
                              std::string("variety moved away from a mate score: ") + fen);
                        check(result.varietyCandidates == 0,
                              std::string("variety applied to a mate score: ") + fen);
                    }
                }
            }
        }

        check(mateScores == 4, "a mate test position has no mate score");

        const search::SearchResult mate1 =
            runSearch(chess::Position::fromFEN(fens[0]), 6, 10);
        check(search::isMateScore(mate1.score) && search::mateInMoves(mate1.score) == 1 &&
                  chess::moveToUci(mate1.bestMove) == "a1a8",
              "mate in 1 not played with variety 10");
    }

    std::string uciBestMoves(const std::vector<std::string> &commands)
    {
        std::ostringstream out;
        {
            search::UciEngine engine(out);

            for (const std::string &command : commands)
            {
                engine.handleCommand(command);
                engine.waitForSearch();
            }
        }

        std::istringstream in(out.str());
        std::string line, moves;

        while (std::getline(in, line))
        {
            if (line.compare(0, 9, "bestmove ") == 0)
            {
                moves += line.substr(9) + " ";
            }
        }

        return moves;
    }

    // 4. UCI options.
    void uciTests()
    {
        std::ostringstream out;
        {
            search::UciEngine engine(out);
            engine.handleCommand("uci");
        }

        const std::string text = out.str();
        check(text.find("option name MoveVarietyCp type spin default 0 min 0 max 50") !=
                  std::string::npos,
              "uci does not list MoveVarietyCp default 0");
        check(text.find("option name MoveVarietySeed type spin default 0") != std::string::npos,
              "uci does not list MoveVarietySeed default 0");

        const std::string qgd =
            "position fen rnbqkb1r/ppp2ppp/4pn2/3p4/2PP4/2N5/PP2PPPP/R1BQKBNR w KQkq - 2 4";
        std::vector<std::string> commands = {"uci", "setoption name MoveVarietySeed value 12345",
                                             "setoption name MoveVarietyCp value 10"};

        for (int i = 0; i < 6; ++i)
        {
            commands.push_back("ucinewgame");
            commands.push_back(qgd);
            commands.push_back("go depth 6");
        }

        const std::string first = uciBestMoves(commands);
        const std::string second = uciBestMoves(commands);
        check(!first.empty() && first == second,
              "a fixed MoveVarietySeed is not reproducible: '" + first + "' vs '" + second + "'");

        // Off (default): never an "info string variety" line.
        std::ostringstream offOut;
        {
            search::UciEngine engine(offOut);
            engine.handleCommand(qgd);
            engine.handleCommand("go depth 6");
            engine.waitForSearch();
        }
        check(offOut.str().find("variety") == std::string::npos,
              "variety output with MoveVarietyCp at its default");
    }

    // 5. GUI helpers.
    void guiHelperTests()
    {
        check(chess_ui::kDefaultVarietyCp == 0, "GUI variety default is not Off");
        check(chess_ui::nextVarietyCp(0) == 5 && chess_ui::nextVarietyCp(5) == 10 &&
                  chess_ui::nextVarietyCp(10) == 0 && chess_ui::nextVarietyCp(7) == 0,
              "Variety button cycle is not Off -> 5 -> 10 -> Off");
        check(chess_ui::varietyLabel(0) == L"Variety: Off" &&
                  chess_ui::varietyLabel(5) == L"Variety: 5" &&
                  chess_ui::varietyLabel(10) == L"Variety: 10",
              "Variety button labels");
        check(chess_ui::varietyOptionCommand(5) == "setoption name MoveVarietyCp value 5",
              "Variety setoption command");
    }

} // namespace

int main()
{
    varietyOffTests();
    windowTests();
    mateTests();
    uciTests();
    guiHelperTests();

    if (failures == 0)
    {
        std::cout << "All move variety tests passed\n";
        return 0;
    }

    std::cerr << failures << " move variety test(s) failed\n";
    return 1;
}
