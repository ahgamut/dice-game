// dice_game: GUI entry point. The 3D tray renders behind an ImGui HUD; the
// match itself (rules, bot, roll animation, reveal) runs in app::GameFlow.
// You are player 0 and play against a bot.

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "hello_imgui/hello_imgui.h"
#include "imgui.h"

#include "dice/app/game_flow.h"
#include "dice/core/bot.h"
#include "dice/core/rng.h"
#include "dice/core/value.h"
#include "dice/gfx/gl.h"
#include "dice/gfx/renderer.h"
#include "dice/sim/roll_sim.h"

namespace {

using namespace dice;
using app::GameFlow;
using app::kBotPlayer;
using app::kHuman;
using Stage = GameFlow::Stage;

constexpr ImVec4 kYouColor{0.95f, 0.75f, 0.25f, 1.0f};
constexpr ImVec4 kBotColor{0.62f, 0.68f, 0.80f, 1.0f};

glm::vec3 toLinear(const Rgb& c) { return {c.r * c.r, c.g * c.g, c.b * c.b}; }
ImVec4 toImColor(const Rgb& c, float alpha = 1.0f) { return {c.r, c.g, c.b, alpha}; }

struct AppState {
    std::string glVersion, renderer, rendererError;
    int depthBits = -1, samples = -1;

    gfx::SceneRenderer scene;
    GameFlow flow;

    // Settings for the next match (the running one keeps its own).
    app::GameSettings pending;
    bool randomSeed = true;

    bool showSettings = false;
    bool showTrajectories = false;
    bool gameOverShown = false; // the popup opened once for this match
    bool confirmNewMatch = false;
};

uint64_t freshSeed() {
    uint64_t state = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    return splitmix64(state);
}

void startMatch(AppState& s) {
    if (s.randomSeed) s.pending.seed = freshSeed();
    s.flow.newMatch(s.pending);
    s.gameOverShown = false;
}

const char* playerName(PlayerIndex p) { return p == kHuman ? "You" : "Bot"; }

// Scores are whole numbers for standard dice; show decimals only if needed.
std::string formatScore(double shown, double exact) {
    char buf[32];
    if (exact == std::floor(exact)) std::snprintf(buf, sizeof buf, "%.0f", std::floor(shown + 1e-9));
    else std::snprintf(buf, sizeof buf, "%.2f", shown);
    return buf;
}

std::string valueText(const ValuePtr& v) { return v ? v->displayScore().text : "?"; }

// --- 3D <-> screen -------------------------------------------------------------

// Projects a world point to ImGui display coordinates. False if behind the camera.
bool toScreen(const gfx::Camera& camera, const sim::Vec3f& p, ImVec2& out) {
    const glm::vec4 clip = camera.viewProjection() * glm::vec4(p.x, p.y, p.z, 1.0f);
    if (clip.w <= 0) return false;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    out = {(clip.x / clip.w * 0.5f + 0.5f) * size.x, (0.5f - clip.y / clip.w * 0.5f) * size.y};
    return true;
}

float distance(const ImVec2& a, const ImVec2& b) { return std::hypot(a.x - b.x, a.y - b.y); }

// Die under the mouse (screen-space disc around each die), or -1.
DieIndex dieUnderMouse(const AppState& s) {
    const std::vector<sim::Pose> poses = s.flow.dicePoses();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float edge = s.flow.rollConfig().dieEdge;
    for (DieIndex d = 0; d < kNumDice; ++d) {
        const sim::Vec3f c = poses[d].position;
        ImVec2 center, side;
        if (!toScreen(s.scene.camera(), c, center) || !toScreen(s.scene.camera(), {c.x + 0.75f * edge, c.y, c.z}, side))
            continue;
        if (distance(mouse, center) <= distance(center, side)) return d;
    }
    return -1;
}

// --- drawing helpers --------------------------------------------------------------

// Text in a rounded pill centered at `center`.
void drawPill(ImDrawList* dl, ImVec2 center, const char* text, float fontSize, ImU32 textColor, ImU32 fill) {
    const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text);
    const ImVec2 pad(fontSize * 0.45f, fontSize * 0.18f);
    const ImVec2 lo(center.x - size.x / 2 - pad.x, center.y - size.y / 2 - pad.y);
    const ImVec2 hi(center.x + size.x / 2 + pad.x, center.y + size.y / 2 + pad.y);
    dl->AddRectFilled(lo, hi, fill, (hi.y - lo.y) / 2);
    dl->AddText(ImGui::GetFont(), fontSize, ImVec2(center.x - size.x / 2, center.y - size.y / 2), textColor, text);
}

float easeOutBack(float t) {
    t = std::min(std::max(t, 0.0f), 1.0f);
    const float c = 1.7f, u = t - 1;
    return 1 + (c + 1) * u * u * u + c * u * u;
}

// Owner tags and revealed values floating over the dice; hover ring while
// picking; optional trajectory overlay.
void drawSceneOverlay(AppState& s) {
    if (!s.flow.hasMatch()) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const gfx::Camera& cam = s.scene.camera();
    const Match& m = s.flow.match();
    const Stage stage = s.flow.stage();
    const std::vector<sim::Pose> poses = s.flow.dicePoses();
    const float base = ImGui::GetFontSize();
    const float edge = s.flow.rollConfig().dieEdge;

    if (s.showTrajectories && !s.flow.playback().empty()) {
        const sim::Trajectory& t = s.flow.playback().roll().trajectory;
        for (DieIndex d = 0; d < kNumDice; ++d) {
            const ImU32 col = ImGui::GetColorU32(toImColor(s.flow.settings().dice[d].color, 0.8f));
            ImVec2 prev, cur;
            bool hasPrev = false;
            for (std::size_t f = 0; f < t.frameCount(); f += 3) {
                const bool ok = toScreen(cam, t.at(f, d).position, cur);
                if (ok && hasPrev) dl->AddLine(prev, cur, col, 1.5f);
                prev = cur;
                hasPrev = ok;
            }
        }
        for (const sim::HopEvent& h : s.flow.playback().roll().hops) {
            ImVec2 p;
            if (toScreen(cam, t.at(h.frame, h.die).position, p)) dl->AddCircle(p, 6, IM_COL32(255, 255, 0, 255), 0, 2);
        }
        // Normal of the face pointing up, from each die's center.
        for (DieIndex d = 0; d < kNumDice; ++d) {
            const sim::Pose& pose = poses[d];
            const sim::Vec3f n = sim::rotate(pose.orientation, sim::d6FaceNormal(sim::d6TopFace(pose.orientation).face));
            ImVec2 a, b;
            const sim::Vec3f tip{pose.position.x + n.x * edge, pose.position.y + n.y * edge, pose.position.z + n.z * edge};
            if (toScreen(cam, pose.position, a) && toScreen(cam, tip, b)) dl->AddLine(a, b, IM_COL32(255, 255, 255, 220), 2);
        }
    }

    if (stage == Stage::HumanPick) {
        const DieIndex hover = ImGui::GetIO().WantCaptureMouse ? -1 : dieUnderMouse(s);
        for (DieIndex d = 0; d < kNumDice; ++d) {
            ImVec2 p;
            const sim::Vec3f above{poses[d].position.x, poses[d].position.y + 0.9f * edge, poses[d].position.z};
            if (!toScreen(cam, above, p)) continue;
            char text[64];
            std::snprintf(text, sizeof text, "%s  [%d]", m.die(d).name.c_str(), d + 1);
            drawPill(dl, p, text, base, IM_COL32_WHITE, ImGui::GetColorU32(toImColor(m.die(d).color, hover == d ? 0.95f : 0.6f)));
            if (hover == d) {
                ImVec2 c, side;
                toScreen(cam, poses[d].position, c);
                toScreen(cam, {poses[d].position.x + 0.85f * edge, poses[d].position.y, poses[d].position.z}, side);
                dl->AddCircle(c, distance(c, side), IM_COL32(255, 255, 255, 200), 0, 2.5f);
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            }
        }
        return;
    }

    // Who owns which die, once assigned (hidden while the dice tumble).
    const bool assigned = stage == Stage::ReadyToRoll || stage == Stage::Settling || s.flow.valuesRevealed();
    if (!assigned) return;
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) {
        const DieIndex d = m.dieOf(p);
        ImVec2 tag;
        const sim::Vec3f above{poses[d].position.x, poses[d].position.y + 0.9f * edge, poses[d].position.z};
        if (!toScreen(cam, above, tag)) continue;
        const ImVec4 who = p == kHuman ? kYouColor : kBotColor;
        drawPill(dl, tag, playerName(p), base, IM_COL32(20, 20, 20, 255), ImGui::GetColorU32(ImVec4(who.x, who.y, who.z, 0.9f)));
        if (s.flow.valuesRevealed()) {
            // The value pops up above the tag.
            const float pop = easeOutBack(s.flow.stageSeconds() / 0.35f);
            const std::string text = "+" + valueText(m.currentRoll().valueOfDie[d]);
            const float size = base * 2.0f * std::max(pop, 0.01f);
            drawPill(dl, ImVec2(tag.x, tag.y - base * 1.9f), text.c_str(), size, IM_COL32_WHITE,
                     ImGui::GetColorU32(toImColor(m.die(d).color, 0.85f)));
        }
    }
}

// --- HUD windows ------------------------------------------------------------------

void scoreRow(const AppState& s, PlayerIndex p) {
    const Match& m = s.flow.match();
    const bool assigned = m.phase() != Phase::TurnStart && m.phase() != Phase::AwaitingPick;
    const ImVec4 swatch = assigned ? toImColor(m.die(m.dieOf(p)).color) : ImVec4(0.3f, 0.3f, 0.3f, 1);
    ImGui::ColorButton(p == kHuman ? "##youdie" : "##botdie", swatch, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                       ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
    if (ImGui::IsItemHovered() && assigned) ImGui::SetTooltip("%s has %s this turn", playerName(p), m.die(m.dieOf(p)).name.c_str());
    ImGui::SameLine();
    if (p == kHuman) ImGui::TextColored(kYouColor, "You");
    else ImGui::TextColored(kBotColor, "Bot (%s)", s.flow.bot().name().c_str());
    ImGui::SameLine(ImGui::GetFontSize() * 8);
    const double shown = s.flow.displayedScore(p), target = m.config().targetScore;
    const std::string label = formatScore(shown, m.score(p)) + " / " + formatScore(target, target);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, p == kHuman ? kYouColor : kBotColor);
    ImGui::ProgressBar(static_cast<float>(std::min(shown / target, 1.0)), ImVec2(ImGui::GetFontSize() * 12, 0), label.c_str());
    ImGui::PopStyleColor();
}

void historyTable(const AppState& s) {
    const Match& m = s.flow.match();
    const auto& history = m.history();
    if (history.empty()) {
        ImGui::TextDisabled("No turns yet.");
        return;
    }
    const float height = std::min(8.0f, static_cast<float>(history.size()) + 1.5f) * ImGui::GetTextLineHeightWithSpacing();
    if (!ImGui::BeginTable("history", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit,
                           ImVec2(0, height)))
        return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Turn");
    ImGui::TableSetupColumn("First");
    ImGui::TableSetupColumn("You");
    ImGui::TableSetupColumn("Bot");
    ImGui::TableSetupColumn("Score");
    ImGui::TableHeadersRow();
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("%d", it->turn);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(playerName(it->firstPicker));
        for (PlayerIndex p = 0; p < kNumPlayers; ++p) {
            ImGui::TableNextColumn();
            const DieIndex d = it->dieOfPlayer[p];
            ImGui::TextColored(toImColor(m.die(d).color), "%s", m.die(d).name.c_str());
            ImGui::SameLine();
            ImGui::Text("%s", valueText(it->valueOfDie[d]).c_str());
        }
        ImGui::TableNextColumn();
        ImGui::Text("%s - %s", formatScore(it->scoresAfter[0], it->scoresAfter[0]).c_str(),
                    formatScore(it->scoresAfter[1], it->scoresAfter[1]).c_str());
    }
    ImGui::EndTable();
}

void showScoreboard(AppState& s) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 12, vp->WorkPos.y + 12), ImGuiCond_FirstUseEver);
    ImGui::Begin("Scoreboard", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar);
    const Match& m = s.flow.match();
    ImGui::Text("Turn %d", m.turn());
    ImGui::SameLine();
    ImGui::TextDisabled("first to %s", formatScore(m.config().targetScore, m.config().targetScore).c_str());
    ImGui::SameLine(ImGui::GetFontSize() * 17);
    if (ImGui::SmallButton(s.showSettings ? "Hide settings" : "Settings")) s.showSettings = !s.showSettings;
    ImGui::Separator();
    scoreRow(s, kHuman);
    scoreRow(s, kBotPlayer);
    if (ImGui::CollapsingHeader("History")) historyTable(s);
    if (!s.rendererError.empty()) {
        ImGui::Separator();
        ImGui::TextColored(ImVec4(1, 0.4f, 0.4f, 1), "Renderer error:");
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22);
        ImGui::TextUnformatted(s.rendererError.c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

// A button tinted with a die's color.
bool dieButton(const DieSpec& die, const char* label) {
    ImGui::PushStyleColor(ImGuiCol_Button, toImColor(die.color, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, toImColor(die.color, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, toImColor(die.color, 1.0f));
    const bool pressed = ImGui::Button(label, ImVec2(ImGui::GetFontSize() * 9, ImGui::GetFrameHeight() * 1.4f));
    ImGui::PopStyleColor(3);
    return pressed;
}

bool primaryButton(const char* label) {
    return ImGui::Button(label, ImVec2(ImGui::GetFontSize() * 12, ImGui::GetFrameHeight() * 1.4f));
}

void bigText(const char* text) {
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.5f);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

std::string thinkingDots(float seconds) { return std::string(static_cast<std::size_t>(seconds * 3) % 4, '.'); }

void showActionPanel(AppState& s) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y - 16), ImGuiCond_Always,
                            ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.8f);
    // A minimum width keeps the centered panel from jittering as its text changes.
    ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 30, 0), ImVec2(FLT_MAX, FLT_MAX));
    ImGui::Begin("Action", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    const Match& m = s.flow.match();
    const ImGuiIO& io = ImGui::GetIO();
    const bool keys = !io.WantCaptureKeyboard && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    const bool confirm = keys && (ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    char buf[160];

    switch (s.flow.stage()) {
    case Stage::BotThinking:
        bigText(("The bot picks first" + thinkingDots(s.flow.stageSeconds())).c_str());
        ImGui::TextDisabled("It takes a die and you get the other one.");
        break;
    case Stage::HumanPick: {
        bigText("You pick first: take a die");
        DieIndex chosen = -1;
        for (DieIndex d = 0; d < kNumDice; ++d) {
            if (d) ImGui::SameLine();
            std::snprintf(buf, sizeof buf, "Take %s  [%d]", m.die(d).name.c_str(), d + 1);
            if (dieButton(m.die(d), buf)) chosen = d;
        }
        ImGui::TextDisabled("Or click a die. The bot gets the other one.");
        if (keys && ImGui::IsKeyPressed(ImGuiKey_1, false)) chosen = 0;
        if (keys && ImGui::IsKeyPressed(ImGuiKey_2, false)) chosen = 1;
        if (!io.WantCaptureMouse && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const DieIndex d = dieUnderMouse(s);
            if (d >= 0) chosen = d;
        }
        if (chosen >= 0) s.flow.pick(chosen);
        break;
    }
    case Stage::ReadyToRoll: {
        const DieIndex mine = m.dieOf(kHuman), theirs = m.dieOf(kBotPlayer);
        if (m.firstPicker() == kBotPlayer)
            std::snprintf(buf, sizeof buf, "The bot took %s, so you get %s", m.die(theirs).name.c_str(), m.die(mine).name.c_str());
        else
            std::snprintf(buf, sizeof buf, "You took %s; the bot gets %s", m.die(mine).name.c_str(), m.die(theirs).name.c_str());
        bigText(buf);
        if (primaryButton("Roll  [Space]") || confirm) s.flow.roll();
        break;
    }
    case Stage::Lifting:
    case Stage::Rolling:
    case Stage::Settling:
        bigText("Rolling...");
        ImGui::TextDisabled("You have %s, the bot has %s.", m.die(m.dieOf(kHuman)).name.c_str(), m.die(m.dieOf(kBotPlayer)).name.c_str());
        break;
    case Stage::Revealed: {
        const RollRequest& r = m.currentRoll();
        std::snprintf(buf, sizeof buf, "You +%s, Bot +%s", valueText(r.valueOfDie[m.dieOf(kHuman)]).c_str(),
                      valueText(r.valueOfDie[m.dieOf(kBotPlayer)]).c_str());
        bigText(buf);
        const double target = m.config().targetScore;
        if (m.score(kHuman) >= target && m.score(kBotPlayer) >= target)
            ImGui::TextColored(kYouColor, "Both reached %s with equal totals, so play continues!",
                               formatScore(target, target).c_str());
        if (primaryButton("Next turn  [Space]") || confirm) s.flow.nextTurn();
        break;
    }
    case Stage::GameOver: {
        const bool youWon = m.winner() == kHuman;
        bigText(youWon ? "You win!" : "The bot wins");
        if (primaryButton("Play again  [Space]") || confirm) startMatch(s);
        break;
    }
    }
    ImGui::End();
}

void showGameOverPopup(AppState& s) {
    const Match& m = s.flow.match();
    // Open once the final scores have finished counting up.
    if (s.flow.stage() == Stage::GameOver && !s.gameOverShown &&
        s.flow.stageSeconds() > s.flow.timing.scoreCountSeconds + 0.4f) {
        ImGui::OpenPopup("Game over");
        s.gameOverShown = true;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y * 0.4f), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Game over", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    const bool youWon = m.winner() == kHuman;
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 2.2f);
    ImGui::TextColored(youWon ? kYouColor : kBotColor, youWon ? "You win!" : "The bot wins");
    ImGui::PopFont();
    ImGui::Text("Final score %s - %s after %d turns.", formatScore(m.score(kHuman), m.score(kHuman)).c_str(),
                formatScore(m.score(kBotPlayer), m.score(kBotPlayer)).c_str(), m.turn());
    ImGui::TextDisabled("Seed %016llX", static_cast<unsigned long long>(m.config().seed));
    ImGui::Spacing();
    if (ImGui::Button("Play again", ImVec2(ImGui::GetFontSize() * 8, 0))) {
        ImGui::CloseCurrentPopup();
        startMatch(s);
    }
    ImGui::SameLine();
    if (ImGui::Button("Look at the table", ImVec2(ImGui::GetFontSize() * 8, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

std::string glString(GLenum name) {
    const auto* str = reinterpret_cast<const char*>(glGetString(name));
    return str ? str : "?";
}

void showSettings(AppState& s) {
    if (!s.showSettings) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 12, vp->WorkPos.y + 12), ImGuiCond_FirstUseEver, ImVec2(1, 0));
    if (!ImGui::Begin("Settings", &s.showSettings, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    const float width = ImGui::GetFontSize() * 11;

    ImGui::SeparatorText("Next match");
    int target = static_cast<int>(s.pending.targetScore);
    ImGui::SetNextItemWidth(width);
    if (ImGui::SliderInt("target score", &target, 5, 100)) s.pending.targetScore = target;
    const std::vector<std::string> bots = botNames();
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("bot", s.pending.bot.c_str())) {
        for (const std::string& name : bots)
            if (ImGui::Selectable(name.c_str(), name == s.pending.bot)) s.pending.bot = name;
        ImGui::EndCombo();
    }
    ImGui::Checkbox("random seed", &s.randomSeed);
    ImGui::BeginDisabled(s.randomSeed);
    ImGui::SetNextItemWidth(width);
    ImGui::InputScalar("seed", ImGuiDataType_U64, &s.pending.seed, nullptr, nullptr, "%016llX",
                       ImGuiInputTextFlags_CharsHexadecimal);
    ImGui::EndDisabled();
    ImGui::TextDisabled("This match: seed %016llX", static_cast<unsigned long long>(s.flow.settings().seed));

    const bool inProgress = s.flow.stage() != Stage::GameOver && !s.flow.match().history().empty();
    if (!s.confirmNewMatch) {
        if (ImGui::Button("Start new match")) {
            if (inProgress) s.confirmNewMatch = true;
            else startMatch(s);
        }
    } else {
        ImGui::TextColored(kYouColor, "Abandon the current match?");
        if (ImGui::Button("Yes, start over")) {
            s.confirmNewMatch = false;
            startMatch(s);
        }
        ImGui::SameLine();
        if (ImGui::Button("Keep playing")) s.confirmNewMatch = false;
    }

    ImGui::SeparatorText("Pace");
    ImGui::SetNextItemWidth(width);
    ImGui::SliderFloat("roll speed", &s.flow.playbackSpeed, 0.2f, 2.0f, "%.2fx");
    ImGui::SetNextItemWidth(width);
    ImGui::SliderFloat("bot thinking", &s.flow.timing.botThinkSeconds, 0.0f, 3.0f, "%.1f s");

    ImGui::SeparatorText("Graphics");
    ImGui::BeginDisabled(!s.scene.hasShadowMap());
    ImGui::Checkbox("shadows", &s.scene.options.shadows);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::Checkbox("contact shadows", &s.scene.options.contactShadows);

    if (ImGui::CollapsingHeader("Debug")) {
        sim::RollConfig config = s.flow.rollConfig();
        ImGui::SetNextItemWidth(width);
        if (ImGui::SliderFloat("gravity", &config.gravity, 50.0f, 800.0f, "%.0f")) s.flow.setRollConfig(config);
        ImGui::TextDisabled("Changes the animation only, from the next roll.");
        ImGui::Checkbox("trajectories and up normals", &s.showTrajectories);
        ImGui::Text("Stage: %s", app::stageName(s.flow.stage()));
        if (!s.flow.playback().empty()) {
            const sim::RollResult& r = s.flow.playback().roll();
            ImGui::Text("Throw %016llX: %zu frames, %.2f s, %zu hops, sim %.1f ms",
                        static_cast<unsigned long long>(s.flow.match().currentRoll().throwSeed), r.trajectory.frameCount(),
                        r.trajectory.duration(), r.hops.size(), s.flow.lastSimMilliseconds());
        }
        ImGui::Text("GL: %s", s.glVersion.c_str());
        ImGui::Text("Renderer: %s", s.renderer.c_str());
        ImGui::Text("Depth bits: %d, MSAA samples: %d, shadow map: %s", s.depthBits, s.samples,
                    s.scene.hasShadowMap() ? "yes" : "unavailable");
        ImGui::Text("%.1f FPS", ImGui::GetIO().Framerate);
    }
    ImGui::End();
}

void drawBackground(AppState& s) {
    const ImGuiIO& io = ImGui::GetIO();
    // Clamp so a long stall (e.g. a background browser tab) doesn't skip ahead.
    s.flow.update(std::min(io.DeltaTime, 0.1f));
    const int w = static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x);
    const int h = static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y);
    std::vector<gfx::DieDrawable> dice;
    const std::vector<sim::Pose> poses = s.flow.dicePoses();
    for (DieIndex d = 0; d < kNumDice; ++d) dice.push_back({poses[d], toLinear(s.flow.settings().dice[d].color)});
    s.scene.render(w, h, dice);
}

void showGui(AppState& s) {
    drawSceneOverlay(s);
    showScoreboard(s);
    showActionPanel(s);
    showGameOverPopup(s);
    showSettings(s);
}

} // namespace

int main(int, char**) {
    AppState state;
    startMatch(state);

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
        state.scene.init(state.flow.rollConfig(), state.rendererError);
    };
    params.callbacks.BeforeExit = [&state] { state.scene.shutdown(); };
    params.callbacks.CustomBackground = [&state] { drawBackground(state); };
    params.callbacks.ShowGui = [&state] { showGui(state); };

    HelloImGui::Run(params);
    return 0;
}
