#pragma once

#include "dice/gfx/mesh_data.h"
#include "dice/sim/shapes.h"

namespace dice::gfx {

// The sim's shape as a gfx polyhedron, scaled to the die size.
inline Polyhedron polyhedronOf(const sim::ShapeGeometry& g, float scale) {
    Polyhedron p;
    for (const sim::Vec3f& v : g.vertices) p.vertices.push_back(glm::vec3(v.x, v.y, v.z) * scale);
    p.faces = g.faces;
    for (const sim::Vec3f& n : g.faceNormals) p.normals.push_back(glm::vec3(n.x, n.y, n.z));
    p.inradius = g.inradius * scale;
    p.cornerLabels = g.readsCorner;
    return p;
}

// The render mesh of a die: the same rounded shape as its collision shape
// (the d6's rounding is RollConfig::dieCornerRadius, like its box), with
// label slots equal to the shape's reading indices.
inline MeshData dieMesh(ShapeId shape, float dieEdge, float d6CornerRadius) {
    const sim::ShapeGeometry& g = sim::shapeGeometry(shape);
    const float radius = shape == ShapeId::D6 ? d6CornerRadius : g.convexRadius * dieEdge;
    return roundedPolyhedron(polyhedronOf(g, dieEdge), radius, 4);
}

} // namespace dice::gfx
