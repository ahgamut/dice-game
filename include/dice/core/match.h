#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "dice/core/die.h"
#include "dice/core/levels.h"
#include "dice/core/presets.h"
#include "dice/core/rng.h"
#include "dice/core/value.h"

namespace dice {

using PlayerIndex = int;
using DieIndex = int;

constexpr int kNumPlayers = 2;
// Dice on the table. Each player takes one per turn; all of them are rolled.
constexpr int kMinDice = 2;
constexpr int kMaxDice = 6;

inline PlayerIndex otherPlayer(PlayerIndex p) { return 1 - p; }

enum class Phase {
    TurnStart,    // waiting for startTurn() to choose the first picker
    AwaitingPick, // currentPicker() must pick() a die that is still free
    ReadyToRoll,  // both players have their die
    Rolling,      // values sampled, front end is animating
    Revealed,     // scores applied, no winner yet
    GameOver,
};

const char* phaseName(Phase p);

struct MatchConfig {
    uint64_t seed = 0;
    double targetScore = 30.0;
    std::vector<DieSpec> dice; // kMinDice..kMaxDice
    // Level 1 rolls each die's distribution. Higher levels ignore the
    // distributions: a LevelSchedule gives each die's faces and hidden
    // weights per turn, `loading` being the weights' Dirichlet concentration.
    int level = 1;
    double loading = 1.0;
};

// Everything needed to animate and later reveal one roll. Every die gets a
// value (all of them are rolled); only the players' dice score.
struct RollRequest {
    int turn = 0;
    uint64_t throwSeed = 0;
    std::vector<ValuePtr> valueOfDie; // what each die scores (after level 5's presets)
    std::vector<int> faceOfDie; // index into the die's faces this turn (-1: not one of its listed faces)
    std::array<DieIndex, kNumPlayers> dieOfPlayer{};
    // As the dice settled, before level 5's presets acted (on other levels
    // the same as the final values and faces).
    std::vector<ValuePtr> settledValueOfDie;
    std::vector<std::vector<ValuePtr>> settledFacesOfDie;
    std::vector<Preset> presetOfDie; // hidden: the presets that acted (tests and dev tools only)
};

struct TurnRecord {
    int turn = 0;
    PlayerIndex firstPicker = 0;
    std::array<DieIndex, kNumPlayers> dieOfPlayer{};
    uint64_t throwSeed = 0;
    std::vector<ValuePtr> valueOfDie;
    std::vector<int> faceOfDie;
    std::vector<std::vector<ValuePtr>> facesOfDie; // the visible face values in effect (never the weights)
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
//   TurnStart --startTurn()--> AwaitingPick --pick()...--> ReadyToRoll
//   --roll()--> Rolling --reveal()--> Revealed | GameOver
//   Revealed --nextTurn()--> TurnStart
// Each turn the first picker takes a die, then the other player takes one of
// the rest (automatically when only one is left). All dice are rolled; the
// others score for nobody.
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
    int level() const { return config_.level; }
    int numDice() const { return static_cast<int>(config_.dice.size()); }

    // What players can see of a die: its face values (in face order) and
    // their plain average. On levels 2+ a turn's new faces take effect in
    // roll(): the picks are made on the faces the previous roll left, and
    // the roll uses (and from then on shows) the new ones.
    const std::vector<ValuePtr>& faceValues(DieIndex d) const { return faces_[static_cast<std::size_t>(d)].values; }
    double visibleMean(DieIndex d) const;
    // The faces' hidden probabilities (those of the latest roll's faces, or
    // the first turn's before any roll). For tests and dev tools
    // only: nothing a player (or bot) sees may depend on them.
    const std::vector<double>& hiddenWeights(DieIndex d) const { return faces_[static_cast<std::size_t>(d)].weights; }
    // Level 5: the preset each die carries into the next roll (hidden, like
    // the weights).
    Preset hiddenPreset(DieIndex d) const { return presets_[static_cast<std::size_t>(d)]; }
    const DieSpec& die(DieIndex d) const { return config_.dice[static_cast<std::size_t>(d)]; }

    // 1-based; counts the turn in progress.
    int turn() const { return turn_; }
    double score(PlayerIndex p) const { return scores_[p]; }

    // Valid from AwaitingPick onwards within a turn.
    PlayerIndex firstPicker() const { return firstPicker_; }

    // In AwaitingPick: who picks now, and whether a die can still be taken.
    PlayerIndex currentPicker() const { return picksMade_ == 0 ? firstPicker_ : otherPlayer(firstPicker_); }
    bool isFree(DieIndex d) const;
    std::vector<DieIndex> freeDice() const;

    // Valid from ReadyToRoll onwards within a turn (the first picker's die
    // as soon as they have picked).
    DieIndex dieOf(PlayerIndex p) const { return dieOfPlayer_[p]; }

    // Valid in Rolling, Revealed and GameOver.
    const RollRequest& currentRoll() const { return roll_; }

    std::optional<PlayerIndex> winner() const { return winner_; }
    const std::vector<TurnRecord>& history() const { return history_; }

private:
    void require(Phase expected, const char* action) const;
    void applyPresets5();

    MatchConfig config_;
    std::unique_ptr<TurnStartPolicy> turnStart_;
    std::unique_ptr<LevelSchedule> schedule_; // levels >= 2
    std::vector<DieFaces> faces_;             // this turn
    std::vector<Preset> presets_;             // level 5
    bool presetsStarted_ = false;

    Phase phase_ = Phase::TurnStart;
    int turn_ = 1;
    std::array<double, kNumPlayers> scores_{};
    PlayerIndex firstPicker_ = 0;
    int picksMade_ = 0;
    std::array<DieIndex, kNumPlayers> dieOfPlayer_{};
    RollRequest roll_;
    std::optional<PlayerIndex> winner_;
    std::vector<TurnRecord> history_;
};

} // namespace dice
