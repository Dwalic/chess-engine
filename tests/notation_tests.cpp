#include "chess/notation.hpp"

#include "chess/move_generator.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

using namespace chess;

void require(bool condition, const char *message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

Move requireMove(
    const Position &position,
    const char *uci,
    const char *message)
{
    const std::optional<Move> move = parseUciMove(position, uci);

    require(move.has_value(), message);
    return *move;
}

int main()
{
    // Square names.
    require(squareToString(makeSquare(4, 1)) == "e2", "e2 name incorrect");
    require(parseSquare("e2") == makeSquare(4, 1), "e2 parse incorrect");
    require(parseSquare("h8") == makeSquare(7, 7), "h8 parse incorrect");
    require(!parseSquare("i9"), "i9 should be invalid");
    require(!parseSquare("e"), "Short square should be invalid");
    require(!parseSquare("e22"), "Long square should be invalid");

    // Starting position.
    const Position starting = Position::startingPosition();

    const Move e2e4 = requireMove(starting, "e2e4", "e2e4 should parse");
    require(moveToUci(e2e4) == "e2e4", "e2e4 UCI incorrect");
    require(moveToSan(starting, e2e4) == "e4", "e2e4 SAN incorrect");
    require(
        moveToLongAlgebraic(starting, e2e4) == "e2-e4",
        "e2e4 long algebraic incorrect");

    require(!parseUciMove(starting, "e2e5"), "e2e5 should be illegal");
    require(!parseUciMove(starting, "e2e4q"), "Normal move with promo suffix should fail");
    require(!parseUciMove(starting, "z9z9"), "Bad squares should fail");
    require(!parseUciMove(starting, "e7e8q"), "Promotion should fail from start");

    // Castling.
    const Position castling =
        Position::fromFEN("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");

    const Move kingside = requireMove(castling, "e1g1", "Kingside castling should parse");
    require(kingside.type == MoveType::Castling, "Kingside move should be castling");
    require(moveToUci(kingside) == "e1g1", "Kingside UCI incorrect");
    require(moveToSan(castling, kingside) == "O-O", "Kingside SAN incorrect");

    const Move queenside = requireMove(castling, "e1c1", "Queenside castling should parse");
    require(queenside.type == MoveType::Castling, "Queenside move should be castling");
    require(moveToSan(castling, queenside) == "O-O-O", "Queenside SAN incorrect");

    // En passant.
    const Position enPassant =
        Position::fromFEN("rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3");

    const Move ep = requireMove(enPassant, "e5d6", "En passant should parse");
    require(ep.type == MoveType::EnPassant, "Move should be en passant");
    require(moveToUci(ep) == "e5d6", "En passant UCI incorrect");
    require(moveToSan(enPassant, ep) == "exd6", "En passant SAN incorrect");

    // Promotions.
    const Position promotion =
        Position::fromFEN("8/P7/8/8/8/8/7k/K7 w - - 0 1");

    const Move queenPromotion =
        requireMove(promotion, "a7a8q", "Queen promotion should parse");
    require(
        queenPromotion.type == MoveType::Promotion &&
            queenPromotion.promotion == PieceType::Queen,
        "Promotion fields incorrect");
    require(moveToUci(queenPromotion) == "a7a8q", "Promotion UCI incorrect");
    require(moveToSan(promotion, queenPromotion) == "a8=Q", "Promotion SAN incorrect");
    require(
        moveToLongAlgebraic(promotion, queenPromotion) == "a7-a8=Q",
        "Promotion long algebraic incorrect");
    require(!parseUciMove(promotion, "a7a8"), "Promotion needs a piece");

    const Move knightPromotion =
        requireMove(promotion, "a7a8n", "Knight promotion should parse");
    require(moveToSan(promotion, knightPromotion) == "a8=N", "Knight promotion SAN incorrect");

    // Pawn capture.
    const Position pawnCapture =
        Position::fromFEN("4k3/8/8/3p4/4P3/8/8/4K3 w - - 0 1");

    const Move exd5 = requireMove(pawnCapture, "e4d5", "e4d5 should parse");
    require(moveToSan(pawnCapture, exd5) == "exd5", "Pawn capture SAN incorrect");

    // Knight disambiguation by file.
    const Position knights =
        Position::fromFEN("4k3/8/8/8/8/5N2/8/1N2K3 w - - 0 1");

    const Move nbd2 = requireMove(knights, "b1d2", "b1d2 should parse");
    require(moveToSan(knights, nbd2) == "Nbd2", "Knight file disambiguation incorrect");

    const Move nfd2 = requireMove(knights, "f3d2", "f3d2 should parse");
    require(moveToSan(knights, nfd2) == "Nfd2", "Knight file disambiguation incorrect");

    // Rook disambiguation by rank.
    const Position rooks =
        Position::fromFEN("4k3/8/8/8/8/R7/8/R3K3 w - - 0 1");

    const Move r1a2 = requireMove(rooks, "a1a2", "a1a2 should parse");
    require(moveToSan(rooks, r1a2) == "R1a2", "Rook rank disambiguation incorrect");

    const Move r3a2 = requireMove(rooks, "a3a2", "a3a2 should parse");
    require(moveToSan(rooks, r3a2) == "R3a2", "Rook rank disambiguation incorrect");

    // Check suffix.
    const Position checkPosition =
        Position::fromFEN("4k3/8/8/8/8/8/8/3QK3 w - - 0 1");

    const Move qd8 = requireMove(checkPosition, "d1d8", "d1d8 should parse");
    require(moveToSan(checkPosition, qd8) == "Qd8+", "Check suffix incorrect");

    // Checkmate suffix.
    const Position matePosition =
        Position::fromFEN("rnbqkbnr/pppp1ppp/8/4p3/6P1/5P2/PPPPP2P/RNBQKBNR b KQkq g3 0 2");

    const Move qh4 = requireMove(matePosition, "d8h4", "d8h4 should parse");
    require(moveToSan(matePosition, qh4) == "Qh4#", "Checkmate suffix incorrect");

    std::cout << "All notation tests passed.\n";

    return 0;
}
