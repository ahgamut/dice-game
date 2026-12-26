#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace dice {

// Everything a front end needs to present a rolled value. Starts as plain
// text; can grow (glyph ids, colors, ...) as new value kinds appear.
struct ScoreDisplay {
    std::string text;
};

// The outcome of a roll. Concrete kinds (integers, reals, or anything else a
// die might produce) subclass this; scoring only ever sees numberize().
class Value {
public:
    virtual ~Value() = default;

    virtual ScoreDisplay displayScore() const = 0;

    // Numeric contribution of this value to a player's score.
    virtual double numberize() const = 0;
};

using ValuePtr = std::shared_ptr<const Value>;

class IntValue final : public Value {
public:
    explicit IntValue(int64_t v) : v_(v) {}

    int64_t get() const { return v_; }

    ScoreDisplay displayScore() const override;
    double numberize() const override;

private:
    int64_t v_;
};

} // namespace dice
