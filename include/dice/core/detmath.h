#pragma once

namespace dice {

// Natural logarithm and exponential computed with only IEEE-exact
// operations (+ - * /, frexp, ldexp, floor), so they give bit-identical
// results on every platform, unlike libm (glibc natively vs emscripten's
// libc). Within 3 ulp of the true value. Random variates built on them (see
// variates.h) replay identically everywhere from a seed.
//
// detLog: x > 0 (returns -inf for 0, NaN for negative or NaN input).
// detExp: underflows to 0 below about -745 and overflows to +inf above
// about 709.8.
double detLog(double x);
double detExp(double x);

} // namespace dice
