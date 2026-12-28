#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace dice::gfx {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv; // position in the label's cell (label upright, [0,1] inside it)
    float face;   // label slot (the die's reading index), or -1 where no label goes
};

// CPU-side triangle mesh (counterclockwise front faces).
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

// Cube of the given edge with edges and corners rounded to `cornerRadius`
// (the same shape as Jolt's BoxShape with that convex radius). Each face's uv
// spans [0,1] across the whole face; `bevelSegments` controls how finely the
// rounding is tessellated per face. Label slots are the face indices
// 0:+X 1:-X 2:+Y 3:-Y 4:+Z 5:-Z.
MeshData roundedCube(float edge, float cornerRadius, int bevelSegments);

// A convex polyhedron whose faces all lie at the same distance from its
// center (true of every die shape).
struct Polyhedron {
    std::vector<glm::vec3> vertices;
    std::vector<std::vector<int>> faces; // vertex indices, counterclockwise seen from outside
    std::vector<glm::vec3> normals;      // per face, unit, outward
    float inradius = 0;
    // false: one label per face, slot = face index. true (the d4): a label
    // near each corner of every face, slot = vertex index, its top toward
    // the corner.
    bool cornerLabels = false;
};

// Where a label sits on a face: its atlas cell maps to a square of half-size
// `half` around `center`, read upright along `up` (right = up x normal).
struct LabelFrame {
    int face;
    int slot;
    glm::vec3 center, up, right;
    float half;
};

// How much of a label's square its glyphs use, as half-extents relative to
// `half`: digits are up to 84% of the cell wide and, with the underline of
// a 6 or 9, about 64% tall (see label_atlas).
constexpr float kGlyphHalfWidth = 0.84f;
constexpr float kGlyphHalfHeight = 0.64f;

// The label squares of a polyhedron whose edges are rounded by
// `roundRadius`: as large as possible with the glyph area inside the flat
// part of the face (with a margin).
std::vector<LabelFrame> labelFrames(const Polyhedron& shape, float roundRadius);

// The polyhedron with edges and corners rounded by `roundRadius`, keeping
// its faces in place: the shape of Jolt's ConvexHullShape with that convex
// radius. Each flat face carries its label frames' uv; the rounded edges
// (`arcSegments` steps around) and corners have no label (slot -1).
MeshData roundedPolyhedron(const Polyhedron& shape, float roundRadius, int arcSegments);

// Axis-aligned box centered at the origin with flat faces. uv is in world
// units across each face.
MeshData box(const glm::vec3& halfExtent);

} // namespace dice::gfx
