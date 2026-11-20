#pragma once

#include <cstdint>

namespace chess
{

    enum class Color : std::uint8_t
    {
        White,
        Black
    };

    enum class PieceType : std::uint8_t
    {
        None,
        Pawn,
        Knight,
        Bishop,
        Rook,
        Queen,
        King
    };

    using Square = std::uint8_t;

    inline constexpr Square NoSquare = 64;

    constexpr bool isValidSquare(Square square) noexcept
    {
        return square < 64;
    }

    constexpr std::uint8_t fileOf(Square square) noexcept
    {
        return square % 8;
    }

    constexpr std::uint8_t rankOf(Square square) noexcept
    {
        return square / 8;
    }

    constexpr Square makeSquare(
        std::uint8_t file,
        std::uint8_t rank) noexcept
    {
        return rank * 8 + file;
    }

    constexpr Color opposite(Color color) noexcept
    {
        return color == Color::White
                   ? Color::Black
                   : Color::White;
    }

    struct Piece
    {
        PieceType type{PieceType::None};
        Color color{Color::White};

        constexpr bool isEmpty() const noexcept
        {
            return type == PieceType::None;
        }

        friend constexpr bool operator==(
            const Piece &,
            const Piece &) = default;
    };

}
