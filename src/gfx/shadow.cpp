#include "dice/gfx/shadow.h"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

namespace dice::gfx {

namespace {

template <typename Fn>
void forEachCorner(const Aabb& b, Fn fn) {
    for (int i = 0; i < 8; ++i)
        fn(glm::vec3(i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z));
}

} // namespace

LightFrustum fitLightFrustum(const glm::vec3& towardLight, const Aabb& receivers, const Aabb& casters) {
    const glm::vec3 dir = glm::normalize(towardLight);
    const glm::vec3 center = (receivers.min + receivers.max) * 0.5f;
    const glm::vec3 up = std::fabs(dir.y) > 0.99f ? glm::vec3(0, 0, -1) : glm::vec3(0, 1, 0);

    LightFrustum f;
    f.view = glm::lookAt(center + dir, center, up);

    glm::vec2 lo(INFINITY), hi(-INFINITY);
    float nearZ = -INFINITY, farZ = INFINITY; // view space looks down -z
    forEachCorner(receivers, [&](const glm::vec3& p) {
        const glm::vec3 v(f.view * glm::vec4(p, 1));
        lo = glm::min(lo, glm::vec2(v));
        hi = glm::max(hi, glm::vec2(v));
        nearZ = std::max(nearZ, v.z);
        farZ = std::min(farZ, v.z);
    });
    forEachCorner(casters, [&](const glm::vec3& p) {
        const float z = (f.view * glm::vec4(p, 1)).z;
        nearZ = std::max(nearZ, z);
        farZ = std::min(farZ, z);
    });

    // A little slack in depth so nothing sits exactly on a clip plane.
    const float pad = 0.01f * (nearZ - farZ) + 0.01f;
    f.projection = glm::ortho(lo.x, hi.x, lo.y, hi.y, -(nearZ + pad), -(farZ - pad));
    return f;
}

} // namespace dice::gfx
