#include "dice/gfx/label_atlas.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

// Dear ImGui's copy of stb_truetype (imgui compiles its own with static
// linkage, so this file needs one too). Only the functions used here end up
// in the binary.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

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

// Writes coverage into a cell, keeping the maximum of what's there.
struct CellWriter {
    Image& img;
    int cell, size;
    void put(int x, int y, float coverage) {
        if (x < 0 || y < 0 || x >= size || y >= size) return;
        const int cx = cell % kLabelAtlasColumns, cy = cell / kLabelAtlasColumns;
        uint8_t& p = img.pixels[static_cast<std::size_t>(cy * size + y) * img.width + cx * size + x];
        p = std::max(p, static_cast<uint8_t>(std::lround(std::clamp(coverage, 0.0f, 1.0f) * 255)));
    }
};

void drawPips(Image& img, int value, int size) {
    CellWriter out{img, pipCell(value), size};
    const float radius = 0.085f;
    const float soft = 1.5f / size; // antialiasing band, in uv
    // The single pip of a 1 is traditionally larger.
    const float r = value == 1 ? radius * 1.5f : radius;
    const auto pips = pipLayout(value);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const float u = (x + 0.5f) / size, v = (y + 0.5f) / size;
            float coverage = 0;
            for (const P& p : pips) coverage = std::max(coverage, (r - std::hypot(u - p.u, v - p.v)) / soft + 0.5f);
            out.put(x, y, coverage);
        }
}

// The number centered in its cell, as large as fits; 6 and 9 get an
// underline so they can't be confused upside down.
void drawNumber(Image& img, const stbtt_fontinfo& font, int value, int size) {
    CellWriter out{img, numberCell(value), size};
    const std::string text = std::to_string(value);
    const bool underline = value == 6 || value == 9;

    // Size so the digits are 60% of the cell tall, then shrink if wide.
    int x0, y0, x1, y1;
    stbtt_GetCodepointBox(&font, '0', &x0, &y0, &x1, &y1);
    float scale = 0.60f * size / static_cast<float>(y1 - y0);
    auto widthAt = [&](float s) {
        float w = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            int advance, bearing;
            stbtt_GetCodepointHMetrics(&font, text[i], &advance, &bearing);
            w += advance * s;
            if (i + 1 < text.size()) w += stbtt_GetCodepointKernAdvance(&font, text[i], text[i + 1]) * s;
        }
        return w;
    };
    scale = std::min(scale, 0.84f * size / widthAt(scale) * scale);
    const float digitHeight = (y1 - y0) * scale;

    // Center the ink, not the advance widths (a "1" has a wide left margin).
    float inkLeft = 1e9f, inkRight = -1e9f, pen = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        int bx0, by0, bx1, by1;
        stbtt_GetCodepointBox(&font, text[i], &bx0, &by0, &bx1, &by1);
        inkLeft = std::min(inkLeft, pen + bx0 * scale);
        inkRight = std::max(inkRight, pen + bx1 * scale);
        int advance, bearing;
        stbtt_GetCodepointHMetrics(&font, text[i], &advance, &bearing);
        pen += advance * scale;
        if (i + 1 < text.size()) pen += stbtt_GetCodepointKernAdvance(&font, text[i], text[i + 1]) * scale;
    }

    // Pen position in cell pixels with y up: digits centered vertically.
    float penX = (size - (inkRight - inkLeft)) / 2 - inkLeft;
    const float baseline = (size - digitHeight) / 2 + (underline ? 0.04f * size : 0.0f) - y0 * scale;
    for (std::size_t i = 0; i < text.size(); ++i) {
        int w = 0, h = 0, xoff = 0, yoff = 0;
        const float shift = penX - std::floor(penX);
        unsigned char* bitmap = stbtt_GetCodepointBitmapSubpixel(&font, scale, scale, shift, 0, text[i], &w, &h, &xoff, &yoff);
        if (!bitmap) w = h = 0;
        // stb rows go down from the glyph's top (y up = -yoff).
        for (int row = 0; row < h; ++row)
            for (int col = 0; col < w; ++col) {
                const int x = static_cast<int>(std::floor(penX)) + xoff + col;
                const int y = static_cast<int>(std::lround(baseline)) - (yoff + row) - 1;
                out.put(x, y, bitmap[row * w + col] / 255.0f);
            }
        if (bitmap) stbtt_FreeBitmap(bitmap, nullptr);
        int advance, bearing;
        stbtt_GetCodepointHMetrics(&font, text[i], &advance, &bearing);
        penX += advance * scale;
        if (i + 1 < text.size()) penX += stbtt_GetCodepointKernAdvance(&font, text[i], text[i + 1]) * scale;
    }
    if (underline) {
        const float barW = (inkRight - inkLeft) * 0.8f, barH = 0.06f * size;
        const float top = baseline - 0.06f * size; // a small gap under the digit
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const float px = x + 0.5f, py = y + 0.5f;
                const float cov = std::min({px - (size - barW) / 2, (size + barW) / 2 - px, py - (top - barH), top - py});
                out.put(x, y, cov + 0.5f);
            }
    }
}

} // namespace

Image makeLabelAtlas(int cellSize, const std::vector<uint8_t>& ttf) {
    Image img;
    img.width = cellSize * kLabelAtlasColumns;
    img.height = cellSize * kLabelAtlasRows;
    img.pixels.assign(static_cast<std::size_t>(img.width) * img.height, 0);
    for (int value = 1; value <= 6; ++value) drawPips(img, value, cellSize);

    stbtt_fontinfo font;
    if (!ttf.empty() && stbtt_InitFont(&font, ttf.data(), stbtt_GetFontOffsetForIndex(ttf.data(), 0)))
        for (int value = 0; value <= kMaxNumberLabel; ++value) drawNumber(img, font, value, cellSize);
    return img;
}

} // namespace dice::gfx
