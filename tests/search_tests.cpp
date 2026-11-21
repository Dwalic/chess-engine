#include "search/basic_search.hpp"
#include "search/search_board.hpp"
#include "search/uci.hpp"

#include "chess/move_generator.hpp"
#include "chess/notation.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace chess;

void require(bool condition, const std::string &message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

bool isLegal(const Position &position, const Move &move)
{
    const auto moves = MoveGenerator::generateLegalMoves(position);
    return std::find(moves.begin(), moves.end(), move) != moves.end();
}

void requireBestMove(
    const std::string &name,
    const std::string &fen,
    int depth,
    const std::string &expectedUci,
    bool expectMate)
{
    const Position position = Position::fromFEN(fen);
    const search::SearchResult result =
        search::searchBestMove(position, depth);

    require(result.hasMove, name + ": no move returned");
    require(isLegal(position, result.bestMove), name + ": illegal move");

    const std::string uci = moveToUci(result.bestMove);

    std::cout << name << " depth " << depth << ": " << uci
              << " score " << result.score
              << " nodes " << result.nodes << "\n";

    require(
        expectedUci.empty() || uci == expectedUci,
        name + ": expected " + expectedUci + " but got " + uci);

    if (expectMate)
    {
        // Mate in one is found at ply 1, so the score must be exactly
        // MateScore - 1 at any depth (shortest mate preferred).
        require(
            result.score == search::MateScore - 1,
            name + ": expected mate-in-1 score, got " +
                std::to_string(result.score));
    }
}

// Mirror a position vertically and swap the colours of every piece.
Position colourFlipped(const Position &position)
{
    Position flipped;

    for (Square square = 0; square < 64; ++square)
    {
        Piece piece = position.pieceAt(square);

        if (!piece.isEmpty())
        {
            piece.color = opposite(piece.color);
        }

        flipped.setPiece(static_cast<Square>(square ^ 56), piece);
    }

    flipped.setSideToMove(opposite(position.sideToMove()));
    return flipped;
}

// Drive a UciEngine with the given lines and return everything it printed,
// one entry per output line (waits for any running search to finish).
std::vector<std::string> runUci(
    search::UciEngine &engine,
    std::ostringstream &out,
    const std::vector<std::string> &commands)
{
    out.str("");
    out.clear();

    for (const std::string &command : commands)
    {
        engine.handleCommand(command);
    }

    engine.waitForSearch();

    std::vector<std::string> lines;
    std::istringstream in(out.str());
    std::string line;

    while (std::getline(in, line))
    {
        lines.push_back(line);
    }

    return lines;
}

// The last line must be exactly "bestmove <uci move>" with a legal move
// (or "bestmove 0000" when expectNone), and every line before it must be
// an "info" line. Returns the move text.
std::string requireBestMoveLine(
    const std::string &name,
    const std::vector<std::string> &lines,
    const Position &position,
    bool expectNone = false)
{
    require(!lines.empty(), name + ": no output");

    for (std::size_t i = 0; i + 1 < lines.size(); ++i)
    {
        require(lines[i].rfind("info ", 0) == 0,
                name + ": unexpected line before bestmove '" + lines[i] +
                    "'");
    }

    const std::string &last = lines.back();

    if (expectNone)
    {
        require(last == "bestmove 0000",
                name + ": expected 'bestmove 0000', got '" + last + "'");
        return "0000";
    }

    static const std::regex format("^bestmove [a-h][1-8][a-h][1-8][qrbn]?$");
    require(std::regex_match(last, format),
            name + ": bad bestmove line '" + last + "'");

    const std::string uci = last.substr(9);
    require(parseUciMove(position, uci).has_value(),
            name + ": bestmove " + uci + " is not legal");

    return uci;
}

long long elapsedMs(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now() - start)
        .count();
}

void testUci()
{
    std::ostringstream out;
    search::UciEngine engine(out);

    // Handshake.
    {
        const auto lines = runUci(engine, out, {"uci"});
        require(lines.size() >= 2, "uci: too little output");
        require(lines.front().rfind("id name ", 0) == 0,
                "uci: first line should be 'id name ...'");
        require(lines.back() == "uciok", "uci: last line should be uciok");

        require(runUci(engine, out, {"isready"}) ==
                    std::vector<std::string>{"readyok"},
                "isready: expected exactly 'readyok'");

        // Options, unknown commands, ucinewgame and a stray stop print
        // nothing in UCI mode (and do not crash).
        require(runUci(engine, out,
                       {"setoption name Hash value 16",
                        "setoption name UCI_Elo value 1500",
                        "debug on", "xyzzy 1 2 3", "ucinewgame", "stop"})
                    .empty(),
                "ignored commands should print nothing");
    }

    // position ... moves ...
    {
        runUci(engine, out,
               {"position startpos moves e2e4 e7e5 g1f3 b8c6 f1c4 g8f6 e1g1"});
        require(engine.position().toFEN() ==
                    "r1bqkb1r/pppp1ppp/2n2n2/4p3/2B1P3/5N2/PPPP1PPP/"
                    "RNBQ1RK1 b kq - 5 4",
                "position startpos moves: wrong FEN " +
                    engine.position().toFEN());

        runUci(engine, out,
               {"position fen 8/P6k/8/8/8/8/8/K7 w - - 0 1 moves a7a8q h7g6"});
        require(engine.position().toFEN() == "Q7/8/6k1/8/8/8/8/K7 w - - 1 2",
                "position fen moves (promotion): wrong FEN " +
                    engine.position().toFEN());

        runUci(engine, out, {"ucinewgame"});
        require(engine.position().toFEN() ==
                    Position::startingPosition().toFEN(),
                "ucinewgame should reset to the start position");

        // An illegal move rejects the command and keeps the old position.
        const std::string before = engine.position().toFEN();
        runUci(engine, out, {"position startpos moves e2e5"});
        require(engine.position().toFEN() == before,
                "illegal move in position should be rejected");
    }

    // go variants: output ends with exactly "bestmove <move>".
    {
        runUci(engine, out, {"position startpos moves e2e4"});
        const Position afterE4 = engine.position();

        requireBestMoveLine("go depth 3",
                            runUci(engine, out, {"go depth 3"}), afterE4);
        requireBestMoveLine("go", runUci(engine, out, {"go"}), afterE4);

        auto t0 = std::chrono::steady_clock::now();
        requireBestMoveLine("go movetime 150",
                            runUci(engine, out, {"go movetime 150"}),
                            afterE4);
        auto ms = elapsedMs(t0);
        require(ms < 400, "go movetime 150 took " + std::to_string(ms) + "ms");

        t0 = std::chrono::steady_clock::now();
        requireBestMoveLine(
            "go wtime/btime",
            runUci(engine, out,
                   {"go wtime 300 btime 300 winc 0 binc 0 movestogo 5"}),
            afterE4);
        ms = elapsedMs(t0);
        require(ms < 300, "go with 300ms on the clock took " +
                              std::to_string(ms) + "ms");

        // Mate in one is played.
        runUci(engine, out,
               {"position startpos moves e2e4 e7e5 d1h5 b8c6 f1c4 g8f6"});
        const Position scholar = engine.position();
        require(requireBestMoveLine("scholar",
                                    runUci(engine, out, {"go movetime 300"}),
                                    scholar) == "h5f7",
                "go should find Qxf7#");

        // No legal moves.
        runUci(engine, out, {"position fen 7k/5Q2/6K1/8/8/8/8/8 b - - 0 1"});
        requireBestMoveLine("stalemate", runUci(engine, out, {"go depth 3"}),
                            engine.position(), true);

        // go infinite answers isready while searching and bestmove on stop.
        runUci(engine, out, {"position startpos"});
        out.str("");
        engine.handleCommand("go infinite");
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        engine.handleCommand("isready");
        engine.handleCommand("stop");
        const std::string text = out.str();
        require(text.find("readyok") != std::string::npos,
                "isready should be answered during search");
        require(text.find("bestmove ") != std::string::npos,
                "stop should produce a bestmove");
    }

    // The time budget never plans more than half the clock.
    for (std::int64_t remaining : {0, 1, 30, 100, 500, 1000, 10000, 600000})
    {
        for (std::int64_t inc : {0, 100, 2000})
        {
            for (int movesToGo : {0, 1, 5, 40})
            {
                const auto budget =
                    search::computeTimeBudget(remaining, inc, movesToGo);
                require(budget.softMs >= 1 && budget.softMs <= budget.hardMs,
                        "time budget: soft should be in [1, hard]");
                require(budget.hardMs <=
                            std::max<std::int64_t>(remaining / 2, 1),
                        "time budget exceeds half the clock");
            }
        }
    }

    std::cout << "uci tests passed\n";
}

// Walk the game tree to the given depth on both chess::Position (copy per
// node, MoveGenerator) and search::SearchBoard (make/unmake) at once. At
// every node the SearchBoard legal moves must be exactly the
// MoveGenerator legal moves in the same order (the search relies on that to
// visit the same nodes), the in-check / has-a-legal-move answers must agree,
// and unmake must restore the board. Returns the perft count.
std::uint64_t searchBoardPerft(
    const Position &position,
    search::SearchBoard &board,
    int depth)
{
    const auto expected = MoveGenerator::generateLegalMoves(position);
    const bool inCheck = board.inCheck();

    require(inCheck == MoveGenerator::isKingInCheck(
                           position, position.sideToMove()),
            "SearchBoard in-check differs at " + position.toFEN());
    require(board.hasLegalMove(inCheck) == !expected.empty(),
            "SearchBoard hasLegalMove differs at " + position.toFEN());

    search::MoveList list;
    board.generate(list, inCheck);

    std::vector<Move> legal;

    for (int i = 0; i < list.count; ++i)
    {
        if (board.isLegal(list.moves[i], inCheck))
        {
            legal.push_back(list.moves[i]);
        }
    }

    require(legal == expected,
            "SearchBoard legal moves differ at " + position.toFEN());

    // The staged generators must split the full list exactly: noisy = the
    // moves with key > 0, quiet = the moves with key 0, each in generation
    // order.
    search::MoveList noisy;
    search::MoveList quiet;
    board.generateNoisy(noisy);
    board.generateQuiet(quiet, inCheck);

    std::vector<Move> allNoisy, allQuiet, stagedNoisy, stagedQuiet;

    for (int i = 0; i < list.count; ++i)
    {
        (list.keys[i] > 0 ? allNoisy : allQuiet).push_back(list.moves[i]);
        require(list.keys[i] >= 0, "negative ordering key");
    }

    for (int i = 0; i < noisy.count; ++i)
    {
        stagedNoisy.push_back(noisy.moves[i]);
    }

    for (int i = 0; i < quiet.count; ++i)
    {
        stagedQuiet.push_back(quiet.moves[i]);
    }

    require(stagedNoisy == allNoisy && stagedQuiet == allQuiet,
            "SearchBoard staged generation differs at " + position.toFEN());

    if (depth <= 1)
    {
        return legal.size();
    }

    std::uint64_t nodes = 0;
    const std::uint64_t keyBefore = board.key();

    for (const Move &move : legal)
    {
        Position next = position;
        next.makeMove(move);

        require(board.isPseudoLegal(move, inCheck),
                "SearchBoard isPseudoLegal rejects " + moveToUci(move));
        const search::SearchBoard::Undo undo = board.make(move);

        for (Square square = 0; square < 64; ++square)
        {
            require(board.mirror().pieceAt(square) == next.pieceAt(square),
                    "SearchBoard make differs after " + moveToUci(move) +
                        " at " + position.toFEN());
        }

        require(board.halfmoveClock() == next.halfmoveClock(),
                "SearchBoard halfmove clock differs");
        require(board.key() == search::SearchBoard(next).key(),
                "SearchBoard incremental hash key differs after " +
                    moveToUci(move) + " at " + position.toFEN());
        require(board.psqScore() == search::evaluate(next),
                "SearchBoard incremental evaluation differs after " +
                    moveToUci(move) + " at " + position.toFEN());

        nodes += searchBoardPerft(next, board, depth - 1);
        board.unmake(move, undo);

        require(board.key() == keyBefore, "SearchBoard unmake key differs");
        require(board.psqScore() == search::evaluate(position),
                "SearchBoard unmake evaluation differs");

        // Null move: side to move and key change, then come back exactly.
        if (!inCheck)
        {
            const search::SearchBoard::NullUndo nullUndo = board.makeNull();
            require(board.sideToMove() != (position.sideToMove() ==
                                                   chess::Color::White
                                               ? 0
                                               : 1) &&
                        board.key() != keyBefore,
                    "SearchBoard null move did not pass the turn");
            board.unmakeNull(nullUndo);
            require(board.key() == keyBefore &&
                        board.halfmoveClock() == position.halfmoveClock(),
                    "SearchBoard null move undo differs");
        }

        for (Square square = 0; square < 64; ++square)
        {
            require(board.mirror().pieceAt(square) ==
                        position.pieceAt(square),
                    "SearchBoard unmake differs after " + moveToUci(move) +
                        " at " + position.toFEN());
        }
    }

    return nodes;
}

void testSearchBoard()
{
    struct Case
    {
        const char *name;
        const char *fen;
        int depth;
        std::uint64_t expected;
    };

    const Case cases[] = {
        {"start", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
         4, 197281},
        {"kiwipete",
         "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
         3, 97862},
        {"endgame", "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 5, 674624},
        {"promotions",
         "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
         3, 9467},
        {"promotions mirrored",
         "r2q1rk1/pP1p2pp/Q4n2/bbp1p3/Np6/1B3NBn/pPPP1PPP/R3K2R b KQ - 0 1",
         3, 9467},
        {"position 5",
         "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 3,
         62379},
        {"position 6",
         "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
         3, 89890},
        // En passant that would expose the king along the rank.
        {"ep pin", "8/8/8/K2pP2r/8/8/8/7k w - d6 0 1", 3, 528},
    };

    for (const Case &c : cases)
    {
        const Position position = Position::fromFEN(c.fen);
        search::SearchBoard board(position);
        const std::uint64_t nodes = searchBoardPerft(position, board, c.depth);

        std::cout << "SearchBoard perft " << c.name << " depth " << c.depth
                  << ": " << nodes << '\n';

        require(nodes == c.expected,
                std::string("SearchBoard perft ") + c.name + " expected " +
                    std::to_string(c.expected) + " got " +
                    std::to_string(nodes));
    }
}

// Search features (killers, history, hash table, PVS, quiescence,
// repetition): with all of them off the search must be exactly the original
// basic search, and the ones that only speed up a fixed-depth alpha-beta
// search must not change its result on these positions.
void testSearchFeatures()
{
    const search::SearchOptions defaults = search::searchOptions();

    search::SearchOptions off;
    off.killerMoves = false;
    off.historyHeuristic = false;
    off.transpositionTable = false;
    off.principalVariationSearch = false;
    off.quiescence = false;
    off.deltaPruning = false;
    off.repetitionDetection = false;
    off.nullMove = false;
    off.lateMoveReductions = false;
    off.lateMovePruning = false;
    off.futilityPruning = false;
    off.reverseFutility = false;
    off.razoring = false;
    off.checkExtension = false;

    // Exact numbers of the original copy-per-node search.
    search::setSearchOptions(off);
    {
        const search::SearchResult start =
            search::searchBestMove(Position::startingPosition(), 3);
        require(start.nodes == 2043 && start.score == 71 &&
                    moveToUci(start.bestMove) == "d2d4",
                "all features off: startpos depth 3 should be d2d4 +71 in "
                "2043 nodes, got " +
                    moveToUci(start.bestMove) + " " +
                    std::to_string(start.score) + " " +
                    std::to_string(start.nodes));

        const search::SearchResult kiwi = search::searchBestMove(
            Position::fromFEN("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/"
                              "PPPBBPPP/R3K2R w KQkq - 0 1"),
            4);
        require(kiwi.nodes == 6636 && kiwi.score == -5 &&
                    moveToUci(kiwi.bestMove) == "e2a6",
                "all features off: kiwipete depth 4 should be e2a6 -5 in "
                "6636 nodes");
    }

    // Move ordering, hash table and PVS only prune more: same score. (The
    // selective search options change the score by design, so they are
    // off here and tested below.)
    search::SearchOptions ordering = defaults;
    ordering.quiescence = false;
    ordering.repetitionDetection = false;
    ordering.nullMove = false;
    ordering.lateMoveReductions = false;
    ordering.lateMovePruning = false;
    ordering.futilityPruning = false;
    ordering.reverseFutility = false;
    ordering.razoring = false;
    ordering.checkExtension = false;

    const char *fens[] = {
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    };

    for (const char *fen : fens)
    {
        const Position position = Position::fromFEN(fen);

        search::setSearchOptions(off);
        const search::SearchResult plain = search::searchBestMove(position, 5);

        search::setSearchOptions(ordering);
        const search::SearchResult fast = search::searchBestMove(position, 5);

        std::cout << "features off/on depth 5: " << plain.score << " in "
                  << plain.nodes << " nodes vs " << fast.score << " in "
                  << fast.nodes << " nodes (" << fen << ")\n";

        require(plain.score == fast.score,
                std::string("ordering/TT/PVS changed the score at ") + fen);
        require(fast.nodes < plain.nodes,
                std::string("ordering/TT/PVS should search fewer nodes at ") +
                    fen);
    }

    // Selective search (null move, LMR, futility, ...): far fewer nodes at
    // the same depth, still a legal move.
    for (const char *fen : fens)
    {
        const Position position = Position::fromFEN(fen);
        search::SearchOptions full = defaults;
        full.nullMove = full.lateMoveReductions = full.lateMovePruning =
            full.futilityPruning = full.reverseFutility = full.razoring =
                full.checkExtension = false;

        search::setSearchOptions(full);
        const search::SearchResult wide = search::searchBestMove(position, 6);

        search::setSearchOptions(defaults);
        const search::SearchResult pruned =
            search::searchBestMove(position, 6);

        std::cout << "selective off/on depth 6: " << wide.nodes << " vs "
                  << pruned.nodes << " nodes, " << moveToUci(wide.bestMove)
                  << " vs " << moveToUci(pruned.bestMove) << " (" << fen
                  << ")\n";

        require(pruned.hasMove && isLegal(position, pruned.bestMove),
                std::string("selective search: illegal move at ") + fen);
        require(pruned.nodes < wide.nodes,
                std::string("selective search should search fewer nodes "
                            "at ") +
                    fen);
    }

    // WAC.001 (Qg6, mate in 2): the pruning must not hide it.
    {
        search::setSearchOptions(defaults);
        const search::SearchResult wac = search::searchBestMove(
            Position::fromFEN("2rr3k/pp3pp1/1nnqbN1p/3pN3/2pP4/2P3Q1/PPB4P/"
                              "R4RK1 w - - 0 1"),
            6);
        require(search::mateInMoves(wac.score) == 2 &&
                    moveToUci(wac.bestMove) == "g3g6",
                "selective search: WAC.001 should be Qg6 mate in 2, got " +
                    moveToUci(wac.bestMove) + " " +
                    std::to_string(wac.score));
    }

    // Mate scores survive the hash table (stored relative to the node)
    // and quiescence: the same mate with everything on as with it off.
    const char *mates[] = {
        "6k1/5ppp/8/8/8/8/8/R5K1 w - - 0 1",
        "r2qkb1r/pp2nppp/3p4/2pNN1B1/2BnP3/3P4/PPP2PPP/R2bK2R w KQkq - 1 1",
    };

    for (const char *fen : mates)
    {
        const Position position = Position::fromFEN(fen);

        search::setSearchOptions(off);
        const search::SearchResult plain = search::searchBestMove(position, 4);

        search::setSearchOptions(defaults);
        const search::SearchResult fast = search::searchBestMove(position, 4);

        require(search::isMateScore(plain.score) && fast.score == plain.score,
                std::string("mate score differs with features on at ") + fen);
    }

    // Repetition: knights out and back is the start position again.
    {
        const Position start = Position::startingPosition();
        search::SearchBoard board(start);
        const char *moves[] = {"g1f3", "g8f6", "f3g1", "f6g8"};
        Position current = start;

        for (const char *text : moves)
        {
            require(!board.isRepetition(), "repetition too early");
            const Move move = *parseUciMove(current, text);
            board.make(move);
            current.makeMove(move);
        }

        require(board.isRepetition(), "knights out and back should repeat");
        require(board.key() == search::SearchBoard(start).key(),
                "repeated position should have the start key");

        // The same through the game history passed in by the UCI layer.
        search::SearchBoard fromHistory(current);
        require(!fromHistory.isRepetition(), "no history yet");
        Position replay = start;
        fromHistory.addHistory(search::SearchBoard(replay).key());

        for (int i = 0; i < 3; ++i)
        {
            replay.makeMove(*parseUciMove(replay, moves[i]));
            fromHistory.addHistory(search::SearchBoard(replay).key());
        }

        require(fromHistory.isRepetition(),
                "repetition through the game history");
    }

    // UCI option parsing.
    {
        std::ostringstream out;
        search::UciEngine engine(out);
        runUci(engine, out,
               {"setoption name Quiescence value false",
                "setoption name PVS value false",
                "setoption name Hash value 4"});
        require(!search::searchOptions().quiescence &&
                    !search::searchOptions().principalVariationSearch &&
                    search::searchOptions().transpositionTable,
                "setoption did not switch the search features");

        runUci(engine, out,
               {"setoption name NullMove value false",
                "setoption name LMR value false",
                "setoption name Razoring value true"});
        require(!search::searchOptions().nullMove &&
                    !search::searchOptions().lateMoveReductions &&
                    search::searchOptions().razoring &&
                    search::searchOptions().futilityPruning,
                "setoption did not switch the pruning options");

        const auto lines = runUci(engine, out, {"uci"});
        require(std::find(lines.begin(), lines.end(),
                          "option name NullMove type check default "
                          "false") != lines.end(),
                "uci should list the NullMove option");
        require(std::find(lines.begin(), lines.end(),
                          "option name Hash type spin default 16 min 1 max "
                          "4096") != lines.end(),
                "uci should list the Hash option");
    }

    search::setSearchOptions(defaults);
    search::setHashSizeMb(search::DefaultHashMb);
}

int main()
{
    try
    {
        // Evaluation basics.
        const Position start = Position::startingPosition();

        require(search::evaluate(start) == 0, "start position should be 0");

        require(
            search::pieceSquareValue({PieceType::Knight, Color::White},
                                     makeSquare(4, 3)) == 352,
            "white knight on e4 should be 352");
        require(
            search::pieceSquareValue({PieceType::Knight, Color::Black},
                                     makeSquare(4, 4)) == 352,
            "black knight on e5 should be 352 (mirrored)");
        require(
            search::pieceSquareValue({PieceType::King, Color::White},
                                     makeSquare(4, 0)) == 0,
            "king should be excluded from the material sum");

        const Position kiwipete = Position::fromFEN(
            "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1");

        require(
            search::evaluate(colourFlipped(kiwipete)) ==
                -search::evaluate(kiwipete),
            "evaluation should be colour symmetric");
        require(
            search::evaluateForSideToMove(colourFlipped(kiwipete)) ==
                search::evaluateForSideToMove(kiwipete),
            "side-to-move evaluation should be colour symmetric");

        // Start position: a legal move at depth 3, timed.
        {
            const auto t0 = std::chrono::steady_clock::now();
            const search::SearchResult result =
                search::searchBestMove(start, 3);
            const auto ms =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - t0)
                    .count();

            require(result.hasMove, "start: no move returned");
            require(isLegal(start, result.bestMove), "start: illegal move");

            std::cout << "startpos depth 3: "
                      << moveToUci(result.bestMove)
                      << " score " << result.score
                      << " nodes " << result.nodes
                      << " time " << ms << "ms\n";
        }

        // Mate in one, both colours, and at higher depth (must still pick
        // the immediate mate).
        requireBestMove(
            "back rank (white)",
            "6k1/5ppp/8/8/8/8/8/R5K1 w - - 0 1",
            1, "a1a8", true);
        requireBestMove(
            "back rank (white)",
            "6k1/5ppp/8/8/8/8/8/R5K1 w - - 0 1",
            3, "a1a8", true);
        requireBestMove(
            "back rank (black)",
            "r5k1/8/8/8/8/8/5PPP/6K1 b - - 0 1",
            3, "a8a1", true);
        requireBestMove(
            "scholar's mate",
            "r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4",
            3, "h5f7", true);

        // Free queen should be taken.
        requireBestMove(
            "hanging queen",
            "4k3/8/8/3q4/8/8/8/3QK3 w - - 0 1",
            3, "d1d5", false);

        // Root positions with no legal moves.
        {
            const search::SearchResult stalemate = search::searchBestMove(
                Position::fromFEN("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1"), 3);

            require(!stalemate.hasMove, "stalemate: should have no move");
            require(stalemate.score == 0, "stalemate: score should be 0");

            const search::SearchResult mated = search::searchBestMove(
                Position::fromFEN("R5k1/5ppp/8/8/8/8/8/6K1 b - - 1 1"), 3);

            require(!mated.hasMove, "checkmate: should have no move");
            require(
                mated.score == -search::MateScore,
                "checkmate: score should be -MateScore");
        }

        // Avoid stalemating when a mate is available: white K+Q vs K.
        // Qf8# mates, while Qf7?? stalemates. Any move is accepted as long
        // as the score is mate in one (in case of several mating moves).
        requireBestMove(
            "mate not stalemate",
            "7k/8/6K1/8/8/8/8/5Q2 w - - 0 1",
            3, "", true);

        testUci();
        testSearchBoard();
        testSearchFeatures();
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAILED: " << error.what() << "\n";
        return 1;
    }

    std::cout << "All search tests passed.\n";
    return 0;
}
