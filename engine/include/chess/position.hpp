#pragma once

#include "chess/move.hpp"

#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace chess
{

    struct CastlingRights
    {
        bool whiteKingSide{true};
        bool whiteQueenSide{true};
        bool blackKingSide{true};
        bool blackQueenSide{true};
    };

    class Position
    {
    public:
        Position();

        // The square accessors are defined inline below: the search calls
        // them for every square of every evaluated position.
        Piece pieceAt(Square square) const;
        Color sideToMove() const;

        void setPiece(Square square, Piece piece);
        void setSideToMove(Color color);

        static Position startingPosition();

        CastlingRights castlingRights() const;
        Square enPassantSquare() const;
        std::uint16_t halfmoveClock() const;
        std::uint16_t fullmoveNumber() const;

        static Position fromFEN(const std::string &fen);
        std::string toFEN() const;

        void makeMove(const Move &move);

    private:
        std::array<Piece, 64> board_{};

        Color sideToMove_{Color::White};
        CastlingRights castlingRights_{};
        Square enPassantSquare_{NoSquare};

        std::uint16_t halfmoveClock_{0};
        std::uint16_t fullmoveNumber_{1};
    };

    inline Piece Position::pieceAt(Square square) const
    {
        if (!isValidSquare(square))
        {
            throw std::out_of_range("Invalid chess square");
        }

        return board_[square];
    }

    inline Color Position::sideToMove() const
    {
        return sideToMove_;
    }

    inline void Position::setPiece(Square square, Piece piece)
    {
        if (!isValidSquare(square))
        {
            throw std::out_of_range("Invalid chess square");
        }

        board_[square] = piece;
    }

    inline void Position::setSideToMove(Color color)
    {
        sideToMove_ = color;
    }

}
