#include "dice/gfx/renderer.h"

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

out vec3 vWorldPos;
out vec3 vNormal;
out vec2 vUV;
flat out int vFace;

void main() {
    vec4 world = uModel * vec4(aPos, 1.0);
    vWorldPos = world.xyz;
    vNormal = mat3(uModel) * aNormal; // models are rigid transforms
    vUV = aUV;
    vFace = int(aFace + 0.5);
    gl_Position = uViewProj * world;
}
)glsl";

const char* kFragmentShader = R"glsl(
in vec3 vWorldPos;
in vec3 vNormal;
in vec2 vUV;
flat in int vFace;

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
uniform float uGrain;
uniform vec2 uGrainScale;

out vec4 fragColor;

float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x),
               mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

void main() {
    vec3 n = normalize(vNormal);
    vec3 albedo = uBaseColor;
    float pip = 0.0;
    if (uUseLabels != 0) {
        int cell = uFaceLabel[vFace];
        vec2 origin = vec2(float(cell - (cell / 3) * 3), float(cell / 3));
        pip = texture(uAtlas, (origin + clamp(vUV, 0.0, 1.0)) / vec2(3.0, 2.0)).r;
        // Darken the rim of each pip so it reads as engraved.
        float rim = 4.0 * pip * (1.0 - pip);
        albedo = mix(albedo, uPipColor, pip) * (1.0 - 0.6 * rim);
    }
    if (uGrain > 0.0) {
        vec2 p = vUV * uGrainScale;
        float g = 0.6 * valueNoise(p) + 0.4 * valueNoise(p * 4.3);
        albedo *= 1.0 + uGrain * (g - 0.5);
    }

    vec3 l = normalize(uLightDir);
    vec3 v = normalize(uEye - vWorldPos);
    vec3 h = normalize(l + v);
    float ndl = max(dot(n, l), 0.0);
    vec3 ambient = mix(uGroundColor, uSkyColor, 0.5 + 0.5 * n.y) * albedo;
    vec3 diffuse = albedo * uLightColor * ndl;
    float spec = ndl > 0.0 ? pow(max(dot(n, h), 0.0), uShininess) * uSpecular : 0.0;
    vec3 color = ambient + diffuse + uLightColor * spec * (1.0 - 0.7 * pip);

    fragColor = vec4(pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
}
)glsl";

constexpr float kWallThickness = 0.6f;
constexpr float kFloorThickness = 0.3f;
constexpr int kAtlasCellSize = 128;

glm::mat4 translate(const glm::vec3& t) { return glm::translate(glm::mat4(1), t); }

} // namespace

bool SceneRenderer::init(const sim::RollConfig& config, std::string& error) {
    program_ = buildProgram(kVertexShader, kFragmentShader, error);
    if (!program_) return false;
    auto loc = [&](const char* name) { return glGetUniformLocation(program_, name); };
    u_.model = loc("uModel");
    u_.viewProj = loc("uViewProj");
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
    u_.grain = loc("uGrain");
    u_.grainScale = loc("uGrainScale");

    atlas_ = uploadR8Texture(makeD6PipAtlas(kAtlasCellSize));
    dieMesh_.upload(roundedCube(config.dieEdge, config.dieCornerRadius, 6));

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
        {&tableMesh_, translate({0, -kFloorThickness - 0.5f, 0}), table, {0.8f, 12.0f}, 0.5f, 0.15f, 16},
        {&floorMesh_, translate({0, -kFloorThickness / 2, 0}), felt, {30.0f, 30.0f}, 0.25f, 0.0f, 1},
        {&sideWallMesh_, translate({-(w + t / 2), wallY, 0}), wood, {6.0f, 1.2f}, 0.45f, 0.25f, 24},
        {&sideWallMesh_, translate({w + t / 2, wallY, 0}), wood, {6.0f, 1.2f}, 0.45f, 0.25f, 24},
        {&endWallMesh_, translate({0, wallY, -(d + t / 2)}), wood, {1.2f, 6.0f}, 0.45f, 0.25f, 24},
        {&endWallMesh_, translate({0, wallY, d + t / 2}), wood, {1.2f, 6.0f}, 0.45f, 0.25f, 24},
    };
    return true;
}

void SceneRenderer::shutdown() {
    dieMesh_.destroy();
    tableMesh_.destroy();
    floorMesh_.destroy();
    sideWallMesh_.destroy();
    endWallMesh_.destroy();
    if (atlas_) glDeleteTextures(1, &atlas_);
    if (program_) glDeleteProgram(program_);
    atlas_ = program_ = 0;
}

void SceneRenderer::drawObject(const Object& o) {
    glUniformMatrix4fv(u_.model, 1, GL_FALSE, glm::value_ptr(o.model));
    glUniform3fv(u_.baseColor, 1, glm::value_ptr(o.color));
    glUniform1f(u_.grain, o.grain);
    glUniform2fv(u_.grainScale, 1, glm::value_ptr(o.grainScale));
    glUniform1f(u_.specular, o.specular);
    glUniform1f(u_.shininess, o.shininess);
    o.mesh->draw();
}

void SceneRenderer::render(int width, int height, const std::vector<DieDrawable>& dice) {
    if (!program_ || width <= 0 || height <= 0) return;
    camera_ = fitTrayCamera(tray_, static_cast<float>(width) / static_cast<float>(height));

    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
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
    glUniform3fv(u_.eye, 1, glm::value_ptr(camera_.eye));
    glUniform3f(u_.lightDir, -0.35f, 1.0f, 0.45f);
    glUniform3f(u_.lightColor, 1.0f, 0.95f, 0.88f);
    glUniform3f(u_.skyColor, 0.30f, 0.32f, 0.38f);
    glUniform3f(u_.groundColor, 0.10f, 0.08f, 0.06f);
    glUniform3f(u_.pipColor, 0.92f, 0.92f, 0.88f);

    glUniform1i(u_.useLabels, 0);
    for (const Object& o : trayObjects_) drawObject(o);

    // Mesh face f shows its base label; the label rotation in each die's
    // pose decides which of those faces ends up on top.
    GLint cells[sim::kD6FaceCount];
    for (int f = 0; f < sim::kD6FaceCount; ++f) cells[f] = sim::d6BaseLabel(f) - 1;
    glUniform1iv(u_.faceLabel, sim::kD6FaceCount, cells);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas_);
    glUniform1i(u_.atlas, 0);
    glUniform1i(u_.useLabels, 1);
    for (const DieDrawable& die : dice) {
        const sim::Pose& p = die.pose;
        const glm::quat q(p.orientation.w, p.orientation.x, p.orientation.y, p.orientation.z);
        const glm::mat4 model = translate({p.position.x, p.position.y, p.position.z}) * glm::mat4_cast(q);
        drawObject({&dieMesh_, model, die.color, {0, 0}, 0.0f, 0.55f, 80});
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    glBindVertexArray(0);
    glUseProgram(0);
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
}

} // namespace dice::gfx
