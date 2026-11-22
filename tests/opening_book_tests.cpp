// Tests for the opening book (search/include/search/opening_book.hpp) and the
// "book" label of the move classifier:
//  - the compiled-in lichess openings data loads with every line playable,
//  - SAN parsing,
//  - lookups: a known line gives its name, the most specific name wins, a
//    non-book position gives nothing, transpositions share a name,
//  - book overrides every eval-based label (best, good, blunder, brilliant),
//  - traceBook: a move out of book ends book labels for the rest of the game,
//    even when a later move returns to a book position,
//  - the UCI MoveClassifiers option prints "class book" and the opening.

#include "search/move_classifier.hpp"
#include "search/opening_book.hpp"
#include "search/uci.hpp"

#include "chess/notation.hpp"
#include "chess/position.hpp"

#include <chrono>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace
{

    int failures = 0;

    void check(bool condition, const std::string &message)
    {
        if (!condition)
        {
            ++failures;
            std::cerr << "FAIL: " << message << "\n";
        }
    }

    bool startsWith(const std::string &text, const std::string &prefix)
    {
        return text.compare(0, prefix.size(), prefix) == 0;
    }

    // Plays UCI moves from the start position.
    std::vector<chess::Move> uciMoves(const std::vector<std::string> &uci,
                                      chess::Position *end = nullptr)
    {
        chess::Position position = chess::Position::startingPosition();
        std::vector<chess::Move> moves;

        for (const std::string &text : uci)
        {
            const auto move = chess::parseUciMove(position, text);

            if (!move)
            {
                check(false, "illegal test move " + text);
                break;
            }

            moves.push_back(*move);
            position.makeMove(*move);
        }

        if (end != nullptr)
        {
            *end = position;
        }

        return moves;
    }

    std::string nameAfter(const std::vector<std::string> &uci)
    {
        chess::Position position;
        uciMoves(uci, &position);
        const search::OpeningInfo *info = search::OpeningBook::instance().lookup(position);
        return info == nullptr ? std::string() : search::openingText(info);
    }

    void loadTests()
    {
        const auto t0 = std::chrono::steady_clock::now();
        const search::OpeningBook &book = search::OpeningBook::instance();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0)
                            .count();

        std::cout << "  book: " << book.lineCount() << " lines, " << book.positionCount()
                  << " positions, " << book.badLineCount() << " bad lines, built in " << ms
                  << " ms\n";

        check(book.lineCount() > 3000, "book has the lichess lines");
        check(book.badLineCount() == 0, "every book line is playable");
        check(book.positionCount() > book.lineCount(), "positions of all lines stored");
    }

    void sanTests()
    {
        const chess::Position start = chess::Position::startingPosition();

        const auto nf3 = search::parseSanMove(start, "Nf3");
        check(nf3 && chess::moveToUci(*nf3) == "g1f3", "SAN Nf3");

        const auto e4 = search::parseSanMove(start, "e4");
        check(e4 && chess::moveToUci(*e4) == "e2e4", "SAN e4");

        check(!search::parseSanMove(start, "e5"), "SAN e5 illegal for white");
        check(!search::parseSanMove(start, "Nd2"), "SAN Nd2 blocked");
        check(!search::parseSanMove(start, "O-O"), "SAN O-O not yet legal");

        const chess::Position castle =
            chess::Position::fromFEN("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");
        const auto oo = search::parseSanMove(castle, "O-O");
        const auto ooo = search::parseSanMove(castle, "O-O-O+");
        check(oo && chess::moveToUci(*oo) == "e1g1", "SAN O-O");
        check(ooo && chess::moveToUci(*ooo) == "e1c1", "SAN O-O-O");

        // Two rooks can reach d1: needs disambiguation.
        const chess::Position rooks =
            chess::Position::fromFEN("4k3/8/8/8/8/4K3/8/R6R w - - 0 1");
        check(!search::parseSanMove(rooks, "Rd1"), "SAN Rd1 is ambiguous");
        const auto rad1 = search::parseSanMove(rooks, "Rad1");
        const auto rhd1 = search::parseSanMove(rooks, "Rhxd1");
        check(rad1 && chess::moveToUci(*rad1) == "a1d1", "SAN Rad1");
        check(rhd1 && chess::moveToUci(*rhd1) == "h1d1", "SAN Rhd1 (x ignored)");

        const chess::Position promo = chess::Position::fromFEN("8/4P3/8/8/8/8/k7/4K3 w - - 0 1");
        const auto e8q = search::parseSanMove(promo, "e8=Q");
        const auto e8n = search::parseSanMove(promo, "e8=N");
        check(e8q && chess::moveToUci(*e8q) == "e7e8q", "SAN e8=Q");
        check(e8n && chess::moveToUci(*e8n) == "e7e8n", "SAN e8=N");
        check(!search::parseSanMove(promo, "e8"), "SAN promotion needs a piece");
    }

    void lookupTests()
    {
        // 1.e4 e5 2.Nf3 Nc6 3.Bb5: Ruy Lopez.
        const std::string ruy = nameAfter({"e2e4", "e7e5", "g1f3", "b8c6", "f1b5"});
        std::cout << "  after 1.e4 e5 2.Nf3 Nc6 3.Bb5: " << ruy << "\n";
        check(startsWith(ruy, "C60 Ruy Lopez"), "Ruy Lopez name, got '" + ruy + "'");

        // One more move: the more specific Morphy Defense.
        const std::string morphy =
            nameAfter({"e2e4", "e7e5", "g1f3", "b8c6", "f1b5", "a7a6"});
        std::cout << "  after 3...a6: " << morphy << "\n";
        check(morphy.find("Ruy Lopez: Morphy Defense") != std::string::npos,
              "3...a6 is the Morphy Defense, got '" + morphy + "'");

        // The position itself is a line end (exact) and named from it.
        {
            chess::Position position;
            uciMoves({"e2e4", "e7e5", "g1f3", "b8c6", "f1b5"}, &position);
            const search::OpeningInfo *info = search::OpeningBook::instance().lookup(position);
            check(info != nullptr && info->exact && info->plies == 5,
                  "Ruy Lopez position is an exact 5-ply line end");
        }

        const std::string sicilian = nameAfter({"e2e4", "c7c5"});
        check(startsWith(sicilian, "B20 Sicilian Defense"),
              "1.e4 c5 is the Sicilian, got '" + sicilian + "'");

        // Not in the book.
        const std::string none = nameAfter({"e2e4", "e7e5", "d1h5", "e8e7"});
        check(none.empty(), "1.e4 e5 2.Qh5 Ke7 is not book, got '" + none + "'");
        const std::string none2 = nameAfter({"e2e4", "e7e5", "g1f3", "b8c6", "f3g1"});
        check(none2.empty(), "3.Ng1 is not book, got '" + none2 + "'");

        // Transposition: 1.d4 Nf6 2.c4 e6 and 1.c4 e6 2.d4 Nf6 reach the same
        // position and so get the same name.
        const std::string a = nameAfter({"d2d4", "g8f6", "c2c4", "e7e6"});
        const std::string b = nameAfter({"c2c4", "e7e6", "d2d4", "g8f6"});
        std::cout << "  1.d4 Nf6 2.c4 e6 / 1.c4 e6 2.d4 Nf6: " << a << " / " << b << "\n";
        check(!a.empty() && a == b, "transposition gives the same name");

        // The start position is not itself a book entry.
        check(search::OpeningBook::instance().lookup(chess::Position::startingPosition()) ==
                  nullptr,
              "start position is not a book entry");
    }

    void bookLabelTests()
    {
        // Book overrides eval: same scores that would give best / good /
        // blunder / brilliant all give book.
        search::ClassifyInput input;
        input.best = search::MoverScore::centipawns(30);
        input.played = search::MoverScore::centipawns(30);
        input.playedIsBest = true;
        input.book = true;
        check(search::classifyMove(input).cls == search::MoveClass::Book, "book beats best");
        check(std::string(search::classifyMove(input).rule) == "opening-book", "book rule");

        input.playedIsBest = false;
        input.played = search::MoverScore::centipawns(-10); // would be good
        check(search::classifyMove(input).cls == search::MoveClass::Book, "book beats good");

        input.played = search::MoverScore::centipawns(-600); // would be blunder
        check(search::classifyMove(input).cls == search::MoveClass::Book, "book beats blunder");

        input.played = search::MoverScore::centipawns(30);
        input.playedIsBest = true;
        input.sacrifice = true; // would be brilliant
        check(search::classifyMove(input).cls == search::MoveClass::Book,
              "book beats brilliant");

        // Without the book flag the same input is judged by eval as before.
        input.book = false;
        input.sacrifice = false;
        check(search::classifyMove(input).cls == search::MoveClass::Best, "no book: best");

        check(std::string(search::moveClassName(search::MoveClass::Book)) == "book", "label name");

        // analyzeMove with limits.book: no search, label book.
        const chess::Position start = chess::Position::startingPosition();
        const auto e4 = chess::parseUciMove(start, "e2e4");
        search::AnalyzeLimits limits;
        limits.book = true;
        const search::MoveAnalysis analysis = search::analyzeMove(start, *e4, {}, limits);
        check(analysis.ok && analysis.result.cls == search::MoveClass::Book &&
                  analysis.searches == 0,
              "analyzeMove book: no search, book label");
        std::cout << "  " << search::describeAnalysis(*e4, analysis) << "\n";
    }

    void traceTests()
    {
        const chess::Position start = chess::Position::startingPosition();

        // All five moves in book.
        {
            const auto moves = uciMoves({"e2e4", "e7e5", "g1f3", "b8c6", "f1b5"});
            const search::BookTrace trace = search::traceBook(start, moves);
            bool all = trace.moveInBook.size() == 5;

            for (const bool inBook : trace.moveInBook)
            {
                all = all && inBook;
            }

            check(all && trace.inBook, "Ruy Lopez: every move is book");
            check(startsWith(search::openingText(trace.lastOpening), "C60 Ruy Lopez"),
                  "trace: last opening Ruy Lopez");
        }

        // 3.Ng1 leaves the book. 3...Nb8 returns to the position after
        // 1.e4 e5 (a book position), but the game stays out of book.
        {
            const auto moves =
                uciMoves({"e2e4", "e7e5", "g1f3", "b8c6", "f3g1", "c6b8", "g1f3"});
            const search::BookTrace trace = search::traceBook(start, moves);

            chess::Position back;
            uciMoves({"e2e4", "e7e5", "g1f3", "b8c6", "f3g1", "c6b8"}, &back);
            check(search::OpeningBook::instance().lookup(back) != nullptr,
                  "position after 3...Nb8 is a book position (same as 1.e4 e5)");

            check(trace.moveInBook.size() == 7, "trace size");
            check(trace.moveInBook[0] && trace.moveInBook[1] && trace.moveInBook[2] &&
                      trace.moveInBook[3],
                  "first four moves book");
            check(!trace.moveInBook[4], "3.Ng1 is out of book");
            check(!trace.moveInBook[5], "3...Nb8 not book: game already left the book");
            check(!trace.moveInBook[6], "4.Nf3 not book either");
            check(!trace.inBook, "game is out of book");

            const std::string last = search::openingText(trace.lastOpening);
            std::cout << "  last opening after leaving book: " << last << "\n";
            check(!last.empty() && last == nameAfter({"e2e4", "e7e5", "g1f3", "b8c6"}),
                  "last opening stays the one before leaving the book");
        }

        // Out of book from move 1 (in this data every first move is named,
        // so use a FEN start that is not a book position).
        {
            const chess::Position odd =
                chess::Position::fromFEN("4k3/8/8/8/8/8/4P3/4K3 w - - 0 1");
            const auto e4 = chess::parseUciMove(odd, "e2e4");
            const search::BookTrace trace = search::traceBook(odd, {*e4});
            check(!trace.inBook && !trace.moveInBook[0] && trace.lastOpening == nullptr,
                  "non-book FEN start: never in book");
        }
    }

    void uciTests()
    {
        std::ostringstream out;
        search::UciEngine engine(out);
        engine.handleCommand("uci");
        engine.handleCommand("setoption name MoveClassifiers value true");

        out.str("");
        engine.handleCommand("position startpos moves e2e4 e7e5 g1f3 b8c6 f1b5");
        std::cout << "  uci: " << out.str();
        check(out.str().find("info string classify move f1b5 class book rule opening-book searches 0 opening C60 Ruy Lopez") !=
                  std::string::npos,
              "uci: book label and opening name");

        // Out of book: eval label, opening name of the last book position.
        out.str("");
        engine.handleCommand("position startpos moves e2e4 e7e5 g1f3 b8c6 f3g1");
        std::cout << "  uci: " << out.str();
        check(out.str().find("class book") == std::string::npos &&
                  out.str().find("info string classify move f3g1 class ") != std::string::npos &&
                  out.str().find(" opening C") != std::string::npos,
              "uci: out of book move gets an eval label");

        // Default off: nothing printed.
        engine.handleCommand("setoption name MoveClassifiers value false");
        out.str("");
        engine.handleCommand("position startpos moves e2e4");
        check(out.str().find("classify") == std::string::npos, "uci off: nothing");
        engine.handleCommand("quit");
    }

} // namespace

int main()
{
    loadTests();
    sanTests();
    lookupTests();
    bookLabelTests();
    traceTests();
    uciTests();

    if (failures == 0)
    {
        std::cout << "All opening book tests passed\n";
        return 0;
    }

    std::cerr << failures << " opening book test(s) failed\n";
    return 1;
}
