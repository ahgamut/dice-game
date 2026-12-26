#pragma once

#include <array>
#include <cstdint>

namespace dice {

// SplitMix64 step: advances `state` and returns a well-mixed 64-bit output.
// Used for seeding and for deriving independent stream seeds.
uint64_t splitmix64(uint64_t& state);

// Deterministically derives a child seed from (seed, tag, index) so separate
// streams (turn start, values, throws, ...) never share state and any turn can
// be reconstructed without replaying earlier ones.
uint64_t deriveSeed(uint64_t seed, uint64_t tag, uint64_t index = 0);

// xoshiro256** (Blackman & Vigna), seeded through splitmix64.
//
// All sampling helpers are implemented here rather than with
// std::*_distribution, whose output differs between standard libraries
// (libstdc++ natively vs libc++ under emscripten). The same seed must produce
// the same results on every platform.
class Rng {
public:
    explicit Rng(uint64_t seed);

    // Constructs directly from raw state (must not be all zero).
    static Rng fromState(const std::array<uint64_t, 4>& state);

    uint64_t next();

    // Uniform integer in [0, n), n > 0. Unbiased (rejection sampling).
    uint64_t below(uint64_t n);

    // Uniform integer in [lo, hi], lo <= hi.
    int64_t range(int64_t lo, int64_t hi);

    // Uniform double in [0, 1) with 53 bits of randomness.
    double uniform01();

    // Uniform double in [lo, hi).
    double uniform(double lo, double hi);

    // Fair coin.
    bool coin();

    // Returns a new generator seeded from this one's output (advances this).
    Rng fork();

    const std::array<uint64_t, 4>& state() const { return s_; }

private:
    Rng() = default;
    std::array<uint64_t, 4> s_{};
};

// Well-known stream tags for deriveSeed().
namespace stream {
constexpr uint64_t kTurnStart = 0x7475726e'73747274ull; // "turnstrt"
constexpr uint64_t kValues = 0x76616c75'65730000ull;    // "values"
constexpr uint64_t kThrow = 0x7468726f'77000000ull;     // "throw"
constexpr uint64_t kBot = 0x626f7400'00000000ull;       // "bot"
} // namespace stream

} // namespace dice
