#include "dice/core/match.h"

#include <stdexcept>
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
    for (const auto& d : config_.dice) {
        if (!d.distribution) throw std::invalid_argument("Match: die without a distribution");
    }
    if (!turnStart_) throw std::invalid_argument("Match: null TurnStartPolicy");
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
    phase_ = Phase::AwaitingPick;
}

void Match::pick(PlayerIndex player, DieIndex die) {
    require(Phase::AwaitingPick, "pick");
    if (player != firstPicker_) throw std::logic_error("Match::pick: not this player's pick");
    if (die < 0 || die >= kNumDice) throw std::logic_error("Match::pick: invalid die");
    dieOfPlayer_[player] = die;
    dieOfPlayer_[otherPlayer(player)] = otherDie(die);
    phase_ = Phase::ReadyToRoll;
}

const RollRequest& Match::roll() {
    require(Phase::ReadyToRoll, "roll");
    const auto t = static_cast<uint64_t>(turn_);
    Rng valueRng(deriveSeed(config_.seed, stream::kValues, t));
    roll_.turn = turn_;
    roll_.throwSeed = deriveSeed(config_.seed, stream::kThrow, t);
    for (DieIndex d = 0; d < kNumDice; ++d) roll_.valueOfDie[d] = config_.dice[d].distribution->sample(valueRng);
    roll_.dieOfPlayer = dieOfPlayer_;
    phase_ = Phase::Rolling;
    return roll_;
}

void Match::reveal() {
    require(Phase::Rolling, "reveal");
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) scores_[p] += roll_.valueOfDie[dieOfPlayer_[p]]->numberize();

    history_.push_back(TurnRecord{turn_, firstPicker_, dieOfPlayer_, roll_.throwSeed, roll_.valueOfDie, scores_});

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
