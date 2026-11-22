#pragma once

// Move classifier ("MoveClassifiers", default off): labels a move as
// book, brilliant, best, excellent, good, inaccuracy, mistake or blunder, in the
// style of chess.com's game review. Used by the GUI for the human player's
// moves (engine_ui/chess_app.cpp, "Classify" button) and by the UCI front end
// when "setoption name MoveClassifiers value true" is set.
//
// How a move is labelled
// ----------------------
// Everything is from the point of view of the side that made the move (the
// "mover").
//
//   0. Opening book first: when the game is still in book and the position
//      after the move is in the opening book (search/opening_book.hpp,
//      traceBook), the label is Book and nothing is searched. This overrides
//      every other label, brilliant and blunder included.
//   1. Search the position BEFORE the move with basic_search at a fixed
//      depth (kClassifyDepth plies). This gives the engine's best move and
//      its score `best`.
//   2. If the played move is that best move, `played = best` (1 search).
//      Otherwise search the position AFTER the move at kClassifyDepth - 1
//      plies (the played move itself is the missing ply, so both moves are
//      judged at the same horizon) and negate the score: `played` (2
//      searches). A move that checkmates / stalemates needs no search.
//   3. Centipawn scores are turned into a win chance (expected score, 0..1)
//         W(cp) = 1 / (1 + exp(-kWinProbPerCp * cp))
//      and the loss is   L = max(0, W(best) - W(played)).
//      A loss of 100 cp costs about 0.09 in an equal position but only
//      about 0.01 when already 5 pawns up, so the same blunder in material
//      matters more when the game is still balanced.
//   4. classifyMove() turns (best, played, playedIsBest, sacrifice) into a
//      label; the exact order of the checks is documented there.
//   5. Brilliant = best or excellent + a sacrifice (isSacrifice()) + the
//      mover is not worse than kBrilliantMinPlayedCp after it.
//
// classifyMove() and isSacrifice() are pure functions (no search, no global
// state) so they are unit tested with synthetic scores
// (tests/move_classifier_tests.cpp). analyzeMove() runs the searches.

#include "chess/move.hpp"
#include "chess/position.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace search
{

    // ------------------------------------------------------------------
    // Tunables
    // ------------------------------------------------------------------

    // Default of the GUI "Classify" button and the UCI MoveClassifiers
    // option: off, so nothing is searched or drawn unless switched on.
    inline constexpr bool kMoveClassifiersDefault = false;

    // Fixed search depth for the position before the move (the position
    // after a non-best move is searched one ply less). Depth 12 takes about
    // 50-300 ms per search in a Release build.
    inline constexpr int kClassifyDepth = 12;

    // Safety cap per search. Only reached in unusual positions; the result
    // of the deepest finished iteration is then used.
    inline constexpr int kClassifyMaxTimeMs = 5000;

    // Win chance curve W(cp) = 1 / (1 + exp(-k * cp)), k per centipawn
    // (the same curve Lichess uses for its accuracy / win %): +100 cp is
    // W = 0.59, +300 cp is W = 0.75, +500 cp is W = 0.86.
    inline constexpr double kWinProbPerCp = 0.00368208;

    // "Best" also covers a different move scoring within this many
    // centipawns of the engine's best move (two equally good moves).
    inline constexpr int kBestEpsilonCp = 5;

    // Upper bounds of the win chance loss L for each label (inclusive).
    // Anything above kMistakeMaxLoss is a blunder. These are chess.com's
    // published expected-points bands.
    inline constexpr double kExcellentMaxLoss = 0.02;
    inline constexpr double kGoodMaxLoss = 0.05;
    inline constexpr double kInaccuracyMaxLoss = 0.10;
    inline constexpr double kMistakeMaxLoss = 0.20;

    // Still mating, but slower than the fastest mate: excellent when at most
    // this many moves slower, good otherwise.
    inline constexpr int kMateSlowerExcellentMoves = 2;

    // Sacrifice: the move gives up at least this much material (standard
    // values P 100, N 300, B 300, R 500, Q 900) once the opponent's best
    // capture sequence is played out, compared with not moving at all.
    // 200 = at least a minor piece for a pawn, or the exchange (R for N/B).
    inline constexpr int kSacrificeMinCp = 200;

    // Captures + queen promotions searched by the sacrifice check, at most
    // this many plies deep.
    inline constexpr int kSacrificeMaxPlies = 16;

    // A sacrifice is only brilliant when the mover is not clearly worse
    // after it: played score >= -100 cp (or a forced mate for the mover).
    inline constexpr int kBrilliantMinPlayedCp = -100;

    // ------------------------------------------------------------------
    // Types
    // ------------------------------------------------------------------

    enum class MoveClass
    {
        Brilliant,
        Best,
        Excellent,
        Good,
        Inaccuracy,
        Mistake,
        Blunder,
        // Opening theory (search/opening_book.hpp): not judged by eval.
        Book
    };

    // Lower-case label ("brilliant", "best", ...).
    const char *moveClassName(MoveClass cls);

    // A search score from the mover's point of view.
    struct MoverScore
    {
        bool mate{false};
        // Centipawns (when !mate), + = good for the mover.
        int cp{0};
        // Mate distance in plies counted from the position BEFORE the move
        // (when mate): > 0 the mover delivers mate in that many plies
        // (a move that mates at once is +1), < 0 the mover gets mated.
        int matePlies{0};

        static MoverScore centipawns(int value) { return {false, value, 0}; }
        static MoverScore mateIn(int plies) { return {true, 0, plies}; }

        // Mate in moves for display: +3 = mover mates in 3, -2 = mated in 2.
        int mateMoves() const;
    };

    // Inputs of the pure classification.
    struct ClassifyInput
    {
        MoverScore best;           // engine's best move, position before
        MoverScore played;         // the played move
        bool playedIsBest{false};  // played move == engine's best move
        bool sacrifice{false};     // isSacrifice() of the played move
        bool book{false};          // book move: overrides everything
    };

    struct Classification
    {
        MoveClass cls{MoveClass::Best};
        // Win chance loss L (0..1; 0 for the mate rules) and centipawn
        // loss max(0, best - played) (0 when a mate score is involved).
        double winLoss{0.0};
        int cpLoss{0};
        // Which rule decided ("same move as engine", "cp loss", ...).
        const char *rule{""};
    };

    // ------------------------------------------------------------------
    // Pure functions
    // ------------------------------------------------------------------

    // W(cp) for centipawns; 1 for a mate for the mover, 0 for being mated.
    double winProbability(int cp);
    double winProbability(const MoverScore &score);

    // Order of the checks:
    //   0. book                                           -> Book (scores
    //      and sacrifice ignored, no brilliant upgrade)
    //   1. playedIsBest                                   -> Best
    //   2. best is a forced mate for the mover:
    //        played still mates, not slower               -> Best
    //        played mates <= kMateSlowerExcellentMoves
    //          moves slower                               -> Excellent
    //        played mates even slower                     -> Good
    //        played no longer mates (or gets mated)       -> Blunder
    //   3. played gets the mover mated:
    //        best was also mated, mate not sooner         -> Best
    //        best was also mated, mate comes sooner       -> Inaccuracy
    //        best was not mated                           -> Blunder
    //   4. best was mated but played is not, or played
    //      mates and best did not (search horizon)        -> Best
    //   5. centipawns: cpLoss = max(0, best - played)
    //        cpLoss <= kBestEpsilonCp                     -> Best
    //        L <= kExcellentMaxLoss (0.02)                -> Excellent
    //        L <= kGoodMaxLoss (0.05)                     -> Good
    //        L <= kInaccuracyMaxLoss (0.10)               -> Inaccuracy
    //        L <= kMistakeMaxLoss (0.20)                  -> Mistake
    //        otherwise                                    -> Blunder
    //   6. Brilliant upgrade: result Best or Excellent, sacrifice is true and
    //      the mover is not worse than kBrilliantMinPlayedCp after the move
    //      (a forced mate for the mover counts; being mated does not).
    Classification classifyMove(const ClassifyInput &input);

    // Material from `side`'s point of view (P 100, N 300, B 300, R 500,
    // Q 900; kings 0).
    int materialBalance(const chess::Position &position, chess::Color side);

    // Material balance from the side to move's point of view after the
    // best sequence of captures (and queen promotions) for both sides; each
    // side may also stop capturing ("stand pat"). Checks, mates and quiet
    // threats are ignored. At most kSacrificeMaxPlies plies deep.
    int exchangeMaterial(const chess::Position &position);

    // Sacrifice check (pure, no search):
    //   kept     = material for the mover after the move, once the opponent
    //              has played its best capture sequence (and the mover its
    //              best recaptures): -exchangeMaterial(position after move)
    //   baseline = the same as if the mover had passed instead (side to move
    //              flipped, en passant cleared): -exchangeMaterial(null move
    //              position). This removes material that was already lost
    //              anyway (a piece that was hanging before the move).
    //              When the mover is in check (no pass possible) it is the
    //              plain material balance before the move.
    //   given    = baseline - kept
    //   sacrifice = given >= kSacrificeMinCp
    // materialGiven (optional) receives `given`.
    bool isSacrifice(const chess::Position &before,
                     const chess::Move &move,
                     int *materialGiven = nullptr);

    // ------------------------------------------------------------------
    // Search driver
    // ------------------------------------------------------------------

    struct AnalyzeLimits
    {
        int depth{kClassifyDepth};
        int maxTimeMs{kClassifyMaxTimeMs};
        // Polled by the search; when set the analysis is abandoned.
        const std::atomic<bool> *stop{nullptr};
        // The caller found the move to be a book move (traceBook): no
        // search, the result is Book.
        bool book{false};
    };

    struct MoveAnalysis
    {
        // False when stopped, when the move is illegal or the position
        // before it has no legal moves.
        bool ok{false};
        chess::Move engineBest{};
        ClassifyInput input;
        int materialGiven{0};
        int searches{0};
        std::uint64_t nodes{0};
        Classification result;
    };

    // Runs the searches (1 or 2, see the top of this file) and classifies
    // `move` played in `before`. history: positions before `before` since
    // the last capture or pawn move, oldest first (repetition detection,
    // same as SearchLimits::history). Clears the search tables first
    // (clearSearchState) so the result only depends on the inputs. Uses the
    // global search state: never run two at once or next to another search
    // in the same process.
    MoveAnalysis analyzeMove(const chess::Position &before,
                             const chess::Move &move,
                             const std::vector<chess::Position> &history,
                             const AnalyzeLimits &limits = {});

    // One line summary for logs / UCI info strings, for example
    // "move e2e4 class best rule same-move-as-engine bestmove e2e4 best cp 31
    //  played cp 31 winloss 0.000 given 0 sacrifice 0 searches 1".
    std::string describeAnalysis(const chess::Move &move,
                                 const MoveAnalysis &analysis);

} // namespace search
