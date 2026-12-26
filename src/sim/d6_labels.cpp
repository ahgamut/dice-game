#include "dice/sim/d6_labels.h"

#include <cmath>
#include <stdexcept>

namespace dice::sim {

namespace {

constexpr uint64_t kLabelStream = 0x6c6162656c730000ull; // "labels"

using IVec3 = std::array<int, 3>;

IVec3 faceNormal(int face) {
    IVec3 n{0, 0, 0};
    n[face / 2] = face % 2 == 0 ? 1 : -1;
    return n;
}

int faceOf(const IVec3& n) {
    for (int axis = 0; axis < 3; ++axis) {
        if (n[axis] != 0) return axis * 2 + (n[axis] > 0 ? 0 : 1);
    }
    throw std::logic_error("faceOf: zero vector");
}

IVec3 applyTransposed(const D6Symmetry& r, const IVec3& v) {
    IVec3 out{};
    for (int i = 0; i < 3; ++i) out[i] = r.m[0][i] * v[0] + r.m[1][i] * v[1] + r.m[2][i] * v[2];
    return out;
}

int det(const D6Symmetry& r) {
    const auto& m = r.m;
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

std::vector<D6Symmetry> buildSymmetries() {
    // Signed permutation matrices with determinant +1.
    static const int perms[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    std::vector<D6Symmetry> out;
    for (const auto& p : perms) {
        for (int signs = 0; signs < 8; ++signs) {
            D6Symmetry r{};
            for (int row = 0; row < 3; ++row) r.m[row][p[row]] = (signs >> row) & 1 ? -1 : 1;
            if (det(r) == 1) out.push_back(r);
        }
    }
    return out;
}

} // namespace

int d6BaseLabel(int face) {
    static const int labels[kD6FaceCount] = {3, 4, 1, 6, 2, 5};
    return labels[face];
}

const std::vector<D6Symmetry>& d6Symmetries() {
    static const std::vector<D6Symmetry> all = buildSymmetries();
    return all;
}

int d6LabelOnFace(const D6Symmetry& r, int face) {
    // The mesh face that ends up at `face` is the one whose base normal maps
    // onto it: n_base = R^T n_face.
    return d6BaseLabel(faceOf(applyTransposed(r, faceNormal(face))));
}

D6Symmetry d6SymmetryShowing(int value, int face, Rng& rng) {
    if (value < 1 || value > 6) throw std::invalid_argument("d6SymmetryShowing: value out of range");
    if (face < 0 || face >= kD6FaceCount) throw std::invalid_argument("d6SymmetryShowing: bad face");
    std::vector<const D6Symmetry*> candidates;
    for (const D6Symmetry& r : d6Symmetries()) {
        if (d6LabelOnFace(r, face) == value) candidates.push_back(&r);
    }
    return *candidates[rng.below(candidates.size())];
}

Quatf toQuat(const D6Symmetry& r) {
    // Shepperd's method on the (exact) integer matrix.
    const auto& m = r.m;
    const float trace = static_cast<float>(m[0][0] + m[1][1] + m[2][2]);
    Quatf q;
    if (trace > 0) {
        const float s = std::sqrt(trace + 1.0f) * 2;
        q = {(m[2][1] - m[1][2]) / s, (m[0][2] - m[2][0]) / s, (m[1][0] - m[0][1]) / s, s / 4};
    } else if (m[0][0] >= m[1][1] && m[0][0] >= m[2][2]) {
        const float s = std::sqrt(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2;
        q = {s / 4, (m[0][1] + m[1][0]) / s, (m[0][2] + m[2][0]) / s, (m[2][1] - m[1][2]) / s};
    } else if (m[1][1] >= m[2][2]) {
        const float s = std::sqrt(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2;
        q = {(m[0][1] + m[1][0]) / s, s / 4, (m[1][2] + m[2][1]) / s, (m[0][2] - m[2][0]) / s};
    } else {
        const float s = std::sqrt(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2;
        q = {(m[0][2] + m[2][0]) / s, (m[1][2] + m[2][1]) / s, s / 4, (m[1][0] - m[0][1]) / s};
    }
    return q;
}

std::vector<Quatf> d6LabelRotations(const RollResult& roll, const std::vector<int>& values, uint64_t throwSeed) {
    if (values.size() != roll.topFace.size()) throw std::invalid_argument("d6LabelRotations: size mismatch");
    std::vector<Quatf> out;
    for (std::size_t i = 0; i < values.size(); ++i) {
        Rng rng(deriveSeed(throwSeed, kLabelStream, i));
        out.push_back(toQuat(d6SymmetryShowing(values[i], roll.topFace[i].face, rng)));
    }
    return out;
}

} // namespace dice::sim
