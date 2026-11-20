#include "chess/move_generator.hpp"

#include <utility>
#include <array>
#include <span>
#include <stdexcept>

namespace chess
{

    namespace
    {

        constexpr std::array<std::pair<int, int>, 8> knightOffsets{{{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}}};

        constexpr std::array<std::pair<int, int>, 8> kingOffsets{{{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}}};

        constexpr std::array<std::pair<int, int>, 4> bishopDirections{{{1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};

        constexpr std::array<std::pair<int, int>, 4> rookDirections{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}}};

        constexpr std::array<std::pair<int, int>, 8> queenDirections{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};

        bool insideBoard(int file, int rank)
        {
            return file >= 0 && file < 8 &&
                   rank >= 0 && rank < 8;
        }

        void addPawnMove(
            std::vector<Move> &moves,
            Square from,
            Square to,
            bool promotion)
        {
            if (promotion)
            {
                moves.push_back({from, to, MoveType::Promotion, PieceType::Queen});
                moves.push_back({from, to, MoveType::Promotion, PieceType::Rook});
                moves.push_back({from, to, MoveType::Promotion, PieceType::Bishop});
                moves.push_back({from, to, MoveType::Promotion, PieceType::Knight});
            }
            else
            {
                moves.push_back({from, to, MoveType::Normal, PieceType::None});
            }
        }

        void generatePawnMoves(
            const Position &position,
            Square from,
            std::vector<Move> &moves)
        {
            const Piece pawn = position.pieceAt(from);
            const Color color = pawn.color;

            const int direction = color == Color::White ? 1 : -1;
            const int startingRank = color == Color::White ? 1 : 6;
            const int promotionRank = color == Color::White ? 7 : 0;

            const int file = fileOf(from);
            const int rank = rankOf(from);

            const int nextRank = rank + direction;

            // Forward movement.
            if (insideBoard(file, nextRank))
            {
                const Square oneStep = makeSquare(file, nextRank);

                if (position.pieceAt(oneStep).isEmpty())
                {
                    addPawnMove(
                        moves,
                        from,
                        oneStep,
                        nextRank == promotionRank);

                    // Initial two-square pawn movement.
                    const int doubleRank = rank + 2 * direction;

                    if (rank == startingRank)
                    {
                        const Square twoSteps = makeSquare(file, doubleRank);

                        if (position.pieceAt(twoSteps).isEmpty())
                        {
                            moves.push_back({from,
                                             twoSteps,
                                             MoveType::Normal,
                                             PieceType::None});
                        }
                    }
                }
            }

            // Captures and en passant.
            for (int fileOffset : {-1, 1})
            {
                const int targetFile = file + fileOffset;

                if (!insideBoard(targetFile, nextRank))
                {
                    continue;
                }

                const Square target = makeSquare(targetFile, nextRank);
                const Piece targetPiece = position.pieceAt(target);

                if (!targetPiece.isEmpty() &&
                    targetPiece.color != color &&
                    targetPiece.type != PieceType::King)
                {
                    addPawnMove(
                        moves,
                        from,
                        target,
                        nextRank == promotionRank);
                }

                if (target == position.enPassantSquare())
                {
                    moves.push_back({from,
                                     target,
                                     MoveType::EnPassant,
                                     PieceType::None});
                }
            }
        }

        void generateKnightMoves(
            const Position &position,
            Square from,
            std::vector<Move> &moves)
        {
            const Piece knight = position.pieceAt(from);

            const int file = fileOf(from);
            const int rank = rankOf(from);

            for (const auto &[df, dr] : knightOffsets)
            {
                const int targetFile = file + df;
                const int targetRank = rank + dr;

                if (!insideBoard(targetFile, targetRank))
                {
                    continue;
                }

                const Square target = makeSquare(targetFile, targetRank);
                const Piece targetPiece = position.pieceAt(target);

                if (targetPiece.isEmpty() ||
                    (targetPiece.color != knight.color &&
                     targetPiece.type != PieceType::King))
                {
                    moves.push_back({from, target});
                }
            }
        }

        void generateSlidingMoves(
            const Position &position,
            Square from,
            std::vector<Move> &moves,
            std::span<const std::pair<int, int>> directions)
        {
            const Piece piece = position.pieceAt(from);

            const int file = fileOf(from);
            const int rank = rankOf(from);

            for (const auto &[df, dr] : directions)
            {
                int targetFile = file + df;
                int targetRank = rank + dr;

                while (insideBoard(targetFile, targetRank))
                {
                    const Square target = makeSquare(targetFile, targetRank);
                    const Piece targetPiece = position.pieceAt(target);

                    if (targetPiece.isEmpty())
                    {
                        moves.push_back({from, target});
                    }
                    else
                    {
                        if (targetPiece.color != piece.color &&
                            targetPiece.type != PieceType::King)
                        {
                            moves.push_back({from, target});
                        }

                        break;
                    }

                    targetFile += df;
                    targetRank += dr;
                }
            }
        }

        void generateKingMoves(
            const Position &position,
            Square from,
            std::vector<Move> &moves)
        {
            const Piece king = position.pieceAt(from);

            const int file = fileOf(from);
            const int rank = rankOf(from);

            for (const auto &[df, dr] : kingOffsets)
            {
                const int targetFile = file + df;
                const int targetRank = rank + dr;

                if (!insideBoard(targetFile, targetRank))
                {
                    continue;
                }

                const Square target = makeSquare(targetFile, targetRank);
                const Piece targetPiece = position.pieceAt(target);

                if (targetPiece.isEmpty() ||
                    (targetPiece.color != king.color &&
                     targetPiece.type != PieceType::King))
                {
                    moves.push_back({from, target});
                }
            }

            // Castling is handled separately because it has extra conditions.
            if (MoveGenerator::isKingInCheck(position, king.color))
            {
                return;
            }

            const int homeRank = king.color == Color::White ? 0 : 7;

            if (from != makeSquare(4, homeRank))
            {
                return;
            }

            const CastlingRights rights = position.castlingRights();
            const bool kingSide = king.color == Color::White
                                      ? rights.whiteKingSide
                                      : rights.blackKingSide;

            const bool queenSide = king.color == Color::White
                                       ? rights.whiteQueenSide
                                       : rights.blackQueenSide;

            // King-side castling.
            if (kingSide)
            {
                const Square rookSquare = makeSquare(7, homeRank);
                const Square fSquare = makeSquare(5, homeRank);
                const Square gSquare = makeSquare(6, homeRank);

                const Piece rook = position.pieceAt(rookSquare);

                if (rook.type == PieceType::Rook &&
                    rook.color == king.color &&
                    position.pieceAt(fSquare).isEmpty() &&
                    position.pieceAt(gSquare).isEmpty())
                {
                    Position transitPosition = position;
                    transitPosition.setPiece(from, {});
                    transitPosition.setPiece(fSquare, king);

                    if (!MoveGenerator::isSquareAttacked(
                            transitPosition, fSquare, opposite(king.color)) &&
                        !MoveGenerator::isSquareAttacked(
                            position, gSquare, opposite(king.color)))
                    {
                        moves.push_back({from,
                                         gSquare,
                                         MoveType::Castling,
                                         PieceType::None});
                    }
                }
            }

            // Queen-side castling.
            if (queenSide)
            {
                const Square rookSquare = makeSquare(0, homeRank);
                const Square dSquare = makeSquare(3, homeRank);
                const Square cSquare = makeSquare(2, homeRank);
                const Square bSquare = makeSquare(1, homeRank);

                const Piece rook = position.pieceAt(rookSquare);

                if (rook.type == PieceType::Rook &&
                    rook.color == king.color &&
                    position.pieceAt(dSquare).isEmpty() &&
                    position.pieceAt(cSquare).isEmpty() &&
                    position.pieceAt(bSquare).isEmpty())
                {
                    Position transitPosition = position;
                    transitPosition.setPiece(from, {});
                    transitPosition.setPiece(dSquare, king);

                    if (!MoveGenerator::isSquareAttacked(
                            transitPosition, dSquare, opposite(king.color)) &&
                        !MoveGenerator::isSquareAttacked(
                            position, cSquare, opposite(king.color)))
                    {
                        moves.push_back({from,
                                         cSquare,
                                         MoveType::Castling,
                                         PieceType::None});
                    }
                }
            }
        }

    }

    bool MoveGenerator::isSquareAttacked(
        const Position &position,
        Square square,
        Color attacker)
    {
        if (!isValidSquare(square))
        {
            return false;
        }

        const int file = fileOf(square);
        const int rank = rankOf(square);

        // Pawn attacks.
        const int pawnSourceRank =
            rank + (attacker == Color::White ? -1 : 1);

        for (int fileOffset : {-1, 1})
        {
            const int sourceFile = file + fileOffset;

            if (insideBoard(sourceFile, pawnSourceRank))
            {
                const Piece piece = position.pieceAt(
                    makeSquare(sourceFile, pawnSourceRank));

                if (piece.type == PieceType::Pawn &&
                    piece.color == attacker)
                {
                    return true;
                }
            }
        }

        // Knight attacks.
        for (const auto &[df, dr] : knightOffsets)
        {
            const int sourceFile = file + df;
            const int sourceRank = rank + dr;

            if (insideBoard(sourceFile, sourceRank))
            {
                const Piece piece = position.pieceAt(
                    makeSquare(sourceFile, sourceRank));

                if (piece.type == PieceType::Knight &&
                    piece.color == attacker)
                {
                    return true;
                }
            }
        }

        // King attacks.
        for (const auto &[df, dr] : kingOffsets)
        {
            const int sourceFile = file + df;
            const int sourceRank = rank + dr;

            if (insideBoard(sourceFile, sourceRank))
            {
                const Piece piece = position.pieceAt(
                    makeSquare(sourceFile, sourceRank));

                if (piece.type == PieceType::King &&
                    piece.color == attacker)
                {
                    return true;
                }
            }
        }

        // Sliding attacks: rook, bishop, and queen.
        constexpr std::array<std::pair<int, int>, 8> directions{{{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}}};

        for (const auto &[df, dr] : directions)
        {
            int sourceFile = file + df;
            int sourceRank = rank + dr;

            while (insideBoard(sourceFile, sourceRank))
            {
                const Piece piece = position.pieceAt(
                    makeSquare(sourceFile, sourceRank));

                if (!piece.isEmpty())
                {
                    if (piece.color == attacker)
                    {
                        const bool diagonal = df != 0 && dr != 0;

                        if (piece.type == PieceType::Queen ||
                            (!diagonal && piece.type == PieceType::Rook) ||
                            (diagonal && piece.type == PieceType::Bishop))
                        {
                            return true;
                        }
                    }

                    break;
                }

                sourceFile += df;
                sourceRank += dr;
            }
        }

        return false;
    }

    bool MoveGenerator::isKingInCheck(
        const Position &position,
        Color color)
    {
        Square kingSquare = NoSquare;

        for (Square square = 0; square < 64; ++square)
        {
            const Piece piece = position.pieceAt(square);

            if (piece.type == PieceType::King &&
                piece.color == color)
            {
                kingSquare = square;
                break;
            }
        }

        if (kingSquare == NoSquare)
        {
            throw std::logic_error("Position does not contain the specified king");
        }

        return isSquareAttacked(
            position,
            kingSquare,
            opposite(color));
    }

    std::vector<Move> MoveGenerator::generatePseudoLegalMoves(
        const Position &position)
    {
        std::vector<Move> moves;

        const Color side = position.sideToMove();

        // Typical positions have 30-40 moves; avoid repeated reallocation.
        moves.reserve(64);

        for (Square from = 0; from < 64; ++from)
        {
            const Piece piece = position.pieceAt(from);

            if (piece.isEmpty() || piece.color != side)
            {
                continue;
            }

            switch (piece.type)
            {
            case PieceType::Pawn:
                generatePawnMoves(position, from, moves);
                break;

            case PieceType::Knight:
                generateKnightMoves(position, from, moves);
                break;

            case PieceType::Bishop:
                generateSlidingMoves(
                    position, from, moves, bishopDirections);
                break;

            case PieceType::Rook:
                generateSlidingMoves(
                    position, from, moves, rookDirections);
                break;

            case PieceType::Queen:
                generateSlidingMoves(
                    position, from, moves, queenDirections);
                break;

            case PieceType::King:
                generateKingMoves(position, from, moves);
                break;

            case PieceType::None:
                break;
            }
        }

        return moves;
    }

    std::vector<Move> MoveGenerator::generateLegalMoves(
        const Position &position)
    {
        std::vector<Move> legalMoves;
        legalMoves.reserve(64);

        const Color mover = position.sideToMove();
        const std::vector<Move> pseudoLegalMoves =
            generatePseudoLegalMoves(position);

        for (const Move &move : pseudoLegalMoves)
        {
            Position nextPosition = position;
            nextPosition.makeMove(move);

            if (!isKingInCheck(nextPosition, mover))
            {
                legalMoves.push_back(move);
            }
        }

        return legalMoves;
    }

}