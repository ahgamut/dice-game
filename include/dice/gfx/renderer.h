#pragma once

#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "dice/gfx/camera.h"
#include "dice/gfx/gl_resources.h"
#include "dice/gfx/shadow.h"
#include "dice/sim/roll_sim.h"
#include "dice/sim/trajectory.h"

namespace dice::gfx {

struct DieDrawable {
    sim::Pose pose;   // visual pose (physical orientation * label rotation)
    glm::vec3 color;  // body color, linear RGB
};

// Runtime toggles, mainly for comparing the effects by eye.
struct SceneOptions {
    bool shadows = true;        // shadow map from the key light
    bool contactShadows = true; // ambient darkening under dice and along tray creases
};

// Draws the table, the dice tray and the dice. Owns all GL resources; call
// init() with a current GL context (hello_imgui PostInit) and shutdown()
// before the context goes away (BeforeExit).
class SceneRenderer {
public:
    // Fails only if the main shader does not build. A shadow map that can't
    // be created is reported in `error` but leaves the renderer usable.
    bool init(const sim::RollConfig& config, std::string& error);
    void shutdown();

    // Renders into the framebuffer bound on entry (after a shadow pass into
    // its own) and leaves depth testing, culling, the program, the VAO and
    // the textures unbound for ImGui.
    void render(int framebufferWidth, int framebufferHeight, const std::vector<DieDrawable>& dice);

    const Camera& camera() const { return camera_; }
    bool hasShadowMap() const { return shadowMap_.texture() != 0; }

    SceneOptions options;

private:
    enum Material { kPlastic = 0, kFelt = 1, kWood = 2 };
    struct Object {
        const GlMesh* mesh;
        glm::mat4 model;
        glm::vec3 color;
        Material material;
        float specular;
        float shininess;
        glm::vec3 grainAxis{0};   // wood: long axis of the board
        glm::vec3 grainOrigin{0}; // wood: center of the (virtual) log
    };
    static constexpr int kMaxOccluders = 4;

    void drawObject(const Object& o);
    void renderShadowPass(const std::vector<glm::mat4>& dieModels);

    TrayBounds tray_{};
    float dieEdge_ = 1;
    glm::vec3 towardLight_{0};
    Camera camera_;
    LightFrustum lightFrustum_;
    float shadowNormalOffset_ = 0;

    GLuint program_ = 0, depthProgram_ = 0;
    GLuint atlas_ = 0;
    ShadowMap shadowMap_;
    GlMesh dieMesh_;
    GlMesh tableMesh_, floorMesh_, sideWallMesh_, endWallMesh_;
    std::vector<Object> trayObjects_;
    std::vector<const Object*> shadowCasters_; // tray objects drawn into the shadow map

    struct {
        GLint model, viewProj, lightViewProj, eye, baseColor, pipColor, useLabels, faceLabel, atlas, lightDir,
            lightColor, skyColor, groundColor, specular, shininess, material, grainAxis, grainOrigin, useShadows,
            shadowMap, shadowTexel, shadowNormalOffset, occluders, creaseAo, trayInner, viewport;
    } u_{};
    struct {
        GLint model, lightViewProj;
    } du_{};
};

} // namespace dice::gfx
