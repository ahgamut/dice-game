#include "dice/core/levels.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

#include "dice/core/variates.h"

namespace dice {

namespace {

constexpr uint64_t kLevelStream = 0x6c6576656c730000ull;    // "levels"
constexpr uint64_t kIntervalStream = 0x696e74766c000000ull; // "intvl"
constexpr uint64_t kTurnFacesStream = 0x7466616365730000ull; // "tfaces": level 5's per-turn values

// Seeds for the draws of one die's change, independent of everything else.
uint64_t changeIndex(std::size_t die, int change) { return 1 + static_cast<uint64_t>(die) * 65536 + static_cast<uint64_t>(change); }

int64_t roundHalfUp(double x) { return static_cast<int64_t>(std::floor(x + 0.5)); }

std::vector<ValuePtr> toValues(const std::vector<int64_t>& v) {
    std::vector<ValuePtr> out;
    for (int64_t x : v) out.push_back(std::make_shared<IntValue>(x));
    return out;
}

// NOTE: every draw goes into a named local, one statement at a time
// (argument evaluation order differs between compilers).

} // namespace

DieFaces standardFaces(ShapeId shape) {
    const int n = faceCount(shape);
    const int lo = shape == ShapeId::D10 ? 0 : 1;
    DieFaces f;
    for (int i = 0; i < n; ++i) f.values.push_back(std::make_shared<IntValue>(lo + i));
    f.weights.assign(static_cast<std::size_t>(n), 1.0 / n);
    f.uniform = true;
    return f;
}

const char* faceFamilyName(FaceFamily family) {
    switch (family) {
    case FaceFamily::Shifted: return "shifted";
    case FaceFamily::Bell: return "bell";
    case FaceFamily::Skewed: return "skewed";
    case FaceFamily::Risky: return "risky";
    case FaceFamily::NearStandard: return "near-standard";
    }
    return "?";
}

int64_t sampleFaceValue(Rng& rng, ShapeId shape, int family) {
    if (family < 0) {
        const int lo = shape == ShapeId::D10 ? 0 : 1;
        return lo + static_cast<int64_t>(rng.below(static_cast<uint64_t>(faceCount(shape))));
    }
    const std::vector<int64_t> faces = sampleFaceValues(rng, shape, static_cast<FaceFamily>(family));
    return faces[static_cast<std::size_t>(rng.below(faces.size()))];
}

std::vector<int64_t> sampleFaceValues(Rng& rng, ShapeId shape, FaceFamily family) {
    const int n = faceCount(shape);
    const int lo = shape == ShapeId::D10 ? 0 : 1;
    const double mu = lo + (n - 1) / 2.0;
    std::vector<int64_t> faces;
    switch (family) {
    case FaceFamily::Shifted: {
        const int64_t a = rng.range(-3, 3);
        const int64_t w = rng.range(n - 1, 2 * n);
        for (int i = 0; i < n; ++i) {
            const int64_t offset = rng.range(0, w);
            faces.push_back(a + offset);
        }
        break;
    }
    case FaceFamily::Bell: {
        // Binomial(m, 1/2) has spread sqrt(m) / 2, about n / 4. m is odd:
        // the standard means are all half-integers, so mu - m/2 is then a
        // whole number and no rounding biases the faces.
        const int64_t m = 2 * (n * n / 8) + 1;
        for (int i = 0; i < n; ++i) {
            const int64_t heads = binomialVariate(rng, m, 0.5);
            faces.push_back(roundHalfUp(mu + static_cast<double>(heads) - m / 2.0));
        }
        break;
    }
    case FaceFamily::Skewed: {
        // P1 - P2 with unequal rates leans one way; the shift puts the mean
        // at mu. The direction is random.
        const bool right = rng.coin();
        const double big = n / 2.0, small = n / 12.0;
        const double rate1 = right ? big : small, rate2 = right ? small : big;
        const int64_t base = roundHalfUp(mu - (rate1 - rate2));
        for (int i = 0; i < n; ++i) {
            const int64_t p1 = poissonVariate(rng, rate1);
            const int64_t p2 = poissonVariate(rng, rate2);
            faces.push_back(base + p1 - p2);
        }
        break;
    }
    case FaceFamily::Risky: {
        // G1 - G2 with shape 1/2: mostly near the mean, sometimes far either
        // way. Scales chosen so the mean is mu.
        const double shape = 0.5, scale2 = n / 2.0, scale1 = scale2 + mu / shape;
        for (int i = 0; i < n; ++i) {
            const double g1 = gammaVariate(rng, shape, scale1);
            const double g2 = gammaVariate(rng, shape, scale2);
            faces.push_back(roundHalfUp(g1 - g2));
        }
        break;
    }
    case FaceFamily::NearStandard: {
        // 1-3 distinct faces nudged, so at least one always differs.
        std::vector<int64_t> order;
        for (int i = 0; i < n; ++i) {
            faces.push_back(lo + i);
            order.push_back(i);
        }
        const int64_t nudges = rng.range(1, 3);
        for (int64_t k = 0; k < nudges; ++k) {
            const int64_t pick = rng.range(k, n - 1);
            std::swap(order[static_cast<std::size_t>(k)], order[static_cast<std::size_t>(pick)]);
            const bool up = rng.coin();
            const int64_t amount = rng.range(1, 3);
            faces[static_cast<std::size_t>(order[static_cast<std::size_t>(k)])] += up ? amount : -amount;
        }
        break;
    }
    }
    return faces;
}

LevelSchedule::LevelSchedule(int level, uint64_t seed, std::vector<ShapeId> shapes, double loading)
    : level_(level), seed_(seed), shapes_(std::move(shapes)), loading_(loading) {
    if (level < 2 || level > kMaxLevel) throw std::invalid_argument("LevelSchedule: level " + std::to_string(level));
    if (!(loading > 0)) throw std::invalid_argument("LevelSchedule: loading must be positive");
    // Every level starts with a shared switch turn.
    Rng rng(deriveSeed(seed, kLevelStream, 0));
    switchTurn_ = static_cast<int>(rng.range(2, 5));
    if (level == 2 || level == 3)
        for (std::size_t d = 0; d < shapes_.size(); ++d) weighted_.push_back(sampleChange(d, 0, level == 3));
}

DieFaces LevelSchedule::sampleChange(std::size_t die, int change, bool sampleValues) {
    Rng rng(deriveSeed(seed_, kLevelStream, changeIndex(die, change)));
    const ShapeId shape = shapes_[die];
    DieFaces f;
    if (sampleValues) {
        const auto family = static_cast<FaceFamily>(rng.below(kFaceFamilyCount));
        f.values = toValues(sampleFaceValues(rng, shape, family));
        f.family = static_cast<int>(family);
    } else {
        f.values = standardFaces(shape).values;
    }
    f.weights = dirichletVariate(rng, f.values.size(), loading_);
    f.uniform = false;
    return f;
}

void LevelSchedule::extendTo(int turn) {
    while (static_cast<int>(turns_.size()) < turn) {
        const int t = static_cast<int>(turns_.size()) + 1;
        std::vector<DieFaces> dice;
        for (std::size_t d = 0; d < shapes_.size(); ++d) {
            if (level_ == 2) {
                // Fair standard dice until the shared switch turn, then loaded.
                dice.push_back(t < switchTurn_ ? standardFaces(shapes_[d]) : weighted_[d]);
            } else if (level_ == 3) {
                // Loaded from the start; standard values until the switch turn.
                DieFaces f = weighted_[d];
                if (t < switchTurn_) f.values = standardFaces(shapes_[d]).values;
                dice.push_back(f);
            } else if (level_ == 5) {
                // Level 5: fair standard dice until the shared switch turn;
                // from then on new values every turn (their own stream), and
                // weights on level 4's per-die schedule.
                if (t == 1) {
                    nextChange_.push_back(switchTurn_);
                    changes_.push_back(-1);
                    weighted_.push_back(standardFaces(shapes_[d]));
                }
                if (t == nextChange_[d]) {
                    const int change = ++changes_[d];
                    weighted_[d].weights = sampleChange(d, change, false).weights;
                    weighted_[d].uniform = false;
                    Rng interval(deriveSeed(seed_, kIntervalStream, changeIndex(d, change)));
                    nextChange_[d] = t + static_cast<int>(interval.range(2, 5));
                }
                DieFaces f = weighted_[d];
                if (t >= switchTurn_) {
                    Rng rng(deriveSeed(seed_, kTurnFacesStream, changeIndex(d, t)));
                    const auto family = static_cast<FaceFamily>(rng.below(kFaceFamilyCount));
                    f.values = toValues(sampleFaceValues(rng, shapes_[d], family));
                    f.family = static_cast<int>(family);
                }
                dice.push_back(f);
            } else {
                // Level 4: fair standard dice until the shared switch turn,
                // where every die samples faces and weights; from then on
                // each die changes on its own schedule, every 2-5 turns.
                if (t == 1) {
                    nextChange_.push_back(switchTurn_);
                    changes_.push_back(-1);
                    weighted_.push_back(standardFaces(shapes_[d]));
                }
                if (t == nextChange_[d]) {
                    const int change = ++changes_[d];
                    weighted_[d] = sampleChange(d, change, true);
                    Rng interval(deriveSeed(seed_, kIntervalStream, changeIndex(d, change)));
                    nextChange_[d] = t + static_cast<int>(interval.range(2, 5));
                }
                dice.push_back(weighted_[d]);
            }
        }
        turns_.push_back(std::move(dice));
    }
}

const std::vector<DieFaces>& LevelSchedule::turn(int turn) {
    if (turn < 1) throw std::invalid_argument("LevelSchedule::turn: turns start at 1");
    extendTo(turn);
    return turns_[static_cast<std::size_t>(turn - 1)];
}

} // namespace dice
