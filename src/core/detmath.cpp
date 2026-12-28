#include "dice/core/detmath.h"

#include <cmath>
#include <limits>

namespace dice {

namespace {

// ln 2 split so that k * kLn2Hi is exact for |k| < 2^20 (fdlibm's constants).
constexpr double kLn2Hi = 6.93147180369123816490e-01;
constexpr double kLn2Lo = 1.90821492927058770002e-10;
constexpr double kInvLn2 = 1.44269504088896338700e+00;
constexpr double kSqrtHalf = 0.70710678118654752440;

} // namespace

double detLog(double x) {
    if (x != x || x < 0) return std::numeric_limits<double>::quiet_NaN();
    if (x == 0) return -std::numeric_limits<double>::infinity();
    if (x == std::numeric_limits<double>::infinity()) return x;

    // x = m * 2^e with m in [sqrt(1/2), sqrt(2)).
    int e = 0;
    double m = std::frexp(x, &e);
    if (m < kSqrtHalf) {
        m *= 2;
        --e;
    }
    // log m = 2 atanh(s) = 2 (s + s^3/3 + s^5/5 + ...), |s| <= 0.1716: the
    // terms after s^25 are below 1e-21 relative.
    const double s = (m - 1) / (m + 1);
    const double s2 = s * s;
    double series = 1.0 / 27;
    for (int k = 25; k >= 1; k -= 2) series = 1.0 / k + s2 * series;
    const double logM = 2 * s * series;
    const double de = e;
    return de * kLn2Hi + (de * kLn2Lo + logM);
}

double detExp(double x) {
    if (x != x) return x;
    if (x > 709.782712893383973096) return std::numeric_limits<double>::infinity();
    if (x < -745.133219101941108420) return 0;

    // x = k ln2 + r with |r| <= ln2 / 2 (Cody-Waite: two-part ln 2).
    const double k = std::floor(x * kInvLn2 + 0.5);
    const double r = (x - k * kLn2Hi) - k * kLn2Lo;
    // exp r by its Taylor series to degree 13: the remainder is below 1e-17
    // relative for |r| <= 0.347.
    double p = 1.0;
    for (int n = 13; n >= 1; --n) p = 1.0 + r * p / n;
    return std::ldexp(p, static_cast<int>(k));
}

} // namespace dice
