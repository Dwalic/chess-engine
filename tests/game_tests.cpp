
#include "chess/game.hpp"
#include "chess/move_generator.hpp"

#include <iostream>
#include <stdexcept>

using namespace chess;

void require(bool condition, const char *message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

void requirePiece(
    const Game &game,
    Square square,
    PieceType type,
    Color color,
    const char *message)
{
    const Piece piece = game.position().pieceAt(square);

    require(
        piece.type == type && piece.color == color,
        message);
}

int main()
{
    // Starting position.
    Game game;

    require(
        game.getFEN() ==
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "Starting FEN incorrect");

    require(
        game.status() == GameStatus::Ongoing,
        "Starting game should be ongoing");
    require(
        game.result() == GameResult::None,
        "Starting game should have no result");
    require(!game.canUndo(), "New game should not support undo");

    // e2-e4.
    Move e2e4{
        makeSquare(4, 1),
        makeSquare(4, 3)};

    require(game.isLegalMove(e2e4), "e2-e4 should be legal");
    require(game.makeMove(e2e4), "Failed to execute e2-e4");

    require(
        game.sideToMove() == Color::Black,
        "Side to move should now be Black");

    require(
        game.getFEN() ==
            "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1",
        "FEN after e2-e4 incorrect");

    require(
        game.history().size() == 1 &&
            game.history().front().san == "e4" &&
            game.history().front().moveNumber == 1 &&
            game.history().front().color == Color::White,
        "Move history after e2-e4 incorrect");

    // Illegal move.
    Move invalid{
        makeSquare(4, 1),
        makeSquare(4, 3)};

    require(!game.isLegalMove(invalid), "White cannot move twice");
    require(!game.makeMove(invalid), "Illegal move was accepted");

    // UCI input.
    require(game.makeMove("e7e5"), "e7-e5 via UCI failed");
    require(!game.makeMove("e2e4"), "Illegal UCI move was accepted");
    require(!game.makeMove("not-a-move"), "Malformed UCI move was accepted");

    // Undo.
    require(game.canUndo(), "Undo should be available");
    require(game.undo(), "Undo e7-e5 failed");
    require(
        game.sideToMove() == Color::Black,
        "Undo should restore Black to move");
    require(game.undo(), "Undo e2-e4 failed");
    require(
        game.getFEN() ==
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "Undo should restore starting FEN");
    require(game.history().empty(), "Undo should remove history");
    require(!game.canUndo(), "Undo should stop at the starting position");
    require(!game.undo(), "Undo from the start should fail");

    // Check, but not checkmate.
    Game check("4k3/8/8/8/8/8/4r3/4K3 w - - 0 1");

    require(check.isInCheck(), "White should be in check");
    require(
        check.status() == GameStatus::Check,
        "Position should be reported as check");
    require(
        check.result() == GameResult::None,
        "Check is not a finished game");
    require(check.makeMove("e1e2"), "King should be able to capture the rook");

    // Checkmate: Fool's Mate.
    Game mate;

    require(mate.makeMove("f2f3"), "f2-f3 failed");
    require(mate.makeMove("e7e5"), "e7-e5 failed");
    require(mate.makeMove("g2g4"), "g2-g4 failed");
    require(mate.makeMove("d8h4"), "Qd8-h4 failed");

    require(
        mate.status() == GameStatus::Checkmate,
        "Fool's Mate should be checkmate");
    require(
        mate.result() == GameResult::BlackWin,
        "Fool's Mate should be a Black win");
    require(
        mate.history().back().san == "Qh4#",
        "Checkmate SAN should end with #");

    // Stalemate.
    Game stalemate("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1");

    require(!stalemate.isInCheck(), "Stalemated side should not be in check");
    require(
        stalemate.status() == GameStatus::Stalemate,
        "Position should be stalemate");
    require(
        stalemate.result() == GameResult::Draw,
        "Stalemate should be a draw");

    // Insufficient material.
    Game bareKings("8/8/8/8/8/8/8/K6k w - - 0 1");
    require(
        bareKings.status() == GameStatus::Draw &&
            bareKings.drawReason() == DrawReason::InsufficientMaterial,
        "King versus king should be insufficient material");

    Game bishopEnding("8/8/8/8/8/8/8/KB5k w - - 0 1");
    require(
        bishopEnding.drawReason() == DrawReason::InsufficientMaterial,
        "King and bishop versus king should be insufficient material");

    Game sameColourBishops("8/8/8/8/8/8/8/KB3b1k w - - 0 1");
    require(
        sameColourBishops.drawReason() ==
            DrawReason::InsufficientMaterial,
        "Same-colour bishops should be insufficient material");

    // Fifty-move rule.
    Game fifty("k7/8/8/8/8/8/8/K6R w - - 99 1");
    require(fifty.makeMove("h1h2"), "Rook move for fifty-move test failed");
    require(
        fifty.status() == GameStatus::Draw &&
            fifty.drawReason() == DrawReason::FiftyMove,
        "Halfmove clock 100 should be a fifty-move draw");

    // Threefold repetition.
    Game repetition;

    const char *cycle[] = {"g1f3", "g8f6", "f3g1", "f6g8"};

    for (int repetitionCount = 0; repetitionCount < 2; ++repetitionCount)
    {
        for (const char *move : cycle)
        {
            require(repetition.makeMove(move), "Repetition cycle move failed");
        }
    }

    require(
        repetition.status() == GameStatus::Draw &&
            repetition.drawReason() == DrawReason::ThreefoldRepetition,
        "Third occurrence should be a threefold repetition draw");

    // Castling through Game.
    Game castling("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");

    require(castling.makeMove("e1g1"), "White kingside castling failed");
    requirePiece(
        castling,
        makeSquare(6, 0),
        PieceType::King,
        Color::White,
        "King should be on g1 after castling");
    requirePiece(
        castling,
        makeSquare(5, 0),
        PieceType::Rook,
        Color::White,
        "Rook should be on f1 after castling");

    require(castling.makeMove("e8c8"), "Black queenside castling failed");
    requirePiece(
        castling,
        makeSquare(2, 7),
        PieceType::King,
        Color::Black,
        "King should be on c8 after castling");
    requirePiece(
        castling,
        makeSquare(3, 7),
        PieceType::Rook,
        Color::Black,
        "Rook should be on d8 after castling");

    // En passant through Game.
    Game enPassant(
        "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w KQkq d6 0 3");

    require(enPassant.makeMove("e5d6"), "En passant capture failed");
    requirePiece(
        enPassant,
        makeSquare(3, 5),
        PieceType::Pawn,
        Color::White,
        "White pawn should be on d6");
    require(
        enPassant.position().pieceAt(makeSquare(3, 4)).isEmpty(),
        "Captured pawn should be removed from d5");
    require(
        enPassant.history().back().san == "exd6",
        "En passant SAN incorrect");

    // Promotion through Game.
    Game promotion("8/P7/8/8/8/8/7k/K7 w - - 0 1");

    require(
        !promotion.makeMove("a7a8"),
        "Promotion without a piece should be rejected");
    require(promotion.makeMove("a7a8q"), "Promotion to queen failed");
    requirePiece(
        promotion,
        makeSquare(0, 7),
        PieceType::Queen,
        Color::White,
        "Promoted piece should be a white queen");
    require(
        promotion.history().back().san == "a8=Q",
        "Promotion SAN incorrect");

    // Loading a FEN resets history.
    Game loaded;

    require(loaded.makeMove("e2e4"), "Pre-load move failed");
    loaded.loadFEN(
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1");
    require(loaded.history().empty(), "Loading FEN should clear history");
    require(!loaded.canUndo(), "Loading FEN should clear undo history");

    // Invalid FEN should not destroy the current game.
    const std::string beforeInvalid = loaded.getFEN();

    try
    {
        loaded.loadFEN("this is not a FEN");
        require(false, "Invalid FEN should throw");
    }
    catch (const std::invalid_argument &)
    {
    }

    require(
        loaded.getFEN() == beforeInvalid,
        "Invalid FEN should leave the game unchanged");

    // FENs that are well-formed but describe impossible positions must be
    // rejected up front; previously they parsed and later made move
    // generation throw.
    const char *impossible[] = {
        // En passant square for the wrong side.
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq e3 0 1",
        // En passant square with no pawn that just advanced.
        "4k3/8/8/3P4/8/8/8/4K3 w - e6 0 1",
        // Pawn on the first rank.
        "4k3/8/8/8/8/8/8/P3K3 w - - 0 1",
        // Side not to move is in check (rook on e1 attacks the e8 king).
        "4k3/8/8/8/8/8/8/K3R3 w - - 0 1",
        // Castling rights without the rook.
        "4k3/8/8/8/8/8/8/4K3 w K - 0 1",
    };

    for (const char *fen : impossible)
    {
        bool rejected = false;

        try
        {
            Game impossibleGame(fen);
        }
        catch (const std::invalid_argument &)
        {
            rejected = true;
        }

        require(rejected, "Impossible position FEN should be rejected");
    }

    // Saturated move counters must not break move generation.
    Game bigCounters("4k3/4p3/8/8/8/8/4P3/4K3 b - - 65535 65535");
    require(!bigCounters.legalMoves().empty(), "Large counters should still allow moves");
    require(bigCounters.makeMove("e8d8"), "Move with saturated counters failed");
    require(
        bigCounters.position().fullmoveNumber() == 65535,
        "Fullmove number should saturate");

    // Threefold repetition ignores an en passant square when no en passant
    // capture is possible: the position after 1.e4 e5 counts as the first
    // occurrence, so the game is drawn after 5...Nb8.
    Game phantomEnPassant;

    const char *phantomMoves[] = {
        "e2e4", "e7e5",
        "g1f3", "b8c6", "f3g1", "c6b8",
        "g1f3", "b8c6", "f3g1", "c6b8"};

    for (const char *move : phantomMoves)
    {
        require(phantomEnPassant.makeMove(move), "Phantom en passant script move failed");
    }

    require(
        phantomEnPassant.status() == GameStatus::Draw &&
            phantomEnPassant.drawReason() == DrawReason::ThreefoldRepetition,
        "Repetition should ignore an en passant square with no legal capture");

    // A real en passant right does distinguish positions: after 1.a4 Black
    // can play bxa3, so that position differs from the later ones with the
    // same placement. Two king shuffles give only two true repetitions.
    Game realEnPassant("4k3/8/8/8/1p6/8/P7/4K3 w - - 0 1");

    require(realEnPassant.makeMove("a2a4"), "a2-a4 failed");

    const char *shuffle[] = {"e8d8", "e1d1", "d8e8", "d1e1"};

    for (int cycleCount = 0; cycleCount < 2; ++cycleCount)
    {
        for (const char *move : shuffle)
        {
            require(realEnPassant.makeMove(move), "King shuffle move failed");
        }
    }

    require(
        realEnPassant.status() != GameStatus::Draw,
        "A position with a legal en passant capture is not a repetition");

    for (const char *move : shuffle)
    {
        require(realEnPassant.makeMove(move), "King shuffle move failed");
    }

    require(
        realEnPassant.drawReason() == DrawReason::ThreefoldRepetition,
        "Third true occurrence should be a threefold repetition");

    std::cout << "All Game API tests passed.\n";

    return 0;
}
