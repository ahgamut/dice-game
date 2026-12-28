// Tests for dice_core. Self-contained (no framework): exits non-zero on failure.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "dice/core/bot.h"
#include "dice/core/detmath.h"
#include "dice/core/die.h"
#include "dice/core/distribution.h"
#include "dice/core/levels.h"
#include "dice/core/match.h"
#include "dice/core/presets.h"
#include "dice/core/rng.h"
#include "dice/core/value.h"
#include "dice/core/variates.h"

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
    CHECK(makeBot("running-mean") != nullptr);
    CHECK(makeBot("nope") == nullptr);
    registerBot("zero", [] { return std::make_unique<AlwaysZeroBot>(); });
    auto bot = makeBot("zero");
    CHECK(bot && bot->name() == "zero");
    const auto names = botNames();
    CHECK(names.size() == 4); // greedy, random, running-mean, zero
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

// --- deterministic math and variates ------------------------------------------

uint64_t bitsOf(double x) {
    uint64_t b;
    std::memcpy(&b, &x, sizeof b);
    return b;
}

double ulpDistance(double got, double want) {
    if (got == want) return 0;
    const double ulp = std::nextafter(std::fabs(want), INFINITY) - std::fabs(want);
    return std::fabs(got - want) / ulp;
}

void testDetMathAccuracy() {
    Rng rng(1);
    double worstLog = 0, worstExp = 0;
    for (int i = 0; i < 200000; ++i) {
        const double x = std::ldexp(1.0 + rng.uniform01(), static_cast<int>(rng.range(-1070, 1020)));
        worstLog = std::fmax(worstLog, ulpDistance(detLog(x), std::log(x)));
        const double y = rng.uniform(-744, 709);
        worstExp = std::fmax(worstExp, ulpDistance(detExp(y), std::exp(y)));
        const double z = rng.uniform(0.5, 2.0);
        worstLog = std::fmax(worstLog, ulpDistance(detLog(z), std::log(z)));
    }
    CHECK(worstLog <= 4);
    CHECK(worstExp <= 2);
    CHECK(detLog(1.0) == 0.0);
    CHECK(detExp(0.0) == 1.0);
    CHECK(std::isinf(detLog(0.0)) && detLog(0.0) < 0);
    CHECK(std::isnan(detLog(-1.0)));
    CHECK(detExp(-800.0) == 0.0 && std::isinf(detExp(800.0)));
    CHECK(ulpDistance(detExp(detLog(7.25)), 7.25) <= 4);
}

// Golden bit patterns: the same on every platform (this test also runs
// under node, so passing there proves native and wasm agree).
void testDetMathGolden() {
    const std::pair<double, uint64_t> logs[] = {{10.0, 0x40026bb1bbb55516ull},   {0.1, 0xc0026bb1bbb55515ull},
                                                 {3.7e-300, 0xc0858bbcd0c5fa43ull}, {1.5, 0x3fd9f323ecbf984cull},
                                                 {2.0, 0x3fe62e42fefa39efull},     {123456.789, 0x40277281cad8a844ull}};
    for (const auto& [x, b] : logs) CHECK(bitsOf(detLog(x)) == b);
    const std::pair<double, uint64_t> exps[] = {{1.0, 0x4005bf0a8b14576aull},    {-3.7, 0x3f99511fc6871044ull},
                                                 {700.0, 0x7f0d945df4f8ec8eull},  {-740.0, 0x0000000000000055ull},
                                                 {0.5, 0x3ffa61298e1e069cull},    {12.345, 0x410c0d80ffb740c4ull}};
    for (const auto& [x, b] : exps) CHECK(bitsOf(detExp(x)) == b);

    Rng r(42);
    CHECK(bitsOf(normalVariate(r)) == 0xbfe73d2feb0fb377ull);
    CHECK(bitsOf(gammaVariate(r, 0.4)) == 0x3fe5d46bcfeaa855ull);
    CHECK(bitsOf(gammaVariate(r, 3.5, 2.0)) == 0x4020442d04f6e3ffull);
    CHECK(poissonVariate(r, 45.0) == 56);
    CHECK(geometricVariate(r, 0.2) == 3);
    const uint64_t dir[] = {0x3fa21030010b49d8ull, 0x3f7301891388e45aull, 0x3fb5808abe856009ull,
                            0x3fa303beda2fcaa1ull, 0x3f5790605674fec9ull, 0x3feacce47829566full};
    const std::vector<double> w = dirichletVariate(r, 6, 0.3);
    for (std::size_t i = 0; i < 6; ++i) CHECK(bitsOf(w[i]) == dir[i]);
}

struct Moments {
    double mean = 0, var = 0;
};
template <typename Draw>
Moments momentsOf(int n, Draw draw) {
    double sum = 0, sum2 = 0;
    for (int i = 0; i < n; ++i) {
        const double x = draw();
        sum += x;
        sum2 += x * x;
    }
    const double mean = sum / n;
    return {mean, sum2 / n - mean * mean};
}

bool close(double got, double want, double tolerance) { return std::fabs(got - want) <= tolerance; }

void testVariateMoments() {
    Rng rng(2024);
    const int n = 200000;
    const Moments normal = momentsOf(n, [&] { return normalVariate(rng); });
    CHECK(close(normal.mean, 0, 0.01) && close(normal.var, 1, 0.015));
    for (const auto& params : {std::pair{0.3, 2.0}, std::pair{1.0, 1.0}, std::pair{3.5, 0.5}, std::pair{12.0, 1.5}}) {
        const double shape = params.first, scale = params.second;
        const Moments g = momentsOf(n, [&] { return gammaVariate(rng, shape, scale); });
        const double mean = shape * scale, var = shape * scale * scale;
        CHECK(close(g.mean, mean, 0.015 * std::sqrt(var) * 3 + 0.005));
        CHECK(close(g.var, var, 0.05 * var));
    }
    for (double lambda : {0.7, 6.5, 45.0}) {
        const Moments p = momentsOf(n / 2, [&] { return static_cast<double>(poissonVariate(rng, lambda)); });
        CHECK(close(p.mean, lambda, 0.01 * lambda + 0.01));
        CHECK(close(p.var, lambda, 0.04 * lambda + 0.01));
    }
    CHECK(poissonVariate(rng, 0.0) == 0);
    const Moments b = momentsOf(n / 4, [&] { return static_cast<double>(binomialVariate(rng, 20, 0.3)); });
    CHECK(close(b.mean, 6, 0.05) && close(b.var, 4.2, 0.15));
    const Moments geo = momentsOf(n, [&] { return static_cast<double>(geometricVariate(rng, 0.25)); });
    CHECK(close(geo.mean, 3, 0.05) && close(geo.var, 12, 0.5));
    CHECK(geometricVariate(rng, 1.0) == 0);

    // Dirichlet: sums to 1, each component has mean 1/k and variance
    // (1/k)(1 - 1/k) / (k alpha + 1).
    for (double alpha : {0.05, 0.3, 1.0, 4.0}) {
        const std::size_t k = 6;
        double sum = 0, sum2 = 0;
        bool simplex = true;
        const int draws = 40000;
        for (int i = 0; i < draws; ++i) {
            const std::vector<double> w = dirichletVariate(rng, k, alpha);
            double total = 0;
            for (double x : w) {
                simplex = simplex && x >= 0;
                total += x;
            }
            simplex = simplex && close(total, 1, 1e-12);
            sum += w[2];
            sum2 += w[2] * w[2];
        }
        const double mean = sum / draws, var = sum2 / draws - mean * mean;
        const double wantVar = (1.0 / k) * (1 - 1.0 / k) / (k * alpha + 1);
        CHECK(simplex);
        CHECK(close(mean, 1.0 / k, 0.006));
        CHECK(close(var, wantVar, 0.06 * wantVar));
    }

    // Categorical frequencies follow the weights; zero weights never come up.
    const std::vector<double> weights{0.5, 0, 2, 1.5};
    std::array<int, 4> counts{};
    for (int i = 0; i < n; ++i) ++counts[categoricalVariate(rng, weights)];
    CHECK(counts[1] == 0);
    CHECK(close(counts[0] / double(n), 0.125, 0.004) && close(counts[2] / double(n), 0.5, 0.005) &&
          close(counts[3] / double(n), 0.375, 0.005));

    // Bad arguments are refused.
    bool refused = true;
    auto refuses = [&](auto fn) {
        try {
            fn();
            refused = false;
        } catch (const std::invalid_argument&) {
        }
    };
    refuses([&] { gammaVariate(rng, 0.0); });
    refuses([&] { gammaVariate(rng, 1.0, -1.0); });
    refuses([&] { poissonVariate(rng, -1.0); });
    refuses([&] { geometricVariate(rng, 0.0); });
    refuses([&] { binomialVariate(rng, 3, 1.5); });
    refuses([&] { dirichletVariate(rng, 0, 1.0); });
    refuses([&] { categoricalVariate(rng, {0.0, 0.0}); });
    CHECK(refused);
}

// --- levels ------------------------------------------------------------------------

std::vector<double> numbersOf(const std::vector<ValuePtr>& values) {
    std::vector<double> out;
    for (const ValuePtr& v : values) out.push_back(v->numberize());
    return out;
}

bool sameFaces(const DieFaces& a, const DieFaces& b) {
    return numbersOf(a.values) == numbersOf(b.values) && a.weights == b.weights && a.uniform == b.uniform;
}

void testFaceFamilies() {
    Rng rng(77);
    for (ShapeId shape : kAllShapes) {
        const int n = faceCount(shape);
        const int lo = shape == ShapeId::D10 ? 0 : 1;
        const double mu = lo + (n - 1) / 2.0;
        for (int f = 0; f < kFaceFamilyCount; ++f) {
            const auto family = static_cast<FaceFamily>(f);
            double sum = 0, sum3 = 0;
            int count = 0;
            bool sized = true, bounded = true, nearStd = true;
            std::vector<double> all;
            for (int k = 0; k < 3000; ++k) {
                const std::vector<int64_t> faces = sampleFaceValues(rng, shape, family);
                sized = sized && static_cast<int>(faces.size()) == n;
                int changed = 0;
                for (int i = 0; i < n; ++i) {
                    const auto v = static_cast<double>(faces[static_cast<std::size_t>(i)]);
                    sum += v;
                    all.push_back(v);
                    ++count;
                    if (family == FaceFamily::Shifted) bounded = bounded && v >= -3 && v <= 3 + 2 * n;
                    if (family == FaceFamily::NearStandard) {
                        const double d = v - (lo + i);
                        changed += d != 0;
                        nearStd = nearStd && std::fabs(d) <= 3;
                    }
                }
                if (family == FaceFamily::NearStandard) nearStd = nearStd && changed >= 1 && changed <= 3;
            }
            const double mean = sum / count;
            for (double v : all) sum3 += (v - mean) * (v - mean) * (v - mean);
            CHECK(sized);
            CHECK(bounded);
            CHECK(nearStd);
            // Bell, skewed, risky and near-standard are centered near the standard mean.
            if (family != FaceFamily::Shifted) CHECK(std::fabs(mean - mu) < 0.08 * n + 0.15);
            // Risky has heavier tails than bell (third moment magnitude aside, its spread).
            (void)sum3;
        }
    }
    // Risky spreads far wider than bell on the same die.
    auto spread = [&](FaceFamily family) {
        double s1 = 0, s2 = 0;
        int c = 0;
        for (int k = 0; k < 3000; ++k)
            for (int64_t v : sampleFaceValues(rng, ShapeId::D6, family)) {
                s1 += static_cast<double>(v);
                s2 += static_cast<double>(v) * static_cast<double>(v);
                ++c;
            }
        return std::sqrt(s2 / c - (s1 / c) * (s1 / c));
    };
    CHECK(spread(FaceFamily::Risky) > 3 * spread(FaceFamily::Bell));
}

void testStandardFaces() {
    for (ShapeId shape : kAllShapes) {
        const DieFaces f = standardFaces(shape);
        const auto v = numbersOf(f.values);
        CHECK(static_cast<int>(v.size()) == faceCount(shape) && f.uniform);
        CHECK(v.front() == (shape == ShapeId::D10 ? 0 : 1));
        double total = 0;
        for (double w : f.weights) total += w;
        CHECK(std::fabs(total - 1) < 1e-12);
    }
}

const std::vector<ShapeId> kLevelShapes{ShapeId::D6, ShapeId::D20, ShapeId::D4, ShapeId::D10};

// The turn on which every die stops matching its turn-1 faces (0: never).
int firstChange(LevelSchedule& s, std::size_t die, int upTo) {
    for (int t = 2; t <= upTo; ++t)
        if (!sameFaces(s.turn(t)[die], s.turn(t - 1)[die])) return t;
    return 0;
}

void testLevel2() {
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        LevelSchedule s(2, seed, kLevelShapes, 1.0);
        const int t = firstChange(s, 0, 20);
        CHECK(t >= 2 && t <= 5);
        if (t < 2 || t > 5) continue;
        for (std::size_t d = 0; d < kLevelShapes.size(); ++d) {
            // Fair standard dice before the switch, all switching together,
            // standard values with loaded weights after, fixed from then on.
            const DieFaces before = s.turn(t - 1)[d], after = s.turn(t)[d];
            CHECK(sameFaces(before, standardFaces(kLevelShapes[d])));
            CHECK(firstChange(s, d, 20) == t);
            CHECK(!after.uniform && numbersOf(after.values) == numbersOf(standardFaces(kLevelShapes[d]).values));
            CHECK(sameFaces(s.turn(20)[d], after));
        }
    }
}

void testLevel3() {
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        LevelSchedule s(3, seed, kLevelShapes, 1.0);
        // The shared switch turn: the earliest change of any die (a die's
        // sampled faces can, rarely, equal its standard ones).
        int t = 0;
        for (std::size_t d = 0; d < kLevelShapes.size(); ++d) {
            const int c = firstChange(s, d, 20);
            if (c && (!t || c < t)) t = c;
        }
        CHECK(t >= 2 && t <= 5);
        if (t < 2 || t > 5) continue;
        for (std::size_t d = 0; d < kLevelShapes.size(); ++d) {
            const DieFaces first = s.turn(1)[d], after = s.turn(t)[d];
            // Loaded from turn 1 on standard values; the values switch at t
            // for every die (keeping the weights), then never change.
            CHECK(!first.uniform);
            CHECK(numbersOf(first.values) == numbersOf(standardFaces(kLevelShapes[d]).values));
            const int c = firstChange(s, d, 20);
            CHECK(c == t || (c == 0 && numbersOf(after.values) == numbersOf(first.values)));
            CHECK(after.weights == first.weights);
            CHECK(sameFaces(s.turn(20)[d], after));
        }
    }
}

void testLevel4() {
    int laterTogether = 0, laterChanges = 0;
    for (uint64_t seed = 1; seed <= 30; ++seed) {
        LevelSchedule s(4, seed, kLevelShapes, 1.0);
        // Fair standard dice until a shared switch turn, like levels 2 and 3.
        const int t0 = firstChange(s, 0, 40);
        CHECK(t0 >= 2 && t0 <= 5);
        if (t0 < 2 || t0 > 5) continue;
        std::vector<std::vector<int>> changeTurns(kLevelShapes.size());
        for (std::size_t d = 0; d < kLevelShapes.size(); ++d) {
            CHECK(sameFaces(s.turn(t0 - 1)[d], standardFaces(kLevelShapes[d])));
            CHECK(firstChange(s, d, 40) == t0);
            CHECK(!s.turn(t0)[d].uniform);
            int last = t0;
            for (int t = t0 + 1; t <= 40; ++t) {
                const DieFaces &a = s.turn(t - 1)[d], &b = s.turn(t)[d];
                if (sameFaces(a, b)) continue;
                // Faces and weights change together, every 2-5 turns.
                CHECK(a.weights != b.weights);
                CHECK(t - last >= 2 && t - last <= 5);
                changeTurns[d].push_back(t);
                last = t;
            }
            CHECK(40 - last <= 5);
        }
        // After the switch each die has its own schedule: changes don't all line up.
        for (int t : changeTurns[0]) {
            ++laterChanges;
            bool all = true;
            for (std::size_t d = 1; d < kLevelShapes.size(); ++d)
                all = all && std::find(changeTurns[d].begin(), changeTurns[d].end(), t) != changeTurns[d].end();
            laterTogether += all;
        }
    }
    CHECK(laterChanges > 100 && laterTogether < laterChanges / 4);
}

void testScheduleDeterminism() {
    // Same inputs, same schedule, whatever order the turns are asked for in.
    LevelSchedule a(4, 99, kLevelShapes, 0.7), b(4, 99, kLevelShapes, 0.7);
    const std::vector<DieFaces> late = b.turn(25);
    bool same = true;
    for (int t = 1; t <= 25; ++t)
        for (std::size_t d = 0; d < kLevelShapes.size(); ++d) same = same && sameFaces(a.turn(t)[d], b.turn(t)[d]);
    CHECK(same);
    for (std::size_t d = 0; d < kLevelShapes.size(); ++d) CHECK(sameFaces(late[d], a.turn(25)[d]));
    // A different seed differs; loading changes the weights (turn 6: after
    // any switch turn).
    LevelSchedule c(4, 100, kLevelShapes, 0.7), e(4, 99, kLevelShapes, 5.0);
    CHECK(!sameFaces(c.turn(6)[0], a.turn(6)[0]));
    CHECK(a.turn(6)[0].weights != e.turn(6)[0].weights);
    bool refused = false;
    try {
        LevelSchedule bad(1, 1, kLevelShapes, 1.0);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);

    // Golden fingerprint of a level-4 schedule (also checked under node:
    // native and wasm agree).
    uint64_t h = 0xcbf29ce484222325ull;
    LevelSchedule g(4, 2026, kLevelShapes, 0.8);
    for (int t = 1; t <= 30; ++t)
        for (const DieFaces& f : g.turn(t)) {
            for (double v : numbersOf(f.values)) h = (h ^ bitsOf(v)) * 0x100000001b3ull;
            for (double w : f.weights) h = (h ^ bitsOf(w)) * 0x100000001b3ull;
        }
    std::printf("  level 4 fingerprint %016llx\n", static_cast<unsigned long long>(h));
    CHECK(h == 0x681097b2b18d698bull);
}

// New faces take effect in the roll: the picks see the previous roll's
// faces, the roll draws from (and then shows) the schedule's faces.
void testFacesChangeInTheRoll() {
    const std::vector<ShapeId> shapes{ShapeId::D6, ShapeId::D12};
    MatchConfig c;
    c.seed = 8;
    c.targetScore = 1e9;
    c.level = 4;
    c.loading = 0.6;
    c.dice = {standardDie(shapes[0], "a", {}), standardDie(shapes[1], "b", {})};
    Match m(c, std::make_unique<FixedFirstPicker>(0));
    LevelSchedule schedule(4, c.seed, shapes, c.loading);
    bool pickOld = true, rollNew = true, valuesFromNew = true;
    int changesSeen = 0;
    for (int turn = 1; turn <= 40; ++turn) {
        m.startTurn();
        for (DieIndex d = 0; d < 2; ++d) {
            const auto& old = turn == 1 ? schedule.turn(1)[static_cast<std::size_t>(d)].values
                                        : m.history().back().facesOfDie[static_cast<std::size_t>(d)];
            pickOld = pickOld && numbersOf(m.faceValues(d)) == numbersOf(old);
        }
        const std::vector<double> atPick = numbersOf(m.faceValues(0));
        m.pick(0, 0);
        const RollRequest& r = m.roll();
        for (DieIndex d = 0; d < 2; ++d) {
            const auto& now = schedule.turn(turn)[static_cast<std::size_t>(d)];
            rollNew = rollNew && numbersOf(m.faceValues(d)) == numbersOf(now.values) && m.hiddenWeights(d) == now.weights;
            const int face = r.faceOfDie[static_cast<std::size_t>(d)];
            valuesFromNew = valuesFromNew && now.values[static_cast<std::size_t>(face)]->numberize() ==
                                                 r.valueOfDie[static_cast<std::size_t>(d)]->numberize();
        }
        changesSeen += numbersOf(m.faceValues(0)) != atPick;
        m.reveal();
        m.nextTurn();
    }
    CHECK(pickOld);
    CHECK(rollNew);
    CHECK(valuesFromNew);
    CHECK(changesSeen > 3);
}

// --- level 5 -------------------------------------------------------------------------

SettledDie settledDie(std::vector<int64_t> faces, int top, bool picked, Preset preset) {
    SettledDie d;
    d.faces = std::move(faces);
    d.topFace = top;
    d.picked = picked;
    d.preset = preset;
    return d;
}

std::vector<std::vector<int64_t>> applyOnce(const std::vector<SettledDie>& dice, uint64_t seed = 1) {
    std::vector<Rng> rngs;
    for (std::size_t i = 0; i < dice.size(); ++i) rngs.emplace_back(seed + i);
    return applyPresets(dice, rngs);
}

void testPresetEffects() {
    const std::vector<int64_t> d6{1, 2, 3, 4, 5, 6};
    // Others settle at 2 (face 1 of a d6) and 9 / 4 (custom dice).
    auto board = [&](Preset p, bool picked) {
        return std::vector<SettledDie>{settledDie(d6, 2, picked, p), settledDie(d6, 1, true, Preset::None),
                                       settledDie({9, 9, 4}, 0, false, Preset::None),
                                       settledDie({7, 4, 1}, 1, false, Preset::None)};
    };
    // Others: 2, 9, 4 -> min 2, max 9, mean 5.
    CHECK(applyOnce(board(Preset::PickedMin, true))[0][2] == 2);
    CHECK(applyOnce(board(Preset::PickedMax, true))[0][2] == 9);
    CHECK(applyOnce(board(Preset::PickedMean, true))[0][2] == 5);
    CHECK(applyOnce(board(Preset::PickedMax, false))[0] == d6); // only when picked
    CHECK(applyOnce(board(Preset::UnpickedMin, false))[0][2] == 2);
    CHECK(applyOnce(board(Preset::UnpickedMax, false))[0][2] == 9);
    CHECK(applyOnce(board(Preset::UnpickedMean, false))[0][2] == 5);
    CHECK(applyOnce(board(Preset::UnpickedMean, true))[0] == d6); // only when not picked
    // Concentrate: top 3 + 3.5 -> 7 (6.5 rounds up); others - 3.5/6, rounded.
    CHECK(applyOnce(board(Preset::Concentrate, true))[0] == std::vector<int64_t>({0, 1, 7, 3, 4, 5}));
    CHECK(applyOnce(board(Preset::Concentrate, false))[0] == d6);
    CHECK(applyOnce(board(Preset::Average, true))[0] == std::vector<int64_t>(6, 4)); // 3.5 rounds up
    CHECK(applyOnce(board(Preset::Average, false))[0] == d6);
    // Other dice keep their faces.
    CHECK(applyOnce(board(Preset::PickedMax, true))[2] == std::vector<int64_t>({9, 9, 4}));

    // Presets act on settled values: two dice taking each other's max don't chain.
    const auto pair = applyOnce({settledDie({3, 3}, 0, true, Preset::PickedMax), settledDie({8, 8}, 0, true, Preset::PickedMax)});
    CHECK(pair[0][0] == 8 && pair[1][0] == 3);

    // Hot, cold and jackpot act with 0.2 if picked, 0.6 if not.
    for (bool picked : {true, false}) {
        int hot = 0, cold = 0, jackpot = 0;
        bool shapes = true;
        const int trials = 20000;
        for (int k = 0; k < trials; ++k) {
            const uint64_t seed = 1000 + static_cast<uint64_t>(k) * 7;
            const auto h = applyOnce({settledDie({-3, 5, 2}, 0, picked, Preset::Hot)}, seed)[0];
            const auto c = applyOnce({settledDie({-3, 5, 2}, 0, picked, Preset::Cold)}, seed)[0];
            const auto j = applyOnce({settledDie({-3, 5, 2}, 0, picked, Preset::Jackpot)}, seed)[0];
            hot += h[0] != -3;
            cold += c[0] != -3;
            jackpot += j[0] != -3;
            shapes = shapes && (h[0] == -3 || h[0] == -6) && (c[0] == -3 || c[0] == -2) && (j[0] == -3 || j[0] == 15) &&
                     h[1] == 5 && c[2] == 2;
        }
        const double want = picked ? kActPicked : kActUnpicked;
        CHECK(shapes);
        CHECK(std::fabs(hot / double(trials) - want) < 0.015 && std::fabs(cold / double(trials) - want) < 0.015 &&
              std::fabs(jackpot / double(trials) - want) < 0.015);
    }

    // Constant: every face one value from the die's distribution, picked or not.
    for (bool picked : {true, false}) {
        SettledDie d = settledDie(d6, 4, picked, Preset::Constant);
        bool constant = true;
        for (uint64_t seed = 1; seed <= 200; ++seed) {
            const auto f = applyOnce({d}, seed)[0];
            constant = constant && std::all_of(f.begin(), f.end(), [&](int64_t v) { return v == f[0]; }) && f[0] >= 1 && f[0] <= 6;
        }
        CHECK(constant);
    }
}

void testLevel5Schedule() {
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        LevelSchedule s(5, seed, kLevelShapes, 1.0);
        const int t0 = firstChange(s, 0, 40);
        CHECK(t0 >= 2 && t0 <= 5);
        if (t0 < 2 || t0 > 5) continue;
        bool everyTurn = true, weightsSchedule = true, standardBefore = true;
        for (std::size_t d = 0; d < kLevelShapes.size(); ++d) {
            standardBefore = standardBefore && sameFaces(s.turn(t0 - 1)[d], standardFaces(kLevelShapes[d]));
            int lastWeights = t0;
            for (int t = t0; t <= 40; ++t) {
                const DieFaces& f = s.turn(t)[d];
                everyTurn = everyTurn && f.family >= 0 && !f.uniform;
                if (t > t0 && f.weights != s.turn(t - 1)[d].weights) {
                    weightsSchedule = weightsSchedule && t - lastWeights >= 2 && t - lastWeights <= 5;
                    lastWeights = t;
                }
            }
            // Values differ from turn to turn (almost always: compare across the run).
            int differ = 0;
            for (int t = t0 + 1; t <= 40; ++t) differ += numbersOf(s.turn(t)[d].values) != numbersOf(s.turn(t - 1)[d].values);
            everyTurn = everyTurn && differ >= (40 - t0) * 8 / 10;
        }
        CHECK(standardBefore);
        CHECK(everyTurn);
        CHECK(weightsSchedule);
    }
}

void testLevel5Match() {
    MatchConfig c;
    c.targetScore = 1e9;
    c.level = 5;
    c.loading = 0.7;
    c.dice = {standardDie(ShapeId::D6, "a", {}), standardDie(ShapeId::D8, "b", {}), standardDie(ShapeId::D20, "c", {})};
    bool consistent = true, noneBeforeSwitch = true;
    int pickedChances = 0, pickedChanges = 0, unpickedChances = 0, unpickedChanges = 0, acted = 0;
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        c.seed = seed;
        Match m(c, std::make_unique<FixedFirstPicker>(0));
        bool started = false;
        for (int turn = 1; turn <= 50; ++turn) {
            m.startTurn();
            m.pick(0, static_cast<DieIndex>(turn % 3));
            m.pick(1, static_cast<DieIndex>((turn + 1) % 3));
            std::vector<Preset> before;
            for (DieIndex d = 0; d < 3; ++d) before.push_back(m.hiddenPreset(d));
            const RollRequest& r = m.roll();
            for (DieIndex d = 0; d < 3; ++d) {
                const auto i = static_cast<std::size_t>(d);
                const int top = r.faceOfDie[i];
                // Scores come from the faces after the preset; settled from before.
                consistent = consistent && r.valueOfDie[i]->numberize() == m.faceValues(d)[static_cast<std::size_t>(top)]->numberize() &&
                             r.settledValueOfDie[i]->numberize() == r.settledFacesOfDie[i][static_cast<std::size_t>(top)]->numberize();
                if (r.presetOfDie[i] == Preset::None)
                    consistent = consistent && numbersOf(m.faceValues(d)) == numbersOf(r.settledFacesOfDie[i]);
                acted += numbersOf(m.faceValues(d)) != numbersOf(r.settledFacesOfDie[i]);
                const bool picked = d == m.dieOf(0) || d == m.dieOf(1);
                if (r.presetOfDie[i] != Preset::None) started = true;
                if (started && turn > 1) {
                    (picked ? pickedChances : unpickedChances) += 1;
                    (picked ? pickedChanges : unpickedChanges) += m.hiddenPreset(d) != r.presetOfDie[i];
                }
                h = (h ^ bitsOf(r.valueOfDie[i]->numberize())) * 0x100000001b3ull;
                h = (h ^ static_cast<uint64_t>(r.presetOfDie[i])) * 0x100000001b3ull;
            }
            if (!started) noneBeforeSwitch = noneBeforeSwitch && before[0] == Preset::None;
            m.reveal();
            m.nextTurn();
        }
    }
    CHECK(consistent);
    CHECK(noneBeforeSwitch);
    CHECK(acted > 500);
    // Redraws land on a different preset 12 times in 13.
    CHECK(std::fabs(pickedChanges / double(pickedChances) - kRedrawPicked * 12 / 13) < 0.04);
    CHECK(std::fabs(unpickedChanges / double(unpickedChances) - kRedrawUnpicked * 12 / 13) < 0.04);
    std::printf("  level 5 fingerprint %016llx\n", static_cast<unsigned long long>(h));
    CHECK(h == 0x48626191eb895586ull);
}

// Loading: small concentrations load the dice harder (the top face's weight).
void testLoading() {
    auto topWeight = [](double loading) {
        double total = 0;
        for (uint64_t seed = 1; seed <= 200; ++seed) {
            LevelSchedule s(3, seed, {ShapeId::D6}, loading);
            const auto& w = s.turn(1)[0].weights;
            total += *std::max_element(w.begin(), w.end());
        }
        return total / 200;
    };
    const double strong = topWeight(0.2), flat = topWeight(1.0), mild = topWeight(8.0);
    CHECK(strong > flat && flat > mild && mild > 1.0 / 6);
    CHECK(strong > 0.6 && mild < 0.3);
}

// Matches on levels 2+: values come from the faces in effect, by their
// hidden weights; level 1 is unchanged.
void testMatchLevels() {
    MatchConfig c;
    c.seed = 11;
    c.targetScore = 1e9; // never ends
    c.dice = {standardDie(ShapeId::D6, "a", {}), standardDie(ShapeId::D6, "b", {})};
    c.level = 3;
    c.loading = 0.3;
    Match m(c, std::make_unique<FixedFirstPicker>(0));
    std::map<double, int> counts;
    std::vector<double> lastValues;
    bool consistent = true;
    for (int turn = 1; turn <= 3000; ++turn) {
        m.startTurn();
        m.pick(0, 0);
        const RollRequest& r = m.roll();
        const int face = r.faceOfDie[0];
        consistent = consistent && face >= 0 && static_cast<std::size_t>(face) < m.faceValues(0).size() &&
                     m.faceValues(0)[static_cast<std::size_t>(face)]->numberize() == r.valueOfDie[0]->numberize();
        if (turn > 10) ++counts[static_cast<double>(face)];
        lastValues = numbersOf(m.faceValues(0));
        m.reveal();
        m.nextTurn();
    }
    CHECK(consistent);
    // After the switch, face frequencies follow the hidden weights.
    bool follows = true;
    const auto& w = m.hiddenWeights(0);
    for (std::size_t f = 0; f < w.size(); ++f)
        follows = follows && std::fabs(counts[static_cast<double>(f)] / 2990.0 - w[f]) < 0.035;
    CHECK(follows);
    // The visible mean is the plain face average, not the weighted one.
    double plain = 0;
    for (double v : lastValues) plain += v;
    CHECK(std::fabs(m.visibleMean(0) - plain / lastValues.size()) < 1e-12);

    // Level 1 records face indices too (for the standard dice).
    MatchConfig one = c;
    one.level = 1;
    Match l1(one, std::make_unique<FixedFirstPicker>(0));
    l1.startTurn();
    l1.pick(0, 1);
    const RollRequest& r = l1.roll();
    CHECK(r.faceOfDie[0] == static_cast<int>(r.valueOfDie[0]->numberize()) - 1);
    bool refused = false;
    try {
        MatchConfig bad = c;
        bad.level = kMaxLevel + 1;
        Match x(bad);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
}

// The running-mean bot: the visible face average as a prior, plus the die's
// rolls since its faces last changed; it learns loaded dice that greedy
// can't tell apart.
void testRunningMeanBot() {
    // Prior only, before any roll.
    MatchConfig c;
    c.seed = 3;
    c.targetScore = 1e9;
    c.dice = {standardDie(ShapeId::D6, "a", {}), standardDie(ShapeId::D8, "b", {})};
    Match fresh(c, std::make_unique<FixedFirstPicker>(0));
    fresh.startTurn();
    CHECK(RunningMeanBot::estimate(fresh, 0) == 3.5 && RunningMeanBot::estimate(fresh, 1) == 4.5);

    // Scripted rolls move the estimate toward what was seen.
    Match scripted(scriptedConfig({6}, {1}, 1e9), std::make_unique<FixedFirstPicker>(0));
    for (int i = 0; i < 4; ++i) playTurn(scripted, 0), scripted.nextTurn();
    scripted.startTurn();
    // Scripted dice list no faces: the prior is the distribution mean (6 and 1).
    CHECK(std::fabs(RunningMeanBot::estimate(scripted, 0) - 6) < 1e-12);

    // Level 4: observations from before a die's faces changed don't count.
    // Faces change in a roll, so after it the estimate is the new faces'
    // prior plus that one roll.
    c.level = 4;
    c.loading = 0.5;
    Match l4(c, std::make_unique<FixedFirstPicker>(0));
    bool resets = true;
    int changes = 0;
    for (int turn = 1; turn <= 40; ++turn) {
        l4.startTurn();
        const std::vector<double> before = numbersOf(l4.faceValues(0));
        l4.pick(0, 0);
        const RollRequest& r = l4.roll();
        const bool changed = numbersOf(l4.faceValues(0)) != before;
        const double rolled = r.valueOfDie[0]->numberize();
        l4.reveal();
        l4.nextTurn();
        if (!changed) continue;
        ++changes;
        l4.startTurn();
        const double want = (RunningMeanBot::kPriorWeight * l4.visibleMean(0) + rolled) / (RunningMeanBot::kPriorWeight + 1);
        resets = resets && std::fabs(RunningMeanBot::estimate(l4, 0) - want) < 1e-9;
        l4.pick(0, 0);
        l4.roll();
        l4.reveal();
        l4.nextTurn();
        ++turn;
    }
    CHECK(changes > 3);
    CHECK(resets);

    // Level 2 (standard faces, hidden weights after the switch): greedy can
    // only guess between two d6, the running mean picks the truly better die
    // well over half the time.
    int right = 0, turns = 0;
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        MatchConfig two;
        two.seed = seed;
        two.targetScore = 1e9;
        two.level = 2;
        two.loading = 0.3;
        two.dice = {standardDie(ShapeId::D6, "a", {}), standardDie(ShapeId::D6, "b", {})};
        Match m(two, std::make_unique<FixedFirstPicker>(1));
        RunningMeanBot bot;
        Rng rng(seed);
        for (int turn = 1; turn <= 60; ++turn) {
            m.startTurn();
            const DieIndex pick = bot.choose(m, 1, rng);
            if (turn > 20) {
                double mean[2] = {0, 0};
                for (int d = 0; d < 2; ++d)
                    for (std::size_t f = 0; f < 6; ++f)
                        mean[d] += m.hiddenWeights(d)[f] * m.faceValues(d)[f]->numberize();
                right += mean[pick] >= mean[1 - pick];
                ++turns;
            }
            m.pick(1, pick);
            m.roll();
            m.reveal();
            m.nextTurn();
        }
    }
    CHECK(right > turns * 0.7);
    std::printf("  running mean picks the better loaded die %.0f%% of the time\n", 100.0 * right / turns);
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
        {"detLog/detExp accuracy", testDetMathAccuracy},
        {"detLog/detExp golden bits", testDetMathGolden},
        {"variate moments", testVariateMoments},
        {"standard faces", testStandardFaces},
        {"face families", testFaceFamilies},
        {"level 2 schedule", testLevel2},
        {"level 3 schedule", testLevel3},
        {"level 4 schedule", testLevel4},
        {"schedule determinism", testScheduleDeterminism},
        {"loading", testLoading},
        {"faces change in the roll", testFacesChangeInTheRoll},
        {"preset effects", testPresetEffects},
        {"level 5 schedule", testLevel5Schedule},
        {"level 5 match", testLevel5Match},
        {"match levels", testMatchLevels},
        {"running-mean bot", testRunningMeanBot},
    };
    for (const auto& [name, fn] : tests) {
        const int before = g_failures;
        fn();
        std::printf("%-30s %s\n", name, g_failures == before ? "ok" : "FAILED");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
