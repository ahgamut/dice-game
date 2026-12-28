#pragma once

#include <array>
#include <map>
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
    ShapeId shape = ShapeId::D6;
    float labelStrength = 1.0f;      // 0 hides the die's numbers
    float labelBlur = 0.0f;          // 0 sharp .. 1 blurred numbers
    std::vector<std::string> labels; // text per label slot (the shape's readings); empty: none
};

// Runtime toggles, mainly for comparing the effects by eye.
struct SceneOptions {
    bool shadows = true;        // shadow map from the key light
    bool contactShadows = true; // ambient darkening under dice and along tray creases
    // Frame this area (and a little height) instead of the whole tray, seen
    // more steeply from above: the dice grid on compact screens.
    bool focusArea = false;
    TrayBounds focus{};
};

// Draws the table, the dice tray and the dice. Owns all GL resources; call
// init() with a current GL context (hello_imgui PostInit) and shutdown()
// before the context goes away (BeforeExit).
class SceneRenderer {
public:
    // Fails only if the main shader does not build. A shadow map that can't
    // be created, or a missing label font, is reported in `error` but leaves
    // the renderer usable.
    bool init(const sim::RollConfig& config, std::string& error);
    void shutdown();

    // Renders into the framebuffer bound on entry (after a shadow pass into
    // its own) and leaves depth testing, culling, the program, the VAO and
    // the textures unbound for ImGui.
    void render(int framebufferWidth, int framebufferHeight, const std::vector<DieDrawable>& dice);

    const Camera& camera() const { return camera_; }
    bool hasShadowMap() const { return shadowMap_.texture() != 0; }

    // Renders one die alone, centered and turned by die.pose.orientation
    // (seen from +Z, up +Y), into an offscreen texture `size` pixels square
    // (drawn at twice that and mipmapped for smooth edges; transparent
    // around the die) and returns it for an ImGui::Image (flip v: GL rows
    // go up). Call after render() so the die's labels are in the atlas.
    // Restores the framebuffer, viewport and the state render() leaves.
    GLuint renderDiePreview(const DieDrawable& die, int size);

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
        glm::vec2 grainScale{0}; // wood: grain noise frequency along the face UVs
        float grain = 0;         // wood: grain contrast
    };
    static constexpr int kMaxOccluders = 6; // as in the shader; label slots go up to 20 (a d20)

    void drawObject(const Object& o);
    void renderShadowPass(const std::vector<glm::mat4>& dieModels, const std::vector<DieDrawable>& dice);
    static std::size_t shapeIndex(ShapeId shape);

    TrayBounds tray_{};
    float dieEdge_ = 1;
    glm::vec3 towardLight_{0};
    Camera camera_;
    LightFrustum lightFrustum_;
    float shadowNormalOffset_ = 0;

    GLuint program_ = 0, depthProgram_ = 0;
    GLuint atlas_ = 0;
    ShadowMap shadowMap_;
    // Makes sure every label text of the dice has an atlas cell, rebuilding
    // the atlas from just the texts in use when one is missing.
    void ensureLabels(const std::vector<DieDrawable>& dice);

    std::array<GlMesh, kAllShapes.size()> dieMeshes_;
    std::array<float, kAllShapes.size()> occluderRadius_{};
    std::vector<uint8_t> ttf_;                // label font
    GLuint previewFbo_ = 0, previewColor_ = 0, previewDepth_ = 0;
    int previewSize_ = 0;
    std::map<std::string, int> atlasCells_;   // text -> atlas cell
    GlMesh tableMesh_, floorMesh_, sideWallMesh_, endWallMesh_;
    std::vector<Object> trayObjects_;
    std::vector<const Object*> shadowCasters_; // tray objects drawn into the shadow map

    struct {
        GLint model, viewProj, lightViewProj, eye, baseColor, labelColor, useLabels, faceLabel, atlas, lightDir,
            lightColor, skyColor, groundColor, specular, shininess, material, grain, grainScale, useShadows,
            shadowMap, shadowTexel, shadowNormalOffset, occluders, creaseAo, trayInner, viewport, atlasGrid,
            labelStrength, labelBlur;
    } u_{};
    struct {
        GLint model, lightViewProj;
    } du_{};
};

} // namespace dice::gfx
