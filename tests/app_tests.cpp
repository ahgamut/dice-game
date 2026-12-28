// Tests for the headless turn flow (GameFlow): it must play the same match as
// the bare rules engine, show the scored values on the dice, and pace the
// bot, roll and reveal without jumps.

#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "dice/app/game_flow.h"
#include "dice/core/bot.h"
#include "dice/core/value.h"
#include "dice/sim/shapes.h"

namespace {

using namespace dice;
using namespace dice::app;
using Stage = GameFlow::Stage;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                                        \
    do {                                                                                                   \
        ++g_checks;                                                                                        \
        if (!(cond)) {                                                                                     \
            ++g_failures;                                                                                  \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                  \
        }                                                                                                  \
    } while (0)

constexpr float kFrame = 1.0f / 60.0f;

bool nearPose(const sim::Pose& a, const sim::Pose& b, float eps = 1e-3f) {
    const sim::Vec3f& p = a.position;
    const sim::Vec3f& q = b.position;
    const float dot = a.orientation.x * b.orientation.x + a.orientation.y * b.orientation.y +
                      a.orientation.z * b.orientation.z + a.orientation.w * b.orientation.w;
    return std::fabs(p.x - q.x) < eps && std::fabs(p.y - q.y) < eps && std::fabs(p.z - q.z) < eps &&
           std::fabs(dot) > 1 - eps;
}

// Text on the mesh's reading that points up.
std::string shownText(const GameFlow& f, std::size_t die, const sim::Pose& pose) {
    const sim::ShapeGeometry& g = sim::shapeGeometry(f.settings().dice[die].shape);
    return f.labelTexts(die)[static_cast<std::size_t>(sim::topReading(g, pose.orientation).reading)];
}

// Ticks until the flow waits for input (or the match ends). Returns false if
// it never does.
bool runUntilInput(GameFlow& f) {
    for (int i = 0; i < 100000; ++i) {
        if (f.canPick() || f.canRoll() || f.canNextTurn() || f.stage() == Stage::GameOver) return true;
        f.update(kFrame);
    }
    return false;
}

// Starts a match (seed >= `from`) whose first turn is picked by `who`.
uint64_t seedWithFirstPicker(PlayerIndex who, uint64_t from = 1) {
    for (uint64_t seed = from;; ++seed) {
        Match m({seed, 30, GameSettings{}.dice});
        m.startTurn();
        if (m.firstPicker() == who) return seed;
    }
}

// Plays whole matches through GameFlow (the human picks by a fixed rule) and
// replays them on the bare rules engine with the same seed, picks and bot.
void playAndReplay(const GameSettings& base, const std::vector<uint64_t>& seeds, bool& humanPickedSecond) {
    for (uint64_t seed : seeds) {
        GameFlow f;
        GameSettings s = base;
        s.seed = seed;
        f.newMatch(s);

        std::vector<DieIndex> humanPicks;
        bool valuesShown = true, finished = false;
        for (int step = 0; step < 400 && !finished; ++step) {
            if (!runUntilInput(f)) break;
            if (f.canPick()) {
                const std::vector<DieIndex> free = f.match().freeDice();
                if (f.match().firstPicker() != kHuman) humanPickedSecond = true;
                const DieIndex d = free[static_cast<std::size_t>(f.match().turn()) % free.size()];
                humanPicks.push_back(d);
                f.pick(d);
            } else if (f.canRoll()) {
                f.roll();
            } else {
                // Revealed or GameOver: the dice show the values just scored.
                const std::vector<sim::Pose> poses = f.dicePoses();
                CHECK(poses.size() == s.dice.size());
                for (std::size_t d = 0; d < poses.size(); ++d)
                    valuesShown = valuesShown && shownText(f, d, poses[d]) ==
                                                     f.match().currentRoll().valueOfDie[d]->displayScore().text;
                if (f.canNextTurn()) f.nextTurn();
                else finished = true;
            }
        }
        CHECK(finished);
        CHECK(valuesShown);
        CHECK(f.match().winner().has_value());

        // Replay with the bare rules engine and the same bot stream.
        MatchConfig c;
        c.seed = seed;
        c.targetScore = s.targetScore;
        c.dice = s.dice;
        c.level = s.level;
        c.loading = s.loading;
        Match m(c);
        GreedyMeanBot bot;
        Rng botRng(deriveSeed(seed, stream::kBot, static_cast<uint64_t>(kBotPlayer)));
        std::size_t nextHumanPick = 0;
        while (m.phase() != Phase::GameOver) {
            m.startTurn();
            while (m.phase() == Phase::AwaitingPick) {
                if (m.currentPicker() == kHuman) {
                    CHECK(nextHumanPick < humanPicks.size());
                    if (nextHumanPick >= humanPicks.size()) return;
                    m.pick(kHuman, humanPicks[nextHumanPick++]);
                } else {
                    m.pick(kBotPlayer, bot.choose(m, kBotPlayer, botRng));
                }
            }
            m.roll();
            m.reveal();
            if (m.phase() == Phase::Revealed) m.nextTurn();
        }
        CHECK(nextHumanPick == humanPicks.size());
        const auto& a = f.match().history();
        const auto& b = m.history();
        bool same = a.size() == b.size();
        for (std::size_t i = 0; same && i < a.size(); ++i) {
            same = a[i].firstPicker == b[i].firstPicker && a[i].dieOfPlayer == b[i].dieOfPlayer &&
                   a[i].throwSeed == b[i].throwSeed && a[i].scoresAfter == b[i].scoresAfter;
        }
        CHECK(same);
        CHECK(f.match().winner() == m.winner());
    }
}

void testFullMatchMatchesRules() {
    GameSettings s;
    s.targetScore = 20;
    bool second = false;
    playAndReplay(s, {1, 2, 3, 77, 0xabcdef}, second);
}

// Four mixed dice: the second picker really chooses, all four are rolled,
// and each shows its value (the d4 at its top corner).
void testFourDiceMatch() {
    GameSettings s;
    s.targetScore = 25;
    s.dice = {standardDie(ShapeId::D4, "A", {}), standardDie(ShapeId::D10, "B", {}),
              standardDie(ShapeId::D20, "C", {}), standardDie(ShapeId::D12, "D", {})};
    bool humanPickedSecond = false;
    playAndReplay(s, {4, 5, 6}, humanPickedSecond);
    CHECK(humanPickedSecond);

    // The bot thinks before its second pick too.
    GameFlow f;
    s.seed = seedWithFirstPicker(kHuman);
    f.newMatch(s);
    CHECK(f.stage() == Stage::HumanPick && f.match().firstPicker() == kHuman);
    if (f.stage() != Stage::HumanPick) return;
    CHECK(f.dieInPlay(0) && f.dieInPlay(1) && f.dieInPlay(2) && f.dieInPlay(3));
    f.pick(2);
    CHECK(f.stage() == Stage::BotThinking);
    CHECK(f.dieInPlay(0) && f.dieInPlay(3)); // the bot hasn't picked yet
    CHECK(f.match().currentPicker() == kBotPlayer && f.match().dieOf(kHuman) == 2);
    f.update(f.timing.botThinkSeconds + 0.01f);
    CHECK(f.stage() == Stage::ReadyToRoll);
    CHECK(f.match().dieOf(kBotPlayer) != 2);
    // The two untaken dice are out of play until the next turn.
    auto inPlay = [&] {
        int n = 0;
        for (DieIndex d = 0; d < 4; ++d) n += f.dieInPlay(d);
        return n;
    };
    CHECK(inPlay() == 2 && f.dieInPlay(2) && f.dieInPlay(f.match().dieOf(kBotPlayer)));
    // Their numbers are hidden while the dice roll, and come back with the values.
    auto labelled = [&] {
        int n = 0;
        for (DieIndex d = 0; d < 4; ++d) n += f.labelsVisible(d);
        return n;
    };
    CHECK(labelled() == 2);
    f.roll();
    CHECK(f.dicePoses().size() == 4);
    CHECK(f.playback().numDice() == 4);
    CHECK(inPlay() == 2 && labelled() == 2);
    runUntilInput(f);
    CHECK(f.valuesRevealed() && inPlay() == 2 && labelled() == 4);
    if (f.canNextTurn()) {
        f.nextTurn();
        CHECK(inPlay() == 4); // everything is free again
    }
}

// Levels 2-4: custom face values and hidden weights. The die shows the
// rolled face's value on top, the match replays on the bare rules engine,
// and the label texts are the faces in effect.
void testLevelsThroughFlow() {
    for (int level = 2; level <= kMaxLevel; ++level) {
        GameSettings s;
        s.targetScore = 60;
        s.level = level;
        s.loading = 0.5;
        s.dice = {standardDie(ShapeId::D20, "A", {}), standardDie(ShapeId::D4, "B", {}),
                  standardDie(ShapeId::D10, "C", {}), standardDie(ShapeId::D6, "D", {})};
        bool second = false;
        playAndReplay(s, {31, 32}, second);
        GameFlow f;
        s.seed = 31;
        f.newMatch(s);
        bool textsMatchFaces = true;
        for (std::size_t d = 0; d < s.dice.size(); ++d) {
            const sim::ShapeGeometry& g = sim::shapeGeometry(s.dice[d].shape);
            const std::vector<std::string> texts = f.labelTexts(d);
            textsMatchFaces = textsMatchFaces && texts.size() == g.readings.size();
            for (std::size_t r = 0; r < texts.size(); ++r) {
                const auto face = static_cast<std::size_t>(sim::faceOfReading(g, static_cast<int>(r)));
                textsMatchFaces = textsMatchFaces && texts[r] == f.match().faceValues(static_cast<DieIndex>(d))[face]->displayScore().text;
            }
        }
        CHECK(textsMatchFaces);
    }
}

// Level 3's switch: during the picks and the start of the roll the dice
// still show the standard faces; each switches to its new numbers at its
// mid-tumble label switch, and the reveal shows the new values.
void testFacesSwitchMidRoll() {
    GameSettings s;
    s.targetScore = 1e9;
    s.level = 3;
    s.loading = 0.5;
    s.dice = {standardDie(ShapeId::D8, "A", {}), standardDie(ShapeId::D6, "B", {})};
    s.seed = 12;
    GameFlow f;
    f.newMatch(s);
    const std::vector<std::string> standard = f.labelTexts(0);
    bool switched = false;
    for (int turn = 0; turn < 8 && !switched; ++turn) {
        runUntilInput(f);
        if (f.canPick()) f.pick(0);
        runUntilInput(f);
        CHECK(f.labelTexts(0) == standard); // the picks see the standard faces
        f.roll();
        CHECK(f.labelTexts(0) == standard); // the roll starts with them
        // Just before and after die 0's label switch.
        const float swap = f.playback().swapTime(0);
        f.update((swap - 0.01f) / f.playbackSpeed);
        const std::vector<std::string> beforeSwitch = f.labelTexts(0);
        f.update(0.02f / f.playbackSpeed);
        const std::vector<std::string> afterSwitch = f.labelTexts(0);
        CHECK(beforeSwitch == standard);
        runUntilInput(f);
        CHECK(f.labelTexts(0) == afterSwitch);
        if (afterSwitch != standard) {
            switched = true;
            const sim::Pose top = f.dicePoses()[0];
            CHECK(shownText(f, 0, top) == f.match().currentRoll().valueOfDie[0]->displayScore().text);
        }
        if (f.canNextTurn()) f.nextTurn();
    }
    CHECK(switched);
}

// Level 5: dice show their settled values first; when a preset changed some
// die after it settled, an Applying step shows the change before scoring;
// otherwise scoring follows directly.
void testLevel5EffectStep() {
    GameSettings s;
    s.targetScore = 1e9;
    s.level = 5;
    s.loading = 0.6;
    s.dice = {standardDie(ShapeId::D6, "A", {}), standardDie(ShapeId::D8, "B", {}), standardDie(ShapeId::D12, "C", {})};
    s.seed = 21;
    GameFlow f;
    f.newMatch(s);
    int applied = 0, direct = 0;
    bool settledShown = true, finalShown = true, onlyWhenChanged = true;
    for (int turn = 0; turn < 40; ++turn) {
        runUntilInput(f);
        for (int pick = 0; pick < 2 && f.canPick(); ++pick) {
            const std::vector<DieIndex> free = f.match().freeDice();
            f.pick(free[static_cast<std::size_t>(turn) % free.size()]);
            runUntilInput(f);
        }
        runUntilInput(f);
        if (!f.canRoll()) break;
        f.roll();
        while (f.stage() == Stage::Rolling) f.update(kFrame);
        // Settling: every die shows the value it settled on.
        const RollRequest& r = f.match().currentRoll();
        for (std::size_t d = 0; d < 3; ++d)
            settledShown = settledShown && shownText(f, d, f.dicePoses()[d]) == r.settledValueOfDie[d]->displayScore().text;
        bool changed = false;
        for (std::size_t d = 0; d < 3; ++d) {
            const auto& before = r.settledFacesOfDie[d];
            const auto& after = f.match().faceValues(static_cast<DieIndex>(d));
            for (std::size_t k = 0; k < before.size(); ++k) changed = changed || before[k]->numberize() != after[k]->numberize();
        }
        f.update(f.timing.revealDelaySeconds + 1e-3f);
        if (f.stage() == Stage::Applying) {
            ++applied;
            onlyWhenChanged = onlyWhenChanged && changed;
            for (std::size_t d = 0; d < 3; ++d)
                finalShown = finalShown && shownText(f, d, f.dicePoses()[d]) == r.valueOfDie[d]->displayScore().text;
            CHECK(!f.valuesRevealed());
            f.update(f.timing.effectSeconds + 1e-3f);
        } else {
            ++direct;
            onlyWhenChanged = onlyWhenChanged && !changed;
        }
        CHECK(f.valuesRevealed());
        if (f.canNextTurn()) f.nextTurn();
    }
    CHECK(settledShown);
    CHECK(finalShown);
    CHECK(onlyWhenChanged);
    CHECK(applied > 3 && direct > 3);
    std::printf("  level 5: %d turns with a visible effect, %d without\n", applied, direct);
}

// Compact screens: the dice wait at grid spots, rolls spin them in place
// back onto those spots, and they still show the rolled values.
void testCompactFlow() {
    for (int level : {1, 5}) {
        GameSettings s;
        s.targetScore = 1e9;
        s.level = level;
        s.dice = {standardDie(ShapeId::D20, "A", {}), standardDie(ShapeId::D4, "B", {}), standardDie(ShapeId::D10, "C", {}),
                  standardDie(ShapeId::D6, "D", {})};
        s.seed = 40;
        GameFlow f;
        f.setCompact(true);
        f.newMatch(s);
        const std::vector<ShapeId> shapes{ShapeId::D20, ShapeId::D4, ShapeId::D10, ShapeId::D6};
        const std::vector<sim::Pose> grid = sim::gridLayout(f.rollConfig(), shapes);
        auto onGrid = [&] {
            bool ok = true;
            const auto poses = f.dicePoses();
            for (std::size_t d = 0; d < 4; ++d)
                ok = ok && std::fabs(poses[d].position.x - grid[d].position.x) < 1e-4f &&
                     std::fabs(poses[d].position.z - grid[d].position.z) < 1e-4f;
            return ok;
        };
        CHECK(onGrid());
        bool shown = true, grounded = true;
        for (int turn = 0; turn < 12; ++turn) {
            for (int pick = 0; pick < 2 && runUntilInput(f) && f.canPick(); ++pick) f.pick(f.match().freeDice().front());
            runUntilInput(f);
            if (!f.canRoll()) break;
            f.roll();
            runUntilInput(f);
            grounded = grounded && onGrid();
            for (std::size_t d = 0; d < 4; ++d)
                shown = shown && shownText(f, d, f.dicePoses()[d]) == f.match().currentRoll().valueOfDie[d]->displayScore().text;
            if (f.canNextTurn()) f.nextTurn();
        }
        CHECK(shown);
        CHECK(grounded);
    }
    // Switching modes moves dice at rest onto the grid.
    GameFlow g;
    GameSettings s;
    s.seed = 3;
    g.newMatch(s);
    const auto row = g.dicePoses();
    g.setCompact(true);
    const auto spots = sim::gridLayout(g.rollConfig(), {ShapeId::D6, ShapeId::D6});
    CHECK(std::fabs(g.dicePoses()[0].position.x - spots[0].position.x) < 1e-4f &&
          std::fabs(g.dicePoses()[0].position.z - spots[0].position.z) < 1e-4f);
    CHECK(std::fabs(row[0].position.z - spots[0].position.z) > 1.0f);
}

// Every shape at once, and the dice wait at their own resting heights.
void testSixShapesMatch() {
    GameSettings s;
    s.targetScore = 40;
    s.dice.clear();
    for (ShapeId id : kAllShapes) s.dice.push_back(standardDie(id, shapeName(id), {}));
    GameFlow f;
    const std::vector<sim::Pose> waiting = GameFlow::waitingPoses(f.rollConfig(), {kAllShapes.begin(), kAllShapes.end()});
    bool heights = true;
    for (std::size_t d = 0; d < waiting.size(); ++d)
        heights = heights && std::fabs(waiting[d].position.y - sim::shapeGeometry(kAllShapes[d]).restHeight()) < 1e-6f;
    CHECK(heights);
    bool humanPickedSecond = false;
    playAndReplay(s, {8, 9}, humanPickedSecond);
}

void testBotThinkingAndGuards() {
    GameFlow f;
    GameSettings s;
    s.seed = seedWithFirstPicker(kBotPlayer);
    f.newMatch(s);
    CHECK(f.stage() == Stage::BotThinking);
    CHECK(!f.canPick() && !f.canRoll() && !f.canNextTurn());
    bool threw = false;
    try {
        f.pick(0);
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        f.roll();
    } catch (const std::logic_error&) {
        threw = true;
    }
    CHECK(threw);

    f.update(f.timing.botThinkSeconds - 0.05f);
    CHECK(f.stage() == Stage::BotThinking);
    f.update(0.1f);
    CHECK(f.stage() == Stage::ReadyToRoll);
    CHECK(f.match().phase() == Phase::ReadyToRoll);
    CHECK(f.canRoll());

    // The human picks first: nothing happens until they do.
    GameFlow g;
    s.seed = seedWithFirstPicker(kHuman);
    g.newMatch(s);
    CHECK(g.stage() == Stage::HumanPick);
    g.update(10.0f);
    CHECK(g.stage() == Stage::HumanPick && g.canPick());
    g.pick(1);
    CHECK(g.match().dieOf(kHuman) == 1 && g.match().dieOf(kBotPlayer) == 0);

    bool rejected = false;
    try {
        GameSettings bad;
        bad.bot = "no-such-bot";
        g.newMatch(bad);
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    CHECK(rejected);
    CHECK(g.stage() == Stage::ReadyToRoll); // the running match is untouched
}

void testRollPacingAndScores() {
    GameFlow f;
    GameSettings s;
    s.seed = seedWithFirstPicker(kHuman, 5);
    f.newMatch(s);
    // Before the first roll the dice wait at the near edge.
    const std::vector<sim::Pose> waiting = GameFlow::waitingPoses(f.rollConfig(), {ShapeId::D6, ShapeId::D6});
    bool atWaiting = true;
    for (std::size_t d = 0; d < 2; ++d) atWaiting = atWaiting && nearPose(f.dicePoses()[d], waiting[d]);
    CHECK(atWaiting);

    f.pick(0);
    f.roll();
    CHECK(f.stage() == Stage::Rolling);
    CHECK(!f.playback().empty());
    // The roll starts exactly where the dice lie, numbers included, and each
    // die switches to its new labels only once it has turned well over
    // (mid-tumble), never at the start.
    bool fromRest = true, swapMidTumble = true, travelled = false;
    const sim::Trajectory& traj = f.playback().roll().trajectory;
    for (std::size_t d = 0; d < 2; ++d) {
        fromRest = fromRest && nearPose(f.dicePoses()[d], waiting[d], 1e-6f);
        const float swap = f.playback().swapTime(d);
        const sim::Quatf& q0 = traj.at(0, d).orientation;
        const sim::Quatf q = traj.sample(swap, d).orientation;
        const float turned = 2 * std::acos(std::fmin(1.0f, std::fabs(q0.x * q.x + q0.y * q.y + q0.z * q.z + q0.w * q.w)));
        swapMidTumble = swapMidTumble && swap > 0 && (turned > 2.0f || swap == traj.duration() / 2);
        const sim::Vec3f a = traj.at(0, d).position, b = traj.final(d).position;
        travelled = travelled || std::hypot(b.x - a.x, b.z - a.z) > 1.0f;
    }
    CHECK(fromRest);
    CHECK(swapMidTumble);
    CHECK(travelled);

    // Playback runs at playbackSpeed: the roll lasts duration / speed.
    const float wall = f.playback().roll().trajectory.duration() / f.playbackSpeed;
    f.update(wall * 0.5f);
    CHECK(f.stage() == Stage::Rolling && !f.valuesRevealed());
    f.update(wall * 0.5f + 1e-3f);
    CHECK(f.stage() == Stage::Settling && !f.valuesRevealed());
    CHECK(f.displayedScore(kHuman) == 0 && f.match().score(kHuman) == 0);

    f.update(f.timing.revealDelaySeconds);
    CHECK(f.valuesRevealed());
    const double total = f.match().score(kHuman);
    CHECK(total >= 1 && total <= 6);
    // Scores count up smoothly from the old total to the new one.
    double last = f.displayedScore(kHuman);
    CHECK(last < total);
    bool monotonic = true;
    for (float t = 0; t < f.timing.scoreCountSeconds; t += kFrame) {
        f.update(kFrame);
        const double now = f.displayedScore(kHuman);
        monotonic = monotonic && now >= last && now <= total;
        last = now;
    }
    CHECK(monotonic);
    f.update(kFrame);
    CHECK(f.displayedScore(kHuman) == total);

    // Next turn: the dice stay where they landed, and the next roll starts
    // from there.
    CHECK(f.canNextTurn());
    if (!f.canNextTurn()) return;
    const std::vector<sim::Pose> landed = f.dicePoses();
    auto atLanded = [&] {
        bool same = true;
        for (std::size_t d = 0; d < 2; ++d) same = same && nearPose(f.dicePoses()[d], landed[d]);
        return same;
    };
    f.nextTurn();
    CHECK(atLanded());
    CHECK(f.displayedScore(kHuman) == total);
    if (!runUntilInput(f)) return;
    CHECK(atLanded());
    if (f.canPick()) f.pick(0);
    if (!runUntilInput(f) || !f.canRoll()) return;
    CHECK(atLanded());
    f.roll();
    CHECK(atLanded()); // the roll starts where they lay, numbers included

    // Abandoning mid-roll for a new match: the dice rest where that roll
    // would have landed.
    std::vector<sim::Pose> willLand;
    for (std::size_t d = 0; d < 2; ++d)
        willLand.push_back(f.playback().visualPoseAt(f.playback().roll().trajectory.duration(), d));
    f.update(0.1f);
    CHECK(f.stage() == Stage::Rolling);
    f.newMatch(s);
    bool kept = true;
    for (std::size_t d = 0; d < 2; ++d) kept = kept && nearPose(f.dicePoses()[d], willLand[d]);
    CHECK(kept);
}

void testDeterministic() {
    // Same seed and inputs, same match, whatever the frame rate.
    auto play = [](float frame) {
        GameFlow f;
        GameSettings s;
        s.seed = 99;
        s.targetScore = 15;
        f.newMatch(s);
        while (f.stage() != Stage::GameOver) {
            if (f.canPick()) f.pick(0);
            else if (f.canRoll()) f.roll();
            else if (f.canNextTurn()) f.nextTurn();
            else f.update(frame);
        }
        return f.match().history();
    };
    const auto a = play(1.0f / 30), b = play(1.0f / 144);
    bool same = a.size() == b.size();
    for (std::size_t i = 0; same && i < a.size(); ++i)
        same = a[i].throwSeed == b[i].throwSeed && a[i].scoresAfter == b[i].scoresAfter;
    CHECK(same);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"full match matches rules", testFullMatchMatchesRules},
        {"four dice match", testFourDiceMatch},
        {"six shapes match", testSixShapesMatch},
        {"levels through the flow", testLevelsThroughFlow},
        {"faces switch mid-roll", testFacesSwitchMidRoll},
        {"level 5 effect step", testLevel5EffectStep},
        {"compact flow", testCompactFlow},
        {"bot thinking and guards", testBotThinkingAndGuards},
        {"roll pacing and scores", testRollPacingAndScores},
        {"deterministic", testDeterministic},
    };
    for (const auto& [name, fn] : tests) {
        const int before = g_failures;
        fn();
        std::printf("%-30s %s\n", name, g_failures == before ? "ok" : "FAILED");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
