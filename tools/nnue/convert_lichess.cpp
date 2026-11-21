// Streaming converter: Lichess evaluation database -> compact NNUE training
// records (docs/NNUE_ENGINE_PLAN.md section 2).
//
// The database is NEVER decompressed to disk. Pipe it in:
//
//   zstd -dc data/raw/lichess_db_eval.jsonl.zst |
//       convert_lichess <out.bin> [keep_probability] [seed]
//
// (run the pipe in Git Bash or cmd.exe, not Windows PowerShell 5.1).
//
// Per line (one position):
//   - each line is sampled with probability keep_probability (Bernoulli, so
//     the sample is spread evenly over the whole stream)
//   - take the eval with the greatest depth (ties: more knodes), drop it if
//     depth < 20, take pvs[0], drop mate scores
//   - drop invalid FENs, positions in check, and positions whose best move
//     is a capture (incl. en passant) or a promotion (quiet positions only)
//   - cp is White's view -> stored from the side to move's view, clamped to
//     +-10000
//
// Output record (72 bytes, little-endian, packed) as in the plan:
//   uint16 features[32]  White-perspective indices, 0xFFFF = empty slot
//                        index = colour*384 + (type-1)*64 + square
//                        (colour white=0 black=1, type P..K = 1..6, a1 = 0)
//   int16  score         side-to-move cp
//   uint8  stm           0 = White to move, 1 = Black
//   uint8  piece_count
//   uint8  depth         min(depth, 255)
//   uint8  flags         always 0 here (non-quiet positions are dropped)
//   uint16 best_move     from | to << 6 | promo << 12
// The Lichess eval DB has no game results, so no result field is stored.

#include "chess/position.hpp"
#include "search/search_board.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace
{

#pragma pack(push, 1)
    struct Record
    {
        std::uint16_t features[32];
        std::int16_t score;
        std::uint8_t stm;
        std::uint8_t pieceCount;
        std::uint8_t depth;
        std::uint8_t flags;
        std::uint16_t bestMove;
    };
#pragma pack(pop)
    static_assert(sizeof(Record) == 72);

    struct Stats
    {
        std::uint64_t lines = 0, sampled = 0, badJson = 0, shallow = 0,
                      mate = 0, invalid = 0, inCheck = 0, badMove = 0,
                      capture = 0, promotion = 0, kept = 0;
    };

    struct Pv
    {
        bool isMate = false;
        long value = 0;
        std::string_view line;
    };

    // Minimal scanner for the fixed Lichess JSON layout.
    struct Scanner
    {
        std::string_view s;
        std::size_t i = 0;
        bool ok = true;

        void ws()
        {
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t' ||
                                    s[i] == '\r' || s[i] == '\n'))
                ++i;
        }
        bool eat(char c)
        {
            ws();
            if (i < s.size() && s[i] == c)
            {
                ++i;
                return true;
            }
            return false;
        }
        bool peek(char c)
        {
            ws();
            return i < s.size() && s[i] == c;
        }
        std::string_view str()
        {
            ws();
            if (i >= s.size() || s[i] != '"')
            {
                ok = false;
                return {};
            }
            const std::size_t start = ++i;
            while (i < s.size() && s[i] != '"')
            {
                if (s[i] == '\\')
                    ++i;
                ++i;
            }
            if (i >= s.size())
            {
                ok = false;
                return {};
            }
            return s.substr(start, i++ - start);
        }
        long num()
        {
            ws();
            bool neg = false;
            if (i < s.size() && s[i] == '-')
            {
                neg = true;
                ++i;
            }
            long v = 0;
            bool any = false;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9')
            {
                v = v * 10 + (s[i++] - '0');
                any = true;
            }
            // Fractions / exponents never occur, but skip them if they do.
            while (i < s.size() && (s[i] == '.' || s[i] == 'e' ||
                                    s[i] == 'E' || s[i] == '+' ||
                                    (s[i] >= '0' && s[i] <= '9')))
                ++i;
            if (!any)
                ok = false;
            return neg ? -v : v;
        }
        void skipValue()
        {
            ws();
            if (i >= s.size())
            {
                ok = false;
                return;
            }
            if (s[i] == '"')
            {
                str();
                return;
            }
            if (s[i] == '{' || s[i] == '[')
            {
                int depth = 0;
                while (i < s.size())
                {
                    const char c = s[i];
                    if (c == '"')
                    {
                        str();
                        continue;
                    }
                    if (c == '{' || c == '[')
                        ++depth;
                    else if (c == '}' || c == ']')
                    {
                        if (--depth == 0)
                        {
                            ++i;
                            return;
                        }
                    }
                    ++i;
                }
                ok = false;
                return;
            }
            // number / true / false / null
            while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']')
                ++i;
        }
    };

    // Parses one pv object {"cp":x,"line":"..."} or {"mate":n,...}.
    bool parsePv(Scanner &sc, Pv &pv)
    {
        if (!sc.eat('{'))
            return false;
        bool haveScore = false;
        while (sc.ok && !sc.eat('}'))
        {
            const std::string_view key = sc.str();
            if (!sc.eat(':'))
                return false;
            if (key == "cp")
            {
                pv.isMate = false;
                pv.value = sc.num();
                haveScore = true;
            }
            else if (key == "mate")
            {
                pv.isMate = true;
                pv.value = sc.num();
                haveScore = true;
            }
            else if (key == "line")
                pv.line = sc.str();
            else
                sc.skipValue();
            sc.eat(',');
        }
        return sc.ok && haveScore;
    }

    struct Best
    {
        long depth = -1;
        long knodes = -1;
        Pv pv;
        bool havePv = false;
    };

    // Returns false on malformed JSON.
    bool parseLine(std::string_view line, std::string_view &fen, Best &best)
    {
        Scanner sc{line};
        if (!sc.eat('{'))
            return false;
        bool haveFen = false;
        while (sc.ok && !sc.eat('}'))
        {
            const std::string_view key = sc.str();
            if (!sc.eat(':'))
                return false;
            if (key == "fen")
            {
                fen = sc.str();
                haveFen = true;
            }
            else if (key == "evals")
            {
                if (!sc.eat('['))
                    return false;
                while (sc.ok && !sc.eat(']'))
                {
                    if (!sc.eat('{'))
                        return false;
                    long depth = 0, knodes = 0;
                    Pv first;
                    bool haveFirst = false;
                    while (sc.ok && !sc.eat('}'))
                    {
                        const std::string_view k = sc.str();
                        if (!sc.eat(':'))
                            return false;
                        if (k == "depth")
                            depth = sc.num();
                        else if (k == "knodes")
                            knodes = sc.num();
                        else if (k == "pvs")
                        {
                            if (!sc.eat('['))
                                return false;
                            bool firstPv = true;
                            while (sc.ok && !sc.eat(']'))
                            {
                                if (firstPv)
                                {
                                    haveFirst = parsePv(sc, first);
                                    firstPv = false;
                                }
                                else
                                    sc.skipValue();
                                sc.eat(',');
                            }
                        }
                        else
                            sc.skipValue();
                        sc.eat(',');
                    }
                    if (haveFirst &&
                        (depth > best.depth ||
                         (depth == best.depth && knodes > best.knodes)))
                    {
                        best.depth = depth;
                        best.knodes = knodes;
                        best.pv = first;
                        best.havePv = true;
                    }
                    sc.eat(',');
                }
            }
            else
                sc.skipValue();
            sc.eat(',');
        }
        return sc.ok && haveFen;
    }

    std::uint64_t rngState = 0;
    std::uint64_t nextRandom()
    {
        rngState += 0x9E3779B97F4A7C15ULL;
        std::uint64_t x = rngState;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
        return x ^ (x >> 31);
    }

    int squareOf(char file, char rank)
    {
        if (file < 'a' || file > 'h' || rank < '1' || rank > '8')
            return -1;
        return (rank - '1') * 8 + (file - 'a');
    }

    void printStats(const Stats &st, double seconds, const char *tag)
    {
        std::fprintf(stderr,
                     "[%7.0fs] %s lines %llu sampled %llu kept %llu | bad_json "
                     "%llu shallow %llu mate %llu invalid %llu in_check %llu "
                     "bad_move %llu capture %llu promotion %llu\n",
                     seconds, tag, (unsigned long long)st.lines,
                     (unsigned long long)st.sampled,
                     (unsigned long long)st.kept,
                     (unsigned long long)st.badJson,
                     (unsigned long long)st.shallow,
                     (unsigned long long)st.mate,
                     (unsigned long long)st.invalid,
                     (unsigned long long)st.inCheck,
                     (unsigned long long)st.badMove,
                     (unsigned long long)st.capture,
                     (unsigned long long)st.promotion);
        std::fflush(stderr);
    }

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2)
    {
        std::fprintf(stderr,
                     "usage: zstd -dc lichess_db_eval.jsonl.zst | "
                     "convert_lichess <out.bin> [keep=0.32] [seed=1] "
                     "[max_lines=0]\n");
        return 2;
    }

    const char *outPath = argv[1];
    const double keep = argc > 2 ? std::atof(argv[2]) : 0.32;
    rngState = argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 1;
    const std::uint64_t maxLines =
        argc > 4 ? std::strtoull(argv[4], nullptr, 10) : 0;
    const std::uint64_t threshold =
        keep >= 1.0 ? ~0ULL
                    : static_cast<std::uint64_t>(keep * 18446744073709551616.0);

    std::FILE *out = std::fopen(outPath, "wb");
    if (!out)
    {
        std::fprintf(stderr, "cannot open %s\n", outPath);
        return 1;
    }
    std::setvbuf(out, nullptr, _IOFBF, 1 << 22);

    // Fast stdin line reader (binary, large buffer).
    std::FILE *in = stdin;
#ifdef _WIN32
    std::freopen(nullptr, "rb", stdin);
#endif
    std::setvbuf(in, nullptr, _IOFBF, 1 << 24);

    Stats st;
    const auto t0 = std::chrono::steady_clock::now();
    const auto elapsed = [&]
    {
        return std::chrono::duration<double>(
                   std::chrono::steady_clock::now() - t0)
            .count();
    };

    std::vector<char> buf(1 << 24);
    std::string carry;
    std::string fenStr;
    std::vector<Record> pending;
    pending.reserve(1 << 16);

    const auto handleLine = [&](std::string_view line)
    {
        if (line.empty())
            return;
        ++st.lines;
        if (st.lines % 5000000 == 0)
            printStats(st, elapsed(), "progress");

        if (nextRandom() >= threshold)
            return;
        ++st.sampled;

        std::string_view fen;
        Best best;
        if (!parseLine(line, fen, best))
        {
            ++st.badJson;
            return;
        }
        if (!best.havePv || best.depth < 20)
        {
            ++st.shallow;
            return;
        }
        if (best.pv.isMate)
        {
            ++st.mate;
            return;
        }

        fenStr.assign(fen);
        fenStr += " 0 1";
        chess::Position pos;
        try
        {
            pos = chess::Position::fromFEN(fenStr);
        }
        catch (...)
        {
            ++st.invalid;
            return;
        }

        const search::SearchBoard board(pos);
        if (board.inCheck())
        {
            ++st.inCheck;
            return;
        }

        const int stm = pos.sideToMove() == chess::Color::White ? 0 : 1;
        const std::string_view mv = best.pv.line.substr(
            0, best.pv.line.find(' '));
        if (mv.size() < 4)
        {
            ++st.badMove;
            return;
        }
        const int from = squareOf(mv[0], mv[1]);
        const int to = squareOf(mv[2], mv[3]);
        if (from < 0 || to < 0)
        {
            ++st.badMove;
            return;
        }
        const chess::Piece mover = pos.pieceAt(static_cast<chess::Square>(from));
        if (mover.isEmpty() ||
            (mover.color == chess::Color::White ? 0 : 1) != stm)
        {
            ++st.badMove;
            return;
        }
        const chess::Piece target = pos.pieceAt(static_cast<chess::Square>(to));
        const bool enPassant = mover.type == chess::PieceType::Pawn &&
                               (from & 7) != (to & 7) && target.isEmpty();
        if (!target.isEmpty() || enPassant)
        {
            ++st.capture;
            return;
        }
        int promo = 0;
        if (mv.size() >= 5)
        {
            ++st.promotion;
            return;
        }

        Record r{};
        std::memset(r.features, 0xFF, sizeof(r.features));
        int n = 0;
        for (int sq = 0; sq < 64 && n < 32; ++sq)
        {
            const chess::Piece p = pos.pieceAt(static_cast<chess::Square>(sq));
            if (p.isEmpty())
                continue;
            const int colour = p.color == chess::Color::White ? 0 : 1;
            r.features[n++] = static_cast<std::uint16_t>(
                colour * 384 + (static_cast<int>(p.type) - 1) * 64 + sq);
        }
        long cp = best.pv.value;
        if (stm)
            cp = -cp;
        if (cp > 10000)
            cp = 10000;
        if (cp < -10000)
            cp = -10000;
        r.score = static_cast<std::int16_t>(cp);
        r.stm = static_cast<std::uint8_t>(stm);
        r.pieceCount = static_cast<std::uint8_t>(n);
        r.depth = static_cast<std::uint8_t>(best.depth > 255 ? 255 : best.depth);
        r.flags = 0;
        r.bestMove = static_cast<std::uint16_t>(from | to << 6 | promo << 12);
        pending.push_back(r);
        ++st.kept;
        if (pending.size() == pending.capacity())
        {
            std::fwrite(pending.data(), sizeof(Record), pending.size(), out);
            pending.clear();
        }
    };

    bool stop = false;
    while (!stop)
    {
        const std::size_t got = std::fread(buf.data(), 1, buf.size(), in);
        if (got == 0)
            break;
        std::size_t start = 0;
        for (std::size_t k = 0; k < got; ++k)
        {
            if (buf[k] != '\n')
                continue;
            if (!carry.empty())
            {
                carry.append(buf.data() + start, k - start);
                handleLine(carry);
                carry.clear();
            }
            else
                handleLine(std::string_view(buf.data() + start, k - start));
            start = k + 1;
            if (maxLines && st.lines >= maxLines)
            {
                stop = true;
                break;
            }
        }
        if (!stop)
            carry.append(buf.data() + start, got - start);
    }
    if (!stop && !carry.empty())
        handleLine(carry);

    std::fwrite(pending.data(), sizeof(Record), pending.size(), out);
    std::fclose(out);
    printStats(st, elapsed(), "done");
    std::printf("kept %llu records (%llu bytes) -> %s\n",
                (unsigned long long)st.kept,
                (unsigned long long)(st.kept * sizeof(Record)), outPath);
    return 0;
}
