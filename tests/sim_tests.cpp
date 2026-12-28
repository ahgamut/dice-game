// Tests for dice_sim (shapes, labels, Jolt roll pre-simulation). Exits
// non-zero on failure.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

#include "dice/core/rng.h"
#include "dice/sim/labels.h"
#include "dice/sim/playback.h"
#include "dice/sim/roll_sim.h"
#include "dice/sim/shapes.h"
#include "dice/sim/trajectory.h"

namespace {

using namespace dice;
using namespace dice::sim;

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

const std::vector<ShapeId> kTwoD6{ShapeId::D6, ShapeId::D6};

bool samePose(const Pose& a, const Pose& b) { return std::memcmp(&a, &b, sizeof(Pose)) == 0; }

bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

Vec3f cross(const Vec3f& a, const Vec3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float dot(const Vec3f& a, const Vec3f& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3f sub(const Vec3f& a, const Vec3f& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float length(const Vec3f& a) { return std::sqrt(dot(a, a)); }

void testTopReading() {
    const ShapeGeometry& d6 = shapeGeometry(ShapeId::D6);
    CHECK(topReading(d6, Quatf{}).reading == 2); // +Y up at identity
    CHECK(near(topReading(d6, Quatf{}).cosine, 1.0f));

    // +90 degrees about X maps -Z to +Y.
    const float s = std::sqrt(0.5f);
    const TopReading t = topReading(d6, Quatf{s, 0, 0, s});
    CHECK(t.reading == 5);
    CHECK(near(t.cosine, 1.0f));

    // 45 degrees about Z: tilted onto an edge, two faces tie at cos 45.
    const float c = std::cos(0.3926991f), sn = std::sin(0.3926991f);
    CHECK(near(topReading(d6, Quatf{0, 0, sn, c}).cosine, std::sqrt(0.5f), 1e-4f));

    // Every other shape rests flat at identity with reading 0 up; the d4 is
    // read at its top corner.
    for (ShapeId id : kAllShapes) {
        if (id == ShapeId::D6) continue;
        const TopReading top = topReading(shapeGeometry(id), Quatf{});
        CHECK(top.reading == 0 && near(top.cosine, 1.0f));
    }
}

void testTrajectorySample() {
    Trajectory t(0.5f, 1);
    t.push({Pose{{0, 0, 0}, {0, 0, 0, 1}}});
    t.push({Pose{{2, 4, 6}, {0, 0, 0, 1}}});
    CHECK(t.frameCount() == 2);
    CHECK(near(t.duration(), 0.5f));
    CHECK(samePose(t.sample(-1.0f, 0), t.at(0, 0)));
    CHECK(samePose(t.sample(9.0f, 0), t.at(1, 0)));
    const Pose mid = t.sample(0.25f, 0);
    CHECK(near(mid.position.x, 1) && near(mid.position.y, 2) && near(mid.position.z, 3));

    // Orientation interpolation stays normalized and takes the short arc.
    Trajectory r(1.0f, 1);
    r.push({Pose{{}, {0, 0, 0, 1}}});
    r.push({Pose{{}, {0, 0, 0, -1}}}); // same rotation, opposite sign
    const Quatf q = r.sample(0.5f, 0).orientation;
    CHECK(near(std::fabs(q.w), 1.0f));
}

void testDeterministic() {
    const RollSimulator sim;
    const std::vector<ShapeId> mixed{ShapeId::D20, ShapeId::D4, ShapeId::D10, ShapeId::D12};
    for (const auto& shapes : {kTwoD6, mixed}) {
        for (uint64_t seed : {1ull, 2ull, 0xfeedfaceull}) {
            const RollResult a = sim.simulate(seed, shapes);
            const RollResult b = sim.simulate(seed, shapes);
            CHECK(a.trajectory.frameCount() == b.trajectory.frameCount());
            bool same = a.trajectory.frameCount() == b.trajectory.frameCount();
            for (std::size_t f = 0; same && f < a.trajectory.frameCount(); ++f)
                for (std::size_t d = 0; d < shapes.size(); ++d)
                    same = same && samePose(a.trajectory.at(f, d), b.trajectory.at(f, d));
            CHECK(same);
        }
    }
    const RollResult x = sim.simulate(1, kTwoD6);
    const RollResult y = sim.simulate(2, kTwoD6);
    CHECK(!samePose(x.trajectory.final(0), y.trajectory.final(0)));
}

// Many rolls: every one settles flat on the floor, and no die ever leaves the
// tray or sinks through the floor (no tunneling). A die's center stays at
// least its inradius (face flush) from the floor, walls and ceiling.
// `chained`: each roll starts where the last one ended (simulateFrom, as in
// the game), from the resting layout; otherwise every roll is a throw.
void checkManyRolls(const std::vector<ShapeId>& shapes, int rolls, uint64_t seedBase, bool chained = false) {
    const RollSimulator sim;
    std::vector<Pose> start = restingLayout(sim.config(), shapes);
    double travel = 0;
    const RollConfig& c = sim.config();
    const float slack = 0.01f; // tolerated penetration into walls and ceiling
    // Hard landings (and dice landing on dice) can briefly sink a die into
    // the floor. Measured over 1500 mixed rolls: at most 0.038 (a d4), and
    // never for more than 2 frames (8 ms) in a row; two d6 alone stay under
    // 0.012.
    const float floorSlack = 0.05f;
    int hopsTotal = 0;
    double totalDuration = 0;
    for (int r = 0; r < rolls; ++r) {
        const uint64_t seed = deriveSeed(seedBase, stream::kThrow, static_cast<uint64_t>(r));
        const RollResult res = chained ? sim.simulateFrom(seed, shapes, start) : sim.simulate(seed, shapes);
        const Trajectory& t = res.trajectory;
        if (chained) {
            // Frame 0 is exactly where the dice lay.
            bool exact = true;
            for (std::size_t d = 0; d < shapes.size(); ++d) {
                exact = exact && samePose(t.at(0, d), start[d]);
                travel += std::hypot(t.final(d).position.x - start[d].position.x, t.final(d).position.z - start[d].position.z);
                start[d] = t.final(d);
            }
            CHECK(exact);
        }
        CHECK(res.settled);
        CHECK(res.allFlat);
        CHECK(res.top.size() == shapes.size());
        CHECK(t.duration() < c.maxSeconds);
        hopsTotal += static_cast<int>(res.hops.size());
        totalDuration += t.duration();

        bool inside = true;
        for (std::size_t f = 0; f < t.frameCount(); ++f) {
            for (std::size_t d = 0; d < shapes.size(); ++d) {
                const float in = shapeGeometry(shapes[d]).inradius * c.dieEdge;
                const Vec3f& p = t.at(f, d).position;
                inside = inside && std::fabs(p.x) <= c.trayHalfWidth - in + slack &&
                         std::fabs(p.z) <= c.trayHalfDepth - in + slack && p.y >= in - floorSlack &&
                         p.y <= c.ceilingHeight - in + slack;
            }
        }
        CHECK(inside);
        if (!inside) std::fprintf(stderr, "  roll %d left the tray\n", r);

        for (std::size_t d = 0; d < shapes.size(); ++d) {
            const ShapeGeometry& g = shapeGeometry(shapes[d]);
            const Pose& p = t.final(d);
            // On the floor: at its flat height, or a little above it when it
            // is propped on another die but still within the flatness limit
            // (with many dice this happens about once in 400 dice).
            const float flat = g.restHeight() * c.dieEdge;
            const bool onFloor = p.position.y >= flat - floorSlack && p.position.y <= flat + c.restingHeightTolerance;
            CHECK(onFloor);
            if (!onFloor)
                std::fprintf(stderr, "  roll %d die %zu (%s): rests at y=%.4f, flat height %.4f\n", r, d,
                             shapeName(shapes[d]), p.position.y, flat);
            if (shapes.size() <= 2) CHECK(near(p.position.y, flat, 0.03f)); // alone, dice settle fully flat
            const TopReading tr = topReading(g, p.orientation);
            CHECK(tr.reading == res.top[d].reading);
            CHECK(tr.cosine >= c.flatCosine);
        }
        for (const HopEvent& h : res.hops) CHECK(h.frame < t.frameCount() && h.die < shapes.size());
    }
    std::string names;
    for (ShapeId s : shapes) names += std::string(names.empty() ? "" : ",") + shapeName(s);
    std::printf("  %-22s %d rolls, mean %.3fs, %d hops", names.c_str(), rolls, totalDuration / rolls, hopsTotal);
    if (chained) {
        // The dice really move to a new spot on the tray.
        const double meanTravel = travel / (rolls * static_cast<double>(shapes.size()));
        CHECK(meanTravel > 1.5);
        std::printf(", mean travel %.2f", meanTravel);
    }
    std::printf("\n");
}

void testManyRolls() { checkManyRolls(kTwoD6, 300, 42); }

void testRollsFromRest() {
    using S = ShapeId;
    checkManyRolls(kTwoD6, 150, 21, true);
    checkManyRolls({S::D4, S::D20}, 80, 22, true);
    checkManyRolls({S::D20, S::D12, S::D10, S::D8, S::D6, S::D4}, 60, 23, true);

    // Deterministic, and a different seed rolls differently.
    const RollSimulator sim;
    const std::vector<ShapeId> shapes{S::D8, S::D12, S::D6};
    const std::vector<Pose> start = restingLayout(sim.config(), shapes);
    const RollResult a = sim.simulateFrom(9, shapes, start), b = sim.simulateFrom(9, shapes, start);
    bool same = a.trajectory.frameCount() == b.trajectory.frameCount();
    for (std::size_t f = 0; same && f < a.trajectory.frameCount(); ++f)
        for (std::size_t d = 0; d < shapes.size(); ++d) same = same && samePose(a.trajectory.at(f, d), b.trajectory.at(f, d));
    CHECK(same);
    CHECK(!samePose(sim.simulateFrom(10, shapes, start).trajectory.final(0), a.trajectory.final(0)));
    bool threw = false;
    try {
        sim.simulateFrom(9, shapes, {start[0]});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

// Compact screens: a grid of fixed spots, and rolls that spin in place.
void testSpinInPlace() {
    const RollConfig c;
    for (std::size_t n = 2; n <= 6; ++n) {
        std::vector<ShapeId> shapes;
        for (std::size_t i = 0; i < n; ++i) shapes.push_back(kAllShapes[i % kAllShapes.size()]);
        Vec3f extent;
        const std::vector<Pose> grid = gridLayout(c, shapes, &extent);
        bool spaced = true, inside = true;
        for (std::size_t i = 0; i < n; ++i) {
            inside = inside && std::fabs(grid[i].position.x) < extent.x && std::fabs(grid[i].position.z) < extent.z &&
                     std::fabs(grid[i].position.x) < c.trayHalfWidth - 1 && std::fabs(grid[i].position.z) < c.trayHalfDepth - 1;
            for (std::size_t j = i + 1; j < n; ++j)
                spaced = spaced && std::hypot(grid[i].position.x - grid[j].position.x, grid[i].position.z - grid[j].position.z) > 2.0f;
        }
        CHECK(spaced);
        CHECK(inside);

        // From the resting row to the grid, spinning on the way.
        const std::vector<Pose> start = restingLayout(c, shapes);
        for (uint64_t seed = 0; seed < 20; ++seed) {
            const RollResult r = spinInPlace(c, seed, shapes, start, grid);
            const Trajectory& t = r.trajectory;
            CHECK(r.settled && r.allFlat && r.top.size() == n && r.hops.empty());
            CHECK(t.duration() > 0.8f && t.duration() < 1.4f);
            bool exact = true, landed = true, spun = true;
            for (std::size_t d = 0; d < n; ++d) {
                const ShapeGeometry& g = shapeGeometry(shapes[d]);
                exact = exact && samePose(t.at(0, d), start[d]);
                const Pose& f = t.final(d);
                const TopReading top = topReading(g, f.orientation);
                landed = landed && near(f.position.x, grid[d].position.x, 1e-4f) && near(f.position.z, grid[d].position.z, 1e-4f) &&
                         near(f.position.y, g.restHeight(), 1e-4f) && top.cosine > 0.9999f && top.reading == r.top[d].reading;
                spun = spun && relabelTime(t, d) < 0.3f * t.duration(); // tumbling right away (120 degrees early on)
            }
            CHECK(exact);
            CHECK(landed);
            CHECK(spun);
        }
        const RollResult a = spinInPlace(c, 7, shapes, start, grid), b = spinInPlace(c, 7, shapes, start, grid);
        CHECK(samePose(a.trajectory.final(0), b.trajectory.final(0)) && a.trajectory.frameCount() == b.trajectory.frameCount());
    }
}

// Label swaps happen mid-tumble: once a die has turned 120 degrees.
void testRelabelTime() {
    const RollSimulator sim;
    const std::vector<Pose> start = restingLayout(sim.config(), kTwoD6);
    for (uint64_t seed = 0; seed < 20; ++seed) {
        const RollResult res = sim.simulateFrom(seed, kTwoD6, start);
        for (std::size_t d = 0; d < 2; ++d) {
            const float t = relabelTime(res.trajectory, d);
            CHECK(t > 0 && t < res.trajectory.duration());
            const Quatf& q0 = res.trajectory.at(0, d).orientation;
            const Quatf q = res.trajectory.sample(t, d).orientation;
            CHECK(std::fabs(q0.x * q.x + q0.y * q.y + q0.z * q.z + q0.w * q.w) <= std::cos(1.05f) + 1e-4f);
        }
    }
}

void testManyRollsAllShapes() {
    using S = ShapeId;
    checkManyRolls({S::D4, S::D4}, 80, 1);
    checkManyRolls({S::D8, S::D10}, 80, 2);
    checkManyRolls({S::D12, S::D20}, 80, 3);
    checkManyRolls({S::D4, S::D6, S::D8}, 60, 4);
    checkManyRolls({S::D20, S::D12, S::D10, S::D8, S::D6, S::D4}, 60, 5);
    checkManyRolls({S::D20, S::D20, S::D20, S::D20, S::D20, S::D20}, 40, 6);
}

// Cocked dice get a magic hop: find a few rolls that need one and check the
// hop is visible (the die leaves the floor) and the roll still ends flat.
void testMagicHop() {
    const RollSimulator sim;
    const ShapeGeometry& d6 = shapeGeometry(ShapeId::D6);
    int found = 0;
    for (uint64_t r = 0; r < 5000 && found < 3; ++r) {
        const RollResult res = sim.simulate(deriveSeed(7, stream::kThrow, r), kTwoD6);
        if (res.hops.empty()) continue;
        ++found;
        CHECK(res.settled && res.allFlat);
        for (const HopEvent& h : res.hops) {
            const Trajectory& t = res.trajectory;
            // At the hop the die is at rest but not flat on the floor.
            const Pose& before = t.at(h.frame, h.die);
            CHECK(topReading(d6, before.orientation).cosine < sim.config().flatCosine ||
                  before.position.y > d6.restHeight() + sim.config().restingHeightTolerance);
            float peak = before.position.y;
            for (std::size_t f = h.frame; f < t.frameCount() && f < h.frame + 120; ++f)
                peak = std::fmax(peak, t.at(f, h.die).position.y);
            CHECK(peak > before.position.y + 0.3f);
        }
    }
    CHECK(found == 3);
    std::printf("  found %d rolls with hops\n", found);
}

// Each shape is a proper convex polyhedron in the right size and layout.
void testGeometry() {
    for (ShapeId id : kAllShapes) {
        const ShapeGeometry& g = shapeGeometry(id);
        const int n = faceCount(id);
        CHECK(g.id == id);
        CHECK(static_cast<int>(g.readings.size()) == n && static_cast<int>(g.baseLabels.size()) == n);
        CHECK(g.faces.size() == g.faceNormals.size());
        CHECK(static_cast<int>(g.faces.size()) == (id == ShapeId::D4 ? 4 : n));
        CHECK(g.readsCorner == (id == ShapeId::D4));
        CHECK(g.inradius > 0.25f && g.inradius < 0.7f);
        CHECK(g.convexRadius > 0 && g.convexRadius < g.inradius / 2);

        // Euler's formula, planar faces at the inradius, counterclockwise
        // corners seen from outside, everything inside every face plane.
        std::size_t corners = 0;
        bool planar = true, ccw = true, convex = true, unit = true;
        for (std::size_t f = 0; f < g.faces.size(); ++f) {
            const auto& face = g.faces[f];
            const Vec3f& nrm = g.faceNormals[f];
            unit = unit && near(length(nrm), 1.0f, 1e-5f);
            corners += face.size();
            for (std::size_t k = 0; k < face.size(); ++k) {
                const Vec3f& a = g.vertices[static_cast<std::size_t>(face[k])];
                const Vec3f& b = g.vertices[static_cast<std::size_t>(face[(k + 1) % face.size()])];
                const Vec3f& c = g.vertices[static_cast<std::size_t>(face[(k + 2) % face.size()])];
                planar = planar && near(dot(a, nrm), g.inradius, 1e-4f);
                ccw = ccw && dot(cross(sub(b, a), sub(c, b)), nrm) > 0;
            }
            for (const Vec3f& v : g.vertices) convex = convex && dot(v, nrm) <= g.inradius + 1e-4f;
        }
        const std::size_t edges = corners / 2;
        CHECK(static_cast<long>(g.vertices.size()) - static_cast<long>(edges) + static_cast<long>(g.faces.size()) == 2);
        CHECK(planar);
        CHECK(ccw);
        CHECK(convex);
        CHECK(unit);

        // Readings: unit, distinct, face normals (or corner directions on
        // the d4, each pointing away from the opposite face).
        bool readingsOk = true;
        for (std::size_t i = 0; i < g.readings.size(); ++i) {
            readingsOk = readingsOk && near(length(g.readings[i]), 1.0f, 1e-5f);
            for (std::size_t j = i + 1; j < g.readings.size(); ++j)
                readingsOk = readingsOk && dot(g.readings[i], g.readings[j]) < 0.999f;
            bool matches = false;
            for (const Vec3f& nrm : g.faceNormals) {
                const float c = dot(g.readings[i], nrm);
                matches = matches || (g.readsCorner ? c < -0.9999f : c > 0.9999f);
            }
            readingsOk = readingsOk && matches;
        }
        CHECK(readingsOk);

        // Values: 1..n (0..9 on the d10), each once; opposite faces sum to
        // lo + hi on every die but the d4.
        std::vector<int> sorted = g.baseLabels;
        std::sort(sorted.begin(), sorted.end());
        const int lo = id == ShapeId::D10 ? 0 : 1;
        bool values = true;
        for (int i = 0; i < n; ++i) values = values && sorted[static_cast<std::size_t>(i)] == lo + i;
        CHECK(values);
        if (id != ShapeId::D4) {
            bool opposite = true;
            for (std::size_t i = 0; i < g.readings.size(); ++i)
                for (std::size_t j = 0; j < g.readings.size(); ++j)
                    if (dot(g.readings[i], g.readings[j]) < -0.9999f)
                        opposite = opposite && g.baseLabels[i] + g.baseLabels[j] == 2 * lo + n - 1;
            CHECK(opposite);
        }
    }
    // The d6 keeps its historical layout, counterclockwise 1-2-3.
    const ShapeGeometry& d6 = shapeGeometry(ShapeId::D6);
    CHECK(d6.baseLabels == std::vector<int>({3, 4, 1, 6, 2, 5}));
    CHECK(near(d6.readings[0].x, 1) && near(d6.readings[3].y, -1) && near(d6.readings[5].z, -1));
    Vec3f normalOf[7];
    for (std::size_t f = 0; f < 6; ++f) normalOf[d6.baseLabels[f]] = d6.readings[f];
    CHECK(dot(cross(normalOf[1], normalOf[2]), normalOf[3]) > 0.5f);
}

void testSymmetries() {
    const std::size_t expected[] = {12, 24, 24, 10, 60, 60};
    for (std::size_t k = 0; k < kAllShapes.size(); ++k) {
        const ShapeId id = kAllShapes[k];
        const ShapeGeometry& g = shapeGeometry(id);
        const auto& all = shapeSymmetries(id);
        CHECK(all.size() == expected[k]);
        bool distinct = true, permutations = true, rotates = true, identity = false;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Symmetry& s = all[i];
            for (std::size_t j = i + 1; j < all.size(); ++j) distinct = distinct && s.image != all[j].image;
            std::vector<int> sorted = s.image;
            std::sort(sorted.begin(), sorted.end());
            for (std::size_t r = 0; r < sorted.size(); ++r) permutations = permutations && sorted[r] == static_cast<int>(r);
            const Quatf& q = s.rotation;
            rotates = rotates && near(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w, 1.0f);
            bool fixed = true;
            for (std::size_t r = 0; r < g.readings.size(); ++r) {
                const Vec3f moved = rotate(q, g.readings[r]);
                const Vec3f& target = g.readings[static_cast<std::size_t>(s.image[r])];
                rotates = rotates && near(moved.x, target.x, 1e-4f) && near(moved.y, target.y, 1e-4f) &&
                          near(moved.z, target.z, 1e-4f);
                fixed = fixed && s.image[r] == static_cast<int>(r);
            }
            identity = identity || fixed;
        }
        // Closed under composition.
        bool closed = true;
        for (const Symmetry& a : all)
            for (const Symmetry& b : all) {
                std::vector<int> ab(a.image.size());
                for (std::size_t r = 0; r < ab.size(); ++r) ab[r] = a.image[static_cast<std::size_t>(b.image[r])];
                closed = closed && std::any_of(all.begin(), all.end(), [&](const Symmetry& c) { return c.image == ab; });
            }
        CHECK(distinct);
        CHECK(permutations);
        CHECK(rotates);
        CHECK(identity);
        CHECK(closed);
    }
}

// Every (landed reading, value) pair can be shown on every shape, the same
// number of ways (the stabilizer), and the die stays a proper die.
void testLabelAssignment() {
    Rng rng(3);
    for (ShapeId id : kAllShapes) {
        const ShapeGeometry& g = shapeGeometry(id);
        const auto& all = shapeSymmetries(id);
        const int n = faceCount(id);
        bool shown = true, sameWays = true;
        for (int reading = 0; reading < n; ++reading) {
            for (int value : g.baseLabels) {
                int ways = 0;
                for (const Symmetry& s : all) ways += labelAt(g, s, reading) == value;
                sameWays = sameWays && ways * n == static_cast<int>(all.size());
                for (int trial = 0; trial < 3; ++trial)
                    shown = shown && labelAt(g, symmetryShowing(id, value, reading, rng), reading) == value;
            }
        }
        CHECK(shown);
        CHECK(sameWays);
        bool threw = false;
        try {
            symmetryShowing(id, 99, 0, rng);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
    // The d6 keeps opposite faces summing to 7 and 1-2-3 counterclockwise.
    const ShapeGeometry& d6 = shapeGeometry(ShapeId::D6);
    for (const Symmetry& s : shapeSymmetries(ShapeId::D6)) {
        Vec3f normalOf[7];
        for (int f = 0; f < 6; f += 2) CHECK(labelAt(d6, s, f) + labelAt(d6, s, f + 1) == 7);
        for (int f = 0; f < 6; ++f) normalOf[labelAt(d6, s, f)] = d6.readings[static_cast<std::size_t>(f)];
        CHECK(dot(cross(normalOf[1], normalOf[2]), normalOf[3]) > 0.5f);
    }
}

// End to end: after playback, the mesh reading pointing up carries the value.
void testPlaybackShowsValues() {
    const RollSimulator sim;
    Rng values(11);
    const std::vector<ShapeId> mixed{ShapeId::D4, ShapeId::D8, ShapeId::D10, ShapeId::D12, ShapeId::D20, ShapeId::D6};
    for (const auto& shapes : {kTwoD6, mixed}) {
        for (uint64_t seed = 0; seed < 30; ++seed) {
            const RollResult roll = sim.simulate(seed, shapes);
            std::vector<int> want;
            for (ShapeId s : shapes) {
                const auto& labels = shapeGeometry(s).baseLabels;
                want.push_back(labels[static_cast<std::size_t>(values.below(labels.size()))]);
            }
            RollPlayback playback(roll, labelRotations(roll, shapes, want, seed));
            CHECK(!playback.finished());
            playback.advance(0.25f);
            CHECK(near(playback.time(), 0.25f));
            playback.finish();
            CHECK(playback.finished());
            for (std::size_t d = 0; d < shapes.size(); ++d) {
                const ShapeGeometry& g = shapeGeometry(shapes[d]);
                const TopReading meshTop = topReading(g, playback.visualPose(d).orientation);
                CHECK(meshTop.cosine > 0.99f);
                CHECK(g.baseLabels[static_cast<std::size_t>(meshTop.reading)] == want[d]);
            }
            // Label rotations are deterministic in the seed.
            const auto a = labelRotations(roll, shapes, want, seed);
            const auto b = labelRotations(roll, shapes, want, seed);
            CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(Quatf)) == 0);
        }
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"top reading", testTopReading},
        {"trajectory sampling", testTrajectorySample},
        {"geometry", testGeometry},
        {"symmetries", testSymmetries},
        {"label assignment", testLabelAssignment},
        {"deterministic replay", testDeterministic},
        {"many rolls settle in tray", testManyRolls},
        {"all shapes settle in tray", testManyRollsAllShapes},
        {"rolls from rest", testRollsFromRest},
        {"relabel time", testRelabelTime},
        {"spin in place", testSpinInPlace},
        {"magic hop", testMagicHop},
        {"playback shows values", testPlaybackShowsValues},
    };
    for (const auto& [name, fn] : tests) {
        const int before = g_failures;
        fn();
        std::printf("%-30s %s\n", name, g_failures == before ? "ok" : "FAILED");
    }
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
