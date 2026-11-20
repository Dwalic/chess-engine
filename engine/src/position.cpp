
#include "chess/position.hpp"

#include <limits>
#include <stdexcept>

namespace chess
{

    Position::Position() = default;

    Piece Position::pieceAt(Square square) const
    {
        if (!isValidSquare(square))
        {
            throw std::out_of_range("Invalid chess square");
        }

        return board_[square];
    }

    Color Position::sideToMove() const
    {
        return sideToMove_;
    }

    void Position::setPiece(Square square, Piece piece)
    {
        if (!isValidSquare(square))
        {
            throw std::out_of_range("Invalid chess square");
        }

        board_[square] = piece;
    }

    void Position::setSideToMove(Color color)
    {
        sideToMove_ = color;
    }

    Position Position::startingPosition()
    {
        Position position;

        constexpr PieceType backRank[8] = {
            PieceType::Rook,
            PieceType::Knight,
            PieceType::Bishop,
            PieceType::Queen,
            PieceType::King,
            PieceType::Bishop,
            PieceType::Knight,
            PieceType::Rook};

        for (std::uint8_t file = 0; file < 8; ++file)
        {
            position.setPiece(
                makeSquare(file, 0),
                {backRank[file], Color::White});

            position.setPiece(
                makeSquare(file, 1),
                {PieceType::Pawn, Color::White});

            position.setPiece(
                makeSquare(file, 6),
                {PieceType::Pawn, Color::Black});

            position.setPiece(
                makeSquare(file, 7),
                {backRank[file], Color::Black});
        }

        return position;
    }

    CastlingRights Position::castlingRights() const
    {
        return castlingRights_;
    }

    Square Position::enPassantSquare() const
    {
        return enPassantSquare_;
    }

    std::uint16_t Position::halfmoveClock() const
    {
        return halfmoveClock_;
    }

    std::uint16_t Position::fullmoveNumber() const
    {
        return fullmoveNumber_;
    }

    void Position::makeMove(const Move &move)
    {
        if (!isValidSquare(move.from) ||
            !isValidSquare(move.to) ||
            move.from == move.to)
        {
            throw std::invalid_argument("Invalid move squares");
        }

        Piece movingPiece = board_[move.from];
        Piece targetPiece = board_[move.to];

        if (movingPiece.isEmpty() ||
            movingPiece.color != sideToMove_)
        {
            throw std::invalid_argument("No moving piece of the correct color");
        }

        if (!targetPiece.isEmpty() &&
            (targetPiece.color == movingPiece.color ||
             targetPiece.type == PieceType::King))
        {
            throw std::invalid_argument("Invalid capture target");
        }

        const Color mover = sideToMove_;
        const bool isPawnMove = movingPiece.type == PieceType::Pawn;
        bool isCapture = !targetPiece.isEmpty();

        Square capturedSquare = move.to;
        Square rookFrom = NoSquare;
        Square rookTo = NoSquare;

        Piece promotionPiece{};

        switch (move.type)
        {
        case MoveType::Normal:
        {
            if (move.promotion != PieceType::None)
            {
                throw std::invalid_argument(
                    "Normal move cannot contain a promotion piece");
            }

            if (isPawnMove &&
                (rankOf(move.to) == 0 || rankOf(move.to) == 7))
            {
                throw std::invalid_argument(
                    "Pawn reaching last rank must promote");
            }

            break;
        }

        case MoveType::Promotion:
        {
            if (!isPawnMove ||
                move.promotion == PieceType::None ||
                move.promotion == PieceType::Pawn ||
                move.promotion == PieceType::King ||
                (mover == Color::White && rankOf(move.to) != 7) ||
                (mover == Color::Black && rankOf(move.to) != 0))
            {
                throw std::invalid_argument("Invalid promotion");
            }

            promotionPiece = {move.promotion, mover};
            break;
        }

        case MoveType::EnPassant:
        {
            if (!isPawnMove ||
                move.to != enPassantSquare_ ||
                !targetPiece.isEmpty())
            {
                throw std::invalid_argument("Invalid en passant move");
            }

            capturedSquare = static_cast<Square>(
                mover == Color::White ? move.to - 8 : move.to + 8);

            Piece capturedPawn = board_[capturedSquare];

            if (capturedPawn.type != PieceType::Pawn ||
                capturedPawn.color != opposite(mover))
            {
                throw std::invalid_argument(
                    "No enemy pawn to capture en passant");
            }

            isCapture = true;
            break;
        }

        case MoveType::Castling:
        {
            if (movingPiece.type != PieceType::King ||
                !targetPiece.isEmpty())
            {
                throw std::invalid_argument("Invalid castling move");
            }

            const std::uint8_t rank =
                mover == Color::White ? 0 : 7;

            if (move.from != makeSquare(4, rank))
            {
                throw std::invalid_argument("Invalid castling origin");
            }

            if (move.to == makeSquare(6, rank))
            {
                rookFrom = makeSquare(7, rank);
                rookTo = makeSquare(5, rank);
            }
            else if (move.to == makeSquare(2, rank))
            {
                rookFrom = makeSquare(0, rank);
                rookTo = makeSquare(3, rank);
            }
            else
            {
                throw std::invalid_argument("Invalid castling destination");
            }

            Piece rook = board_[rookFrom];

            if (rook.type != PieceType::Rook ||
                rook.color != mover)
            {
                throw std::invalid_argument(
                    "Castling rook is missing");
            }

            break;
        }

        default:
            throw std::invalid_argument("Unknown move type");
        }

        if (halfmoveClock_ == std::numeric_limits<std::uint16_t>::max())
        {
            throw std::overflow_error("Halfmove clock overflow");
        }

        if (mover == Color::Black &&
            fullmoveNumber_ == std::numeric_limits<std::uint16_t>::max())
        {
            throw std::overflow_error("Fullmove number overflow");
        }

        // Remove castling rights when a king moves.
        if (movingPiece.type == PieceType::King)
        {
            if (mover == Color::White)
            {
                castlingRights_.whiteKingSide = false;
                castlingRights_.whiteQueenSide = false;
            }
            else
            {
                castlingRights_.blackKingSide = false;
                castlingRights_.blackQueenSide = false;
            }
        }

        // Remove castling rights when a rook moves from its original square.
        auto clearRookRight = [this](Square square)
        {
            if (square == makeSquare(0, 0))
                castlingRights_.whiteQueenSide = false;
            else if (square == makeSquare(7, 0))
                castlingRights_.whiteKingSide = false;
            else if (square == makeSquare(0, 7))
                castlingRights_.blackQueenSide = false;
            else if (square == makeSquare(7, 7))
                castlingRights_.blackKingSide = false;
        };

        if (movingPiece.type == PieceType::Rook)
        {
            clearRookRight(move.from);
        }

        // Remove castling rights if a rook is captured on its original square.
        if (isCapture &&
            board_[capturedSquare].type == PieceType::Rook)
        {
            clearRookRight(capturedSquare);
        }

        // Apply the move to the board.
        board_[move.from] = {};
        board_[capturedSquare] = {};

        if (move.type == MoveType::Castling)
        {
            board_[move.to] = movingPiece;
            board_[rookTo] = board_[rookFrom];
            board_[rookFrom] = {};
        }
        else if (move.type == MoveType::Promotion)
        {
            board_[move.to] = promotionPiece;
        }
        else
        {
            board_[move.to] = movingPiece;
        }

        // A new en passant target exists only after a two-square pawn move.
        enPassantSquare_ = NoSquare;

        if (isPawnMove &&
            (move.to == move.from + 16 ||
             move.from == move.to + 16))
        {
            enPassantSquare_ = static_cast<Square>(
                (move.from + move.to) / 2);
        }

        // Pawn moves and captures reset the fifty-move counter.
        if (isPawnMove || isCapture)
        {
            halfmoveClock_ = 0;
        }
        else
        {
            ++halfmoveClock_;
        }

        // The fullmove number increments after Black's move.
        if (mover == Color::Black)
        {
            ++fullmoveNumber_;
        }

        sideToMove_ = opposite(mover);
    }

}
