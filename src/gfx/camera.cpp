#include "dice/gfx/camera.h"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

namespace dice::gfx {

namespace {

Camera makeCamera(const glm::vec3& target, float distance, float pitch, float fovY, float aspect) {
    Camera c;
    c.target = target;
    c.eye = target + distance * glm::vec3(0, std::sin(pitch), std::cos(pitch));
    c.view = glm::lookAt(c.eye, c.target, glm::vec3(0, 1, 0));
    c.projection = glm::perspective(fovY, aspect, 0.1f, distance * 4 + 50);
    return c;
}

// Largest |x| or |y| in NDC over the tray's outer corners (infinite if any
// corner is behind the camera).
float ndcExtent(const Camera& c, const TrayBounds& t) {
    const float x = t.halfWidth + t.wallThickness;
    const float z = t.halfDepth + t.wallThickness;
    const glm::mat4 vp = c.viewProjection();
    float extent = 0;
    for (float sx : {-1.0f, 1.0f})
        for (float sz : {-1.0f, 1.0f})
            for (float y : {0.0f, t.wallHeight}) {
                const glm::vec4 p = vp * glm::vec4(sx * x, y, sz * z, 1);
                if (p.w <= 0) return INFINITY;
                extent = std::max({extent, std::fabs(p.x / p.w), std::fabs(p.y / p.w)});
            }
    return extent;
}

} // namespace

Camera fitTrayCamera(const TrayBounds& tray, float aspect, float pitchDegrees, float fovYDegrees, float margin) {
    const float pitch = glm::radians(pitchDegrees);
    const float fovY = glm::radians(fovYDegrees);
    const glm::vec3 target(0, tray.wallHeight * 0.25f, 0);
    float lo = 1, hi = 500;
    for (int i = 0; i < 50; ++i) {
        const float mid = (lo + hi) / 2;
        if (ndcExtent(makeCamera(target, mid, pitch, fovY, aspect), tray) > margin) lo = mid;
        else hi = mid;
    }
    return makeCamera(target, hi, pitch, fovY, aspect);
}

} // namespace dice::gfx
