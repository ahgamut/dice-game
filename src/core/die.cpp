#include "dice/core/die.h"

#include <utility>

namespace dice {

DieSpec standardD6(std::string name, Rgb color) {
    return DieSpec{std::move(name), ShapeId::D6, std::make_shared<DiscreteUniform>(1, 6), color};
}

} // namespace dice
