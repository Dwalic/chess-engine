#pragma once

// NNUE evaluation, options 1 and 2 of docs/NNUE_ENGINE_PLAN.md:
//
//   option 1 (feature set 1): 768 plain piece-square inputs
//   option 2 (feature set 2): 768 x 8 king buckets (HalfKA-lite, mirrored)
//   -> 512 x 2 (one accumulator per perspective, shared weights)
//   -> SCReLU -> 1 output
//
// Feature index from perspective P (0 = White, 1 = Black) of a piece with
// colour c (0 = White, 1 = Black), type t (P N B R Q K = 1..6) on square sq
// (a1 = 0 .. h8 = 63):
//
//   plain:   index = (c == P ? 0 : 384) + (t - 1) * 64 + (P == 0 ? sq : sq ^ 56)
//
//   king buckets: let ks = square of P's own king,
//            rel    = P == 0 ? ks : ks ^ 56        (rank flip for Black)
//            mirror = file(ks) >= 4 ? 7 : 0         (king on e..h: flip files)
//            bucket = kingBucketLayout[rel]
//            index  = bucket * 768 + (c == P ? 0 : 384) + (t - 1) * 64
//                     + ((P == 0 ? sq : sq ^ 56) ^ mirror)
//
//   Both are written as index = kingKey / 2 * 768 + base ^ mirror where
//   kingKey = bucket * 2 + (mirror != 0). For plain nets kingKey is always 0,
//   so option 1 nets behave exactly as before. When a king move changes its
//   own side's kingKey, that perspective's accumulator is rebuilt from a
//   per-(perspective, kingKey) cache ("finny table"): only the pieces that
//   differ from the cached board are added / removed.
//
// Quantisation (all integer at inference time):
//   feature weights / bias  int16, x QA (255)
//   output weights          int16, x QB (64), [0..N) side to move,
//                                             [N..2N) other side
//   output bias             int32, x QA * QB
//   eval_cp = (sum_i clamp(acc_i, 0, QA)^2 * w_i / QA + bias) * 400 / (QA*QB)
//
// File format (.nnue, little-endian):
//   uint32 magic        0x45554E4E ("NNUE")
//   uint32 version      1
//   uint32 feature_set  1 (plain 768) or 2 (768 x 8 mirrored king buckets)
//   uint32 hidden       512
//   uint32 qa, qb, scale (255, 64, 400)
//   int16  ft_weights[768 * buckets][512] (row-major: one row per feature)
//   int16  ft_bias[512]
//   int16  out_weights[1024]
//   int32  out_bias
//   uint32 checksum     FNV-1a 32 over every byte before it

#include <cstdint>
#include <memory>
#include <string>

namespace nnue
{

    inline constexpr int Inputs = 768;
    inline constexpr int Hidden = 512;
    inline constexpr int QA = 255;
    inline constexpr int QB = 64;
    inline constexpr int Scale = 400;

    inline constexpr std::uint32_t Magic = 0x45554E4E;
    inline constexpr std::uint32_t Version = 1;
    inline constexpr std::uint32_t FeatureSetPlain768 = 1;
    inline constexpr std::uint32_t FeatureSetKingBuckets8 = 2;

    inline constexpr int MaxKingBuckets = 8;
    // kingKey = bucket * 2 + mirrored
    inline constexpr int NumKingKeys = MaxKingBuckets * 2;

    // Bucket of P's king on the rank-flipped square (a1 = 0). Symmetric
    // across the d/e file line. Must match tools/nnue/train_hka.py.
    inline constexpr std::uint8_t kingBucketLayout[64] = {
        0, 1, 2, 3, 3, 2, 1, 0, // rank 1
        4, 4, 5, 5, 5, 5, 4, 4, // rank 2
        6, 6, 6, 6, 6, 6, 6, 6, // rank 3
        6, 6, 6, 6, 6, 6, 6, 6, // rank 4
        7, 7, 7, 7, 7, 7, 7, 7, // rank 5
        7, 7, 7, 7, 7, 7, 7, 7, // rank 6
        7, 7, 7, 7, 7, 7, 7, 7, // rank 7
        7, 7, 7, 7, 7, 7, 7, 7, // rank 8
    };

    constexpr int bucketCount(std::uint32_t featureSet) noexcept
    {
        return featureSet == FeatureSetKingBuckets8 ? 8 : 1;
    }

    struct alignas(64) Network
    {
        // Rows actually used: Inputs * bucketCount(featureSet).
        alignas(64) std::int16_t ftWeights[MaxKingBuckets * Inputs * Hidden];
        alignas(64) std::int16_t ftBias[Hidden];
        alignas(64) std::int16_t outWeights[2 * Hidden];
        std::int32_t outBias;
        std::uint32_t featureSet = FeatureSetPlain768;
    };

    // One accumulator pair: values[0] = White's perspective, values[1] =
    // Black's.
    struct alignas(64) Accumulator
    {
        alignas(64) std::int16_t values[2][Hidden];
    };

    // King key of perspective P (see top of file) for its own king on
    // kingSquare. Always 0 for plain nets.
    constexpr int kingKey(std::uint32_t featureSet, int perspective,
                          int kingSquare) noexcept
    {
        if (featureSet != FeatureSetKingBuckets8)
        {
            return 0;
        }

        const int rel = perspective == 0 ? kingSquare : kingSquare ^ 56;
        return kingBucketLayout[rel] * 2 + ((kingSquare & 7) >= 4 ? 1 : 0);
    }

    // Feature index of a piece (colour 0/1, type 1..6, square 0..63) from
    // perspective 0 (White) or 1 (Black), plain 768 layout.
    constexpr int featureIndex(int perspective, int colour, int type,
                               int square) noexcept
    {
        return ((colour ^ perspective) * 384) + (type - 1) * 64 +
               (perspective == 0 ? square : square ^ 56);
    }

    // Same, from a SearchBoard piece code (type | colour << 3).
    constexpr int featureIndex(int perspective, int code, int square) noexcept
    {
        return featureIndex(perspective, code >> 3, code & 7, square);
    }

    // General index for a given king key (0 for plain nets).
    constexpr int featureIndexKey(int perspective, int key, int code,
                                  int square) noexcept
    {
        return (key >> 1) * Inputs +
               featureIndex(perspective, code, square ^ ((key & 1) * 7));
    }

    // Per-thread cache for king-bucket refreshes: for every (perspective,
    // kingKey) the accumulator half of the board last seen with that key,
    // plus that board as piece bitboards (indexed by SearchBoard piece code).
    struct FinnyTable
    {
        struct alignas(64) Entry
        {
            alignas(64) std::int16_t values[Hidden];
            std::uint64_t pieces[16];
        };

        Entry entries[2][NumKingKeys];

        // Every entry = bias with an empty board.
        void reset(const Network &net) noexcept;
    };

    // Reads and validates a .nnue file. Returns nullptr and sets error on
    // failure (missing file, bad magic / version / size, checksum).
    std::unique_ptr<Network> loadNetwork(const std::string &path,
                                         std::string &error);

    // Writes a network in the same format (used by the tests).
    bool saveNetwork(const Network &net, const std::string &path);

    // Network used by the search, or nullptr (piece-square evaluation).
    const Network *activeNetwork() noexcept;
    const std::string &activeNetworkPath() noexcept;

    // Loads path and makes it the active network. On failure the previous
    // state is replaced by "no network" (piece-square fallback) and false is
    // returned with the reason in error. An empty path, "none" or "<empty>"
    // just switches NNUE off.
    bool setActiveNetwork(const std::string &path, std::string &error);

    // Full refresh from scratch: acc = bias + sum of the rows of every
    // piece, for both perspectives. board[sq] holds a SearchBoard piece code
    // (0 = empty). King squares are read from the board.
    void refresh(const Network &net, const std::uint8_t board[64],
                 Accumulator &acc) noexcept;

    // Refresh of one perspective through the finny table: the cached entry
    // for (perspective, key) is brought up to date with the current piece
    // bitboards (indexed by piece code) and copied to out.
    void refreshPerspective(const Network &net, FinnyTable &table,
                            int perspective, int key,
                            const std::uint64_t pieces[16],
                            std::int16_t *out) noexcept;

    // Fused incremental update of one perspective:
    //   out = in + rows(added) - rows(removed)
    // added / removed hold (code, square) pairs packed as code << 8 | square,
    // key is the perspective's king key. nAdd is 1 or 2, nSub is 1 or 2.
    void updatePerspective(const Network &net, int perspective, int key,
                           const std::int16_t *in, std::int16_t *out,
                           const std::uint16_t *added, int nAdd,
                           const std::uint16_t *removed, int nSub) noexcept;

    // Both perspectives, king key 0 (plain nets; kept for callers / tests).
    void update(const Network &net, const Accumulator &parent,
                Accumulator &child, const std::uint16_t *added, int nAdd,
                const std::uint16_t *removed, int nSub) noexcept;

    // Output layer: evaluation in centipawns from the side to move's point
    // of view (stm 0 = White, 1 = Black).
    int evaluate(const Network &net, const Accumulator &acc, int stm) noexcept;

} // namespace nnue
