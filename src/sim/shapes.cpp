#include "dice/sim/shapes.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <stdexcept>

namespace dice::sim {

namespace {

// Everything here is built in double precision without libm trigonometry
// (only sqrt, which is exact everywhere), so the geometry, and the physics
// that uses it, is bit-identical natively and in WebAssembly.
struct V {
    double x = 0, y = 0, z = 0;
};
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(double s, V a) { return {s * a.x, s * a.y, s * a.z}; }
double dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double length(V a) { return std::sqrt(dot(a, a)); }
V normalize(V a) { return (1.0 / length(a)) * a; }
Vec3f toF(V a) { return {static_cast<float>(a.x), static_cast<float>(a.y), static_cast<float>(a.z)}; }

constexpr double kEps = 1e-9;

std::vector<V> rawVertices(ShapeId shape) {
    const double s5 = std::sqrt(5.0);
    const double phi = (1 + s5) / 2;
    switch (shape) {
    case ShapeId::D4:
        return {{1, 1, 1}, {1, -1, -1}, {-1, 1, -1}, {-1, -1, 1}};
    case ShapeId::D6: {
        std::vector<V> v;
        for (int i = 0; i < 8; ++i) v.push_back({i & 1 ? 0.5 : -0.5, i & 2 ? 0.5 : -0.5, i & 4 ? 0.5 : -0.5});
        return v;
    }
    case ShapeId::D8:
        return {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    case ShapeId::D10: {
        // Pentagonal trapezohedron: two apexes and a zigzag ring of 10
        // corners at 36 degree steps, alternately above and below the
        // equator. cos/sin of multiples of 36 degrees in closed form.
        const double c36 = (1 + s5) / 4, s36 = std::sqrt(10 - 2 * s5) / 4;
        const double c72 = (s5 - 1) / 4, s72 = std::sqrt(10 + 2 * s5) / 4;
        const double cs[10][2] = {{1, 0},     {c36, s36},   {c72, s72},   {-c72, s72},  {-c36, s36},
                                  {-1, 0},    {-c36, -s36}, {-c72, -s72}, {c72, -s72},  {c36, -s36}};
        // Ring height; the apex height that makes the kites planar follows
        // (see the section through a kite's axis of symmetry).
        const double ring = 0.11, apex = ring * (1 + c36) / (1 - c36);
        std::vector<V> v{{0, apex, 0}, {0, -apex, 0}};
        for (int k = 0; k < 10; ++k) v.push_back({cs[k][0], k % 2 ? -ring : ring, cs[k][1]});
        return v;
    }
    case ShapeId::D12: {
        std::vector<V> v;
        for (int i = 0; i < 8; ++i) v.push_back({i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : -1.0, i & 4 ? 1.0 : -1.0});
        for (double a : {-1.0, 1.0})
            for (double b : {-1.0, 1.0}) {
                v.push_back({0, a / phi, b * phi});
                v.push_back({a / phi, b * phi, 0});
                v.push_back({a * phi, 0, b / phi});
            }
        return v;
    }
    case ShapeId::D20: {
        std::vector<V> v;
        for (double a : {-1.0, 1.0})
            for (double b : {-1.0, 1.0}) {
                v.push_back({0, a, b * phi});
                v.push_back({a, b * phi, 0});
                v.push_back({a * phi, 0, b});
            }
        return v;
    }
    }
    throw std::invalid_argument("rawVertices: unknown shape");
}

struct Face {
    std::vector<int> corners;
    V normal;
};

// Faces of the convex hull of a small point set (all points are corners):
// every plane through three points with all points on one side, merged by
// normal. Corners are ordered by walking the convex polygon (no angles).
std::vector<Face> hullFaces(const std::vector<V>& pts) {
    std::vector<Face> faces;
    const int n = static_cast<int>(pts.size());
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j)
            for (int k = j + 1; k < n; ++k) {
                V normal = cross(pts[j] - pts[i], pts[k] - pts[i]);
                if (length(normal) < 1e-6) continue;
                normal = normalize(normal);
                double d = dot(normal, pts[i]);
                bool below = true, above = true;
                for (const V& p : pts) {
                    const double s = dot(normal, p) - d;
                    below = below && s <= 1e-7;
                    above = above && s >= -1e-7;
                }
                if (!below && !above) continue;
                if (!below) {
                    normal = -1.0 * normal;
                    d = -d;
                }
                bool known = false;
                for (const Face& f : faces) known = known || dot(f.normal, normal) > 1 - kEps;
                if (known) continue;
                std::vector<int> on;
                for (int p = 0; p < n; ++p)
                    if (std::fabs(dot(normal, pts[p]) - d) < 1e-7) on.push_back(p);
                // Walk: from each corner, the next one has every other corner
                // on its left (counterclockwise seen from outside).
                std::vector<int> ring{on.front()};
                while (ring.size() < on.size()) {
                    const V& p = pts[ring.back()];
                    for (int q : on) {
                        if (q == ring.back()) continue;
                        bool allLeft = true;
                        for (int r : on)
                            if (r != q && r != ring.back())
                                allLeft = allLeft && dot(cross(pts[q] - p, pts[r] - p), normal) > -1e-9;
                        if (allLeft) {
                            ring.push_back(q);
                            break;
                        }
                    }
                }
                faces.push_back({ring, normal});
            }
    return faces;
}

// Rotation taking unit vector `from` to +Y (Rodrigues, no trig).
std::array<V, 3> rotationToUp(V from) {
    const V up{0, 1, 0};
    const double c = dot(from, up);
    V axis = cross(from, up);
    const double s = length(axis);
    if (s < kEps) return {V{1, 0, 0}, V{0, 1, 0}, V{0, 0, 1}};
    axis = (1.0 / s) * axis;
    const double t = 1 - c;
    return {V{c + t * axis.x * axis.x, t * axis.x * axis.y - s * axis.z, t * axis.x * axis.z + s * axis.y},
            V{t * axis.x * axis.y + s * axis.z, c + t * axis.y * axis.y, t * axis.y * axis.z - s * axis.x},
            V{t * axis.x * axis.z - s * axis.y, t * axis.y * axis.z + s * axis.x, c + t * axis.z * axis.z}};
}
V transform(const std::array<V, 3>& m, V v) { return {dot(m[0], v), dot(m[1], v), dot(m[2], v)}; }

// Sort key for directions: highest first, then by x, then z. Rounded so
// that tiny differences can't make the order platform-dependent.
std::array<int64_t, 3> directionKey(V d) {
    return {-std::llround(d.y * 1e6), -std::llround(d.x * 1e6), -std::llround(d.z * 1e6)};
}

// Size of each shape: the distance from the center to a face (so the
// resting height). A d6 is 0.5; bigger dice are a little bigger, as in a
// real set.
double targetInradius(ShapeId shape) {
    switch (shape) {
    case ShapeId::D4: return 0.30;
    case ShapeId::D6: return 0.50;
    case ShapeId::D8: return 0.50;
    case ShapeId::D10: return 0.52;
    case ShapeId::D12: return 0.60;
    case ShapeId::D20: return 0.62;
    }
    return 0.5;
}

ShapeGeometry build(ShapeId shape) {
    std::vector<V> pts = rawVertices(shape);
    std::vector<Face> faces = hullFaces(pts);
    const bool corner = shape == ShapeId::D4;

    if (shape == ShapeId::D6) {
        // Historical face order: +X -X +Y -Y +Z -Z.
        const V order[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        std::vector<Face> sorted;
        for (const V& n : order)
            for (const Face& f : faces)
                if (dot(f.normal, n) > 1 - kEps) sorted.push_back(f);
        faces = sorted;
    } else {
        // Turn the die so it rests flat: the highest reading points up.
        std::vector<V> dirs;
        if (corner)
            for (const V& p : pts) dirs.push_back(normalize(p));
        else
            for (const Face& f : faces) dirs.push_back(f.normal);
        const V top = *std::min_element(dirs.begin(), dirs.end(),
                                        [](V a, V b) { return directionKey(a) < directionKey(b); });
        const auto m = rotationToUp(top);
        for (V& p : pts) p = transform(m, p);
        for (Face& f : faces) f.normal = normalize(transform(m, f.normal));
        std::sort(faces.begin(), faces.end(),
                  [](const Face& a, const Face& b) { return directionKey(a.normal) < directionKey(b.normal); });
        if (corner) {
            // Readings are the corners: renumber them top-first too.
            std::vector<int> order(pts.size());
            std::iota(order.begin(), order.end(), 0);
            std::sort(order.begin(), order.end(), [&](int a, int b) {
                return directionKey(normalize(pts[a])) < directionKey(normalize(pts[b]));
            });
            std::vector<int> newIndex(pts.size());
            std::vector<V> sortedPts;
            for (std::size_t i = 0; i < order.size(); ++i) {
                newIndex[order[i]] = static_cast<int>(i);
                sortedPts.push_back(pts[order[i]]);
            }
            pts = sortedPts;
            for (Face& f : faces)
                for (int& c : f.corners) c = newIndex[c];
        }
    }

    // Scale to size.
    double inradius = dot(faces.front().normal, pts[faces.front().corners.front()]);
    const double scale = targetInradius(shape) / inradius;
    for (V& p : pts) p = scale * p;
    inradius *= scale;

    ShapeGeometry g;
    g.id = shape;
    g.readsCorner = corner;
    g.inradius = static_cast<float>(inradius);
    g.convexRadius = shape == ShapeId::D6 ? 0.10f : (corner ? 0.05f : 0.06f);
    for (const V& p : pts) g.vertices.push_back(toF(p));
    for (const Face& f : faces) {
        g.faces.push_back(f.corners);
        g.faceNormals.push_back(toF(f.normal));
    }
    std::vector<V> readings;
    if (corner)
        for (const V& p : pts) readings.push_back(normalize(p));
    else
        for (const Face& f : faces) readings.push_back(f.normal);
    for (const V& r : readings) g.readings.push_back(toF(r));

    // Values.
    const int n = faceCount(shape);
    if (static_cast<int>(readings.size()) != n) throw std::logic_error("shape: reading count != face count");
    if (shape == ShapeId::D6) {
        g.baseLabels = {3, 4, 1, 6, 2, 5};
    } else if (corner) {
        g.baseLabels = {1, 2, 3, 4};
    } else {
        // Opposite readings sum to lo + hi, the lower value on the
        // reading that comes first (so the top shows the lowest).
        const int lo = shape == ShapeId::D10 ? 0 : 1, hi = lo + n - 1;
        g.baseLabels.assign(static_cast<std::size_t>(n), -1);
        int next = lo;
        for (int i = 0; i < n; ++i) {
            if (g.baseLabels[static_cast<std::size_t>(i)] >= 0) continue;
            for (int j = 0; j < n; ++j)
                if (dot(readings[static_cast<std::size_t>(i)], readings[static_cast<std::size_t>(j)]) < -1 + 1e-6) {
                    g.baseLabels[static_cast<std::size_t>(i)] = next;
                    g.baseLabels[static_cast<std::size_t>(j)] = lo + hi - next;
                    ++next;
                }
        }
    }
    return g;
}

} // namespace

const ShapeGeometry& shapeGeometry(ShapeId shape) {
    static const std::array<ShapeGeometry, kAllShapes.size()> all = [] {
        std::array<ShapeGeometry, kAllShapes.size()> a;
        for (std::size_t i = 0; i < kAllShapes.size(); ++i) a[i] = build(kAllShapes[i]);
        return a;
    }();
    for (std::size_t i = 0; i < kAllShapes.size(); ++i)
        if (kAllShapes[i] == shape) return all[i];
    throw std::invalid_argument("shapeGeometry: unknown shape");
}

TopReading topReading(const ShapeGeometry& shape, const Quatf& orientation) {
    TopReading best{0, -2.0f};
    for (std::size_t i = 0; i < shape.readings.size(); ++i) {
        const float up = rotate(orientation, shape.readings[i]).y;
        if (up > best.cosine) best = {static_cast<int>(i), up};
    }
    return best;
}

} // namespace dice::sim
