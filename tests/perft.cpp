
#include "chess/game.hpp"
#include "chess/move_generator.hpp"

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace chess;

std::uint64_t perft(const Position &position, int depth)
{
    if (depth == 0)
    {
        return 1;
    }

    const auto moves = MoveGenerator::generateLegalMoves(position);

    std::uint64_t nodes = 0;

    for (const Move &move : moves)
    {
        Position next = position;
        next.makeMove(move);
        nodes += perft(next, depth - 1);
    }

    return nodes;
}

void testPerft(
    const std::string &name,
    const std::string &fen,
    int depth,
    std::uint64_t expected)
{
    const Position position = Position::fromFEN(fen);

    if (name == "Kiwipete" && depth == 1)
    {
        const auto pseudo =
            MoveGenerator::generatePseudoLegalMoves(position);

        const auto legal =
            MoveGenerator::generateLegalMoves(position);

        auto squareName = [](Square square)
        {
            std::string result;
            result += static_cast<char>('a' + fileOf(square));
            result += static_cast<char>('1' + rankOf(square));
            return result;
        };

        std::cout << "\nKiwipete diagnostic:\n";
        std::cout << "Pseudo-legal: " << pseudo.size() << '\n';
        std::cout << "Legal: " << legal.size() << '\n';

        std::cout << "\nLegal moves:\n";

        for (const Move &move : legal)
        {
            std::cout << squareName(move.from)
                      << squareName(move.to);

            if (move.type == MoveType::Promotion)
                std::cout << " promotion";

            if (move.type == MoveType::Castling)
                std::cout << " castling";

            if (move.type == MoveType::EnPassant)
                std::cout << " en-passant";

            std::cout << '\n';
        }

        std::cout << '\n';
    }

    const std::uint64_t actual = perft(position, depth);

    std::cout << name
              << " | depth " << depth
              << " | expected: " << expected
              << " | actual: " << actual;

    if (actual != expected)
    {
        std::cout << " | FAILED\n";
        std::cout.flush();
        throw std::runtime_error(name + " failed");
    }

    std::cout << " | PASSED\n";
}

int main()
{
    const std::string starting =
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

    const std::string kiwipete =
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1";

    const std::string endgame =
        "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1";

    // Position 1: Starting position.
    testPerft("Starting position", starting, 1, 20);
    testPerft("Starting position", starting, 2, 400);
    testPerft("Starting position", starting, 3, 8902);

    // Position 2: Kiwipete.
    testPerft("Kiwipete", kiwipete, 1, 48);
    testPerft("Kiwipete", kiwipete, 2, 2039);
    testPerft("Kiwipete", kiwipete, 3, 97862);

    // Position 3: Endgame with promotions and en passant possibilities.
    testPerft("Endgame", endgame, 1, 14);
    testPerft("Endgame", endgame, 2, 191);
    testPerft("Endgame", endgame, 3, 2812);
    testPerft("Endgame", endgame, 4, 43238);

    // Positions 4-6 from the Chess Programming Wiki perft suite: promotions,
    // castling rights lost by captures, and a busy middlegame.
    const std::string promotions =
        "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1";
    const std::string promotionsMirrored =
        "r2q1rk1/pP1p2pp/Q4n2/bbp1p3/Np6/1B3NBn/pPPP1PPP/R3K2R b KQ - 0 1";
    const std::string position5 =
        "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8";
    const std::string position6 =
        "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10";

    testPerft("Promotions", promotions, 3, 9467);
    testPerft("Promotions (mirrored)", promotionsMirrored, 3, 9467);
    testPerft("Position 5", position5, 3, 62379);
    testPerft("Position 6", position6, 3, 89890);

    return 0;
}
