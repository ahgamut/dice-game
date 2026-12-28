// dice_game: GUI entry point. The 3D tray renders behind an ImGui HUD; the
// match itself (rules, bot, roll animation, reveal) runs in app::GameFlow.
// You are player 0 and play against a bot. A start screen picks the match
// options; a game-over popup ends it.

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "hello_imgui/hello_imgui.h"
#include "imgui.h"

#include <glm/gtc/quaternion.hpp>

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

// How fast a die's numbers fade out and in, and blur and sharpen (level 5).
constexpr float kFadeSeconds = 0.12f;
constexpr float kBlurSeconds = 0.25f;
// The inspector's die view, in font heights.
constexpr float kInspectSize = 14.0f;
// Space kept clear around full-width boxes on compact screens.
constexpr float kMargin = 8.0f;

// Width a full-width box gets on a compact screen.
float compactWidth() { return ImGui::GetMainViewport()->WorkSize.x - 2 * kMargin; }

constexpr ImVec4 kYouColor{0.95f, 0.75f, 0.25f, 1.0f};
constexpr ImVec4 kBotColor{0.62f, 0.68f, 0.80f, 1.0f};

glm::vec3 toLinear(const Rgb& c) { return {c.r * c.r, c.g * c.g, c.b * c.b}; }
ImVec4 toImColor(const Rgb& c, float alpha = 1.0f) { return {c.r, c.g, c.b, alpha}; }

// Die colors: dark enough for the white numbers, and the green brighter
// than the felt. Shuffled once per app start (AppState::colorOrder) and
// handed out in tray order, so the dice of a game never share a color.
struct NamedColor {
    const char* name;
    Rgb rgb;
};
constexpr NamedColor kPalette[] = {
    {"Red", {0.80f, 0.12f, 0.10f}},    {"Blue", {0.15f, 0.30f, 0.85f}},   {"Green", {0.18f, 0.62f, 0.24f}},
    {"Orange", {0.90f, 0.50f, 0.10f}}, {"Purple", {0.50f, 0.22f, 0.70f}}, {"Teal", {0.08f, 0.55f, 0.58f}},
    {"Pink", {0.85f, 0.30f, 0.55f}},   {"Charcoal", {0.20f, 0.20f, 0.23f}},
};
constexpr std::size_t kPaletteSize = sizeof(kPalette) / sizeof(kPalette[0]);
static_assert(kPaletteSize >= static_cast<std::size_t>(kMaxDice), "every die needs its own color");

struct AppState {
    std::string glVersion, renderer, rendererError;
    int depthBits = -1, samples = -1;

    gfx::SceneRenderer scene;
    GameFlow flow;

    // Settings for the next match (the running one keeps its own). The
    // dice come from the start screen's counts, one per shape in kAllShapes.
    app::GameSettings pending;
    std::array<int, kAllShapes.size()> diceCounts{0, 2, 0, 0, 0, 0};
    std::array<std::size_t, kPaletteSize> colorOrder{}; // die i gets kPalette[colorOrder[i]]
    float loadingSlider = 0.5f; // 0 mild .. 1 strong; see loadingFromSlider

    // The die being inspected (clicked on), or -1, and how it's turned in
    // the inspector (as seen from the front).
    int inspected = -1;
    glm::quat inspectTurn{1, 0, 0, 0};
    GLuint inspectTexture = 0;
    float inspectSide = 0; // the die view's size this frame
    bool randomSeed = true;

    // Each die's numbers as shown, and their strength, easing toward 1 or
    // 0. When a die's faces change, its old numbers fade out, then the new
    // ones fade in.
    std::array<float, kMaxDice> labelStrength{1, 1, 1, 1, 1, 1};
    std::array<std::vector<std::string>, kMaxDice> shownLabels;
    // Level 5 effects: a changed die's numbers blur out, swap, and sharpen.
    std::array<float, kMaxDice> labelBlur{};
    std::array<bool, kMaxDice> blurring{};

    // The overlays before a game: the title (at launch), then the game
    // selection (also for every new game).
    enum class Screen { Title, Selection, None };
    Screen screen = Screen::Title;
    bool selectionReady = false; // the selection screen was up last frame (ignores the key that opened it)
    Rng cosmeticRng{1};          // for the loading slider's random position (seeded at launch)
    bool compact = false; // phone-sized or portrait screen: dice on fixed spots, reshaped boxes
    bool showSettings = false;
    bool showTrajectories = false;
    bool gameOverShown = false; // the popup opened once for this match
    bool confirmNewMatch = false;
};

uint64_t freshSeed() {
    uint64_t state = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    return splitmix64(state);
}

// A random order of the palette for this run of the app (cosmetic: not
// tied to any game seed).
std::array<std::size_t, kPaletteSize> shuffledColors() {
    std::array<std::size_t, kPaletteSize> order{};
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    Rng rng(freshSeed());
    for (std::size_t i = order.size() - 1; i > 0; --i) std::swap(order[i], order[rng.below(i + 1)]);
    return order;
}

int totalDice(const AppState& s) {
    int total = 0;
    for (int n : s.diceCounts) total += n;
    return total;
}

// The dice for the counts, in shape order, named by color and shape.
std::vector<DieSpec> diceFromCounts(const AppState& s) {
    std::vector<DieSpec> dice;
    for (std::size_t i = 0; i < kAllShapes.size(); ++i)
        for (int k = 0; k < s.diceCounts[i]; ++k) {
            const NamedColor& c = kPalette[s.colorOrder[dice.size()]];
            dice.push_back(standardDie(kAllShapes[i], std::string(c.name) + " " + shapeName(kAllShapes[i]), c.rgb));
        }
    return dice;
}

// The start screen's unnumbered loading slider, on a log scale: the hidden
// weights' Dirichlet concentration from 8 (nearly fair) to 0.15 (strongly
// loaded).
double loadingFromSlider(float t) {
    const double mild = std::log(8.0), strong = std::log(0.15);
    return std::exp(mild + (strong - mild) * static_cast<double>(t));
}

void startMatch(AppState& s) {
    s.pending.dice = diceFromCounts(s);
    s.pending.loading = loadingFromSlider(s.loadingSlider);
    if (s.randomSeed) s.pending.seed = freshSeed();
    s.flow.newMatch(s.pending);
    s.gameOverShown = false;
    s.screen = AppState::Screen::None;
}

// Natively, text grows with the window (and starts a bit larger than ImGui's
// default). The web build keeps the default size.
void updateFontScale() {
#ifndef __EMSCRIPTEN__
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (size.x <= 0 || size.y <= 0) return;
    const float fit = std::min(size.x / 1280.0f, size.y / 800.0f);
    ImGui::GetStyle().FontScaleMain = 1.2f * std::min(std::max(fit, 0.8f), 2.5f);
#endif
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

// Screen-space disc around die d: its center and a radius `reach` times the
// die's size (a d6 is 0.5 to its faces). False if off screen.
bool dieDisc(const AppState& s, DieIndex d, float reach, ImVec2& center, float& radius) {
    const sim::Vec3f c = s.flow.dicePoses()[static_cast<std::size_t>(d)].position;
    const float size = sim::shapeGeometry(s.flow.match().die(d).shape).inradius * s.flow.rollConfig().dieEdge;
    ImVec2 side;
    if (!toScreen(s.scene.camera(), c, center) || !toScreen(s.scene.camera(), {c.x + reach * size, c.y, c.z}, side))
        return false;
    radius = distance(center, side);
    return true;
}

// Dice can be clicked to inspect only while they're being picked.
bool canInspect(const AppState& s) {
    return s.flow.hasMatch() && (s.flow.stage() == Stage::HumanPick || s.flow.stage() == Stage::BotThinking);
}

// Die under the mouse, or -1.
DieIndex dieUnderMouse(const AppState& s) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    for (DieIndex d = 0; d < s.flow.match().numDice(); ++d) {
        ImVec2 center;
        float radius;
        if (dieDisc(s, d, 1.5f, center, radius) && distance(mouse, center) <= radius) return d;
    }
    return -1;
}

// --- scene overlay ----------------------------------------------------------------

// Hover ring while picking; optional trajectory overlay.
void drawSceneOverlay(AppState& s) {
    if (!s.flow.hasMatch()) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const gfx::Camera& cam = s.scene.camera();
    const std::vector<sim::Pose> poses = s.flow.dicePoses();
    const float edge = s.flow.rollConfig().dieEdge;

    if (s.showTrajectories && !s.flow.playback().empty()) {
        const sim::Trajectory& t = s.flow.playback().roll().trajectory;
        for (std::size_t d = 0; d < t.numDice(); ++d) {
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
        // The reading pointing up (face normal, or corner on a d4), from each die's center.
        for (std::size_t d = 0; d < poses.size(); ++d) {
            const sim::Pose& pose = poses[d];
            const sim::ShapeGeometry& shape = sim::shapeGeometry(s.flow.settings().dice[d].shape);
            const sim::Vec3f n =
                sim::rotate(pose.orientation, shape.readings[static_cast<std::size_t>(sim::topReading(shape, pose.orientation).reading)]);
            ImVec2 a, b;
            const sim::Vec3f tip{pose.position.x + n.x * edge, pose.position.y + n.y * edge, pose.position.z + n.z * edge};
            if (toScreen(cam, pose.position, a) && toScreen(cam, tip, b)) dl->AddLine(a, b, IM_COL32(255, 255, 255, 220), 2);
        }
    }

    // A ring under the mouse marks a die you can click to inspect.
    if (canInspect(s) && !ImGui::GetIO().WantCaptureMouse) {
        const DieIndex d = dieUnderMouse(s);
        ImVec2 c;
        float radius;
        if (d >= 0 && dieDisc(s, d, 1.7f, c, radius)) {
            dl->AddCircle(c, radius, IM_COL32(255, 255, 255, 200), 0, 2.5f);
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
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
    // Compact: the bar on its own line across the box.
    if (!s.compact) ImGui::SameLine(ImGui::GetFontSize() * 8);
    const double shown = s.flow.displayedScore(p), target = m.config().targetScore;
    const std::string label = formatScore(shown, m.score(p)) + " / " + formatScore(target, target);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, p == kHuman ? kYouColor : kBotColor);
    ImGui::ProgressBar(static_cast<float>(std::min(shown / target, 1.0)),
                       ImVec2(s.compact ? -FLT_MIN : ImGui::GetFontSize() * 12, 0), label.c_str());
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
            ImGui::Text("%s", valueText(it->valueOfDie[static_cast<std::size_t>(d)]).c_str());
        }
        ImGui::TableNextColumn();
        ImGui::Text("%s - %s", formatScore(it->scoresAfter[0], it->scoresAfter[0]).c_str(),
                    formatScore(it->scoresAfter[1], it->scoresAfter[1]).c_str());
    }
    ImGui::EndTable();
}

void showScoreboard(AppState& s) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (s.compact) {
        // Across the top of the screen.
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + kMargin, vp->WorkPos.y + kMargin), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(compactWidth(), 0), ImVec2(compactWidth(), FLT_MAX));
    } else {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + 12, vp->WorkPos.y + 12), ImGuiCond_FirstUseEver);
    }
    ImGui::Begin("Scoreboard", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | (s.compact ? ImGuiWindowFlags_NoMove : 0));
    const Match& m = s.flow.match();
    ImGui::Text("Turn %d", m.turn());
    ImGui::SameLine();
    ImGui::TextDisabled("first to %s, level %d", formatScore(m.config().targetScore, m.config().targetScore).c_str(),
                        m.level());
    ImGui::SameLine(0, ImGui::GetFontSize() * 1.5f);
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
bool dieButton(const DieSpec& die, const char* label, float width) {
    ImGui::PushStyleColor(ImGuiCol_Button, toImColor(die.color, 0.75f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, toImColor(die.color, 0.95f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, toImColor(die.color, 1.0f));
    const bool pressed = ImGui::Button(label, ImVec2(width, ImGui::GetFrameHeight() * 1.4f));
    ImGui::PopStyleColor(3);
    return pressed;
}

bool primaryButton(const char* label, bool fullWidth = false) {
    return ImGui::Button(label, ImVec2(fullWidth ? -FLT_MIN : ImGui::GetFontSize() * 12, ImGui::GetFrameHeight() * 1.4f));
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
    // A minimum width keeps the centered panel from jittering as its text
    // changes; compact screens get the full width.
    if (s.compact) ImGui::SetNextWindowSizeConstraints(ImVec2(compactWidth(), 0), ImVec2(compactWidth(), FLT_MAX));
    else ImGui::SetNextWindowSizeConstraints(ImVec2(ImGui::GetFontSize() * 30, 0), ImVec2(FLT_MAX, FLT_MAX));
    ImGui::Begin("Action", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
    const Match& m = s.flow.match();
    const ImGuiIO& io = ImGui::GetIO();
    const bool keys = !io.WantCaptureKeyboard && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    const bool confirm = keys && (ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    char buf[160];
    // Compact: text wraps inside the fixed width, buttons fill it.
    if (s.compact) ImGui::PushTextWrapPos(0.0f);

    switch (s.flow.stage()) {
    case Stage::BotThinking:
        if (m.firstPicker() == kBotPlayer) {
            bigText(("The bot picks first" + thinkingDots(s.flow.stageSeconds())).c_str());
            ImGui::TextDisabled(m.numDice() == 2 ? "It takes a die and you get the other one."
                                                 : "It takes a die, then you take one of the rest.");
        } else {
            bigText(("The bot is choosing" + thinkingDots(s.flow.stageSeconds())).c_str());
            ImGui::TextDisabled("You took %s.", m.die(m.dieOf(kHuman)).name.c_str());
        }
        break;
    case Stage::HumanPick: {
        if (m.firstPicker() == kHuman) {
            bigText("You pick first: take a die");
        ImGui::TextDisabled("Click a die on the table to look at all its faces.");
        } else {
            std::snprintf(buf, sizeof buf, "The bot took %s: take one of the rest", m.die(m.dieOf(kBotPlayer)).name.c_str());
            bigText(buf);
            ImGui::TextDisabled("Click a die on the table to look at all its faces.");
        }
        DieIndex chosen = -1;
        // Three buttons per row (two, filling the width, when compact); keys
        // 1..6 follow the dice's order on the table.
        const int perRow = s.compact ? 2 : 3;
        const float buttonWidth = s.compact ? (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2
                                            : ImGui::GetFontSize() * 11;
        int shown = 0;
        for (DieIndex d : m.freeDice()) {
            if (shown++ % perRow) ImGui::SameLine();
            std::snprintf(buf, sizeof buf, s.compact ? "Take %s" : "Take %s  [%d]", m.die(d).name.c_str(), d + 1);
            if (dieButton(m.die(d), buf, buttonWidth)) chosen = d;
            if (keys && ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + d), false)) chosen = d;
        }
        if (m.firstPicker() == kHuman)
            ImGui::TextDisabled(m.numDice() == 2 ? "The bot gets the other one." : "The bot then takes one of the rest.");
        if (chosen >= 0) s.flow.pick(chosen);
        break;
    }
    case Stage::ReadyToRoll: {
        const DieIndex mine = m.dieOf(kHuman), theirs = m.dieOf(kBotPlayer);
        if (m.numDice() > 2)
            std::snprintf(buf, sizeof buf, "You have %s, the bot has %s", m.die(mine).name.c_str(), m.die(theirs).name.c_str());
        else if (m.firstPicker() == kBotPlayer)
            std::snprintf(buf, sizeof buf, "The bot took %s, so you get %s", m.die(theirs).name.c_str(), m.die(mine).name.c_str());
        else
            std::snprintf(buf, sizeof buf, "You took %s; the bot gets %s", m.die(mine).name.c_str(), m.die(theirs).name.c_str());
        bigText(buf);
        if (m.numDice() > 2) ImGui::TextDisabled("All dice are rolled; the others score for nobody.");
        if (primaryButton(s.compact ? "Roll" : "Roll  [Space]", s.compact) || confirm) s.flow.roll();
        break;
    }
    case Stage::Rolling:
    case Stage::Settling:
    case Stage::Applying:
        bigText("Rolling...");
        ImGui::TextDisabled("You have %s, the bot has %s.", m.die(m.dieOf(kHuman)).name.c_str(), m.die(m.dieOf(kBotPlayer)).name.c_str());
        break;
    case Stage::Revealed: {
        const RollRequest& r = m.currentRoll();
        std::snprintf(buf, sizeof buf, "You +%s, Bot +%s",
                      valueText(r.valueOfDie[static_cast<std::size_t>(m.dieOf(kHuman))]).c_str(),
                      valueText(r.valueOfDie[static_cast<std::size_t>(m.dieOf(kBotPlayer))]).c_str());
        bigText(buf);
        const double target = m.config().targetScore;
        if (m.score(kHuman) >= target && m.score(kBotPlayer) >= target)
            ImGui::TextColored(kYouColor, "Both reached %s with equal totals, so play continues!",
                               formatScore(target, target).c_str());
        if (primaryButton(s.compact ? "Next turn" : "Next turn  [Space]", s.compact) || confirm) s.flow.nextTurn();
        break;
    }
    case Stage::GameOver: {
        const bool youWon = m.winner() == kHuman;
        bigText(youWon ? "You win!" : "The bot wins");
        if (primaryButton(s.compact ? "Play again" : "Play again  [Space]", s.compact) || confirm) startMatch(s);
        if (!s.compact) ImGui::SameLine();
        if (ImGui::Button("New game...", ImVec2(s.compact ? -FLT_MIN : 0, ImGui::GetFrameHeight() * 1.4f)))
            s.screen = AppState::Screen::Selection;
        break;
    }
    }
    if (s.compact) ImGui::PopTextWrapPos();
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
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y * 0.4f),
                            s.compact ? ImGuiCond_Always : ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (s.compact) ImGui::SetNextWindowSizeConstraints(ImVec2(compactWidth(), 0), ImVec2(compactWidth(), FLT_MAX));
    if (!ImGui::BeginPopupModal("Game over", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    if (s.compact) ImGui::PushTextWrapPos(0.0f);
    const bool youWon = m.winner() == kHuman;
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 2.2f);
    ImGui::TextColored(youWon ? kYouColor : kBotColor, youWon ? "You win!" : "The bot wins");
    ImGui::PopFont();
    ImGui::Text("Final score %s - %s after %d turns.", formatScore(m.score(kHuman), m.score(kHuman)).c_str(),
                formatScore(m.score(kBotPlayer), m.score(kBotPlayer)).c_str(), m.turn());
    ImGui::TextDisabled("Seed %016llX", static_cast<unsigned long long>(m.config().seed));
    ImGui::Spacing();
    const bool again = !ImGui::GetIO().WantTextInput &&
                       (ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false));
    // Side by side, or stacked across the box when compact.
    const ImVec2 button(s.compact ? -FLT_MIN : 0, s.compact ? ImGui::GetFrameHeight() * 1.4f : 0);
    if (ImGui::Button(s.compact ? "Play again" : "Play again  [Space]", button) || again) {
        ImGui::CloseCurrentPopup();
        startMatch(s);
    }
    if (!s.compact) ImGui::SameLine();
    if (ImGui::Button("New game...", button)) {
        ImGui::CloseCurrentPopup();
        s.screen = AppState::Screen::Selection;
    }
    if (!s.compact) ImGui::SameLine();
    if (ImGui::Button("Look at the table", button) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    if (s.compact) ImGui::PopTextWrapPos();
    ImGui::EndPopup();
}

// A centered modal overlay for the screens before a game; false if not shown.
bool beginOverlay(const char* id, float minWidthEm) {
    if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y * 0.45f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    // At least minWidthEm wide, but never wider than the screen.
    const float fit = compactWidth();
    ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(ImGui::GetFontSize() * minWidthEm, fit), 0), ImVec2(fit, FLT_MAX));
    return ImGui::BeginPopupModal(id, nullptr,
                                  ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove |
                                      ImGuiWindowFlags_NoSavedSettings);
}

void centeredText(const char* text) {
    const float avail = ImGui::GetContentRegionAvail().x, w = ImGui::CalcTextSize(text).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (avail - w) / 2));
    ImGui::TextUnformatted(text);
}

bool confirmKey() {
    return !ImGui::GetIO().WantTextInput && (ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false));
}

bool wideButton(const char* label) {
    return ImGui::Button(label, ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetFrameHeight() * 1.6f));
}

// Picking a level puts the loading slider somewhere random.
void pickLevel(AppState& s, int level) {
    s.pending.level = level;
    s.loadingSlider = static_cast<float>(s.cosmeticRng.uniform01());
}

// At launch: the name, one line, and Start.
void showTitleScreen(AppState& s) {
    if (s.screen != AppState::Screen::Title) return;
    if (!beginOverlay("Title", 20)) return;
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 3.0f);
    centeredText("dice game");
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    centeredText("pick a die, reach the target first");
    ImGui::PopStyleColor();
    ImGui::Spacing();
    ImGui::Spacing();
    if (wideButton(s.compact ? "Start" : "Start  [Space]") || confirmKey()) {
        ImGui::CloseCurrentPopup();
        s.screen = AppState::Screen::Selection;
        s.selectionReady = false;
    }
    ImGui::EndPopup();
}

// Before every game: the level (and its unnamed loading slider), the
// target score, and the dice.
void showSelectionScreen(AppState& s) {
    if (s.screen != AppState::Screen::Selection) {
        s.selectionReady = false;
        return;
    }
    if (!beginOverlay("Selection", 24)) return;
    const float full = ImGui::GetContentRegionAvail().x;

    // 1. Level and loading: no explanation, by design.
    ImGui::SeparatorText("Level");
    const float levelWidth = (full - ImGui::GetStyle().ItemSpacing.x * (kMaxLevel - kMinLevel)) / (kMaxLevel - kMinLevel + 1);
    for (int level = kMinLevel; level <= kMaxLevel; ++level) {
        if (level != kMinLevel) ImGui::SameLine();
        char label[8];
        std::snprintf(label, sizeof label, "%d", level);
        const bool current = s.pending.level == level;
        if (current) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(label, ImVec2(levelWidth, 0))) pickLevel(s, level);
        if (current) ImGui::PopStyleColor();
    }
    ImGui::SetNextItemWidth(full);
    ImGui::SliderFloat("##loading", &s.loadingSlider, 0.0f, 1.0f, "", ImGuiSliderFlags_NoInput);

    // 2. Target score: slide only.
    ImGui::SeparatorText("Target score");
    int target = static_cast<int>(s.pending.targetScore);
    ImGui::SetNextItemWidth(full);
    if (ImGui::SliderInt("##target", &target, 5, 500, "%d", ImGuiSliderFlags_NoInput)) s.pending.targetScore = target;

    // 3. The dice: a counter per shape, 2 to 6 in all.
    ImGui::SeparatorText("Dice");
    const int total = totalDice(s);
    if (ImGui::BeginTable("dice", s.compact ? 2 : 3, ImGuiTableFlags_SizingStretchSame)) {
        for (std::size_t i = 0; i < kAllShapes.size(); ++i) {
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(i));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(shapeName(kAllShapes[i]));
            ImGui::SameLine(ImGui::GetFontSize() * 2.2f);
            ImGui::BeginDisabled(s.diceCounts[i] == 0);
            if (ImGui::Button("-")) --s.diceCounts[i];
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::Text("%d", s.diceCounts[i]);
            ImGui::SameLine();
            ImGui::BeginDisabled(total >= kMaxDice);
            if (ImGui::Button("+")) ++s.diceCounts[i];
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    const bool enoughDice = totalDice(s) >= kMinDice;
    if (enoughDice)
        ImGui::TextDisabled("%d dice. Each player takes one per turn; all are rolled.", totalDice(s));
    else
        ImGui::TextColored(kYouColor, "Choose at least %d dice (up to %d).", kMinDice, kMaxDice);

    ImGui::Spacing();
    ImGui::Spacing();
    // The key that opened this screen doesn't also start the game.
    const bool keys = enoughDice && s.selectionReady && confirmKey();
    s.selectionReady = true;
    ImGui::BeginDisabled(!enoughDice);
    const bool play = wideButton(s.compact ? "Play" : "Play  [Space]");
    ImGui::EndDisabled();
    if (play || keys) {
        ImGui::CloseCurrentPopup();
        startMatch(s);
    }
    ImGui::EndPopup();
}

std::string glString(GLenum name) {
    const auto* str = reinterpret_cast<const char*>(glGetString(name));
    return str ? str : "?";
}

void showSettings(AppState& s) {
    if (!s.showSettings) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (s.compact) {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + kMargin, vp->WorkPos.y + kMargin), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(compactWidth(), vp->WorkSize.y - 2 * kMargin));
    } else {
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 12, vp->WorkPos.y + 12), ImGuiCond_FirstUseEver,
                                ImVec2(1, 0));
    }
    if (!ImGui::Begin("Settings", &s.showSettings, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    const float width = ImGui::GetFontSize() * 11;

    ImGui::SeparatorText("Next match");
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
    if (s.flow.hasMatch())
        ImGui::TextDisabled("This match: seed %016llX", static_cast<unsigned long long>(s.flow.settings().seed));

    const bool inProgress = s.flow.hasMatch() && s.flow.stage() != Stage::GameOver && !s.flow.match().history().empty();
    if (!s.confirmNewMatch) {
        if (ImGui::Button("New game...")) {
            if (inProgress) s.confirmNewMatch = true;
            else s.screen = AppState::Screen::Selection;
        }
    } else {
        ImGui::TextColored(kYouColor, "Abandon the current match?");
        if (ImGui::Button("Yes, start over")) {
            s.confirmNewMatch = false;
            s.screen = AppState::Screen::Selection;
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
        ImGui::Checkbox("trajectories and top readings", &s.showTrajectories);
        if (s.flow.hasMatch()) ImGui::Text("Stage: %s", app::stageName(s.flow.stage()));
        if (s.flow.hasMatch() && !s.flow.playback().empty()) {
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

// Compact layout for phones (and narrow or portrait windows).
bool isCompact(const ImVec2& display) { return display.x < 720 || display.y > display.x; }

void drawBackground(AppState& s) {
    const ImGuiIO& io = ImGui::GetIO();
    // Compact screens: the dice on fixed grid spots, the camera on them.
    s.compact = isCompact(io.DisplaySize);
    // The inspector's die view: its usual size, or 60% of the shorter side.
    s.inspectSide = std::min(kInspectSize * ImGui::GetFontSize(), 0.6f * std::min(io.DisplaySize.x, io.DisplaySize.y));
    s.flow.setCompact(s.compact);
    s.scene.options.focusArea = s.compact;
    if (s.compact) {
        std::vector<ShapeId> shapes;
        for (const DieSpec& d : s.flow.hasMatch() ? s.flow.settings().dice : s.pending.dice) shapes.push_back(d.shape);
        sim::Vec3f extent;
        sim::gridLayout(s.flow.rollConfig(), shapes, &extent);
        s.scene.options.focus = {extent.x, extent.z, 0.0f, 1.4f};
    }
    // Clamp so a long stall (e.g. a background browser tab) doesn't skip ahead.
    const float dt = std::min(io.DeltaTime, 0.1f);
    s.flow.update(dt);
    const float ease = 1 - std::exp(-dt / kFadeSeconds);
    const std::size_t numDice = s.flow.hasMatch() ? static_cast<std::size_t>(s.flow.match().numDice()) : 0;
    for (std::size_t d = 0; d < s.labelStrength.size(); ++d) {
        bool visible = d >= numDice || s.flow.labelsVisible(static_cast<DieIndex>(d));
        if (d < numDice) {
            const std::vector<std::string> target = s.flow.labelTexts(d);
            if (s.shownLabels[d].size() != target.size()) s.shownLabels[d] = target; // a new set of dice
            if (s.shownLabels[d] != target) {
                // Mid-roll (new faces at the label switch): at once, hidden
                // in the tumble. After settling (level 5 effects): blur out,
                // swap, sharpen. Otherwise at rest: fade out, swap, fade in.
                if (s.flow.stage() == Stage::Rolling) {
                    s.shownLabels[d] = target;
                } else if (s.flow.stage() == Stage::Applying) {
                    s.blurring[d] = true;
                    if (s.labelBlur[d] >= 1.0f) s.shownLabels[d] = target;
                } else if (s.labelStrength[d] < 0.02f) {
                    s.shownLabels[d] = target;
                } else {
                    visible = false;
                }
            }
            if (s.blurring[d] && s.shownLabels[d] == target && s.labelBlur[d] <= 0.0f) s.blurring[d] = false;
            const bool blurOut = s.blurring[d] && s.shownLabels[d] != target;
            s.labelBlur[d] = std::min(1.0f, std::max(0.0f, s.labelBlur[d] + (blurOut ? 1 : -1) * dt / kBlurSeconds));
        }
        s.labelStrength[d] += ((visible ? 1.0f : 0.0f) - s.labelStrength[d]) * ease;
    }
    const int w = static_cast<int>(io.DisplaySize.x * io.DisplayFramebufferScale.x);
    const int h = static_cast<int>(io.DisplaySize.y * io.DisplayFramebufferScale.y);
    std::vector<gfx::DieDrawable> dice;
    const std::vector<sim::Pose> poses = s.flow.dicePoses();
    // Before the first game the table shows the default dice in this run's colors.
    const std::vector<DieSpec>& specs = s.flow.hasMatch() ? s.flow.settings().dice : s.pending.dice;
    for (std::size_t d = 0; d < poses.size() && d < specs.size(); ++d) {
        const DieSpec& die = specs[d];
        // Before the first game: the standard faces of the waiting dice.
        std::vector<std::string> labels;
        if (s.flow.hasMatch()) {
            labels = s.shownLabels[d];
        } else {
            const sim::ShapeGeometry& g = sim::shapeGeometry(die.shape);
            for (std::size_t r = 0; r < g.readings.size(); ++r)
                labels.push_back(std::to_string(g.baseLabels[r]));
        }
        dice.push_back({poses[d], toLinear(die.color), die.shape, s.labelStrength[d], s.labelBlur[d], std::move(labels)});
    }
    s.scene.render(w, h, dice);

    // The inspected die, drawn alone for its window (after the scene, so its
    // labels are in the atlas).
    if (s.inspected >= 0 && static_cast<std::size_t>(s.inspected) < dice.size()) {
        gfx::DieDrawable die = dice[static_cast<std::size_t>(s.inspected)];
        die.pose.orientation = {s.inspectTurn.x, s.inspectTurn.y, s.inspectTurn.z, s.inspectTurn.w};
        die.labelStrength = 1;
        s.inspectTexture = s.scene.renderDiePreview(die, static_cast<int>(s.inspectSide * io.DisplayFramebufferScale.x));
    }
}

// Clicking a die during the picks opens it in the inspector, turned the way
// the table camera sees it.
void handleDieClick(AppState& s) {
    if (!canInspect(s) || ImGui::GetIO().WantCaptureMouse || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    const DieIndex d = dieUnderMouse(s);
    if (d < 0) return;
    const sim::Quatf q = s.flow.dicePoses()[static_cast<std::size_t>(d)].orientation;
    s.inspected = d;
    s.inspectTurn = glm::normalize(glm::quat_cast(glm::mat3(s.scene.camera().view)) * glm::quat(q.w, q.x, q.y, q.z));
}

// The inspector: the die drawn large; drag to turn it. It closes once the
// picks are made.
void showInspector(AppState& s) {
    if (s.inspected < 0) return;
    if (!canInspect(s) || s.inspected >= s.flow.match().numDice()) {
        s.inspected = -1;
        return;
    }
    const DieSpec& die = s.flow.match().die(s.inspected);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (s.compact)
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x / 2, vp->WorkPos.y + vp->WorkSize.y * 0.45f),
                                ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    else
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - 12, vp->WorkPos.y + vp->WorkSize.y * 0.35f),
                                ImGuiCond_FirstUseEver, ImVec2(1, 0.5f));
    bool open = true;
    const std::string title = die.name + "###inspect";
    if (ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        const float side = s.inspectSide;
        ImGui::InvisibleButton("##turn", ImVec2(side, side));
        const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        if (ImGui::IsItemActive()) {
            // Turn about the view's axes: sideways drags spin it around the
            // vertical, up/down drags tip it toward or away from you.
            const ImVec2 delta = ImGui::GetIO().MouseDelta;
            const float k = 3.0f / side;
            s.inspectTurn = glm::normalize(glm::angleAxis(delta.x * k, glm::vec3(0, 1, 0)) *
                                           glm::angleAxis(delta.y * k, glm::vec3(1, 0, 0)) * s.inspectTurn);
        }
        if (s.inspectTexture)
            ImGui::GetWindowDrawList()->AddImage(static_cast<ImTextureID>(s.inspectTexture), lo, hi, ImVec2(0, 1),
                                                 ImVec2(1, 0));
        ImGui::TextDisabled("Drag to turn it.");
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape))
            open = false;
    }
    ImGui::End();
    if (!open) s.inspected = -1;
}

void showGui(AppState& s) {
    drawSceneOverlay(s);
    if (s.screen == AppState::Screen::None) handleDieClick(s);
    if (s.flow.hasMatch()) {
        showScoreboard(s);
        if (s.screen == AppState::Screen::None) showActionPanel(s);
        showGameOverPopup(s);
    }
    showTitleScreen(s);
    showSelectionScreen(s);
    showSettings(s);
    showInspector(s);
}

} // namespace

int main(int, char**) {
    AppState state;
    state.colorOrder = shuffledColors();
    state.pending.dice = diceFromCounts(state); // what the table shows before the first game
    state.pending.targetScore = 50;
    state.cosmeticRng = Rng(freshSeed());
    pickLevel(state, kMinLevel);

    HelloImGui::RunnerParams params;
    params.appWindowParams.windowTitle = "dice game";
    params.appWindowParams.windowGeometry.size = {1280, 800};
    params.imGuiWindowParams.defaultImGuiWindowType = HelloImGui::DefaultImGuiWindowType::NoDefaultWindow;
    params.fpsIdling.enableIdling = false; // the scene animates continuously
    // Only the text font; the icon fonts aren't even bundled (see CMakeLists.txt).
    params.callbacks.defaultIconFont = HelloImGui::DefaultIconFont::NoIcons;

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
    params.callbacks.PreNewFrame = [] { updateFontScale(); };

    HelloImGui::Run(params);
    return 0;
}
