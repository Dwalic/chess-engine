#pragma once

#include "chess/types.hpp"

namespace chess
{

    enum class MoveType : std::uint8_t
    {
        Normal,
        Promotion,
        EnPassant,
        Castling
    };

    struct Move
    {
        Square from{NoSquare};
        Square to{NoSquare};

        MoveType type{MoveType::Normal};
        PieceType promotion{PieceType::None};

        friend constexpr bool operator==(
            const Move &,
            const Move &) = default;
    };

}