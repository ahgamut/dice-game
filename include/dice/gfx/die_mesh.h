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

// The render mesh of a die: the same rounded shape as its collision shape,
// with label slots equal to the shape's reading indices. The d6 keeps its
// rounded-cube mesh (whole-face uv for the pips).
inline MeshData dieMesh(ShapeId shape, float dieEdge, float d6CornerRadius) {
    if (shape == ShapeId::D6) return roundedCube(dieEdge, d6CornerRadius, 6);
    const sim::ShapeGeometry& g = sim::shapeGeometry(shape);
    return roundedPolyhedron(polyhedronOf(g, dieEdge), g.convexRadius * dieEdge, 4);
}

} // namespace dice::gfx
