// Tests for dice_sim (Jolt roll pre-simulation). Exits non-zero on failure.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "dice/core/rng.h"
#include "dice/sim/d6_labels.h"
#include "dice/sim/playback.h"
#include "dice/sim/roll_sim.h"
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

void testTopFace() {
    CHECK(d6TopFace(Quatf{}).face == 2); // +Y up at identity
    CHECK(near(d6TopFace(Quatf{}).cosine, 1.0f));

    // +90 degrees about X maps -Z to +Y.
    const float s = std::sqrt(0.5f);
    const TopFace t = d6TopFace(Quatf{s, 0, 0, s});
    CHECK(t.face == 5);
    CHECK(near(t.cosine, 1.0f));

    // 45 degrees about Z: tilted onto an edge, two faces tie at cos 45.
    const float c = std::cos(0.3926991f), sn = std::sin(0.3926991f);
    CHECK(near(d6TopFace(Quatf{0, 0, sn, c}).cosine, std::sqrt(0.5f), 1e-4f));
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
    for (uint64_t seed : {1ull, 2ull, 0xfeedfaceull}) {
        const RollResult a = sim.simulate(seed, kTwoD6);
        const RollResult b = sim.simulate(seed, kTwoD6);
        CHECK(a.trajectory.frameCount() == b.trajectory.frameCount());
        bool same = a.trajectory.frameCount() == b.trajectory.frameCount();
        for (std::size_t f = 0; same && f < a.trajectory.frameCount(); ++f)
            for (std::size_t d = 0; d < 2; ++d) same = same && samePose(a.trajectory.at(f, d), b.trajectory.at(f, d));
        CHECK(same);
    }
    const RollResult x = sim.simulate(1, kTwoD6);
    const RollResult y = sim.simulate(2, kTwoD6);
    CHECK(!samePose(x.trajectory.final(0), y.trajectory.final(0)));
}

// Many rolls: every one settles flat on the floor, and no die ever leaves the
// tray or sinks through the floor (no tunneling).
void testManyRolls() {
    const RollSimulator sim;
    const RollConfig& c = sim.config();
    const float half = c.dieEdge / 2;
    const float slack = 0.01f; // tolerated penetration into walls and ceiling
    // Hard landings can briefly sink a die into the floor: at most 0.012 of
    // an edge over 2000 rolls at gravity 180 and 200.
    const float floorSlack = 0.02f;
    const int rolls = 300;
    int hopsTotal = 0;
    double totalDuration = 0;
    for (int r = 0; r < rolls; ++r) {
        const uint64_t seed = deriveSeed(42, stream::kThrow, static_cast<uint64_t>(r));
        const RollResult res = sim.simulate(seed, kTwoD6);
        const Trajectory& t = res.trajectory;
        CHECK(res.settled);
        CHECK(res.allFlat);
        CHECK(res.topFace.size() == 2);
        CHECK(t.duration() < c.maxSeconds);
        hopsTotal += static_cast<int>(res.hops.size());
        totalDuration += t.duration();

        bool inside = true;
        for (std::size_t f = 0; f < t.frameCount(); ++f) {
            for (std::size_t d = 0; d < 2; ++d) {
                const Vec3f& p = t.at(f, d).position;
                inside = inside && std::fabs(p.x) <= c.trayHalfWidth - half + slack &&
                         std::fabs(p.z) <= c.trayHalfDepth - half + slack && p.y >= half - floorSlack &&
                         p.y <= c.ceilingHeight - half + slack;
            }
        }
        CHECK(inside);
        if (!inside) std::fprintf(stderr, "  roll %d left the tray\n", r);

        for (std::size_t d = 0; d < 2; ++d) {
            const Pose& p = t.final(d);
            CHECK(near(p.position.y, half, 0.03f));
            const TopFace tf = d6TopFace(p.orientation);
            CHECK(tf.face == res.topFace[d].face);
            CHECK(tf.cosine >= c.flatCosine);
        }
        for (const HopEvent& h : res.hops) CHECK(h.frame < t.frameCount() && h.die < 2);
    }
    std::printf("  %d rolls, mean %.3fs, %d hops\n", rolls, totalDuration / rolls, hopsTotal);
}

// Cocked dice get a magic hop: find a few rolls that need one and check the
// hop is visible (the die leaves the floor) and the roll still ends flat.
void testMagicHop() {
    const RollSimulator sim;
    const float half = sim.config().dieEdge / 2;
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
            CHECK(d6TopFace(before.orientation).cosine < sim.config().flatCosine ||
                  before.position.y > half + sim.config().restingHeightTolerance);
            float peak = before.position.y;
            for (std::size_t f = h.frame; f < t.frameCount() && f < h.frame + 120; ++f)
                peak = std::fmax(peak, t.at(f, h.die).position.y);
            CHECK(peak > before.position.y + 0.3f);
        }
    }
    CHECK(found == 3);
    std::printf("  found %d rolls with hops\n", found);
}

Vec3f cross(const Vec3f& a, const Vec3f& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float dot(const Vec3f& a, const Vec3f& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

void testD6Symmetries() {
    const auto& all = d6Symmetries();
    CHECK(all.size() == 24);
    bool distinct = true;
    for (std::size_t i = 0; i < all.size(); ++i)
        for (std::size_t j = i + 1; j < all.size(); ++j) distinct = distinct && all[i].m != all[j].m;
    CHECK(distinct);

    // The quaternion form rotates face normals exactly like the matrix.
    for (const D6Symmetry& r : all) {
        const Quatf q = toQuat(r);
        CHECK(near(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w, 1.0f));
        for (int f = 0; f < kD6FaceCount; ++f) {
            const Vec3f n = d6FaceNormal(f);
            const Vec3f rq = rotate(q, n);
            const Vec3f rm{r.m[0][0] * n.x + r.m[0][1] * n.y + r.m[0][2] * n.z,
                           r.m[1][0] * n.x + r.m[1][1] * n.y + r.m[1][2] * n.z,
                           r.m[2][0] * n.x + r.m[2][1] * n.y + r.m[2][2] * n.z};
            CHECK(near(rq.x, rm.x) && near(rq.y, rm.y) && near(rq.z, rm.z));
        }
    }
}

// Every (landed face, value) pair can be shown, and the result is still a
// proper die: opposite faces sum to 7 and 1-2-3 keep their handedness.
void testD6LabelAssignment() {
    Rng rng(3);
    for (int face = 0; face < kD6FaceCount; ++face) {
        for (int value = 1; value <= 6; ++value) {
            for (int trial = 0; trial < 8; ++trial) {
                const D6Symmetry r = d6SymmetryShowing(value, face, rng);
                CHECK(d6LabelOnFace(r, face) == value);
                Vec3f normalOf[7];
                for (int f = 0; f < kD6FaceCount; f += 2) {
                    CHECK(d6LabelOnFace(r, f) + d6LabelOnFace(r, f + 1) == 7);
                }
                for (int f = 0; f < kD6FaceCount; ++f) normalOf[d6LabelOnFace(r, f)] = d6FaceNormal(f);
                CHECK(dot(cross(normalOf[1], normalOf[2]), normalOf[3]) > 0.5f);
            }
        }
    }
    // The base layout itself is counterclockwise 1-2-3.
    Vec3f base[7];
    for (int f = 0; f < kD6FaceCount; ++f) base[d6BaseLabel(f)] = d6FaceNormal(f);
    CHECK(dot(cross(base[1], base[2]), base[3]) > 0.5f);
}

// End to end: after playback, the mesh face pointing up carries the value.
void testPlaybackShowsValues() {
    const RollSimulator sim;
    Rng values(11);
    for (uint64_t seed = 0; seed < 40; ++seed) {
        const RollResult roll = sim.simulate(seed, kTwoD6);
        const std::vector<int> want{static_cast<int>(values.range(1, 6)), static_cast<int>(values.range(1, 6))};
        RollPlayback playback(roll, d6LabelRotations(roll, want, seed));
        CHECK(!playback.finished());
        playback.advance(0.25f);
        CHECK(near(playback.time(), 0.25f));
        playback.finish();
        CHECK(playback.finished());
        for (std::size_t d = 0; d < 2; ++d) {
            const TopFace meshTop = d6TopFace(playback.visualPose(d).orientation);
            CHECK(meshTop.cosine > 0.99f);
            CHECK(d6BaseLabel(meshTop.face) == want[d]);
        }
        // Label rotations are deterministic in the seed.
        const auto a = d6LabelRotations(roll, want, seed);
        const auto b = d6LabelRotations(roll, want, seed);
        CHECK(std::memcmp(&a[0], &b[0], sizeof(Quatf)) == 0);
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"d6 top face", testTopFace},
        {"trajectory sampling", testTrajectorySample},
        {"deterministic replay", testDeterministic},
        {"many rolls settle in tray", testManyRolls},
        {"magic hop", testMagicHop},
        {"d6 symmetries", testD6Symmetries},
        {"d6 label assignment", testD6LabelAssignment},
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
