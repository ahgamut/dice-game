#include "dice/core/bot.h"

#include <map>

namespace dice {

DieIndex GreedyMeanBot::choose(const Match& match, PlayerIndex, Rng& rng) {
    const double m0 = match.die(0).distribution->mean();
    const double m1 = match.die(1).distribution->mean();
    if (m0 == m1) return rng.coin() ? 1 : 0;
    return m0 > m1 ? 0 : 1;
}

DieIndex RandomBot::choose(const Match&, PlayerIndex, Rng& rng) { return rng.coin() ? 1 : 0; }

namespace {

std::map<std::string, BotFactory>& registry() {
    static std::map<std::string, BotFactory> r = {
        {"greedy", [] { return std::make_unique<GreedyMeanBot>(); }},
        {"random", [] { return std::make_unique<RandomBot>(); }},
    };
    return r;
}

} // namespace

void registerBot(const std::string& name, BotFactory factory) { registry()[name] = std::move(factory); }

std::vector<std::string> botNames() {
    std::vector<std::string> out;
    for (const auto& [name, factory] : registry()) out.push_back(name);
    return out;
}

std::unique_ptr<Bot> makeBot(const std::string& name) {
    const auto it = registry().find(name);
    return it == registry().end() ? nullptr : it->second();
}

} // namespace dice
