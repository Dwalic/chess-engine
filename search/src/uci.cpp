#include "search/uci.hpp"

#include "chess/notation.hpp"
#include "nnue/nnue.hpp"
#include "search/move_classifier.hpp"
#include "search/opening_book.hpp"
#include "search/search_board.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <utility>
#include <vector>

namespace search
{

    namespace
    {

        using Clock = std::chrono::steady_clock;

        // Depth used by a bare "go" (and other limits we do not support,
        // such as "go nodes"). Depth 4 takes well under a second here.
        constexpr int DefaultGoDepth = 4;

        // Depth used by the console command "basic_go" without a number.
        constexpr int DefaultBasicGoDepth = 3;

        // Kept back from the clock for process / pipe / GUI overhead.
        constexpr std::int64_t ReserveMs = 50;
        constexpr std::int64_t MoveTimeMarginMs = 20;

        std::string formatScore(int score)
        {
            if (isMateScore(score))
            {
                return "mate " + std::to_string(mateInMoves(score));
            }

            return "cp " + std::to_string(score);
        }

        std::string infoLine(
            int depth,
            const SearchResult &result,
            Clock::time_point start)
        {
            const auto us =
                std::chrono::duration_cast<std::chrono::microseconds>(
                    Clock::now() - start)
                    .count();
            const auto ms = us / 1000;
            // nps from microseconds so short searches (time 0..10 ms) do
            // not get a wildly rounded value.
            const auto nps =
                result.nodes * 1000000 /
                static_cast<std::uint64_t>(std::max<long long>(us, 1));

            std::string line = "info depth " + std::to_string(depth) +
                               " score " + formatScore(result.score) +
                               " nodes " + std::to_string(result.nodes) +
                               " nps " + std::to_string(nps) +
                               " time " + std::to_string(ms);

            if (result.hasMove)
            {
                line += " pv " + chess::moveToUci(result.bestMove);
            }

            return line;
        }

        std::string bestMoveLine(const SearchResult &result)
        {
            return "bestmove " + (result.hasMove
                                      ? chess::moveToUci(result.bestMove)
                                      : std::string("0000"));
        }

    } // namespace

    TimeBudget computeTimeBudget(
        std::int64_t remainingMs,
        std::int64_t incrementMs,
        int movesToGo)
    {
        remainingMs = std::max<std::int64_t>(remainingMs, 0);
        incrementMs = std::max<std::int64_t>(incrementMs, 0);

        const int moves = movesToGo > 0 ? std::min(movesToGo, 30) : 30;

        const std::int64_t base = remainingMs / moves + incrementMs * 3 / 4;

        // Never plan to use more than half of what is left after the
        // reserve, so a long iteration can not flag us.
        const std::int64_t available =
            std::max<std::int64_t>(remainingMs - ReserveMs, 0);

        TimeBudget budget;
        budget.hardMs = std::max<std::int64_t>(
            std::min(base, available / 2), 1);
        // The next iteration typically takes several times longer than all
        // previous ones together, so do not start one past half the budget.
        budget.softMs = std::max<std::int64_t>(budget.hardMs / 2, 1);

        return budget;
    }

    UciEngine::UciEngine(std::ostream &out)
        : out_(out), position_(chess::Position::startingPosition())
    {
        // Allocate the hash table now rather than inside the first search.
        setHashSizeMb(DefaultHashMb);
        reseedVariety();
    }

    void UciEngine::reseedVariety()
    {
        varietyRng_.seed(
            moveVarietySeed_ != 0
                ? moveVarietySeed_
                : static_cast<std::uint64_t>(
                      std::chrono::system_clock::now().time_since_epoch().count()));
    }

    UciEngine::~UciEngine()
    {
        if (infinite_)
        {
            stop_ = true;
        }

        waitForSearch();
    }

    void UciEngine::send(const std::string &line)
    {
        const std::lock_guard<std::mutex> lock(outMutex_);
        out_ << line << '\n';
        out_.flush();
    }

    void UciEngine::waitForSearch()
    {
        if (worker_.joinable())
        {
            worker_.join();
        }
    }

    void UciEngine::stopSearch()
    {
        stop_ = true;
        waitForSearch();
    }

    bool UciEngine::handleCommand(const std::string &rawLine)
    {
        std::string line = rawLine;

        // Tolerate CRLF input.
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }

        std::istringstream in(line);
        std::string command;

        if (!(in >> command))
        {
            return true;
        }

        // Commands that must be answered while a search is running.
        if (command == "isready")
        {
            send("readyok");
            return true;
        }

        if (command == "stop")
        {
            stopSearch();
            return true;
        }

        if (command == "ponderhit")
        {
            // No pondering support: just let the search finish normally.
            infinite_ = false;
            return true;
        }

        if (command == "quit" || command == "exit")
        {
            // An infinite search is stopped; a bounded one (depth or time
            // limited) is allowed to finish and print its bestmove.
            if (infinite_)
            {
                stop_ = true;
            }

            waitForSearch();
            return false;
        }

        // Everything else changes state or starts a search: finish the
        // current one first (a GUI sends "stop" before this anyway).
        if (infinite_)
        {
            stop_ = true;
        }

        waitForSearch();

        if (command == "uci")
        {
            uciMode_ = true;
            send("id name BasicSearch");
            send("id author chess-engine team");
            send("option name Hash type spin default " +
                 std::to_string(DefaultHashMb) + " min 1 max 4096");

            // Search feature switches (for measuring; all on by default except
            // Razoring).
            const SearchOptions options = searchOptions();
            const auto check = [this](const char *name, bool value)
            {
                send(std::string("option name ") + name +
                     " type check default " + (value ? "true" : "false"));
            };
            check("KillerMoves", options.killerMoves);
            check("HistoryHeuristic", options.historyHeuristic);
            check("TranspositionTable", options.transpositionTable);
            check("PVS", options.principalVariationSearch);
            check("Quiescence", options.quiescence);
            check("DeltaPruning", options.deltaPruning);
            check("RepetitionDetection", options.repetitionDetection);
            check("NullMove", options.nullMove);
            check("LMR", options.lateMoveReductions);
            check("LateMovePruning", options.lateMovePruning);
            check("Futility", options.futilityPruning);
            check("ReverseFutility", options.reverseFutility);
            check("Razoring", options.razoring);
            check("CheckExtension", options.checkExtension);
            // NNUE network file. Empty = piece-square evaluation (default).
            send("option name EvalFile type string default <empty>");
            // Classify the last move of every "position" command (GUI-style
            // game review). Off by default: no extra work at all.
            send("option name MoveClassifiers type check default false");
            // Random pick among the moves within N cp of the best one
            // (0 = off, the default). Seed 0 = from the clock.
            send("option name MoveVarietyCp type spin default 0 min 0 max " +
                 std::to_string(MaxMoveVarietyCp));
            send("option name MoveVarietySeed type spin default 0 min 0 max 2147483647");
            send("uciok");
        }
        else if (command == "ucinewgame")
        {
            position_ = chess::Position::startingPosition();
            history_.clear();
            clearSearchState();
            reseedVariety();
        }
        else if (command == "setoption")
        {
            handleSetOption(in);
        }
        else if (command == "debug" || command == "register")
        {
            // Accepted and ignored.
        }
        else if (command == "position")
        {
            handlePosition(in);
        }
        else if (command == "go")
        {
            handleGo(in);
        }
        else if (command == "basic_go")
        {
            handleBasicGo(in);
        }
        else if (command == "eval")
        {
            send("eval (white) " + std::to_string(evaluate(position_)) +
                 " cp, (side to move) " +
                 std::to_string(evaluateForSideToMove(position_)) + " cp");

            if (const nnue::Network *net = nnue::activeNetwork())
            {
                SearchBoard board(position_);
                board.enableNnue(net);
                send("nnue eval (side to move) " +
                     std::to_string(board.evaluateNnue()) + " cp");
            }
        }
        else if (command == "d")
        {
            send(position_.toFEN());
        }
        else if (command == "help")
        {
            send("commands:");
            send("  uci | isready | ucinewgame | setoption ... | stop | quit");
            send("  position startpos [moves <uci>...]");
            send("  position fen <fen> [moves <uci>...]");
            send("  go [depth <n>] [movetime <ms>] [wtime <ms> btime <ms> "
                 "winc <ms> binc <ms> movestogo <n>] [infinite]");
            send("  basic_go depth <n>   (console: fixed depth, prints SAN)");
            send("  eval | d | help");
        }
        else if (!uciMode_)
        {
            // UCI says unknown input is ignored; in console mode a hint is
            // more useful.
            send("unknown command: " + command + " (type help)");
        }

        return true;
    }

    void UciEngine::handleSetOption(std::istringstream &in)
    {
        // setoption name <name...> [value <value...>]
        std::string token, name, value;
        bool readingValue = false;

        while (in >> token)
        {
            if (token == "name" && name.empty() && !readingValue)
            {
                continue;
            }

            if (token == "value" && !readingValue)
            {
                readingValue = true;
                continue;
            }

            std::string &target = readingValue ? value : name;
            target += target.empty() ? token : " " + token;
        }

        std::string lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });

        const bool on = value == "true" || value == "1" || value == "on";
        SearchOptions options = searchOptions();

        if (lower == "evalfile")
        {
            std::string error;

            if (nnue::setActiveNetwork(value, error))
            {
                send(nnue::activeNetwork()
                         ? "info string NNUE network loaded: " + value
                         : std::string("info string NNUE off, using the "
                                       "piece-square evaluation"));
            }
            else
            {
                send("info string error: cannot load EvalFile " + value +
                     " (" + error + "), using the piece-square evaluation");
            }

            return;
        }

        if (lower == "moveclassifiers")
        {
            moveClassifiers_ = on;
            return;
        }

        if (lower == "movevarietycp" || lower == "movevarietyseed")
        {
            long long number = 0;

            try
            {
                number = std::stoll(value);
            }
            catch (const std::exception &)
            {
                send("info string error: bad " + name + " value " + value);
                return;
            }

            if (lower == "movevarietycp")
            {
                moveVarietyCp_ = static_cast<int>(
                    std::clamp<long long>(number, 0, MaxMoveVarietyCp));
            }
            else
            {
                moveVarietySeed_ = static_cast<std::uint64_t>(
                    std::clamp<long long>(number, 0, 2147483647));
                reseedVariety();
            }

            return;
        }

        if (lower == "hash")
        {
            try
            {
                setHashSizeMb(std::stoi(value));
            }
            catch (const std::exception &)
            {
                send("info string error: bad Hash value " + value);
            }

            return;
        }

        if (lower == "killermoves")
            options.killerMoves = on;
        else if (lower == "historyheuristic")
            options.historyHeuristic = on;
        else if (lower == "transpositiontable")
            options.transpositionTable = on;
        else if (lower == "pvs")
            options.principalVariationSearch = on;
        else if (lower == "quiescence")
            options.quiescence = on;
        else if (lower == "deltapruning")
            options.deltaPruning = on;
        else if (lower == "repetitiondetection")
            options.repetitionDetection = on;
        else if (lower == "nullmove")
            options.nullMove = on;
        else if (lower == "lmr")
            options.lateMoveReductions = on;
        else if (lower == "latemovepruning")
            options.lateMovePruning = on;
        else if (lower == "futility")
            options.futilityPruning = on;
        else if (lower == "reversefutility")
            options.reverseFutility = on;
        else if (lower == "razoring")
            options.razoring = on;
        else if (lower == "checkextension")
            options.checkExtension = on;
        else
            return; // Unknown options are ignored.

        setSearchOptions(options);
    }

    void UciEngine::handlePosition(std::istringstream &in)
    {
        std::string token;
        in >> token;

        chess::Position next;

        if (token == "startpos")
        {
            next = chess::Position::startingPosition();
            token.clear();
            in >> token;
        }
        else if (token == "fen")
        {
            std::string fen;
            token.clear();

            while (in >> token && token != "moves")
            {
                fen += fen.empty() ? token : " " + token;
            }

            try
            {
                next = chess::Position::fromFEN(fen);
            }
            catch (const std::exception &error)
            {
                send(std::string("info string error: invalid FEN (") +
                     error.what() + ")");
                return;
            }
        }
        else
        {
            send("info string error: expected 'startpos' or 'fen'");
            return;
        }

        std::vector<chess::Position> history;

        // The last move and what came before it, for MoveClassifiers.
        std::optional<chess::Move> lastMove;
        chess::Position lastBefore;
        std::vector<chess::Position> lastHistory;
        // Start position and all moves, for the opening book check.
        const chess::Position start = next;
        std::vector<chess::Move> moves;

        if (token == "moves")
        {
            while (in >> token)
            {
                const auto move = chess::parseUciMove(next, token);

                if (!move)
                {
                    send("info string error: illegal move " + token);
                    return;
                }

                if (moveClassifiers_)
                {
                    lastMove = *move;
                    lastBefore = next;
                    lastHistory = history;
                    moves.push_back(*move);
                }

                history.push_back(next);
                next.makeMove(*move);

                // Positions before a capture or pawn move can never
                // repeat, so only keep the ones since the last one.
                if (next.halfmoveClock() == 0)
                {
                    history.clear();
                }
            }
        }

        position_ = next;
        history_ = std::move(history);

        if (moveClassifiers_ && lastMove)
        {
            // Opening book first: a book move is labelled "book" without a
            // search. The last matched opening is appended to the line.
            const BookTrace book = traceBook(start, moves);
            AnalyzeLimits limits;
            limits.book = !moves.empty() && book.moveInBook.back();

            const MoveAnalysis analysis =
                analyzeMove(lastBefore, *lastMove, lastHistory, limits);
            std::string line = "info string classify " + describeAnalysis(*lastMove, analysis);

            if (book.lastOpening != nullptr)
            {
                line += " opening " + openingText(book.lastOpening);
            }

            send(line);
        }
    }

    void UciEngine::handleGo(std::istringstream &in)
    {
        std::optional<int> depth;
        std::optional<std::int64_t> moveTime;
        std::optional<std::int64_t> wtime, btime;
        std::int64_t winc = 0, binc = 0;
        int movesToGo = 0;
        bool infinite = false;

        std::string token;

        const auto readInt = [&in]() -> std::int64_t
        {
            std::int64_t value = 0;

            if (!(in >> value))
            {
                in.clear();
                value = 0;
            }

            return value;
        };

        while (in >> token)
        {
            if (token == "depth")
            {
                depth = static_cast<int>(readInt());
            }
            else if (token == "movetime")
            {
                moveTime = readInt();
            }
            else if (token == "wtime")
            {
                wtime = readInt();
            }
            else if (token == "btime")
            {
                btime = readInt();
            }
            else if (token == "winc")
            {
                winc = readInt();
            }
            else if (token == "binc")
            {
                binc = readInt();
            }
            else if (token == "movestogo")
            {
                movesToGo = static_cast<int>(readInt());
            }
            else if (token == "infinite" || token == "ponder")
            {
                infinite = true;
            }
            // nodes, mate, searchmoves ...: ignored.
        }

        const auto start = Clock::now();

        SearchLimits limits;
        limits.stop = &stop_;
        limits.history = history_;

        const bool white = position_.sideToMove() == chess::Color::White;
        const auto &clock = white ? wtime : btime;

        if (moveTime)
        {
            const auto ms = std::max<std::int64_t>(
                *moveTime - MoveTimeMarginMs, 1);
            limits.hardDeadline = start + std::chrono::milliseconds(ms);
            limits.softDeadline = limits.hardDeadline;
        }
        else if (clock)
        {
            const TimeBudget budget = computeTimeBudget(
                *clock, white ? winc : binc, movesToGo);
            limits.hardDeadline =
                start + std::chrono::milliseconds(budget.hardMs);
            limits.softDeadline =
                start + std::chrono::milliseconds(budget.softMs);
        }

        if (depth)
        {
            limits.maxDepth = std::max(*depth, 1);
        }
        else if (!moveTime && !clock && !infinite)
        {
            limits.maxDepth = DefaultGoDepth;
        }

        if (moveVarietyCp_ > 0)
        {
            limits.varietyCp = moveVarietyCp_;
            limits.varietyRng = &varietyRng_;
        }

        stop_ = false;
        infinite_ = infinite;

        worker_ = std::thread(
            [this, position = position_, limits, start]()
            {
                const SearchResult result = searchIterative(
                    position,
                    limits,
                    [this, start](int depth, const SearchResult &partial)
                    { send(infoLine(depth, partial, start)); });

                if (!result.hasMove)
                {
                    send(infoLine(0, result, start));
                }

                if (result.varietyCandidates > 0)
                {
                    send("info string variety cp " +
                         std::to_string(limits.varietyCp) + " candidates " +
                         std::to_string(result.varietyCandidates) + " best " +
                         chess::moveToUci(result.trueBestMove) + " picked " +
                         chess::moveToUci(result.bestMove));
                }

                // "go infinite": the bestmove may only be sent after stop.
                while (infinite_ && !stop_)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }

                send(bestMoveLine(result));
            });
    }

    void UciEngine::handleBasicGo(std::istringstream &in)
    {
        int depth = DefaultBasicGoDepth;
        std::string token;

        while (in >> token)
        {
            if (token == "depth")
            {
                in >> depth;
            }
            else
            {
                try
                {
                    depth = std::stoi(token);
                }
                catch (const std::exception &)
                {
                }
            }
        }

        const auto start = Clock::now();
        const SearchResult result = searchBestMove(position_, depth);

        send(infoLine(std::max(depth, 1), result, start));

        if (result.hasMove)
        {
            send("info string san " +
                 chess::moveToSan(position_, result.bestMove));
        }

        send(bestMoveLine(result));
    }

} // namespace search
