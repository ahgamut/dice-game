#pragma once

#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "dice/gfx/camera.h"
#include "dice/gfx/gl_resources.h"
#include "dice/sim/roll_sim.h"
#include "dice/sim/trajectory.h"

namespace dice::gfx {

struct DieDrawable {
    sim::Pose pose;   // visual pose (physical orientation * label rotation)
    glm::vec3 color;  // body color, linear RGB
};

// Draws the table, the dice tray and the dice. Owns all GL resources; call
// init() with a current GL context (hello_imgui PostInit) and shutdown()
// before the context goes away (BeforeExit).
class SceneRenderer {
public:
    bool init(const sim::RollConfig& config, std::string& error);
    void shutdown();

    // Renders into the currently bound framebuffer and leaves depth testing,
    // culling, the program and the VAO unbound for ImGui.
    void render(int framebufferWidth, int framebufferHeight, const std::vector<DieDrawable>& dice);

    const Camera& camera() const { return camera_; }

private:
    struct Object {
        const GlMesh* mesh;
        glm::mat4 model;
        glm::vec3 color;
        glm::vec2 grainScale;
        float grain;
        float specular;
        float shininess;
    };
    void drawObject(const Object& o);

    TrayBounds tray_{};
    Camera camera_;
    GLuint program_ = 0;
    GLuint atlas_ = 0;
    GlMesh dieMesh_;
    GlMesh tableMesh_, floorMesh_, sideWallMesh_, endWallMesh_;
    std::vector<Object> trayObjects_;

    struct {
        GLint model, viewProj, eye, baseColor, pipColor, useLabels, faceLabel, atlas, lightDir, lightColor,
            skyColor, groundColor, specular, shininess, grain, grainScale;
    } u_{};
};

} // namespace dice::gfx
