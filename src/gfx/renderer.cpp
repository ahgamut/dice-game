#include "dice/gfx/renderer.h"

#include <algorithm>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "dice/gfx/pip_atlas.h"
#include "dice/sim/d6_labels.h"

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
    vFace = int(aFace + 0.5);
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

const int kMaxOccluders = 4;
const int kPlastic = 0;
const int kFelt = 1;
const int kWood = 2;

uniform vec3 uEye;
uniform vec3 uBaseColor;
uniform vec3 uPipColor;
uniform int uUseLabels;
uniform int uFaceLabel[6];
uniform sampler2D uAtlas;
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uSkyColor;
uniform vec3 uGroundColor;
uniform float uSpecular;
uniform float uShininess;
uniform int uMaterial;
uniform vec3 uGrainAxis;
uniform vec3 uGrainOrigin;
uniform int uUseShadows;
uniform sampler2DShadow uShadowMap;
uniform float uShadowTexel;
uniform vec4 uOccluders[kMaxOccluders]; // xyz: center, w: radius (0 = unused)
uniform int uCreaseAo;
uniform vec3 uTrayInner; // half width, wall height, half depth
uniform vec2 uViewport;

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

// Solid wood: growth rings are cylinders around the board's long axis,
// wobbled with noise; fine fibers run along the axis.
vec3 woodAlbedo(vec3 base, vec3 p) {
    vec3 q = p - uGrainOrigin;
    float along = dot(q, uGrainAxis);
    float r = length(q - along * uGrainAxis);
    float w = r * 3.2 + 1.3 * valueNoise(vec2(along * 0.3, r * 0.7)) + 0.25 * valueNoise(vec2(along * 1.7, r * 3.0));
    float ring = fract(w);
    float late = smoothstep(0.55, 0.85, ring) * (1.0 - smoothstep(0.9, 1.0, ring));
    float fiber = aaNoise(vec2(along * 1.4, r * 28.0));
    return base * mix(1.12, 0.62, late) * (0.88 + 0.24 * fiber);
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
    float pip = 0.0;
    if (uMaterial == kFelt) albedo = feltAlbedo(albedo, vWorldPos);
    else if (uMaterial == kWood) albedo = woodAlbedo(albedo, vWorldPos);
    if (uUseLabels != 0) {
        int cell = uFaceLabel[vFace];
        vec2 origin = vec2(float(cell - (cell / 3) * 3), float(cell / 3));
        pip = texture(uAtlas, (origin + clamp(vUV, 0.0, 1.0)) / vec2(3.0, 2.0)).r;
        // Darken the rim of each pip so it reads as engraved.
        float rim = 4.0 * pip * (1.0 - pip);
        albedo = mix(albedo, uPipColor, pip) * (1.0 - 0.6 * rim);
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
    vec3 color = ambient + diffuse + uLightColor * spec * lit * (1.0 - 0.7 * pip);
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
// Equal-volume sphere for a unit cube, used for contact darkening.
constexpr float kDieOccluderRadius = 0.62f;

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
    u_.pipColor = loc("uPipColor");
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
    u_.grainAxis = loc("uGrainAxis");
    u_.grainOrigin = loc("uGrainOrigin");
    u_.useShadows = loc("uUseShadows");
    u_.shadowMap = loc("uShadowMap");
    u_.shadowTexel = loc("uShadowTexel");
    u_.shadowNormalOffset = loc("uShadowNormalOffset");
    u_.occluders = loc("uOccluders");
    u_.creaseAo = loc("uCreaseAo");
    u_.trayInner = loc("uTrayInner");
    u_.viewport = loc("uViewport");

    // The atlas and the shadow map are different sampler types, so they
    // must never share a texture unit, even while one is unused.
    glUseProgram(program_);
    glUniform1i(u_.atlas, 0);
    glUniform1i(u_.shadowMap, 1);
    glUseProgram(0);

    atlas_ = uploadR8Texture(makeD6PipAtlas(kAtlasCellSize));
    dieMesh_.upload(roundedCube(config.dieEdge, config.dieCornerRadius, 6));
    dieEdge_ = config.dieEdge;

    const float w = config.trayHalfWidth, d = config.trayHalfDepth, t = kWallThickness;
    const float wallH = config.wallHeight + kFloorThickness;
    tray_ = {w, d, t, config.wallHeight};
    tableMesh_.upload(box({60, 0.5f, 40}));
    floorMesh_.upload(box({w, kFloorThickness / 2, d}));
    sideWallMesh_.upload(box({t / 2, wallH / 2, d + t}));
    endWallMesh_.upload(box({w, wallH / 2, t / 2}));

    // Each board's rings are centered on a virtual log below and outside
    // it, so the visible faces show nearly straight, flat-sawn grain.
    const glm::vec3 felt(0.035f, 0.20f, 0.09f), wood(0.30f, 0.14f, 0.055f), table(0.12f, 0.06f, 0.03f);
    const glm::vec3 x(1, 0, 0), z(0, 0, 1);
    const float wallY = config.wallHeight - wallH / 2;
    const float logDrop = 9.0f, logOut = 1.5f;
    trayObjects_ = {
        {&tableMesh_, translate({0, -kFloorThickness - 0.5f, 0}), table, kWood, 0.15f, 16, x, {3, -25, 11}},
        {&floorMesh_, translate({0, -kFloorThickness / 2, 0}), felt, kFelt, 0.0f, 1},
        {&sideWallMesh_, translate({-(w + t / 2), wallY, 0}), wood, kWood, 0.25f, 24, z, {-(w + logOut), -logDrop, 0}},
        {&sideWallMesh_, translate({w + t / 2, wallY, 0}), wood, kWood, 0.25f, 24, z, {w + logOut, -logDrop, 7}},
        {&endWallMesh_, translate({0, wallY, -(d + t / 2)}), wood, kWood, 0.25f, 24, x, {2, -logDrop, -(d + logOut)}},
        {&endWallMesh_, translate({0, wallY, d + t / 2}), wood, kWood, 0.25f, 24, x, {-4, -logDrop, d + logOut}},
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
    dieMesh_.destroy();
    tableMesh_.destroy();
    floorMesh_.destroy();
    sideWallMesh_.destroy();
    endWallMesh_.destroy();
    shadowMap_.destroy();
    if (atlas_) glDeleteTextures(1, &atlas_);
    if (program_) glDeleteProgram(program_);
    if (depthProgram_) glDeleteProgram(depthProgram_);
    atlas_ = program_ = depthProgram_ = 0;
}

void SceneRenderer::drawObject(const Object& o) {
    glUniformMatrix4fv(u_.model, 1, GL_FALSE, glm::value_ptr(o.model));
    glUniform3fv(u_.baseColor, 1, glm::value_ptr(o.color));
    glUniform1i(u_.material, o.material);
    glUniform3fv(u_.grainAxis, 1, glm::value_ptr(o.grainAxis));
    glUniform3fv(u_.grainOrigin, 1, glm::value_ptr(o.grainOrigin));
    glUniform1f(u_.specular, o.specular);
    glUniform1f(u_.shininess, o.shininess);
    o.mesh->draw();
}

void SceneRenderer::renderShadowPass(const std::vector<glm::mat4>& dieModels) {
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
    for (const glm::mat4& model : dieModels) {
        glUniformMatrix4fv(du_.model, 1, GL_FALSE, glm::value_ptr(model));
        dieMesh_.draw();
    }
    glCullFace(GL_BACK);
}

void SceneRenderer::render(int width, int height, const std::vector<DieDrawable>& dice) {
    if (!program_ || width <= 0 || height <= 0) return;
    camera_ = fitTrayCamera(tray_, static_cast<float>(width) / static_cast<float>(height));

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
        renderShadowPass(dieModels);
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
    glUniform3f(u_.pipColor, 0.92f, 0.92f, 0.88f);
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
            occluders[i] = {c.x, c.y, c.z, kDieOccluderRadius * dieEdge_};
        }
    }

    glUniform4fv(u_.occluders, kMaxOccluders, glm::value_ptr(occluders[0]));
    glUniform1i(u_.creaseAo, options.contactShadows ? 1 : 0);
    glUniform1i(u_.useLabels, 0);
    for (const Object& o : trayObjects_) drawObject(o);

    // Mesh face f shows its base label; the label rotation in each die's
    // pose decides which of those faces ends up on top.
    GLint cells[sim::kD6FaceCount];
    for (int f = 0; f < sim::kD6FaceCount; ++f) cells[f] = sim::d6BaseLabel(f) - 1;
    glUniform1iv(u_.faceLabel, sim::kD6FaceCount, cells);
    glUniform1i(u_.useLabels, 1);
    glUniform1i(u_.creaseAo, 0);
    for (std::size_t i = 0; i < dice.size(); ++i) {
        // A die doesn't occlude itself.
        glm::vec4 others[kMaxOccluders];
        std::copy(occluders, occluders + kMaxOccluders, others);
        if (i < kMaxOccluders) others[i].w = 0;
        glUniform4fv(u_.occluders, kMaxOccluders, glm::value_ptr(others[0]));
        drawObject({&dieMesh_, dieModels[i], dice[i].color, kPlastic, 0.55f, 80});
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

} // namespace dice::gfx
