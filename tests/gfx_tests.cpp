// Tests for the GL-free graphics code (meshes, camera, label atlas, light frustum).

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <tuple>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "dice/gfx/camera.h"
#include "dice/gfx/mesh_data.h"
#include "dice/gfx/label_atlas.h"
#include "dice/gfx/shadow.h"
#ifdef DICE_HAVE_SIM
#include "dice/gfx/die_mesh.h"
#endif

namespace {

using namespace dice::gfx;
using dice::ShapeId;
using dice::kAllShapes;
using dice::faceCount;
namespace sim = dice::sim;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                                        \
    do {                                                                                                   \
        ++g_checks;                                                                                        \
        if (!(cond)) {                                                                                     \
            ++g_failures;                                                                                  \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                  \
        }                                                                                                  \
    } while (0)

// Every non-degenerate triangle winds counterclockwise seen from outside:
// its geometric normal agrees with the vertex normals.
bool windsOutward(const MeshData& m) {
    for (std::size_t i = 0; i < m.indices.size(); i += 3) {
        const Vertex& a = m.vertices[m.indices[i]];
        const Vertex& b = m.vertices[m.indices[i + 1]];
        const Vertex& c = m.vertices[m.indices[i + 2]];
        const glm::vec3 n = glm::cross(b.position - a.position, c.position - a.position);
        if (glm::length(n) < 1e-9f) continue;
        if (glm::dot(n, a.normal + b.normal + c.normal) <= 0) return false;
    }
    return true;
}

void testBox() {
    const MeshData m = box({2, 0.5f, 1});
    CHECK(m.vertices.size() == 24);
    CHECK(m.indices.size() == 36);
    CHECK(windsOutward(m));
    glm::vec3 lo(1e9f), hi(-1e9f);
    for (const Vertex& v : m.vertices) {
        lo = glm::min(lo, v.position);
        hi = glm::max(hi, v.position);
    }
    CHECK(glm::all(glm::equal(lo, glm::vec3(-2, -0.5f, -1))));
    CHECK(glm::all(glm::equal(hi, glm::vec3(2, 0.5f, 1))));
}

glm::vec2 project(const Camera& c, const glm::vec3& p) {
    const glm::vec4 q = c.viewProjection() * glm::vec4(p, 1);
    return glm::vec2(q) / q.w;
}

void testCameraFitsTray() {
    const TrayBounds tray{7, 5, 0.6f, 2.5f};
    for (float aspect : {16.0f / 10, 4.0f / 3, 1.0f, 0.6f, 21.0f / 9}) {
        const Camera c = fitTrayCamera(tray, aspect);
        CHECK(c.eye.y > 0 && c.eye.z > 0); // above, on the player's side
        float extent = 0;
        for (float sx : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f})
                for (float y : {0.0f, 2.5f}) {
                    const glm::vec2 p = project(c, {sx * 7.6f, y, sz * 5.6f});
                    extent = std::fmax(extent, std::fmax(std::fabs(p.x), std::fabs(p.y)));
                }
        CHECK(extent <= 0.94f + 1e-3f); // fits...
        CHECK(extent >= 0.90f);         // ...without wasting the screen
        // The far wall appears above the near wall on screen.
        CHECK(project(c, {0, 0, -5}).y > project(c, {0, 0, 5}).y);
    }
    // Compact screens: a dice grid (3 x 2) framed steeply, even in a tall
    // phone's portrait aspect.
    const TrayBounds grid{3.6f, 2.4f, 0, 1.4f};
    for (float aspect : {9.0f / 19.5f, 0.6f, 1.0f}) {
        const Camera c = fitTrayCamera(grid, aspect, 62.0f);
        float extent = 0;
        for (float sx : {-1.0f, 1.0f})
            for (float sz : {-1.0f, 1.0f})
                for (float y : {0.0f, 1.4f}) {
                    const glm::vec2 p = project(c, {sx * 3.6f, y, sz * 2.4f});
                    extent = std::fmax(extent, std::fmax(std::fabs(p.x), std::fabs(p.y)));
                }
        CHECK(extent <= 0.94f + 1e-3f && extent >= 0.90f);
    }
}

void testAtlasLayout() {
    const int cell = 64;
    const Image img = makeLabelAtlas(cell, {}, {"1", "2"});
    CHECK(img.width == kLabelAtlasColumns * cell && img.height == kLabelAtlasRows * cell);
    CHECK(img.pixels.size() == static_cast<std::size_t>(img.width * img.height));
    CHECK(kLabelAtlasCells >= 6 * 20); // every face of six d20s

    // Texts that read as another number upside down get an underline.
    for (const char* t : {"6", "9", "16", "91", "66", "68", "86", "106", "18"}) CHECK(needsUnderline(t));
    for (const char* t : {"1", "8", "11", "88", "69", "96", "10", "0", "2", "7", "-6", "-9", "12", "-14", "137", ""})
        CHECK(!needsUnderline(t));
    // Without a font the atlas stays blank.
    CHECK(std::all_of(img.pixels.begin(), img.pixels.end(), [](uint8_t p) { return p == 0; }));
}

#ifdef DICE_TEST_FONT
// Coverage of a cell at (u, v) in [0,1], v up.
uint8_t cellAt(const Image& img, int cell, int cellSize, float u, float v) {
    const int cx = cell % kLabelAtlasColumns, cy = cell / kLabelAtlasColumns;
    return img.at(cx * cellSize + static_cast<int>(u * cellSize), cy * cellSize + static_cast<int>(v * cellSize));
}

// Coverage-weighted extent of a cell: total, centroid, left and right edges.
struct Ink {
    double total = 0, cu = 0, cv = 0;
    float left = 1, right = 0, bottom = 1;
};
Ink inkOf(const Image& img, int cell, int size) {
    Ink ink;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const float u = (x + 0.5f) / size, v = (y + 0.5f) / size;
            const double c = cellAt(img, cell, size, u, v) / 255.0;
            if (c <= 0) continue;
            ink.total += c;
            ink.cu += c * u;
            ink.cv += c * v;
            if (c > 0.5) {
                ink.left = std::fmin(ink.left, u);
                ink.right = std::fmax(ink.right, u);
                ink.bottom = std::fmin(ink.bottom, v);
            }
        }
    if (ink.total > 0) ink.cu /= ink.total, ink.cv /= ink.total;
    return ink;
}

void testNumberAtlas() {
    std::ifstream in(DICE_TEST_FONT, std::ios::binary);
    const std::vector<uint8_t> ttf((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(ttf.size() > 10000);
    const int size = 96;
    // Cell c holds texts[c]: the numbers 0..20, then some custom faces.
    std::vector<std::string> texts;
    for (int v = 0; v <= 20; ++v) texts.push_back(std::to_string(v));
    for (const char* t : {"-14", "137", "-3", "75"}) texts.push_back(t);
    auto cellOf = [&](const std::string& t) {
        return static_cast<int>(std::find(texts.begin(), texts.end(), t) - texts.begin());
    };
    auto numberCell = [&](int v) { return cellOf(std::to_string(v)); };
    const Image img = makeLabelAtlas(size, ttf, texts);
    bool drawn = true, centered = true, margins = true;
    for (int c = 0; c < static_cast<int>(texts.size()); ++c) {
        const Ink ink = inkOf(img, c, size);
        drawn = drawn && ink.total > 0.03 * size * size;
        // The ink's box is centered (its centroid isn't: a 1 is thin).
        centered = centered && std::fabs((ink.left + ink.right) / 2 - 0.5f) < 0.03f && std::fabs(ink.cv - 0.5) < 0.1;
        margins = margins && ink.left > 0.04f && ink.right < 0.96f;
    }
    CHECK(drawn);
    CHECK(centered);
    CHECK(margins);
    // Two digits are wider than one; 6 and 9 are underlined (ink lower
    // than an 8 reaches), other digits not.
    CHECK(inkOf(img, numberCell(18), size).right - inkOf(img, numberCell(18), size).left >
          inkOf(img, numberCell(8), size).right - inkOf(img, numberCell(8), size).left + 0.1f);
    const float eight = inkOf(img, numberCell(8), size).bottom;
    CHECK(inkOf(img, numberCell(6), size).bottom < eight - 0.05f);
    CHECK(inkOf(img, numberCell(9), size).bottom < eight - 0.05f);
    CHECK(std::fabs(inkOf(img, numberCell(3), size).bottom - eight) < 0.03f);
    // Upright: a 7's bar is at the top.
    CHECK(cellAt(img, numberCell(7), size, 0.5f, 0.75f) > 128 || cellAt(img, numberCell(7), size, 0.45f, 0.77f) > 128);
    CHECK(cellAt(img, numberCell(7), size, 0.62f, 0.25f) < 64);
    // Three characters shrink to fit the width; a minus sign is drawn.
    const Ink wide = inkOf(img, cellOf("137"), size), neg = inkOf(img, cellOf("-3"), size), three = inkOf(img, numberCell(3), size);
    CHECK(wide.right - wide.left < 0.9f && wide.right - wide.left > 0.6f);
    CHECK(neg.right - neg.left > three.right - three.left + 0.1f);
    // Cells past the texts stay blank.
    bool blank = true;
    for (float u = 0.05f; u < 1; u += 0.1f)
        for (float v = 0.05f; v < 1; v += 0.1f) blank = blank && cellAt(img, static_cast<int>(texts.size()), size, u, v) == 0;
    CHECK(blank);
}
#endif

#ifdef DICE_HAVE_SIM
// Every edge (by position) is shared by exactly two triangles in opposite
// directions: no holes, cracks or T-junctions.
bool watertight(const MeshData& m) {
    auto key = [](const glm::vec3& p) {
        return std::make_tuple(std::lround(p.x * 1e5), std::lround(p.y * 1e5), std::lround(p.z * 1e5));
    };
    std::map<std::pair<decltype(key(glm::vec3())), decltype(key(glm::vec3()))>, int> edges;
    for (std::size_t i = 0; i < m.indices.size(); i += 3)
        for (int e = 0; e < 3; ++e) {
            const auto a = key(m.vertices[m.indices[i + e]].position);
            const auto b = key(m.vertices[m.indices[i + (e + 1) % 3]].position);
            if (a == b) continue; // degenerate sliver at a pole
            ++edges[{a, b}];
        }
    for (const auto& [edge, count] : edges) {
        const auto it = edges.find({edge.second, edge.first});
        if (count != 1 || it == edges.end() || it->second != 1) return false;
    }
    return true;
}

void testDieMeshes() {
    for (ShapeId id : kAllShapes) {
        const sim::ShapeGeometry& g = sim::shapeGeometry(id);
        const MeshData m = dieMesh(id, 1.0f, 0.1f);
        CHECK(!m.vertices.empty() && m.indices.size() % 3 == 0);
        CHECK(windsOutward(m));
        bool inside = true, unit = true, slotsOk = true, labelledFlat = true;
        std::vector<int> slotUse(static_cast<std::size_t>(faceCount(id)), 0);
        for (const Vertex& v : m.vertices) {
            for (const sim::Vec3f& n : g.faceNormals)
                inside = inside && glm::dot(v.position, glm::vec3(n.x, n.y, n.z)) <= g.inradius + 1e-4f;
            unit = unit && std::fabs(glm::length(v.normal) - 1) < 1e-4f;
            const int slot = static_cast<int>(v.face);
            if (slot < 0) continue;
            slotsOk = slotsOk && slot < faceCount(id);
            if (slot < faceCount(id)) ++slotUse[static_cast<std::size_t>(slot)];
            labelledFlat = labelledFlat && std::fabs(glm::dot(v.position, v.normal) - g.inradius) < 1e-4f;
        }
        CHECK(inside);
        CHECK(unit);
        CHECK(slotsOk);
        CHECK(labelledFlat);
        CHECK(std::all_of(slotUse.begin(), slotUse.end(), [](int n) { return n > 0; }));
        CHECK(watertight(m));

        // Every label square lies inside the flat part of its face, big
        // enough to read, upright along a direction in the face.
        const Polyhedron p = polyhedronOf(g, 1.0f);
        const std::vector<LabelFrame> frames = labelFrames(p, g.convexRadius);
        CHECK(frames.size() == (g.readsCorner ? 12u : g.faces.size()));
        const float k = (g.inradius - g.convexRadius) / g.inradius;
        bool fits = true, sized = true, inPlane = true;
        for (const LabelFrame& f : frames) {
            const glm::vec3 n = p.normals[static_cast<std::size_t>(f.face)];
            std::vector<glm::vec3> poly;
            for (int vi : p.faces[static_cast<std::size_t>(f.face)])
                poly.push_back(p.vertices[static_cast<std::size_t>(vi)] * k + n * g.convexRadius);
            inPlane = inPlane && std::fabs(glm::dot(f.up, n)) < 1e-5f && std::fabs(glm::dot(f.right, n)) < 1e-5f;
            sized = sized && f.half > (g.readsCorner ? 0.04f : 0.10f);
            for (float su : {-1.0f, 1.0f})
                for (float sv : {-1.0f, 1.0f}) {
                    // The glyph area stays on the face.
                    const glm::vec3 c =
                        f.center + f.right * (su * kGlyphHalfWidth * f.half) + f.up * (sv * kGlyphHalfHeight * f.half);
                    for (std::size_t e = 0; e < poly.size(); ++e) {
                        const glm::vec3 inward = glm::normalize(glm::cross(n, poly[(e + 1) % poly.size()] - poly[e]));
                        fits = fits && glm::dot(c - poly[e], inward) >= -1e-5f;
                    }
                }
        }
        CHECK(fits);
        CHECK(sized);
        CHECK(inPlane);

        if (g.readsCorner) {
            // The d4's numbers sit out toward their corners.
            bool outward = true;
            for (const LabelFrame& f : frames) {
                const glm::vec3 corner = p.vertices[static_cast<std::size_t>(f.slot)];
                const glm::vec3 n = p.normals[static_cast<std::size_t>(f.face)];
                const glm::vec3 centroid = n * g.inradius;
                outward = outward && glm::length(f.center - centroid) > 0.5f * glm::length(corner * k + n * g.convexRadius - centroid);
            }
            CHECK(outward);
        } else {
            // Face numbers are centered on regular faces (all but the d10's
            // kites) and, on the d6, square to the edges.
            bool centered = true, square = true;
            for (const LabelFrame& f : frames) {
                const glm::vec3 n = p.normals[static_cast<std::size_t>(f.face)];
                if (id != ShapeId::D10) centered = centered && glm::length(f.center - n * g.inradius) < 1e-3f;
                if (id == ShapeId::D6) {
                    const float c = std::fabs(f.up.x) + std::fabs(f.up.y) + std::fabs(f.up.z);
                    square = square && std::fabs(c - 1) < 1e-4f; // along an axis
                }
            }
            CHECK(centered);
            CHECK(square);
        }
    }
}
#endif

glm::vec3 toNdc(const glm::mat4& vp, const glm::vec3& p) {
    const glm::vec4 q = vp * glm::vec4(p, 1);
    return glm::vec3(q) / q.w;
}

void testLightFrustum() {
    // The renderer's setup: tray plus table margin receive, the tray volume
    // up to the invisible ceiling casts.
    const Aabb receivers{{-10.1f, -0.3f, -8.1f}, {10.1f, 2.5f, 8.1f}};
    const Aabb casters{{-7.6f, -0.3f, -5.6f}, {7.6f, 14.0f, 5.6f}};
    for (const glm::vec3& dir : {glm::vec3(-0.35f, 1, 0.45f), glm::vec3(0, 1, 0), glm::vec3(0.8f, 0.5f, -0.2f)}) {
        const LightFrustum f = fitLightFrustum(dir, receivers, casters);
        const glm::mat4 vp = f.viewProjection();
        const glm::vec3 l = glm::normalize(dir);
        auto inside = [](const glm::vec3& p) { return glm::all(glm::lessThanEqual(glm::abs(p), glm::vec3(1 + 1e-4f))); };

        glm::vec2 lo(1e9f), hi(-1e9f);
        bool receiversInside = true, castersInDepth = true;
        for (int i = 0; i < 8; ++i) {
            auto corner = [i](const Aabb& b) {
                return glm::vec3(i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z);
            };
            const glm::vec3 r = toNdc(vp, corner(receivers));
            receiversInside = receiversInside && inside(r);
            lo = glm::min(lo, glm::vec2(r));
            hi = glm::max(hi, glm::vec2(r));
            castersInDepth = castersInDepth && std::fabs(toNdc(vp, corner(casters)).z) <= 1;
        }
        CHECK(receiversInside);
        CHECK(castersInDepth);
        // The footprint is tight: receivers reach every edge of the map.
        CHECK(lo.x < -0.999f && lo.y < -0.999f && hi.x > 0.999f && hi.y > 0.999f);

        // Orthographic along the light: moving toward the light keeps the
        // map position and decreases depth (closer to the light).
        const glm::vec3 a = toNdc(vp, {1, 0, 2}), b = toNdc(vp, glm::vec3(1, 0, 2) + 3.0f * l);
        CHECK(glm::length(glm::vec2(a) - glm::vec2(b)) < 1e-4f);
        CHECK(b.z < a.z);
        // A die resting on the felt sits in front of the felt under it.
        CHECK(toNdc(vp, {0, 1, 0}).z < toNdc(vp, glm::vec3(0, 1, 0) - (1 / l.y) * l).z);
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"box", testBox},
        {"camera fits tray", testCameraFitsTray},
        {"atlas layout", testAtlasLayout},
#ifdef DICE_TEST_FONT
        {"number atlas", testNumberAtlas},
#endif
#ifdef DICE_HAVE_SIM
        {"die meshes", testDieMeshes},
#endif
        {"light frustum", testLightFrustum},
    };
    for (const auto& [name, fn] : tests) {
        const int before = g_failures;
        fn();
        std::printf("%-30s %s\n", name, g_failures == before ? "ok" : "FAILED");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
