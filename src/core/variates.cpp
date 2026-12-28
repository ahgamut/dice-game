#include "dice/core/variates.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "dice/core/detmath.h"

namespace dice {

namespace {

// NOTE: every draw goes into a named local, one statement at a time:
// argument evaluation order is unspecified and differs between compilers.

// Uniform in (0, 1): never 0, so its log is finite.
double openUniform(Rng& rng) { return (static_cast<double>(rng.next() >> 11) + 0.5) * 0x1.0p-53; }

// log of a Gamma(shape, 1) variate. For shape < 1, Gamma(shape) =
// Gamma(shape + 1) * U^(1/shape); taking logs keeps tiny values finite.
double logGammaVariate(Rng& rng, double shape) {
    if (!(shape > 0)) throw std::invalid_argument("gammaVariate: shape must be positive");
    if (shape < 1) {
        const double boosted = logGammaVariate(rng, shape + 1);
        const double u = openUniform(rng);
        return boosted + detLog(u) / shape;
    }
    // Marsaglia & Tsang (2000).
    const double d = shape - 1.0 / 3;
    const double c = 1 / std::sqrt(9 * d);
    for (;;) {
        double x, v;
        do {
            x = normalVariate(rng);
            v = 1 + c * x;
        } while (v <= 0);
        v = v * v * v;
        const double u = openUniform(rng);
        const double x2 = x * x;
        if (u < 1 - 0.0331 * x2 * x2 || detLog(u) < 0.5 * x2 + d * (1 - v + detLog(v))) return detLog(d * v);
    }
}

} // namespace

double normalVariate(Rng& rng) {
    for (;;) {
        const double u = rng.uniform(-1, 1);
        const double v = rng.uniform(-1, 1);
        const double s = u * u + v * v;
        if (s > 0 && s < 1) return u * std::sqrt(-2 * detLog(s) / s);
    }
}

double gammaVariate(Rng& rng, double shape, double scale) {
    if (!(scale > 0)) throw std::invalid_argument("gammaVariate: scale must be positive");
    return detExp(logGammaVariate(rng, shape)) * scale;
}

int64_t poissonVariate(Rng& rng, double mean) {
    if (!(mean >= 0)) throw std::invalid_argument("poissonVariate: mean must be >= 0");
    // A sum of independent Poissons is Poisson: split into chunks small
    // enough for Knuth's method (multiply uniforms until below e^-chunk).
    const auto chunks = static_cast<int64_t>(std::ceil(mean / 20));
    int64_t total = 0;
    for (int64_t i = 0; i < chunks; ++i) {
        const double limit = detExp(-mean / static_cast<double>(chunks));
        double product = 1;
        for (;;) {
            const double u = openUniform(rng);
            product *= u;
            if (product <= limit) break;
            ++total;
        }
    }
    return total;
}

int64_t binomialVariate(Rng& rng, int64_t trials, double p) {
    if (trials < 0 || !(p >= 0 && p <= 1)) throw std::invalid_argument("binomialVariate: bad arguments");
    int64_t successes = 0;
    for (int64_t i = 0; i < trials; ++i) {
        const double u = rng.uniform01();
        successes += u < p;
    }
    return successes;
}

int64_t geometricVariate(Rng& rng, double p) {
    if (!(p > 0 && p <= 1)) throw std::invalid_argument("geometricVariate: p must be in (0, 1]");
    if (p == 1) return 0;
    // Inversion: floor(log U / log(1 - p)).
    const double u = openUniform(rng);
    return static_cast<int64_t>(std::floor(detLog(u) / detLog(1 - p)));
}

std::vector<double> dirichletVariate(Rng& rng, std::size_t n, double alpha) {
    if (n == 0) throw std::invalid_argument("dirichletVariate: no components");
    // Normalized Gammas; exponentiate relative to the largest log.
    std::vector<double> logs(n);
    for (double& l : logs) l = logGammaVariate(rng, alpha);
    const double top = *std::max_element(logs.begin(), logs.end());
    double sum = 0;
    for (double& l : logs) {
        l = detExp(l - top);
        sum += l;
    }
    for (double& l : logs) l /= sum;
    return logs;
}

std::size_t categoricalVariate(Rng& rng, const std::vector<double>& weights) {
    double total = 0;
    for (double w : weights) {
        if (!(w >= 0)) throw std::invalid_argument("categoricalVariate: negative weight");
        total += w;
    }
    if (!(total > 0)) throw std::invalid_argument("categoricalVariate: no positive weight");
    const double target = rng.uniform01() * total;
    double running = 0;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        running += weights[i];
        if (target < running) return i;
    }
    // Rounding can leave target at the very top: the last positive weight.
    for (std::size_t i = weights.size(); i-- > 0;)
        if (weights[i] > 0) return i;
    return 0;
}

} // namespace dice
