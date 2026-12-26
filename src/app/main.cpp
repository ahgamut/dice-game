// dice_game: GUI entry point. For now this is the hello_imgui skeleton: the 3D
// scene area is cleared to the table color and a small HUD window shows GL info
// and a sample roll from dice_core.

#include <string>

#include "hello_imgui/hello_imgui.h"
#include "hello_imgui/hello_imgui_include_opengl.h"
#include "imgui.h"

#include "dice/core/die.h"
#include "dice/core/rng.h"

namespace {

struct AppState {
    std::string glVersion;
    std::string glslVersion;
    std::string renderer;
    dice::Rng rng{20261226};
    dice::DieSpec dice[2] = {dice::standardD6("red", {0.80f, 0.10f, 0.10f}),
                             dice::standardD6("blue", {0.10f, 0.25f, 0.85f})};
    std::string lastRoll = "-";
};

const char* glString(GLenum name) {
    const auto* s = reinterpret_cast<const char*>(glGetString(name));
    return s ? s : "?";
}

void drawBackground() {
    const ImGuiIO& io = ImGui::GetIO();
    const int w = static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x);
    const int h = static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y);
    glViewport(0, 0, w, h);
    glClearColor(0.05f, 0.28f, 0.16f, 1.0f); // felt green
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void showHud(AppState& s) {
    ImGui::SetNextWindowPos(ImVec2(12, 12), ImGuiCond_FirstUseEver);
    ImGui::Begin("Dice", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::TextUnformatted("GUI skeleton");
    ImGui::Separator();
    ImGui::Text("GL:       %s", s.glVersion.c_str());
    ImGui::Text("GLSL:     %s", s.glslVersion.c_str());
    ImGui::Text("Renderer: %s", s.renderer.c_str());
    ImGui::Text("%.1f FPS", ImGui::GetIO().Framerate);
    ImGui::Separator();
    if (ImGui::Button("Sample roll")) {
        s.lastRoll = "";
        for (const auto& d : s.dice) {
            if (!s.lastRoll.empty()) s.lastRoll += "  ";
            s.lastRoll += d.name + "=" + d.distribution->sample(s.rng)->displayScore().text;
        }
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(s.lastRoll.c_str());
    ImGui::End();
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
        state.glslVersion = glString(GL_SHADING_LANGUAGE_VERSION);
        state.renderer = glString(GL_RENDERER);
    };
    params.callbacks.CustomBackground = drawBackground;
    params.callbacks.ShowGui = [&state] { showHud(state); };

    HelloImGui::Run(params);
    return 0;
}
