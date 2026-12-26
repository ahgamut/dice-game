#include "dice/core/value.h"

namespace dice {

ScoreDisplay IntValue::displayScore() const { return {std::to_string(v_)}; }

double IntValue::numberize() const { return static_cast<double>(v_); }

} // namespace dice
