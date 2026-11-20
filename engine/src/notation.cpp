#include "chess/notation.hpp"

#include "chess/move_generator.hpp"

#include <cctype>
#include <string>
#include <vector>

namespace chess
{

    namespace
    {

        char fileChar(Square square)
        {
            return static_cast<char>('a' + fileOf(square));
        }

        char rankChar(Square square)
        {
            return static_cast<char>('1' + rankOf(square));
        }

        char pieceLetter(PieceType type)
        {
            switch (type)
            {
            case PieceType::Knight:
                return 'N';
            case PieceType::Bishop:
                return 'B';
            case PieceType::Rook:
                return 'R';
            case PieceType::Queen:
                return 'Q';
            case PieceType::King:
                return 'K';
            default:
                return '\0';
            }
        }

        char promotionLetter(PieceType type)
        {
            switch (type)
            {
            case PieceType::Knight:
                return 'N';
            case PieceType::Bishop:
                return 'B';
            case PieceType::Rook:
                return 'R';
            case PieceType::Queen:
                return 'Q';
            default:
                return '\0';
            }
        }

        std::string_view trim(std::string_view text)
        {
            while (!text.empty() &&
                   std::isspace(static_cast<unsigned char>(text.front())))
            {
                text.remove_prefix(1);
            }

            while (!text.empty() &&
                   std::isspace(static_cast<unsigned char>(text.back())))
            {
                text.remove_suffix(1);
            }

            return text;
        }

    } // namespace

    std::string squareToString(Square square)
    {
        if (!isValidSquare(square))
        {
            return "??";
        }

        std::string result;
        result += fileChar(square);
        result += rankChar(square);
        return result;
    }

    std::optional<Square> parseSquare(std::string_view text)
    {
        if (text.size() != 2)
        {
            return std::nullopt;
        }

        const char file = static_cast<char>(
            std::tolower(static_cast<unsigned char>(text[0])));
        const char rank = text[1];

        if (file < 'a' || file > 'h' || rank < '1' || rank > '8')
        {
            return std::nullopt;
        }

        return makeSquare(
            static_cast<std::uint8_t>(file - 'a'),
            static_cast<std::uint8_t>(rank - '1'));
    }

    std::string moveToUci(const Move &move)
    {
        std::string result = squareToString(move.from);
        result += squareToString(move.to);

        if (move.type == MoveType::Promotion)
        {
            const char letter = promotionLetter(move.promotion);

            if (letter != '\0')
            {
                result += static_cast<char>(
                    std::tolower(static_cast<unsigned char>(letter)));
            }
        }

        return result;
    }

    std::optional<Move> parseUciMove(
        const Position &position,
        std::string_view text)
    {
        text = trim(text);

        if (text.size() < 4 || text.size() > 5)
        {
            return std::nullopt;
        }

        const std::optional<Square> from = parseSquare(text.substr(0, 2));
        const std::optional<Square> to = parseSquare(text.substr(2, 2));

        if (!from || !to)
        {
            return std::nullopt;
        }

        PieceType promotion = PieceType::None;

        if (text.size() == 5)
        {
            switch (static_cast<char>(
                std::tolower(static_cast<unsigned char>(text[4]))))
            {
            case 'q':
                promotion = PieceType::Queen;
                break;
            case 'r':
                promotion = PieceType::Rook;
                break;
            case 'b':
                promotion = PieceType::Bishop;
                break;
            case 'n':
                promotion = PieceType::Knight;
                break;
            default:
                return std::nullopt;
            }
        }

        const std::vector<Move> legalMoves =
            MoveGenerator::generateLegalMoves(position);

        for (const Move &move : legalMoves)
        {
            if (move.from != *from || move.to != *to)
            {
                continue;
            }

            if (move.type == MoveType::Promotion)
            {
                if (move.promotion == promotion)
                {
                    return move;
                }
            }
            else if (promotion == PieceType::None)
            {
                return move;
            }
        }

        return std::nullopt;
    }

    std::string moveToSan(const Position &position, const Move &move)
    {
        const Piece movingPiece = position.pieceAt(move.from);

        if (movingPiece.isEmpty())
        {
            return moveToUci(move);
        }

        std::string san;

        if (move.type == MoveType::Castling)
        {
            san = fileOf(move.to) == 6 ? "O-O" : "O-O-O";
        }
        else
        {
            const bool capture =
                !position.pieceAt(move.to).isEmpty() ||
                move.type == MoveType::EnPassant;

            if (movingPiece.type == PieceType::Pawn)
            {
                if (capture)
                {
                    san += fileChar(move.from);
                    san += 'x';
                }

                san += squareToString(move.to);

                if (move.type == MoveType::Promotion)
                {
                    san += '=';
                    san += promotionLetter(move.promotion);
                }
            }
            else
            {
                san += pieceLetter(movingPiece.type);

                // Disambiguate between two identical pieces that can reach
                // the same destination.
                bool sameFile = false;
                bool sameRank = false;
                bool ambiguous = false;

                const std::vector<Move> legalMoves =
                    MoveGenerator::generateLegalMoves(position);

                for (const Move &candidate : legalMoves)
                {
                    if (candidate.from == move.from ||
                        candidate.to != move.to)
                    {
                        continue;
                    }

                    const Piece candidatePiece =
                        position.pieceAt(candidate.from);

                    if (candidatePiece.type != movingPiece.type)
                    {
                        continue;
                    }

                    ambiguous = true;
                    sameFile = sameFile ||
                               fileOf(candidate.from) == fileOf(move.from);
                    sameRank = sameRank ||
                               rankOf(candidate.from) == rankOf(move.from);
                }

                if (ambiguous)
                {
                    if (!sameFile)
                    {
                        san += fileChar(move.from);
                    }
                    else if (!sameRank)
                    {
                        san += rankChar(move.from);
                    }
                    else
                    {
                        san += fileChar(move.from);
                        san += rankChar(move.from);
                    }
                }

                if (capture)
                {
                    san += 'x';
                }

                san += squareToString(move.to);
            }
        }

        Position nextPosition = position;
        nextPosition.makeMove(move);

        if (MoveGenerator::isKingInCheck(
                nextPosition,
                opposite(position.sideToMove())))
        {
            const std::vector<Move> replies =
                MoveGenerator::generateLegalMoves(nextPosition);

            san += replies.empty() ? '#' : '+';
        }

        return san;
    }

    std::string moveToLongAlgebraic(
        const Position &position,
        const Move &move)
    {
        (void)position;

        std::string result = squareToString(move.from);
        result += '-';
        result += squareToString(move.to);

        if (move.type == MoveType::Promotion)
        {
            result += '=';
            result += promotionLetter(move.promotion);
        }

        return result;
    }

} // namespace chess
