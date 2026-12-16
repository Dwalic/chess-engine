// NNUE tests (docs/NNUE_ENGINE_PLAN.md section 3.5):
//   1. file format: save / load round trip, checksum and error handling
//   2. incremental = full refresh: random legal games with make / unmake on
//      SearchBoard; the lazily updated accumulator must equal a full refresh
//      exactly (int16) after every make and every unmake
//   3. symmetry: eval(position) == eval(colour-flipped position)
//   4. quantisation: if the trained net and the PyTorch reference positions
//      exist, the C++ integer eval must be within 5 cp of PyTorch
// 1-3 run for both feature sets: plain 768 (option 1) and 768 x 8 mirrored
// king buckets (option 2; a king move that changes its own king bucket
// rebuilds that perspective from scratch).
//
// Usage: nnue_tests [net.nnue] [test_positions.txt]
//   defaults: nets/nn512_v1.nnue tools/nnue/test_positions.txt (relative to
//   the working directory; ctest runs it from the source directory)

#include "chess/position.hpp"
#include "nnue/nnue.hpp"
#include "search/search_board.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

    int failures = 0;

    void require(bool ok, const std::string &what)
    {
        if (!ok)
        {
            ++failures;
            std::cerr << "FAIL: " << what << "\n";
        }
    }

    std::uint64_t rngState = 12345;

    std::uint64_t nextRandom()
    {
        rngState += 0x9E3779B97F4A7C15ULL;
        std::uint64_t x = rngState;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return x ^ (x >> 31);
    }

    int randomInt(int lo, int hi) // inclusive
    {
        return lo + static_cast<int>(nextRandom() %
                                     static_cast<std::uint64_t>(hi - lo + 1));
    }

    // Random network with the value ranges a trained one has (weights
    // clipped to +-1.98: +-505 after x255, output +-127 after x64).
    std::unique_ptr<nnue::Network> randomNetwork(
        std::uint32_t featureSet = nnue::FeatureSetPlain768)
    {
        auto net = std::make_unique<nnue::Network>();
        net->featureSet = featureSet;

        for (auto &w : net->ftWeights)
            w = static_cast<std::int16_t>(randomInt(-505, 505));
        for (auto &b : net->ftBias)
            b = static_cast<std::int16_t>(randomInt(-505, 505));
        for (auto &w : net->outWeights)
            w = static_cast<std::int16_t>(randomInt(-127, 127));
        net->outBias = randomInt(-100000, 100000);
        return net;
    }

    bool sameAccumulator(const nnue::Accumulator &a,
                         const nnue::Accumulator &b)
    {
        return std::memcmp(a.values, b.values, sizeof(a.values)) == 0;
    }

    void testFileFormat(std::uint32_t featureSet)
    {
        const auto net = randomNetwork(featureSet);
        const std::size_t ftBytes =
            sizeof(std::int16_t) * nnue::Inputs * nnue::Hidden *
            nnue::bucketCount(featureSet);
        // Unique per process: ctest runs chess_nnue and chess_nnue_hka in
        // parallel from the same working directory.
        const std::string path = "nnue_tests_tmp_" +
                                 std::to_string(std::random_device{}()) +
                                 "_" + std::to_string(featureSet) + ".nnue";
        require(nnue::saveNetwork(*net, path), "save network");

        std::string error;
        const auto loaded = nnue::loadNetwork(path, error);
        require(loaded != nullptr, "load saved network: " + error);

        if (loaded)
        {
            require(loaded->featureSet == featureSet &&
                        std::memcmp(loaded->ftWeights, net->ftWeights,
                                    ftBytes) == 0 &&
                        std::memcmp(loaded->ftBias, net->ftBias,
                                    sizeof(net->ftBias)) == 0 &&
                        std::memcmp(loaded->outWeights, net->outWeights,
                                    sizeof(net->outWeights)) == 0 &&
                        loaded->outBias == net->outBias,
                    "round trip keeps every value");
        }

        // Flip one byte in the middle: the checksum must catch it.
        {
            std::fstream f(path, std::ios::in | std::ios::out |
                                     std::ios::binary);
            f.seekg(1000);
            char c = 0;
            f.read(&c, 1);
            c = static_cast<char>(c ^ 0x5A);
            f.seekp(1000);
            f.write(&c, 1);
        }
        require(nnue::loadNetwork(path, error) == nullptr &&
                    error == "checksum mismatch",
                "corrupted file rejected (" + error + ")");
        std::remove(path.c_str());

        require(nnue::loadNetwork("does_not_exist.nnue", error) == nullptr,
                "missing file rejected");

        // A failed EvalFile leaves the search on the piece-square eval.
        require(!nnue::setActiveNetwork("does_not_exist.nnue", error) &&
                    nnue::activeNetwork() == nullptr,
                "failed load falls back to piece-square (no active net)");
        require(nnue::setActiveNetwork("", error) &&
                    nnue::activeNetwork() == nullptr,
                "empty EvalFile = piece-square");

        std::cout << "file format (feature set " << featureSet << "): ok\n";
    }

    std::vector<chess::Move> legalMoves(search::SearchBoard &board)
    {
        const bool inCheck = board.inCheck();
        search::MoveList list;
        board.generate(list, inCheck);
        std::vector<chess::Move> moves;

        for (int i = 0; i < list.count; ++i)
        {
            if (board.isLegal(list.moves[i], inCheck))
                moves.push_back(list.moves[i]);
        }

        return moves;
    }

    void testIncremental(const nnue::Network &net, const char *label,
                         int games)
    {
        const std::vector<std::string> starts = {
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
            // Kiwipete: castling both ways, en passant, promotions soon.
            "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - "
            "0 1",
            // Promotions with and without capture.
            "r3k2r/1P4P1/8/8/8/8/1p4p1/R3K2R w KQkq - 0 1",
            "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
            // Open kings: many king-bucket and mirror changes.
            "8/3k4/8/2pP4/8/4K3/5R2/8 w - - 0 1",
            "r3k3/8/8/3q4/8/8/3Q4/4K2R w Kq - 0 1"};

        std::uint64_t checks = 0, moves = 0;
        int castles = 0, enPassants = 0, promotions = 0, captures = 0;
        nnue::Accumulator full;

        for (int g = 0; g < games; ++g)
        {
            search::SearchBoard board(
                chess::Position::fromFEN(starts[g % starts.size()]));
            board.enableNnue(&net);

            std::vector<chess::Move> played;
            std::vector<search::SearchBoard::Undo> undos;
            const int length = randomInt(20, 200);

            for (int ply = 0; ply < length; ++ply)
            {
                const auto moves_ = legalMoves(board);

                if (moves_.empty() || board.halfmoveClock() >= 100)
                    break;

                const chess::Move move =
                    moves_[nextRandom() % moves_.size()];
                const bool capture =
                    move.type == chess::MoveType::EnPassant ||
                    !board.isQuiet(move);
                castles += move.type == chess::MoveType::Castling;
                enPassants += move.type == chess::MoveType::EnPassant;
                promotions += move.type == chess::MoveType::Promotion;
                captures += capture;

                undos.push_back(board.make(move));
                played.push_back(move);
                ++moves;

                // Lazy: only look at the accumulator at some plies, so the
                // catch-up over several recorded moves is tested too.
                if (nextRandom() % 3 == 0)
                {
                    board.nnueRefresh(net, full);
                    require(sameAccumulator(board.nnueAccumulator(), full),
                            std::string(label) +
                                ": incremental != full after make, game " +
                                std::to_string(g) + " ply " +
                                std::to_string(ply));
                    ++checks;
                }
            }

            while (!played.empty())
            {
                board.unmake(played.back(), undos.back());
                played.pop_back();
                undos.pop_back();

                if (nextRandom() % 2 == 0)
                {
                    board.nnueRefresh(net, full);
                    require(sameAccumulator(board.nnueAccumulator(), full),
                            std::string(label) +
                                ": incremental != full after unmake, game " +
                                std::to_string(g));
                    ++checks;
                }
            }

            board.nnueRefresh(net, full);
            require(sameAccumulator(board.nnueAccumulator(), full),
                    std::string(label) + ": root accumulator changed");
            ++checks;
        }

        std::cout << "incremental = full (" << label << "): " << games
                  << " random games, " << moves << " moves, " << checks
                  << " exact comparisons (castling " << castles
                  << ", en passant " << enPassants << ", promotions "
                  << promotions << ", captures " << captures << ")\n";
    }

    chess::Position colourFlip(const chess::Position &p)
    {
        chess::Position q = p;

        for (int sq = 0; sq < 64; ++sq)
            q.setPiece(static_cast<chess::Square>(sq), chess::Piece{});

        for (int sq = 0; sq < 64; ++sq)
        {
            const chess::Piece piece = p.pieceAt(static_cast<chess::Square>(sq));

            if (!piece.isEmpty())
            {
                q.setPiece(static_cast<chess::Square>(sq ^ 56),
                           {piece.type, chess::opposite(piece.color)});
            }
        }

        q.setSideToMove(chess::opposite(p.sideToMove()));
        return q;
    }

    void testSymmetry(const nnue::Network &net, const char *label)
    {
        int positions = 0;

        for (int g = 0; g < 20; ++g)
        {
            chess::Position pos = chess::Position::startingPosition();
            search::SearchBoard board(pos);

            for (int ply = 0; ply < 60; ++ply)
            {
                const auto moves = legalMoves(board);

                if (moves.empty())
                    break;

                const chess::Move move = moves[nextRandom() % moves.size()];
                board.make(move);
                pos.makeMove(move);

                search::SearchBoard a(pos);
                search::SearchBoard b(colourFlip(pos));
                a.enableNnue(&net);
                b.enableNnue(&net);
                require(a.evaluateNnue() == b.evaluateNnue(),
                        "symmetry: eval differs for " + pos.toFEN());
                ++positions;
            }
        }

        std::cout << "symmetry (" << label << "): " << positions
                  << " positions ok\n";
    }

    void testAgainstPyTorch(const std::string &netPath,
                            const std::string &positionsPath)
    {
        std::string error;
        const auto net = nnue::loadNetwork(netPath, error);
        std::ifstream in(positionsPath);

        if (!net || !in)
        {
            std::cout << "pytorch comparison: skipped (" << netPath << " or "
                      << positionsPath << " not available"
                      << (net ? "" : ": " + error) << ")\n";
            return;
        }

        testIncremental(*net, "trained net", 100);

        std::string line;
        int n = 0, within5 = 0, exactQuant = 0;
        double maxDiff = 0, sumDiff = 0;

        while (std::getline(in, line))
        {
            if (line.empty() || line[0] == '#')
                continue;

            // fen | pytorch float cp | python integer-emulation cp
            const auto bar1 = line.find('|');
            const auto bar2 = line.find('|', bar1 + 1);
            const std::string fen = line.substr(0, bar1);
            const double floatCp = std::stod(line.substr(bar1 + 1));
            const int quantCp = std::stoi(line.substr(bar2 + 1));

            search::SearchBoard board(chess::Position::fromFEN(fen));
            board.enableNnue(net.get());
            const int cp = board.evaluateNnue();
            const double diff = std::fabs(cp - floatCp);

            maxDiff = std::max(maxDiff, diff);
            sumDiff += diff;
            within5 += diff <= 5.0;
            exactQuant += cp == quantCp;
            ++n;
        }

        require(n > 0, "no reference positions read");
        require(exactQuant == n,
                "C++ integer eval must equal the Python integer emulation (" +
                    std::to_string(exactQuant) + "/" + std::to_string(n) + ")");
        require(maxDiff <= 5.0, "C++ vs PyTorch float differs by more than 5 cp "
                                "(max " + std::to_string(maxDiff) + ")");

        std::printf("pytorch comparison: %d positions, |C++ - PyTorch| mean "
                    "%.2f cp, max %.2f cp, within 5 cp %d/%d, equal to Python "
                    "integer emulation %d/%d\n",
                    n, n ? sumDiff / n : 0.0, maxDiff, within5, n, exactQuant,
                    n);
    }

} // namespace

int main(int argc, char **argv)
{
    const std::string netPath = argc > 1 ? argv[1] : "nets/nn512_v1.nnue";
    const std::string positionsPath =
        argc > 2 ? argv[2] : "tools/nnue/test_positions.txt";

    try
    {
        testFileFormat(nnue::FeatureSetPlain768);
        testFileFormat(nnue::FeatureSetKingBuckets8);
        const auto net = randomNetwork();
        testIncremental(*net, "random net", 400);
        testSymmetry(*net, "random net");
        const auto kbNet = randomNetwork(nnue::FeatureSetKingBuckets8);
        testIncremental(*kbNet, "random king-bucket net", 400);
        testSymmetry(*kbNet, "random king-bucket net");
        testAgainstPyTorch(netPath, positionsPath);
    }
    catch (const std::exception &e)
    {
        std::cerr << "exception: " << e.what() << "\n";
        return 1;
    }

    if (failures)
    {
        std::cerr << failures << " NNUE test failure(s)\n";
        return 1;
    }

    std::cout << "all NNUE tests passed\n";
    return 0;
}
