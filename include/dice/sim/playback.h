#pragma once

#include <vector>

#include "dice/sim/roll_sim.h"
#include "dice/sim/trajectory.h"

namespace dice::sim {

// Replays a pre-simulated roll. The visual orientation of each die is its
// physical orientation composed with a label rotation (a cube symmetry), so
// the face that lands up shows the value the RNG chose.
class RollPlayback {
public:
    RollPlayback() = default;
    RollPlayback(RollResult roll, std::vector<Quatf> labelRotations);

    void advance(float seconds);
    void restart() { time_ = 0; }
    void finish() { time_ = roll_.trajectory.duration(); }

    bool empty() const { return roll_.trajectory.frameCount() == 0; }
    bool finished() const { return time_ >= roll_.trajectory.duration(); }
    float time() const { return time_; }
    std::size_t numDice() const { return roll_.trajectory.numDice(); }
    const RollResult& roll() const { return roll_; }

    // Pose to draw the die mesh with at the current time, or at time t.
    Pose visualPose(std::size_t die) const { return visualPoseAt(time_, die); }
    Pose visualPoseAt(float t, std::size_t die) const;

private:
    RollResult roll_;
    std::vector<Quatf> labelRotations_;
    float time_ = 0;
};

} // namespace dice::sim
