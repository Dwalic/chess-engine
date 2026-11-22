#include "nnue/nnue.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

// AVX2 kernels for the incremental update and the output layer. They are
// compiled with a per-function target attribute and picked at run time, so
// they are also used when the file is built without -mavx2 (e.g. CLion's
// Debug profile). GCC only: unoptimised builds keep the plain loops (MinGW
// GCC does not align 32-byte stack spills, which -O0 would produce).
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && \
    defined(__OPTIMIZE__)
#include <immintrin.h>
#define NNUE_HAVE_AVX2_KERNELS 1
#define NNUE_AVX2 __attribute__((target("avx2")))
#else
#define NNUE_HAVE_AVX2_KERNELS 0
#endif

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

        inline void subRow(std::int16_t *out, const std::int16_t *w) noexcept
        {
            for (int i = 0; i < Hidden; ++i)
            {
                out[i] = static_cast<std::int16_t>(out[i] - w[i]);
            }
        }

#if NNUE_HAVE_AVX2_KERNELS
        bool useAvx2() noexcept
        {
#if defined(__AVX2__)
            return true;
#else
            static const bool supported = __builtin_cpu_supports("avx2");
            return supported;
#endif
        }

        // child = parent + rows(a) - rows(s) for one perspective, NA / NS
        // rows. 16-bit lanes wrap exactly like the scalar int16 casts.
        template <int NA, int NS>
        NNUE_AVX2 void updateAvx2(const std::int16_t *in, std::int16_t *out,
                                  const std::int16_t *const *a,
                                  const std::int16_t *const *s) noexcept
        {
            for (int i = 0; i < Hidden; i += 16)
            {
                __m256i v = _mm256_loadu_si256(
                    reinterpret_cast<const __m256i *>(in + i));

                for (int k = 0; k < NA; ++k)
                {
                    v = _mm256_add_epi16(
                        v, _mm256_loadu_si256(
                               reinterpret_cast<const __m256i *>(a[k] + i)));
                }

                for (int k = 0; k < NS; ++k)
                {
                    v = _mm256_sub_epi16(
                        v, _mm256_loadu_si256(
                               reinterpret_cast<const __m256i *>(s[k] + i)));
                }

                _mm256_storeu_si256(reinterpret_cast<__m256i *>(out + i), v);
            }
        }

        // sum_i clamp(x_i, 0, QA)^2 * w_i over both halves, exactly.
        // x = clamp(acc) <= 255 and |w| <= 128 (checked when the network is
        // loaded), so x * w fits in int16 (vpmullw) and madd(x * w, x) gives
        // exact int32 pair sums. Each int32 lane collects 128 terms of at
        // most 255 * 255 * 128 (< 2^30 in total), then the lanes are added
        // in int64.
        NNUE_AVX2 std::int64_t outputSumAvx2(const std::int16_t *us,
                                             const std::int16_t *them,
                                             const std::int16_t *w) noexcept
        {
            const __m256i zero = _mm256_setzero_si256();
            const __m256i qa = _mm256_set1_epi16(QA);
            __m256i sum0 = zero;
            __m256i sum1 = zero;

            for (int i = 0; i < Hidden; i += 16)
            {
                const __m256i x0 = _mm256_min_epi16(
                    _mm256_max_epi16(
                        _mm256_loadu_si256(
                            reinterpret_cast<const __m256i *>(us + i)),
                        zero),
                    qa);
                const __m256i x1 = _mm256_min_epi16(
                    _mm256_max_epi16(
                        _mm256_loadu_si256(
                            reinterpret_cast<const __m256i *>(them + i)),
                        zero),
                    qa);
                const __m256i w0 = _mm256_loadu_si256(
                    reinterpret_cast<const __m256i *>(w + i));
                const __m256i w1 = _mm256_loadu_si256(
                    reinterpret_cast<const __m256i *>(w + Hidden + i));

                sum0 = _mm256_add_epi32(
                    sum0, _mm256_madd_epi16(_mm256_mullo_epi16(x0, w0), x0));
                sum1 = _mm256_add_epi32(
                    sum1, _mm256_madd_epi16(_mm256_mullo_epi16(x1, w1), x1));
            }

            const __m256i wide = _mm256_add_epi64(
                _mm256_add_epi64(
                    _mm256_cvtepi32_epi64(_mm256_castsi256_si128(sum0)),
                    _mm256_cvtepi32_epi64(_mm256_extracti128_si256(sum0, 1))),
                _mm256_add_epi64(
                    _mm256_cvtepi32_epi64(_mm256_castsi256_si128(sum1)),
                    _mm256_cvtepi32_epi64(_mm256_extracti128_si256(sum1, 1))));
            const __m128i half = _mm_add_epi64(
                _mm256_castsi256_si128(wide),
                _mm256_extracti128_si256(wide, 1));

            return _mm_cvtsi128_si64(half) + _mm_extract_epi64(half, 1);
        }
#endif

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

        // The exporter clips output weights to +-127 (x QB = 64); the
        // output layer relies on |w| <= 128 so that clamp(acc) * w fits in
        // 16 bits.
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

    void FinnyTable::reset(const Network &net) noexcept
    {
        for (auto &side : entries)
        {
            for (Entry &e : side)
            {
                std::memcpy(e.values, net.ftBias, sizeof(net.ftBias));
                std::memset(e.pieces, 0, sizeof(e.pieces));
            }
        }
    }

    void refreshPerspective(const Network &net, FinnyTable &table,
                            int perspective, int key,
                            const std::uint64_t pieces[16],
                            std::int16_t *out) noexcept
    {
        FinnyTable::Entry &e = table.entries[perspective][key];

        for (int code = 1; code < 15; ++code)
        {
            if ((code & 7) == 0 || (code & 7) == 7)
            {
                continue;
            }

            std::uint64_t add = pieces[code] & ~e.pieces[code];
            std::uint64_t sub = e.pieces[code] & ~pieces[code];

            while (add)
            {
                const int sq = __builtin_ctzll(add);
                add &= add - 1;
                addRow(e.values, row(net, code, sq, perspective, key));
            }

            while (sub)
            {
                const int sq = __builtin_ctzll(sub);
                sub &= sub - 1;
                subRow(e.values, row(net, code, sq, perspective, key));
            }

            e.pieces[code] = pieces[code];
        }

        std::memcpy(out, e.values, sizeof(e.values));
    }

    void updatePerspective(const Network &net, int perspective, int key,
                           const std::int16_t *in, std::int16_t *out,
                           const std::uint16_t *added, int nAdd,
                           const std::uint16_t *removed, int nSub) noexcept
    {
        const std::int16_t *a0 = row(net, added[0], perspective, key);
        const std::int16_t *s0 = row(net, removed[0], perspective, key);

#if NNUE_HAVE_AVX2_KERNELS
        if (useAvx2())
        {
            const std::int16_t *a[2] = {a0, nullptr};
            const std::int16_t *s[2] = {s0, nullptr};

            if (nSub == 2)
            {
                s[1] = row(net, removed[1], perspective, key);
            }

            if (nAdd == 2)
            {
                a[1] = row(net, added[1], perspective, key);
            }

            if (nAdd == 1 && nSub == 1)
            {
                updateAvx2<1, 1>(in, out, a, s);
            }
            else if (nAdd == 1)
            {
                updateAvx2<1, 2>(in, out, a, s);
            }
            else
            {
                updateAvx2<2, 2>(in, out, a, s);
            }

            return;
        }
#endif

        // One pass per case so every loop is a plain, vectorisable sum of a
        // fixed number of rows.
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

    int evaluate(const Network &net, const Accumulator &acc, int stm) noexcept
    {
        // Each term is at most 255 * 255 * 127 (about 8.3M), so blocks of 128
        // terms are summed in int32 and the blocks in int64: no overflow even
        // in the worst case.
        constexpr int Block = 128;
        std::int64_t total = 0;

#if NNUE_HAVE_AVX2_KERNELS
        if (useAvx2())
        {
            total = outputSumAvx2(acc.values[stm], acc.values[stm ^ 1],
                                  net.outWeights);
            const std::int64_t output = total / QA + net.outBias;
            return static_cast<int>(output * Scale / (QA * QB));
        }
#endif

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
