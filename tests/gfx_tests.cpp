// Tests for the GL-free graphics code (meshes, camera, pip atlas, light frustum).

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "dice/gfx/camera.h"
#include "dice/gfx/mesh_data.h"
#include "dice/gfx/pip_atlas.h"
#include "dice/gfx/shadow.h"

namespace {

using namespace dice::gfx;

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

void testRoundedCube() {
    const float edge = 1.0f, r = 0.1f, h = 0.5f;
    const MeshData m = roundedCube(edge, r, 6);
    CHECK(!m.vertices.empty());
    CHECK(m.indices.size() % 3 == 0);
    bool inBounds = true, unitNormals = true, onSurface = true, uvOk = true, facesOk = true, indicesOk = true;
    for (const Vertex& v : m.vertices) {
        inBounds = inBounds && glm::all(glm::lessThanEqual(glm::abs(v.position), glm::vec3(h + 1e-5f)));
        unitNormals = unitNormals && std::fabs(glm::length(v.normal) - 1) < 1e-4f;
        // On a rounded box: distance from the inner box equals the radius.
        const glm::vec3 core = glm::clamp(v.position, glm::vec3(-(h - r)), glm::vec3(h - r));
        onSurface = onSurface && std::fabs(glm::length(v.position - core) - r) < 1e-4f;
        uvOk = uvOk && v.uv.x >= -1e-5f && v.uv.x <= 1 + 1e-5f && v.uv.y >= -1e-5f && v.uv.y <= 1 + 1e-5f;
        facesOk = facesOk && v.face >= 0 && v.face <= 5 && v.face == std::floor(v.face);
    }
    for (uint32_t i : m.indices) indicesOk = indicesOk && i < m.vertices.size();
    CHECK(inBounds);
    CHECK(unitNormals);
    CHECK(onSurface);
    CHECK(uvOk);
    CHECK(facesOk);
    CHECK(indicesOk);
    CHECK(windsOutward(m));

    // The flat part of each face (uv within the rounding) sits at the full
    // half-extent with the axis normal. It is a single quad, so check its
    // corners on the +Y face.
    int foundTop = 0;
    const float flatLo = r / edge - 1e-4f, flatHi = 1 - r / edge + 1e-4f;
    for (const Vertex& v : m.vertices) {
        if (v.face == 2 && v.uv.x >= flatLo && v.uv.x <= flatHi && v.uv.y >= flatLo && v.uv.y <= flatHi) {
            ++foundTop;
            CHECK(std::fabs(v.position.y - h) < 1e-5f && v.normal.y > 0.9999f);
        }
    }
    CHECK(foundTop == 4);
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
}

void testPipAtlas() {
    const int cell = 64;
    const Image img = makeD6PipAtlas(cell);
    CHECK(img.width == 3 * cell && img.height == 2 * cell);
    CHECK(img.pixels.size() == static_cast<std::size_t>(img.width * img.height));
    auto sample = [&](int value, float u, float v) {
        const int cx = (value - 1) % 3, cy = (value - 1) / 3;
        return img.at(cx * cell + static_cast<int>(u * cell), cy * cell + static_cast<int>(v * cell));
    };
    for (int value = 1; value <= 6; ++value) {
        // Odd values have a center pip, even ones don't.
        CHECK((sample(value, 0.5f, 0.5f) > 200) == (value % 2 == 1));
        // Cell borders are always blank (no bleeding between cells).
        CHECK(sample(value, 0.02f, 0.02f) == 0 && sample(value, 0.98f, 0.5f) == 0);
    }
    CHECK(sample(2, 0.27f, 0.27f) > 200 && sample(2, 0.73f, 0.73f) > 200 && sample(2, 0.73f, 0.27f) == 0);
    CHECK(sample(6, 0.27f, 0.5f) > 200 && sample(6, 0.73f, 0.5f) > 200);
    CHECK(sample(4, 0.27f, 0.5f) == 0);
}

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
        {"rounded cube", testRoundedCube},
        {"box", testBox},
        {"camera fits tray", testCameraFitsTray},
        {"pip atlas", testPipAtlas},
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
