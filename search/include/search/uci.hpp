#pragma once

#include "chess/position.hpp"
#include "search/basic_search.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <ostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace search
{

    // Time budget for one move from the UCI clock values (all in ms).
    // Returns {soft, hard}: no new iteration starts after soft, the running
    // one is abandoned at hard. Roughly remaining / movestogo (30 if not
    // given) plus most of the increment, never more than half the clock and
    // always leaving a safety margin for engine/GUI overhead.
    struct TimeBudget
    {
        std::int64_t softMs{0};
        std::int64_t hardMs{0};
    };

    TimeBudget computeTimeBudget(
        std::int64_t remainingMs,
        std::int64_t incrementMs,
        int movesToGo);

    // UCI protocol front end for the basic search. Feed it one input line
    // at a time with handleCommand(); everything it prints goes to out
    // (one line per write, flushed). "go" runs on a worker thread so that
    // "stop" and "isready" are answered while searching.
    //
    // Besides the UCI commands it understands a few console extras for
    // interactive use: basic_go depth <n>, eval, d, help.
    class UciEngine
    {
    public:
        explicit UciEngine(std::ostream &out);
        ~UciEngine();

        UciEngine(const UciEngine &) = delete;
        UciEngine &operator=(const UciEngine &) = delete;

        // Returns false after "quit" (the caller should exit).
        bool handleCommand(const std::string &line);

        // Block until a running "go" has printed its bestmove.
        void waitForSearch();

        const chess::Position &position() const noexcept
        {
            return position_;
        }

    private:
        void send(const std::string &line);

        void handlePosition(std::istringstream &in);
        void handleSetOption(std::istringstream &in);
        void handleGo(std::istringstream &in);
        void handleBasicGo(std::istringstream &in);

        void stopSearch();

        std::ostream &out_;
        std::mutex outMutex_;

        chess::Position position_;

        // Positions before position_ since the last capture or pawn move,
        // oldest first (for repetition detection).
        std::vector<chess::Position> history_;

        // True once "uci" was received: unknown commands are then ignored
        // silently instead of printing a console hint.
        bool uciMode_{false};

        std::thread worker_;
        std::atomic<bool> stop_{false};
        // "go infinite": bestmove must wait for "stop".
        std::atomic<bool> infinite_{false};
    };

} // namespace search
