#include "dice/gfx/mesh_data.h"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <utility>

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

namespace {

// Largest label half-size at `center` whose glyph area (a rectangle along
// right/up) stays inside a convex polygon; negative if the center is outside.
float fittingHalf(const std::vector<glm::vec3>& poly, const glm::vec3& normal, const glm::vec3& center,
                  const glm::vec3& right, const glm::vec3& up) {
    float best = 1e30f;
    for (std::size_t i = 0; i < poly.size(); ++i) {
        const glm::vec3& a = poly[i];
        const glm::vec3& b = poly[(i + 1) % poly.size()];
        const glm::vec3 inward = glm::normalize(glm::cross(normal, b - a));
        const float reach = kGlyphHalfWidth * std::fabs(glm::dot(right, inward)) + kGlyphHalfHeight * std::fabs(glm::dot(up, inward));
        best = std::min(best, glm::dot(center - a, inward) / reach);
    }
    return best;
}

// The label for a region of a face: on the region's axis through `start`
// along `up`, where the largest label fits, a little smaller than that.
LabelFrame fitLabel(int face, int slot, const std::vector<glm::vec3>& region, const glm::vec3& normal,
                    const glm::vec3& start, const glm::vec3& up, float span) {
    const glm::vec3 right = glm::cross(up, normal);
    glm::vec3 bestCenter = start;
    float bestHalf = fittingHalf(region, normal, start, right, up);
    for (int i = -100; i <= 100; ++i) {
        const glm::vec3 c = start + up * (span * static_cast<float>(i) / 100.0f);
        const float half = fittingHalf(region, normal, c, right, up);
        if (half > bestHalf + 1e-7f) {
            bestHalf = half;
            bestCenter = c;
        }
    }
    return {face, slot, bestCenter, up, right, 0.9f * bestHalf};
}

std::vector<glm::vec3> flatFace(const Polyhedron& shape, std::size_t f, float roundRadius) {
    // The faces stay in place: the inner hull is the shape shrunk toward its
    // center, and the flat part of a face is its inner face pushed out.
    const float k = (shape.inradius - roundRadius) / shape.inradius;
    std::vector<glm::vec3> out;
    for (int v : shape.faces[f])
        out.push_back(shape.vertices[static_cast<std::size_t>(v)] * k + shape.normals[f] * roundRadius);
    return out;
}

glm::vec3 average(const std::vector<glm::vec3>& points) {
    glm::vec3 sum(0);
    for (const glm::vec3& p : points) sum += p;
    return sum / static_cast<float>(points.size());
}

// Corner regions of a face for corner labels: the corner, the midpoints of
// its two edges, and the face's center.
std::vector<glm::vec3> cornerRegion(const std::vector<glm::vec3>& poly, std::size_t i) {
    const glm::vec3& a = poly[i];
    const glm::vec3& next = poly[(i + 1) % poly.size()];
    const glm::vec3& prev = poly[(i + poly.size() - 1) % poly.size()];
    return {a, (a + next) * 0.5f, average(poly), (prev + a) * 0.5f};
}

void addTriangle(MeshData& mesh, const Vertex& a, const Vertex& b, const Vertex& c) {
    // Wind counterclockwise seen from outside (along the vertex normals).
    const glm::vec3 n = glm::cross(b.position - a.position, c.position - a.position);
    const bool flip = glm::dot(n, a.normal + b.normal + c.normal) < 0;
    const auto base = static_cast<uint32_t>(mesh.vertices.size());
    mesh.vertices.push_back(a);
    mesh.vertices.push_back(flip ? c : b);
    mesh.vertices.push_back(flip ? b : c);
    mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2});
}

} // namespace

std::vector<LabelFrame> labelFrames(const Polyhedron& shape, float roundRadius) {
    std::vector<LabelFrame> frames;
    for (std::size_t f = 0; f < shape.faces.size(); ++f) {
        const glm::vec3& n = shape.normals[f];
        const std::vector<glm::vec3> poly = flatFace(shape, f, roundRadius);
        const glm::vec3 center = average(poly);
        if (shape.cornerLabels) {
            for (std::size_t i = 0; i < poly.size(); ++i) {
                const glm::vec3 toCorner = poly[i] - center;
                frames.push_back(fitLabel(static_cast<int>(f), shape.faces[f][i], cornerRegion(poly, i), n, center,
                                          glm::normalize(toCorner), glm::length(toCorner)));
            }
            continue;
        }
        // Upright toward the corner farthest from the center (the apex of
        // a d10's kite; any corner of a regular face).
        std::size_t far = 0;
        for (std::size_t i = 1; i < poly.size(); ++i)
            if (glm::length(poly[i] - center) > glm::length(poly[far] - center) + 1e-5f) far = i;
        const glm::vec3 toFar = poly[far] - center;
        frames.push_back(fitLabel(static_cast<int>(f), static_cast<int>(f), poly, n, center, glm::normalize(toFar),
                                  0.5f * glm::length(toFar)));
    }
    return frames;
}

MeshData roundedPolyhedron(const Polyhedron& shape, float roundRadius, int arcSegments) {
    if (arcSegments < 1) throw std::invalid_argument("roundedPolyhedron: arcSegments < 1");
    if (roundRadius <= 0 || roundRadius >= shape.inradius) throw std::invalid_argument("roundedPolyhedron: bad radius");
    const float r = roundRadius;
    const float k = (shape.inradius - r) / shape.inradius;
    MeshData mesh;
    const std::vector<LabelFrame> frames = labelFrames(shape, r);
    auto labelled = [&](const glm::vec3& p, const glm::vec3& n, const LabelFrame& fr) {
        const glm::vec3 d = p - fr.center;
        const glm::vec2 uv = glm::vec2(0.5f) + glm::vec2(glm::dot(d, fr.right), glm::dot(d, fr.up)) / (2 * fr.half);
        return Vertex{p, n, uv, static_cast<float>(fr.slot)};
    };

    // Flat faces, split into the regions their labels cover.
    std::size_t next = 0;
    for (std::size_t f = 0; f < shape.faces.size(); ++f) {
        const glm::vec3& n = shape.normals[f];
        const std::vector<glm::vec3> poly = flatFace(shape, f, r);
        if (shape.cornerLabels) {
            for (std::size_t i = 0; i < poly.size(); ++i) {
                const LabelFrame& fr = frames[next++];
                const std::vector<glm::vec3> q = cornerRegion(poly, i);
                addTriangle(mesh, labelled(q[0], n, fr), labelled(q[1], n, fr), labelled(q[2], n, fr));
                addTriangle(mesh, labelled(q[0], n, fr), labelled(q[2], n, fr), labelled(q[3], n, fr));
            }
        } else {
            const LabelFrame& fr = frames[next++];
            const glm::vec3 c = average(poly);
            for (std::size_t i = 0; i < poly.size(); ++i)
                addTriangle(mesh, labelled(c, n, fr), labelled(poly[i], n, fr), labelled(poly[(i + 1) % poly.size()], n, fr));
        }
    }

    // Each edge's two faces, and each corner's faces.
    std::map<std::pair<int, int>, std::vector<std::size_t>> edgeFaces;
    for (std::size_t f = 0; f < shape.faces.size(); ++f) {
        const auto& face = shape.faces[f];
        for (std::size_t i = 0; i < face.size(); ++i) {
            const int a = face[i], b = face[(i + 1) % face.size()];
            edgeFaces[{std::min(a, b), std::max(a, b)}].push_back(f);
        }
    }
    auto arc = [&](std::size_t f, std::size_t g, int step) {
        const float t = static_cast<float>(step) / static_cast<float>(arcSegments);
        return glm::normalize(shape.normals[f] * (1 - t) + shape.normals[g] * t);
    };
    auto inner = [&](int v) { return shape.vertices[static_cast<std::size_t>(v)] * k; };
    auto plain = [&](const glm::vec3& corner, const glm::vec3& dir) { return Vertex{corner + dir * r, dir, {0, 0}, -1.0f}; };

    // Rounded edges: cylinders around the inner hull's edges. With corner
    // labels the faces split their edges at the midpoints, so the strips do
    // too (no T-junctions between the face and the strip).
    for (const auto& [edge, faces] : edgeFaces) {
        if (faces.size() != 2) throw std::invalid_argument("roundedPolyhedron: not a closed polyhedron");
        const glm::vec3 a = inner(edge.first), b = inner(edge.second);
        std::vector<glm::vec3> along{a};
        if (shape.cornerLabels) along.push_back((a + b) * 0.5f);
        along.push_back(b);
        for (std::size_t piece = 0; piece + 1 < along.size(); ++piece) {
            const glm::vec3 p = along[piece], q = along[piece + 1];
            for (int s = 0; s < arcSegments; ++s) {
                const glm::vec3 d0 = arc(faces[0], faces[1], s), d1 = arc(faces[0], faces[1], s + 1);
                addTriangle(mesh, plain(p, d0), plain(q, d0), plain(q, d1));
                addTriangle(mesh, plain(p, d0), plain(q, d1), plain(p, d1));
            }
        }
    }

    // Rounded corners: sphere patches around the inner hull's corners, one
    // fan of rings per edge leaving the corner.
    for (std::size_t v = 0; v < shape.vertices.size(); ++v) {
        glm::vec3 sum(0);
        for (std::size_t f = 0; f < shape.faces.size(); ++f)
            if (std::find(shape.faces[f].begin(), shape.faces[f].end(), static_cast<int>(v)) != shape.faces[f].end())
                sum += shape.normals[f];
        const glm::vec3 middle = glm::normalize(sum);
        const glm::vec3 corner = inner(static_cast<int>(v));
        auto ring = [&](const glm::vec3& rim, int i) {
            return glm::normalize(middle * (1 - static_cast<float>(i) / arcSegments) + rim * (static_cast<float>(i) / arcSegments));
        };
        for (const auto& [edge, faces] : edgeFaces) {
            if (edge.first != static_cast<int>(v) && edge.second != static_cast<int>(v)) continue;
            for (int s = 0; s < arcSegments; ++s) {
                const glm::vec3 rim0 = arc(faces[0], faces[1], s), rim1 = arc(faces[0], faces[1], s + 1);
                addTriangle(mesh, plain(corner, middle), plain(corner, ring(rim0, 1)), plain(corner, ring(rim1, 1)));
                for (int i = 1; i < arcSegments; ++i) {
                    addTriangle(mesh, plain(corner, ring(rim0, i)), plain(corner, ring(rim0, i + 1)),
                                plain(corner, ring(rim1, i + 1)));
                    addTriangle(mesh, plain(corner, ring(rim0, i)), plain(corner, ring(rim1, i + 1)),
                                plain(corner, ring(rim1, i)));
                }
            }
        }
    }
    return mesh;
}

} // namespace dice::gfx
