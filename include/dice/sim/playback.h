#pragma once

#include <vector>

#include "dice/sim/roll_sim.h"
#include "dice/sim/trajectory.h"

namespace dice::sim {

// Replays a pre-simulated roll. The visual orientation of each die is its
// physical orientation composed with a label rotation (a symmetry of its
// shape), so the face that lands up shows the value the RNG chose.
//
// A roll that starts from dice lying on the table can't show the new labels
// from the start (the numbers would visibly jump), so each die can keep its
// previous labels until `swapTimes[die]`, chosen mid-tumble (relabelTime):
// the shape is symmetric, so only the numbers change, while they're a blur.
class RollPlayback {
public:
    RollPlayback() = default;
    RollPlayback(RollResult roll, std::vector<Quatf> labelRotations);
    RollPlayback(RollResult roll, std::vector<Quatf> labelRotations, std::vector<Quatf> startLabels,
                 std::vector<float> swapTimes);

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
    // The label rotation in effect at the end (the die's labels from now on).
    const Quatf& finalLabels(std::size_t die) const { return labelRotations_[die]; }
    float swapTime(std::size_t die) const { return swapTimes_.empty() ? 0 : swapTimes_[die]; }

private:
    RollResult roll_;
    std::vector<Quatf> labelRotations_;
    std::vector<Quatf> startLabels_; // empty: no swap
    std::vector<float> swapTimes_;
    float time_ = 0;
};

// When a die of a trajectory has first turned at least `minTurnRadians`
// from its starting orientation (it is tumbling: a good moment to swap its
// labels); half the roll if it never turns that far.
float relabelTime(const Trajectory& trajectory, std::size_t die, float minTurnRadians = 2.1f);

} // namespace dice::sim
