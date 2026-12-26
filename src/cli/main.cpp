// dice_cli: headless driver for the dice game rules.
//
//   dice_cli play  [--seed S] [--target X] [--p0 NAME] [--p1 NAME] [--interactive]
//   dice_cli stats [--seed S] [--target X] [--p0 NAME] [--p1 NAME] [--games N]
//
// NAME is "human" or a registered bot name. Output for a given seed is meant to
// be byte-identical across platforms (native vs emscripten/node).

#include <array>
#include <cinttypes>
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
#include "dice/core/match.h"
#include "dice/core/rng.h"
#include "stats.h"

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
};

[[noreturn]] void usage(const std::string& error = {}) {
    if (!error.empty()) std::fprintf(stderr, "error: %s\n\n", error.c_str());
    std::fprintf(stderr,
                 "usage:\n"
                 "  dice_cli play  [--seed S] [--target X] [--p0 NAME] [--p1 NAME] [--interactive]\n"
                 "  dice_cli stats [--seed S] [--target X] [--p0 NAME] [--p1 NAME] [--games N]\n"
                 "NAME is 'human' or one of:");
    for (const auto& n : botNames()) std::fprintf(stderr, " %s", n.c_str());
    std::fprintf(stderr, "\n");
    std::exit(error.empty() ? 0 : 2);
}

Options parseArgs(int argc, char** argv) {
    if (argc < 2) usage();
    Options o;
    o.command = argv[1];
    if (o.command == "-h" || o.command == "--help") usage();
    if (o.command != "play" && o.command != "stats") usage("unknown command '" + o.command + "'");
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
            else if (arg == "--interactive") o.p0 = "human";
            else if (arg == "-h" || arg == "--help") usage();
            else usage("unknown option '" + arg + "'");
        } catch (const std::logic_error&) {
            usage("bad value for " + arg);
        }
    }
    if (o.games <= 0) usage("--games must be positive");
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

MatchConfig makeConfig(uint64_t seed, double target) {
    MatchConfig c;
    c.seed = seed;
    c.targetScore = target;
    c.dice = {standardD6("red", {0.80f, 0.10f, 0.10f}), standardD6("blue", {0.10f, 0.25f, 0.85f})};
    return c;
}

DieIndex askHuman(const Match& m) {
    for (;;) {
        std::printf("  your pick [0=%s, 1=%s]: ", m.die(0).name.c_str(), m.die(1).name.c_str());
        std::fflush(stdout);
        std::string line;
        if (!std::getline(std::cin, line)) throw std::runtime_error("stdin closed");
        if (line == "0" || line == m.die(0).name) return 0;
        if (line == "1" || line == m.die(1).name) return 1;
    }
}

DieIndex choose(Seat& seat, const Match& m, PlayerIndex self) {
    return seat.bot ? seat.bot->choose(m, self, seat.rng) : askHuman(m);
}

// Plays one full match. `onTurn` is called after every reveal.
template <typename OnTurn>
void runMatch(Match& m, std::array<Seat, kNumPlayers>& seats, OnTurn&& onTurn) {
    for (;;) {
        m.startTurn();
        const PlayerIndex first = m.firstPicker();
        m.pick(first, choose(seats[first], m, first));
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
    Match m(makeConfig(o.seed, o.target));
    auto seats = makeSeats(o, o.seed);

    std::printf("match seed=%" PRIu64 " target=%s\n", o.seed, fmt(o.target).c_str());
    for (DieIndex d = 0; d < kNumDice; ++d)
        std::printf("  die %d: %s %s\n", d, m.die(d).name.c_str(), m.die(d).distribution->describe().c_str());
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) std::printf("  P%d: %s\n", p, seats[p].name.c_str());

    runMatch(m, seats, [](const Match& mm) {
        const TurnRecord& r = mm.history().back();
        const PlayerIndex f = r.firstPicker;
        std::printf("turn %3d: P%d picks %-4s | P0 %-4s %3s  P1 %-4s %3s | score %s-%s | throw=%016" PRIx64 "\n",
                    r.turn, f, mm.die(r.dieOfPlayer[f]).name.c_str(), mm.die(r.dieOfPlayer[0]).name.c_str(),
                    r.valueOfDie[r.dieOfPlayer[0]]->displayScore().text.c_str(),
                    mm.die(r.dieOfPlayer[1]).name.c_str(),
                    r.valueOfDie[r.dieOfPlayer[1]]->displayScore().text.c_str(), fmt(r.scoresAfter[0]).c_str(),
                    fmt(r.scoresAfter[1]).c_str(), r.throwSeed);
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
// a chi-square goodness-of-fit p-value.
void reportHistogram(const char* label, const Histogram& h, const Distribution& dist) {
    std::printf("%s (n=%" PRIu64 ", %s)\n", label, h.total, dist.describe().c_str());
    const auto support = dist.finiteSupport();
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

    std::array<Histogram, kNumDice> byDie;
    std::array<Histogram, kNumPlayers> byPlayer;
    std::array<uint64_t, kNumPlayers> wins{}, firstPicks{}, winsWhenFirstAtTurn1{}, firstAtTurn1{};
    uint64_t turns = 0, maxTurns = 0, bothCrossedDecided = 0, bothCrossedTied = 0;

    for (long g = 0; g < o.games; ++g) {
        const uint64_t seed = deriveSeed(o.seed, kMatchStream, static_cast<uint64_t>(g));
        Match m(makeConfig(seed, o.target));
        auto seats = makeSeats(o, seed);
        runMatch(m, seats, [&](const Match& mm) {
            const TurnRecord& r = mm.history().back();
            ++firstPicks[r.firstPicker];
            for (DieIndex d = 0; d < kNumDice; ++d) byDie[d].add(r.valueOfDie[d]->numberize());
            for (PlayerIndex p = 0; p < kNumPlayers; ++p)
                byPlayer[p].add(r.valueOfDie[r.dieOfPlayer[p]]->numberize());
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

    const auto dice = makeConfig(0, o.target).dice;
    const double n = static_cast<double>(o.games);
    std::printf("stats seed=%" PRIu64 " games=%ld target=%s P0=%s P1=%s\n\n", o.seed, o.games,
                fmt(o.target).c_str(), o.p0.c_str(), o.p1.c_str());

    for (DieIndex d = 0; d < kNumDice; ++d) {
        const std::string label = "die " + std::to_string(d) + " (" + dice[d].name + ")";
        reportHistogram(label.c_str(), byDie[d], *dice[d].distribution);
    }
    for (PlayerIndex p = 0; p < kNumPlayers; ++p) {
        const std::string label = "value received by P" + std::to_string(p);
        reportHistogram(label.c_str(), byPlayer[p], *dice[0].distribution);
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

} // namespace

int main(int argc, char** argv) {
    const Options o = parseArgs(argc, argv);
    try {
        return o.command == "play" ? cmdPlay(o) : cmdStats(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
