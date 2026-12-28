#include "dice/sim/roll_sim.h"

#include <cmath>
#include <stdexcept>

// Jolt.h must come before any other Jolt header.
#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include "dice/core/rng.h"

namespace dice::sim {

namespace {

constexpr JPH::ObjectLayer kStaticLayer = 0;
constexpr JPH::ObjectLayer kMovingLayer = 1;
constexpr JPH::uint kNumObjectLayers = 2;
constexpr JPH::uint kNumBroadPhaseLayers = 2;

constexpr float kWallThickness = 1.0f;
constexpr float kStaticConvexRadius = 0.05f;
constexpr float kMaxAngularVelocity = 150.0f;

// The kick a resting die gets in simulateFrom: ranges for the sideways and
// upward speed and the spin, and how strongly the direction is pulled away
// from the walls (1 = by up to a unit vector at a wall).
constexpr float kKickSideways[2] = {8.0f, 15.0f};
constexpr float kKickUp[2] = {17.0f, 24.0f};
constexpr float kKickSpin[2] = {20.0f, 40.0f};
constexpr float kWallPull = 1.2f;
constexpr std::size_t kTempAllocatorBytes = 2 * 1024 * 1024;

void ensureJoltInitialized() {
    static const bool initialized = [] {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
        return true;
    }();
    (void)initialized;
}

// NOTE: every random draw below goes into a named local, one statement at a
// time. Function-argument evaluation order is unspecified (GCC goes
// right-to-left, clang left-to-right), so drawing inside an argument list
// would give different throws natively and under emscripten.
float uniformf(Rng& rng, float lo, float hi) { return static_cast<float>(rng.uniform(lo, hi)); }

// Uniform direction by rejection sampling: avoids libm trig, whose results
// differ between platforms.
JPH::Vec3 randomUnitVector(Rng& rng) {
    for (;;) {
        const double x = rng.uniform(-1, 1), y = rng.uniform(-1, 1), z = rng.uniform(-1, 1);
        const double s = x * x + y * y + z * z;
        if (s > 1e-4 && s <= 1.0) {
            const double inv = 1.0 / std::sqrt(s);
            return JPH::Vec3(static_cast<float>(x * inv), static_cast<float>(y * inv), static_cast<float>(z * inv));
        }
    }
}

// Uniform rotation: a uniformly distributed point on the 3-sphere.
JPH::Quat randomRotation(Rng& rng) {
    for (;;) {
        const double x = rng.uniform(-1, 1), y = rng.uniform(-1, 1), z = rng.uniform(-1, 1),
                     w = rng.uniform(-1, 1);
        const double s = x * x + y * y + z * z + w * w;
        if (s > 1e-4 && s <= 1.0) {
            const double inv = 1.0 / std::sqrt(s);
            return JPH::Quat(static_cast<float>(x * inv), static_cast<float>(y * inv), static_cast<float>(z * inv),
                             static_cast<float>(w * inv));
        }
    }
}

JPH::Vec3 randomVector(Rng& rng, float magnitudeLo, float magnitudeHi) {
    const JPH::Vec3 direction = randomUnitVector(rng);
    const float magnitude = uniformf(rng, magnitudeLo, magnitudeHi);
    return direction * magnitude;
}

// Where die i of n starts the throw (before jitter). One or two dice keep
// the original row; more dice get more room, in two rows from four on, the
// back row higher, so that no two dice can overlap at the start.
struct Spot {
    float x, z, jitter, yLo, yHi;
};
Spot spawnSpot(std::size_t i, std::size_t n, float trayHalfDepth) {
    const float front = trayHalfDepth - 1.5f;
    if (n <= 2) {
        const float slot = static_cast<float>(i) - static_cast<float>(n - 1) / 2;
        return {slot * 2.4f, front, 0.4f, 2.5f, 4.0f};
    }
    if (n == 3) return {(static_cast<float>(i) - 1) * 2.6f, front, 0.3f, 2.5f, 4.0f};
    const std::size_t frontCount = (n + 1) / 2;
    const bool back = i >= frontCount;
    const std::size_t inRow = back ? n - frontCount : frontCount;
    const float slot = static_cast<float>(back ? i - frontCount : i) - static_cast<float>(inRow - 1) / 2;
    return back ? Spot{slot * 2.6f, front - 2.0f, 0.2f, 4.2f, 5.0f} : Spot{slot * 2.6f, front, 0.2f, 2.2f, 3.0f};
}

Pose toPose(JPH::RVec3Arg p, JPH::QuatArg q) {
    return Pose{{static_cast<float>(p.GetX()), static_cast<float>(p.GetY()), static_cast<float>(p.GetZ())},
                {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}};
}

} // namespace

RollSimulator::RollSimulator(RollConfig config) : config_(config) { ensureJoltInitialized(); }

std::vector<Pose> restingLayout(const RollConfig& c, const std::vector<ShapeId>& shapes) {
    const std::size_t n = shapes.size();
    const std::size_t frontCount = n <= 3 ? n : (n + 1) / 2;
    const float spacing = n <= 2 ? 2.4f : 2.6f;
    std::vector<Pose> poses(n);
    for (std::size_t i = 0; i < n; ++i) {
        const bool back = i >= frontCount;
        const std::size_t inRow = back ? n - frontCount : frontCount;
        const float slot = static_cast<float>(back ? i - frontCount : i) - static_cast<float>(inRow - 1) / 2;
        const float height = shapeGeometry(shapes[i]).restHeight() * c.dieEdge;
        poses[i].position = {slot * spacing, height, c.trayHalfDepth - (back ? 3.5f : 1.5f)};
    }
    return poses;
}

RollResult RollSimulator::simulate(uint64_t throwSeed, const std::vector<ShapeId>& shapes) const {
    return run(throwSeed, shapes, nullptr);
}

RollResult RollSimulator::simulateFrom(uint64_t throwSeed, const std::vector<ShapeId>& shapes,
                                       const std::vector<Pose>& start) const {
    if (start.size() != shapes.size()) throw std::invalid_argument("simulateFrom: one start pose per die");
    return run(throwSeed, shapes, &start);
}

RollResult RollSimulator::run(uint64_t throwSeed, const std::vector<ShapeId>& shapes,
                              const std::vector<Pose>* start) const {
    const RollConfig& c = config_;
    const std::size_t numDice = shapes.size();

    // Collision filtering: dice collide with the tray and with each other.
    // These must outlive the PhysicsSystem, so they are declared first.
    JPH::ObjectLayerPairFilterTable layerPairs(kNumObjectLayers);
    layerPairs.EnableCollision(kMovingLayer, kStaticLayer);
    layerPairs.EnableCollision(kMovingLayer, kMovingLayer);
    JPH::BroadPhaseLayerInterfaceTable broadPhaseLayers(kNumObjectLayers, kNumBroadPhaseLayers);
    broadPhaseLayers.MapObjectToBroadPhaseLayer(kStaticLayer, JPH::BroadPhaseLayer(0));
    broadPhaseLayers.MapObjectToBroadPhaseLayer(kMovingLayer, JPH::BroadPhaseLayer(1));
    JPH::ObjectVsBroadPhaseLayerFilterTable objectVsBroadPhase(broadPhaseLayers, kNumBroadPhaseLayers, layerPairs,
                                                               kNumObjectLayers);

    JPH::TempAllocatorImpl tempAllocator(kTempAllocatorBytes);
    JPH::JobSystemSingleThreaded jobSystem(JPH::cMaxPhysicsJobs);

    JPH::PhysicsSystem physics;
    const JPH::uint maxBodies = static_cast<JPH::uint>(16 + numDice);
    physics.Init(maxBodies, 0, 256, 256, broadPhaseLayers, objectVsBroadPhase, layerPairs);
    physics.SetGravity(JPH::Vec3(0, -c.gravity, 0));
    JPH::PhysicsSettings settings = physics.GetPhysicsSettings();
    settings.mSpeculativeContactDistance = c.speculativeContactDistance;
    physics.SetPhysicsSettings(settings);
    JPH::BodyInterface& bodies = physics.GetBodyInterfaceNoLock();

    std::vector<JPH::BodyID> allBodies;

    // Tray: floor, four walls reaching the invisible ceiling, and the ceiling.
    auto addStatic = [&](JPH::Vec3 halfExtent, JPH::Vec3 center, float friction, float restitution) {
        JPH::BodyCreationSettings s(new JPH::BoxShape(halfExtent, kStaticConvexRadius), JPH::RVec3(center),
                                    JPH::Quat::sIdentity(), JPH::EMotionType::Static, kStaticLayer);
        s.mFriction = friction;
        s.mRestitution = restitution;
        allBodies.push_back(bodies.CreateAndAddBody(s, JPH::EActivation::DontActivate));
    };
    const float w = c.trayHalfWidth, d = c.trayHalfDepth, t = kWallThickness, ht = t / 2;
    const float wallHalfHeight = c.ceilingHeight / 2;
    addStatic({w + t, ht, d + t}, {0, -ht, 0}, c.floorFriction, c.floorRestitution);
    addStatic({w + t, ht, d + t}, {0, c.ceilingHeight + ht, 0}, c.wallFriction, c.wallRestitution);
    addStatic({ht, wallHalfHeight, d + t}, {-(w + ht), wallHalfHeight, 0}, c.wallFriction, c.wallRestitution);
    addStatic({ht, wallHalfHeight, d + t}, {w + ht, wallHalfHeight, 0}, c.wallFriction, c.wallRestitution);
    addStatic({w + t, wallHalfHeight, ht}, {0, wallHalfHeight, -(d + ht)}, c.wallFriction, c.wallRestitution);
    addStatic({w + t, wallHalfHeight, ht}, {0, wallHalfHeight, d + ht}, c.wallFriction, c.wallRestitution);

    // Collision shapes. The d6 is a rounded box; the others are convex hulls
    // whose edges Jolt rounds by the convex radius while keeping the faces
    // where they are.
    std::vector<const ShapeGeometry*> geometry;
    std::vector<JPH::RefConst<JPH::Shape>> shapeOf;
    for (ShapeId id : shapes) {
        const ShapeGeometry& g = shapeGeometry(id);
        geometry.push_back(&g);
        if (id == ShapeId::D6) {
            shapeOf.push_back(new JPH::BoxShape(JPH::Vec3::sReplicate(c.dieEdge / 2), c.dieCornerRadius));
            continue;
        }
        JPH::Array<JPH::Vec3> points;
        for (const Vec3f& v : g.vertices) points.push_back(JPH::Vec3(v.x, v.y, v.z) * c.dieEdge);
        const JPH::ConvexHullShapeSettings settings(points, g.convexRadius * c.dieEdge);
        const JPH::ShapeSettings::ShapeResult hull = settings.Create();
        if (hull.HasError()) throw std::runtime_error("RollSimulator: hull for " + std::string(shapeName(id)) + ": " +
                                                      hull.GetError().c_str());
        shapeOf.push_back(hull.Get());
    }

    Rng rng(throwSeed);
    std::vector<JPH::BodyID> dice;
    for (std::size_t i = 0; i < numDice; ++i) {
        JPH::RVec3 position;
        JPH::Quat rotation;
        JPH::Vec3 velocity, spin;
        if (!start) {
            // Throw: dice start near the player's edge and are flung toward
            // the far wall with random spread, spin and orientation.
            const Spot spot = spawnSpot(i, numDice, d);
            const float px = spot.x + uniformf(rng, -spot.jitter, spot.jitter);
            const float py = uniformf(rng, spot.yLo, spot.yHi);
            const float pz = spot.z + uniformf(rng, -spot.jitter, spot.jitter);
            rotation = randomRotation(rng);
            const float vx = uniformf(rng, -4.0f, 4.0f);
            const float vy = uniformf(rng, -1.0f, 3.0f);
            const float vz = -uniformf(rng, 14.0f, 22.0f);
            spin = randomVector(rng, 15.0f, 40.0f);
            position = JPH::RVec3(px, py, pz);
            velocity = JPH::Vec3(vx, vy, vz);
        } else {
            // Kick from the floor: up, sideways in a random direction pulled
            // away from nearby walls (so the die travels across the tray),
            // and a spin.
            const Pose& p = (*start)[i];
            position = JPH::RVec3(p.position.x, p.position.y, p.position.z);
            rotation = JPH::Quat(p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w);
            const JPH::Vec3 random = randomUnitVector(rng);
            const float speed = uniformf(rng, kKickSideways[0], kKickSideways[1]);
            const float up = uniformf(rng, kKickUp[0], kKickUp[1]);
            spin = randomVector(rng, kKickSpin[0], kKickSpin[1]);
            float dx = random.GetX() - kWallPull * p.position.x / w;
            float dz = random.GetZ() - kWallPull * p.position.z / d;
            const float len = std::sqrt(dx * dx + dz * dz);
            if (len > 1e-3f) {
                dx /= len;
                dz /= len;
            } else {
                dx = 0;
                dz = -1;
            }
            velocity = JPH::Vec3(dx * speed, up, dz * speed);
        }

        JPH::BodyCreationSettings s(shapeOf[i], position, rotation, JPH::EMotionType::Dynamic, kMovingLayer);
        s.mMotionQuality = JPH::EMotionQuality::LinearCast;
        s.mFriction = c.dieFriction;
        s.mRestitution = c.dieRestitution;
        s.mMaxAngularVelocity = kMaxAngularVelocity;
        s.mLinearVelocity = velocity;
        s.mAngularVelocity = spin;
        const JPH::BodyID id = bodies.CreateAndAddBody(s, JPH::EActivation::Activate);
        dice.push_back(id);
        allBodies.push_back(id);
    }

    RollResult result;
    result.trajectory = Trajectory(c.dt, numDice);
    std::vector<Pose> poses(numDice);
    auto record = [&] {
        for (std::size_t i = 0; i < numDice; ++i) poses[i] = toPose(bodies.GetPosition(dice[i]), bodies.GetRotation(dice[i]));
        result.trajectory.push(poses);
    };
    auto isResting = [&](std::size_t i) {
        const Pose& p = poses[i];
        return topReading(*geometry[i], p.orientation).cosine >= c.flatCosine &&
               p.position.y <= geometry[i]->restHeight() * c.dieEdge + c.restingHeightTolerance;
    };

    // Kicks a cocked die back up toward the middle of the tray, spinning.
    auto hop = [&](std::size_t i) {
        const Vec3f& p = poses[i].position;
        float dx = -p.x, dz = -p.z;
        const float len = std::sqrt(dx * dx + dz * dz);
        if (len > 1e-3f) {
            dx /= len;
            dz /= len;
        } else {
            dx = 0;
            dz = -1;
        }
        const float speed = uniformf(rng, 8.0f, 14.0f);
        const float up = uniformf(rng, 14.0f, 20.0f);
        const JPH::Vec3 spin = randomVector(rng, 20.0f, 40.0f);
        bodies.SetLinearAndAngularVelocity(dice[i], JPH::Vec3(dx * speed, up, dz * speed), spin);
        bodies.ActivateBody(dice[i]);
        result.hops.push_back({result.trajectory.frameCount() - 1, i});
    };

    record();
    const int maxSteps = static_cast<int>(c.maxSeconds / c.dt);
    for (int step = 0; step < maxSteps; ++step) {
        physics.Update(c.dt, c.collisionSteps, &tempAllocator, &jobSystem);
        record();

        bool anyActive = false;
        for (const JPH::BodyID& id : dice) anyActive = anyActive || bodies.IsActive(id);
        if (anyActive) continue;

        // Everything is asleep: done, unless a die is cocked or stacked.
        bool hopped = false;
        for (std::size_t i = 0; i < numDice; ++i) {
            if (!isResting(i) && result.hops.size() < static_cast<std::size_t>(c.maxHops)) {
                hop(i);
                hopped = true;
            }
        }
        if (!hopped) {
            result.settled = true;
            break;
        }
    }

    result.allFlat = true;
    for (std::size_t i = 0; i < numDice; ++i) {
        result.top.push_back(topReading(*geometry[i], poses[i].orientation));
        result.allFlat = result.allFlat && isResting(i);
    }

    for (const JPH::BodyID& id : allBodies) {
        bodies.RemoveBody(id);
        bodies.DestroyBody(id);
    }
    return result;
}

} // namespace dice::sim
