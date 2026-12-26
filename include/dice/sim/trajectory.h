#pragma once

#include <cstddef>
#include <vector>

namespace dice::sim {

struct Vec3f {
    float x = 0, y = 0, z = 0;
};

// Unit quaternion (x, y, z, w).
struct Quatf {
    float x = 0, y = 0, z = 0, w = 1;
};

struct Pose {
    Vec3f position;
    Quatf orientation;
};

Vec3f rotate(const Quatf& q, const Vec3f& v);

// Hamilton product: rotating by (a * b) applies b first, then a.
Quatf operator*(const Quatf& a, const Quatf& b);

// Poses of every die at a fixed time step, recorded by the roll simulator and
// replayed by the renderer.
class Trajectory {
public:
    Trajectory() = default;
    Trajectory(float dt, std::size_t numDice) : dt_(dt), numDice_(numDice) {}

    void push(const std::vector<Pose>& framePoses);

    float dt() const { return dt_; }
    std::size_t numDice() const { return numDice_; }
    std::size_t frameCount() const { return numDice_ ? frames_.size() / numDice_ : 0; }

    // Time of the last recorded frame.
    float duration() const;

    const Pose& at(std::size_t frame, std::size_t die) const { return frames_[frame * numDice_ + die]; }
    const Pose& final(std::size_t die) const { return at(frameCount() - 1, die); }

    // Pose at time t (clamped to [0, duration]), interpolated between frames.
    Pose sample(float t, std::size_t die) const;

private:
    float dt_ = 0;
    std::size_t numDice_ = 0;
    std::vector<Pose> frames_; // frame-major: frames_[frame * numDice_ + die]
};

} // namespace dice::sim
