#include "dice/app/game_flow.h"

#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "dice/core/value.h"
#include "dice/sim/labels.h"

namespace dice::app {

namespace {

// The face label that shows a rolled value. Standard dice label their faces
// with their integer values.
int labelOf(const Value& v) {
    const auto* iv = dynamic_cast<const IntValue*>(&v);
    if (!iv) throw std::runtime_error("only integer values can be shown on a die");
    return static_cast<int>(iv->get());
}

float smoothstep01(float t) {
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return t * t * (3 - 2 * t);
}

sim::Quatf slerp(const sim::Quatf& a, sim::Quatf b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0) {
        b = {-b.x, -b.y, -b.z, -b.w};
        d = -d;
    }
    float wa = 1 - t, wb = t;
    if (d < 0.9995f) {
        const float angle = std::acos(d);
        const float s = std::sin(angle);
        wa = std::sin((1 - t) * angle) / s;
        wb = std::sin(t * angle) / s;
    }
    sim::Quatf q{wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z, wa * a.w + wb * b.w};
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return {q.x / n, q.y / n, q.z / n, q.w / n};
}

// Eased move from a to b; `arc` lifts the midpoint so a die hops rather than
// sliding through the other one.
sim::Pose blend(const sim::Pose& a, const sim::Pose& b, float t, float arc) {
    const float e = smoothstep01(t);
    sim::Pose p;
    p.position = {a.position.x + (b.position.x - a.position.x) * e,
                  a.position.y + (b.position.y - a.position.y) * e + arc * 4 * e * (1 - e),
                  a.position.z + (b.position.z - a.position.z) * e};
    p.orientation = slerp(a.orientation, b.orientation, e);
    return p;
}

} // namespace

const char* stageName(GameFlow::Stage s) {
    switch (s) {
    case GameFlow::Stage::BotThinking: return "BotThinking";
    case GameFlow::Stage::HumanPick: return "HumanPick";
    case GameFlow::Stage::ReadyToRoll: return "ReadyToRoll";
    case GameFlow::Stage::Lifting: return "Lifting";
    case GameFlow::Stage::Rolling: return "Rolling";
    case GameFlow::Stage::Settling: return "Settling";
    case GameFlow::Stage::Revealed: return "Revealed";
    case GameFlow::Stage::GameOver: return "GameOver";
    }
    return "?";
}

GameFlow::GameFlow(const sim::RollConfig& rollConfig)
    : simulator_(rollConfig), restPoses_(waitingPoses(rollConfig, shapes())) {}

std::vector<ShapeId> GameFlow::shapes() const {
    std::vector<ShapeId> out;
    for (const DieSpec& d : settings_.dice) out.push_back(d.shape);
    return out;
}

std::vector<sim::Pose> GameFlow::waitingPoses(const sim::RollConfig& c, const std::vector<ShapeId>& shapes) {
    // The throw's layout: one row, or two from four dice on.
    const std::size_t n = shapes.size();
    const std::size_t frontCount = n <= 3 ? n : (n + 1) / 2;
    const float spacing = n <= 2 ? 2.4f : 2.6f;
    std::vector<sim::Pose> poses(n);
    for (std::size_t i = 0; i < n; ++i) {
        const bool back = i >= frontCount;
        const std::size_t inRow = back ? n - frontCount : frontCount;
        const float slot = static_cast<float>(back ? i - frontCount : i) - static_cast<float>(inRow - 1) / 2;
        const float height = sim::shapeGeometry(shapes[i]).restHeight() * c.dieEdge;
        poses[i].position = {slot * spacing, height, c.trayHalfDepth - (back ? 3.5f : 1.5f)};
    }
    return poses;
}

void GameFlow::newMatch(const GameSettings& settings) {
    std::unique_ptr<Bot> bot = makeBot(settings.bot);
    if (!bot) throw std::invalid_argument("GameFlow: unknown bot '" + settings.bot + "'");
    // The dice stay where the last match left them (where they will land,
    // if it was abandoned mid-roll), unless there are now more or fewer.
    const std::vector<ShapeId> oldShapes = shapes();
    restPoses_ = landedPoses();

    settings_ = settings;
    if (shapes() != oldShapes) restPoses_ = waitingPoses(rollConfig(), shapes());
    MatchConfig config;
    config.seed = settings.seed;
    config.targetScore = settings.targetScore;
    config.dice = settings.dice;
    match_ = std::make_unique<Match>(std::move(config));
    bot_ = std::move(bot);
    // Same derivation as dice_cli, so a seed plays out the same way there.
    botRng_ = Rng(deriveSeed(settings.seed, stream::kBot, static_cast<uint64_t>(kBotPlayer)));
    playback_ = {};
    scoreFrom_ = {};
    scoreTime_ = timing.scoreCountSeconds;
    startTurn();
}

void GameFlow::startTurn() {
    match_->startTurn();
    enterPickOrRoll();
}

void GameFlow::enterPickOrRoll() {
    if (match_->phase() == Phase::AwaitingPick)
        enter(match_->currentPicker() == kHuman ? Stage::HumanPick : Stage::BotThinking);
    else
        enter(Stage::ReadyToRoll);
}

void GameFlow::enter(Stage s) {
    stage_ = s;
    stageTime_ = 0;
}

void GameFlow::pick(DieIndex die) {
    if (!canPick()) throw std::logic_error(std::string("GameFlow::pick in stage ") + stageName(stage_));
    match_->pick(kHuman, die);
    enterPickOrRoll();
}

void GameFlow::roll() {
    if (!canRoll()) throw std::logic_error(std::string("GameFlow::roll in stage ") + stageName(stage_));
    const RollRequest& request = match_->roll();
    std::vector<int> labels;
    for (const ValuePtr& v : request.valueOfDie) labels.push_back(labelOf(*v));
    const std::vector<ShapeId> diceShapes = shapes();
    const auto start = std::chrono::steady_clock::now();
    sim::RollResult result = simulator_.simulate(request.throwSeed, diceShapes);
    simMilliseconds_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    auto rotations = sim::labelRotations(result, diceShapes, labels, request.throwSeed);
    liftFrom_ = dicePoses();
    playback_ = sim::RollPlayback(std::move(result), std::move(rotations));
    enter(Stage::Lifting);
}

void GameFlow::nextTurn() {
    if (!canNextTurn()) throw std::logic_error(std::string("GameFlow::nextTurn in stage ") + stageName(stage_));
    restPoses_ = landedPoses();
    match_->nextTurn();
    startTurn();
}

void GameFlow::setRollConfig(const sim::RollConfig& config) { simulator_ = sim::RollSimulator(config); }

void GameFlow::update(float seconds) {
    if (!match_ || seconds <= 0) return;
    stageTime_ += seconds;
    scoreTime_ += seconds;
    switch (stage_) {
    case Stage::BotThinking:
        if (stageTime_ >= timing.botThinkSeconds) {
            match_->pick(kBotPlayer, bot_->choose(*match_, kBotPlayer, botRng_));
            enterPickOrRoll();
        }
        break;
    case Stage::Lifting:
        if (stageTime_ >= timing.liftSeconds) enter(Stage::Rolling);
        break;
    case Stage::Rolling:
        playback_.advance(seconds * playbackSpeed);
        if (playback_.finished()) enter(Stage::Settling);
        break;
    case Stage::Settling:
        if (stageTime_ >= timing.revealDelaySeconds) {
            for (PlayerIndex p = 0; p < kNumPlayers; ++p) scoreFrom_[p] = match_->score(p);
            scoreTime_ = 0;
            match_->reveal();
            enter(match_->phase() == Phase::GameOver ? Stage::GameOver : Stage::Revealed);
        }
        break;
    case Stage::HumanPick:
    case Stage::ReadyToRoll:
    case Stage::Revealed:
    case Stage::GameOver:
        break;
    }
}

bool GameFlow::dieInPlay(DieIndex die) const {
    if (!match_) return true;
    switch (stage_) {
    case Stage::BotThinking:
    case Stage::HumanPick:
        return true;
    case Stage::ReadyToRoll:
    case Stage::Lifting:
    case Stage::Rolling:
    case Stage::Settling:
    case Stage::Revealed:
    case Stage::GameOver:
        break;
    }
    return die == match_->dieOf(kHuman) || die == match_->dieOf(kBotPlayer);
}

double GameFlow::displayedScore(PlayerIndex p) const {
    if (!match_) return 0;
    const float t = timing.scoreCountSeconds > 0 ? scoreTime_ / timing.scoreCountSeconds : 1;
    if (t >= 1) return match_->score(p);
    return scoreFrom_[p] + (match_->score(p) - scoreFrom_[p]) * smoothstep01(t);
}

std::vector<sim::Pose> GameFlow::landedPoses() const {
    const bool rolled = stage_ == Stage::Lifting || stage_ == Stage::Rolling || stage_ == Stage::Settling ||
                        stage_ == Stage::Revealed || stage_ == Stage::GameOver;
    if (!match_ || !rolled || playback_.empty()) return restPoses_;
    std::vector<sim::Pose> poses(playback_.numDice());
    const float end = playback_.roll().trajectory.duration();
    for (std::size_t i = 0; i < poses.size(); ++i) poses[i] = playback_.visualPoseAt(end, i);
    return poses;
}

std::vector<sim::Pose> GameFlow::dicePoses() const {
    if (!match_) return restPoses_;
    std::vector<sim::Pose> poses(static_cast<std::size_t>(match_->numDice()));
    switch (stage_) {
    case Stage::BotThinking:
    case Stage::HumanPick:
    case Stage::ReadyToRoll:
        return restPoses_;
    case Stage::Lifting: {
        // Scooped up along an arc that grows with the distance, so a die
        // doesn't slide through the other one on its way to the throw.
        const float t = timing.liftSeconds > 0 ? stageTime_ / timing.liftSeconds : 1;
        for (std::size_t i = 0; i < poses.size(); ++i) {
            const sim::Pose& from = i < liftFrom_.size() ? liftFrom_[i] : restPoses_[i];
            const sim::Pose to = playback_.visualPoseAt(0, i);
            const float dist = std::hypot(to.position.x - from.position.x, to.position.z - from.position.z);
            poses[i] = blend(from, to, t, std::fmin(1.5f, 0.2f * dist));
        }
        break;
    }
    case Stage::Rolling:
    case Stage::Settling:
    case Stage::Revealed:
    case Stage::GameOver:
        for (std::size_t i = 0; i < poses.size(); ++i) poses[i] = playback_.visualPose(i);
        break;
    }
    return poses;
}

} // namespace dice::app
