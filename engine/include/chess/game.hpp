#pragma once

#include "chess/position.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chess
{

    enum class GameStatus
    {
        Ongoing,
        Check,
        Checkmate,
        Stalemate,
        Draw
    };

    enum class GameResult
    {
        None,
        WhiteWin,
        BlackWin,
        Draw
    };

    enum class DrawReason
    {
        None,
        FiftyMove,
        ThreefoldRepetition,
        InsufficientMaterial
    };

    struct MoveRecord
    {
        Move move;
        std::string san;
        int moveNumber{1};
        Color color{Color::White};
    };

    class Game
    {
    public:
        Game();

        explicit Game(const std::string &fen);

        // Execute a move if it is legal. Returns false otherwise.
        bool makeMove(const Move &move);
        bool makeMove(std::string_view uci);

        bool isLegalMove(const Move &move) const;

        std::vector<Move> legalMoves() const;

        Color sideToMove() const;

        bool isInCheck() const;

        // Ongoing, Check, Checkmate, Stalemate, or Draw.
        GameStatus status() const;

        // None until the game is over.
        GameResult result() const;

        // The reason for a Draw status, otherwise None.
        DrawReason drawReason() const;

        std::string getFEN() const;

        const Position &position() const;

        void reset();
        void loadFEN(const std::string &fen);

        bool canUndo() const;
        bool undo();

        const std::vector<MoveRecord> &history() const;

        std::optional<Move> lastMove() const;

    private:
        GameStatus computeStatus(DrawReason *reason) const;

        bool isFiftyMoveDraw() const;
        bool isThreefoldRepetition() const;
        bool isInsufficientMaterial() const;

        void clearHistory();

        Position position_;

        std::vector<Position> previousPositions_;
        std::vector<MoveRecord> history_;
        std::vector<std::string> positionKeys_;
    };

} // namespace chess
