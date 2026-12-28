#include "dice/gfx/renderer.h"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "hello_imgui/hello_imgui_assets.h"

#include "dice/gfx/die_mesh.h"
#include "dice/gfx/label_atlas.h"
#include "dice/sim/shapes.h"

namespace dice::gfx {

namespace {

const char* kVertexShader = R"glsl(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in float aFace;

uniform mat4 uModel;
uniform mat4 uViewProj;
uniform mat4 uLightViewProj;
uniform float uShadowNormalOffset;

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
out vec3 vLightPos; // shadow map coordinates in [0, 1]
flat out int vFace;

void main() {
    vec4 world = uModel * vec4(aPos, 1.0);
    vec3 n = mat3(uModel) * aNormal; // models are rigid transforms
    vWorldPos = world.xyz;
    vNormal = n;
    vUV = aUV;
    vFace = int(floor(aFace + 0.5)); // -1: no label here
    // Look the shadow up from slightly off the surface (normal offset) so
    // lit faces don't shadow themselves.
    vec4 light = uLightViewProj * vec4(world.xyz + n * uShadowNormalOffset, 1.0);
    vLightPos = light.xyz * 0.5 + 0.5; // orthographic: w == 1
    gl_Position = uViewProj * world;
}
)glsl";

const char* kFragmentShader = R"glsl(
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;
in vec3 vLightPos;
flat in int vFace;

const int kMaxOccluders = 6;
const int kPlastic = 0;
const int kFelt = 1;
const int kWood = 2;

uniform vec3 uEye;
uniform vec3 uBaseColor;
uniform vec3 uLabelColor;
uniform int uUseLabels;
uniform int uFaceLabel[20]; // atlas cell per label slot (-1: none)
uniform vec2 uAtlasGrid;     // columns, rows
uniform sampler2D uAtlas;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform float uSpecular;
uniform float uShininess;
uniform int uMaterial;
uniform float uGrain;
uniform vec2 uGrainScale;
uniform int uUseShadows;
uniform sampler2DShadow uShadowMap;
uniform float uShadowTexel;
uniform vec4 uOccluders[kMaxOccluders]; // xyz: center, w: radius (0 = unused)
uniform int uCreaseAo;
uniform vec3 uTrayInner; // half width, wall height, half depth
uniform vec2 uViewport;
uniform float uLabelStrength; // fades a die's numbers out (0) and in (1)
uniform float uLabelBlur;     // blurs them (0 sharp, 1 about three mip levels softer)

out vec4 fragColor;

float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

// Value noise that fades to its mean once a cell gets smaller than a pixel,
// instead of sparkling.
float aaNoise(vec2 p) {
    float w = length(fwidth(p));
    return mix(valueNoise(p), 0.5, smoothstep(0.3, 0.9, w));
}

vec3 feltAlbedo(vec3 base, vec3 p) {
    vec2 q = p.xz;
    float blotch = 0.65 * valueNoise(q * 0.9) + 0.35 * valueNoise(q * 2.7);
    float fiber = aaNoise(q * 23.0) * 0.6 + aaNoise(q * vec2(61.0, 47.0)) * 0.4;
    return base * (0.88 + 0.24 * blotch) * (0.9 + 0.2 * fiber);
}

// Wood: noise stretched along the board (per-face UVs) reads as grain streaks.
vec3 woodAlbedo(vec3 base, vec2 uv) {
    vec2 p = uv * uGrainScale;
    float g = 0.6 * valueNoise(p) + 0.4 * valueNoise(p * 4.3);
    return base * (1.0 + uGrain * (g - 0.5));
}

// Fraction of the key light reaching this point: 3x3 taps of 2x2 hardware PCF.
float shadowFactor() {
    if (uUseShadows == 0) return 1.0;
    vec3 p = vLightPos;
    if (any(lessThan(p, vec3(0.0))) || any(greaterThan(p, vec3(1.0)))) return 1.0;
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            // textureLod: this runs in non-uniform control flow, where
            // implicit derivatives are undefined (the map has no mips).
            lit += textureLod(uShadowMap, vec3(p.xy + vec2(float(x), float(y)) * (1.5 * uShadowTexel), p.z), 0.0);
    return lit / 9.0;
}

// Sky visibility. Each die blocks the sky like a sphere (cosine-weighted
// solid angle r^2/d^2), and the tray's inner creases (floor/wall and
// wall/wall) darken nearby surfaces.
float ambientOcclusion(vec3 p, vec3 n) {
    float vis = 1.0;
    for (int i = 0; i < kMaxOccluders; ++i) {
        float r = uOccluders[i].w;
        if (r <= 0.0) continue;
        vec3 d = uOccluders[i].xyz - p;
        float d2 = max(dot(d, d), 1e-4);
        float occ = clamp(dot(n, d) * inversesqrt(d2), 0.0, 1.0) * r * r / d2;
        vis *= 1.0 - 0.85 * clamp(occ, 0.0, 1.0);
    }
    if (uCreaseAo != 0) {
        vec3 gap = vec3(uTrayInner.x - abs(p.x), p.y, uTrayInner.z - abs(p.z));
        if (all(greaterThan(gap, vec3(-0.01)))) {
            // Distance to the nearest crease is the middle of the three gaps.
            float crease = max(min(gap.x, gap.y), min(max(gap.x, gap.y), gap.z));
            vis *= 1.0 - 0.45 * exp(-2.2 * max(crease, 0.0));
        }
    }
    return vis;
}

void main() {
    vec3 n = normalize(vNormal);
    vec3 albedo = uBaseColor;
    float ink = 0.0;
    if (uMaterial == kFelt) albedo = feltAlbedo(albedo, vWorldPos);
    else if (uMaterial == kWood) albedo = woodAlbedo(albedo, vUV);
    int cell = vFace >= 0 ? uFaceLabel[vFace] : -1;
    if (uUseLabels != 0 && cell >= 0) {
        int columns = int(uAtlasGrid.x);
        vec2 origin = vec2(float(cell - (cell / columns) * columns), float(cell / columns));
        ink = texture(uAtlas, (origin + clamp(vUV, 0.0, 1.0)) / uAtlasGrid, 3.0 * uLabelBlur).r * uLabelStrength *
              (1.0 - 0.35 * uLabelBlur);
        // Darken the rim of each digit so it reads as engraved.
        float rim = 4.0 * ink * (1.0 - ink);
        albedo = mix(albedo, uLabelColor, ink) * (1.0 - 0.6 * rim);
    }

    vec3 l = normalize(uLightDir);
    vec3 v = normalize(uEye - vWorldPos);
    vec3 h = normalize(l + v);
    float ndl = max(dot(n, l), 0.0);
    float lit = ndl > 0.0 ? shadowFactor() : 0.0;
    float ao = ambientOcclusion(vWorldPos, n);

    vec3 sky = mix(uGroundColor, uSkyColor, 0.5 + 0.5 * n.y);
    vec3 ambient = sky * albedo * ao;
    vec3 diffuse = albedo * uLightColor * ndl * lit;
    float spec = ndl > 0.0 ? pow(max(dot(n, h), 0.0), uShininess) * uSpecular : 0.0;
    vec3 color = ambient + diffuse + uLightColor * spec * lit * (1.0 - 0.7 * ink);
    if (uMaterial == kPlastic) {
        // Glossy plastic picks up a faint sky reflection at grazing angles.
        float fresnel = pow(1.0 - max(dot(n, v), 0.0), 5.0);
        color += uSkyColor * fresnel * uSpecular * 0.6 * ao;
    }

    // Gentle vignette toward the window corners.
    vec2 s = gl_FragCoord.xy / uViewport - 0.5;
    color *= 1.0 - 0.3 * pow(dot(s, s) * 2.0, 1.5);

    fragColor = vec4(pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
}
)glsl";

const char* kDepthVertexShader = R"glsl(
layout(location = 0) in vec3 aPos;
uniform mat4 uModel;
uniform mat4 uLightViewProj;
void main() { gl_Position = uLightViewProj * uModel * vec4(aPos, 1.0); }
)glsl";

const char* kDepthFragmentShader = R"glsl(
void main() {}
)glsl";

constexpr float kWallThickness = 0.6f;
constexpr float kFloorThickness = 0.3f;
constexpr int kAtlasCellSize = 128;
constexpr int kShadowMapSize = 2048;
// The table around the tray that can catch the walls' shadows.
constexpr float kShadowTableMargin = 2.5f;
// Contact darkening treats a die as a sphere: for a d6 (inradius 0.5) the
// equal-volume sphere has radius 0.62; other shapes scale with their size.
constexpr float kOccluderPerInradius = 1.24f;

glm::mat4 translate(const glm::vec3& t) { return glm::translate(glm::mat4(1), t); }

} // namespace

bool SceneRenderer::init(const sim::RollConfig& config, std::string& error) {
    program_ = buildProgram(kVertexShader, kFragmentShader, error);
    if (!program_) return false;
    auto loc = [&](const char* name) { return glGetUniformLocation(program_, name); };
    u_.model = loc("uModel");
    u_.viewProj = loc("uViewProj");
    u_.lightViewProj = loc("uLightViewProj");
    u_.eye = loc("uEye");
    u_.baseColor = loc("uBaseColor");
    u_.labelColor = loc("uLabelColor");
    u_.useLabels = loc("uUseLabels");
    u_.faceLabel = loc("uFaceLabel");
    u_.atlas = loc("uAtlas");
    u_.lightDir = loc("uLightDir");
    u_.lightColor = loc("uLightColor");
    u_.skyColor = loc("uSkyColor");
    u_.groundColor = loc("uGroundColor");
    u_.specular = loc("uSpecular");
    u_.shininess = loc("uShininess");
    u_.material = loc("uMaterial");
    u_.grain = loc("uGrain");
    u_.grainScale = loc("uGrainScale");
    u_.useShadows = loc("uUseShadows");
    u_.shadowMap = loc("uShadowMap");
    u_.shadowTexel = loc("uShadowTexel");
    u_.shadowNormalOffset = loc("uShadowNormalOffset");
    u_.occluders = loc("uOccluders");
    u_.creaseAo = loc("uCreaseAo");
    u_.trayInner = loc("uTrayInner");
    u_.viewport = loc("uViewport");
    u_.atlasGrid = loc("uAtlasGrid");
    u_.labelStrength = loc("uLabelStrength");
    u_.labelBlur = loc("uLabelBlur");

    // The atlas and the shadow map are different sampler types, so they
    // must never share a texture unit, even while one is unused.
    glUseProgram(program_);
    glUniform1i(u_.atlas, 0);
    glUniform1i(u_.shadowMap, 1);
    glUseProgram(0);

    // Numbers come from the game's UI font (bundled by hello_imgui).
    const char* fontPath = "fonts/DroidSans.ttf";
    if (HelloImGui::AssetExists(fontPath)) {
        HelloImGui::AssetFileData font = HelloImGui::LoadAssetFileData(fontPath);
        const auto* bytes = static_cast<const uint8_t*>(font.data);
        ttf_.assign(bytes, bytes + font.dataSize);
        HelloImGui::FreeAssetFileData(&font);
    } else {
        error += "Label font fonts/DroidSans.ttf not found: dice show no numbers. ";
    }
    // Start with the standard dice's numbers; render() adds others as needed.
    std::vector<DieDrawable> standard(1);
    for (int v = 0; v <= 20; ++v) standard[0].labels.push_back(std::to_string(v));
    ensureLabels(standard);
    dieEdge_ = config.dieEdge;
    for (std::size_t i = 0; i < kAllShapes.size(); ++i) {
        const ShapeId shape = kAllShapes[i];
        dieMeshes_[i].upload(dieMesh(shape, config.dieEdge, config.dieCornerRadius));
        occluderRadius_[i] = kOccluderPerInradius * sim::shapeGeometry(shape).inradius * config.dieEdge;
    }

    const float w = config.trayHalfWidth, d = config.trayHalfDepth, t = kWallThickness;
    const float wallH = config.wallHeight + kFloorThickness;
    tray_ = {w, d, t, config.wallHeight};
    tableMesh_.upload(box({60, 0.5f, 40}));
    floorMesh_.upload(box({w, kFloorThickness / 2, d}));
    sideWallMesh_.upload(box({t / 2, wallH / 2, d + t}));
    endWallMesh_.upload(box({w, wallH / 2, t / 2}));

    const glm::vec3 felt(0.035f, 0.20f, 0.09f), wood(0.30f, 0.14f, 0.055f), table(0.12f, 0.06f, 0.03f);
    const float wallY = config.wallHeight - wallH / 2;
    trayObjects_ = {
        {&tableMesh_, translate({0, -kFloorThickness - 0.5f, 0}), table, kWood, 0.15f, 16, {0.8f, 12.0f}, 0.5f},
        {&floorMesh_, translate({0, -kFloorThickness / 2, 0}), felt, kFelt, 0.0f, 1},
        {&sideWallMesh_, translate({-(w + t / 2), wallY, 0}), wood, kWood, 0.25f, 24, {6.0f, 1.2f}, 0.45f},
        {&sideWallMesh_, translate({w + t / 2, wallY, 0}), wood, kWood, 0.25f, 24, {6.0f, 1.2f}, 0.45f},
        {&endWallMesh_, translate({0, wallY, -(d + t / 2)}), wood, kWood, 0.25f, 24, {1.2f, 6.0f}, 0.45f},
        {&endWallMesh_, translate({0, wallY, d + t / 2}), wood, kWood, 0.25f, 24, {1.2f, 6.0f}, 0.45f},
    };
    // The table and the felt lie under everything else, so they can't
    // shadow anything visible; only the walls (and the dice) cast.
    shadowCasters_.clear();
    for (std::size_t i = 2; i < trayObjects_.size(); ++i) shadowCasters_.push_back(&trayObjects_[i]);

    // Key light, pointing from the surface toward the lamp.
    towardLight_ = glm::normalize(glm::vec3(-0.35f, 1.0f, 0.45f));
    const float outerW = w + t, outerD = d + t, m = kShadowTableMargin;
    lightFrustum_ = fitLightFrustum(towardLight_, {{-(outerW + m), -kFloorThickness, -(outerD + m)},
                                                   {outerW + m, config.wallHeight, outerD + m}},
                                    {{-outerW, -kFloorThickness, -outerD}, {outerW, config.ceilingHeight, outerD}});
    // One shadow-map texel in world units, from the orthographic scale.
    const float texelWorld = 2.0f / (std::min(lightFrustum_.projection[0][0], lightFrustum_.projection[1][1]) *
                                     static_cast<float>(kShadowMapSize));
    shadowNormalOffset_ = 1.5f * texelWorld;

    depthProgram_ = buildProgram(kDepthVertexShader, kDepthFragmentShader, error);
    if (depthProgram_) {
        du_.model = glGetUniformLocation(depthProgram_, "uModel");
        du_.lightViewProj = glGetUniformLocation(depthProgram_, "uLightViewProj");
        if (!shadowMap_.create(kShadowMapSize, error)) {
            glDeleteProgram(depthProgram_);
            depthProgram_ = 0;
        }
    }
    return true;
}

void SceneRenderer::shutdown() {
    for (GlMesh& m : dieMeshes_) m.destroy();
    tableMesh_.destroy();
    floorMesh_.destroy();
    sideWallMesh_.destroy();
    endWallMesh_.destroy();
    shadowMap_.destroy();
    if (previewFbo_) glDeleteFramebuffers(1, &previewFbo_);
    if (previewColor_) glDeleteTextures(1, &previewColor_);
    if (previewDepth_) glDeleteRenderbuffers(1, &previewDepth_);
    previewFbo_ = previewColor_ = previewDepth_ = 0;
    previewSize_ = 0;
    if (atlas_) glDeleteTextures(1, &atlas_);
    if (program_) glDeleteProgram(program_);
    if (depthProgram_) glDeleteProgram(depthProgram_);
    atlas_ = program_ = depthProgram_ = 0;
}

void SceneRenderer::drawObject(const Object& o) {
    glUniformMatrix4fv(u_.model, 1, GL_FALSE, glm::value_ptr(o.model));
    glUniform3fv(u_.baseColor, 1, glm::value_ptr(o.color));
    glUniform1i(u_.material, o.material);
    glUniform2fv(u_.grainScale, 1, glm::value_ptr(o.grainScale));
    glUniform1f(u_.grain, o.grain);
    glUniform1f(u_.specular, o.specular);
    glUniform1f(u_.shininess, o.shininess);
    o.mesh->draw();
}

void SceneRenderer::ensureLabels(const std::vector<DieDrawable>& dice) {
    bool missing = !atlas_;
    for (const DieDrawable& die : dice)
        for (const std::string& t : die.labels) missing = missing || (!t.empty() && !atlasCells_.count(t));
    if (!missing) return;
    // Rebuild from the texts in use now (at most 6 dice x 20 faces fit).
    atlasCells_.clear();
    std::vector<std::string> texts;
    for (const DieDrawable& die : dice)
        for (const std::string& t : die.labels)
            if (!t.empty() && !atlasCells_.count(t) && static_cast<int>(texts.size()) < kLabelAtlasCells) {
                atlasCells_[t] = static_cast<int>(texts.size());
                texts.push_back(t);
            }
    if (atlas_) glDeleteTextures(1, &atlas_);
    atlas_ = uploadR8Texture(makeLabelAtlas(kAtlasCellSize, ttf_, texts));
}

std::size_t SceneRenderer::shapeIndex(ShapeId shape) {
    for (std::size_t i = 0; i < kAllShapes.size(); ++i)
        if (kAllShapes[i] == shape) return i;
    return 1; // the d6
}

void SceneRenderer::renderShadowPass(const std::vector<glm::mat4>& dieModels, const std::vector<DieDrawable>& dice) {
    shadowMap_.beginPass();
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    // Store the faces turned away from the light: lit surfaces then compare
    // against geometry behind them and can't shadow themselves (acne).
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    glUseProgram(depthProgram_);
    glUniformMatrix4fv(du_.lightViewProj, 1, GL_FALSE, glm::value_ptr(lightFrustum_.viewProjection()));
    for (const Object* o : shadowCasters_) {
        glUniformMatrix4fv(du_.model, 1, GL_FALSE, glm::value_ptr(o->model));
        o->mesh->draw();
    }
    for (std::size_t i = 0; i < dieModels.size(); ++i) {
        glUniformMatrix4fv(du_.model, 1, GL_FALSE, glm::value_ptr(dieModels[i]));
        dieMeshes_[shapeIndex(dice[i].shape)].draw();
    }
    glCullFace(GL_BACK);
}

void SceneRenderer::render(int width, int height, const std::vector<DieDrawable>& dice) {
    if (!program_ || width <= 0 || height <= 0) return;
    ensureLabels(dice);
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    camera_ = options.focusArea ? fitTrayCamera(options.focus, aspect, 62.0f) : fitTrayCamera(tray_, aspect);

    std::vector<glm::mat4> dieModels;
    for (const DieDrawable& die : dice) {
        const sim::Pose& p = die.pose;
        const glm::quat q(p.orientation.w, p.orientation.x, p.orientation.y, p.orientation.z);
        dieModels.push_back(translate({p.position.x, p.position.y, p.position.z}) * glm::mat4_cast(q));
    }

    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    const bool shadows = options.shadows && depthProgram_ && shadowMap_.texture();
    if (shadows) {
        GLint target = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target);
        renderShadowPass(dieModels, dice);
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(target));
    }

    glViewport(0, 0, width, height);
    glDepthMask(GL_TRUE);
    glClearColor(0.07f, 0.06f, 0.06f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);

    glUseProgram(program_);
    glUniformMatrix4fv(u_.viewProj, 1, GL_FALSE, glm::value_ptr(camera_.viewProjection()));
    glUniformMatrix4fv(u_.lightViewProj, 1, GL_FALSE, glm::value_ptr(lightFrustum_.viewProjection()));
    glUniform3fv(u_.eye, 1, glm::value_ptr(camera_.eye));
    glUniform3fv(u_.lightDir, 1, glm::value_ptr(towardLight_));
    glUniform3f(u_.lightColor, 1.0f, 0.95f, 0.88f);
    glUniform3f(u_.skyColor, 0.30f, 0.32f, 0.38f);
    glUniform3f(u_.groundColor, 0.10f, 0.08f, 0.06f);
    glUniform3f(u_.labelColor, 0.92f, 0.92f, 0.88f);
    glUniform2f(u_.viewport, static_cast<float>(width), static_cast<float>(height));
    glUniform3f(u_.trayInner, tray_.halfWidth, tray_.wallHeight, tray_.halfDepth);
    glUniform1i(u_.useShadows, shadows ? 1 : 0);
    glUniform1f(u_.shadowTexel, 1.0f / static_cast<float>(kShadowMapSize));
    glUniform1f(u_.shadowNormalOffset, shadowNormalOffset_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, shadowMap_.texture());
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas_);

    glm::vec4 occluders[kMaxOccluders] = {};
    if (options.contactShadows) {
        for (std::size_t i = 0; i < dice.size() && i < kMaxOccluders; ++i) {
            const sim::Vec3f& c = dice[i].pose.position;
            occluders[i] = {c.x, c.y, c.z, occluderRadius_[shapeIndex(dice[i].shape)]};
        }
    }

    glUniform4fv(u_.occluders, kMaxOccluders, glm::value_ptr(occluders[0]));
    glUniform1i(u_.creaseAo, options.contactShadows ? 1 : 0);
    glUniform1i(u_.useLabels, 0);
    for (const Object& o : trayObjects_) drawObject(o);

    glUniform2f(u_.atlasGrid, static_cast<float>(kLabelAtlasColumns), static_cast<float>(kLabelAtlasRows));
    glUniform1i(u_.useLabels, 1);
    glUniform1i(u_.creaseAo, 0);
    for (std::size_t i = 0; i < dice.size(); ++i) {
        // A die doesn't occlude itself.
        glm::vec4 others[kMaxOccluders];
        std::copy(occluders, occluders + kMaxOccluders, others);
        if (i < kMaxOccluders) others[i].w = 0;
        glUniform4fv(u_.occluders, kMaxOccluders, glm::value_ptr(others[0]));
        const std::size_t shape = shapeIndex(dice[i].shape);
        GLint cells[20];
        for (std::size_t slot = 0; slot < 20; ++slot) {
            const auto it = slot < dice[i].labels.size() ? atlasCells_.find(dice[i].labels[slot]) : atlasCells_.end();
            cells[slot] = it == atlasCells_.end() ? -1 : it->second;
        }
        glUniform1iv(u_.faceLabel, 20, cells);
        glUniform1f(u_.labelStrength, dice[i].labelStrength);
        glUniform1f(u_.labelBlur, dice[i].labelBlur);
        drawObject({&dieMeshes_[shape], dieModels[i], dice[i].color, kPlastic, 0.55f, 80});
    }

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
}

GLuint SceneRenderer::renderDiePreview(const DieDrawable& die, int size) {
    if (!program_ || size <= 0) return 0;
    const int pixels = 2 * size;
    GLint previousFbo = 0, previousViewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
    glGetIntegerv(GL_VIEWPORT, previousViewport);

    if (pixels != previewSize_) {
        if (!previewFbo_) glGenFramebuffers(1, &previewFbo_);
        if (!previewColor_) glGenTextures(1, &previewColor_);
        if (!previewDepth_) glGenRenderbuffers(1, &previewDepth_);
        glBindTexture(GL_TEXTURE_2D, previewColor_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pixels, pixels, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindRenderbuffer(GL_RENDERBUFFER, previewDepth_);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, pixels, pixels);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, previewFbo_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, previewColor_, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, previewDepth_);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
            return 0;
        }
        previewSize_ = pixels;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, previewFbo_);
    glViewport(0, 0, pixels, pixels);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);

    // Framed so the die's farthest corner fits with a margin.
    const sim::ShapeGeometry& g = sim::shapeGeometry(die.shape);
    float radius = 0;
    for (const sim::Vec3f& v : g.vertices) radius = std::max(radius, std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z));
    radius *= dieEdge_;
    const float fov = glm::radians(30.0f);
    const float distance = 1.15f * radius / std::sin(fov / 2);
    const glm::vec3 eye(0, 0, distance);
    const glm::mat4 viewProj = glm::perspective(fov, 1.0f, 0.1f * distance, 4 * distance) *
                               glm::lookAt(eye, glm::vec3(0), glm::vec3(0, 1, 0));

    glUseProgram(program_);
    glUniformMatrix4fv(u_.viewProj, 1, GL_FALSE, glm::value_ptr(viewProj));
    glUniformMatrix4fv(u_.lightViewProj, 1, GL_FALSE, glm::value_ptr(glm::mat4(1)));
    glUniform3fv(u_.eye, 1, glm::value_ptr(eye));
    glUniform3f(u_.lightDir, -0.4f, 0.8f, 0.7f); // upper left, in front: fixed as the die turns
    glUniform3f(u_.lightColor, 1.0f, 0.95f, 0.88f);
    glUniform3f(u_.skyColor, 0.30f, 0.32f, 0.38f);
    glUniform3f(u_.groundColor, 0.10f, 0.08f, 0.06f);
    glUniform3f(u_.labelColor, 0.92f, 0.92f, 0.88f);
    glUniform2f(u_.viewport, static_cast<float>(pixels), static_cast<float>(pixels));
    glUniform1i(u_.useShadows, 0);
    glUniform1f(u_.shadowNormalOffset, 0);
    const glm::vec4 noOccluders[kMaxOccluders] = {};
    glUniform4fv(u_.occluders, kMaxOccluders, glm::value_ptr(noOccluders[0]));
    glUniform1i(u_.creaseAo, 0);
    glUniform2f(u_.atlasGrid, static_cast<float>(kLabelAtlasColumns), static_cast<float>(kLabelAtlasRows));
    glUniform1i(u_.useLabels, 1);
    glUniform1f(u_.labelStrength, 1.0f);
    glUniform1f(u_.labelBlur, 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas_);
    GLint cells[20];
    for (std::size_t slot = 0; slot < 20; ++slot) {
        const auto it = slot < die.labels.size() ? atlasCells_.find(die.labels[slot]) : atlasCells_.end();
        cells[slot] = it == atlasCells_.end() ? -1 : it->second;
    }
    glUniform1iv(u_.faceLabel, 20, cells);
    const sim::Quatf& o = die.pose.orientation;
    drawObject({&dieMeshes_[shapeIndex(die.shape)], glm::mat4_cast(glm::quat(o.w, o.x, o.y, o.z)), die.color, kPlastic,
                0.55f, 80});

    glBindTexture(GL_TEXTURE_2D, previewColor_);
    glGenerateMipmap(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
    glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
    return previewColor_;
}

} // namespace dice::gfx
