// dice_game: GUI entry point. Renders the dice tray in 3D behind an ImGui HUD.
// For now the HUD drives a debug roll: sample two values, pre-simulate the
// throw with Jolt, and play it back with the faces relabeled so the dice land
// showing the sampled values. The full match flow comes later.

#include <chrono>
#include <stdexcept>
#include <string>
#include <vector>

#include "hello_imgui/hello_imgui.h"
#include "imgui.h"

#include "dice/core/die.h"
#include "dice/core/rng.h"
#include "dice/core/value.h"
#include "dice/gfx/gl.h"
#include "dice/gfx/renderer.h"
#include "dice/sim/d6_labels.h"
#include "dice/sim/playback.h"
#include "dice/sim/roll_sim.h"

namespace {

using namespace dice;

// Pip count to show for a value rolled on a standard D6.
int d6Pips(const Value& v) {
    const auto* iv = dynamic_cast<const IntValue*>(&v);
    if (!iv || iv->get() < 1 || iv->get() > 6) throw std::runtime_error("D6 value must be an integer 1..6");
    return static_cast<int>(iv->get());
}

glm::vec3 toLinear(const Rgb& c) { return {c.r * c.r, c.g * c.g, c.b * c.b}; }

struct AppState {
    std::string glVersion, renderer, rendererError;
    int depthBits = -1, samples = -1;

    std::vector<DieSpec> dice{standardD6("red", {0.80f, 0.12f, 0.10f}), standardD6("blue", {0.15f, 0.30f, 0.85f})};
    sim::RollConfig rollConfig;
    sim::RollSimulator simulator{rollConfig};
    gfx::SceneRenderer scene;

    Rng rng{20261226};
    uint64_t throwSeed = 0;
    std::vector<ValuePtr> values;
    sim::RollPlayback playback;
    float playbackSpeed = 0.65f;
    double simMilliseconds = 0;
};

void roll(AppState& s) {
    s.throwSeed = s.rng.next();
    s.values.clear();
    std::vector<int> pips;
    std::vector<ShapeId> shapes;
    for (const DieSpec& d : s.dice) {
        s.values.push_back(d.distribution->sample(s.rng));
        pips.push_back(d6Pips(*s.values.back()));
        shapes.push_back(d.shape);
    }
    const auto start = std::chrono::steady_clock::now();
    sim::RollResult result = s.simulator.simulate(s.throwSeed, shapes);
    s.simMilliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    auto labels = sim::d6LabelRotations(result, pips, s.throwSeed);
    s.playback = sim::RollPlayback(std::move(result), std::move(labels));
}

std::vector<gfx::DieDrawable> drawables(const AppState& s) {
    std::vector<gfx::DieDrawable> out;
    for (std::size_t i = 0; i < s.dice.size(); ++i) {
        sim::Pose pose;
        if (s.playback.empty()) {
            // Before the first roll: dice wait near the player's edge.
            const float x = (static_cast<float>(i) - 0.5f) * 2.4f;
            pose.position = {x, s.rollConfig.dieEdge / 2, s.rollConfig.trayHalfDepth - 1.5f};
        } else {
            pose = s.playback.visualPose(i);
        }
        out.push_back({pose, toLinear(s.dice[i].color)});
    }
    return out;
}

void drawBackground(AppState& s) {
    const ImGuiIO& io = ImGui::GetIO();
    s.playback.advance(io.DeltaTime * s.playbackSpeed);
    const int w = static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x);
    const int h = static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y);
    s.scene.render(w, h, drawables(s));
}

void showHud(AppState& s) {
    ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
    ImGui::Begin("Dice", nullptr, ImGuiWindowFlags_AlwaysAutoResize);

    if (!s.rendererError.empty()) {
        ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "Renderer error:");
        ImGui::TextWrapped("%s", s.rendererError.c_str());
        ImGui::Separator();
    }

    if (ImGui::Button("Roll", ImVec2(120, 0))) roll(s);
    ImGui::SameLine();
    ImGui::BeginDisabled(s.playback.empty());
    if (ImGui::Button("Replay")) s.playback.restart();
    ImGui::EndDisabled();

    if (!s.playback.empty()) {
        if (s.playback.finished()) {
            for (std::size_t i = 0; i < s.dice.size(); ++i) {
                if (i) ImGui::SameLine();
                ImGui::Text("%s: %s", s.dice[i].name.c_str(), s.values[i]->displayScore().text.c_str());
            }
        } else {
            ImGui::TextUnformatted("rolling...");
        }
    }

    ImGui::Separator();
    ImGui::SliderFloat("playback speed", &s.playbackSpeed, 0.05f, 2.0f, "%.2fx");
    if (ImGui::SliderFloat("gravity", &s.rollConfig.gravity, 50.0f, 800.0f, "%.0f"))
        s.simulator = sim::RollSimulator(s.rollConfig);
    if (!s.playback.empty()) {
        const auto& r = s.playback.roll();
        ImGui::Text("throw %016llx: %zu frames, %.2fs, %zu hops, sim %.1f ms",
                    static_cast<unsigned long long>(s.throwSeed), r.trajectory.frameCount(), r.trajectory.duration(),
                    r.hops.size(), s.simMilliseconds);
    }

    ImGui::BeginDisabled(!s.scene.hasShadowMap());
    ImGui::Checkbox("shadows", &s.scene.options.shadows);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("contact shadows", &s.scene.options.contactShadows);

    if (ImGui::CollapsingHeader("Graphics info")) {
        ImGui::Text("GL: %s", s.glVersion.c_str());
        ImGui::Text("Renderer: %s", s.renderer.c_str());
        ImGui::Text("Depth bits: %d, MSAA samples: %d", s.depthBits, s.samples);
        ImGui::Text("Shadow map: %s", s.scene.hasShadowMap() ? "yes" : "unavailable");
        ImGui::Text("%.1f FPS", ImGui::GetIO().Framerate);
    }
    ImGui::End();
}

std::string glString(GLenum name) {
    const auto* str = reinterpret_cast<const char*>(glGetString(name));
    return str ? str : "?";
}

} // namespace

int main(int, char**) {
    AppState state;

    HelloImGui::RunnerParams params;
    params.appWindowParams.windowTitle = "Dice";
    params.appWindowParams.windowGeometry.size = {1280, 800};
    params.imGuiWindowParams.defaultImGuiWindowType = HelloImGui::DefaultImGuiWindowType::NoDefaultWindow;
    params.fpsIdling.enableIdling = false; // the scene animates continuously

    params.callbacks.PostInit = [&state] {
        state.glVersion = glString(GL_VERSION);
        state.renderer = glString(GL_RENDERER);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_DEPTH, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE,
                                              &state.depthBits);
        glGetIntegerv(GL_SAMPLES, &state.samples);
        state.scene.init(state.rollConfig, state.rendererError);
    };
    params.callbacks.BeforeExit = [&state] { state.scene.shutdown(); };
    params.callbacks.CustomBackground = [&state] { drawBackground(state); };
    params.callbacks.ShowGui = [&state] { showHud(state); };

    HelloImGui::Run(params);
    return 0;
}
