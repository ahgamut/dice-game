#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "dice/core/bot.h"
#include "dice/core/die.h"
#include "dice/core/match.h"
#include "dice/core/rng.h"
#include "dice/sim/playback.h"
#include "dice/sim/roll_sim.h"
#include "dice/sim/trajectory.h"

namespace dice::app {

constexpr PlayerIndex kHuman = 0;
constexpr PlayerIndex kBotPlayer = 1;

// Chosen when a match starts; fixed for the match.
struct GameSettings {
    uint64_t seed = 1;
    double targetScore = 30.0;
    std::string bot = "greedy";
    std::vector<DieSpec> dice{standardD6("Red", {0.80f, 0.12f, 0.10f}), standardD6("Blue", {0.15f, 0.30f, 0.85f})};
    int level = 1;        // see core/levels.h
    double loading = 1.0; // hidden weights' concentration (levels 2+)
};

// Pacing of everything that isn't physics. All in wall-clock seconds.
struct FlowTiming {
    float botThinkSeconds = 0.9f;
    float revealDelaySeconds = 0.25f; // pause after the dice settle, before scoring
    float effectSeconds = 0.9f;       // level 5: dice changed after settling update visibly, before scoring
    float scoreCountSeconds = 0.7f;   // displayed scores count up to the new totals
};

// Runs a match between the human (player 0) and a bot (player 1) at the pace
// of the screen: bot thinking time, the roll animation, the reveal and the
// score count-up. Between rolls (and matches) the dice stay where they
// landed, and each roll starts from there (RollSimulator::simulateFrom).
// Owns the rules (Match), the bot and the roll simulator; has no GUI or GL
// dependencies. The front end calls update() every frame,
// draws dicePoses(), and calls the actions when their can*() is true (they
// throw std::logic_error otherwise).
class GameFlow {
public:
    enum class Stage {
        BotThinking, // the bot's pick (first or second); it "deliberates"
        HumanPick,   // the human's pick (first or second)
        ReadyToRoll, // dice assigned, waiting for roll()
        Rolling,     // pre-simulated roll playing back, from where the dice lay
        Settling,    // dice at rest; values shown after a short pause
        Applying,    // level 5: dice whose faces changed after settling show it, then scoring
        Revealed,    // scores applied, no winner yet
        GameOver,
    };

    explicit GameFlow(const sim::RollConfig& rollConfig = {});

    void newMatch(const GameSettings& settings);
    void update(float seconds);

    bool canPick() const { return stage_ == Stage::HumanPick; }
    void pick(DieIndex die);
    bool canRoll() const { return stage_ == Stage::ReadyToRoll; }
    void roll();
    bool canNextTurn() const { return stage_ == Stage::Revealed; }
    void nextTurn();

    // Takes effect from the next roll.
    void setRollConfig(const sim::RollConfig& config);

    // Compact screens (phones): the dice wait at fixed grid spots
    // (sim::gridLayout) and rolls spin them in place (sim::spinInPlace)
    // instead of simulating physics. Dice at rest move to their spots at
    // once; a roll under way finishes as it started.
    void setCompact(bool compact);
    bool compact() const { return compact_; }
    const sim::RollConfig& rollConfig() const { return simulator_.config(); }
    float playbackSpeed = 0.65f;
    FlowTiming timing;

    bool hasMatch() const { return match_ != nullptr; }
    const Match& match() const { return *match_; }
    const GameSettings& settings() const { return settings_; }
    const Bot& bot() const { return *bot_; }
    Stage stage() const { return stage_; }
    float stageSeconds() const { return stageTime_; }

    // False for a die nobody took this turn, once both picks are made
    // (until the next turn). It still rolls, but scores for nobody.
    bool dieInPlay(DieIndex die) const;
    // Whether a die's numbers show: hidden on the dice nobody took from the
    // picks until the roll's values are revealed.
    bool labelsVisible(DieIndex die) const { return dieInPlay(die) || valuesRevealed(); }

    // True once this turn's values are on display (after Settling).
    bool valuesRevealed() const { return stage_ == Stage::Revealed || stage_ == Stage::GameOver; }
    // Scores as shown: they count up to the match's scores after a reveal.
    double displayedScore(PlayerIndex p) const;
    // Pose of each die's mesh right now (labels already applied). Valid
    // before the first match too: the dice wait at waitingPoses().
    std::vector<sim::Pose> dicePoses() const;
    // The text on each of a die's label slots (its shape's readings): its
    // face values in the standard layout. A roll that brings new faces shows
    // the old ones until the die's mid-tumble label switch; on level 5 it
    // shows the faces as settled until the Applying stage. Before a match,
    // the standard faces.
    std::vector<std::string> labelTexts(std::size_t die) const;

    // The current turn's roll; empty until the first roll of the match.
    const sim::RollPlayback& playback() const { return playback_; }
    double lastSimMilliseconds() const { return simMilliseconds_; }

    // Where dice of these shapes wait before the first roll, resting flat
    // near the player's edge.
    static std::vector<sim::Pose> waitingPoses(const sim::RollConfig& config, const std::vector<ShapeId>& shapes);

private:
    void enter(Stage s);
    void startTurn();
    // After a pick: the next picker's stage, or ReadyToRoll.
    void enterPickOrRoll();
    void reveal();
    // Level 5: whether any die's faces changed after it settled.
    bool facesChangedAfterSettling() const;
    std::vector<ShapeId> shapes() const;
    // A die lying on the table: its physical pose and the label rotation
    // its mesh currently shows (drawn as physical * labels).
    struct RestingDie {
        sim::Pose physical;
        sim::Quatf labels;
    };
    // Where the dice come to rest after the current roll (or still rest).
    std::vector<RestingDie> landedDice() const;
    static std::vector<RestingDie> waitingDice(const sim::RollConfig& config, const std::vector<ShapeId>& shapes);

    sim::RollSimulator simulator_;
    GameSettings settings_;
    std::unique_ptr<Match> match_;
    std::unique_ptr<Bot> bot_;
    Rng botRng_{0};

    Stage stage_ = Stage::HumanPick;
    float stageTime_ = 0;

    sim::RollPlayback playback_;
    double simMilliseconds_ = 0;
    std::vector<RestingDie> rest_; // between rolls
    bool compact_ = false;
    bool atRest() const;
    void moveRestToGrid();
    std::vector<std::vector<std::string>> textsBeforeRoll_; // each die's label texts when the roll started
    std::array<double, kNumPlayers> scoreFrom_{};
    float scoreTime_ = 0; // since the last reveal
};

const char* stageName(GameFlow::Stage s);

} // namespace dice::app
