#pragma once

#include <glm/glm.hpp>

namespace dice::gfx {

struct Camera {
    glm::vec3 eye{0};
    glm::vec3 target{0};
    glm::mat4 view{1};
    glm::mat4 projection{1};

    glm::mat4 viewProjection() const { return projection * view; }
};

// Outer extent of the dice tray, in sim units (floor top at y = 0).
struct TrayBounds {
    float halfWidth;  // inner half-size along x
    float halfDepth;  // inner half-size along z (+z faces the player)
    float wallThickness;
    float wallHeight;
};

// Camera looking down at the tray from the player's side at `pitchDegrees`
// below horizontal, pulled back just far enough that the whole tray fits
// within `margin` of the viewport (in NDC) for the given aspect ratio.
Camera fitTrayCamera(const TrayBounds& tray, float aspect, float pitchDegrees = 55.0f, float fovYDegrees = 35.0f,
                     float margin = 0.94f);

} // namespace dice::gfx
