#pragma once

#include <string>

#include "dice/core/distribution.h"

namespace dice {

// Physical shape of a die. Determines mesh, collision shape and face layout;
// the values shown come from the die's distribution instead.
enum class ShapeId { D6 };

struct Rgb {
    float r, g, b;
};

struct DieSpec {
    std::string name;
    ShapeId shape = ShapeId::D6;
    DistributionPtr distribution;
    Rgb color{1.0f, 1.0f, 1.0f};
};

// A regular six-sided die showing 1..6 uniformly.
DieSpec standardD6(std::string name, Rgb color);

} // namespace dice
