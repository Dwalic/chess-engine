#pragma once

#include "chess/move.hpp"
#include "chess/position.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <vector>

namespace search
{

    // A deliberately simple "beginner" engine:
    //
    //   f(position) = sum over pieces of weight(square) * pieceValue(piece)
    //
    // computed for White minus the same sum for Black, searched with plain
    // negamax + alpha-beta to a fixed depth. It reuses chess::Position and
    // chess::MoveGenerator and has no other state.

    // Material values in centipawns, indexed by chess::PieceType
    // (None, Pawn, Knight, Bishop, Rook, Queen, King). The king is worth 0
    // so it never contributes to the material sum.
    inline constexpr std::array<int, 7> PieceValue = {
        0,   // None
        100, // Pawn
        320, // Knight
        330, // Bishop
        500, // Rook
        900, // Queen
        0    // King (excluded)
    };

    // Positional weight per square, in percent (100 = neutral), written
    // from White's point of view with a1 = index 0 and h8 = index 63, the
    // same layout as chess::Square (rank * 8 + file). A piece contributes
    // pieceValue * weight / 100, so a knight on e4 is worth 320 * 1.10 = 352
    // and a knight on a1 is worth 320 * 0.90 = 288.
    //
    // The shape is a simple "centre is good, edges are bad" bowl: corners
    // 90%, the rest of the rim 92..95%, the ring inside it 96..100%, and the
    // four centre squares d4/e4/d5/e5 110%. The same table is used for every
    // piece type.
    //
    // Black uses the same table with the square mirrored vertically
    // (square ^ 56, so a8 <-> a1), which keeps both colours symmetric. This
    // table happens to be symmetric already, but the mirroring keeps
    // evaluate() correct if the table is ever made asymmetric.
    //
    //      a    b    c    d    e    f    g    h
    inline constexpr std::array<int, 64> SquareWeight = {
        90,  92,  94,  95,  95,  94,  92,  90,  // rank 1
        92,  96,  98, 100, 100,  98,  96,  92,  // rank 2
        94,  98, 104, 106, 106, 104,  98,  94,  // rank 3
        95, 100, 106, 110, 110, 106, 100,  95,  // rank 4
        95, 100, 106, 110, 110, 106, 100,  95,  // rank 5
        94,  98, 104, 106, 106, 104,  98,  94,  // rank 6
        92,  96,  98, 100, 100,  98,  96,  92,  // rank 7
        90,  92,  94,  95,  95,  94,  92,  90   // rank 8
    };

    // Score for "side to move is checkmated right now". A mate found n plies
    // from the root scores MateScore - n, so shorter mates score higher.
    inline constexpr int MateScore = 100000;

    // Anything with |score| above this is a mate score.
    inline constexpr int MateThreshold = MateScore - 1000;

    // Value of a single piece standing on a square (always >= 0).
    int pieceSquareValue(chess::Piece piece, chess::Square square);

    // Static evaluation from White's point of view, in centipawns.
    int evaluate(const chess::Position &position);

    // Static evaluation from the side to move's point of view (for negamax).
    int evaluateForSideToMove(const chess::Position &position);

    struct SearchResult
    {
        // False when the root position has no legal moves (mate/stalemate).
        bool hasMove{false};
        chess::Move bestMove{};

        // Score from the side to move's point of view, in centipawns, or a
        // mate score (see MateScore).
        int score{0};

        // Number of positions visited.
        std::uint64_t nodes{0};

        // Depth (plies) of the search that produced bestMove/score.
        int depth{0};

        // Move variety (SearchLimits::varietyCp > 0, searchIterative only):
        // trueBestMove is the best move of the normal search and score stays
        // its score; bestMove is the randomly picked candidate (equal to
        // trueBestMove when variety is off or was not applied).
        // varietyCandidates is the size of the candidate set the pick came
        // from (0 when variety was off or not applied: mate score, single
        // legal move, or no time left for the extra pass).
        chess::Move trueBestMove{};
        int varietyCandidates{0};
    };

    // Fixed-depth negamax with alpha-beta pruning. depth is in plies and is
    // clamped to at least 1. With the transposition table on, the
    // shallower depths are searched first to fill it (the result is still
    // the one of the requested depth).
    SearchResult searchBestMove(const chess::Position &position, int depth);

    // Limits for the iterative-deepening search used by the UCI front end.
    struct SearchLimits
    {
        // Deepest iteration to run (plies, clamped to at least 1).
        int maxDepth{64};

        // Hard deadline: the running iteration is abandoned when reached.
        std::optional<std::chrono::steady_clock::time_point> hardDeadline;

        // Soft deadline: no new iteration is started after this point.
        std::optional<std::chrono::steady_clock::time_point> softDeadline;

        // Optional external stop flag (UCI "stop"), polled during search.
        const std::atomic<bool> *stop{nullptr};

        // Positions played before the root, oldest first (for repetition
        // detection). Only the ones since the last capture or pawn move
        // matter.
        std::vector<chess::Position> history;

        // Move variety (UCI MoveVarietyCp, default 0 = off, max
        // MaxMoveVarietyCp). When > 0, after the normal search every other
        // root move gets a null-window search at the same depth to test
        // whether it scores >= best - varietyCp; the move played is picked
        // uniformly at random among those candidates (best included).
        // Never applied when the best score is a mate score (for or
        // against). With 0 the search is exactly the normal one.
        int varietyCp{0};

        // Random source for the pick. nullptr: a generator seeded from the
        // clock is used.
        std::mt19937_64 *varietyRng{nullptr};
    };

    // Largest accepted MoveVarietyCp.
    inline constexpr int MaxMoveVarietyCp = 50;

    // Search features (not evaluation). All on by default; each one can be
    // switched off (UCI setoption) to measure what it is worth. With all of
    // them off the search is the plain fixed-depth alpha-beta and returns
    // exactly the same moves, scores and node counts as the original
    // basic search. UCI names: KillerMoves, HistoryHeuristic,
    // TranspositionTable, PVS, Quiescence, DeltaPruning,
    // RepetitionDetection, NullMove, LMR, LateMovePruning, Futility,
    // ReverseFutility, Razoring (the only one off by default),
    // CheckExtension.
    struct SearchOptions
    {
        // Killer moves: quiet moves that caused a cutoff at the same ply
        // are tried right after the captures.
        bool killerMoves{true};

        // History heuristic: remaining quiet moves ordered by how often
        // they caused cutoffs.
        bool historyHeuristic{true};

        // Transposition table (Zobrist keys): reuses results of positions
        // reached again and tries the stored best move first.
        bool transpositionTable{true};

        // Principal variation search: null-window search for all but the
        // first move, re-searched only when it beats alpha.
        bool principalVariationSearch{true};

        // Quiescence search: captures (and promotions, and every move when
        // in check) are searched past the horizon until the position is
        // quiet, with stand-pat on the static evaluation.
        bool quiescence{true};

        // Delta pruning inside the quiescence search: captures that can
        // not raise alpha even when winning the piece outright, and
        // under-promotions, are skipped.
        bool deltaPruning{true};

        // Draw by repetition: a position seen before since the last
        // capture or pawn move (in the game or the search) scores 0.
        bool repetitionDetection{true};

        // ---- Selective search (pruning / reductions / extensions). These
        // change the result of a fixed-depth search (that is the point:
        // far fewer nodes per depth). None of them is used at the root,
        // in PV nodes (except LMR and the check extension) or in check.

        // Null move pruning: give the opponent a free move and search with
        // depth reduced by R = 3 + depth / 4 (+ up to 3 more when the
        // static evaluation is far above beta); if that still fails high,
        // cut. Never twice in a row, never without a knight, bishop, rook
        // or queen for the side to move (zugzwang guard), and verified by
        // a reduced normal search at depth >= 10.
        bool nullMove{true};

        // Late move reductions: quiet moves late in the list (not
        // captures, promotions, killers in PV, checks or evasions) are
        // searched with a reduced depth from a log(depth) * log(move
        // number) table, and re-searched at full depth if they beat alpha.
        bool lateMoveReductions{true};

        // Late move pruning: at depth <= 7 in non-PV nodes, quiet non-check
        // moves after the first 3 + depth^2 (halved when the static eval
        // is not improving) are skipped.
        bool lateMovePruning{true};

        // Futility pruning: at depth <= 6 in non-PV nodes, quiet non-check
        // moves are skipped when static eval + 100 + 100 * depth can not
        // reach alpha.
        bool futilityPruning{true};

        // Reverse futility (static null move) pruning: at depth <= 7 in
        // non-PV nodes, return the static eval when it beats beta by
        // 90 * depth (70 * depth when improving).
        bool reverseFutility{true};

        // Razoring: at depth <= 3 in non-PV nodes, when static eval +
        // 250 * depth is below alpha, drop into the quiescence search and
        // return its result if it confirms the fail low. Off by default:
        // the quiescence search has no quiet checks and delta pruning
        // skips checking captures, so razoring missed mates (WAC.001
        // mate in 2 at depth 7). Kept as an option for testing.
        bool razoring{false};

        // Check extension: a move that gives check is searched one ply
        // deeper (up to twice the root depth from the root).
        bool checkExtension{true};
    };

    SearchOptions searchOptions();
    void setSearchOptions(const SearchOptions &options);

    // Transposition table size (allocated on first use if never set).
    inline constexpr int DefaultHashMb = 16;
    void setHashSizeMb(int megabytes);

    // Forget everything learned in earlier searches (UCI "ucinewgame").
    void clearSearchState();

    // Called after every completed iteration (depth, result so far).
    using IterationCallback =
        std::function<void(int depth, const SearchResult &result)>;

    // Iterative deepening: searches depth 1, 2, ... up to limits.maxDepth
    // and returns the result of the deepest fully completed iteration.
    // Depth 1 always completes, so a legal move is returned whenever one
    // exists, even if the deadline has already passed. Each iteration
    // searches the previous best move first. Stops early once a forced
    // mate is found that fits inside the searched depth.
    SearchResult searchIterative(
        const chess::Position &position,
        const SearchLimits &limits,
        const IterationCallback &onIteration = {});

    // Convenience: true if score encodes a forced mate (for either side).
    constexpr bool isMateScore(int score) noexcept
    {
        return score > MateThreshold || score < -MateThreshold;
    }

    // Number of moves until mate for a mate score (positive: side to move
    // mates, negative: side to move gets mated). 0 for non-mate scores.
    constexpr int mateInMoves(int score) noexcept
    {
        if (score > MateThreshold)
        {
            return (MateScore - score + 1) / 2;
        }

        if (score < -MateThreshold)
        {
            return -((MateScore + score) / 2);
        }

        return 0;
    }

} // namespace search
