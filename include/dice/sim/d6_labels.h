#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "dice/core/rng.h"
#include "dice/sim/roll_sim.h"
#include "dice/sim/trajectory.h"

namespace dice::sim {

// Pip layout of the unrotated die mesh, indexed by face (0:+X 1:-X 2:+Y 3:-Y
// 4:+Z 5:-Z): +X=3 -X=4 +Y=1 -Y=6 +Z=2 -Z=5. Opposite faces sum to 7 and
// 1-2-3 run counterclockwise around their shared corner (Western dice).
int d6BaseLabel(int face);

// A rotation from the cube's symmetry group (an integer rotation matrix).
// Rotating the die *mesh* by one of these leaves its shape, and so the
// physics, unchanged; it only moves which pip face sits where.
struct D6Symmetry {
    std::array<std::array<int, 3>, 3> m;
};

// All 24 proper rotations of the cube.
const std::vector<D6Symmetry>& d6Symmetries();

// Label shown on body-local face `face` when the mesh is rotated by `r`.
int d6LabelOnFace(const D6Symmetry& r, int face);

// Picks, at random among the 4 that qualify, a symmetry that puts `value`
// (1..6) on body-local face `face`.
D6Symmetry d6SymmetryShowing(int value, int face, Rng& rng);

Quatf toQuat(const D6Symmetry& r);

// For each die of a finished roll, the mesh rotation that makes it show
// values[i] on the face that physically landed up. Deterministic in
// throwSeed.
std::vector<Quatf> d6LabelRotations(const RollResult& roll, const std::vector<int>& values, uint64_t throwSeed);

} // namespace dice::sim
