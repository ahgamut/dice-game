#include "dice/core/bot.h"

#include <map>
#include <stdexcept>

namespace dice {

DieIndex chooseUniformly(const std::vector<DieIndex>& options, Rng& rng) {
    if (options.empty()) throw std::invalid_argument("chooseUniformly: no options");
    if (options.size() == 1) return options.front();
    if (options.size() == 2) return options[rng.coin() ? 1 : 0];
    return options[static_cast<std::size_t>(rng.below(options.size()))];
}

DieIndex GreedyMeanBot::choose(const Match& match, PlayerIndex, Rng& rng) {
    std::vector<DieIndex> best;
    double bestMean = 0;
    for (DieIndex d : match.freeDice()) {
        const double mean = match.visibleMean(d); // the face average: never the hidden odds
        if (best.empty() || mean > bestMean) {
            best = {d};
            bestMean = mean;
        } else if (mean == bestMean) {
            best.push_back(d);
        }
    }
    return chooseUniformly(best, rng);
}

DieIndex RandomBot::choose(const Match& match, PlayerIndex, Rng& rng) { return chooseUniformly(match.freeDice(), rng); }

namespace {

bool sameValues(const std::vector<ValuePtr>& a, const std::vector<ValuePtr>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i]->numberize() != b[i]->numberize()) return false;
    return true;
}

} // namespace

double RunningMeanBot::estimate(const Match& match, DieIndex d) {
    const auto die = static_cast<std::size_t>(d);
    const std::vector<ValuePtr>& now = match.faceValues(d);
    double sum = kPriorWeight * match.visibleMean(d), weight = kPriorWeight;
    // Back through the history while the die had the faces it has now.
    const auto& history = match.history();
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        if (die >= it->facesOfDie.size() || !sameValues(it->facesOfDie[die], now)) break;
        sum += it->valueOfDie[die]->numberize();
        weight += 1;
    }
    return sum / weight;
}

DieIndex RunningMeanBot::choose(const Match& match, PlayerIndex, Rng& rng) {
    std::vector<DieIndex> best;
    double bestEstimate = 0;
    for (DieIndex d : match.freeDice()) {
        const double e = estimate(match, d);
        if (best.empty() || e > bestEstimate) {
            best = {d};
            bestEstimate = e;
        } else if (e == bestEstimate) {
            best.push_back(d);
        }
    }
    return chooseUniformly(best, rng);
}

namespace {

std::map<std::string, BotFactory>& registry() {
    static std::map<std::string, BotFactory> r = {
        {"greedy", [] { return std::make_unique<GreedyMeanBot>(); }},
        {"random", [] { return std::make_unique<RandomBot>(); }},
        {"running-mean", [] { return std::make_unique<RunningMeanBot>(); }},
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
