#include "dice/gfx/mesh_data.h"

#include <algorithm>
#include <stdexcept>

namespace dice::gfx {

namespace {

// Outward normal n and in-face axes (u, v) with u x v = n, per face index.
struct FaceFrame {
    glm::vec3 n, u, v;
};

const FaceFrame kFaces[6] = {
    {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},  {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
    {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},  {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},
    {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},   {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
};

void addGridIndices(MeshData& mesh, uint32_t base, uint32_t columns, uint32_t rows) {
    for (uint32_t j = 0; j + 1 < rows; ++j) {
        for (uint32_t i = 0; i + 1 < columns; ++i) {
            const uint32_t a = base + j * columns + i;
            const uint32_t b = a + 1;
            const uint32_t c = a + columns + 1;
            const uint32_t d = a + columns;
            mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
        }
    }
}

} // namespace

MeshData roundedCube(float edge, float cornerRadius, int bevelSegments) {
    if (bevelSegments < 1) throw std::invalid_argument("roundedCube: bevelSegments < 1");
    const float h = edge / 2;
    const float r = std::min(cornerRadius, h);
    const float inner = h - r;

    // Grid coordinates along one face axis: the flat middle is a single span,
    // each rounded band gets `bevelSegments` spans.
    std::vector<float> coords;
    for (int i = bevelSegments; i >= 0; --i) coords.push_back(-inner - r * static_cast<float>(i) / bevelSegments);
    for (int i = 0; i <= bevelSegments; ++i) coords.push_back(inner + r * static_cast<float>(i) / bevelSegments);
    const auto n = static_cast<uint32_t>(coords.size());

    MeshData mesh;
    for (int f = 0; f < 6; ++f) {
        const FaceFrame& fr = kFaces[f];
        const auto base = static_cast<uint32_t>(mesh.vertices.size());
        for (uint32_t j = 0; j < n; ++j) {
            for (uint32_t i = 0; i < n; ++i) {
                const float a = coords[i], b = coords[j];
                const glm::vec3 onCube = fr.n * h + fr.u * a + fr.v * b;
                const glm::vec3 core = glm::clamp(onCube, glm::vec3(-inner), glm::vec3(inner));
                const glm::vec3 offset = onCube - core;
                const float len = glm::length(offset);
                const glm::vec3 normal = len > 1e-6f ? offset / len : fr.n;
                mesh.vertices.push_back(
                    {core + normal * r, normal, glm::vec2(0.5f + a / edge, 0.5f + b / edge), static_cast<float>(f)});
            }
        }
        addGridIndices(mesh, base, n, n);
    }
    return mesh;
}

MeshData box(const glm::vec3& halfExtent) {
    MeshData mesh;
    for (int f = 0; f < 6; ++f) {
        const FaceFrame& fr = kFaces[f];
        const float hu = glm::dot(glm::abs(fr.u), halfExtent);
        const float hv = glm::dot(glm::abs(fr.v), halfExtent);
        const float hn = glm::dot(glm::abs(fr.n), halfExtent);
        const auto base = static_cast<uint32_t>(mesh.vertices.size());
        for (int j = 0; j < 2; ++j) {
            for (int i = 0; i < 2; ++i) {
                const float a = i ? hu : -hu, b = j ? hv : -hv;
                mesh.vertices.push_back({fr.n * hn + fr.u * a + fr.v * b, fr.n, glm::vec2(a, b), static_cast<float>(f)});
            }
        }
        addGridIndices(mesh, base, 2, 2);
    }
    return mesh;
}

} // namespace dice::gfx
