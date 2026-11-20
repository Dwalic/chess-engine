
#pragma once

#include "chess/move.hpp"
#include "chess/position.hpp"

#include <vector>

namespace chess
{

    class MoveGenerator
    {
    public:
        // Generate every move that follows piece movement rules.
        // These moves may still leave the moving side's king in check.
        static std::vector<Move> generatePseudoLegalMoves(
            const Position &position);

        // Generate only moves that do not leave the moving side's king in check.
        static std::vector<Move> generateLegalMoves(
            const Position &position);

        // Determine whether a square is attacked by the specified color.
        static bool isSquareAttacked(
            const Position &position,
            Square square,
            Color attacker);

        // Determine whether the specified color's king is in check.
        static bool isKingInCheck(
            const Position &position,
            Color color);
    };

}
