#include "search/move_classifier.hpp"

#include "search/basic_search.hpp"

#include "chess/move_generator.hpp"
#include "chess/notation.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <utility>

namespace search
{

    namespace
    {

        // Material values for the sacrifice check, indexed by PieceType
        // (None, Pawn, Knight, Bishop, Rook, Queen, King).
        constexpr int kMaterialValue[7] = {0, 100, 300, 300, 500, 900, 0};

        int materialValue(chess::PieceType type)
        {
            return kMaterialValue[static_cast<int>(type)];
        }

        bool isCapture(const chess::Position &position, const chess::Move &move)
        {
            if (move.type == chess::MoveType::EnPassant)
            {
                return true;
            }

            if (move.type == chess::MoveType::Castling)
            {
                return false;
            }

            return !position.pieceAt(move.to).isEmpty();
        }

        int exchangeSearch(const chess::Position &position, int alpha, int beta, int ply)
        {
            const int standPat = materialBalance(position, position.sideToMove());

            if (standPat >= beta)
            {
                return standPat;
            }

            alpha = std::max(alpha, standPat);

            if (ply >= kSacrificeMaxPlies)
            {
                return alpha;
            }

            // Captures (most valuable victim, then least valuable attacker
            // first) and queen promotions.
            std::vector<std::pair<int, chess::Move>> moves;

            for (const chess::Move &move : chess::MoveGenerator::generateLegalMoves(position))
            {
                const bool capture = isCapture(position, move);
                const bool promotion = move.type == chess::MoveType::Promotion;

                if (promotion && move.promotion != chess::PieceType::Queen)
                {
                    continue;
                }

                if (!capture && !promotion)
                {
                    continue;
                }

                const int victim = move.type == chess::MoveType::EnPassant
                                       ? materialValue(chess::PieceType::Pawn)
                                       : materialValue(position.pieceAt(move.to).type);
                const int attacker = materialValue(position.pieceAt(move.from).type);
                moves.emplace_back(victim * 16 - attacker / 100 + (promotion ? 800 * 16 : 0), move);
            }

            std::stable_sort(moves.begin(), moves.end(),
                             [](const auto &a, const auto &b)
                             { return a.first > b.first; });

            for (const auto &[order, move] : moves)
            {
                chess::Position next = position;
                next.makeMove(move);

                const int score = -exchangeSearch(next, -beta, -alpha, ply + 1);

                if (score >= beta)
                {
                    return score;
                }

                alpha = std::max(alpha, score);
            }

            return alpha;
        }

        // The same position with the other side to move and no en passant
        // square ("pass"). Only valid when the side to move is not in check.
        chess::Position nullMovePosition(const chess::Position &position)
        {
            std::istringstream in(position.toFEN());
            std::string board, side, castling, enPassant, halfmove, fullmove;
            in >> board >> side >> castling >> enPassant >> halfmove >> fullmove;

            if (halfmove.empty())
            {
                halfmove = "0";
            }

            if (fullmove.empty())
            {
                fullmove = "1";
            }

            const std::string fen = board + (side == "w" ? " b " : " w ") + castling +
                                    " - " + halfmove + " " + fullmove;
            return chess::Position::fromFEN(fen);
        }

        // Score of a root search (side to move of that root) as a mate
        // distance in plies from that root: > 0 it mates, < 0 it is mated.
        int matePliesFromRoot(int score)
        {
            return score > 0 ? MateScore - score : -(MateScore + score);
        }

        std::string scoreText(const MoverScore &score)
        {
            if (score.mate)
            {
                return "mate " + std::to_string(score.mateMoves());
            }

            return "cp " + std::to_string(score.cp);
        }

    } // namespace

    const char *moveClassName(MoveClass cls)
    {
        switch (cls)
        {
        case MoveClass::Brilliant:
            return "brilliant";
        case MoveClass::Best:
            return "best";
        case MoveClass::Excellent:
            return "excellent";
        case MoveClass::Good:
            return "good";
        case MoveClass::Inaccuracy:
            return "inaccuracy";
        case MoveClass::Mistake:
            return "mistake";
        case MoveClass::Blunder:
            return "blunder";
        case MoveClass::Book:
            return "book";
        }

        return "?";
    }

    int MoverScore::mateMoves() const
    {
        if (!mate)
        {
            return 0;
        }

        const int moves = (std::abs(matePlies) + 1) / 2;
        return matePlies < 0 ? -moves : moves;
    }

    double winProbability(int cp)
    {
        return 1.0 / (1.0 + std::exp(-kWinProbPerCp * static_cast<double>(cp)));
    }

    double winProbability(const MoverScore &score)
    {
        if (score.mate)
        {
            return score.matePlies > 0 ? 1.0 : 0.0;
        }

        return winProbability(score.cp);
    }

    Classification classifyMove(const ClassifyInput &input)
    {
        const MoverScore &best = input.best;
        const MoverScore &played = input.played;

        Classification out;

        // 0. Opening book: theory, never judged by the scores (this also
        //    rules out the brilliant upgrade).
        if (input.book)
        {
            out.cls = MoveClass::Book;
            out.rule = "opening-book";
            return out;
        }

        const bool bestMates = best.mate && best.matePlies > 0;
        const bool bestMated = best.mate && best.matePlies < 0;
        const bool playedMates = played.mate && played.matePlies > 0;
        const bool playedMated = played.mate && played.matePlies < 0;

        if (input.playedIsBest)
        {
            // 1. The engine's own choice.
            out.cls = MoveClass::Best;
            out.rule = "same-move-as-engine";
        }
        else if (bestMates)
        {
            // 2. The mover had a forced mate.
            if (playedMates && played.matePlies <= best.matePlies)
            {
                out.cls = MoveClass::Best;
                out.rule = "keeps-fastest-mate";
            }
            else if (playedMates &&
                     played.matePlies <= best.matePlies + 2 * kMateSlowerExcellentMoves)
            {
                out.cls = MoveClass::Excellent;
                out.rule = "keeps-mate-slightly-slower";
            }
            else if (playedMates)
            {
                out.cls = MoveClass::Good;
                out.rule = "keeps-mate-much-slower";
            }
            else
            {
                out.cls = MoveClass::Blunder;
                out.rule = "throws-away-forced-mate";
                out.winLoss = winProbability(best) - winProbability(played);
            }
        }
        else if (playedMated)
        {
            // 3. The mover now gets mated.
            if (bestMated && -played.matePlies >= -best.matePlies)
            {
                out.cls = MoveClass::Best;
                out.rule = "already-mated-resists-longest";
            }
            else if (bestMated)
            {
                out.cls = MoveClass::Inaccuracy;
                out.rule = "already-mated-gets-mated-sooner";
            }
            else
            {
                out.cls = MoveClass::Blunder;
                out.rule = "allows-forced-mate";
                out.winLoss = winProbability(best) - winProbability(played);
            }
        }
        else if (bestMated || playedMates)
        {
            // 4. Played is better than the engine's line (horizon effect).
            out.cls = MoveClass::Best;
            out.rule = bestMated ? "escapes-mate" : "finds-mate";
        }
        else
        {
            // 5. Plain centipawns.
            out.cpLoss = std::max(0, best.cp - played.cp);
            out.winLoss = std::max(0.0, winProbability(best.cp) - winProbability(played.cp));
            out.rule = "win-chance-loss";

            if (out.cpLoss <= kBestEpsilonCp)
            {
                out.cls = MoveClass::Best;
                out.rule = "within-best-epsilon";
            }
            else if (out.winLoss <= kExcellentMaxLoss)
            {
                out.cls = MoveClass::Excellent;
            }
            else if (out.winLoss <= kGoodMaxLoss)
            {
                out.cls = MoveClass::Good;
            }
            else if (out.winLoss <= kInaccuracyMaxLoss)
            {
                out.cls = MoveClass::Inaccuracy;
            }
            else if (out.winLoss <= kMistakeMaxLoss)
            {
                out.cls = MoveClass::Mistake;
            }
            else
            {
                out.cls = MoveClass::Blunder;
            }
        }

        // 6. Brilliant: a sacrifice that is best or excellent and does not
        // leave the mover clearly worse.
        const bool notWorse =
            played.mate ? playedMates : played.cp >= kBrilliantMinPlayedCp;

        if (input.sacrifice && notWorse &&
            (out.cls == MoveClass::Best || out.cls == MoveClass::Excellent))
        {
            out.cls = MoveClass::Brilliant;
        }

        return out;
    }

    int materialBalance(const chess::Position &position, chess::Color side)
    {
        int balance = 0;

        for (chess::Square square = 0; square < 64; ++square)
        {
            const chess::Piece piece = position.pieceAt(square);

            if (piece.isEmpty())
            {
                continue;
            }

            const int value = materialValue(piece.type);
            balance += piece.color == side ? value : -value;
        }

        return balance;
    }

    int exchangeMaterial(const chess::Position &position)
    {
        constexpr int kInfinity = 1000000;
        return exchangeSearch(position, -kInfinity, kInfinity, 0);
    }

    bool isSacrifice(const chess::Position &before,
                     const chess::Move &move,
                     int *materialGiven)
    {
        const chess::Color mover = before.sideToMove();

        chess::Position after = before;
        after.makeMove(move);
        const int kept = -exchangeMaterial(after);

        int baseline = 0;

        if (chess::MoveGenerator::isKingInCheck(before, mover))
        {
            baseline = materialBalance(before, mover);
        }
        else
        {
            baseline = -exchangeMaterial(nullMovePosition(before));
        }

        const int given = baseline - kept;

        if (materialGiven != nullptr)
        {
            *materialGiven = given;
        }

        return given >= kSacrificeMinCp;
    }

    MoveAnalysis analyzeMove(const chess::Position &before,
                             const chess::Move &move,
                             const std::vector<chess::Position> &history,
                             const AnalyzeLimits &limits)
    {
        MoveAnalysis analysis;

        const std::vector<chess::Move> legal =
            chess::MoveGenerator::generateLegalMoves(before);

        if (std::find(legal.begin(), legal.end(), move) == legal.end())
        {
            return analysis;
        }

        // Book move (decided by the caller with traceBook): no search.
        if (limits.book)
        {
            analysis.input.book = true;
            analysis.result = classifyMove(analysis.input);
            analysis.ok = true;
            return analysis;
        }

        const auto stopped = [&limits]()
        {
            return limits.stop != nullptr && limits.stop->load();
        };

        // Same tables for every analysis: the result depends only on the
        // position, the move and the history.
        clearSearchState();

        const int depth = std::max(2, limits.depth);

        SearchLimits searchLimits;
        searchLimits.maxDepth = depth;
        searchLimits.stop = limits.stop;
        searchLimits.history = history;
        searchLimits.hardDeadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(limits.maxTimeMs);

        // Search 1: the position before the move.
        const SearchResult bestResult = searchIterative(before, searchLimits);
        analysis.searches = 1;
        analysis.nodes = bestResult.nodes;

        if (!bestResult.hasMove || stopped())
        {
            return analysis;
        }

        analysis.engineBest = bestResult.bestMove;
        analysis.input.best =
            isMateScore(bestResult.score)
                ? MoverScore::mateIn(matePliesFromRoot(bestResult.score))
                : MoverScore::centipawns(bestResult.score);
        analysis.input.playedIsBest = bestResult.bestMove == move;

        if (analysis.input.playedIsBest)
        {
            analysis.input.played = analysis.input.best;
        }
        else
        {
            chess::Position after = before;
            after.makeMove(move);

            if (chess::MoveGenerator::generateLegalMoves(after).empty())
            {
                // Game over: checkmate (mate in 1 ply) or stalemate.
                analysis.input.played =
                    chess::MoveGenerator::isKingInCheck(after, after.sideToMove())
                        ? MoverScore::mateIn(1)
                        : MoverScore::centipawns(0);
            }
            else
            {
                // Search 2: the position after the move, one ply less.
                SearchLimits afterLimits;
                afterLimits.maxDepth = depth - 1;
                afterLimits.stop = limits.stop;
                afterLimits.history = history;
                afterLimits.history.push_back(before);

                if (after.halfmoveClock() == 0)
                {
                    afterLimits.history.clear();
                }

                afterLimits.hardDeadline =
                    std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(limits.maxTimeMs);

                const SearchResult reply = searchIterative(after, afterLimits);
                analysis.searches = 2;
                analysis.nodes += reply.nodes;

                if (stopped())
                {
                    return analysis;
                }

                if (isMateScore(reply.score))
                {
                    // Opponent's mate distance from `after`, one ply more
                    // from `before`, sign flipped to the mover's view.
                    const int plies = matePliesFromRoot(reply.score);
                    analysis.input.played =
                        MoverScore::mateIn(plies > 0 ? -(plies + 1) : -plies + 1);
                }
                else
                {
                    analysis.input.played = MoverScore::centipawns(-reply.score);
                }
            }
        }

        analysis.input.sacrifice = isSacrifice(before, move, &analysis.materialGiven);
        analysis.result = classifyMove(analysis.input);
        analysis.ok = true;
        return analysis;
    }

    std::string describeAnalysis(const chess::Move &move,
                                 const MoveAnalysis &analysis)
    {
        if (!analysis.ok)
        {
            return "move " + chess::moveToUci(move) + " class none";
        }

        if (analysis.input.book)
        {
            return "move " + chess::moveToUci(move) +
                   " class " + moveClassName(analysis.result.cls) +
                   " rule " + analysis.result.rule + " searches 0";
        }

        char loss[32];
        std::snprintf(loss, sizeof(loss), "%.3f", analysis.result.winLoss);

        return "move " + chess::moveToUci(move) +
               " class " + moveClassName(analysis.result.cls) +
               " rule " + analysis.result.rule +
               " bestmove " + chess::moveToUci(analysis.engineBest) +
               " best " + scoreText(analysis.input.best) +
               " played " + scoreText(analysis.input.played) +
               " winloss " + loss +
               " given " + std::to_string(analysis.materialGiven) +
               " sacrifice " + (analysis.input.sacrifice ? "1" : "0") +
               " searches " + std::to_string(analysis.searches);
    }

} // namespace search
