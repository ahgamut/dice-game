#pragma once

#include <cstdint>
#include <vector>

#include "dice/core/die.h"
#include "dice/sim/shapes.h"
#include "dice/sim/trajectory.h"

namespace dice::sim {

// Physical setup of the dice tray and throw. Lengths are in die edges (the
// sim uses a 1-unit die because Jolt is tuned for objects around a metre);
// gravity is scaled to match so the motion reads as a real, small die.
struct RollConfig {
    float dieEdge = 1.0f;         // scales every shape (see ShapeGeometry)
    float dieCornerRadius = 0.1f; // d6 edge rounding; other shapes use their own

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

    // A die at rest counts as flat when its top reading is within ~8 degrees
    // of vertical and it sits on the floor (not on another die).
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
    std::vector<TopReading> top; // per die, at the final frame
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

    // A throw from the hand: the dice start in the air near the player's
    // edge and are flung toward the far wall.
    RollResult simulate(uint64_t throwSeed, const std::vector<ShapeId>& shapes) const;

    // A roll of dice lying on the floor at `start` (their physical poses,
    // e.g. where the last roll left them): each gets a random kick from the
    // floor (up, sideways away from nearby walls, and a spin) and rolls on
    // from there. Frame 0 of the trajectory is exactly `start`.
    RollResult simulateFrom(uint64_t throwSeed, const std::vector<ShapeId>& shapes,
                            const std::vector<Pose>& start) const;

    const RollConfig& config() const { return config_; }

private:
    RollResult run(uint64_t throwSeed, const std::vector<ShapeId>& shapes, const std::vector<Pose>* start) const;

    RollConfig config_;
};

// Dice of these shapes lying flat (identity orientation) in a row near the
// player's edge, two rows from four dice on: where they wait before the
// first roll of a game.
std::vector<Pose> restingLayout(const RollConfig& config, const std::vector<ShapeId>& shapes);

// Fixed spots for compact screens (phones): a grid of up to 3 columns
// centered on the tray, dice lying flat. `gridExtent` gets the half-size
// (x, z) of the area they cover.
std::vector<Pose> gridLayout(const RollConfig& config, const std::vector<ShapeId>& shapes, Vec3f* gridExtent = nullptr);

// A roll without physics, for compact screens: each die hops and spins in
// place (moving from `start` to its spot in `targets` if they differ) and
// lands flat on a random face. Frame 0 is exactly `start`; the result reads
// like a simulated one (settled, flat, top readings), so playback and
// relabeling work unchanged. Deterministic in throwSeed.
RollResult spinInPlace(const RollConfig& config, uint64_t throwSeed, const std::vector<ShapeId>& shapes,
                       const std::vector<Pose>& start, const std::vector<Pose>& targets);

} // namespace dice::sim
