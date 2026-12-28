#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "dice/core/match.h"
#include "dice/core/rng.h"

namespace dice {

// A computer player. Subclass to add new strategies and register them with
// registerBot() so front ends can offer them by name.
class Bot {
public:
    virtual ~Bot() = default;

    virtual std::string name() const = 0;

    // Called in Phase::AwaitingPick when `self` is the current picker (first
    // or second). Must return one of match.freeDice().
    virtual DieIndex choose(const Match& match, PlayerIndex self, Rng& rng) = 0;
};

// Picks the free die whose faces average highest (what a player can see,
// not the hidden weights); ties broken at random.
class GreedyMeanBot final : public Bot {
public:
    std::string name() const override { return "greedy"; }
    DieIndex choose(const Match& match, PlayerIndex self, Rng& rng) override;
};

// Picks a free die uniformly at random.
class RandomBot final : public Bot {
public:
    std::string name() const override { return "random"; }
    DieIndex choose(const Match& match, PlayerIndex self, Rng& rng) override;
};

// Uniformly random element of a non-empty `options`. Two options are decided
// by rng.coin(), as the two-dice game always did, so its seeds still replay
// the same way.
DieIndex chooseUniformly(const std::vector<DieIndex>& options, Rng& rng);

using BotFactory = std::function<std::unique_ptr<Bot>()>;

// Registers (or replaces) a bot under `name`. Built-in bots are always present.
void registerBot(const std::string& name, BotFactory factory);

// Registered names in sorted order.
std::vector<std::string> botNames();

// nullptr if no bot is registered under `name`.
std::unique_ptr<Bot> makeBot(const std::string& name);

} // namespace dice
