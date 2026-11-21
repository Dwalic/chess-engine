#pragma once

// NNUE evaluation, option 1 of docs/NNUE_ENGINE_PLAN.md:
//
//   768 plain piece-square inputs -> 512 x 2 (one accumulator per
//   perspective, shared weights) -> SCReLU -> 1 output
//
// Feature index from perspective P (0 = White, 1 = Black) of a piece with
// colour c (0 = White, 1 = Black), type t (P N B R Q K = 1..6) on square sq
// (a1 = 0 .. h8 = 63):
//
//   index = (c == P ? 0 : 384) + (t - 1) * 64 + (P == 0 ? sq : sq ^ 56)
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
//   uint32 feature_set  1 (plain 768 piece-square)
//   uint32 hidden       512
//   uint32 qa, qb, scale (255, 64, 400)
//   int16  ft_weights[768][512]   (row-major: one row per feature)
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

    struct alignas(64) Network
    {
        alignas(64) std::int16_t ftWeights[Inputs * Hidden];
        alignas(64) std::int16_t ftBias[Hidden];
        alignas(64) std::int16_t outWeights[2 * Hidden];
        std::int32_t outBias;
    };

    // One accumulator pair: values[0] = White's perspective, values[1] =
    // Black's.
    struct alignas(64) Accumulator
    {
        alignas(64) std::int16_t values[2][Hidden];
    };

    // Feature index of a piece (colour 0/1, type 1..6, square 0..63) from
    // perspective 0 (White) or 1 (Black).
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

    // Full refresh: acc = bias + sum of the rows of every piece, for both
    // perspectives. board[sq] holds a SearchBoard piece code (0 = empty).
    void refresh(const Network &net, const std::uint8_t board[64],
                 Accumulator &acc) noexcept;

    // Fused incremental update for both perspectives:
    //   child = parent + rows(added) - rows(removed)
    // added / removed hold (code, square) pairs packed as code << 8 | square.
    // nAdd is 1 or 2, nSub is 1 or 2.
    void update(const Network &net, const Accumulator &parent,
                Accumulator &child, const std::uint16_t *added, int nAdd,
                const std::uint16_t *removed, int nSub) noexcept;

    // Output layer: evaluation in centipawns from the side to move's point
    // of view (stm 0 = White, 1 = Black).
    int evaluate(const Network &net, const Accumulator &acc, int stm) noexcept;

} // namespace nnue
