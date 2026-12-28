#include "dice/app/game_flow.h"

#include <chrono>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "dice/core/value.h"
#include "dice/sim/d6_labels.h"

namespace dice::app {

namespace {

// Pip count to show for a value rolled on a standard D6.
int d6Pips(const Value& v) {
    const auto* iv = dynamic_cast<const IntValue*>(&v);
    if (!iv || iv->get() < 1 || iv->get() > 6) throw std::runtime_error("D6 value must be an integer 1..6");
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

GameFlow::GameFlow(const sim::RollConfig& rollConfig) : simulator_(rollConfig) {}

std::vector<sim::Pose> GameFlow::waitingPoses(const sim::RollConfig& c) {
    std::vector<sim::Pose> poses(kNumDice);
    for (std::size_t i = 0; i < poses.size(); ++i) {
        const float slot = static_cast<float>(i) - static_cast<float>(kNumDice - 1) / 2;
        poses[i].position = {slot * 2.4f, c.dieEdge / 2, c.trayHalfDepth - 1.5f};
    }
    return poses;
}

void GameFlow::newMatch(const GameSettings& settings) {
    std::unique_ptr<Bot> bot = makeBot(settings.bot);
    if (!bot) throw std::invalid_argument("GameFlow: unknown bot '" + settings.bot + "'");
    // Dice glide back from wherever the last match left them.
    std::vector<sim::Pose> from = match_ ? dicePoses() : waitingPoses(rollConfig());

    settings_ = settings;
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
    returnFrom_ = std::move(from);
    returnTime_ = 0;
    startTurn();
}

void GameFlow::startTurn() {
    match_->startTurn();
    enter(match_->firstPicker() == kHuman ? Stage::HumanPick : Stage::BotThinking);
}

void GameFlow::enter(Stage s) {
    stage_ = s;
    stageTime_ = 0;
}

void GameFlow::pick(DieIndex die) {
    if (!canPick()) throw std::logic_error(std::string("GameFlow::pick in stage ") + stageName(stage_));
    match_->pick(kHuman, die);
    enter(Stage::ReadyToRoll);
}

void GameFlow::roll() {
    if (!canRoll()) throw std::logic_error(std::string("GameFlow::roll in stage ") + stageName(stage_));
    const RollRequest& request = match_->roll();
    std::vector<int> pips;
    std::vector<ShapeId> shapes;
    for (DieIndex d = 0; d < kNumDice; ++d) {
        pips.push_back(d6Pips(*request.valueOfDie[d]));
        shapes.push_back(match_->die(d).shape);
    }
    const auto start = std::chrono::steady_clock::now();
    sim::RollResult result = simulator_.simulate(request.throwSeed, shapes);
    simMilliseconds_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    auto labels = sim::d6LabelRotations(result, pips, request.throwSeed);
    liftFrom_ = dicePoses();
    playback_ = sim::RollPlayback(std::move(result), std::move(labels));
    enter(Stage::Lifting);
}

void GameFlow::nextTurn() {
    if (!canNextTurn()) throw std::logic_error(std::string("GameFlow::nextTurn in stage ") + stageName(stage_));
    returnFrom_ = dicePoses();
    returnTime_ = 0;
    match_->nextTurn();
    startTurn();
}

void GameFlow::setRollConfig(const sim::RollConfig& config) { simulator_ = sim::RollSimulator(config); }

void GameFlow::update(float seconds) {
    if (!match_ || seconds <= 0) return;
    stageTime_ += seconds;
    scoreTime_ += seconds;
    returnTime_ += seconds;
    switch (stage_) {
    case Stage::BotThinking:
        if (stageTime_ >= timing.botThinkSeconds) {
            match_->pick(kBotPlayer, bot_->choose(*match_, kBotPlayer, botRng_));
            enter(Stage::ReadyToRoll);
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

double GameFlow::displayedScore(PlayerIndex p) const {
    if (!match_) return 0;
    const float t = timing.scoreCountSeconds > 0 ? scoreTime_ / timing.scoreCountSeconds : 1;
    if (t >= 1) return match_->score(p);
    return scoreFrom_[p] + (match_->score(p) - scoreFrom_[p]) * smoothstep01(t);
}

std::vector<sim::Pose> GameFlow::dicePoses() const {
    const std::vector<sim::Pose> waiting = waitingPoses(rollConfig());
    std::vector<sim::Pose> poses(kNumDice);
    switch (stage_) {
    case Stage::BotThinking:
    case Stage::HumanPick:
    case Stage::ReadyToRoll: {
        const float t = timing.returnSeconds > 0 ? returnTime_ / timing.returnSeconds : 1;
        for (std::size_t i = 0; i < poses.size(); ++i) {
            if (t >= 1 || returnFrom_.size() != poses.size()) {
                poses[i] = waiting[i];
                continue;
            }
            // A die hops in proportion to how far it travels.
            const sim::Vec3f& a = returnFrom_[i].position;
            const sim::Vec3f& b = waiting[i].position;
            const float dist = std::hypot(a.x - b.x, a.z - b.z);
            poses[i] = blend(returnFrom_[i], waiting[i], t, std::fmin(1.5f, 0.25f * dist));
        }
        break;
    }
    case Stage::Lifting: {
        const float t = timing.liftSeconds > 0 ? stageTime_ / timing.liftSeconds : 1;
        for (std::size_t i = 0; i < poses.size(); ++i) {
            const sim::Pose& from = i < liftFrom_.size() ? liftFrom_[i] : waiting[i];
            poses[i] = blend(from, playback_.visualPoseAt(0, i), t, 0);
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
