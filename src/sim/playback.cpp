#include "dice/sim/playback.h"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace dice::sim {

RollPlayback::RollPlayback(RollResult roll, std::vector<Quatf> labelRotations)
    : roll_(std::move(roll)), labelRotations_(std::move(labelRotations)) {
    if (labelRotations_.size() != roll_.trajectory.numDice())
        throw std::invalid_argument("RollPlayback: one label rotation per die required");
}

RollPlayback::RollPlayback(RollResult roll, std::vector<Quatf> labelRotations, std::vector<Quatf> startLabels,
                           std::vector<float> swapTimes)
    : RollPlayback(std::move(roll), std::move(labelRotations)) {
    if (startLabels.size() != labelRotations_.size() || swapTimes.size() != labelRotations_.size())
        throw std::invalid_argument("RollPlayback: one start label and swap time per die required");
    startLabels_ = std::move(startLabels);
    swapTimes_ = std::move(swapTimes);
}

void RollPlayback::advance(float seconds) {
    const float end = roll_.trajectory.duration();
    time_ = time_ + seconds > end ? end : time_ + seconds;
}

Pose RollPlayback::visualPoseAt(float t, std::size_t die) const {
    Pose p = roll_.trajectory.sample(t, die);
    const bool before = !swapTimes_.empty() && t < swapTimes_[die];
    p.orientation = p.orientation * (before ? startLabels_[die] : labelRotations_[die]);
    return p;
}

float relabelTime(const Trajectory& trajectory, std::size_t die, float minTurnRadians) {
    // Turned by angle a when |q0 . q| = cos(a / 2).
    const float limit = std::cos(minTurnRadians / 2);
    const Quatf& q0 = trajectory.at(0, die).orientation;
    for (std::size_t f = 1; f < trajectory.frameCount(); ++f) {
        const Quatf& q = trajectory.at(f, die).orientation;
        if (std::fabs(q0.x * q.x + q0.y * q.y + q0.z * q.z + q0.w * q.w) <= limit)
            return static_cast<float>(f) * trajectory.dt();
    }
    return trajectory.duration() / 2;
}

} // namespace dice::sim
