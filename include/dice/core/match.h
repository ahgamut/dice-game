#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "dice/core/die.h"
#include "dice/core/rng.h"
#include "dice/core/value.h"

namespace dice {

using PlayerIndex = int;
using DieIndex = int;

constexpr int kNumPlayers = 2;
constexpr int kNumDice = 2;

inline PlayerIndex otherPlayer(PlayerIndex p) { return 1 - p; }
inline DieIndex otherDie(DieIndex d) { return 1 - d; }

enum class Phase {
    TurnStart,    // waiting for startTurn() to choose the first picker
    AwaitingPick, // first picker must pick(); the other player gets the other die
    ReadyToRoll,  // both dice assigned
    Rolling,      // values sampled, front end is animating
    Revealed,     // scores applied, no winner yet
    GameOver,
};

const char* phaseName(Phase p);

struct MatchConfig {
    uint64_t seed = 0;
    double targetScore = 30.0;
    std::array<DieSpec, kNumDice> dice;
};

// Everything needed to animate and later reveal one roll.
struct RollRequest {
    int turn = 0;
    uint64_t throwSeed = 0;
    std::array<ValuePtr, kNumDice> valueOfDie;
    std::array<DieIndex, kNumPlayers> dieOfPlayer{};
};

struct TurnRecord {
    int turn = 0;
    PlayerIndex firstPicker = 0;
    std::array<DieIndex, kNumPlayers> dieOfPlayer{};
    uint64_t throwSeed = 0;
    std::array<ValuePtr, kNumDice> valueOfDie;
    std::array<double, kNumPlayers> scoresAfter{};
};

class Match;

// Decides who picks first at the start of each turn.
class TurnStartPolicy {
public:
    virtual ~TurnStartPolicy() = default;
    virtual PlayerIndex chooseFirstPicker(const Match& match, Rng& rng) = 0;
};

class CoinFlipTurnStart final : public TurnStartPolicy {
public:
    PlayerIndex chooseFirstPicker(const Match& match, Rng& rng) override;
};

// Rules state machine for one match. Knows nothing about animation or input:
//   TurnStart --startTurn()--> AwaitingPick --pick()--> ReadyToRoll
//   --roll()--> Rolling --reveal()--> Revealed | GameOver
//   Revealed --nextTurn()--> TurnStart
// Invalid transitions throw std::logic_error.
//
// All randomness is derived from config.seed per (stream, turn), so a match is
// fully reproducible from its seed and the players' picks.
class Match {
public:
    explicit Match(MatchConfig config,
                   std::unique_ptr<TurnStartPolicy> turnStart = std::make_unique<CoinFlipTurnStart>());

    void startTurn();
    void pick(PlayerIndex player, DieIndex die);
    const RollRequest& roll();
    void reveal();
    void nextTurn();

    Phase phase() const { return phase_; }
    const MatchConfig& config() const { return config_; }
    const DieSpec& die(DieIndex d) const { return config_.dice[d]; }

    // 1-based; counts the turn in progress.
    int turn() const { return turn_; }
    double score(PlayerIndex p) const { return scores_[p]; }

    // Valid from AwaitingPick onwards within a turn.
    PlayerIndex firstPicker() const { return firstPicker_; }

    // Valid from ReadyToRoll onwards within a turn.
    DieIndex dieOf(PlayerIndex p) const { return dieOfPlayer_[p]; }

    // Valid in Rolling, Revealed and GameOver.
    const RollRequest& currentRoll() const { return roll_; }

    std::optional<PlayerIndex> winner() const { return winner_; }
    const std::vector<TurnRecord>& history() const { return history_; }

private:
    void require(Phase expected, const char* action) const;

    MatchConfig config_;
    std::unique_ptr<TurnStartPolicy> turnStart_;

    Phase phase_ = Phase::TurnStart;
    int turn_ = 1;
    std::array<double, kNumPlayers> scores_{};
    PlayerIndex firstPicker_ = 0;
    std::array<DieIndex, kNumPlayers> dieOfPlayer_{};
    RollRequest roll_;
    std::optional<PlayerIndex> winner_;
    std::vector<TurnRecord> history_;
};

} // namespace dice
