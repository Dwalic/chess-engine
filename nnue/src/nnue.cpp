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

        constexpr std::size_t ftWeightCount(std::uint32_t featureSet) noexcept
        {
            return static_cast<std::size_t>(bucketCount(featureSet)) *
                   Inputs * Hidden;
        }

        constexpr std::size_t payloadBytes(std::uint32_t featureSet) noexcept
        {
            return HeaderWords * 4 +
                   sizeof(std::int16_t) * ftWeightCount(featureSet) +
                   sizeof(std::int16_t) * Hidden +
                   sizeof(std::int16_t) * 2 * Hidden + sizeof(std::int32_t);
        }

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
                                       int square, int perspective,
                                       int key) noexcept
        {
            return net.ftWeights +
                   static_cast<std::size_t>(
                       featureIndexKey(perspective, key, code, square)) *
                       Hidden;
        }

        inline const std::int16_t *row(const Network &net,
                                       std::uint16_t packed, int perspective,
                                       int key) noexcept
        {
            return row(net, packed >> 8, packed & 63, perspective, key);
        }

        inline void addRow(std::int16_t *out, const std::int16_t *w) noexcept
        {
            for (int i = 0; i < Hidden; ++i)
            {
                out[i] = static_cast<std::int16_t>(out[i] + w[i]);
            }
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

        if (data.size() < HeaderWords * 4)
        {
            error = "wrong file size " + std::to_string(data.size());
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

        const std::uint32_t featureSet = header[2];

        if (header[1] != Version ||
            (featureSet != FeatureSetPlain768 &&
             featureSet != FeatureSetKingBuckets8) ||
            header[3] != static_cast<std::uint32_t>(Hidden) ||
            header[4] != static_cast<std::uint32_t>(QA) ||
            header[5] != static_cast<std::uint32_t>(QB) ||
            header[6] != static_cast<std::uint32_t>(Scale))
        {
            error = "unsupported version / feature set / size / quantisation";
            return nullptr;
        }

        const std::size_t payload = payloadBytes(featureSet);

        if (data.size() != payload + 4)
        {
            error = "wrong file size " + std::to_string(data.size()) +
                    " (expected " + std::to_string(payload + 4) + ")";
            return nullptr;
        }

        if (fnv1a(p, payload) != readU32(p + payload))
        {
            error = "checksum mismatch";
            return nullptr;
        }

        auto net = std::make_unique<Network>();
        net->featureSet = featureSet;
        std::size_t offset = HeaderWords * 4;
        const auto take = [&](void *dst, std::size_t bytes)
        {
            std::memcpy(dst, p + offset, bytes);
            offset += bytes;
        };

        take(net->ftWeights,
             sizeof(std::int16_t) * ftWeightCount(featureSet));
        take(net->ftBias, sizeof(net->ftBias));
        take(net->outWeights, sizeof(net->outWeights));
        take(&net->outBias, sizeof(net->outBias));

        // Training clips output weights to +-1.98, i.e. +-127 after x QB (64).
        // Anything larger means the file did not come from that pipeline.
        // evaluate() sums clamp(acc)^2 * w in 64 bits, so this is a sanity
        // check, not an overflow guard.
        for (const std::int16_t w : net->outWeights)
        {
            if (w < -128 || w > 128)
            {
                error = "output weight " + std::to_string(w) +
                        " out of range (|w| must be <= 128)";
                return nullptr;
            }
        }

        return net;
    }

    bool saveNetwork(const Network &net, const std::string &path)
    {
        std::vector<unsigned char> out;
        out.reserve(payloadBytes(net.featureSet) + 4);

        for (std::uint32_t v :
             {Magic, Version, net.featureSet,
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

        put(net.ftWeights,
            sizeof(std::int16_t) * ftWeightCount(net.featureSet));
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
        int kingSquare[2] = {0, 0};

        for (int sq = 0; sq < 64; ++sq)
        {
            if ((board[sq] & 7) == 6)
            {
                kingSquare[board[sq] >> 3] = sq;
            }
        }

        for (int perspective = 0; perspective < 2; ++perspective)
        {
            const int key =
                kingKey(net.featureSet, perspective, kingSquare[perspective]);
            std::int16_t *out = acc.values[perspective];
            std::memcpy(out, net.ftBias, sizeof(net.ftBias));

            for (int sq = 0; sq < 64; ++sq)
            {
                if (board[sq])
                {
                    addRow(out, row(net, board[sq], sq, perspective, key));
                }
            }
        }
    }

    // Base-case refresh for one perspective:
    //   out = ftBias + sum over every active piece of W[piece]
    void refreshPerspective(const Network &net, int perspective, int key,
                            const std::uint64_t pieces[16],
                            std::int16_t *out) noexcept
    {
        std::memcpy(out, net.ftBias, sizeof(net.ftBias));

        for (int code = 1; code < 15; ++code)
        {
            if ((code & 7) == 0 || (code & 7) == 7)
            {
                continue;
            }

            std::uint64_t bb = pieces[code];

            while (bb)
            {
                const int sq = __builtin_ctzll(bb);
                bb &= bb - 1;
                addRow(out, row(net, code, sq, perspective, key));
            }
        }
    }

    // Incremental Layer-1 accumulator update:
    //   out = in + rows(added) - rows(removed)
    void updatePerspective(const Network &net, int perspective, int key,
                           const std::int16_t *in, std::int16_t *out,
                           const std::uint16_t *added, int nAdd,
                           const std::uint16_t *removed, int nSub) noexcept
    {
        const std::int16_t *a0 = row(net, added[0], perspective, key);
        const std::int16_t *s0 = row(net, removed[0], perspective, key);

        if (nAdd == 1 && nSub == 1)
        {
            for (int i = 0; i < Hidden; ++i)
            {
                out[i] = static_cast<std::int16_t>(in[i] + a0[i] - s0[i]);
            }
        }
        else if (nAdd == 1)
        {
            const std::int16_t *s1 = row(net, removed[1], perspective, key);

            for (int i = 0; i < Hidden; ++i)
            {
                out[i] =
                    static_cast<std::int16_t>(in[i] + a0[i] - s0[i] - s1[i]);
            }
        }
        else
        {
            const std::int16_t *a1 = row(net, added[1], perspective, key);
            const std::int16_t *s1 = row(net, removed[1], perspective, key);

            for (int i = 0; i < Hidden; ++i)
            {
                out[i] = static_cast<std::int16_t>(in[i] + a0[i] + a1[i] -
                                                   s0[i] - s1[i]);
            }
        }
    }

    void update(const Network &net, const Accumulator &parent,
                Accumulator &child, const std::uint16_t *added, int nAdd,
                const std::uint16_t *removed, int nSub) noexcept
    {
        for (int perspective = 0; perspective < 2; ++perspective)
        {
            updatePerspective(net, perspective, 0, parent.values[perspective],
                              child.values[perspective], added, nAdd, removed,
                              nSub);
        }
    }

    // Output layer: SCReLU activation clamp(acc, 0, QA)^2 followed by
    // weighted sum y_hat = sum(v_j * a_j) + bias, scaled to centipawns.
    int evaluate(const Network &net, const Accumulator &acc, int stm) noexcept
    {
        std::int64_t total = 0;

        for (int side = 0; side < 2; ++side)
        {
            const std::int16_t *a = acc.values[side == 0 ? stm : stm ^ 1];
            const std::int16_t *w = net.outWeights + side * Hidden;

            for (int i = 0; i < Hidden; ++i)
            {
                const std::int32_t x = std::clamp<std::int32_t>(a[i], 0, QA);
                total += static_cast<std::int64_t>(x * x) * w[i];
            }
        }

        const std::int64_t output = total / QA + net.outBias;
        return static_cast<int>(output * Scale / (QA * QB));
    }

} // namespace nnue
