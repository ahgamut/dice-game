#include "dice/gfx/pip_atlas.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace dice::gfx {

namespace {

struct P {
    float u, v;
};

std::vector<P> pipLayout(int value) {
    const float lo = 0.27f, mid = 0.5f, hi = 0.73f;
    switch (value) {
    case 1: return {{mid, mid}};
    case 2: return {{lo, lo}, {hi, hi}};
    case 3: return {{lo, lo}, {mid, mid}, {hi, hi}};
    case 4: return {{lo, lo}, {hi, lo}, {lo, hi}, {hi, hi}};
    case 5: return {{lo, lo}, {hi, lo}, {mid, mid}, {lo, hi}, {hi, hi}};
    default: return {{lo, lo}, {hi, lo}, {lo, mid}, {hi, mid}, {lo, hi}, {hi, hi}};
    }
}

} // namespace

Image makeD6PipAtlas(int cellSize) {
    Image img;
    img.width = cellSize * kAtlasColumns;
    img.height = cellSize * kAtlasRows;
    img.pixels.assign(static_cast<std::size_t>(img.width) * img.height, 0);

    const float radius = 0.085f;
    const float soft = 1.5f / cellSize; // antialiasing band, in uv
    for (int value = 1; value <= 6; ++value) {
        const int cx = (value - 1) % kAtlasColumns, cy = (value - 1) / kAtlasColumns;
        // The single pip of a 1 is traditionally larger.
        const float r = value == 1 ? radius * 1.5f : radius;
        const auto pips = pipLayout(value);
        for (int y = 0; y < cellSize; ++y) {
            for (int x = 0; x < cellSize; ++x) {
                const float u = (x + 0.5f) / cellSize, v = (y + 0.5f) / cellSize;
                float coverage = 0;
                for (const P& p : pips) {
                    const float d = std::hypot(u - p.u, v - p.v);
                    coverage = std::max(coverage, std::clamp((r - d) / soft + 0.5f, 0.0f, 1.0f));
                }
                img.pixels[static_cast<std::size_t>(cy * cellSize + y) * img.width + cx * cellSize + x] =
                    static_cast<uint8_t>(std::lround(coverage * 255));
            }
        }
    }
    return img;
}

} // namespace dice::gfx
