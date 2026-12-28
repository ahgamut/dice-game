#include "dice/sim/playback.h"

#include <stdexcept>
#include <utility>

namespace dice::sim {

RollPlayback::RollPlayback(RollResult roll, std::vector<Quatf> labelRotations)
    : roll_(std::move(roll)), labelRotations_(std::move(labelRotations)) {
    if (labelRotations_.size() != roll_.trajectory.numDice())
        throw std::invalid_argument("RollPlayback: one label rotation per die required");
}

void RollPlayback::advance(float seconds) {
    const float end = roll_.trajectory.duration();
    time_ = time_ + seconds > end ? end : time_ + seconds;
}

Pose RollPlayback::visualPoseAt(float t, std::size_t die) const {
    Pose p = roll_.trajectory.sample(t, die);
    p.orientation = p.orientation * labelRotations_[die];
    return p;
}

} // namespace dice::sim
