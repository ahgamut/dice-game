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

constexpr int kAtlasColumns = 3;
constexpr int kAtlasRows = 2;

// Pip faces 1..6 in a 3x2 grid of square cells: cell (value - 1) sits at
// column (value - 1) % 3, row (value - 1) / 3. Pixels hold antialiased pip
// coverage (255 inside a pip).
Image makeD6PipAtlas(int cellSize);

} // namespace dice::gfx
