#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "dice/core/rng.h"
#include "dice/core/value.h"

namespace dice {

struct WeightedValue {
    ValuePtr value;
    double probability;
};

// A probability distribution over Values. A die's shape is fixed, but what it
// shows is sampled from one of these.
class Distribution {
public:
    virtual ~Distribution() = default;

    virtual ValuePtr sample(Rng& rng) const = 0;

    // Expected numberize() of a sample.
    virtual double mean() const = 0;

    // Every outcome with its probability, if the support is finite and small
    // enough to list; empty otherwise.
    virtual std::vector<WeightedValue> finiteSupport() const { return {}; }

    virtual std::string describe() const = 0;
};

using DistributionPtr = std::shared_ptr<const Distribution>;

// Integers lo..hi inclusive, each equally likely.
class DiscreteUniform final : public Distribution {
public:
    DiscreteUniform(int64_t lo, int64_t hi);

    ValuePtr sample(Rng& rng) const override;
    double mean() const override;
    std::vector<WeightedValue> finiteSupport() const override;
    std::string describe() const override;

    int64_t lo() const { return lo_; }
    int64_t hi() const { return hi_; }

private:
    int64_t lo_;
    int64_t hi_;
};

} // namespace dice
