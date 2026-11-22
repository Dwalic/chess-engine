#include "search/basic_search.hpp"

#include "search/search_board.hpp"

#include "chess/move_generator.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <vector>

namespace search
{

    namespace
    {

        using chess::Color;
        using chess::Move;
        using chess::MoveGenerator;
        using chess::MoveType;
        using chess::Piece;
        using chess::PieceType;
        using chess::Position;
        using chess::Square;

        constexpr int Infinity = MateScore + 1;

        int valueOf(PieceType type)
        {
            return PieceValue[static_cast<std::size_t>(type)];
        }

        // Rough ordering key: captures first (most valuable victim, then
        // least valuable attacker), then promotions, then quiet moves.
        // Ordering only changes how much alpha-beta prunes, not the result.
        int orderingKey(const Position &position, const Move &move)
        {
            int key = 0;

            const Piece victim = position.pieceAt(move.to);

            if (!victim.isEmpty())
            {
                key += 10 * valueOf(victim.type) -
                       static_cast<int>(position.pieceAt(move.from).type);
            }
            else if (move.type == MoveType::EnPassant)
            {
                key += 10 * valueOf(PieceType::Pawn) -
                       static_cast<int>(PieceType::Pawn);
            }

            if (move.type == MoveType::Promotion)
            {
                key += valueOf(move.promotion);
            }

            return key;
        }

        void orderMoves(const Position &position, std::vector<Move> &moves)
        {
            std::stable_sort(
                moves.begin(),
                moves.end(),
                [&position](const Move &a, const Move &b)
                {
                    return orderingKey(position, a) >
                           orderingKey(position, b);
                });
        }

        // Shared state of one search: node counter plus the optional time
        // and stop limits. Once aborted is set every node returns at once
        // and the caller throws the unfinished iteration away.
        struct SearchContext
        {
            std::uint64_t nodes{0};
            std::optional<std::chrono::steady_clock::time_point> deadline;
            const std::atomic<bool> *stop{nullptr};
            bool aborted{false};

            bool shouldAbort()
            {
                if (aborted)
                {
                    return true;
                }

                // Polling the clock is cheap but not free: check every
                // 1024 nodes (well under a millisecond at this speed).
                if ((nodes & 1023) != 0)
                {
                    return false;
                }

                if ((stop != nullptr && stop->load()) ||
                    (deadline &&
                     std::chrono::steady_clock::now() >= *deadline))
                {
                    aborted = true;
                }

                return aborted;
            }
        };

        // Sort moves by descending key, keeping generation order among
        // equal keys: the same order std::stable_sort gives orderMoves()
        // on the legal moves (filtering illegal moves out afterwards does
        // not change the relative order of the rest). Insertion sort is
        // the fastest stable sort for lists this short.
        void sortByKey(MoveList &list)
        {
            for (int i = 1; i < list.count; ++i)
            {
                const Move move = list.moves[i];
                const int key = list.keys[i];
                int j = i - 1;

                while (j >= 0 && list.keys[j] < key)
                {
                    list.moves[j + 1] = list.moves[j];
                    list.keys[j + 1] = list.keys[j];
                    --j;
                }

                list.moves[j + 1] = move;
                list.keys[j + 1] = key;
            }
        }

        // ---------------------------------------------------------------
        // Transposition table: one entry per slot (16 bytes), indexed by
        // the low bits of the Zobrist key, always replaced except by a
        // shallower result for the same position. Entries carry the
        // search generation, so starting a search "clears" the table
        // without touching memory.

        enum Bound : std::uint8_t
        {
            BoundUpper = 1, // score <= stored (fail low)
            BoundLower = 2, // score >= stored (fail high)
            BoundExact = 3
        };

        struct TTEntry
        {
            std::uint64_t key;
            std::int32_t score;
            std::uint16_t move;
            std::uint8_t depth;
            std::uint8_t boundAndGeneration; // bound | generation << 2
        };

        static_assert(sizeof(TTEntry) == 16);

        // Move packed into 16 bits: from 6, to 6, type 2, promotion 2.
        std::uint16_t packMove(const Move &move)
        {
            const int promotion =
                move.type == MoveType::Promotion
                    ? static_cast<int>(move.promotion) -
                          static_cast<int>(PieceType::Knight)
                    : 0;

            return static_cast<std::uint16_t>(
                move.from | move.to << 6 |
                static_cast<int>(move.type) << 12 | promotion << 14);
        }

        Move unpackMove(std::uint16_t packed)
        {
            Move move;
            move.from = static_cast<Square>(packed & 63);
            move.to = static_cast<Square>((packed >> 6) & 63);
            move.type = static_cast<MoveType>((packed >> 12) & 3);
            move.promotion =
                move.type == MoveType::Promotion
                    ? static_cast<PieceType>(
                          static_cast<int>(PieceType::Knight) +
                          ((packed >> 14) & 3))
                    : PieceType::None;
            return move;
        }

        class TranspositionTable
        {
        public:
            void resize(int megabytes)
            {
                megabytes = std::clamp(megabytes, 1, 4096);

                std::size_t entries = 1;

                while (entries * 2 * sizeof(TTEntry) <=
                       static_cast<std::size_t>(megabytes) * 1024 * 1024)
                {
                    entries *= 2;
                }

                if (entries != table_.size())
                {
                    table_.assign(entries, TTEntry{});
                    mask_ = entries - 1;
                }

                generation_ = 1;
            }

            bool empty() const noexcept { return table_.empty(); }

            void clear()
            {
                std::fill(table_.begin(), table_.end(), TTEntry{});
                generation_ = 1;
            }

            // Entries stored by earlier searches are ignored from now on.
            void newSearch()
            {
                generation_ = (generation_ + 1) & 63;

                if (generation_ == 0)
                {
                    clear(); // Generation wrapped: forget the old entries.
                }
            }

            const TTEntry *probe(std::uint64_t key) const noexcept
            {
                const TTEntry &entry = table_[key & mask_];

                return entry.key == key &&
                               (entry.boundAndGeneration >> 2) == generation_
                           ? &entry
                           : nullptr;
            }

            void store(std::uint64_t key, int depth, int score, Bound bound,
                       std::uint16_t move) noexcept
            {
                TTEntry &entry = table_[key & mask_];
                const bool current =
                    (entry.boundAndGeneration >> 2) == generation_;

                if (current && entry.key == key && entry.depth > depth &&
                    bound != BoundExact)
                {
                    return; // Keep the deeper result for this position.
                }

                if (current && entry.key == key && move == 0)
                {
                    move = entry.move; // Keep the old best move.
                }

                entry.key = key;
                entry.score = score;
                entry.move = move;
                entry.depth = static_cast<std::uint8_t>(std::max(depth, 0));
                entry.boundAndGeneration =
                    static_cast<std::uint8_t>(bound | generation_ << 2);
            }

        private:
            std::vector<TTEntry> table_;
            std::size_t mask_{0};
            int generation_{1};
        };

        TranspositionTable &transpositionTable()
        {
            static TranspositionTable table;
            return table;
        }

        SearchOptions &mutableOptions()
        {
            static SearchOptions options;
            return options;
        }

        // Mate scores are stored relative to the node, not the root.
        int scoreToTT(int score, int ply)
        {
            if (score > MateThreshold)
            {
                return score + ply;
            }

            if (score < -MateThreshold)
            {
                return score - ply;
            }

            return score;
        }

        int scoreFromTT(int score, int ply)
        {
            if (score > MateThreshold)
            {
                return score - ply;
            }

            if (score < -MateThreshold)
            {
                return score + ply;
            }

            return score;
        }

        // Deepest ply the search goes (normal + quiescence).
        constexpr int MaxPly = 128;

        // Score of a node that is not searched any deeper (depth 0, or the
        // fifty-move rule applies). Terminal positions are detected at every
        // node, including the leaves, so a mate delivered by the last move
        // searched is seen.
        // Static evaluation from the side to move's point of view: the NNUE
        // network when one is loaded (UCI EvalFile), else the piece-square
        // evaluation (the default).
        inline int evaluateBoard(SearchBoard &board)
        {
            if (board.nnueEnabled())
            {
                // Keep network scores well away from the mate range.
                return std::clamp(board.evaluateNnue(), -20000, 20000);
            }

            // Kept incrementally by SearchBoard; the same value as
            // evaluateForSideToMove(board.mirror()).
            return board.psqForSideToMove();
        }

        // Late move reduction table: 0.75 + ln(depth) * ln(move number) /
        // 2.25 plies (move number counts from 1), truncated.
        struct LmrTable
        {
            int r[64][64]{};

            LmrTable()
            {
                for (int d = 1; d < 64; ++d)
                {
                    for (int m = 1; m < 64; ++m)
                    {
                        r[d][m] = static_cast<int>(
                            0.75 + std::log(d) * std::log(m) / 2.25);
                    }
                }
            }
        };

        const LmrTable &lmrTable()
        {
            static const LmrTable table;
            return table;
        }

        inline int staticScore(
            SearchBoard &board,
            bool inCheck,
            int ply)
        {
            if (!board.hasLegalMove(inCheck))
            {
                // Checkmated: the earlier (smaller ply) the worse.
                return inCheck ? -(MateScore - ply) : 0;
            }

            if (board.halfmoveClock() >= 100)
            {
                return 0; // Fifty-move rule.
            }

            return evaluateBoard(board);
        }

        // Negamax with alpha-beta on one SearchBoard, changed in place with
        // make/unmake. With every SearchOptions feature switched off it
        // visits exactly the nodes of the original copy-per-node search,
        // in the same order:
        //   - terminal check first (no legal move: mate or stalemate),
        //     then the fifty-move rule, then the static evaluation
        //   - interior nodes try the legal moves in the original order
        //     (captures / promotions by key, then quiet moves)
        // The optional features (all on by default) are the usual ones:
        // transposition table (+ hash move first), killer moves and history
        // heuristic for quiet move ordering, principal variation search,
        // quiescence search on captures and repetition detection.
        class Searcher
        {
        public:
            Searcher(const Position &position,
                     const std::vector<Position> &history,
                     SearchContext &context)
                : board_(position), context_(context),
                  options_(mutableOptions()), tt_(transpositionTable())
            {
                for (const Position &earlier : history)
                {
                    board_.addHistory(SearchBoard(earlier).key());
                }

                board_.enableNnue(nnue::activeNetwork());

                if (options_.transpositionTable)
                {
                    if (tt_.empty())
                    {
                        tt_.resize(DefaultHashMb);
                    }

                    tt_.newSearch();
                }
            }

            // One full-width root search at a fixed depth over moves
            // (already ordered). Leaves result untouched if aborted.
            void searchRoot(
                const std::vector<Move> &moves,
                int depth,
                SearchResult &result)
            {
                int alpha = -Infinity;
                const int beta = Infinity;

                rootDepth_ = depth;
                evalStack_[0] = NoEval;

                Move bestMove = moves.front();
                int bestScore = -Infinity;
                bool first = true;

                for (const Move &move : moves)
                {
                    const SearchBoard::Undo undo = board_.make(move);
                    int score;

                    if (first || !options_.principalVariationSearch)
                    {
                        score = -negamax(depth - 1, -beta, -alpha, 1);
                    }
                    else
                    {
                        score = -negamax(depth - 1, -alpha - 1, -alpha, 1);

                        if (score > alpha && !context_.aborted)
                        {
                            score = -negamax(depth - 1, -beta, -alpha, 1);
                        }
                    }

                    board_.unmake(move, undo);
                    first = false;

                    if (context_.aborted)
                    {
                        return;
                    }

                    if (score > bestScore)
                    {
                        bestScore = score;
                        bestMove = move;
                    }

                    if (score > alpha)
                    {
                        alpha = score;
                    }
                }

                result.hasMove = true;
                result.bestMove = bestMove;
                result.score = bestScore;
                result.depth = depth;
            }

            // Move variety: the root moves that score >= threshold at this
            // depth. bestMove is always included without a search; every
            // other move gets one null-window search (threshold - 1,
            // threshold), the same call as a PVS scout at the root, so the
            // answer "score >= threshold" is exact for this search. Returns
            // an empty list if aborted (stop flag / deadline).
            std::vector<Move> varietyCandidates(
                const std::vector<Move> &moves,
                int depth,
                int threshold,
                const Move &bestMove)
            {
                rootDepth_ = depth;
                evalStack_[0] = NoEval;

                std::vector<Move> candidates{bestMove};

                for (const Move &move : moves)
                {
                    if (move == bestMove)
                    {
                        continue;
                    }

                    const SearchBoard::Undo undo = board_.make(move);
                    const int score =
                        -negamax(depth - 1, -threshold, -threshold + 1, 1);
                    board_.unmake(move, undo);

                    if (context_.aborted)
                    {
                        return {};
                    }

                    if (score >= threshold)
                    {
                        candidates.push_back(move);
                    }
                }

                return candidates;
            }

        private:
            int negamax(int depth, int alpha, int beta, int ply,
                        bool allowNull = true)
            {
                if (depth <= 0 && options_.quiescence)
                {
                    return quiesce(alpha, beta, ply);
                }

                ++context_.nodes;

                if (context_.shouldAbort())
                {
                    return 0; // Result is discarded by the caller.
                }

                const bool inCheck = board_.inCheck();

                if (depth <= 0 || board_.halfmoveClock() >= 100 ||
                    ply >= MaxPly - 1)
                {
                    return staticScore(board_, inCheck, ply);
                }

                if (options_.repetitionDetection && board_.isRepetition())
                {
                    return 0; // Draw by repetition.
                }

                const bool pvNode = beta - alpha > 1;
                const int alphaOriginal = alpha;
                Move hashMove{};
                bool haveHashMove = false;

                if (options_.transpositionTable)
                {
                    if (const TTEntry *entry = tt_.probe(board_.key()))
                    {
                        if (entry->move != 0)
                        {
                            hashMove = unpackMove(entry->move);
                            haveHashMove = true;
                        }

                        if (entry->depth >= depth)
                        {
                            const int score = scoreFromTT(entry->score, ply);
                            const int bound = entry->boundAndGeneration & 3;

                            if (bound == BoundExact ||
                                (bound == BoundLower && score >= beta) ||
                                (bound == BoundUpper && score <= alpha))
                            {
                                return score;
                            }
                        }
                    }
                }

                // Static evaluation, only needed by the pruning below (and
                // meaningless in check). "Improving": better than two
                // plies ago, i.e. after our own previous move.
                int staticEval = NoEval;

                if (!inCheck && selective_)
                {
                    staticEval = evaluateBoard(board_);
                }

                evalStack_[ply] = staticEval;

                const bool improving = staticEval != NoEval && ply >= 2 &&
                                       evalStack_[ply - 2] != NoEval &&
                                       staticEval > evalStack_[ply - 2];

                // Whole-node pruning (non-PV, not in check, no mate bounds).
                if (!pvNode && staticEval != NoEval &&
                    beta < MateThreshold && beta > -MateThreshold)
                {
                    // Reverse futility: so far above beta that it stays
                    // there even after a margin per remaining ply.
                    if (options_.reverseFutility && depth <= 7 &&
                        staticEval - (improving ? 70 : 90) * depth >= beta)
                    {
                        return staticEval;
                    }

                    // Razoring: hopelessly below alpha; let the quiescence
                    // search confirm it.
                    if (options_.razoring && options_.quiescence &&
                        depth <= 3 && staticEval + 250 * depth < alpha)
                    {
                        const int score = quiesce(alpha, alpha + 1, ply);

                        if (context_.aborted)
                        {
                            return 0;
                        }

                        if (score <= alpha)
                        {
                            return score;
                        }
                    }

                    // Null move pruning.
                    if (options_.nullMove && allowNull && depth >= 3 &&
                        staticEval >= beta && board_.hasNonPawnMaterial())
                    {
                        const int r = 3 + depth / 4 +
                                      std::min((staticEval - beta) / 200, 3);

                        const SearchBoard::NullUndo undo = board_.makeNull();
                        int score = -negamax(depth - 1 - r, -beta, -beta + 1,
                                             ply + 1, false);
                        board_.unmakeNull(undo);

                        if (context_.aborted)
                        {
                            return 0;
                        }

                        if (score >= beta)
                        {
                            if (score >= MateThreshold)
                            {
                                score = beta; // Unproven mate: just a cut.
                            }

                            if (depth < 10)
                            {
                                return score;
                            }

                            // Deep nodes: verify with a reduced normal
                            // search (no null move) against zugzwang.
                            const int verified =
                                negamax(depth - r, beta - 1, beta, ply, false);

                            if (context_.aborted)
                            {
                                return 0;
                            }

                            if (verified >= beta)
                            {
                                return score;
                            }
                        }
                    }
                }

                int best = -Infinity;
                Move bestMove{};
                int legalMoves = 0;
                int quietMoves = 0;

                // Per-move pruning of quiet moves (non-PV, not in check).
                const bool lateMovePrune = options_.lateMovePruning &&
                                           !pvNode && !inCheck && depth <= 7;
                const int lateMoveLimit =
                    improving ? 3 + depth * depth : (3 + depth * depth) / 2;
                const bool futile = options_.futilityPruning && !pvNode &&
                                    staticEval != NoEval && depth <= 6 &&
                                    staticEval + 100 + 100 * depth <= alpha;
                const bool wantGivesCheck =
                    options_.checkExtension || options_.lateMoveReductions ||
                    lateMovePrune || futile;
                const int side = board_.sideToMove();

                // Search one (legal, pseudo-legal checked) move. Returns
                // true on a beta cutoff.
                const auto tryMove = [&](const Move &move, bool quiet,
                                         bool killer)
                {
                    // Never prune the first move, nor while every move so
                    // far loses to a mate; moves that give check are kept.
                    const bool prunable =
                        quiet && legalMoves > 0 && best > -MateThreshold &&
                        (futile ||
                         (lateMovePrune && quietMoves >= lateMoveLimit));

                    const SearchBoard::Undo undo = board_.make(move);
                    const bool givesCheck =
                        wantGivesCheck && board_.inCheck();

                    if (prunable && !givesCheck)
                    {
                        board_.unmake(move, undo);
                        ++quietMoves;
                        return false;
                    }

                    if (quiet)
                    {
                        ++quietMoves;
                    }

                    const bool extend = options_.checkExtension &&
                                        givesCheck && ply < 2 * rootDepth_;
                    const int newDepth = depth - 1 + (extend ? 1 : 0);

                    int reduction = 0;

                    if (options_.lateMoveReductions && quiet && depth >= 3 &&
                        legalMoves >= (pvNode ? 3 : 2) && !inCheck &&
                        !givesCheck)
                    {
                        reduction = lmrTable()
                                        .r[std::min(depth, 63)]
                                          [std::min(legalMoves + 1, 63)];

                        if (pvNode)
                        {
                            --reduction;
                        }

                        if (killer)
                        {
                            --reduction;
                        }

                        // Quiet moves with a good cutoff record are
                        // reduced less.
                        if (options_.historyHeuristic &&
                            history_[side][move.from][move.to] >
                                HistoryLimit / 8)
                        {
                            --reduction;
                        }

                        reduction = std::clamp(reduction, 0, newDepth - 1);
                    }

                    int score = 0;

                    if (legalMoves == 0)
                    {
                        score = -negamax(newDepth, -beta, -alpha, ply + 1);
                    }
                    else
                    {
                        bool fullDepth = true;

                        if (reduction > 0)
                        {
                            score = -negamax(newDepth - reduction, -alpha - 1,
                                             -alpha, ply + 1);
                            fullDepth = score > alpha && !context_.aborted;
                        }

                        if (fullDepth && !options_.principalVariationSearch)
                        {
                            score = -negamax(newDepth, -beta, -alpha, ply + 1);
                        }
                        else if (fullDepth)
                        {
                            score = -negamax(newDepth, -alpha - 1, -alpha,
                                             ply + 1);

                            if (score > alpha && score < beta &&
                                !context_.aborted)
                            {
                                score =
                                    -negamax(newDepth, -beta, -alpha, ply + 1);
                            }
                        }
                    }

                    board_.unmake(move, undo);
                    ++legalMoves;

                    if (context_.aborted)
                    {
                        return true;
                    }

                    if (score > best)
                    {
                        best = score;
                        bestMove = move;
                    }

                    if (score > alpha)
                    {
                        alpha = score;
                    }

                    if (alpha < beta)
                    {
                        return false;
                    }

                    if (quiet)
                    {
                        rememberQuietCutoff(move, depth, ply);
                    }

                    return true;
                };

                // Stage 0: the hash move.
                if (haveHashMove)
                {
                    if (board_.isPseudoLegal(hashMove, inCheck) &&
                        board_.isLegal(hashMove, inCheck))
                    {
                        if (tryMove(hashMove, board_.isQuiet(hashMove), false))
                        {
                            return finish(best, bestMove, depth, ply,
                                          BoundLower);
                        }
                    }
                    else
                    {
                        haveHashMove = false;
                    }
                }

                MoveList list;

                // Stage 1: captures / en passant / promotions, most
                // valuable victim first.
                board_.generateNoisy(list);
                sortByKey(list);

                for (int i = 0; i < list.count; ++i)
                {
                    const Move &move = list.moves[i];

                    if ((haveHashMove && move == hashMove) ||
                        !board_.isLegal(move, inCheck))
                    {
                        continue;
                    }

                    if (tryMove(move, false, false))
                    {
                        return finish(best, bestMove, depth, ply, BoundLower);
                    }
                }

                // Stage 2: killer moves (quiet moves that caused a cutoff
                // at this ply elsewhere in the tree).
                Move killers[2]{};
                int killerCount = 0;

                if (options_.killerMoves)
                {
                    for (const Move &killer : killers_[ply])
                    {
                        if (killer.from == chess::NoSquare ||
                            (haveHashMove && killer == hashMove) ||
                            !board_.isQuiet(killer) ||
                            !board_.isPseudoLegal(killer, inCheck) ||
                            !board_.isLegal(killer, inCheck))
                        {
                            continue;
                        }

                        killers[killerCount++] = killer;

                        if (tryMove(killer, true, true))
                        {
                            return finish(best, bestMove, depth, ply,
                                          BoundLower);
                        }
                    }
                }

                // Stage 3: the remaining quiet moves, by history score
                // (generation order when the history heuristic is off).
                list.count = 0;
                board_.generateQuiet(list, inCheck);

                if (options_.historyHeuristic)
                {

                    for (int i = 0; i < list.count; ++i)
                    {
                        list.keys[i] =
                            history_[side][list.moves[i].from]
                                    [list.moves[i].to];
                    }

                    sortByKey(list);
                }

                for (int i = 0; i < list.count; ++i)
                {
                    const Move &move = list.moves[i];

                    if ((haveHashMove && move == hashMove) ||
                        (killerCount > 0 && move == killers[0]) ||
                        (killerCount > 1 && move == killers[1]) ||
                        !board_.isLegal(move, inCheck))
                    {
                        continue;
                    }

                    if (tryMove(move, true, false))
                    {
                        return finish(best, bestMove, depth, ply, BoundLower);
                    }
                }

                if (legalMoves == 0)
                {
                    // Checkmated: the earlier (smaller ply) the worse.
                    return inCheck ? -(MateScore - ply) : 0;
                }

                return finish(best, bestMove, depth, ply,
                              best > alphaOriginal ? BoundExact : BoundUpper);
            }

            // Quiescence search: at the horizon, keep searching captures
            // (and promotions) until the position is quiet, so the static
            // evaluation is not taken in the middle of an exchange. The
            // side to move may also "stand pat" on the static evaluation.
            // In check every legal move is searched (no standing pat), so
            // mates are still found; stalemate and the fifty-move rule are
            // detected as at a normal leaf.
            int quiesce(int alpha, int beta, int ply)
            {
                ++context_.nodes;

                if (context_.shouldAbort())
                {
                    return 0; // Result is discarded by the caller.
                }

                const bool inCheck = board_.inCheck();

                if (board_.halfmoveClock() >= 100 || ply >= MaxPly - 1)
                {
                    return staticScore(board_, inCheck, ply);
                }

                if (options_.repetitionDetection && board_.isRepetition())
                {
                    return 0; // Draw by repetition.
                }

                int best = -Infinity;

                if (!inCheck)
                {
                    if (!board_.hasLegalMove(false))
                    {
                        return 0; // Stalemate.
                    }

                    best = evaluateBoard(board_);

                    if (best >= beta)
                    {
                        return best;
                    }

                    if (best > alpha)
                    {
                        alpha = best;
                    }
                }

                MoveList list;
                bool anyLegal = false;

                for (int stage = 0; stage < (inCheck ? 2 : 1); ++stage)
                {
                    list.count = 0;

                    if (stage == 0)
                    {
                        board_.generateNoisy(list);
                        sortByKey(list);
                    }
                    else
                    {
                        board_.generateQuiet(list, inCheck);
                    }

                    for (int i = 0; i < list.count; ++i)
                    {
                        const Move &move = list.moves[i];

                        if (!inCheck && options_.deltaPruning &&
                            !worthSearching(move, best, alpha))
                        {
                            continue;
                        }

                        if (!board_.isLegal(move, inCheck))
                        {
                            continue;
                        }

                        anyLegal = true;

                        const SearchBoard::Undo undo = board_.make(move);
                        const int score = -quiesce(-beta, -alpha, ply + 1);
                        board_.unmake(move, undo);

                        if (context_.aborted)
                        {
                            return 0;
                        }

                        if (score > best)
                        {
                            best = score;
                        }

                        if (score > alpha)
                        {
                            alpha = score;
                        }

                        if (alpha >= beta)
                        {
                            return best;
                        }
                    }
                }

                if (inCheck && !anyLegal)
                {
                    return -(MateScore - ply); // Checkmated.
                }

                return best;
            }

            // Delta pruning for quiescence (not in check): skip a capture
            // that can not raise alpha even if it wins the captured piece
            // outright, and skip under-promotions. The static evaluation
            // can change by at most victim * 110% (the best square weight)
            // plus 20% of the moving piece (weights are 90%..110%), plus
            // queen minus pawn for a promotion; anything the opponent does
            // afterwards only lowers it (they can stand pat), except when
            // the capture gives check, which this ignores.
            bool worthSearching(const Move &move, int standPat,
                                int alpha) const
            {
                int gain = 180; // 20% of a queen, the largest mover.

                if (move.type == MoveType::Promotion)
                {
                    if (move.promotion != PieceType::Queen)
                    {
                        return false;
                    }

                    gain += valueOf(PieceType::Queen) * 110 / 100 -
                            valueOf(PieceType::Pawn) * 90 / 100;
                }

                const PieceType victim =
                    move.type == MoveType::EnPassant
                        ? PieceType::Pawn
                        : board_.mirror().pieceAt(move.to).type;

                gain += valueOf(victim) * 110 / 100;

                return standPat + gain > alpha;
            }

            int finish(int best, const Move &bestMove, int depth, int ply,
                       Bound bound)
            {
                if (options_.transpositionTable && !context_.aborted)
                {
                    tt_.store(board_.key(), depth, scoreToTT(best, ply),
                              bound,
                              bound == BoundUpper ? std::uint16_t{0}
                                                  : packMove(bestMove));
                }

                return best;
            }

            void rememberQuietCutoff(const Move &move, int depth, int ply)
            {
                if (options_.killerMoves && !(killers_[ply][0] == move))
                {
                    killers_[ply][1] = killers_[ply][0];
                    killers_[ply][0] = move;
                }

                if (options_.historyHeuristic)
                {
                    int &entry =
                        history_[board_.sideToMove()][move.from][move.to];
                    entry += depth * depth;

                    if (entry > HistoryLimit)
                    {
                        // Keep the scores bounded (and recent cutoffs
                        // weighted more) by halving the whole table.
                        for (auto &side : history_)
                        {
                            for (auto &from : side)
                            {
                                for (int &value : from)
                                {
                                    value /= 2;
                                }
                            }
                        }
                    }
                }
            }

            static constexpr int HistoryLimit = 1 << 20;

            // Static evaluation not computed (in check, or not needed).
            static constexpr int NoEval = -Infinity;

            SearchBoard board_;
            SearchContext &context_;
            const SearchOptions options_;
            TranspositionTable &tt_;

            // Any pruning that needs the static evaluation of a node?
            const bool selective_ =
                options_.reverseFutility || options_.razoring ||
                options_.nullMove || options_.futilityPruning ||
                options_.lateMovePruning;

            int rootDepth_{1};
            int evalStack_[MaxPly + 1]{};

            Move killers_[MaxPly][2]{};
            int history_[2][64][64]{};
        };

        // Legal root moves, ordered; fills in the mate/stalemate result
        // when there are none.
        std::vector<Move> rootMoves(
            const Position &position,
            SearchResult &result)
        {
            std::vector<Move> moves =
                MoveGenerator::generateLegalMoves(position);

            ++result.nodes;

            if (moves.empty())
            {
                result.score =
                    MoveGenerator::isKingInCheck(
                        position,
                        position.sideToMove())
                        ? -MateScore
                        : 0;
            }
            else
            {
                orderMoves(position, moves);
            }

            return moves;
        }

    } // namespace

    int pieceSquareValue(Piece piece, Square square)
    {
        if (piece.isEmpty() || !chess::isValidSquare(square))
        {
            return 0;
        }

        // Mirror the square vertically for Black so both colours read the
        // table from their own side of the board.
        const Square relative = piece.color == Color::White
                                    ? square
                                    : static_cast<Square>(square ^ 56);

        return valueOf(piece.type) * SquareWeight[relative] / 100;
    }

    int evaluate(const Position &position)
    {
        int score = 0;

        for (Square square = 0; square < 64; ++square)
        {
            const Piece piece = position.pieceAt(square);

            if (piece.isEmpty())
            {
                continue;
            }

            const int value = pieceSquareValue(piece, square);

            score += piece.color == Color::White ? value : -value;
        }

        return score;
    }

    int evaluateForSideToMove(const Position &position)
    {
        const int score = evaluate(position);

        return position.sideToMove() == Color::White ? score : -score;
    }

    SearchOptions searchOptions()
    {
        return mutableOptions();
    }

    void setSearchOptions(const SearchOptions &options)
    {
        mutableOptions() = options;
    }

    void setHashSizeMb(int megabytes)
    {
        transpositionTable().resize(megabytes);
    }

    void clearSearchState()
    {
        if (!transpositionTable().empty())
        {
            transpositionTable().clear();
        }
    }

    SearchResult searchBestMove(const Position &position, int depth)
    {
        SearchResult result;

        depth = std::max(depth, 1);

        const std::vector<Move> moves = rootMoves(position, result);

        if (moves.empty())
        {
            return result;
        }

        SearchContext context;
        const auto searcher = std::make_unique<Searcher>(
            position, std::vector<Position>{}, context);

        // A fixed-depth search still goes through the shallower depths
        // first when the transposition table is on: they fill the table
        // with best moves that make the final iteration much cheaper.
        const bool deepen = searchOptions().transpositionTable;

        for (int d = deepen ? 1 : depth; d <= depth; ++d)
        {
            searcher->searchRoot(moves, d, result);
        }

        result.nodes += context.nodes;

        return result;
    }

    SearchResult searchIterative(
        const Position &position,
        const SearchLimits &limits,
        const IterationCallback &onIteration)
    {
        SearchResult result;

        std::vector<Move> moves = rootMoves(position, result);

        if (moves.empty())
        {
            return result;
        }

        const int maxDepth = std::max(limits.maxDepth, 1);

        // Move variety keeps the last quarter of a timed search for its
        // extra pass over the root moves. Off: the limits as given.
        const bool variety = limits.varietyCp > 0;
        std::optional<std::chrono::steady_clock::time_point> softDeadline =
            limits.softDeadline;
        std::optional<std::chrono::steady_clock::time_point> hardDeadline =
            limits.hardDeadline;

        if (variety)
        {
            const auto start = std::chrono::steady_clock::now();
            const auto scaled = [start](auto deadline)
            { return deadline <= start ? deadline : start + (deadline - start) * 3 / 4; };

            if (softDeadline)
            {
                softDeadline = scaled(*softDeadline);
            }

            if (hardDeadline)
            {
                hardDeadline = scaled(*hardDeadline);
            }
        }

        SearchContext context;
        context.stop = limits.stop;

        const auto searcher =
            std::make_unique<Searcher>(position, limits.history, context);

        for (int depth = 1; depth <= maxDepth; ++depth)
        {
            // Depth 1 is cheap and always finishes so there is a move to
            // play; deeper iterations obey the deadline and stop flag.
            if (depth > 1)
            {
                const auto now = std::chrono::steady_clock::now();

                if ((limits.stop != nullptr && limits.stop->load()) ||
                    (softDeadline && now >= *softDeadline) ||
                    (hardDeadline && now >= *hardDeadline))
                {
                    break;
                }

                context.deadline = hardDeadline;
            }

            searcher->searchRoot(moves, depth, result);

            if (context.aborted)
            {
                break;
            }

            result.nodes = 1 + context.nodes;

            if (onIteration)
            {
                onIteration(depth, result);
            }

            // A forced mate that fits inside this depth will not get any
            // shorter by searching deeper.
            if (isMateScore(result.score) &&
                MateScore - std::abs(result.score) <= depth)
            {
                break;
            }

            // Search the best move first next time (better pruning).
            const auto best =
                std::find(moves.begin(), moves.end(), result.bestMove);
            std::rotate(moves.begin(), best, best + 1);
        }

        result.trueBestMove = result.bestMove;

        // Move variety: never away from a forced mate (or from the best
        // defence against one), never with a single legal move, never
        // after "stop".
        if (variety && result.hasMove && !isMateScore(result.score) &&
            moves.size() > 1 &&
            !(limits.stop != nullptr && limits.stop->load()))
        {
            // Same depth as the result, with the full time limit. The
            // last iteration may have been abandoned at the reduced
            // deadline, so clear that abort first.
            const int cp = std::min(limits.varietyCp, MaxMoveVarietyCp);
            context.aborted = false;
            context.deadline = limits.hardDeadline;

            const std::vector<Move> candidates = searcher->varietyCandidates(
                moves, result.depth, result.score - cp, result.bestMove);

            if (!context.aborted && !candidates.empty())
            {
                result.varietyCandidates =
                    static_cast<int>(candidates.size());

                std::mt19937_64 clockRng(static_cast<std::uint64_t>(
                    std::chrono::steady_clock::now().time_since_epoch().count()));
                std::mt19937_64 &rng =
                    limits.varietyRng != nullptr ? *limits.varietyRng : clockRng;
                std::uniform_int_distribution<std::size_t> pick(
                    0, candidates.size() - 1);
                result.bestMove = candidates[pick(rng)];
            }
        }

        result.nodes = 1 + context.nodes;
        return result;
    }

} // namespace search
