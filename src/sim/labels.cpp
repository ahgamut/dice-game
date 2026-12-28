#include "dice/sim/labels.h"

#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace dice::sim {

namespace {

constexpr uint64_t kLabelStream = 0x6c6162656c730000ull; // "labels"

using M3 = std::array<std::array<double, 3>, 3>;
struct D3 {
    double x, y, z;
};
D3 toD(const Vec3f& v) { return {v.x, v.y, v.z}; }
double dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
D3 cross(D3 a, D3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
D3 normalize(D3 a) {
    const double s = 1.0 / std::sqrt(dot(a, a));
    return {a.x * s, a.y * s, a.z * s};
}

// Orthonormal frame (as matrix rows) from two non-parallel directions.
M3 frame(D3 a, D3 b) {
    const D3 e1 = normalize(a);
    const double d = dot(b, e1);
    const D3 e2 = normalize({b.x - d * e1.x, b.y - d * e1.y, b.z - d * e1.z});
    const D3 e3 = cross(e1, e2);
    return {{{e1.x, e1.y, e1.z}, {e2.x, e2.y, e2.z}, {e3.x, e3.y, e3.z}}};
}

D3 transform(const M3& m, D3 v) {
    return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
            m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
}

Quatf toQuat(const M3& m) {
    // Shepperd's method.
    const double trace = m[0][0] + m[1][1] + m[2][2];
    double x, y, z, w;
    if (trace > 0) {
        const double s = std::sqrt(trace + 1.0) * 2;
        x = (m[2][1] - m[1][2]) / s, y = (m[0][2] - m[2][0]) / s, z = (m[1][0] - m[0][1]) / s, w = s / 4;
    } else if (m[0][0] >= m[1][1] && m[0][0] >= m[2][2]) {
        const double s = std::sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2;
        x = s / 4, y = (m[0][1] + m[1][0]) / s, z = (m[0][2] + m[2][0]) / s, w = (m[2][1] - m[1][2]) / s;
    } else if (m[1][1] >= m[2][2]) {
        const double s = std::sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2;
        x = (m[0][1] + m[1][0]) / s, y = s / 4, z = (m[1][2] + m[2][1]) / s, w = (m[0][2] - m[2][0]) / s;
    } else {
        const double s = std::sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2;
        x = (m[0][2] + m[2][0]) / s, y = (m[1][2] + m[2][1]) / s, z = s / 4, w = (m[1][0] - m[0][1]) / s;
    }
    const double n = std::sqrt(x * x + y * y + z * z + w * w);
    return {static_cast<float>(x / n), static_cast<float>(y / n), static_cast<float>(z / n), static_cast<float>(w / n)};
}

// Every rotation mapping the readings onto themselves: those taking a fixed
// pair of readings (a, b) onto another pair at the same angle, kept if they
// permute all readings.
std::vector<Symmetry> buildSymmetries(const ShapeGeometry& g) {
    std::vector<D3> r;
    for (const Vec3f& v : g.readings) r.push_back(toD(v));
    const std::size_t n = r.size();
    std::size_t b = 1;
    while (std::fabs(dot(r[0], r[b])) > 0.99) ++b;
    const double angle = dot(r[0], r[b]);
    const M3 from = frame(r[0], r[b]);

    std::vector<Symmetry> out;
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < n; ++j) {
            if (i == j || std::fabs(dot(r[i], r[j]) - angle) > 1e-6) continue;
            // R = to^T * from maps from's basis onto to's.
            const M3 to = frame(r[i], r[j]);
            M3 rot{};
            for (int row = 0; row < 3; ++row)
                for (int col = 0; col < 3; ++col)
                    for (int k = 0; k < 3; ++k) rot[row][col] += to[k][row] * from[k][col];
            std::vector<int> image(n, -1);
            bool ok = true;
            for (std::size_t p = 0; p < n && ok; ++p) {
                const D3 q = transform(rot, r[p]);
                for (std::size_t t = 0; t < n; ++t)
                    if (dot(q, r[t]) > 1 - 1e-6) image[p] = static_cast<int>(t);
                ok = image[p] >= 0;
            }
            if (!ok) continue;
            bool known = false;
            for (const Symmetry& s : out) known = known || s.image == image;
            if (!known) out.push_back({toQuat(rot), image});
        }
    return out;
}

} // namespace

const std::vector<Symmetry>& shapeSymmetries(ShapeId shape) {
    static const std::array<std::vector<Symmetry>, kAllShapes.size()> all = [] {
        std::array<std::vector<Symmetry>, kAllShapes.size()> a;
        for (std::size_t i = 0; i < kAllShapes.size(); ++i) a[i] = buildSymmetries(shapeGeometry(kAllShapes[i]));
        return a;
    }();
    for (std::size_t i = 0; i < kAllShapes.size(); ++i)
        if (kAllShapes[i] == shape) return all[i];
    throw std::invalid_argument("shapeSymmetries: unknown shape");
}

int labelAt(const ShapeGeometry& shape, const Symmetry& s, int reading) {
    // The mesh reading that the rotation brings to `reading`.
    for (std::size_t j = 0; j < s.image.size(); ++j)
        if (s.image[j] == reading) return shape.baseLabels[j];
    throw std::invalid_argument("labelAt: bad reading");
}

const Symmetry& symmetryShowing(ShapeId shape, int value, int reading, Rng& rng) {
    const ShapeGeometry& g = shapeGeometry(shape);
    std::vector<const Symmetry*> candidates;
    for (const Symmetry& s : shapeSymmetries(shape))
        if (labelAt(g, s, reading) == value) candidates.push_back(&s);
    if (candidates.empty())
        throw std::invalid_argument(std::string("symmetryShowing: a ") + shapeName(shape) + " can't show " +
                                    std::to_string(value));
    return *candidates[rng.below(candidates.size())];
}

std::vector<Quatf> labelRotations(const RollResult& roll, const std::vector<ShapeId>& shapes,
                                  const std::vector<int>& values, uint64_t throwSeed) {
    if (values.size() != roll.top.size() || shapes.size() != roll.top.size())
        throw std::invalid_argument("labelRotations: size mismatch");
    std::vector<Quatf> out;
    for (std::size_t i = 0; i < values.size(); ++i) {
        Rng rng(deriveSeed(throwSeed, kLabelStream, i));
        out.push_back(symmetryShowing(shapes[i], values[i], roll.top[i].reading, rng).rotation);
    }
    return out;
}

} // namespace dice::sim
