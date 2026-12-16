#pragma once

// Fast make/unmake board used inside the search.
//
// chess::Position + chess::MoveGenerator are simple and safe but slow for a
// search: every node copied the whole position, built the legal move list in
// a heap-allocated std::vector (which itself copies the position once per
// pseudo-legal move to test for check) and scanned the board for the king.
//
// SearchBoard keeps the same rules but is built for speed:
//   - one board, changed in place with make() and restored with unmake()
//   - a 64-square mailbox plus one bitboard per piece and per colour
//   - cached king squares
//   - pseudo-legal moves written into a caller-provided fixed array
//   - legality checked without making the move (pin / check tests)
//   - attack tests with precomputed rays and bitboards
//
// Moves are generated in exactly the same order as
// chess::MoveGenerator::generatePseudoLegalMoves, and the legal subset is
// exactly generateLegalMoves, so a search over this board visits the same
// nodes in the same order as one over chess::Position.
//
// A chess::Position copy of the board ("mirror") is kept in sync so the
// unchanged evaluate() can be called on it directly.
//
// Optional NNUE accumulator stack (enableNnue()): one accumulator pair per
// ply. make() only records which feature rows the move adds and removes
// (lazy); the child accumulator is written as parent + added - removed in
// one fused pass the first time evaluateNnue() needs it. unmake() just pops.
// With no network enabled none of this runs and nothing else changes.

#include "chess/move.hpp"
#include "chess/position.hpp"
#include "nnue/nnue.hpp"
#include "search/basic_search.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <memory>

namespace search
{

    namespace board_detail
    {

        // Direction indices, in the order chess::MoveGenerator uses for the
        // queen: E, W, N, S, NE, SE, NW, SW as (file, rank) steps. The rook
        // uses 0..3 and the bishop 4..7, which also matches its order.
        inline constexpr int DirFile[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        inline constexpr int DirRank[8] = {0, 0, 1, -1, 1, -1, 1, -1};

        // Square index step of each direction; positive steps walk towards
        // higher square numbers, so the nearest blocker on such a ray is the
        // lowest set bit, otherwise the highest.
        inline constexpr bool DirPositive[8] = {
            true, false, true, false, true, false, true, false};

        struct Tables
        {
            // Knight / king targets per square in chess::MoveGenerator's
            // offset order.
            std::uint8_t knight[64][8]{};
            std::uint8_t knightCount[64]{};
            std::uint8_t king[64][8]{};
            std::uint8_t kingCount[64]{};

            // Squares along each direction, nearest first.
            std::uint8_t ray[64][8][7]{};
            std::uint8_t rayLength[64][8]{};
            std::uint64_t rayMask[64][8]{};

            std::uint64_t knightMask[64]{};
            std::uint64_t kingMask[64]{};
            // pawnAttack[c][sq]: squares a pawn of colour c on sq attacks.
            std::uint64_t pawnAttack[2][64]{};
            std::uint64_t orthogonalMask[64]{};
            std::uint64_t diagonalMask[64]{};

            // Direction index from a to b when they share a line, else -1.
            std::int8_t direction[64][64]{};

            // Castling rights kept when a rook leaves / is captured on sq.
            std::uint8_t rookRightsMask[64]{};
        };

        constexpr Tables makeTables()
        {
            Tables t{};

            constexpr int knightOffsets[8][2] = {
                {1, 2}, {2, 1}, {2, -1}, {1, -2},
                {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}};
            constexpr int kingOffsets[8][2] = {
                {1, 0}, {1, 1}, {0, 1}, {-1, 1},
                {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};

            const auto inside = [](int f, int r)
            { return f >= 0 && f < 8 && r >= 0 && r < 8; };

            for (int sq = 0; sq < 64; ++sq)
            {
                const int f = sq % 8;
                const int r = sq / 8;

                for (int to = 0; to < 64; ++to)
                {
                    t.direction[sq][to] = -1;
                }

                for (const auto &o : knightOffsets)
                {
                    if (inside(f + o[0], r + o[1]))
                    {
                        const int to = (r + o[1]) * 8 + f + o[0];
                        t.knight[sq][t.knightCount[sq]++] =
                            static_cast<std::uint8_t>(to);
                        t.knightMask[sq] |= std::uint64_t{1} << to;
                    }
                }

                for (const auto &o : kingOffsets)
                {
                    if (inside(f + o[0], r + o[1]))
                    {
                        const int to = (r + o[1]) * 8 + f + o[0];
                        t.king[sq][t.kingCount[sq]++] =
                            static_cast<std::uint8_t>(to);
                        t.kingMask[sq] |= std::uint64_t{1} << to;
                    }
                }

                for (int c = 0; c < 2; ++c)
                {
                    const int nr = r + (c == 0 ? 1 : -1);

                    for (int df : {-1, 1})
                    {
                        if (inside(f + df, nr))
                        {
                            t.pawnAttack[c][sq] |=
                                std::uint64_t{1} << (nr * 8 + f + df);
                        }
                    }
                }

                for (int d = 0; d < 8; ++d)
                {
                    int tf = f + DirFile[d];
                    int tr = r + DirRank[d];

                    while (inside(tf, tr))
                    {
                        const int to = tr * 8 + tf;
                        t.ray[sq][d][t.rayLength[sq][d]++] =
                            static_cast<std::uint8_t>(to);
                        t.rayMask[sq][d] |= std::uint64_t{1} << to;
                        t.direction[sq][to] = static_cast<std::int8_t>(d);
                        tf += DirFile[d];
                        tr += DirRank[d];
                    }

                    if (d < 4)
                    {
                        t.orthogonalMask[sq] |= t.rayMask[sq][d];
                    }
                    else
                    {
                        t.diagonalMask[sq] |= t.rayMask[sq][d];
                    }
                }

                t.rookRightsMask[sq] = 0xF;
            }

            // Bits: 1 = white king side, 2 = white queen side,
            //       4 = black king side, 8 = black queen side.
            t.rookRightsMask[7] = static_cast<std::uint8_t>(0xF & ~1);
            t.rookRightsMask[0] = static_cast<std::uint8_t>(0xF & ~2);
            t.rookRightsMask[63] = static_cast<std::uint8_t>(0xF & ~4);
            t.rookRightsMask[56] = static_cast<std::uint8_t>(0xF & ~8);

            return t;
        }

        inline constexpr Tables T = makeTables();

        // Zobrist hashing keys (fixed pseudo-random numbers, splitmix64).
        struct ZobristKeys
        {
            std::uint64_t piece[16][64]{};
            std::uint64_t castling[16]{};
            std::uint64_t enPassantFile[8]{};
            std::uint64_t blackToMove{};
        };

        constexpr ZobristKeys makeZobrist()
        {
            ZobristKeys z{};
            std::uint64_t state = 0x9E3779B97F4A7C15ULL;

            const auto next = [&state]()
            {
                state += 0x9E3779B97F4A7C15ULL;
                std::uint64_t x = state;
                x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
                x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
                return x ^ (x >> 31);
            };

            for (auto &code : z.piece)
            {
                for (auto &key : code)
                {
                    key = next();
                }
            }

            for (auto &key : z.castling)
            {
                key = next();
            }

            for (auto &key : z.enPassantFile)
            {
                key = next();
            }

            z.blackToMove = next();
            return z;
        }

        inline constexpr ZobristKeys Z = makeZobrist();

        // Piece-square value of every piece code (type | colour << 3) on
        // every square, signed from White's point of view: exactly the
        // terms search::evaluate() adds up (pieceSquareValue(), negated
        // for Black). Lets SearchBoard keep the evaluation incrementally.
        struct PsqTable
        {
            int value[16][64]{};
        };

        constexpr PsqTable makePsq()
        {
            PsqTable t{};

            for (int type = 1; type <= 6; ++type)
            {
                for (int sq = 0; sq < 64; ++sq)
                {
                    t.value[type][sq] =
                        PieceValue[type] * SquareWeight[sq] / 100;
                    t.value[type | 8][sq] =
                        -(PieceValue[type] * SquareWeight[sq ^ 56] / 100);
                }
            }

            return t;
        }

        inline constexpr PsqTable Psq = makePsq();

    } // namespace board_detail

    // Fixed-capacity move list (no heap). The key is the move ordering
    // score used by the search. The arrays are deliberately left
    // uninitialised (the union stops chess::Move's default member
    // initialisers from running 320 times per node); only the first count
    // entries are ever read.
    struct MoveList
    {
        // Comfortably above the largest known pseudo-legal move count.
        static constexpr int Capacity = 320;

        MoveList() noexcept {}

        union
        {
            chess::Move moves[Capacity];
        };
        int keys[Capacity];
        int count{0};
    };

    enum class GenMode
    {
        All,
        Noisy,
        Quiet
    };

    class SearchBoard
    {
    public:
        // Piece codes: type | colour << 3 (0 = empty).
        static constexpr std::uint8_t Empty = 0;
        static constexpr int Pawn = 1, Knight = 2, Bishop = 3, Rook = 4,
                             Queen = 5, King = 6;

        static constexpr int CastleWK = 1, CastleWQ = 2, CastleBK = 4,
                             CastleBQ = 8;

        // Everything make() changes that unmake() can not work out again.
        struct Undo
        {
            std::uint8_t captured;
            std::uint8_t castling;
            std::uint8_t enPassant;
            std::uint16_t halfmove;
        };

        explicit SearchBoard(const chess::Position &position)
            : mirror_(position)
        {
            for (int sq = 0; sq < 64; ++sq)
            {
                const chess::Piece piece =
                    position.pieceAt(static_cast<chess::Square>(sq));

                if (!piece.isEmpty())
                {
                    put(sq, codeOf(piece));
                }
            }

            stm_ = position.sideToMove() == chess::Color::White ? 0 : 1;

            const chess::CastlingRights rights = position.castlingRights();
            castling_ = static_cast<std::uint8_t>(
                (rights.whiteKingSide ? CastleWK : 0) |
                (rights.whiteQueenSide ? CastleWQ : 0) |
                (rights.blackKingSide ? CastleBK : 0) |
                (rights.blackQueenSide ? CastleBQ : 0));

            enPassant_ = position.enPassantSquare();
            halfmove_ = position.halfmoveClock();

            // Only keep an en passant square that a pawn can actually
            // capture on. No move generation changes (a pawn has to stand
            // next to it to generate the capture), but positions that only
            // differ by a useless en passant square get the same hash key,
            // which repetition detection needs.
            if (enPassant_ >= 64 ||
                !(board_detail::T.pawnAttack[stm_ ^ 1][enPassant_] &
                  pieces_[Pawn | stm_ << 3]))
            {
                enPassant_ = chess::NoSquare;
            }

            key_ = computeKey();
        }

        // Zobrist hash key of the current position (pieces, side to move,
        // castling rights and a capturable en passant square).
        std::uint64_t key() const noexcept { return key_; }

        // Add the key of a position played before this one (oldest first),
        // for repetition detection. Call before searching.
        void addHistory(std::uint64_t key) noexcept
        {
            if (historyCount_ < MaxGameHistory)
            {
                keyHistory_[historyCount_++] = key;
            }
        }

        // Has the current position occurred before since the last capture
        // or pawn move (same side to move)? One earlier occurrence is
        // enough: the side that can repeat can usually repeat again.
        bool isRepetition() const noexcept
        {
            const int stop = std::max(historyCount_ - halfmove_, 0);

            for (int i = historyCount_ - 4; i >= stop; i -= 2)
            {
                if (keyHistory_[i] == key_)
                {
                    return true;
                }
            }

            return false;
        }

        // A quiet move: no capture, no promotion (castling counts as quiet).
        bool isQuiet(const chess::Move &move) const noexcept
        {
            return (move.type == chess::MoveType::Normal ||
                    move.type == chess::MoveType::Castling) &&
                   move.to < 64 && !board_[move.to];
        }

        // Is move a pseudo-legal move in this position (as generate()
        // would produce it)? Used to check moves taken from the hash table
        // or the killer list before playing them.
        bool isPseudoLegal(const chess::Move &move,
                           bool inCheck) const noexcept
        {
            if (move.from >= 64 || move.to >= 64)
            {
                return false;
            }

            const std::uint8_t piece = board_[move.from];

            if (!piece || (piece >> 3) != stm_)
            {
                return false;
            }

            MoveList list;
            generatePiece<GenMode::All>(move.from, list, inCheck);

            for (int i = 0; i < list.count; ++i)
            {
                if (list.moves[i] == move)
                {
                    return true;
                }
            }

            return false;
        }

        // Board as a chess::Position (pieces and side to move only; the
        // clocks, castling rights and en passant square are not updated).
        const chess::Position &mirror() const noexcept { return mirror_; }

        int sideToMove() const noexcept { return stm_; }
        std::uint16_t halfmoveClock() const noexcept { return halfmove_; }

        bool inCheck() const noexcept
        {
            return attacked(kingSquare_[stm_], stm_ ^ 1, all(), 0);
        }

        // Piece-square evaluation of the current board, kept up to date by
        // put() / remove(): equal to search::evaluate(mirror()) (White's
        // view) without the 64-square scan.
        int psqScore() const noexcept { return psq_; }

        // The same from the side to move's point of view
        // (= search::evaluateForSideToMove(mirror())).
        int psqForSideToMove() const noexcept
        {
            return stm_ == 0 ? psq_ : -psq_;
        }

        // Does the side to move have a knight, bishop, rook or queen? Null
        // move pruning is unsafe without one (zugzwang in pawn endings).
        bool hasNonPawnMaterial() const noexcept
        {
            const int c = stm_ << 3;
            return (pieces_[Knight | c] | pieces_[Bishop | c] |
                    pieces_[Rook | c] | pieces_[Queen | c]) != 0;
        }

        // Null move: pass the turn (search only, never in check). The
        // pieces do not change, so the NNUE accumulator stack is left
        // alone (the current entry holds both perspectives). The
        // fifty-move counter restarts so repetition detection does not
        // look back across the null move.
        struct NullUndo
        {
            int enPassant;
            std::uint16_t halfmove;
        };

        NullUndo makeNull() noexcept
        {
            const NullUndo undo{enPassant_, halfmove_};

            keyHistory_[historyCount_++] = key_;

            if (enPassant_ != chess::NoSquare)
            {
                key_ ^= board_detail::Z.enPassantFile[enPassant_ & 7];
                enPassant_ = chess::NoSquare;
            }

            key_ ^= board_detail::Z.blackToMove;
            halfmove_ = 0;
            stm_ ^= 1;
            mirror_.setSideToMove(stm_ == 0 ? chess::Color::White
                                            : chess::Color::Black);
            return undo;
        }

        void unmakeNull(const NullUndo &undo) noexcept
        {
            stm_ ^= 1;
            mirror_.setSideToMove(stm_ == 0 ? chess::Color::White
                                            : chess::Color::Black);
            enPassant_ = undo.enPassant;
            halfmove_ = undo.halfmove;
            key_ = keyHistory_[--historyCount_];
        }

        // Pseudo-legal moves in chess::MoveGenerator order, appended to
        // list together with their ordering keys. inCheck must be the
        // value of inCheck() (castling is not generated when in check).
        void generate(MoveList &list, bool inCheck) const noexcept
        {
            generateMode<GenMode::All>(list, inCheck);
        }

        // Only the moves with ordering key > 0 (captures, en passant,
        // promotions), in generation order.
        void generateNoisy(MoveList &list) const noexcept
        {
            generateMode<GenMode::Noisy>(list, false);
        }

        // Only the moves with ordering key 0 (quiet moves and castling), in
        // generation order. Noisy + quiet together are exactly generate(),
        // and since the search sorts by key with a stable sort, searching
        // the sorted noisy moves and then the quiet ones in generation
        // order is the same order as sorting the full list.
        void generateQuiet(MoveList &list, bool inCheck) const noexcept
        {
            generateMode<GenMode::Quiet>(list, inCheck);
        }

        // Would this pseudo-legal move (from generate()) leave the mover's
        // own king attacked?
        bool isLegal(const chess::Move &move, bool inCheck) const noexcept
        {
            const int from = move.from;
            const int to = move.to;
            const int them = stm_ ^ 1;
            const std::uint64_t fromBit = bit(from);
            const std::uint64_t toBit = bit(to);

            if ((board_[from] & 7) == King)
            {
                // Castling only gets generated when it is safe, but the
                // general test below is cheap and covers it too.
                return !attacked(to, them, (all() ^ fromBit) | toBit, toBit);
            }

            const int king = kingSquare_[stm_];

            if (move.type == chess::MoveType::EnPassant)
            {
                const int captured = stm_ == 0 ? to - 8 : to + 8;
                const std::uint64_t capturedBit = bit(captured);

                return !attacked(
                    king, them, (all() ^ fromBit ^ capturedBit) | toBit,
                    capturedBit);
            }

            if (inCheck)
            {
                return !attacked(king, them, (all() ^ fromBit) | toBit, toBit);
            }

            // Not in check: only a pinned piece can expose the king, and
            // only along the line from the king through its square.
            const int dir = board_detail::T.direction[king][from];

            if (dir < 0)
            {
                return true;
            }

            const std::uint64_t occ = (all() ^ fromBit) | toBit;
            const std::uint64_t blockers =
                board_detail::T.rayMask[king][dir] & occ;

            if (!blockers)
            {
                return true;
            }

            const int nearest = board_detail::DirPositive[dir]
                                    ? std::countr_zero(blockers)
                                    : 63 - std::countl_zero(blockers);

            if (nearest == to)
            {
                return true;
            }

            const std::uint8_t piece = board_[nearest];
            const int type = piece & 7;

            if ((piece >> 3) != them)
            {
                return true;
            }

            return type == Queen || type == (dir < 4 ? Rook : Bishop)
                       ? false
                       : true;
        }

        // True if the side to move has at least one legal move. Stops at
        // the first one found, so it is much cheaper than generating and
        // testing the whole list.
        bool hasLegalMove(bool inCheck) const noexcept
        {
            if (!inCheck && hasUnpinnedMove())
            {
                return true;
            }

            MoveList list;
            std::uint64_t own = occupied_[stm_];

            while (own)
            {
                const int from = std::countr_zero(own);
                own &= own - 1;

                list.count = 0;
                generatePiece<GenMode::All>(from, list, inCheck);

                for (int i = 0; i < list.count; ++i)
                {
                    if (isLegal(list.moves[i], inCheck))
                    {
                        return true;
                    }
                }
            }

            return false;
        }

        // Switch the NNUE accumulator stack on (net != nullptr) or off.
        // Does a full refresh of the current position as the stack root.
        void enableNnue(const nnue::Network *net)
        {
            net_ = net;

            if (!net_)
            {
                return;
            }

            if (!nnueStack_)
            {
                nnueStack_ = std::make_unique<NnueEntry[]>(NnueCapacity);
            }

            nnuePly_ = 0;
            NnueEntry &root = nnueStack_[0];

            for (int p = 0; p < 2; ++p)
            {
                root.key[p] = static_cast<std::uint8_t>(
                    nnue::kingKey(net_->featureSet, p, kingSquare_[p]));
                nnue::refreshPerspective(*net_, p, root.key[p],
                                         pieces_, root.acc.values[p]);
                root.computed[p] = true;
            }
        }

        bool nnueEnabled() const noexcept { return net_ != nullptr; }

        // Accumulator of the current position, brought up to date lazily,
        // separately per perspective: walk back to the last computed ply,
        // then apply each recorded move as one fused parent + added -
        // removed pass. A perspective whose king changed king key was
        // already rebuilt from scratch by make() (marked computed), so a walk
        // never crosses a king key change. Requires enableNnue().
        const nnue::Accumulator &nnueAccumulator() noexcept
        {
            for (int p = 0; p < 2; ++p)
            {
                int i = nnuePly_;

                while (!nnueStack_[i].computed[p])
                {
                    --i;
                }

                for (; i < nnuePly_; ++i)
                {
                    NnueEntry &child = nnueStack_[i + 1];
                    nnue::updatePerspective(
                        *net_, p, child.key[p], nnueStack_[i].acc.values[p],
                        child.acc.values[p], child.added, child.nAdd,
                        child.removed, child.nSub);
                    child.computed[p] = true;
                }
            }

            return nnueStack_[nnuePly_].acc;
        }

        // NNUE evaluation (side to move's view, cp). Requires enableNnue().
        int evaluateNnue() noexcept
        {
            return nnue::evaluate(*net_, nnueAccumulator(), stm_);
        }

        // Full refresh of the current position into acc (for tests).
        void nnueRefresh(const nnue::Network &net,
                         nnue::Accumulator &acc) const noexcept
        {
            nnue::refresh(net, board_, acc);
        }

        Undo make(const chess::Move &move) noexcept
        {
            const int us = stm_;
            const int from = move.from;
            const int to = move.to;
            const std::uint8_t piece = board_[from];
            const int type = piece & 7;

            int capturedSquare = to;

            if (move.type == chess::MoveType::EnPassant)
            {
                capturedSquare = us == 0 ? to - 8 : to + 8;
            }

            const std::uint8_t captured = board_[capturedSquare];

            const Undo undo{captured, castling_,
                            static_cast<std::uint8_t>(enPassant_), halfmove_};

            keyHistory_[historyCount_++] = key_;
            key_ ^= board_detail::Z.castling[castling_];

            if (enPassant_ != chess::NoSquare)
            {
                key_ ^= board_detail::Z.enPassantFile[enPassant_ & 7];
            }

            // Castling rights, exactly as chess::Position::makeMove.
            if (type == King)
            {
                castling_ &= us == 0 ? ~(CastleWK | CastleWQ)
                                     : ~(CastleBK | CastleBQ);
                kingSquare_[us] = static_cast<std::uint8_t>(to);
            }
            else if (type == Rook)
            {
                castling_ &= board_detail::T.rookRightsMask[from];
            }

            if ((captured & 7) == Rook)
            {
                castling_ &= board_detail::T.rookRightsMask[capturedSquare];
            }

            remove(from);

            if (captured)
            {
                remove(capturedSquare);
            }

            switch (move.type)
            {
            case chess::MoveType::Castling:
            {
                put(to, piece);
                const int rookFrom = to > from ? from + 3 : from - 4;
                const int rookTo = to > from ? from + 1 : from - 1;
                const std::uint8_t rook = board_[rookFrom];
                remove(rookFrom);
                put(rookTo, rook);

                if (net_)
                {
                    NnueEntry &e = nnueStack_[++nnuePly_];
                    e.computed[0] = e.computed[1] = false;
                    e.nAdd = 2;
                    e.nSub = 2;
                    e.added[0] = packFeature(piece, to);
                    e.added[1] = packFeature(rook, rookTo);
                    e.removed[0] = packFeature(piece, from);
                    e.removed[1] = packFeature(rook, rookFrom);
                }

                break;
            }

            case chess::MoveType::Promotion:
                put(to, static_cast<std::uint8_t>(
                            static_cast<int>(move.promotion) | us << 3));
                break;

            default:
                put(to, piece);
                break;
            }

            if (net_ && move.type != chess::MoveType::Castling)
            {
                NnueEntry &e = nnueStack_[++nnuePly_];
                e.computed[0] = e.computed[1] = false;
                e.nAdd = 1;
                e.added[0] = packFeature(board_[to], to);
                e.removed[0] = packFeature(piece, from);
                e.nSub = 1;

                if (captured)
                {
                    e.removed[1] = packFeature(captured, capturedSquare);
                    e.nSub = 2;
                }
            }

            if (net_)
            {
                // King buckets: a king move that changes its own king key
                // (new bucket, or crossing the d/e mirror line) changes every
                // feature row of that perspective, so it is rebuilt now with
                // a full refresh (bias + one row per piece). The other
                // perspective is still updated incrementally later.
                NnueEntry &e = nnueStack_[nnuePly_];
                const NnueEntry &parent = nnueStack_[nnuePly_ - 1];
                e.key[0] = parent.key[0];
                e.key[1] = parent.key[1];

                if (type == King)
                {
                    const auto key = static_cast<std::uint8_t>(
                        nnue::kingKey(net_->featureSet, us, kingSquare_[us]));

                    if (key != e.key[us])
                    {
                        e.key[us] = key;
                        nnue::refreshPerspective(*net_, us, key,
                                                 pieces_, e.acc.values[us]);
                        e.computed[us] = true;
                    }
                }
            }

            enPassant_ = chess::NoSquare;

            if (type == Pawn && (to == from + 16 || from == to + 16))
            {
                const int square = (from + to) / 2;

                // Only when an enemy pawn can capture there (see the
                // constructor).
                if (board_detail::T.pawnAttack[us][square] &
                    pieces_[Pawn | (us ^ 1) << 3])
                {
                    enPassant_ = static_cast<chess::Square>(square);
                    key_ ^= board_detail::Z.enPassantFile[square & 7];
                }
            }

            key_ ^= board_detail::Z.castling[castling_] ^
                    board_detail::Z.blackToMove;

            if (type == Pawn || captured)
            {
                halfmove_ = 0;
            }
            else if (halfmove_ < 0xFFFF)
            {
                ++halfmove_;
            }

            stm_ ^= 1;
            mirror_.setSideToMove(stm_ == 0 ? chess::Color::White
                                            : chess::Color::Black);

            return undo;
        }

        void unmake(const chess::Move &move, const Undo &undo) noexcept
        {
            if (net_)
            {
                --nnuePly_;
            }

            stm_ ^= 1;
            mirror_.setSideToMove(stm_ == 0 ? chess::Color::White
                                            : chess::Color::Black);

            const int us = stm_;
            const int from = move.from;
            const int to = move.to;

            switch (move.type)
            {
            case chess::MoveType::Castling:
            {
                const std::uint8_t king = board_[to];
                remove<false>(to);
                put<false>(from, king);
                const int rookFrom = to > from ? from + 3 : from - 4;
                const int rookTo = to > from ? from + 1 : from - 1;
                const std::uint8_t rook = board_[rookTo];
                remove<false>(rookTo);
                put<false>(rookFrom, rook);
                kingSquare_[us] = static_cast<std::uint8_t>(from);
                break;
            }

            case chess::MoveType::Promotion:
                remove<false>(to);
                put<false>(from, static_cast<std::uint8_t>(Pawn | us << 3));
                break;

            default:
            {
                const std::uint8_t piece = board_[to];
                remove<false>(to);
                put<false>(from, piece);

                if ((piece & 7) == King)
                {
                    kingSquare_[us] = static_cast<std::uint8_t>(from);
                }

                break;
            }
            }

            if (undo.captured)
            {
                const int capturedSquare =
                    move.type == chess::MoveType::EnPassant
                        ? (us == 0 ? to - 8 : to + 8)
                        : to;
                put<false>(capturedSquare, undo.captured);
            }

            castling_ = undo.castling;
            enPassant_ = undo.enPassant;
            halfmove_ = undo.halfmove;
            key_ = keyHistory_[--historyCount_];
        }

        // Ordering key of chess::MoveGenerator-style move ordering:
        // captures by most valuable victim then least valuable attacker,
        // then promotions, then quiet moves. Same values as the original
        // orderingKey() in basic_search.cpp.
        static constexpr int OrderValue[7] = {0, 100, 320, 330, 500, 900, 0};

    private:
        // Quick part of hasLegalMove() when not in check: a piece that does
        // not share a line with its own king can not be pinned, so any
        // ordinary move it has (en passant aside) is legal. Only looks at
        // whether such a move exists, without building a move list.
        bool hasUnpinnedMove() const noexcept
        {
            const auto &t = board_detail::T;
            const int us = stm_;
            const int king = kingSquare_[us];
            const std::uint64_t own = occupied_[us];
            const std::uint64_t enemyKing = pieces_[King | (us ^ 1) << 3];
            // Squares a piece may move to: empty or an enemy non-king.
            const std::uint64_t targets = ~own & ~enemyKing;
            const std::uint64_t empty = ~(own | occupied_[us ^ 1]);

            std::uint64_t candidates =
                own & ~(t.orthogonalMask[king] | t.diagonalMask[king]) &
                ~bit(king);

            while (candidates)
            {
                const int from = std::countr_zero(candidates);
                candidates &= candidates - 1;

                switch (board_[from] & 7)
                {
                case Pawn:
                {
                    const int rank = from >> 3;

                    if (rank == (us == 0 ? 7 : 0))
                    {
                        break; // Pawn on its last rank: no moves.
                    }

                    const int one = us == 0 ? from + 8 : from - 8;

                    if ((empty >> one) & 1 ||
                        (t.pawnAttack[us][from] & occupied_[us ^ 1] &
                         ~enemyKing))
                    {
                        return true;
                    }

                    break;
                }

                case Knight:
                    if (t.knightMask[from] & targets)
                    {
                        return true;
                    }

                    break;

                case Bishop:
                case Rook:
                case Queen:
                {
                    const int type = board_[from] & 7;
                    const int first = type == Bishop ? 4 : 0;
                    const int last = type == Rook ? 4 : 8;

                    for (int d = first; d < last; ++d)
                    {
                        if (t.rayLength[from][d] &&
                            (targets >> t.ray[from][d][0]) & 1)
                        {
                            return true;
                        }
                    }

                    break;
                }

                default:
                    break;
                }
            }

            return false;
        }

        template <GenMode Mode>
        void generateMode(MoveList &list, bool inCheck) const noexcept
        {
            std::uint64_t own = occupied_[stm_];

            while (own)
            {
                const int from = std::countr_zero(own);
                own &= own - 1;
                generatePiece<Mode>(from, list, inCheck);
            }
        }

        std::uint64_t computeKey() const noexcept
        {
            std::uint64_t key = board_detail::Z.castling[castling_];

            for (int sq = 0; sq < 64; ++sq)
            {
                if (board_[sq])
                {
                    key ^= board_detail::Z.piece[board_[sq]][sq];
                }
            }

            if (enPassant_ != chess::NoSquare)
            {
                key ^= board_detail::Z.enPassantFile[enPassant_ & 7];
            }

            if (stm_ == 1)
            {
                key ^= board_detail::Z.blackToMove;
            }

            return key;
        }

        static constexpr std::uint64_t bit(int sq) noexcept
        {
            return std::uint64_t{1} << sq;
        }

        static std::uint8_t codeOf(chess::Piece piece) noexcept
        {
            return static_cast<std::uint8_t>(
                static_cast<int>(piece.type) |
                (piece.color == chess::Color::White ? 0 : 8));
        }

        static chess::Piece pieceOf(std::uint8_t code) noexcept
        {
            return {static_cast<chess::PieceType>(code & 7),
                    (code & 8) ? chess::Color::Black : chess::Color::White};
        }

        std::uint64_t all() const noexcept
        {
            return occupied_[0] | occupied_[1];
        }

        template <bool UpdateKey = true>
        void put(int sq, std::uint8_t code) noexcept
        {
            if constexpr (UpdateKey)
            {
                key_ ^= board_detail::Z.piece[code][sq];
            }

            board_[sq] = code;
            psq_ += board_detail::Psq.value[code][sq];
            pieces_[code] |= bit(sq);
            occupied_[code >> 3] |= bit(sq);
            mirror_.setPiece(static_cast<chess::Square>(sq), pieceOf(code));

            if ((code & 7) == King)
            {
                kingSquare_[code >> 3] = static_cast<std::uint8_t>(sq);
            }
        }

        template <bool UpdateKey = true>
        void remove(int sq) noexcept
        {
            const std::uint8_t code = board_[sq];

            if constexpr (UpdateKey)
            {
                key_ ^= board_detail::Z.piece[code][sq];
            }

            board_[sq] = Empty;
            psq_ -= board_detail::Psq.value[code][sq];
            pieces_[code] &= ~bit(sq);
            occupied_[code >> 3] &= ~bit(sq);
            mirror_.setPiece(static_cast<chess::Square>(sq), chess::Piece{});
        }

        // Is sq attacked by colour `by`, with the given occupancy and with
        // the pieces on `removed` ignored (captured in a hypothetical move)?
        bool attacked(int sq, int by, std::uint64_t occ,
                      std::uint64_t removed) const noexcept
        {
            const std::uint64_t *p = pieces_ + (by << 3);
            const std::uint64_t keep = ~removed;
            const auto &t = board_detail::T;

            if (t.pawnAttack[by ^ 1][sq] & p[Pawn] & keep)
            {
                return true;
            }

            if (t.knightMask[sq] & p[Knight] & keep)
            {
                return true;
            }

            if (t.kingMask[sq] & p[King] & keep)
            {
                return true;
            }

            const std::uint64_t orthogonal = (p[Rook] | p[Queen]) & keep;

            if (t.orthogonalMask[sq] & orthogonal)
            {
                for (int d = 0; d < 4; ++d)
                {
                    if (rayHits(sq, d, occ, orthogonal))
                    {
                        return true;
                    }
                }
            }

            const std::uint64_t diagonal = (p[Bishop] | p[Queen]) & keep;

            if (t.diagonalMask[sq] & diagonal)
            {
                for (int d = 4; d < 8; ++d)
                {
                    if (rayHits(sq, d, occ, diagonal))
                    {
                        return true;
                    }
                }
            }

            return false;
        }

        // Is the nearest occupied square from sq along d one of `sliders`?
        static bool rayHits(int sq, int d, std::uint64_t occ,
                            std::uint64_t sliders) noexcept
        {
            const std::uint64_t ray = board_detail::T.rayMask[sq][d];

            if (!(ray & sliders))
            {
                return false;
            }

            const std::uint64_t blockers = ray & occ;
            const int nearest = board_detail::DirPositive[d]
                                    ? std::countr_zero(blockers)
                                    : 63 - std::countl_zero(blockers);

            return (sliders >> nearest) & 1;
        }

        void add(MoveList &list, int from, int to, chess::MoveType type,
                 chess::PieceType promotion, int key) const noexcept
        {
            list.moves[list.count] = {static_cast<chess::Square>(from),
                                      static_cast<chess::Square>(to), type,
                                      promotion};
            list.keys[list.count] = key;
            ++list.count;
        }

        void addQuiet(MoveList &list, int from, int to) const noexcept
        {
            add(list, from, to, chess::MoveType::Normal,
                chess::PieceType::None, 0);
        }

        // Capture by a non-pawn piece (most valuable victim first, then
        // least valuable attacker).
        void addCapture(MoveList &list, int from, int to,
                        int attackerType) const noexcept
        {
            add(list, from, to, chess::MoveType::Normal,
                chess::PieceType::None,
                10 * OrderValue[board_[to] & 7] - attackerType);
        }

        void addPawn(MoveList &list, int from, int to,
                     bool promotion) const noexcept
        {
            const std::uint8_t victim = board_[to];
            const int base = victim ? 10 * OrderValue[victim & 7] - Pawn : 0;

            if (promotion)
            {
                add(list, from, to, chess::MoveType::Promotion,
                    chess::PieceType::Queen, base + OrderValue[Queen]);
                add(list, from, to, chess::MoveType::Promotion,
                    chess::PieceType::Rook, base + OrderValue[Rook]);
                add(list, from, to, chess::MoveType::Promotion,
                    chess::PieceType::Bishop, base + OrderValue[Bishop]);
                add(list, from, to, chess::MoveType::Promotion,
                    chess::PieceType::Knight, base + OrderValue[Knight]);
            }
            else
            {
                add(list, from, to, chess::MoveType::Normal,
                    chess::PieceType::None, base);
            }
        }

        // Can the side to move capture what stands on sq (an enemy piece
        // that is not the king)?
        bool capturable(std::uint8_t code) const noexcept
        {
            return code && (code >> 3) != stm_ && (code & 7) != King;
        }

        // All / Noisy / Quiet moves of the piece on from, in
        // chess::MoveGenerator order. Noisy = captures, en passant and
        // promotions (ordering key > 0); Quiet = everything else (key 0).
        template <GenMode Mode>
        void generatePiece(int from, MoveList &list,
                           bool inCheck) const noexcept
        {
            constexpr bool noisy = Mode != GenMode::Quiet;
            constexpr bool quiet = Mode != GenMode::Noisy;

            const auto &t = board_detail::T;
            const int type = board_[from] & 7;

            switch (type)
            {
            case Pawn:
            {
                const int us = stm_;
                const int file = from & 7;
                const int rank = from >> 3;
                const int step = us == 0 ? 8 : -8;
                const int nextRank = rank + (us == 0 ? 1 : -1);
                const bool promotion = nextRank == (us == 0 ? 7 : 0);

                // nextRank is always on the board for a pawn that is not on
                // its last rank; chess::MoveGenerator checks it anyway.
                if (nextRank < 0 || nextRank > 7)
                {
                    break;
                }

                const int one = from + step;

                if (!board_[one])
                {
                    if (promotion ? noisy : quiet)
                    {
                        addPawn(list, from, one, promotion);
                    }

                    if (quiet && rank == (us == 0 ? 1 : 6) &&
                        !board_[one + step])
                    {
                        addQuiet(list, from, one + step);
                    }
                }

                if constexpr (noisy)
                {
                    for (int df : {-1, 1})
                    {
                        const int targetFile = file + df;

                        if (targetFile < 0 || targetFile > 7)
                        {
                            continue;
                        }

                        const int target = one + df;

                        if (capturable(board_[target]))
                        {
                            addPawn(list, from, target, promotion);
                        }

                        if (target == enPassant_)
                        {
                            add(list, from, target,
                                chess::MoveType::EnPassant,
                                chess::PieceType::None,
                                10 * OrderValue[Pawn] - Pawn);
                        }
                    }
                }

                break;
            }

            case Knight:
                jump<Mode>(list, from, t.knight[from], t.knightCount[from],
                           Knight);
                break;

            case Bishop:
                slide<Mode>(list, from, 4, 8, Bishop);
                break;

            case Rook:
                slide<Mode>(list, from, 0, 4, Rook);
                break;

            case Queen:
                slide<Mode>(list, from, 0, 8, Queen);
                break;

            case King:
                jump<Mode>(list, from, t.king[from], t.kingCount[from], King);

                if (quiet && !inCheck)
                {
                    castle(list, from);
                }

                break;

            default:
                break;
            }
        }

        template <GenMode Mode>
        void jump(MoveList &list, int from, const std::uint8_t *targets,
                  int n, int type) const noexcept
        {
            for (int i = 0; i < n; ++i)
            {
                const int to = targets[i];
                const std::uint8_t target = board_[to];

                if (!target)
                {
                    if constexpr (Mode != GenMode::Noisy)
                    {
                        addQuiet(list, from, to);
                    }
                }
                else if constexpr (Mode != GenMode::Quiet)
                {
                    if (capturable(target))
                    {
                        addCapture(list, from, to, type);
                    }
                }
            }
        }

        template <GenMode Mode>
        void slide(MoveList &list, int from, int firstDir, int lastDir,
                   int type) const noexcept
        {
            const auto &t = board_detail::T;

            for (int d = firstDir; d < lastDir; ++d)
            {
                const std::uint8_t *ray = t.ray[from][d];
                const int n = t.rayLength[from][d];

                for (int i = 0; i < n; ++i)
                {
                    const int to = ray[i];
                    const std::uint8_t target = board_[to];

                    if (!target)
                    {
                        if constexpr (Mode != GenMode::Noisy)
                        {
                            addQuiet(list, from, to);
                        }

                        continue;
                    }

                    if constexpr (Mode != GenMode::Quiet)
                    {
                        if (capturable(target))
                        {
                            addCapture(list, from, to, type);
                        }
                    }

                    break;
                }
            }
        }

        // Castling, same conditions as chess::MoveGenerator: king on its
        // home square, right still held, own rook in the corner, empty
        // squares between, not in check (checked by the caller) and the
        // squares the king crosses and lands on not attacked.
        void castle(MoveList &list, int from) const noexcept
        {
            const int us = stm_;
            const int home = us == 0 ? 4 : 60;

            if (from != home)
            {
                return;
            }

            const int them = us ^ 1;
            const std::uint8_t rook = static_cast<std::uint8_t>(Rook | us << 3);
            const std::uint64_t occ = all();

            if ((castling_ & (us == 0 ? CastleWK : CastleBK)) &&
                board_[from + 3] == rook && !board_[from + 1] &&
                !board_[from + 2])
            {
                // The crossed square is tested with the king already on it
                // (as chess::MoveGenerator does); the result is the same.
                const std::uint64_t transit =
                    (occ ^ bit(from)) | bit(from + 1);

                if (!attacked(from + 1, them, transit, 0) &&
                    !attacked(from + 2, them, occ, 0))
                {
                    add(list, from, from + 2, chess::MoveType::Castling,
                        chess::PieceType::None, 0);
                }
            }

            if ((castling_ & (us == 0 ? CastleWQ : CastleBQ)) &&
                board_[from - 4] == rook && !board_[from - 1] &&
                !board_[from - 2] && !board_[from - 3])
            {
                const std::uint64_t transit =
                    (occ ^ bit(from)) | bit(from - 1);

                if (!attacked(from - 1, them, transit, 0) &&
                    !attacked(from - 2, them, occ, 0))
                {
                    add(list, from, from - 2, chess::MoveType::Castling,
                        chess::PieceType::None, 0);
                }
            }
        }

        std::uint8_t board_[64]{};
        std::uint64_t pieces_[16]{};
        std::uint64_t occupied_[2]{};
        std::uint8_t kingSquare_[2]{};
        std::uint8_t stm_{0};
        std::uint8_t castling_{0};
        int enPassant_{chess::NoSquare};
        std::uint16_t halfmove_{0};
        int psq_{0}; // Piece-square evaluation, White's view.

        // Keys of the earlier positions (game history, then the search
        // path); make() pushes, unmake() pops.
        static constexpr int MaxGameHistory = 1024;
        static constexpr int MaxSearchPly = 1024;
        std::uint64_t key_{0};
        int historyCount_{0};
        std::uint64_t keyHistory_[MaxGameHistory + MaxSearchPly];

        chess::Position mirror_;

        // NNUE accumulator stack (allocated by enableNnue()). Entry 0 is the
        // root; entry p holds the rows changed by the move into ply p.
        struct NnueEntry
        {
            nnue::Accumulator acc;
            std::uint16_t added[2];
            std::uint16_t removed[2];
            std::uint8_t nAdd;
            std::uint8_t nSub;
            std::uint8_t key[2];  // king key per perspective at this ply
            bool computed[2];     // per perspective
        };

        static constexpr int NnueCapacity = MaxSearchPly + 1;

        static constexpr std::uint16_t packFeature(std::uint8_t code,
                                                   int square) noexcept
        {
            return static_cast<std::uint16_t>(code << 8 | square);
        }

        const nnue::Network *net_{nullptr};
        std::unique_ptr<NnueEntry[]> nnueStack_;
        int nnuePly_{0};
    };

} // namespace search
