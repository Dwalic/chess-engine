// Plays against basic_search.exe through engine_ui/engine_process.cpp, the
// same UCI process client the GUI's "Opponent: Basic search" mode uses, and
// checks that every engine reply is a legal move.
//
//   engine_play_tests <path to basic_search.exe> [--stdin]
//
// The human side plays a fixed list of moves (falling back to the first
// legal move when a listed move is not legal). With --stdin the human moves
// are read from standard input instead (UCI notation, whitespace separated),
// so a game can be piped in:
//   echo e2e4 g1f3 f1c4 | engine_play_tests basic_search.exe --stdin

#include "engine_process.hpp"
#include "search_info.hpp"
#include "think_time.hpp"

#include "chess/game.hpp"
#include "chess/notation.hpp"

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

    void require(bool condition, const std::string &message)
    {
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }

    std::string positionCommand(const std::string &startFen, const chess::Game &game)
    {
        std::string command = "position fen " + startFen;

        if (!game.history().empty())
        {
            command += " moves";

            for (const chess::MoveRecord &record : game.history())
            {
                command += " " + chess::moveToUci(record.move);
            }
        }

        return command;
    }

    // Asks the engine for a move, checks it is legal and plays it.
    void engineMove(chess_ui::EngineProcess &engine,
                    const std::string &startFen,
                    chess::Game &game)
    {
        chess_ui::SearchInfo info;
        info.depth = -1;
        const std::string reply =
            engine.bestMove(positionCommand(startFen, game), chess_ui::goMoveTimeCommand(200),
                            &info);

        require(!reply.empty(), "engine returned no move");
        // The GUI shows these after every engine move.
        require(info.depth >= 1 && info.nodes > 0,
                "no \"info depth ... nodes ...\" line before bestmove");
        require(info.hasScore, "no \"score\" on the last info line before bestmove");

        const std::optional<chess::Move> move =
            chess::parseUciMove(game.position(), reply);

        require(move && game.isLegalMove(*move),
                "engine returned an illegal move: " + reply);

        const std::string san = chess::moveToSan(game.position(), *move);
        require(game.makeMove(*move), "could not play engine move " + reply);

        std::cout << "  engine: " << reply << " (" << san << ")  depth " << info.depth
                  << " nodes " << info.nodes << "\n";
    }

    void humanMove(chess::Game &game, const std::string &wanted)
    {
        std::optional<chess::Move> move = chess::parseUciMove(game.position(), wanted);

        if (!move || !game.isLegalMove(*move))
        {
            const std::vector<chess::Move> legal = game.legalMoves();
            require(!legal.empty(), "human has no legal move");
            move = legal.front();
        }

        const std::string san = chess::moveToSan(game.position(), *move);
        require(game.makeMove(*move), "could not play human move");

        std::cout << "  human:  " << chess::moveToUci(*move) << " (" << san << ")\n";
    }

    // The GUI's Think button: presets, default and the go command it sends.
    void checkThinkTime()
    {
        using namespace chess_ui;

        require(kDefaultThinkTimeMs == 1000, "default think time is not 1000 ms");
        require(goMoveTimeCommand(kDefaultThinkTimeMs) == "go movetime 1000",
                "default go command is not \"go movetime 1000\"");
        require(goMoveTimeCommand(5000) == "go movetime 5000", "go command for 5000 ms");

        int ms = kDefaultThinkTimeMs;
        std::vector<int> seen;

        for (std::size_t i = 0; i < kThinkTimePresetsMs.size(); ++i)
        {
            seen.push_back(ms);
            ms = nextThinkTimeMs(ms);
        }

        require(seen == std::vector<int>{1000, 2000, 5000, 10000, 30000},
                "think time presets do not cycle 1s 2s 5s 10s 30s");
        require(ms == kDefaultThinkTimeMs, "think time does not wrap back to 1s");
        require(nextThinkTimeMs(1234) == kThinkTimePresetsMs[0],
                "unknown think time does not reset to the first preset");
        require(thinkTimeLabel(1000) == L"Think: 1s", "label for 1000 ms");
        require(thinkTimeLabel(30000) == L"Think: 30s", "label for 30000 ms");

        std::cout << "think time presets ok\n";
    }

    // Depth / nodes parsing of UCI info lines and the GUI label.
    void checkSearchInfo()
    {
        using namespace chess_ui;

        SearchInfo info;
        require(parseSearchInfo("info depth 9 score cp 31 nodes 1234567 nps 900000 time 1371 pv e2e4",
                                info) &&
                    info.depth == 9 && info.nodes == 1234567,
                "info line with depth and nodes not parsed");
        require(!parseSearchInfo("info string NNUE network loaded: x depth 3 nodes 5", info) &&
                    info.depth == 9,
                "info string line changed the search info");
        require(!parseSearchInfo("info depth 4", info) && info.depth == 9,
                "info line without nodes changed the search info");
        require(!parseSearchInfo("bestmove e2e4", info), "bestmove parsed as info");
        require(info.hasScore && !info.mate && info.score == 31, "cp score not parsed");
        require(searchInfoLabel(info) == L"depth 9  nodes 1,234,567  eval +0.31",
                "search info label");
        require(groupThousands(0) == L"0" && groupThousands(999) == L"999" &&
                    groupThousands(1000) == L"1,000" &&
                    groupThousands(123456789) == L"123,456,789",
                "thousands separators");

        SearchInfo noScore;
        require(parseSearchInfo("info depth 9 nodes 1234567", noScore) && !noScore.hasScore &&
                    searchInfoLabel(noScore) == L"depth 9  nodes 1,234,567",
                "label without a score");
        require(parseSearchInfo("info depth 12 score mate 3 nodes 99 pv d1h5", info) &&
                    info.hasScore && info.mate && info.score == 3,
                "mate score not parsed");
        require(parseSearchInfo("info depth 12 score mate -2 nodes 99", info) && info.mate &&
                    info.score == -2,
                "negative mate score not parsed");
        require(parseSearchInfo("info depth 13 nodes 120", info) && !info.hasScore &&
                    !info.mate,
                "score from an older info line kept");

        std::cout << "search info parsing ok\n";
    }

    // Engine-view UCI score -> white-view eval text.
    void checkEvalWhiteView()
    {
        using namespace chess_ui;

        const auto evalFor = [](const char *line, bool searcherIsWhite)
        {
            SearchInfo info;
            require(parseSearchInfo(line, info), std::string("not parsed: ") + line);
            return evalText(toWhiteView(info, searcherIsWhite));
        };

        // Engine plays white: score unchanged.
        require(evalFor("info depth 7 score cp 35 nodes 450347", true) == L"+0.35",
                "white engine +35 cp");
        require(evalFor("info depth 7 score cp -120 nodes 1", true) == L"-1.20",
                "white engine -120 cp");
        require(evalFor("info depth 7 score mate 3 nodes 1", true) == L"M3",
                "white engine mates in 3");
        require(evalFor("info depth 7 score mate -3 nodes 1", true) == L"-M3",
                "white engine gets mated in 3");

        // Engine plays black: + for the engine means black is better.
        require(evalFor("info depth 7 score cp 35 nodes 1", false) == L"-0.35",
                "black engine +35 cp");
        require(evalFor("info depth 7 score cp -120 nodes 1", false) == L"+1.20",
                "black engine -120 cp");
        require(evalFor("info depth 7 score mate 3 nodes 1", false) == L"-M3",
                "black engine mates in 3");
        require(evalFor("info depth 7 score mate -3 nodes 1", false) == L"M3",
                "black engine gets mated in 3");

        // Formatting edge cases.
        require(evalFor("info depth 1 score cp 0 nodes 1", false) == L"0.00", "zero eval");
        require(evalFor("info depth 1 score cp 5 nodes 1", true) == L"+0.05", "+5 cp");
        require(evalFor("info depth 1 score cp -7 nodes 1", true) == L"-0.07", "-7 cp");
        require(evalFor("info depth 1 score cp 1234 nodes 1", true) == L"+12.34", "+1234 cp");

        SearchInfo full;
        require(parseSearchInfo("info depth 7 score cp 35 nodes 450347", full), "full line");
        require(searchInfoLabel(toWhiteView(full, false)) ==
                    L"depth 7  nodes 450,347  eval -0.35",
                "label with black engine eval");

        std::cout << "eval white view ok\n";
    }

    bool over(const chess::Game &game)
    {
        const chess::GameStatus status = game.status();
        return status != chess::GameStatus::Ongoing &&
               status != chess::GameStatus::Check;
    }

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::cerr << "usage: engine_play_tests <basic_search.exe> [--stdin]\n";
        return 2;
    }

    try
    {
        checkThinkTime();
        checkSearchInfo();
        checkEvalWhiteView();

        const std::string pathUtf8 = argv[1];
        const std::wstring path(pathUtf8.begin(), pathUtf8.end());
        const bool fromStdin = argc > 2 && std::string(argv[2]) == "--stdin";

        std::vector<std::string> humanMoves;

        if (fromStdin)
        {
            std::string token;

            while (std::cin >> token)
            {
                humanMoves.push_back(token);
            }
        }
        else
        {
            humanMoves = {"e2e4", "g1f3", "f1c4", "d2d3", "b1c3", "e1g1",
                          "c1g5", "a2a3"};
        }

        chess_ui::EngineProcess engine;
        std::string error;
        require(engine.start(path, error), "cannot start engine: " + error);

        // 1. Human plays White, basic_search answers as Black.
        std::cout << "game 1: human White vs basic_search Black\n";
        {
            engine.send("ucinewgame");
            chess::Game game;
            const std::string startFen = game.getFEN();

            for (const std::string &wanted : humanMoves)
            {
                if (over(game))
                {
                    break;
                }

                humanMove(game, wanted);

                if (over(game))
                {
                    break;
                }

                engineMove(engine, startFen, game);
            }

            require(game.history().size() >= 2, "game 1 played no moves");
            std::cout << "  final FEN: " << game.getFEN() << "\n";
        }

        // 2. Board flipped: basic_search plays White from a loaded FEN and
        // moves first (the GUI sends "position fen <fen> moves ...").
        std::cout << "game 2: basic_search White from a FEN, human Black\n";
        {
            engine.send("ucinewgame");
            const std::string startFen =
                "r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3";
            chess::Game game(startFen);

            for (int i = 0; i < 4 && !over(game); ++i)
            {
                engineMove(engine, startFen, game);

                if (!over(game))
                {
                    humanMove(game, "");
                }
            }

            require(game.history().size() >= 2, "game 2 played no moves");
        }

        // 3. Mate in one is found (Qxf7#).
        std::cout << "mate in one\n";
        {
            const std::string fen =
                "r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4";
            chess::Game game(fen);
            engineMove(engine, fen, game);
            require(game.status() == chess::GameStatus::Checkmate,
                    "engine missed mate in one");
        }

        // 4. "stop" during "go infinite" still produces a legal bestmove
        // (the GUI does this when the human undoes while it thinks).
        std::cout << "stop during go infinite\n";
        {
            chess::Game game;
            require(engine.send("position startpos") && engine.send("go infinite"),
                    "cannot send go infinite");
            Sleep(200);
            require(engine.send("stop"), "cannot send stop");

            std::string line;
            require(engine.waitFor("bestmove", &line), "no bestmove after stop");

            std::istringstream in(line);
            std::string keyword, reply;
            in >> keyword >> reply;
            const std::optional<chess::Move> move =
                chess::parseUciMove(game.position(), reply);
            require(move && game.isLegalMove(*move),
                    "illegal bestmove after stop: " + reply);
            std::cout << "  engine: " << reply << "\n";
        }

        engine.shutdown();

        // 5. "Opponent: NNUE": a fresh engine loads nets/nn512_v1.nnue with
        // an absolute EvalFile path (as the GUI does), must confirm it with
        // "info string NNUE network loaded" and still play legal moves. A
        // bad path must be reported as a failure, not silently accepted.
        // Skipped when the net is not present (nets/ is not in git).
        std::cout << "NNUE opponent\n";
        const std::wstring net = chess_ui::defaultNnuePath();

        if (net.empty())
        {
            std::cout << "  skipped: nets/nn512_v1.nnue not found\n";
        }
        else
        {
            const std::string netUtf8(net.begin(), net.end());
            require(netUtf8.size() > 2 && netUtf8[1] == ':',
                    "net path is not absolute: " + netUtf8);

            chess_ui::EngineProcess nnueEngine;
            require(nnueEngine.start(path, error), "cannot start engine: " + error);

            std::string info;
            require(!nnueEngine.loadEvalFile("C:/does/not/exist.nnue", info),
                    "a missing EvalFile was reported as loaded");
            std::cout << "  bad path: " << info << "\n";

            require(nnueEngine.loadEvalFile(netUtf8, info),
                    "NNUE net did not load: " + info);
            std::cout << "  " << info << "\n";

            nnueEngine.send("ucinewgame");
            chess::Game game;
            const std::string startFen = game.getFEN();

            for (const std::string &wanted : {"e2e4", "g1f3", "f1c4"})
            {
                if (over(game))
                {
                    break;
                }

                humanMove(game, wanted);

                if (!over(game))
                {
                    engineMove(nnueEngine, startFen, game);
                }
            }

            const std::string fen =
                "r1bqkbnr/pppp1ppp/2n5/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4";
            chess::Game mate(fen);
            engineMove(nnueEngine, fen, mate);
            require(mate.status() == chess::GameStatus::Checkmate,
                    "NNUE engine missed mate in one");

            nnueEngine.shutdown();
        }
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAILED: " << error.what() << "\n";
        return 1;
    }

    std::cout << "All engine play tests passed.\n";
    return 0;
}
