#include "chess/position.hpp"

#include <charconv>
#include <cctype>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace chess
{

    namespace
    {

        Piece pieceFromChar(char c)
        {
            Color color = std::isupper(static_cast<unsigned char>(c))
                              ? Color::White
                              : Color::Black;

            switch (static_cast<char>(std::tolower(static_cast<unsigned char>(c))))
            {
            case 'p':
                return {PieceType::Pawn, color};
            case 'n':
                return {PieceType::Knight, color};
            case 'b':
                return {PieceType::Bishop, color};
            case 'r':
                return {PieceType::Rook, color};
            case 'q':
                return {PieceType::Queen, color};
            case 'k':
                return {PieceType::King, color};
            default:
                throw std::invalid_argument("Invalid FEN piece");
            }
        }

        char charFromPiece(Piece piece)
        {
            constexpr char symbols[] = ".PNBRQK";

            char c = symbols[static_cast<int>(piece.type)];

            if (piece.color == Color::Black)
            {
                c = static_cast<char>(
                    std::tolower(static_cast<unsigned char>(c)));
            }

            return c;
        }

        std::uint16_t parseCounter(const std::string &text)
        {
            unsigned int value{};

            auto [ptr, error] = std::from_chars(
                text.data(),
                text.data() + text.size(),
                value);

            if (error != std::errc{} ||
                ptr != text.data() + text.size() ||
                value > 65535)
            {
                throw std::invalid_argument("Invalid FEN counter");
            }

            return static_cast<std::uint16_t>(value);
        }

    }

    Position Position::fromFEN(const std::string &fen)
    {
        std::istringstream stream(fen);

        std::string board;
        std::string turn;
        std::string castling;
        std::string ep;
        std::string halfmove;
        std::string fullmove;
        std::string extra;

        if (!(stream >> board >> turn >> castling >> ep >> halfmove >> fullmove) || (stream >> extra))
        {
            throw std::invalid_argument("FEN must contain six fields");
        }

        Position position;

        int rank = 7;
        int file = 0;
        int whiteKings = 0;
        int blackKings = 0;

        for (char c : board)
        {
            if (c == '/')
            {
                if (file != 8 || rank == 0)
                {
                    throw std::invalid_argument("Invalid FEN board");
                }

                --rank;
                file = 0;
            }
            else if (c >= '1' && c <= '8')
            {
                file += c - '0';

                if (file > 8)
                {
                    throw std::invalid_argument("Invalid FEN rank");
                }
            }
            else
            {
                if (file >= 8)
                {
                    throw std::invalid_argument("Invalid FEN rank");
                }

                Piece piece = pieceFromChar(c);

                if (piece.type == PieceType::King)
                {
                    if (piece.color == Color::White)
                        ++whiteKings;
                    else
                        ++blackKings;
                }

                position.setPiece(
                    makeSquare(file++, rank),
                    piece);
            }
        }

        if (rank != 0 || file != 8 ||
            whiteKings != 1 || blackKings != 1)
        {
            throw std::invalid_argument("Invalid FEN board");
        }

        if (turn == "w")
            position.sideToMove_ = Color::White;
        else if (turn == "b")
            position.sideToMove_ = Color::Black;
        else
            throw std::invalid_argument("Invalid FEN active color");

        position.castlingRights_ = {false, false, false, false};

        if (castling != "-")
        {
            for (char c : castling)
            {
                bool *right = nullptr;

                switch (c)
                {
                case 'K':
                    right = &position.castlingRights_.whiteKingSide;
                    break;
                case 'Q':
                    right = &position.castlingRights_.whiteQueenSide;
                    break;
                case 'k':
                    right = &position.castlingRights_.blackKingSide;
                    break;
                case 'q':
                    right = &position.castlingRights_.blackQueenSide;
                    break;
                default:
                    throw std::invalid_argument("Invalid castling rights");
                }

                if (*right)
                {
                    throw std::invalid_argument("Duplicate castling right");
                }

                *right = true;
            }
        }

        if (ep == "-")
        {
            position.enPassantSquare_ = NoSquare;
        }
        else
        {
            if (ep.size() != 2 ||
                ep[0] < 'a' || ep[0] > 'h' ||
                (ep[1] != '3' && ep[1] != '6'))
            {
                throw std::invalid_argument("Invalid en passant square");
            }

            position.enPassantSquare_ = makeSquare(
                ep[0] - 'a',
                ep[1] - '1');
        }

        position.halfmoveClock_ = parseCounter(halfmove);
        position.fullmoveNumber_ = parseCounter(fullmove);

        if (position.fullmoveNumber_ == 0)
        {
            throw std::invalid_argument("Invalid fullmove number");
        }

        return position;
    }

    std::string Position::toFEN() const
    {
        std::ostringstream out;

        for (int rank = 7; rank >= 0; --rank)
        {
            int empty = 0;

            for (int file = 0; file < 8; ++file)
            {
                Piece piece = pieceAt(makeSquare(file, rank));

                if (piece.isEmpty())
                {
                    ++empty;
                }
                else
                {
                    if (empty > 0)
                    {
                        out << empty;
                        empty = 0;
                    }

                    out << charFromPiece(piece);
                }
            }

            if (empty > 0)
                out << empty;
            if (rank > 0)
                out << '/';
        }

        out << (sideToMove_ == Color::White ? " w " : " b ");

        std::string rights;

        if (castlingRights_.whiteKingSide)
            rights += 'K';
        if (castlingRights_.whiteQueenSide)
            rights += 'Q';
        if (castlingRights_.blackKingSide)
            rights += 'k';
        if (castlingRights_.blackQueenSide)
            rights += 'q';

        out << (rights.empty() ? "-" : rights);

        out << ' ';

        if (enPassantSquare_ == NoSquare)
        {
            out << '-';
        }
        else
        {
            out << static_cast<char>('a' + fileOf(enPassantSquare_));
            out << static_cast<char>('1' + rankOf(enPassantSquare_));
        }

        out << ' ' << halfmoveClock_;
        out << ' ' << fullmoveNumber_;

        return out.str();
    }

}