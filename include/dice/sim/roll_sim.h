#pragma once

#include <cstdint>
#include <vector>

#include "dice/core/die.h"
#include "dice/sim/trajectory.h"

namespace dice::sim {

// D6 face indices by outward local normal: 0:+X 1:-X 2:+Y 3:-Y 4:+Z 5:-Z.
constexpr int kD6FaceCount = 6;
Vec3f d6FaceNormal(int face);

// Face of a D6 pointing most nearly straight up (+Y), and the cosine of its
// angle to vertical.
struct TopFace {
    int face;
    float cosine;
};
TopFace d6TopFace(const Quatf& orientation);

// Physical setup of the dice tray and throw. Lengths are in die edges (the
// sim uses a 1-unit die because Jolt is tuned for objects around a metre);
// gravity is scaled to match so the motion reads as a real, small die.
struct RollConfig {
    float dieEdge = 1.0f;
    float dieCornerRadius = 0.1f;

    // Inner tray: x in [-trayHalfWidth, trayHalfWidth], z in [-trayHalfDepth,
    // trayHalfDepth]; floor at y = 0. +Z is the player's (camera) side.
    float trayHalfWidth = 7.0f;
    float trayHalfDepth = 5.0f;
    float wallHeight = 2.5f;
    float ceilingHeight = 14.0f; // invisible lid so nothing leaves the tray

    float gravity = 180.0f; // tuned by eye together with the app's 0.65x playback
    float dt = 1.0f / 240.0f; // recorded frame interval
    int collisionSteps = 1;   // Jolt sub-steps per recorded frame
    // Jolt predicts contacts this far ahead. Landing dice move ~0.15 per
    // frame; Jolt's 0.02 default let them sink up to 7% of an edge into the
    // floor on impact, while 0.1 keeps it under 0.1% at no extra cost.
    float speculativeContactDistance = 0.1f;
    float maxSeconds = 12.0f;

    float dieFriction = 0.45f;
    float dieRestitution = 0.3f;
    float floorFriction = 0.6f;
    float floorRestitution = 0.3f;
    float wallFriction = 0.3f;
    float wallRestitution = 0.5f;

    // A die at rest counts as flat when its top face is within ~8 degrees of
    // vertical and it sits on the floor (not on the other die).
    float flatCosine = 0.990f;
    float restingHeightTolerance = 0.15f;

    // Cocked dice get a "magic hop" back into the tray, up to this many times
    // per roll.
    int maxHops = 8;
};

struct HopEvent {
    std::size_t frame;
    std::size_t die;
};

struct RollResult {
    Trajectory trajectory;
    std::vector<TopFace> topFace; // per die, at the final frame
    std::vector<HopEvent> hops;
    bool settled = false;   // every body came to rest before maxSeconds
    bool allFlat = false;   // every die ended flat on the floor
};

// Pre-simulates a full roll with Jolt Physics. The result depends only on
// (config, throwSeed, shapes) and is bit-identical across platforms (Jolt is
// built with CROSS_PLATFORM_DETERMINISTIC and the throw uses no libm calls).
class RollSimulator {
public:
    explicit RollSimulator(RollConfig config = {});

    RollResult simulate(uint64_t throwSeed, const std::vector<ShapeId>& shapes) const;

    const RollConfig& config() const { return config_; }

private:
    RollConfig config_;
};

} // namespace dice::sim
