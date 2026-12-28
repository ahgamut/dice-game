#pragma once

#include <array>
#include <optional>
#include <string>

#include "dice/core/distribution.h"

namespace dice {

// Physical shape of a die. Determines mesh, collision shape and face layout;
// the values shown come from the die's distribution instead.
enum class ShapeId { D4, D6, D8, D10, D12, D20 };

constexpr std::array<ShapeId, 6> kAllShapes{ShapeId::D4, ShapeId::D6, ShapeId::D8,
                                            ShapeId::D10, ShapeId::D12, ShapeId::D20};

int faceCount(ShapeId shape);
// "d4", "d6", ...
const char* shapeName(ShapeId shape);
std::optional<ShapeId> parseShape(const std::string& name);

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

// The usual die of each shape, every face equally likely: 1..n, except the
// d10, which shows 0..9.
DieSpec standardDie(ShapeId shape, std::string name, Rgb color);

} // namespace dice
