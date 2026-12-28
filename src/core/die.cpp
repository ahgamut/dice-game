#include "dice/core/die.h"

#include <utility>

namespace dice {

int faceCount(ShapeId shape) {
    switch (shape) {
    case ShapeId::D4: return 4;
    case ShapeId::D6: return 6;
    case ShapeId::D8: return 8;
    case ShapeId::D10: return 10;
    case ShapeId::D12: return 12;
    case ShapeId::D20: return 20;
    }
    return 0;
}

const char* shapeName(ShapeId shape) {
    switch (shape) {
    case ShapeId::D4: return "d4";
    case ShapeId::D6: return "d6";
    case ShapeId::D8: return "d8";
    case ShapeId::D10: return "d10";
    case ShapeId::D12: return "d12";
    case ShapeId::D20: return "d20";
    }
    return "?";
}

std::optional<ShapeId> parseShape(const std::string& name) {
    for (ShapeId s : kAllShapes)
        if (name == shapeName(s)) return s;
    return std::nullopt;
}

DieSpec standardD6(std::string name, Rgb color) { return standardDie(ShapeId::D6, std::move(name), color); }

DieSpec standardDie(ShapeId shape, std::string name, Rgb color) {
    const int n = faceCount(shape);
    const int lo = shape == ShapeId::D10 ? 0 : 1;
    return DieSpec{std::move(name), shape, std::make_shared<DiscreteUniform>(lo, lo + n - 1), color};
}

} // namespace dice
