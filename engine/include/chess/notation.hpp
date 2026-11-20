#pragma once

#include "chess/move.hpp"
#include "chess/position.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace chess
{

    // Convert a square to its coordinate name, for example 12 -> "e2".
    std::string squareToString(Square square);

    // Parse a coordinate name, for example "e2" -> 12.
    std::optional<Square> parseSquare(std::string_view text);

    // Long algebraic / UCI notation, for example "e2e4", "e7e8q", "e1g1".
    std::string moveToUci(const Move &move);

    // Parse a UCI move against the legal moves of a position. The move type
    // (castling, en passant, promotion) is inferred from the position.
    std::optional<Move> parseUciMove(
        const Position &position,
        std::string_view text);

    // Standard algebraic notation, for example "Nf3", "exd5", "O-O", "e8=Q#".
    std::string moveToSan(const Position &position, const Move &move);

    // A readable long algebraic form, for example "e2-e4" or "e7-e8=Q".
    std::string moveToLongAlgebraic(
        const Position &position,
        const Move &move);

} // namespace chess
