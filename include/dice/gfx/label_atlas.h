#pragma once

#include <cstdint>
#include <vector>

namespace dice::gfx {

// Single-channel image; row 0 is the bottom (matches GL texture t = 0).
struct Image {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;

    uint8_t at(int x, int y) const { return pixels[static_cast<std::size_t>(y) * width + x]; }
};

// Every label a die face can carry, one per square cell of a grid: the
// numbers 0..20. Pixels hold antialiased coverage (255 = fully inside a
// glyph). Cell c sits at column c % kLabelAtlasColumns, row
// c / kLabelAtlasColumns, and a label reads upright with its top toward
// higher rows.
constexpr int kLabelAtlasColumns = 8;
constexpr int kLabelAtlasRows = 3;
constexpr int kMaxNumberLabel = 20;

inline int numberCell(int value) { return value; } // value 0..20

// `ttf` is a TrueType font for the numbers (DroidSans in the game). If it
// is empty or unreadable, the atlas stays blank.
Image makeLabelAtlas(int cellSize, const std::vector<uint8_t>& ttf);

} // namespace dice::gfx
