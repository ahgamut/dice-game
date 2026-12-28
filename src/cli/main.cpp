// dice_cli: headless driver for the dice game rules.
//
//   dice_cli play  [--seed S] [--target X] [--dice LIST] [--level L] [--loading A] [--p0 NAME] [--p1 NAME] [--interactive]
//   dice_cli stats [--seed S] [--target X] [--dice LIST] [--level L] [--loading A] [--p0 NAME] [--p1 NAME] [--games N]
//   dice_cli faces [--seed S] [--dice LIST] [--samples N]
//   dice_cli sim   [--seed S] [--rolls N] [--dice LIST] [--chain] [--verbose]   (when built with dice_sim)
//
// NAME is "human" or a registered bot name. LIST is the dice on the table,
// e.g. "d6,d20,d4" (2..6 dice; default: a red and a blue d6). sim throws
// every roll from the hand; with --chain each roll starts where the last one
// left the dice, as in the game. Output for a
// given seed is meant to be byte-identical across platforms (native vs
// emscripten/node). This is a dev tool: on levels 2+ it prints the hidden
// faces and weights the game never shows (play), and `faces` prints sample
// faces of every face family.

#include <array>
#include <chrono>
#include <cinttypes>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "dice/core/bot.h"
#include "dice/core/die.h"
#include "dice/core/levels.h"
#include "dice/core/match.h"
#include "dice/core/rng.h"
#include "stats.h"

#ifdef DICE_HAVE_SIM
#include "dice/sim/roll_sim.h"
#endif

namespace {

using namespace dice;

constexpr uint64_t kMatchStream = 0x6d617463'68000000ull; // "match"

struct Options {
    std::string command;
    uint64_t seed = 1;
    double target = 30.0;
    std::string p0 = "greedy";
    std::string p1 = "greedy";
    long games = 10000;
    long rolls = 200;
    bool verbose = false;
    bool chain = false;
    int level = 1;
    double loading = 1.0;
    long samples = 3;
    std::vector<ShapeId> dice; // empty: the classic red and blue d6
};

[[noreturn]] void usage(const std::string& error = {}) {
    if (!error.empty()) std::fprintf(stderr, "error: %s\n\n", error.c_str());
    std::fprintf(stderr,
                 "usage:\n"
                 "  dice_cli play  [--seed S] [--target X] [--dice LIST] [--p0 NAME] [--p1 NAME] [--interactive]\n"
                 "  dice_cli stats [--seed S] [--target X] [--dice LIST] [--p0 NAME] [--p1 NAME] [--games N]\n"
                 "  dice_cli sim   [--seed S] [--rolls N] [--dice LIST] [--chain] [--verbose]\n"
                 "  dice_cli faces [--seed S] [--dice LIST] [--samples N]\n"
                 "play/stats also take [--level L] (1..%d) [--loading A] (Dirichlet concentration > 0).\n"
                 "LIST is %d..%d comma-separated shapes (d4 d6 d8 d10 d12 d20), default d6,d6.\n"
                 "NAME is 'human' or one of:",
                 kMaxLevel, kMinDice, kMaxDice);
    for (const auto& n : botNames()) std::fprintf(stderr, " %s", n.c_str());
    std::fprintf(stderr, "\n");
    std::exit(error.empty() ? 0 : 2);
}

std::vector<ShapeId> parseDiceList(const std::string& list) {
    std::vector<ShapeId> out;
    std::size_t start = 0;
    for (;;) {
        const std::size_t comma = list.find(',', start);
        const std::string item = list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        const auto shape = parseShape(item);
        if (!shape) usage("unknown die '" + item + "' in --dice");
        out.push_back(*shape);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    if (out.size() < static_cast<std::size_t>(kMinDice) || out.size() > static_cast<std::size_t>(kMaxDice))
        usage("--dice needs " + std::to_string(kMinDice) + " to " + std::to_string(kMaxDice) + " dice");
    return out;
}

Options parseArgs(int argc, char** argv) {
    if (argc < 2) usage();
    Options o;
    o.command = argv[1];
    if (o.command == "-h" || o.command == "--help") usage();
    if (o.command != "play" && o.command != "stats" && o.command != "sim" && o.command != "faces")
        usage("unknown command '" + o.command + "'");
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) usage("missing value for " + arg);
            return argv[++i];
        };
        try {
            if (arg == "--seed") o.seed = std::stoull(value(), nullptr, 0);
            else if (arg == "--target") o.target = std::stod(value());
            else if (arg == "--p0") o.p0 = value();
            else if (arg == "--p1") o.p1 = value();
            else if (arg == "--games") o.games = std::stol(value());
            else if (arg == "--rolls") o.rolls = std::stol(value());
            else if (arg == "--verbose") o.verbose = true;
            else if (arg == "--chain") o.chain = true;
            else if (arg == "--level") o.level = std::stoi(value());
            else if (arg == "--loading") o.loading = std::stod(value());
            else if (arg == "--samples") o.samples = std::stol(value());
            else if (arg == "--dice") o.dice = parseDiceList(value());
            else if (arg == "--interactive") o.p0 = "human";
            else if (arg == "-h" || arg == "--help") usage();
            else usage("unknown option '" + arg + "'");
        } catch (const std::logic_error&) {
            usage("bad value for " + arg);
        }
    }
    if (o.games <= 0) usage("--games must be positive");
    if (o.rolls <= 0) usage("--rolls must be positive");
    if (o.level < kMinLevel || o.level > kMaxLevel) usage("--level must be 1.." + std::to_string(kMaxLevel));
    if (!(o.loading > 0)) usage("--loading must be positive");
    if (o.samples <= 0) usage("--samples must be positive");
    return o;
}

struct Seat {
    std::string name;
    std::unique_ptr<Bot> bot; // null: human at stdin
    Rng rng{0};
};

std::array<Seat, kNumPlayers> makeSeats(const Options& o, uint64_t seed) {
    std::array<Seat, kNumPlayers> seats;
    const std::array<std::string, kNumPlayers> names{o.p0, o.p1};
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) {
        seats[p].name = names[p];
        seats[p].rng = Rng(deriveSeed(seed, stream::kBot, static_cast<uint64_t>(p)));
        if (names[p] != "human") {
            seats[p].bot = makeBot(names[p]);
            if (!seats[p].bot) usage("unknown player '" + names[p] + "'");
        }
    }
    return seats;
}

// Dice are named by shape; repeated shapes are numbered (d6#1, d6#2).
MatchConfig makeConfig(uint64_t seed, double target, const std::vector<ShapeId>& shapes, int level = 1,
                       double loading = 1.0) {
    MatchConfig c;
    c.seed = seed;
    c.targetScore = target;
    c.level = level;
    c.loading = loading;
    if (shapes.empty()) {
        c.dice = {standardD6("red", {0.80f, 0.10f, 0.10f}), standardD6("blue", {0.10f, 0.25f, 0.85f})};
        return c;
    }
    std::map<ShapeId, int> total, seen;
    for (ShapeId s : shapes) ++total[s];
    for (ShapeId s : shapes) {
        std::string name = shapeName(s);
        if (total[s] > 1) name += "#" + std::to_string(++seen[s]);
        c.dice.push_back(standardDie(s, name, {1, 1, 1}));
    }
    return c;
}

DieIndex askHuman(const Match& m) {
    const std::vector<DieIndex> free = m.freeDice();
    for (;;) {
        std::printf("  your pick [");
        for (std::size_t i = 0; i < free.size(); ++i)
            std::printf("%s%d=%s", i ? ", " : "", free[i], m.die(free[i]).name.c_str());
        std::printf("]: ");
        std::fflush(stdout);
        std::string line;
        if (!std::getline(std::cin, line)) throw std::runtime_error("stdin closed");
        for (DieIndex d : free)
            if (line == std::to_string(d) || line == m.die(d).name) return d;
    }
}

DieIndex choose(Seat& seat, const Match& m, PlayerIndex self) {
    return seat.bot ? seat.bot->choose(m, self, seat.rng) : askHuman(m);
}

// Plays one full match. `onStart` is called when each turn starts (its
// faces are set), `onTurn` after every reveal.
template <typename OnStart, typename OnTurn>
void runMatch(Match& m, std::array<Seat, kNumPlayers>& seats, OnStart&& onStart, OnTurn&& onTurn) {
    for (;;) {
        m.startTurn();
        onStart(m);
        while (m.phase() == Phase::AwaitingPick) {
            const PlayerIndex p = m.currentPicker();
            m.pick(p, choose(seats[p], m, p));
        }
        m.roll();
        m.reveal();
        onTurn(m);
        if (m.phase() == Phase::GameOver) return;
        m.nextTurn();
    }
}

std::string fmt(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

int cmdPlay(const Options& o) {
    Match m(makeConfig(o.seed, o.target, o.dice, o.level, o.loading));
    auto seats = makeSeats(o, o.seed);

    std::printf("match seed=%" PRIu64 " target=%s", o.seed, fmt(o.target).c_str());
    if (o.level > 1) std::printf(" level=%d loading=%s", o.level, fmt(o.loading).c_str());
    std::printf("\n");
    for (DieIndex d = 0; d < m.numDice(); ++d)
        std::printf("  die %d: %s %s\n", d, m.die(d).name.c_str(), m.die(d).distribution->describe().c_str());
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) std::printf("  P%d: %s\n", p, seats[p].name.c_str());

    // Levels 2+: the faces and hidden weights, whenever a die's change (they
    // take effect in a turn's roll, so print them after it, before the turn
    // line).
    std::vector<std::string> shown(static_cast<std::size_t>(m.numDice()));
    auto printFaces = [&](const Match& mm) {
        if (mm.level() == 1) return;
        for (DieIndex d = 0; d < mm.numDice(); ++d) {
            std::string line;
            for (const ValuePtr& v : mm.faceValues(d)) line += " " + v->displayScore().text;
            line += " | weights";
            char w[16];
            for (double x : mm.hiddenWeights(d)) {
                std::snprintf(w, sizeof w, " %.3f", x);
                line += w;
            }
            if (line == shown[static_cast<std::size_t>(d)]) continue;
            shown[static_cast<std::size_t>(d)] = line;
            std::printf("  turn %3d %-5s faces%s\n", mm.turn(), mm.die(d).name.c_str(), line.c_str());
        }
    };
    runMatch(m, seats, [](const Match&) {}, [&](const Match& mm) {
        printFaces(mm);
        // Level 5: presets that changed a die after it settled.
        const RollRequest& roll = mm.currentRoll();
        for (DieIndex d = 0; d < mm.numDice(); ++d) {
            const auto i = static_cast<std::size_t>(d);
            if (roll.presetOfDie.empty() || roll.presetOfDie[i] == Preset::None) continue;
            const std::string before = roll.settledValueOfDie[i]->displayScore().text;
            const std::string after = roll.valueOfDie[i]->displayScore().text;
            std::printf("  turn %3d %-5s preset %-13s %s%s%s\n", mm.turn(), mm.die(d).name.c_str(),
                        presetName(roll.presetOfDie[i]), before.c_str(), before == after ? "" : " -> ",
                        before == after ? "" : after.c_str());
        }
        const TurnRecord& r = mm.history().back();
        const PlayerIndex f = r.firstPicker;
        auto value = [&](DieIndex d) { return r.valueOfDie[static_cast<std::size_t>(d)]->displayScore().text; };
        std::printf("turn %3d: P%d picks %-4s | P0 %-4s %3s  P1 %-4s %3s | score %s-%s | throw=%016" PRIx64,
                    r.turn, f, mm.die(r.dieOfPlayer[f]).name.c_str(), mm.die(r.dieOfPlayer[0]).name.c_str(),
                    value(r.dieOfPlayer[0]).c_str(), mm.die(r.dieOfPlayer[1]).name.c_str(),
                    value(r.dieOfPlayer[1]).c_str(), fmt(r.scoresAfter[0]).c_str(), fmt(r.scoresAfter[1]).c_str(),
                    r.throwSeed);
        // Dice nobody took (rolled, not scored).
        for (DieIndex d = 0; d < mm.numDice(); ++d)
            if (d != r.dieOfPlayer[0] && d != r.dieOfPlayer[1])
                std::printf(" | %s %s", mm.die(d).name.c_str(), value(d).c_str());
        std::printf("\n");
    });

    const PlayerIndex w = *m.winner();
    std::printf("winner: P%d (%s) after %d turns, %s-%s\n", w, seats[w].name.c_str(), m.turn(),
                fmt(m.score(0)).c_str(), fmt(m.score(1)).c_str());
    return 0;
}

struct Histogram {
    std::map<double, uint64_t> counts;
    uint64_t total = 0;
    void add(double v) {
        ++counts[v];
        ++total;
    }
};

// Prints the histogram against the distribution's finite support (if any) with
// a chi-square goodness-of-fit p-value. Without a distribution (values from
// mixed dice), just the counts.
void reportHistogram(const char* label, const Histogram& h, const Distribution* dist) {
    if (dist) std::printf("%s (n=%" PRIu64 ", %s)\n", label, h.total, dist->describe().c_str());
    else std::printf("%s (n=%" PRIu64 ", mixed dice)\n", label, h.total);
    const auto support = dist ? dist->finiteSupport() : std::vector<WeightedValue>{};
    if (support.empty()) {
        for (const auto& [v, c] : h.counts) std::printf("  %8s: %" PRIu64 "\n", fmt(v).c_str(), c);
        return;
    }
    double chi2 = 0.0;
    uint64_t matched = 0;
    for (const auto& wv : support) {
        const double v = wv.value->numberize();
        const auto it = h.counts.find(v);
        const uint64_t c = it == h.counts.end() ? 0 : it->second;
        matched += c;
        const double expected = wv.probability * static_cast<double>(h.total);
        chi2 += (c - expected) * (c - expected) / expected;
        std::printf("  %8s: %10" PRIu64 "  (%.4f, expected %.4f)\n", wv.value->displayScore().text.c_str(), c,
                    static_cast<double>(c) / static_cast<double>(h.total), wv.probability);
    }
    const int dof = static_cast<int>(support.size()) - 1;
    std::printf("  chi2=%.3f dof=%d p=%.4f%s\n", chi2, dof, cli::chiSquarePValue(chi2, dof),
                matched == h.total ? "" : "  [WARNING: values outside support]");
}

int cmdStats(const Options& o) {
    if (o.p0 == "human" || o.p1 == "human") usage("stats needs two bots");

    const auto dice = makeConfig(0, o.target, o.dice).dice;
    std::vector<Histogram> byDie(dice.size());
    std::array<Histogram, kNumPlayers> byPlayer;
    std::array<uint64_t, kNumPlayers> wins{}, firstPicks{}, winsWhenFirstAtTurn1{}, firstAtTurn1{};
    uint64_t turns = 0, maxTurns = 0, bothCrossedDecided = 0, bothCrossedTied = 0;

    for (long g = 0; g < o.games; ++g) {
        const uint64_t seed = deriveSeed(o.seed, kMatchStream, static_cast<uint64_t>(g));
        Match m(makeConfig(seed, o.target, o.dice, o.level, o.loading));
        auto seats = makeSeats(o, seed);
        runMatch(m, seats, [](const Match&) {}, [&](const Match& mm) {
            const TurnRecord& r = mm.history().back();
            ++firstPicks[r.firstPicker];
            for (std::size_t d = 0; d < byDie.size(); ++d) byDie[d].add(r.valueOfDie[d]->numberize());
            for (PlayerIndex p = 0; p < kNumPlayers; ++p)
                byPlayer[p].add(r.valueOfDie[static_cast<std::size_t>(r.dieOfPlayer[p])]->numberize());
            const bool both = r.scoresAfter[0] >= o.target && r.scoresAfter[1] >= o.target;
            if (both && r.scoresAfter[0] == r.scoresAfter[1]) ++bothCrossedTied;
            else if (both && mm.phase() == Phase::GameOver) ++bothCrossedDecided;
        });
        const PlayerIndex w = *m.winner();
        const PlayerIndex f1 = m.history().front().firstPicker;
        ++wins[w];
        ++firstAtTurn1[f1];
        if (w == f1) ++winsWhenFirstAtTurn1[f1];
        turns += static_cast<uint64_t>(m.turn());
        if (static_cast<uint64_t>(m.turn()) > maxTurns) maxTurns = static_cast<uint64_t>(m.turn());
    }

    const double n = static_cast<double>(o.games);
    std::printf("stats seed=%" PRIu64 " games=%ld target=%s P0=%s P1=%s", o.seed, o.games, fmt(o.target).c_str(),
                o.p0.c_str(), o.p1.c_str());
    if (o.level > 1) std::printf(" level=%d loading=%s", o.level, fmt(o.loading).c_str());
    std::printf("\n\n");

    // On levels 2+ faces and weights vary from game to game: counts only.
    const bool fixedDice = o.level == 1;
    for (std::size_t d = 0; d < dice.size(); ++d) {
        const std::string label = "die " + std::to_string(d) + " (" + dice[d].name + ")";
        reportHistogram(label.c_str(), byDie[d], fixedDice ? dice[d].distribution.get() : nullptr);
    }
    // What a player receives follows one distribution only if all dice share it.
    bool sameDice = fixedDice;
    for (const DieSpec& d : dice) sameDice = sameDice && d.distribution->describe() == dice[0].distribution->describe();
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) {
        const std::string label = "value received by P" + std::to_string(p);
        reportHistogram(label.c_str(), byPlayer[p], sameDice ? dice[0].distribution.get() : nullptr);
    }

    const double totalTurns = static_cast<double>(turns);
    const double z = (static_cast<double>(firstPicks[0]) - totalTurns / 2.0) / std::sqrt(totalTurns / 4.0);
    std::printf("\nfirst picker: P0 %" PRIu64 " (%.4f)  P1 %" PRIu64 " (%.4f)  z=%.3f\n", firstPicks[0],
                firstPicks[0] / totalTurns, firstPicks[1], firstPicks[1] / totalTurns, z);
    std::printf("wins: P0 %" PRIu64 " (%.4f)  P1 %" PRIu64 " (%.4f)\n", wins[0], wins[0] / n, wins[1], wins[1] / n);
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) {
        std::printf("  P%d picked first on turn 1 in %" PRIu64 " games, won %.4f of those\n", p, firstAtTurn1[p],
                    firstAtTurn1[p] ? static_cast<double>(winsWhenFirstAtTurn1[p]) / firstAtTurn1[p] : 0.0);
    }
    std::printf("turns per match: mean %.3f  max %" PRIu64 "\n", totalTurns / n, maxTurns);
    std::printf("both crossed target: decided by higher total %" PRIu64 ", tied and continued %" PRIu64 "\n",
                bothCrossedDecided, bothCrossedTied);
    return 0;
}

// Sample faces of every family for each die shape, with their average.
int cmdFaces(const Options& o) {
    const std::vector<ShapeId> shapes = o.dice.empty() ? std::vector<ShapeId>{ShapeId::D6} : o.dice;
    std::printf("faces seed=%" PRIu64 " samples=%ld\n", o.seed, o.samples);
    for (std::size_t s = 0; s < shapes.size(); ++s) {
        for (int f = 0; f < kFaceFamilyCount; ++f) {
            const auto family = static_cast<FaceFamily>(f);
            for (long k = 0; k < o.samples; ++k) {
                Rng rng(deriveSeed(o.seed, static_cast<uint64_t>(s * 16 + static_cast<std::size_t>(f)), static_cast<uint64_t>(k)));
                const std::vector<int64_t> faces = sampleFaceValues(rng, shapes[s], family);
                double sum = 0;
                std::printf("%-4s %-13s", shapeName(shapes[s]), faceFamilyName(family));
                for (int64_t v : faces) {
                    std::printf(" %3" PRId64, v);
                    sum += static_cast<double>(v);
                }
                std::printf("   (average %.2f)\n", sum / static_cast<double>(faces.size()));
            }
        }
    }
    return 0;
}

#ifdef DICE_HAVE_SIM
// FNV-1a over the raw bytes of every recorded pose: equal hashes on two
// platforms mean bit-identical trajectories.
uint64_t hashTrajectory(const sim::Trajectory& t, uint64_t h = 0xcbf29ce484222325ull) {
    for (std::size_t f = 0; f < t.frameCount(); ++f) {
        for (std::size_t d = 0; d < t.numDice(); ++d) {
            unsigned char bytes[sizeof(sim::Pose)];
            std::memcpy(bytes, &t.at(f, d), sizeof bytes);
            for (unsigned char b : bytes) h = (h ^ b) * 0x100000001b3ull;
        }
    }
    return h;
}

int cmdSim(const Options& o) {
    const sim::RollSimulator simulator;
    const std::vector<ShapeId> shapes = o.dice.empty() ? std::vector<ShapeId>{ShapeId::D6, ShapeId::D6} : o.dice;

    // How often each reading (face, or corner on the d4) ended up on top.
    std::map<ShapeId, std::vector<uint64_t>> topCounts;
    for (ShapeId s : shapes) topCounts[s].assign(static_cast<std::size_t>(faceCount(s)), 0);
    std::map<std::size_t, uint64_t> hopCounts;
    uint64_t unsettled = 0, notFlat = 0, combined = 0xcbf29ce484222325ull;
    double totalDuration = 0, maxDuration = 0;

    // --chain: the dice start on the table and every roll starts where the
    // previous one left them.
    std::vector<sim::Pose> resting = sim::restingLayout(simulator.config(), shapes);
    const auto start = std::chrono::steady_clock::now();
    for (long r = 0; r < o.rolls; ++r) {
        const uint64_t throwSeed = deriveSeed(o.seed, stream::kThrow, static_cast<uint64_t>(r));
        const sim::RollResult res =
            o.chain ? simulator.simulateFrom(throwSeed, shapes, resting) : simulator.simulate(throwSeed, shapes);
        if (o.chain)
            for (std::size_t d = 0; d < shapes.size(); ++d) resting[d] = res.trajectory.final(d);
        const double duration = res.trajectory.duration();
        totalDuration += duration;
        if (duration > maxDuration) maxDuration = duration;
        ++hopCounts[res.hops.size()];
        if (!res.settled) ++unsettled;
        if (!res.allFlat) ++notFlat;
        for (std::size_t d = 0; d < shapes.size(); ++d) ++topCounts[shapes[d]][static_cast<std::size_t>(res.top[d].reading)];
        combined = hashTrajectory(res.trajectory, combined);

        if (o.verbose) {
            std::printf("roll %4ld: %4zu frames %6.3fs hops %zu%s%s top", r, res.trajectory.frameCount(), duration,
                        res.hops.size(), res.settled ? "" : " TIMEOUT", res.allFlat ? "" : " COCKED");
            for (const auto& tr : res.top) std::printf(" %d(%.4f)", tr.reading, tr.cosine);
            std::printf(" | hash %016" PRIx64, hashTrajectory(res.trajectory));
            for (std::size_t d = 0; d < res.trajectory.numDice(); ++d) {
                const sim::Pose& p = res.trajectory.final(d);
                std::printf(" | d%zu (%.3f, %.3f, %.3f)", d, p.position.x, p.position.y, p.position.z);
            }
            std::printf("\n");
        }
    }
    const double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    std::printf("sim seed=%" PRIu64 " rolls=%ld%s\n", o.seed, o.rolls, o.chain ? " chained" : "");
    std::printf("roll duration: mean %.3fs  max %.3fs\n", totalDuration / o.rolls, maxDuration);
    std::printf("hops per roll:");
    for (const auto& [hops, count] : hopCounts) std::printf("  %zu:%" PRIu64, hops, count);
    std::printf("\nunsettled (timeout): %" PRIu64 "  not flat at end: %" PRIu64 "\n", unsettled, notFlat);
    for (const auto& [shape, counts] : topCounts) {
        if (topCounts.size() == 1) std::printf("physical top faces (labels are remapped later):");
        else std::printf("physical top readings, %s:", shapeName(shape));
        for (std::size_t f = 0; f < counts.size(); ++f) std::printf("  %zu:%" PRIu64, f, counts[f]);
        std::printf("\n");
    }
    std::printf("trajectory hash: %016" PRIx64 "\n", combined);
    std::fprintf(stderr, "simulated %ld rolls in %.3fs (%.2f ms/roll)\n", o.rolls, elapsed, 1000 * elapsed / o.rolls);
    return 0;
}
#endif

} // namespace

int main(int argc, char** argv) {
    const Options o = parseArgs(argc, argv);
    try {
        if (o.command == "play") return cmdPlay(o);
        if (o.command == "stats") return cmdStats(o);
        if (o.command == "faces") return cmdFaces(o);
#ifdef DICE_HAVE_SIM
        return cmdSim(o);
#else
        usage("this dice_cli was built without dice_sim");
#endif
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
