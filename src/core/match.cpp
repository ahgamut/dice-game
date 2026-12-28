#include "dice/core/match.h"

#include <stdexcept>

#include "dice/core/variates.h"
#include <string>
#include <utility>

namespace dice {

const char* phaseName(Phase p) {
    switch (p) {
    case Phase::TurnStart: return "TurnStart";
    case Phase::AwaitingPick: return "AwaitingPick";
    case Phase::ReadyToRoll: return "ReadyToRoll";
    case Phase::Rolling: return "Rolling";
    case Phase::Revealed: return "Revealed";
    case Phase::GameOver: return "GameOver";
    }
    return "?";
}

PlayerIndex CoinFlipTurnStart::chooseFirstPicker(const Match&, Rng& rng) {
    return rng.coin() ? 1 : 0;
}

Match::Match(MatchConfig config, std::unique_ptr<TurnStartPolicy> turnStart)
    : config_(std::move(config)), turnStart_(std::move(turnStart)) {
    if (numDice() < kMinDice || numDice() > kMaxDice)
        throw std::invalid_argument("Match: needs " + std::to_string(kMinDice) + ".." + std::to_string(kMaxDice) +
                                    " dice, got " + std::to_string(numDice()));
    for (const auto& d : config_.dice) {
        if (!d.distribution) throw std::invalid_argument("Match: die without a distribution");
    }
    if (!turnStart_) throw std::invalid_argument("Match: null TurnStartPolicy");
    if (config_.level < kMinLevel || config_.level > kMaxLevel)
        throw std::invalid_argument("Match: no level " + std::to_string(config_.level));
    if (config_.level == 1) {
        // The dice's own distributions; their faces are the listed outcomes
        // (none for distributions without a small finite support).
        for (const DieSpec& d : config_.dice) {
            DieFaces f;
            for (const WeightedValue& wv : d.distribution->finiteSupport()) {
                f.values.push_back(wv.value);
                f.weights.push_back(wv.probability);
            }
            faces_.push_back(std::move(f));
        }
    } else {
        std::vector<ShapeId> shapes;
        for (const DieSpec& d : config_.dice) shapes.push_back(d.shape);
        schedule_ = std::make_unique<LevelSchedule>(config_.level, config_.seed, std::move(shapes), config_.loading);
        faces_ = schedule_->turn(1);
    }
}

double Match::visibleMean(DieIndex d) const {
    const auto& values = faceValues(d);
    if (config_.level == 1 || values.empty()) return die(d).distribution->mean();
    double sum = 0;
    for (const ValuePtr& v : values) sum += v->numberize();
    return sum / static_cast<double>(values.size());
}

void Match::require(Phase expected, const char* action) const {
    if (phase_ != expected) {
        throw std::logic_error(std::string("Match::") + action + " called in phase " + phaseName(phase_) +
                               ", expected " + phaseName(expected));
    }
}

void Match::startTurn() {
    require(Phase::TurnStart, "startTurn");
    Rng rng(deriveSeed(config_.seed, stream::kTurnStart, static_cast<uint64_t>(turn_)));
    const PlayerIndex first = turnStart_->chooseFirstPicker(*this, rng);
    if (first < 0 || first >= kNumPlayers) throw std::logic_error("TurnStartPolicy returned invalid player");
    firstPicker_ = first;
    picksMade_ = 0;
    phase_ = Phase::AwaitingPick;
}

bool Match::isFree(DieIndex d) const {
    if (d < 0 || d >= numDice()) return false;
    return phase_ != Phase::AwaitingPick || picksMade_ == 0 || dieOfPlayer_[firstPicker_] != d;
}

std::vector<DieIndex> Match::freeDice() const {
    std::vector<DieIndex> out;
    for (DieIndex d = 0; d < numDice(); ++d)
        if (isFree(d)) out.push_back(d);
    return out;
}

void Match::pick(PlayerIndex player, DieIndex die) {
    require(Phase::AwaitingPick, "pick");
    if (player != currentPicker()) throw std::logic_error("Match::pick: not this player's pick");
    if (die < 0 || die >= numDice()) throw std::logic_error("Match::pick: invalid die");
    if (!isFree(die)) throw std::logic_error("Match::pick: die already taken");
    dieOfPlayer_[player] = die;
    ++picksMade_;
    if (picksMade_ == 1) {
        // The second player chooses from what's left, unless there's no choice.
        const std::vector<DieIndex> rest = freeDice();
        if (rest.size() > 1) return;
        dieOfPlayer_[otherPlayer(player)] = rest.front();
        ++picksMade_;
    }
    phase_ = Phase::ReadyToRoll;
}

const RollRequest& Match::roll() {
    require(Phase::ReadyToRoll, "roll");
    const auto t = static_cast<uint64_t>(turn_);
    Rng valueRng(deriveSeed(config_.seed, stream::kValues, t));
    roll_.turn = turn_;
    roll_.throwSeed = deriveSeed(config_.seed, stream::kThrow, t);
    // In die order from one stream: die d's value doesn't depend on how many
    // dice come after it.
    roll_.valueOfDie.clear();
    roll_.faceOfDie.clear();
    // This turn's faces and weights take effect now, after the picks.
    if (schedule_) faces_ = schedule_->turn(turn_);
    for (std::size_t d = 0; d < config_.dice.size(); ++d) {
        const DieFaces& f = faces_[d];
        if (!schedule_) {
            // Level 1: the die's own distribution, as it always was.
            ValuePtr v = config_.dice[d].distribution->sample(valueRng);
            int face = -1;
            for (std::size_t i = 0; i < f.values.size() && face < 0; ++i)
                if (f.values[i]->numberize() == v->numberize()) face = static_cast<int>(i);
            roll_.valueOfDie.push_back(std::move(v));
            roll_.faceOfDie.push_back(face);
            continue;
        }
        // A face by its (hidden) weight; fair faces draw like level 1.
        const std::size_t face = f.uniform ? static_cast<std::size_t>(valueRng.below(f.values.size()))
                                           : categoricalVariate(valueRng, f.weights);
        roll_.valueOfDie.push_back(f.values[face]);
        roll_.faceOfDie.push_back(static_cast<int>(face));
    }
    roll_.dieOfPlayer = dieOfPlayer_;
    phase_ = Phase::Rolling;
    return roll_;
}

void Match::reveal() {
    require(Phase::Rolling, "reveal");
    for (PlayerIndex p = 0; p < kNumPlayers; ++p)
        scores_[p] += roll_.valueOfDie[static_cast<std::size_t>(dieOfPlayer_[p])]->numberize();

    std::vector<std::vector<ValuePtr>> faces;
    for (const DieFaces& f : faces_) faces.push_back(f.values);
    history_.push_back(TurnRecord{turn_, firstPicker_, dieOfPlayer_, roll_.throwSeed, roll_.valueOfDie, roll_.faceOfDie,
                                  std::move(faces), scores_});

    // First to reach the target wins. If both reach it on the same turn the
    // higher total wins; equal totals keep the match going.
    const double target = config_.targetScore;
    const bool reached0 = scores_[0] >= target;
    const bool reached1 = scores_[1] >= target;
    if (reached0 && !reached1) {
        winner_ = 0;
    } else if (reached1 && !reached0) {
        winner_ = 1;
    } else if (reached0 && reached1 && scores_[0] != scores_[1]) {
        winner_ = scores_[0] > scores_[1] ? 0 : 1;
    }
    phase_ = winner_ ? Phase::GameOver : Phase::Revealed;
}

void Match::nextTurn() {
    require(Phase::Revealed, "nextTurn");
    ++turn_;
    phase_ = Phase::TurnStart;
}

} // namespace dice
