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

Pose toPose(JPH::RVec3Arg p, JPH::QuatArg q) {
    return Pose{{static_cast<float>(p.GetX()), static_cast<float>(p.GetY()), static_cast<float>(p.GetZ())},
                {q.GetX(), q.GetY(), q.GetZ(), q.GetW()}};
}

} // namespace

Vec3f d6FaceNormal(int face) {
    static const Vec3f normals[kD6FaceCount] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    return normals[face];
}

TopFace d6TopFace(const Quatf& orientation) {
    TopFace best{0, -2.0f};
    for (int f = 0; f < kD6FaceCount; ++f) {
        const float up = rotate(orientation, d6FaceNormal(f)).y;
        if (up > best.cosine) best = {f, up};
    }
    return best;
}

RollSimulator::RollSimulator(RollConfig config) : config_(config) { ensureJoltInitialized(); }

RollResult RollSimulator::simulate(uint64_t throwSeed, const std::vector<ShapeId>& shapes) const {
    for (ShapeId s : shapes) {
        if (s != ShapeId::D6) throw std::invalid_argument("RollSimulator: only D6 is supported");
    }
    const RollConfig& c = config_;
    const std::size_t numDice = shapes.size();
    const float half = c.dieEdge / 2;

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

    // Throw: dice start in a row near the player's edge and are flung toward
    // the far wall with random spread, spin and orientation.
    Rng rng(throwSeed);
    std::vector<JPH::BodyID> dice;
    const JPH::RefConst<JPH::Shape> dieShape = new JPH::BoxShape(JPH::Vec3::sReplicate(half), c.dieCornerRadius);
    for (std::size_t i = 0; i < numDice; ++i) {
        const float slot = static_cast<float>(i) - static_cast<float>(numDice - 1) / 2;
        const float px = slot * 2.4f + uniformf(rng, -0.4f, 0.4f);
        const float py = uniformf(rng, 2.5f, 4.0f);
        const float pz = d - 1.5f + uniformf(rng, -0.4f, 0.4f);
        const JPH::Quat rotation = randomRotation(rng);
        const float vx = uniformf(rng, -4.0f, 4.0f);
        const float vy = uniformf(rng, -1.0f, 3.0f);
        const float vz = -uniformf(rng, 14.0f, 22.0f);
        const JPH::Vec3 spin = randomVector(rng, 15.0f, 40.0f);

        JPH::BodyCreationSettings s(dieShape, JPH::RVec3(px, py, pz), rotation, JPH::EMotionType::Dynamic,
                                    kMovingLayer);
        s.mMotionQuality = JPH::EMotionQuality::LinearCast;
        s.mFriction = c.dieFriction;
        s.mRestitution = c.dieRestitution;
        s.mMaxAngularVelocity = kMaxAngularVelocity;
        s.mLinearVelocity = JPH::Vec3(vx, vy, vz);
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
        return d6TopFace(p.orientation).cosine >= c.flatCosine && p.position.y <= half + c.restingHeightTolerance;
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
        result.topFace.push_back(d6TopFace(poses[i].orientation));
        result.allFlat = result.allFlat && isResting(i);
    }

    for (const JPH::BodyID& id : allBodies) {
        bodies.RemoveBody(id);
        bodies.DestroyBody(id);
    }
    return result;
}

} // namespace dice::sim
