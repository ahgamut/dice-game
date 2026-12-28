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

} // namespace

const char* stageName(GameFlow::Stage s) {
    switch (s) {
    case GameFlow::Stage::BotThinking: return "BotThinking";
    case GameFlow::Stage::HumanPick: return "HumanPick";
    case GameFlow::Stage::ReadyToRoll: return "ReadyToRoll";
    case GameFlow::Stage::Rolling: return "Rolling";
    case GameFlow::Stage::Settling: return "Settling";
    case GameFlow::Stage::Applying: return "Applying";
    case GameFlow::Stage::Revealed: return "Revealed";
    case GameFlow::Stage::GameOver: return "GameOver";
    }
    return "?";
}

GameFlow::GameFlow(const sim::RollConfig& rollConfig)
    : simulator_(rollConfig), rest_(waitingDice(rollConfig, shapes())) {}

std::vector<ShapeId> GameFlow::shapes() const {
    std::vector<ShapeId> out;
    for (const DieSpec& d : settings_.dice) out.push_back(d.shape);
    return out;
}

std::vector<sim::Pose> GameFlow::waitingPoses(const sim::RollConfig& c, const std::vector<ShapeId>& shapes) {
    return sim::restingLayout(c, shapes);
}

std::vector<GameFlow::RestingDie> GameFlow::waitingDice(const sim::RollConfig& c, const std::vector<ShapeId>& shapes) {
    std::vector<RestingDie> dice;
    for (const sim::Pose& p : sim::restingLayout(c, shapes)) dice.push_back({p, sim::Quatf{}});
    return dice;
}

void GameFlow::newMatch(const GameSettings& settings) {
    std::unique_ptr<Bot> bot = makeBot(settings.bot);
    if (!bot) throw std::invalid_argument("GameFlow: unknown bot '" + settings.bot + "'");
    // The dice stay where the last match left them (where they will land,
    // if it was abandoned mid-roll), unless there are now more or fewer.
    const std::vector<ShapeId> oldShapes = shapes();
    rest_ = landedDice();

    settings_ = settings;
    if (shapes() != oldShapes) rest_ = waitingDice(rollConfig(), shapes());
    if (compact_) moveRestToGrid();
    MatchConfig config;
    config.seed = settings.seed;
    config.targetScore = settings.targetScore;
    config.dice = settings.dice;
    config.level = settings.level;
    config.loading = settings.loading;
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
    // New faces take effect in the roll; until each die's label switch it
    // keeps showing these.
    textsBeforeRoll_.clear();
    for (std::size_t d = 0; d < settings_.dice.size(); ++d) textsBeforeRoll_.push_back(labelTexts(d));
    const RollRequest& request = match_->roll();
    // The relabeling puts the rolled face on top: face k is painted where
    // the standard die shows value lo + k, so ask for that standard value.
    const std::vector<ShapeId> diceShapes = shapes();
    std::vector<int> labels;
    for (std::size_t d = 0; d < diceShapes.size(); ++d) {
        const int face = request.faceOfDie[d];
        const int lo = diceShapes[d] == ShapeId::D10 ? 0 : 1;
        labels.push_back(face >= 0 ? lo + face : labelOf(*request.valueOfDie[d]));
    }
    // The dice roll on from where they lie, showing their current labels
    // until each is tumbling fast enough to switch to the new ones unseen.
    std::vector<sim::Pose> start;
    std::vector<sim::Quatf> startLabels;
    for (const RestingDie& d : rest_) {
        start.push_back(d.physical);
        startLabels.push_back(d.labels);
    }
    const auto clock = std::chrono::steady_clock::now();
    sim::RollResult result = compact_ ? sim::spinInPlace(rollConfig(), request.throwSeed, diceShapes, start,
                                                         sim::gridLayout(rollConfig(), diceShapes))
                                      : simulator_.simulateFrom(request.throwSeed, diceShapes, start);
    simMilliseconds_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - clock).count();
    auto rotations = sim::labelRotations(result, diceShapes, labels, request.throwSeed);
    std::vector<float> swapTimes;
    for (std::size_t i = 0; i < diceShapes.size(); ++i) swapTimes.push_back(sim::relabelTime(result.trajectory, i));
    playback_ = sim::RollPlayback(std::move(result), std::move(rotations), std::move(startLabels), std::move(swapTimes));
    enter(Stage::Rolling);
}

void GameFlow::nextTurn() {
    if (!canNextTurn()) throw std::logic_error(std::string("GameFlow::nextTurn in stage ") + stageName(stage_));
    rest_ = landedDice();
    if (compact_) moveRestToGrid();
    match_->nextTurn();
    startTurn();
}

void GameFlow::setRollConfig(const sim::RollConfig& config) { simulator_ = sim::RollSimulator(config); }

bool GameFlow::atRest() const {
    return !match_ || (stage_ != Stage::Rolling && stage_ != Stage::Settling && stage_ != Stage::Applying &&
                       stage_ != Stage::Revealed && stage_ != Stage::GameOver);
}

void GameFlow::moveRestToGrid() {
    const std::vector<sim::Pose> grid = sim::gridLayout(rollConfig(), shapes());
    for (std::size_t i = 0; i < rest_.size() && i < grid.size(); ++i) rest_[i].physical.position = grid[i].position;
}

void GameFlow::setCompact(bool compact) {
    if (compact == compact_) return;
    compact_ = compact;
    // Dice lying still go to their spots now (after a roll, at the next turn).
    if (compact_ && atRest()) moveRestToGrid();
}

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
    case Stage::Rolling:
        playback_.advance(seconds * playbackSpeed);
        if (playback_.finished()) enter(Stage::Settling);
        break;
    case Stage::Settling:
        if (stageTime_ >= timing.revealDelaySeconds) {
            if (facesChangedAfterSettling()) enter(Stage::Applying);
            else reveal();
        }
        break;
    case Stage::Applying:
        if (stageTime_ >= timing.effectSeconds) reveal();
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
    case Stage::Rolling:
    case Stage::Settling:
    case Stage::Applying:
    case Stage::Revealed:
    case Stage::GameOver:
        break;
    }
    return die == match_->dieOf(kHuman) || die == match_->dieOf(kBotPlayer);
}

bool GameFlow::facesChangedAfterSettling() const {
    const RollRequest& r = match_->currentRoll();
    for (DieIndex d = 0; d < match_->numDice(); ++d) {
        const auto& before = r.settledFacesOfDie[static_cast<std::size_t>(d)];
        const auto& after = match_->faceValues(d);
        for (std::size_t f = 0; f < before.size() && f < after.size(); ++f)
            if (before[f]->numberize() != after[f]->numberize()) return true;
    }
    return false;
}

void GameFlow::reveal() {
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) scoreFrom_[p] = match_->score(p);
    scoreTime_ = 0;
    match_->reveal();
    enter(match_->phase() == Phase::GameOver ? Stage::GameOver : Stage::Revealed);
}

double GameFlow::displayedScore(PlayerIndex p) const {
    if (!match_) return 0;
    const float t = timing.scoreCountSeconds > 0 ? scoreTime_ / timing.scoreCountSeconds : 1;
    if (t >= 1) return match_->score(p);
    return scoreFrom_[p] + (match_->score(p) - scoreFrom_[p]) * smoothstep01(t);
}

std::vector<std::string> GameFlow::labelTexts(std::size_t die) const {
    if (stage_ == Stage::Rolling && die < textsBeforeRoll_.size() && playback_.time() < playback_.swapTime(die))
        return textsBeforeRoll_[die];
    const ShapeId shape = settings_.dice[die].shape;
    const sim::ShapeGeometry& g = sim::shapeGeometry(shape);
    // Rolling (after the switch) and Settling show the faces as they settled.
    const bool settledView = match_ && (stage_ == Stage::Rolling || stage_ == Stage::Settling) &&
                             die < match_->currentRoll().settledFacesOfDie.size();
    const std::vector<ValuePtr>& faces =
        settledView ? match_->currentRoll().settledFacesOfDie[die]
                    : (match_ ? match_->faceValues(static_cast<DieIndex>(die)) : standardFaces(shape).values);
    std::vector<std::string> texts;
    for (std::size_t r = 0; r < g.readings.size(); ++r) {
        const auto face = static_cast<std::size_t>(sim::faceOfReading(g, static_cast<int>(r)));
        texts.push_back(face < faces.size() ? faces[face]->displayScore().text : std::string());
    }
    return texts;
}

std::vector<GameFlow::RestingDie> GameFlow::landedDice() const {
    const bool rolled = stage_ == Stage::Rolling || stage_ == Stage::Settling || stage_ == Stage::Applying ||
                        stage_ == Stage::Revealed ||
                        stage_ == Stage::GameOver;
    if (!match_ || !rolled || playback_.empty()) return rest_;
    std::vector<RestingDie> dice;
    for (std::size_t i = 0; i < playback_.numDice(); ++i)
        dice.push_back({playback_.roll().trajectory.final(i), playback_.finalLabels(i)});
    return dice;
}

std::vector<sim::Pose> GameFlow::dicePoses() const {
    std::vector<sim::Pose> poses;
    const bool rolling = match_ && (stage_ == Stage::Rolling || stage_ == Stage::Settling || stage_ == Stage::Applying ||
                                    stage_ == Stage::Revealed || stage_ == Stage::GameOver);
    if (rolling) {
        for (std::size_t i = 0; i < playback_.numDice(); ++i) poses.push_back(playback_.visualPose(i));
        return poses;
    }
    for (const RestingDie& d : rest_) {
        sim::Pose p = d.physical;
        p.orientation = p.orientation * d.labels;
        poses.push_back(p);
    }
    return poses;
}

} // namespace dice::app
