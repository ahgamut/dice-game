#include "dice/sim/trajectory.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace dice::sim {

Vec3f rotate(const Quatf& q, const Vec3f& v) {
    // v' = v + 2w(u x v) + 2u x (u x v), with u = (q.x, q.y, q.z)
    const float tx = 2 * (q.y * v.z - q.z * v.y);
    const float ty = 2 * (q.z * v.x - q.x * v.z);
    const float tz = 2 * (q.x * v.y - q.y * v.x);
    return {v.x + q.w * tx + (q.y * tz - q.z * ty), v.y + q.w * ty + (q.z * tx - q.x * tz),
            v.z + q.w * tz + (q.x * ty - q.y * tx)};
}

Quatf operator*(const Quatf& a, const Quatf& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

void Trajectory::push(const std::vector<Pose>& framePoses) {
    if (framePoses.size() != numDice_) throw std::invalid_argument("Trajectory::push: wrong number of poses");
    frames_.insert(frames_.end(), framePoses.begin(), framePoses.end());
}

float Trajectory::duration() const {
    const std::size_t n = frameCount();
    return n > 1 ? static_cast<float>(n - 1) * dt_ : 0.0f;
}

Pose Trajectory::sample(float t, std::size_t die) const {
    const std::size_t n = frameCount();
    if (n == 0) return {};
    if (t <= 0 || n == 1) return at(0, die);
    const float f = t / dt_;
    const std::size_t i = static_cast<std::size_t>(f);
    if (i >= n - 1) return at(n - 1, die);
    const float a = f - static_cast<float>(i);
    const Pose& p0 = at(i, die);
    const Pose& p1 = at(i + 1, die);

    Pose out;
    out.position = {p0.position.x + (p1.position.x - p0.position.x) * a,
                    p0.position.y + (p1.position.y - p0.position.y) * a,
                    p0.position.z + (p1.position.z - p0.position.z) * a};

    // Frames are a fraction of a degree apart, so normalized lerp along the
    // shorter arc is indistinguishable from slerp.
    Quatf q1 = p1.orientation;
    const Quatf& q0 = p0.orientation;
    if (q0.x * q1.x + q0.y * q1.y + q0.z * q1.z + q0.w * q1.w < 0) q1 = {-q1.x, -q1.y, -q1.z, -q1.w};
    Quatf q{q0.x + (q1.x - q0.x) * a, q0.y + (q1.y - q0.y) * a, q0.z + (q1.z - q0.z) * a,
            q0.w + (q1.w - q0.w) * a};
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    out.orientation = {q.x / len, q.y / len, q.z / len, q.w / len};
    return out;
}

} // namespace dice::sim
