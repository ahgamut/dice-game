#pragma once

#include <cstdint>
#include <deque>
#include <vector>

#include "dice/core/die.h"
#include "dice/core/rng.h"
#include "dice/core/value.h"

namespace dice {

// Game levels. Level 1 is the plain game: standard dice, every face equally
// likely. Higher levels give dice other face values and hidden face weights
// that change during a game. How each level works must never be shown to
// players (see .claude/LEVELS.md for the design).
constexpr int kMinLevel = 1;
constexpr int kMaxLevel = 5;

// A die's faces in effect on some turn: the value on each face (visible on
// the die) and the probability of each face coming up (hidden).
struct DieFaces {
    std::vector<ValuePtr> values;
    std::vector<double> weights; // sums to 1
    bool uniform = true;         // all weights equal (sampled like level 1)
    int family = -1;             // the FaceFamily the values came from (-1: standard)
};

// The standard faces of a shape: 1..n (0..9 on the d10), equally likely.
DieFaces standardFaces(ShapeId shape);

// Ways of choosing a die's face values (n faces, standard mean mu).
enum class FaceFamily {
    Shifted,      // each face uniform in [a, a + w], a in -3..3, w in n-1..2n
    Bell,         // mu + Binomial(m, 1/2) - m/2, spread about n/4
    Skewed,       // shifted difference of Poissons with unequal rates
    Risky,        // rounded difference of Gammas with small shape: heavy tails
    NearStandard, // the standard faces with 1-3 nudged by +-1..3
};
constexpr int kFaceFamilyCount = 5;
const char* faceFamilyName(FaceFamily family);

// n face values of the family for a die of this shape (independent draws;
// repeats allowed).
std::vector<int64_t> sampleFaceValues(Rng& rng, ShapeId shape, FaceFamily family);

// One value of a die's face distribution: a draw from the family (the
// standard faces, uniformly, for -1).
int64_t sampleFaceValue(Rng& rng, ShapeId shape, int family);

// Every die's faces and weights, turn by turn, for a level >= 2 (level 1 has
// no schedule). Level 5 samples new face values every turn (and its presets,
// which depend on the picks, live in Match). Deterministic in (level, seed, shapes, loading); each turn
// can be asked for in any order. `loading` is the Dirichlet concentration of
// the hidden weights: small = strongly loaded, large = nearly fair.
class LevelSchedule {
public:
    LevelSchedule(int level, uint64_t seed, std::vector<ShapeId> shapes, double loading);

    // Faces of every die on `turn` (1-based). The reference stays valid for
    // the schedule's lifetime.
    const std::vector<DieFaces>& turn(int turn);

    int level() const { return level_; }

private:
    // One change of a die's faces and weights.
    DieFaces sampleChange(std::size_t die, int change, bool sampleValues);
    void extendTo(int turn);

    int level_;
    uint64_t seed_;
    std::vector<ShapeId> shapes_;
    double loading_;
    int switchTurn_ = 1;                  // the shared switch turn (2..5)
    std::vector<DieFaces> weighted_;      // levels 2 and 3: each die's sampled weights (and level 3's values)
    std::vector<int> nextChange_;         // levels 4 and 5: per die
    std::vector<int> changes_;            // levels 4 and 5: changes so far, per die
    std::deque<std::vector<DieFaces>> turns_; // turns_[t - 1]; a deque, so earlier turns' references stay valid
};

} // namespace dice
