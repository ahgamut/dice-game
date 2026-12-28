// Tests for dice_core. Self-contained (no framework): exits non-zero on failure.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "dice/core/bot.h"
#include "dice/core/die.h"
#include "dice/core/distribution.h"
#include "dice/core/match.h"
#include "dice/core/rng.h"
#include "dice/core/value.h"

namespace {

using namespace dice;

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                                        \
    do {                                                                                                   \
        ++g_checks;                                                                                        \
        if (!(cond)) {                                                                                     \
            ++g_failures;                                                                                  \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                  \
        }                                                                                                  \
    } while (0)

#define CHECK_THROWS(expr)                                                                                 \
    do {                                                                                                   \
        ++g_checks;                                                                                        \
        bool threw = false;                                                                                \
        try {                                                                                              \
            (void)(expr);                                                                                  \
        } catch (const std::logic_error&) {                                                                \
            threw = true;                                                                                  \
        }                                                                                                  \
        if (!threw) {                                                                                      \
            ++g_failures;                                                                                  \
            std::fprintf(stderr, "%s:%d: expected throw: %s\n", __FILE__, __LINE__, #expr);                \
        }                                                                                                  \
    } while (0)

// --- test doubles -----------------------------------------------------------

// Returns a scripted sequence of integers, cycling. Ignores the RNG.
class ScriptedDistribution final : public Distribution {
public:
    explicit ScriptedDistribution(std::vector<int64_t> seq) : seq_(std::move(seq)) {}
    ValuePtr sample(Rng&) const override { return std::make_shared<IntValue>(seq_[i_++ % seq_.size()]); }
    double mean() const override {
        double s = 0;
        for (auto v : seq_) s += static_cast<double>(v);
        return s / static_cast<double>(seq_.size());
    }
    std::string describe() const override { return "scripted"; }

private:
    std::vector<int64_t> seq_;
    mutable size_t i_ = 0;
};

class FixedFirstPicker final : public TurnStartPolicy {
public:
    explicit FixedFirstPicker(PlayerIndex p) : p_(p) {}
    PlayerIndex chooseFirstPicker(const Match&, Rng&) override { return p_; }

private:
    PlayerIndex p_;
};

MatchConfig scriptedConfig(std::vector<int64_t> die0, std::vector<int64_t> die1, double target) {
    MatchConfig c;
    c.seed = 7;
    c.targetScore = target;
    c.dice = {DieSpec{"a", ShapeId::D6, std::make_shared<ScriptedDistribution>(std::move(die0)), {}},
              DieSpec{"b", ShapeId::D6, std::make_shared<ScriptedDistribution>(std::move(die1)), {}}};
    return c;
}

// Plays one turn where `first` picks `die`.
void playTurn(Match& m, DieIndex die) {
    m.startTurn();
    m.pick(m.firstPicker(), die);
    m.roll();
    m.reveal();
}

// --- RNG --------------------------------------------------------------------

void testSplitmixReference() {
    // Reference outputs of SplitMix64 starting from state 0.
    uint64_t st = 0;
    CHECK(splitmix64(st) == 0xe220a8397b1dcdafull);
    CHECK(splitmix64(st) == 0x6e789e6aa1b965f4ull);
    CHECK(splitmix64(st) == 0x06c45d188009454full);
}

void testXoshiroReference() {
    // xoshiro256** from raw state {1,2,3,4}, checked against an independent
    // implementation.
    Rng r = Rng::fromState({1, 2, 3, 4});
    const uint64_t expected[] = {11520ull, 0ull, 1509978240ull, 1215971899390074240ull, 1216172134540287360ull,
                                 607988272756665600ull};
    for (uint64_t e : expected) CHECK(r.next() == e);
}

void testSeededGolden() {
    // Rng(seed) = xoshiro256** with state filled by splitmix64(seed). Freezing
    // these values keeps replays stable across platforms and refactors.
    Rng r(42);
    CHECK(r.next() == 0x15780b2e0c2ec716ull);
    CHECK(r.next() == 0x6104d9866d113a7eull);
    CHECK(r.next() == 0xae17533239e499a1ull);
    CHECK(r.next() == 0xecb8ad4703b360a1ull);
}

void testRangeBounds() {
    Rng r(1);
    for (int i = 0; i < 100000; ++i) {
        const int64_t v = r.range(-3, 4);
        CHECK(v >= -3 && v <= 4);
        const double u = r.uniform01();
        CHECK(u >= 0.0 && u < 1.0);
    }
    CHECK(r.range(5, 5) == 5);
    // Full int64 span must not hang or overflow.
    (void)r.range(INT64_MIN, INT64_MAX);
}

void testBelowUniformity() {
    // Chi-square for 6 bins with n=600000; 99.9th percentile for dof=5 is 20.5.
    Rng r(123);
    std::array<long, 6> counts{};
    const int n = 600000;
    for (int i = 0; i < n; ++i) ++counts[r.below(6)];
    double chi2 = 0;
    for (long c : counts) chi2 += (c - n / 6.0) * (c - n / 6.0) / (n / 6.0);
    CHECK(chi2 < 20.5);
}

void testDeriveSeedIndependence() {
    CHECK(deriveSeed(1, stream::kValues, 1) != deriveSeed(1, stream::kValues, 2));
    CHECK(deriveSeed(1, stream::kValues, 1) != deriveSeed(1, stream::kThrow, 1));
    CHECK(deriveSeed(1, stream::kValues, 1) != deriveSeed(2, stream::kValues, 1));
    CHECK(deriveSeed(9, stream::kBot, 3) == deriveSeed(9, stream::kBot, 3));
}

// --- values & distributions -------------------------------------------------

void testIntValue() {
    IntValue v(-4);
    CHECK(v.displayScore().text == "-4");
    CHECK(v.numberize() == -4.0);
}

void testDiscreteUniform() {
    DiscreteUniform d(1, 6);
    CHECK(d.mean() == 3.5);
    const auto support = d.finiteSupport();
    CHECK(support.size() == 6);
    double total = 0;
    for (const auto& wv : support) total += wv.probability;
    CHECK(std::fabs(total - 1.0) < 1e-12);
    CHECK(support.front().value->numberize() == 1.0);
    CHECK(support.back().value->numberize() == 6.0);

    Rng r(5);
    std::array<long, 7> counts{};
    for (int i = 0; i < 60000; ++i) {
        const double v = d.sample(r)->numberize();
        CHECK(v >= 1 && v <= 6);
        ++counts[static_cast<int>(v)];
    }
    for (int f = 1; f <= 6; ++f) CHECK(std::labs(counts[f] - 10000) < 500);

    CHECK_THROWS(DiscreteUniform(3, 2));
    CHECK(DiscreteUniform(0, 1000000).finiteSupport().empty());
}

// --- match ------------------------------------------------------------------

void testTransitionsAndAssignment() {
    Match m(scriptedConfig({3}, {5}, 100), std::make_unique<FixedFirstPicker>(1));
    CHECK(m.phase() == Phase::TurnStart);
    CHECK_THROWS(m.pick(0, 0));
    CHECK_THROWS(m.roll());
    CHECK_THROWS(m.reveal());
    CHECK_THROWS(m.nextTurn());

    m.startTurn();
    CHECK(m.phase() == Phase::AwaitingPick);
    CHECK(m.firstPicker() == 1);
    CHECK_THROWS(m.startTurn());
    CHECK_THROWS(m.pick(0, 0)); // not P0's pick
    CHECK_THROWS(m.pick(1, 2)); // no such die

    m.pick(1, 0);
    CHECK(m.phase() == Phase::ReadyToRoll);
    CHECK(m.dieOf(1) == 0);
    CHECK(m.dieOf(0) == 1);

    const RollRequest& req = m.roll();
    CHECK(m.phase() == Phase::Rolling);
    CHECK(req.turn == 1);
    CHECK(req.valueOfDie[0]->numberize() == 3.0);
    CHECK(req.valueOfDie[1]->numberize() == 5.0);
    CHECK(m.score(0) == 0.0); // not applied until reveal

    m.reveal();
    CHECK(m.phase() == Phase::Revealed);
    CHECK(m.score(0) == 5.0);
    CHECK(m.score(1) == 3.0);
    CHECK(m.history().size() == 1);
    CHECK(m.history()[0].scoresAfter[0] == 5.0);
    CHECK(!m.winner());

    m.nextTurn();
    CHECK(m.phase() == Phase::TurnStart);
    CHECK(m.turn() == 2);
}

void testSingleCrossWins() {
    // P0 always picks die 0 (value 6), P1 gets die 1 (value 1). Target 12.
    Match m(scriptedConfig({6}, {1}, 12), std::make_unique<FixedFirstPicker>(0));
    playTurn(m, 0);
    CHECK(m.phase() == Phase::Revealed);
    m.nextTurn();
    playTurn(m, 0);
    CHECK(m.phase() == Phase::GameOver);
    CHECK(m.winner() == 0);
    CHECK(m.score(0) == 12.0);
    CHECK_THROWS(m.nextTurn());
}

void testBothCrossHigherWins() {
    // Turn 1: 9 vs 8; turn 2: 3 vs 6 -> 12 vs 14, both >= 10, P1 higher.
    Match m(scriptedConfig({9, 3}, {8, 6}, 10), std::make_unique<FixedFirstPicker>(0));
    playTurn(m, 0);
    CHECK(m.phase() == Phase::Revealed); // 9 vs 8, nobody at 10
    m.nextTurn();
    playTurn(m, 0);
    CHECK(m.phase() == Phase::GameOver);
    CHECK(m.winner() == 1);
}

void testBothCrossTiedContinues() {
    // 10 vs 10 at target 10 -> continue; next turn 1 vs 2 -> P1 wins 11 vs 12.
    Match m(scriptedConfig({10, 1}, {10, 2}, 10), std::make_unique<FixedFirstPicker>(0));
    playTurn(m, 0);
    CHECK(m.phase() == Phase::Revealed);
    CHECK(!m.winner());
    m.nextTurn();
    playTurn(m, 0);
    CHECK(m.phase() == Phase::GameOver);
    CHECK(m.winner() == 1);
}

void testNegativeValues() {
    Match m(scriptedConfig({-2}, {4}, 3), std::make_unique<FixedFirstPicker>(0));
    playTurn(m, 0);
    CHECK(m.score(0) == -2.0);
    CHECK(m.winner() == 1);
}

std::vector<std::string> replay(uint64_t seed) {
    MatchConfig c;
    c.seed = seed;
    c.targetScore = 30;
    c.dice = {standardD6("red", {}), standardD6("blue", {})};
    Match m(std::move(c));
    GreedyMeanBot bot;
    Rng botRng(seed);
    std::vector<std::string> log;
    for (;;) {
        m.startTurn();
        m.pick(m.firstPicker(), bot.choose(m, m.firstPicker(), botRng));
        const RollRequest& r = m.roll();
        log.push_back(std::to_string(m.firstPicker()) + ":" + std::to_string(m.dieOf(0)) + ":" +
                      r.valueOfDie[0]->displayScore().text + ":" + r.valueOfDie[1]->displayScore().text + ":" +
                      std::to_string(r.throwSeed));
        m.reveal();
        if (m.phase() == Phase::GameOver) break;
        m.nextTurn();
    }
    log.push_back("winner " + std::to_string(*m.winner()));
    return log;
}

void testDeterministicReplay() {
    CHECK(replay(99) == replay(99));
    CHECK(replay(99) != replay(100));
}

void testCoinFlipBalance() {
    // Across many turns the default policy should pick each player ~half the time.
    long p0 = 0;
    const int n = 20000;
    for (int s = 0; s < n; ++s) {
        MatchConfig c;
        c.seed = static_cast<uint64_t>(s);
        c.dice = {standardD6("a", {}), standardD6("b", {})};
        Match m(std::move(c));
        m.startTurn();
        if (m.firstPicker() == 0) ++p0;
    }
    CHECK(std::labs(p0 - n / 2) < 400); // ~5.7 sigma
}

// --- bots -------------------------------------------------------------------

void testGreedyBot() {
    MatchConfig c = scriptedConfig({1}, {6}, 100);
    Match m(std::move(c), std::make_unique<FixedFirstPicker>(0));
    m.startTurn();
    GreedyMeanBot bot;
    Rng r(1);
    CHECK(bot.choose(m, 0, r) == 1);
}

class AlwaysZeroBot final : public Bot {
public:
    std::string name() const override { return "zero"; }
    DieIndex choose(const Match&, PlayerIndex, Rng&) override { return 0; }
};

void testBotRegistry() {
    CHECK(makeBot("greedy") != nullptr);
    CHECK(makeBot("random") != nullptr);
    CHECK(makeBot("nope") == nullptr);
    registerBot("zero", [] { return std::make_unique<AlwaysZeroBot>(); });
    auto bot = makeBot("zero");
    CHECK(bot && bot->name() == "zero");
    const auto names = botNames();
    CHECK(names.size() == 3);
}

// --- more than two dice ------------------------------------------------------

MatchConfig scriptedDice(const std::vector<std::vector<int64_t>>& values, double target) {
    MatchConfig c;
    c.seed = 7;
    c.targetScore = target;
    for (std::size_t i = 0; i < values.size(); ++i)
        c.dice.push_back(DieSpec{"die" + std::to_string(i), ShapeId::D6,
                                 std::make_shared<ScriptedDistribution>(values[i]), {}});
    return c;
}

void testThreeDicePicks() {
    Match m(scriptedDice({{1}, {2}, {6}}, 100), std::make_unique<FixedFirstPicker>(1));
    m.startTurn();
    CHECK(m.currentPicker() == 1);
    CHECK(m.freeDice() == std::vector<DieIndex>({0, 1, 2}));
    CHECK_THROWS(m.pick(0, 2)); // P1 picks first
    m.pick(1, 2);
    // P0 now chooses between the two dice left.
    CHECK(m.phase() == Phase::AwaitingPick);
    CHECK(m.currentPicker() == 0);
    CHECK(m.dieOf(1) == 2);
    CHECK(m.freeDice() == std::vector<DieIndex>({0, 1}));
    CHECK(!m.isFree(2));
    CHECK_THROWS(m.pick(1, 0)); // P1 already has a die
    CHECK_THROWS(m.pick(0, 2)); // taken
    CHECK_THROWS(m.pick(0, 3)); // no such die
    m.pick(0, 1);
    CHECK(m.phase() == Phase::ReadyToRoll);
    CHECK(m.dieOf(0) == 1 && m.dieOf(1) == 2);

    // All three dice are rolled; only the players' dice score.
    const RollRequest& r = m.roll();
    CHECK(r.valueOfDie.size() == 3);
    CHECK(r.valueOfDie[0]->numberize() == 1 && r.valueOfDie[1]->numberize() == 2 && r.valueOfDie[2]->numberize() == 6);
    m.reveal();
    CHECK(m.score(0) == 2 && m.score(1) == 6);
    CHECK(m.history().back().valueOfDie.size() == 3);

    // Next turn everything is free again.
    m.nextTurn();
    m.startTurn();
    CHECK(m.freeDice().size() == 3);
}

void testTwoDiceSecondPickIsAutomatic() {
    Match m(scriptedConfig({3}, {4}, 100), std::make_unique<FixedFirstPicker>(0));
    m.startTurn();
    m.pick(0, 1);
    CHECK(m.phase() == Phase::ReadyToRoll);
    CHECK(m.dieOf(1) == 0);
}

void testDiceCount() {
    bool tooFew = false, tooMany = false;
    try {
        Match m(scriptedDice({{1}}, 10));
    } catch (const std::invalid_argument&) {
        tooFew = true;
    }
    try {
        Match m(scriptedDice({{1}, {1}, {1}, {1}, {1}, {1}, {1}}, 10));
    } catch (const std::invalid_argument&) {
        tooMany = true;
    }
    CHECK(tooFew);
    CHECK(tooMany);
    Match six(scriptedDice({{1}, {2}, {3}, {4}, {5}, {6}}, 10));
    CHECK(six.numDice() == 6);
}

// A die's value depends only on the seed, the turn and its position, not on
// the dice after it.
void testValuesIndependentOfLaterDice() {
    MatchConfig two, three;
    two.seed = three.seed = 1234;
    two.dice = {standardD6("a", {}), standardD6("b", {})};
    three.dice = {standardD6("a", {}), standardD6("b", {}), standardDie(ShapeId::D20, "c", {})};
    Match a(two, std::make_unique<FixedFirstPicker>(0)), b(three, std::make_unique<FixedFirstPicker>(0));
    bool same = true;
    for (int turn = 0; turn < 50; ++turn) {
        a.startTurn();
        b.startTurn();
        a.pick(0, 0);
        b.pick(0, 0);
        b.pick(1, 1);
        const RollRequest& ra = a.roll();
        const RollRequest& rb = b.roll();
        same = same && ra.throwSeed == rb.throwSeed && ra.valueOfDie[0]->numberize() == rb.valueOfDie[0]->numberize() &&
               ra.valueOfDie[1]->numberize() == rb.valueOfDie[1]->numberize();
        a.reveal();
        b.reveal();
        if (a.phase() != Phase::Revealed || b.phase() != Phase::Revealed) break;
        a.nextTurn();
        b.nextTurn();
    }
    CHECK(same);
}

void testStandardDice() {
    const int faces[] = {4, 6, 8, 10, 12, 20};
    for (std::size_t i = 0; i < kAllShapes.size(); ++i) {
        const ShapeId s = kAllShapes[i];
        CHECK(faceCount(s) == faces[i]);
        CHECK(parseShape(shapeName(s)) == s);
        const DieSpec d = standardDie(s, "x", {});
        CHECK(d.shape == s);
        const auto support = d.distribution->finiteSupport();
        CHECK(static_cast<int>(support.size()) == faces[i]);
        const int lo = s == ShapeId::D10 ? 0 : 1;
        CHECK(support.front().value->numberize() == lo && support.back().value->numberize() == lo + faces[i] - 1);
    }
    CHECK(!parseShape("d7").has_value());
    CHECK(!parseShape("D6").has_value());
}

void testBotsChooseFreeDice() {
    MatchConfig c;
    c.seed = 5;
    c.dice = {standardDie(ShapeId::D4, "d4", {}), standardDie(ShapeId::D20, "d20", {}),
              standardDie(ShapeId::D8, "d8", {}), standardDie(ShapeId::D20, "d20b", {})};
    Match m(c, std::make_unique<FixedFirstPicker>(0));
    GreedyMeanBot greedy;
    Rng rng(3);
    m.startTurn();
    const DieIndex first = greedy.choose(m, 0, rng);
    CHECK(first == 1 || first == 3); // a d20
    m.pick(0, first);
    CHECK(greedy.choose(m, 1, rng) == 4 - first); // the other d20
    m.pick(1, 4 - first);

    // The random bot only ever returns free dice, and all of them.
    RandomBot random;
    std::array<int, 4> counts{};
    for (int i = 0; i < 4000; ++i) {
        Match r(c, std::make_unique<FixedFirstPicker>(0));
        r.startTurn();
        r.pick(0, 2);
        const DieIndex d = random.choose(r, 1, rng);
        CHECK(r.isFree(d));
        ++counts[static_cast<std::size_t>(d)];
    }
    CHECK(counts[2] == 0 && counts[0] > 1100 && counts[1] > 1100 && counts[3] > 1100);

    // Two options are decided by a coin flip, as before multiple dice.
    Rng x(99), y(99);
    bool sameAsCoin = true;
    for (int i = 0; i < 200; ++i) sameAsCoin = sameAsCoin && chooseUniformly({4, 7}, x) == (y.coin() ? 7 : 4);
    CHECK(sameAsCoin);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"splitmix reference", testSplitmixReference},
        {"xoshiro reference", testXoshiroReference},
        {"seeded golden", testSeededGolden},
        {"range bounds", testRangeBounds},
        {"below uniformity", testBelowUniformity},
        {"deriveSeed independence", testDeriveSeedIndependence},
        {"IntValue", testIntValue},
        {"DiscreteUniform", testDiscreteUniform},
        {"transitions and assignment", testTransitionsAndAssignment},
        {"single cross wins", testSingleCrossWins},
        {"both cross, higher wins", testBothCrossHigherWins},
        {"both cross, tie continues", testBothCrossTiedContinues},
        {"negative values", testNegativeValues},
        {"deterministic replay", testDeterministicReplay},
        {"coin flip balance", testCoinFlipBalance},
        {"greedy bot", testGreedyBot},
        {"bot registry", testBotRegistry},
        {"three dice picks", testThreeDicePicks},
        {"two dice: second pick automatic", testTwoDiceSecondPickIsAutomatic},
        {"dice count", testDiceCount},
        {"values independent of later dice", testValuesIndependentOfLaterDice},
        {"standard dice", testStandardDice},
        {"bots choose free dice", testBotsChooseFreeDice},
    };
    for (const auto& [name, fn] : tests) {
        const int before = g_failures;
        fn();
        std::printf("%-30s %s\n", name, g_failures == before ? "ok" : "FAILED");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
