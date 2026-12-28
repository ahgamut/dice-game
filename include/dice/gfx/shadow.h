#pragma once

#include <glm/glm.hpp>

namespace dice::gfx {

struct Aabb {
    glm::vec3 min;
    glm::vec3 max;
};

// Orthographic view of the scene from a directional light, for shadow mapping.
struct LightFrustum {
    glm::mat4 view{1};
    glm::mat4 projection{1};

    glm::mat4 viewProjection() const { return projection * view; }
};

// Fits an orthographic light frustum looking along -towardLight. Its
// footprint covers `receivers` exactly, which is all that matters: anything
// that shadows a receiver lies on the same light ray, so it projects inside
// that footprint too. Its depth range covers both boxes, so casters high
// above the receivers (dice in flight) are not clipped by the near plane.
LightFrustum fitLightFrustum(const glm::vec3& towardLight, const Aabb& receivers, const Aabb& casters);

} // namespace dice::gfx
