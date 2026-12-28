#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace dice::gfx {

// Single-channel image; row 0 is the bottom (matches GL texture t = 0).
struct Image {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels;

    uint8_t at(int x, int y) const { return pixels[static_cast<std::size_t>(y) * width + x]; }
};

// Die labels, one per square cell of a grid: cell c holds texts[c] (short
// strings: numbers with an optional minus sign, as the dice use). Pixels
// hold antialiased coverage (255 = fully inside a glyph). Cell c sits at
// column c % kLabelAtlasColumns, row c / kLabelAtlasColumns, and a label
// reads upright with its top toward higher rows. Long texts shrink to fit
// the cell's width.
constexpr int kLabelAtlasColumns = 16;
constexpr int kLabelAtlasRows = 8;
constexpr int kLabelAtlasCells = kLabelAtlasColumns * kLabelAtlasRows;

// True if the text reads as a different number upside down (6, 9, 16 or 91,
// ...): such labels get an underline. A minus sign already shows which way
// is up.
bool needsUnderline(const std::string& text);

// `ttf` is a TrueType font (DroidSans in the game). If it is empty or
// unreadable the atlas stays blank; texts past kLabelAtlasCells are dropped.
Image makeLabelAtlas(int cellSize, const std::vector<uint8_t>& ttf, const std::vector<std::string>& texts);

} // namespace dice::gfx
