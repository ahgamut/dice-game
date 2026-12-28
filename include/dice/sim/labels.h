#pragma once

#include <cstdint>
#include <vector>

#include "dice/core/die.h"
#include "dice/core/rng.h"
#include "dice/sim/roll_sim.h"
#include "dice/sim/shapes.h"
#include "dice/sim/trajectory.h"

namespace dice::sim {

// A rotation of a die that maps its shape onto itself. Rotating the die
// *mesh* by one of these leaves the shape, and so the physics, unchanged; it
// only moves which value sits where.
struct Symmetry {
    Quatf rotation;
    std::vector<int> image; // image[i]: the reading that reading i is rotated onto
};

// All proper rotations of the shape (12 for the d4, 24 for the d6 and d8, 10
// for the d10, 60 for the d12 and d20), in a fixed order.
const std::vector<Symmetry>& shapeSymmetries(ShapeId shape);

// Value shown at body reading `reading` when the mesh is rotated by `s`.
int labelAt(const ShapeGeometry& shape, const Symmetry& s, int reading);

// Picks, at random among those that qualify, a symmetry that puts `value`
// at body reading `reading`. Throws if the shape has no such value.
const Symmetry& symmetryShowing(ShapeId shape, int value, int reading, Rng& rng);

// For each die of a finished roll, the mesh rotation that makes it show
// values[i] at the reading that physically ended up on top. Deterministic in
// throwSeed.
std::vector<Quatf> labelRotations(const RollResult& roll, const std::vector<ShapeId>& shapes,
                                  const std::vector<int>& values, uint64_t throwSeed);

} // namespace dice::sim
