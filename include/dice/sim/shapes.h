#pragma once

#include <vector>

#include "dice/core/die.h"
#include "dice/sim/trajectory.h"

namespace dice::sim {

// Geometry of a die shape in its own frame, for a d6 edge of 1 (scale
// everything by RollConfig::dieEdge). Shared by the physics, the labels and
// the renderer.
//
// A die shows a value through one of its "readings": the directions that can
// point up when it rests. For most shapes these are the face normals (the top
// face is read); the d4 rests on a face and is read at the corner pointing
// up, so its readings are the corner directions. One value per reading.
struct ShapeGeometry {
    ShapeId id = ShapeId::D6;
    std::vector<Vec3f> vertices;          // hull corners (outer surface, before edge rounding)
    std::vector<std::vector<int>> faces;  // vertex indices, counterclockwise seen from outside
    std::vector<Vec3f> faceNormals;       // unit, outward
    float inradius = 0;                   // distance from the center to every face
    float convexRadius = 0;               // edge rounding; the outer faces stay where they are
    bool readsCorner = false;             // d4
    std::vector<Vec3f> readings;          // unit directions, one per value
    std::vector<int> baseLabels;          // value at each reading on the unrotated die

    // Center height of the die resting flat on the floor (on a face).
    float restHeight() const { return inradius; }
};

// The six shapes, built once. Every shape rests flat with an identity
// orientation: a reading points straight up (+Y): reading 0, except on the
// d6, whose readings keep their historical order (reading 2 is +Y).
//
// The d6 keeps its historical layout: readings are faces 0:+X 1:-X 2:+Y 3:-Y
// 4:+Z 5:-Z with values 3 4 1 6 2 5 (opposite faces sum to 7). The d8, d12
// and d20 show 1..n and the d10 0..9, with opposite faces summing to n + 1
// (9 on the d10); the d4 shows 1..4 at its corners.
const ShapeGeometry& shapeGeometry(ShapeId shape);

// The face (index into a die's face list) painted at a reading: face k sits
// where the standard die shows its k-th value (value lo + k, lo = 0 on the
// d10, else 1), so custom faces keep the standard layout.
inline int faceOfReading(const ShapeGeometry& shape, int reading) {
    return shape.baseLabels[static_cast<std::size_t>(reading)] - (shape.id == ShapeId::D10 ? 0 : 1);
}

// The reading pointing most nearly straight up for a die with this
// orientation, and the cosine of its angle to vertical.
struct TopReading {
    int reading;
    float cosine;
};
TopReading topReading(const ShapeGeometry& shape, const Quatf& orientation);

} // namespace dice::sim
