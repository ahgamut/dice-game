#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "dice/core/rng.h"

namespace dice {

// Random variates drawn from an Rng. Built only on the Rng's integer output,
// IEEE arithmetic and detLog/detExp, never on libm or std:: distributions,
// so a seed gives the same draws on every platform.

// Standard normal (Marsaglia's polar method).
double normalVariate(Rng& rng);

// Gamma with the given shape (> 0) and scale (> 0); mean shape * scale.
// Marsaglia-Tsang, boosted for shape < 1.
double gammaVariate(Rng& rng, double shape, double scale = 1.0);

// Poisson with the given mean (>= 0): products of uniforms in chunks of
// mean <= 20, so the cost grows with the mean (fine for dice-sized values).
int64_t poissonVariate(Rng& rng, double mean);

// Successes in `trials` (>= 0) independent trials of probability p.
int64_t binomialVariate(Rng& rng, int64_t trials, double p);

// Failures before the first success, success probability p in (0, 1].
int64_t geometricVariate(Rng& rng, double p);

// A point on the simplex from the symmetric Dirichlet(alpha, ..., alpha),
// n >= 1 components summing to 1. Computed in log space, so even very small
// alpha (strongly concentrated weights) can't underflow to all zeros.
std::vector<double> dirichletVariate(Rng& rng, std::size_t n, double alpha);

// Index drawn with probability proportional to `weights` (>= 0, not all 0).
std::size_t categoricalVariate(Rng& rng, const std::vector<double>& weights);

} // namespace dice
