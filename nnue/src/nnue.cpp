#include "nnue/nnue.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace nnue
{

    namespace
    {

        constexpr std::size_t HeaderWords = 7;
        constexpr std::size_t PayloadBytes =
            HeaderWords * 4 + sizeof(std::int16_t) * Inputs * Hidden +
            sizeof(std::int16_t) * Hidden + sizeof(std::int16_t) * 2 * Hidden +
            sizeof(std::int32_t);
        constexpr std::size_t FileBytes = PayloadBytes + 4;

        std::uint32_t fnv1a(const unsigned char *data, std::size_t n) noexcept
        {
            std::uint32_t h = 2166136261u;

            for (std::size_t i = 0; i < n; ++i)
            {
                h ^= data[i];
                h *= 16777619u;
            }

            return h;
        }

        std::uint32_t readU32(const unsigned char *p) noexcept
        {
            return static_cast<std::uint32_t>(p[0]) |
                   static_cast<std::uint32_t>(p[1]) << 8 |
                   static_cast<std::uint32_t>(p[2]) << 16 |
                   static_cast<std::uint32_t>(p[3]) << 24;
        }

        void writeU32(std::vector<unsigned char> &out, std::uint32_t v)
        {
            for (int i = 0; i < 4; ++i)
            {
                out.push_back(static_cast<unsigned char>(v >> (8 * i)));
            }
        }

        struct ActiveState
        {
            std::unique_ptr<Network> net;
            std::string path;
        };

        ActiveState &active()
        {
            static ActiveState state;
            return state;
        }

        inline const std::int16_t *row(const Network &net, int code,
                                       int square, int perspective) noexcept
        {
            return net.ftWeights +
                   static_cast<std::size_t>(
                       featureIndex(perspective, code, square)) *
                       Hidden;
        }

    } // namespace

    std::unique_ptr<Network> loadNetwork(const std::string &path,
                                         std::string &error)
    {
        std::ifstream in(path, std::ios::binary);

        if (!in)
        {
            error = "cannot open " + path;
            return nullptr;
        }

        std::vector<unsigned char> data(
            (std::istreambuf_iterator<char>(in)),
            std::istreambuf_iterator<char>());

        if (data.size() != FileBytes)
        {
            error = "wrong file size " + std::to_string(data.size()) +
                    " (expected " + std::to_string(FileBytes) + ")";
            return nullptr;
        }

        const unsigned char *p = data.data();
        const std::uint32_t header[HeaderWords] = {
            readU32(p), readU32(p + 4), readU32(p + 8), readU32(p + 12),
            readU32(p + 16), readU32(p + 20), readU32(p + 24)};

        if (header[0] != Magic)
        {
            error = "bad magic";
            return nullptr;
        }

        if (header[1] != Version || header[2] != FeatureSetPlain768 ||
            header[3] != static_cast<std::uint32_t>(Hidden) ||
            header[4] != static_cast<std::uint32_t>(QA) ||
            header[5] != static_cast<std::uint32_t>(QB) ||
            header[6] != static_cast<std::uint32_t>(Scale))
        {
            error = "unsupported version / feature set / size / quantisation";
            return nullptr;
        }

        if (fnv1a(p, PayloadBytes) != readU32(p + PayloadBytes))
        {
            error = "checksum mismatch";
            return nullptr;
        }

        auto net = std::make_unique<Network>();
        std::size_t offset = HeaderWords * 4;
        const auto take = [&](void *dst, std::size_t bytes)
        {
            std::memcpy(dst, p + offset, bytes);
            offset += bytes;
        };

        take(net->ftWeights, sizeof(net->ftWeights));
        take(net->ftBias, sizeof(net->ftBias));
        take(net->outWeights, sizeof(net->outWeights));
        take(&net->outBias, sizeof(net->outBias));

        return net;
    }

    bool saveNetwork(const Network &net, const std::string &path)
    {
        std::vector<unsigned char> out;
        out.reserve(FileBytes);

        for (std::uint32_t v :
             {Magic, Version, FeatureSetPlain768,
              static_cast<std::uint32_t>(Hidden),
              static_cast<std::uint32_t>(QA), static_cast<std::uint32_t>(QB),
              static_cast<std::uint32_t>(Scale)})
        {
            writeU32(out, v);
        }

        const auto put = [&](const void *src, std::size_t bytes)
        {
            const auto *b = static_cast<const unsigned char *>(src);
            out.insert(out.end(), b, b + bytes);
        };

        put(net.ftWeights, sizeof(net.ftWeights));
        put(net.ftBias, sizeof(net.ftBias));
        put(net.outWeights, sizeof(net.outWeights));
        put(&net.outBias, sizeof(net.outBias));
        writeU32(out, fnv1a(out.data(), out.size()));

        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char *>(out.data()),
                   static_cast<std::streamsize>(out.size()));
        return static_cast<bool>(file);
    }

    const Network *activeNetwork() noexcept
    {
        return active().net.get();
    }

    const std::string &activeNetworkPath() noexcept
    {
        return active().path;
    }

    bool setActiveNetwork(const std::string &path, std::string &error)
    {
        ActiveState &state = active();
        state.net.reset();
        state.path.clear();

        if (path.empty() || path == "none" || path == "<empty>")
        {
            return true;
        }

        state.net = loadNetwork(path, error);

        if (!state.net)
        {
            return false;
        }

        state.path = path;
        return true;
    }

    void refresh(const Network &net, const std::uint8_t board[64],
                 Accumulator &acc) noexcept
    {
        for (int perspective = 0; perspective < 2; ++perspective)
        {
            std::int16_t *out = acc.values[perspective];
            std::memcpy(out, net.ftBias, sizeof(net.ftBias));

            for (int sq = 0; sq < 64; ++sq)
            {
                if (!board[sq])
                {
                    continue;
                }

                const std::int16_t *w = row(net, board[sq], sq, perspective);

                for (int i = 0; i < Hidden; ++i)
                {
                    out[i] = static_cast<std::int16_t>(out[i] + w[i]);
                }
            }
        }
    }

    void update(const Network &net, const Accumulator &parent,
                Accumulator &child, const std::uint16_t *added, int nAdd,
                const std::uint16_t *removed, int nSub) noexcept
    {
        for (int perspective = 0; perspective < 2; ++perspective)
        {
            const std::int16_t *in = parent.values[perspective];
            std::int16_t *out = child.values[perspective];
            const std::int16_t *a0 =
                row(net, added[0] >> 8, added[0] & 63, perspective);
            const std::int16_t *s0 =
                row(net, removed[0] >> 8, removed[0] & 63, perspective);

            // One pass per case so every loop is a plain, vectorisable
            // sum of a fixed number of rows.
            if (nAdd == 1 && nSub == 1)
            {
                for (int i = 0; i < Hidden; ++i)
                {
                    out[i] = static_cast<std::int16_t>(in[i] + a0[i] - s0[i]);
                }
            }
            else if (nAdd == 1)
            {
                const std::int16_t *s1 =
                    row(net, removed[1] >> 8, removed[1] & 63, perspective);

                for (int i = 0; i < Hidden; ++i)
                {
                    out[i] = static_cast<std::int16_t>(in[i] + a0[i] - s0[i] -
                                                       s1[i]);
                }
            }
            else
            {
                const std::int16_t *a1 =
                    row(net, added[1] >> 8, added[1] & 63, perspective);
                const std::int16_t *s1 =
                    row(net, removed[1] >> 8, removed[1] & 63, perspective);

                for (int i = 0; i < Hidden; ++i)
                {
                    out[i] = static_cast<std::int16_t>(in[i] + a0[i] + a1[i] -
                                                       s0[i] - s1[i]);
                }
            }
        }
    }

    int evaluate(const Network &net, const Accumulator &acc, int stm) noexcept
    {
        // Each term is at most 255 * 255 * 127 (about 8.3M), so blocks of 128
        // terms are summed in int32 and the blocks in int64: no overflow even
        // in the worst case.
        constexpr int Block = 128;
        std::int64_t total = 0;

        for (int side = 0; side < 2; ++side)
        {
            const std::int16_t *a = acc.values[side == 0 ? stm : stm ^ 1];
            const std::int16_t *w = net.outWeights + side * Hidden;

            for (int start = 0; start < Hidden; start += Block)
            {
                std::int32_t sum = 0;

                for (int i = start; i < start + Block; ++i)
                {
                    const std::int32_t x =
                        std::clamp<std::int32_t>(a[i], 0, QA);
                    sum += (x * w[i]) * x;
                }

                total += sum;
            }
        }

        const std::int64_t output = total / QA + net.outBias;
        return static_cast<int>(output * Scale / (QA * QB));
    }

} // namespace nnue
