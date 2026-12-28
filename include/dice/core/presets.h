#pragma once

#include <cstdint>
#include <vector>

#include "dice/core/die.h"
#include "dice/core/rng.h"

namespace dice {

// Level 5's hidden presets: an effect on a die after a roll settles, shown
// on its faces before scores are added. Never shown to players (see
// .claude/LEVELS.md).
enum class Preset {
    None,
    PickedMin,    // picked: the top face becomes the lowest value of the other dice
    PickedMax,    // picked: ... the highest
    PickedMean,   // picked: ... their mean (rounded)
    UnpickedMin,  // not picked: the same three
    UnpickedMax,
    UnpickedMean,
    Concentrate,  // picked: top += the face average, every other face -= average / n (rounded)
    Average,      // picked: every face becomes the face average (rounded)
    Hot,          // likelier if not picked: the top face doubles
    Cold,         // likelier if not picked: the top face halves (rounded down)
    Jackpot,      // likelier if not picked: the top face becomes 3x the largest face
    Constant,     // always: every face becomes one value drawn from the die's family
};
constexpr int kPresetCount = 13;
const char* presetName(Preset preset);

// Chances used by level 5: a die re-draws its preset after a roll with
// kRedrawPicked if it was picked, else kRedrawUnpicked; hot, cold and
// jackpot act with kActUnpicked if the die wasn't picked, else kActPicked.
constexpr double kRedrawPicked = 0.6;
constexpr double kRedrawUnpicked = 0.2;
constexpr double kActUnpicked = 0.6;
constexpr double kActPicked = 0.2;

// A die as it settled after a roll.
struct SettledDie {
    ShapeId shape = ShapeId::D6;
    std::vector<int64_t> faces; // the faces it rolled with
    int topFace = 0;            // index of the face that came up
    bool picked = false;
    Preset preset = Preset::None;
    int family = -1;            // its faces' family (for Constant)
};

// Every die's faces after its preset acts. Each effect is computed from the
// settled values (presets don't chain); `rngs[d]` supplies die d's random
// draws (hot/cold/jackpot chances, Constant's value).
std::vector<std::vector<int64_t>> applyPresets(const std::vector<SettledDie>& dice, std::vector<Rng>& rngs);

} // namespace dice
