#include "chess/game.hpp"

#include "chess/move_generator.hpp"
#include "chess/notation.hpp"

#include <algorithm>
#include <array>
#include <sstream>
#include <stdexcept>

namespace chess
{

    namespace
    {

        // Repetition is judged on piece placement, side to move, castling
        // rights, and en passant rights (FIDE Article 9.2). The en passant
        // target only distinguishes positions when an en passant capture is
        // actually legal; after most two-square pawn moves it is not, and
        // including it would hide genuine repetitions.
        std::string repetitionKey(const Position &position)
        {
            std::istringstream fields(position.toFEN());

            std::string board;
            std::string turn;
            std::string castling;
            std::string ep;

            fields >> board >> turn >> castling >> ep;

            if (position.enPassantSquare() != NoSquare)
            {
                const std::vector<Move> moves =
                    MoveGenerator::generateLegalMoves(position);

                const bool canCapture = std::any_of(
                    moves.begin(),
                    moves.end(),
                    [](const Move &move)
                    {
                        return move.type == MoveType::EnPassant;
                    });

                if (!canCapture)
                {
                    ep = "-";
                }
            }

            return board + ' ' + turn + ' ' + castling + ' ' + ep;
        }

    } // namespace

    Game::Game()
    {
        reset();
    }

    Game::Game(const std::string &fen)
    {
        loadFEN(fen);
    }

    bool Game::isLegalMove(const Move &move) const
    {
        const std::vector<Move> legalMoves =
            MoveGenerator::generateLegalMoves(position_);

        return std::find(
                   legalMoves.begin(),
                   legalMoves.end(),
                   move) != legalMoves.end();
    }

    bool Game::makeMove(const Move &move)
    {
        if (!isLegalMove(move))
        {
            return false;
        }

        const Color mover = position_.sideToMove();
        const int moveNumber = position_.fullmoveNumber();
        const std::string san = moveToSan(position_, move);

        previousPositions_.push_back(position_);
        position_.makeMove(move);

        history_.push_back({move, san, moveNumber, mover});
        positionKeys_.push_back(repetitionKey(position_));

        return true;
    }

    bool Game::makeMove(std::string_view uci)
    {
        const std::optional<Move> move = parseUciMove(position_, uci);

        if (!move)
        {
            return false;
        }

        return makeMove(*move);
    }

    std::vector<Move> Game::legalMoves() const
    {
        return MoveGenerator::generateLegalMoves(position_);
    }

    Color Game::sideToMove() const
    {
        return position_.sideToMove();
    }

    bool Game::isInCheck() const
    {
        return MoveGenerator::isKingInCheck(
            position_,
            position_.sideToMove());
    }

    GameStatus Game::computeStatus(DrawReason *reason) const
    {
        if (reason != nullptr)
        {
            *reason = DrawReason::None;
        }

        const std::vector<Move> legalMoves =
            MoveGenerator::generateLegalMoves(position_);

        if (legalMoves.empty())
        {
            return MoveGenerator::isKingInCheck(
                       position_,
                       position_.sideToMove())
                       ? GameStatus::Checkmate
                       : GameStatus::Stalemate;
        }

        DrawReason draw = DrawReason::None;

        if (isFiftyMoveDraw())
        {
            draw = DrawReason::FiftyMove;
        }
        else if (isThreefoldRepetition())
        {
            draw = DrawReason::ThreefoldRepetition;
        }
        else if (isInsufficientMaterial())
        {
            draw = DrawReason::InsufficientMaterial;
        }

        if (draw != DrawReason::None)
        {
            if (reason != nullptr)
            {
                *reason = draw;
            }

            return GameStatus::Draw;
        }

        if (MoveGenerator::isKingInCheck(
                position_,
                position_.sideToMove()))
        {
            return GameStatus::Check;
        }

        return GameStatus::Ongoing;
    }

    GameStatus Game::status() const
    {
        return computeStatus(nullptr);
    }

    GameResult Game::result() const
    {
        switch (status())
        {
        case GameStatus::Checkmate:
            return sideToMove() == Color::White
                       ? GameResult::BlackWin
                       : GameResult::WhiteWin;

        case GameStatus::Stalemate:
        case GameStatus::Draw:
            return GameResult::Draw;

        default:
            return GameResult::None;
        }
    }

    DrawReason Game::drawReason() const
    {
        DrawReason reason = DrawReason::None;

        if (computeStatus(&reason) != GameStatus::Draw)
        {
            return DrawReason::None;
        }

        return reason;
    }

    bool Game::isFiftyMoveDraw() const
    {
        return position_.halfmoveClock() >= 100;
    }

    bool Game::isThreefoldRepetition() const
    {
        if (positionKeys_.empty())
        {
            return false;
        }

        const std::string &current = positionKeys_.back();

        return std::count(
                   positionKeys_.begin(),
                   positionKeys_.end(),
                   current) >= 3;
    }

    bool Game::isInsufficientMaterial() const
    {
        int knights = 0;
        int bishops = 0;
        bool lightBishop = false;
        bool darkBishop = false;

        for (Square square = 0; square < 64; ++square)
        {
            const Piece piece = position_.pieceAt(square);

            switch (piece.type)
            {
            case PieceType::Pawn:
            case PieceType::Rook:
            case PieceType::Queen:
                return false;

            case PieceType::Knight:
                ++knights;
                break;

            case PieceType::Bishop:
                ++bishops;

                if ((fileOf(square) + rankOf(square)) % 2 == 0)
                {
                    darkBishop = true;
                }
                else
                {
                    lightBishop = true;
                }
                break;

            default:
                break;
            }
        }

        // King versus king.
        if (knights == 0 && bishops == 0)
        {
            return true;
        }

        // Only bishops remain. If every bishop is confined to one square
        // colour, checkmate is impossible.
        if (knights == 0)
        {
            return !(lightBishop && darkBishop);
        }

        // King and a single knight versus king.
        if (bishops == 0 && knights == 1)
        {
            return true;
        }

        return false;
    }

    std::string Game::getFEN() const
    {
        return position_.toFEN();
    }

    const Position &Game::position() const
    {
        return position_;
    }

    void Game::reset()
    {
        position_ = Position::startingPosition();
        clearHistory();
    }

    void Game::loadFEN(const std::string &fen)
    {
        // Parse first so an invalid FEN leaves the current game untouched.
        const Position parsed = Position::fromFEN(fen);

        position_ = parsed;
        clearHistory();
    }

    bool Game::canUndo() const
    {
        return !previousPositions_.empty();
    }

    bool Game::undo()
    {
        if (previousPositions_.empty())
        {
            return false;
        }

        position_ = previousPositions_.back();
        previousPositions_.pop_back();

        history_.pop_back();
        positionKeys_.pop_back();

        return true;
    }

    const std::vector<MoveRecord> &Game::history() const
    {
        return history_;
    }

    std::optional<Move> Game::lastMove() const
    {
        if (history_.empty())
        {
            return std::nullopt;
        }

        return history_.back().move;
    }

    void Game::clearHistory()
    {
        previousPositions_.clear();
        history_.clear();
        positionKeys_.clear();
        positionKeys_.push_back(repetitionKey(position_));
    }

} // namespace chess
