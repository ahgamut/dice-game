#include "dice/core/rng.h"

namespace dice {

namespace {

inline uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }

} // namespace

uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

uint64_t deriveSeed(uint64_t seed, uint64_t tag, uint64_t index) {
    uint64_t st = seed;
    uint64_t a = splitmix64(st);
    st = a ^ tag;
    uint64_t b = splitmix64(st);
    st = b ^ index;
    return splitmix64(st);
}

Rng::Rng(uint64_t seed) {
    uint64_t st = seed;
    for (auto& word : s_) word = splitmix64(st);
}

Rng Rng::fromState(const std::array<uint64_t, 4>& state) {
    Rng r;
    r.s_ = state;
    return r;
}

uint64_t Rng::next() {
    const uint64_t result = rotl(s_[1] * 5, 7) * 9;
    const uint64_t t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return result;
}

uint64_t Rng::below(uint64_t n) {
    // Reject the low (2^64 mod n) outputs so the remaining range is an exact
    // multiple of n.
    const uint64_t threshold = (0 - n) % n;
    for (;;) {
        const uint64_t r = next();
        if (r >= threshold) return r % n;
    }
}

int64_t Rng::range(int64_t lo, int64_t hi) {
    const uint64_t span = static_cast<uint64_t>(hi) - static_cast<uint64_t>(lo);
    if (span == UINT64_MAX) return static_cast<int64_t>(next());
    return static_cast<int64_t>(static_cast<uint64_t>(lo) + below(span + 1));
}

double Rng::uniform01() { return static_cast<double>(next() >> 11) * 0x1.0p-53; }

double Rng::uniform(double lo, double hi) { return lo + (hi - lo) * uniform01(); }

bool Rng::coin() { return (next() >> 63) != 0; }

Rng Rng::fork() { return Rng(next()); }

} // namespace dice
