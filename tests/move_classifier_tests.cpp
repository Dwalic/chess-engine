// Tests for the move classifier (search/include/search/move_classifier.hpp):
//  - every label from synthetic centipawn scores, including the win chance
//    normalisation (the same centipawn loss is worse in a balanced position),
//  - the mate rules,
//  - the brilliant upgrade,
//  - the sacrifice check on real positions,
//  - a few real fixed-depth analyses (blunder, mate in 1, missed mate,
//    queen sacrifice = brilliant),
//  - the default-off path (UCI MoveClassifiers option).

#include "search/move_classifier.hpp"
#include "search/uci.hpp"

#include "chess/notation.hpp"
#include "chess/position.hpp"

#include <cmath>
#include <iostream>
#include <sstream>
#include <string>

namespace
{

    using search::ClassifyInput;
    using search::MoveClass;
    using search::MoverScore;

    int failures = 0;

    void check(bool condition, const std::string &message)
    {
        if (!condition)
        {
            ++failures;
            std::cerr << "FAIL: " << message << "\n";
        }
    }

    std::string name(MoveClass cls)
    {
        return search::moveClassName(cls);
    }

    void expectClass(const ClassifyInput &input, MoveClass expected, const std::string &what)
    {
        const search::Classification result = search::classifyMove(input);
        check(result.cls == expected,
              what + ": expected " + name(expected) + ", got " + name(result.cls) +
                  " (rule " + result.rule + ", winloss " + std::to_string(result.winLoss) + ")");
    }

    ClassifyInput cp(int best, int played, bool sacrifice = false)
    {
        ClassifyInput input;
        input.best = MoverScore::centipawns(best);
        input.played = MoverScore::centipawns(played);
        input.sacrifice = sacrifice;
        return input;
    }

    ClassifyInput scores(MoverScore best, MoverScore played, bool sacrifice = false)
    {
        ClassifyInput input;
        input.best = best;
        input.played = played;
        input.sacrifice = sacrifice;
        return input;
    }

    chess::Move uci(const chess::Position &position, const std::string &text)
    {
        const auto move = chess::parseUciMove(position, text);

        if (!move)
        {
            std::cerr << "test setup: bad move " << text << "\n";
            ++failures;
            return {};
        }

        return *move;
    }

    search::MoveAnalysis analyze(const std::string &fen, const std::string &move, int depth)
    {
        const chess::Position position = chess::Position::fromFEN(fen);
        search::AnalyzeLimits limits;
        limits.depth = depth;
        const search::MoveAnalysis analysis =
            search::analyzeMove(position, uci(position, move), {}, limits);
        std::cout << "  " << fen << "  " << search::describeAnalysis(uci(position, move), analysis)
                  << "\n";
        return analysis;
    }

    void winChanceTests()
    {
        check(std::abs(search::winProbability(0) - 0.5) < 1e-9, "W(0) = 0.5");
        check(std::abs(search::winProbability(100) - 0.5920) < 0.001, "W(100) ~ 0.592");
        check(std::abs(search::winProbability(-100) + search::winProbability(100) - 1.0) < 1e-9,
              "W is symmetric");
        check(search::winProbability(MoverScore::mateIn(3)) == 1.0, "mate for mover = 1");
        check(search::winProbability(MoverScore::mateIn(-2)) == 0.0, "mated = 0");
        check(MoverScore::mateIn(1).mateMoves() == 1, "mate in 1 ply = mate in 1");
        check(MoverScore::mateIn(5).mateMoves() == 3, "mate in 5 plies = mate in 3");
        check(MoverScore::mateIn(-2).mateMoves() == -1, "mated in 2 plies = mated in 1");
    }

    void centipawnTests()
    {
        // Engine's own move.
        {
            ClassifyInput input = cp(30, 30);
            input.playedIsBest = true;
            expectClass(input, MoveClass::Best, "same move as engine");
        }

        // From an equal-ish position (+0.30), increasing losses.
        expectClass(cp(30, 26), MoveClass::Best, "4 cp loss is within the best epsilon");
        expectClass(cp(30, 25), MoveClass::Best, "5 cp loss is within the best epsilon");
        expectClass(cp(30, 15), MoveClass::Excellent, "15 cp loss (L 0.014)");
        expectClass(cp(30, -10), MoveClass::Good, "40 cp loss (L 0.037)");
        expectClass(cp(30, -60), MoveClass::Inaccuracy, "90 cp loss (L 0.083)");
        expectClass(cp(30, -170), MoveClass::Mistake, "200 cp loss (L 0.179)");
        expectClass(cp(30, -300), MoveClass::Blunder, "330 cp loss (L 0.278)");

        // Played better than the engine's score (search noise): best.
        expectClass(cp(30, 60), MoveClass::Best, "negative loss");

        // Normalisation: the same 300 cp loss by position level.
        expectClass(cp(0, -300), MoveClass::Blunder, "-3.00 from equal (L 0.25)");
        expectClass(cp(800, 500), MoveClass::Inaccuracy, "+8 -> +5 (L 0.087)");
        expectClass(cp(1500, 1200), MoveClass::Excellent, "+15 -> +12 (L 0.008)");
        expectClass(cp(-900, -1200), MoveClass::Good, "-9 -> -12 (L 0.023)");
    }

    void boundaryTests()
    {
        // Exact band edges (inclusive upper bounds).
        const auto at = [](double loss)
        {
            // Find played so that W(0) - W(played) ~ loss.
            const double target = 0.5 - loss;
            const double played = std::log(target / (1.0 - target)) / search::kWinProbPerCp;
            return cp(0, static_cast<int>(std::lround(played)));
        };

        check(search::classifyMove(at(0.019)).cls == MoveClass::Excellent, "L 0.019 excellent");
        check(search::classifyMove(at(0.021)).cls == MoveClass::Good, "L 0.021 good");
        check(search::classifyMove(at(0.049)).cls == MoveClass::Good, "L 0.049 good");
        check(search::classifyMove(at(0.052)).cls == MoveClass::Inaccuracy, "L 0.052 inaccuracy");
        check(search::classifyMove(at(0.099)).cls == MoveClass::Inaccuracy, "L 0.099 inaccuracy");
        check(search::classifyMove(at(0.101)).cls == MoveClass::Mistake, "L 0.101 mistake");
        check(search::classifyMove(at(0.199)).cls == MoveClass::Mistake, "L 0.199 mistake");
        check(search::classifyMove(at(0.201)).cls == MoveClass::Blunder, "L 0.201 blunder");
    }

    void mateTests()
    {
        const MoverScore mate3 = MoverScore::mateIn(5);   // mate in 3 moves
        const MoverScore mate5 = MoverScore::mateIn(9);   // 2 moves slower
        const MoverScore mate6 = MoverScore::mateIn(11);  // 3 moves slower
        const MoverScore mated2 = MoverScore::mateIn(-4); // mated in 2
        const MoverScore mated1 = MoverScore::mateIn(-2); // mated in 1

        expectClass(scores(mate3, mate3), MoveClass::Best, "keeps the fastest mate");
        expectClass(scores(mate3, MoverScore::mateIn(3)), MoveClass::Best, "finds a faster mate");
        expectClass(scores(mate3, mate5), MoveClass::Excellent, "mate 2 moves slower");
        expectClass(scores(mate3, mate6), MoveClass::Good, "mate 3 moves slower");
        expectClass(scores(mate3, MoverScore::centipawns(900)), MoveClass::Blunder,
                    "throws away a forced mate (still +9)");
        expectClass(scores(mate3, mated1), MoveClass::Blunder, "from mating to mated");

        expectClass(scores(MoverScore::centipawns(50), mated2), MoveClass::Blunder,
                    "allows a forced mate");
        expectClass(scores(MoverScore::centipawns(-800), mated2), MoveClass::Blunder,
                    "allows a forced mate when already lost");
        expectClass(scores(mated2, mated2), MoveClass::Best, "already mated, resists longest");
        expectClass(scores(mated2, mated1), MoveClass::Inaccuracy, "already mated, mated sooner");
        expectClass(scores(mated2, MoverScore::centipawns(-500)), MoveClass::Best,
                    "escapes a mate the search saw");
        expectClass(scores(MoverScore::centipawns(300), MoverScore::mateIn(5)), MoveClass::Best,
                    "finds a mate the search missed");

        // Mate rules beat the same-move rule only when not the engine move.
        ClassifyInput same = scores(mate3, mate3);
        same.playedIsBest = true;
        expectClass(same, MoveClass::Best, "engine move with mate");
    }

    void brilliantTests()
    {
        ClassifyInput bestSac = cp(120, 120, true);
        bestSac.playedIsBest = true;
        expectClass(bestSac, MoveClass::Brilliant, "best + sacrifice");

        expectClass(cp(120, 105, true), MoveClass::Brilliant, "excellent + sacrifice");
        expectClass(cp(120, 70, true), MoveClass::Good, "good + sacrifice stays good");
        expectClass(cp(120, -300, true), MoveClass::Blunder, "losing sacrifice is a blunder");

        ClassifyInput lostSac = cp(-300, -300, true);
        lostSac.playedIsBest = true;
        expectClass(lostSac, MoveClass::Best, "best sacrifice but -3.00 after: only best");

        ClassifyInput edgeSac = cp(-100, -100, true);
        edgeSac.playedIsBest = true;
        expectClass(edgeSac, MoveClass::Brilliant, "-1.00 after is still allowed");

        ClassifyInput mateSac = scores(MoverScore::mateIn(3), MoverScore::mateIn(3), true);
        expectClass(mateSac, MoveClass::Brilliant, "mating sacrifice");

        ClassifyInput matedSac = scores(MoverScore::mateIn(-4), MoverScore::mateIn(-4), true);
        expectClass(matedSac, MoveClass::Best, "sacrifice while getting mated is not brilliant");

        ClassifyInput noSac = cp(120, 120, false);
        noSac.playedIsBest = true;
        expectClass(noSac, MoveClass::Best, "best without sacrifice");
    }

    void sacrificeTests()
    {
        const auto given = [](const std::string &fen, const std::string &move, bool expected,
                              int expectedGiven)
        {
            const chess::Position position = chess::Position::fromFEN(fen);
            int material = -12345;
            const bool sacrifice = search::isSacrifice(position, uci(position, move), &material);
            check(sacrifice == expected, "sacrifice " + move + " in " + fen + ": got " +
                                             (sacrifice ? "true" : "false") + ", given " +
                                             std::to_string(material));
            check(material == expectedGiven, "given material for " + move + ": expected " +
                                                  std::to_string(expectedGiven) + ", got " +
                                                  std::to_string(material));
        };

        // Quiet opening move: nothing given.
        given(chess::Position::startingPosition().toFEN(), "e2e4", false, 0);

        // Exchange on c6 when the bishop is attacked by a6: Bxc6 dxc6 is an
        // even trade, and passing would have lost the bishop, so the move
        // keeps 400 more than the baseline (bishop saved + Nxe5 later).
        given("r1bqkbnr/1ppp1ppp/p1n5/1B2p3/4P3/5N2/PPPP1PPP/RNBQK2R w KQkq - 0 4", "b5c6", false,
              -400);

        // Plain even trade: Bxd6 cxd6 (bishop for knight).
        given("4k3/2p5/3n4/8/5B2/8/8/4K3 w - - 0 1", "f4d6", false, 0);

        // Nxe5? Nxe5 in the Italian: knight for a pawn (200) = sacrifice.
        given("r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3", "f3e5", true,
              200);

        // Rook takes a pawn defended by a pawn: gives R for P (400).
        given("4k3/2p5/3p4/8/8/8/8/3RK3 w - - 0 1", "d1d6", true, 400);

        // Greek gift Bxh7+ Kxh7: bishop for a pawn (200).
        given("rnbq1rk1/pppn1ppp/4p3/3pP3/1b1P4/2NB1N2/PPP2PPP/R1BQK2R w KQ - 0 7", "d3h7", true,
              200);

        // A piece that was already hanging stays hanging: not a sacrifice.
        given("4k3/8/3p4/4N3/8/8/8/4K3 w - - 0 1", "e1e2", false, 0);

        // Moving the hanging piece to safety: not a sacrifice (gains 300
        // compared with passing).
        given("4k3/8/3p4/4N3/8/8/8/4K3 w - - 0 1", "e5c4", false, -300);

        // Moving a safe knight onto a pawn-defended square: gives N (300).
        given("4k3/8/3p4/8/2N5/8/8/4K3 w - - 0 1", "c4e5", true, 300);

        // In check: baseline is the plain material (Kxe2 wins a rook).
        given("4k3/8/8/8/8/8/4r3/4K3 w - - 0 1", "e1e2", false, -500);

        // Queen deflection Qd8+ Rxd8 Rxd8#: queen for rook (400).
        given("2r3k1/5ppp/8/3Q4/8/8/q4PPP/3R2K1 w - - 0 1", "d5d8", true, 400);
    }

    void analysisTests()
    {
        std::cout << "real analyses (depth 8):\n";

        // Hanging the queen to Nf6xh5.
        {
            const auto a = analyze("rnbqkb1r/pppp1ppp/5n2/4p3/4P3/8/PPPP1PPP/RNBQKBNR w KQkq - 2 3",
                                   "d1h5", 8);
            check(a.ok, "Qh5 analysed");
            check(a.result.cls == MoveClass::Blunder, "Qh5?? hanging the queen is a blunder");
            check(a.searches == 2, "non-engine move needs 2 searches");
        }

        // Scholar's mate Qxf7#.
        const std::string scholar =
            "r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4";
        {
            const auto a = analyze(scholar, "h5f7", 8);
            check(a.ok, "Qxf7# analysed");
            check(a.result.cls == MoveClass::Best, "Qxf7# is best");
            check(a.input.best.mate && a.input.best.matePlies == 1, "best is mate in 1 ply");
            check(a.input.playedIsBest && a.searches == 1, "engine move: 1 search");
        }

        // Missing that mate.
        {
            const auto a = analyze(scholar, "a2a3", 8);
            check(a.result.cls == MoveClass::Blunder, "missing mate in 1 is a blunder");
            check(std::string(a.result.rule) == "throws-away-forced-mate", "missed mate rule");
        }

        // Queen deflection: mate in 2 with a queen sacrifice = brilliant.
        const std::string deflection = "2r3k1/5ppp/8/3Q4/8/8/q4PPP/3R2K1 w - - 0 1";
        {
            const auto a = analyze(deflection, "d5d8", 8);
            check(a.input.sacrifice, "Qd8+ is a sacrifice");
            check(a.result.cls == MoveClass::Brilliant, "Qd8+!! is brilliant");
        }
        {
            const auto a = analyze(deflection, "g2g3", 8);
            check(a.result.cls == MoveClass::Blunder, "g3 misses the mate in 2");
        }

        // Opening move at the real depth: a sound move, never worse than good.
        {
            const auto a = analyze(chess::Position::startingPosition().toFEN(), "e2e4",
                                   search::kClassifyDepth);
            check(a.ok, "1.e4 analysed");
            check(a.result.cls == MoveClass::Best || a.result.cls == MoveClass::Excellent ||
                      a.result.cls == MoveClass::Good,
                  "1.e4 is best, excellent or good");
            check(a.searches == 1 || a.searches == 2, "1 or 2 searches");
        }

        // Deterministic: the same input gives the same answer.
        {
            const auto a = analyze(chess::Position::startingPosition().toFEN(), "g1h3", 10);
            const auto b = analyze(chess::Position::startingPosition().toFEN(), "g1h3", 10);
            check(a.result.cls == b.result.cls && a.input.best.cp == b.input.best.cp &&
                      a.input.played.cp == b.input.played.cp && a.nodes == b.nodes,
                  "analysis is deterministic");
        }

        // Stop flag: abandoned analysis reports !ok.
        {
            std::atomic<bool> stop{true};
            search::AnalyzeLimits limits;
            limits.stop = &stop;
            const chess::Position start = chess::Position::startingPosition();
            const auto a = search::analyzeMove(start, uci(start, "e2e4"), {}, limits);
            check(!a.ok, "stopped analysis is not ok");
        }

        // Illegal move.
        {
            const chess::Position start = chess::Position::startingPosition();
            chess::Move bogus;
            bogus.from = 12; // e2
            bogus.to = 36;   // e5
            check(!search::analyzeMove(start, bogus, {}).ok, "illegal move is not analysed");
        }
    }

    void defaultOffTests()
    {
        check(!search::kMoveClassifiersDefault, "MoveClassifiers default is off");

        std::ostringstream out;
        {
            search::UciEngine engine(out);
            engine.handleCommand("uci");
            check(out.str().find("option name MoveClassifiers type check default false") !=
                      std::string::npos,
                  "uci lists MoveClassifiers default false");

            // Off: a position command prints nothing extra.
            out.str("");
            engine.handleCommand("position startpos moves e2e4 e7e5");
            check(out.str().find("classify") == std::string::npos, "off: no classification");

            // On: the last move is classified.
            engine.handleCommand("setoption name MoveClassifiers value true");
            out.str("");
            engine.handleCommand("position startpos moves e2e4 e7e5 d1h5");
            check(out.str().find("info string classify move d1h5 class ") != std::string::npos,
                  "on: last move classified");
            std::cout << "  uci: " << out.str();

            // Back off again.
            engine.handleCommand("setoption name MoveClassifiers value false");
            out.str("");
            engine.handleCommand("position startpos moves e2e4");
            check(out.str().find("classify") == std::string::npos, "off again: nothing");

            // No moves: nothing to classify even when on.
            engine.handleCommand("setoption name MoveClassifiers value true");
            out.str("");
            engine.handleCommand("position startpos");
            check(out.str().find("classify") == std::string::npos, "no moves: nothing");
            engine.handleCommand("quit");
        }
    }

} // namespace

int main()
{
    winChanceTests();
    centipawnTests();
    boundaryTests();
    mateTests();
    brilliantTests();
    sacrificeTests();
    analysisTests();
    defaultOffTests();

    if (failures == 0)
    {
        std::cout << "All move classifier tests passed\n";
        return 0;
    }

    std::cerr << failures << " move classifier test(s) failed\n";
    return 1;
}
