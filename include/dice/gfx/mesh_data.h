#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace dice::gfx {

struct Vertex {
    glm::vec3 position;
    glm::vec3 normal;
    glm::vec2 uv;
    float face; // face index (0:+X 1:-X 2:+Y 3:-Y 4:+Z 5:-Z), used for labels
};

// CPU-side triangle mesh (counterclockwise front faces).
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

// Cube of the given edge with edges and corners rounded to `cornerRadius`
// (the same shape as Jolt's BoxShape with that convex radius). Each face's uv
// spans [0,1] across the whole face; `bevelSegments` controls how finely the
// rounding is tessellated per face.
MeshData roundedCube(float edge, float cornerRadius, int bevelSegments);

// Axis-aligned box centered at the origin with flat faces. uv is in world
// units across each face.
MeshData box(const glm::vec3& halfExtent);

} // namespace dice::gfx
