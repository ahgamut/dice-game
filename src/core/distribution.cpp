#include "dice/core/distribution.h"

#include <stdexcept>

namespace dice {

namespace {
constexpr int64_t kMaxListedSupport = 4096;
} // namespace

DiscreteUniform::DiscreteUniform(int64_t lo, int64_t hi) : lo_(lo), hi_(hi) {
    if (lo > hi) throw std::invalid_argument("DiscreteUniform: lo > hi");
}

ValuePtr DiscreteUniform::sample(Rng& rng) const {
    return std::make_shared<IntValue>(rng.range(lo_, hi_));
}

double DiscreteUniform::mean() const {
    return (static_cast<double>(lo_) + static_cast<double>(hi_)) / 2.0;
}

std::vector<WeightedValue> DiscreteUniform::finiteSupport() const {
    const uint64_t count = static_cast<uint64_t>(hi_) - static_cast<uint64_t>(lo_) + 1;
    if (count == 0 || count > kMaxListedSupport) return {};
    std::vector<WeightedValue> out;
    out.reserve(count);
    const double p = 1.0 / static_cast<double>(count);
    for (int64_t v = lo_; v <= hi_; ++v) out.push_back({std::make_shared<IntValue>(v), p});
    return out;
}

std::string DiscreteUniform::describe() const {
    return "uniform{" + std::to_string(lo_) + ".." + std::to_string(hi_) + "}";
}

} // namespace dice
