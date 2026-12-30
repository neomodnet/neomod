#pragma once
// Copyright (c) 2026, WH, All rights reserved.

#include "types.h"

#include <cmath>

// Math functions that return the same bits on every platform, for results that have to match between them.
// A <cmath> function that is missing here can differ between platforms, so it needs its own version first.
namespace Mc {

// exact everywhere
using std::abs;
using std::ceil;
using std::copysign;
using std::fabs;
using std::floor;
using std::fmod;
using std::fpclassify;
using std::frexp;
using std::ilogb;
using std::isfinite;
using std::isinf;
using std::isnan;
using std::isnormal;
using std::ldexp;
using std::llrint;
using std::llround;
using std::modf;
using std::nearbyint;
using std::nextafter;
using std::remainder;
using std::rint;
using std::round;
using std::scalbn;
using std::signbit;
using std::sqrt;
using std::trunc;

// these treat denormals as zero
[[nodiscard]] f64 pow(f64 x, f64 y);
[[nodiscard]] f64 exp(f64 x);
[[nodiscard]] f64 log(f64 x);
[[nodiscard]] f64 log10(f64 x);
[[nodiscard]] f64 cbrt(f64 x);

// accurate up to |x| = 2^20
[[nodiscard]] f64 sin(f64 x);
[[nodiscard]] f64 cos(f64 x);
[[nodiscard]] f64 acos(f64 x);
[[nodiscard]] f64 atan2(f64 y, f64 x);

// both at once, for less than the two calls
template <typename T>
struct SinCos {
    T sin, cos;
};
[[nodiscard]] SinCos<f64> sincos(f64 x);

[[nodiscard]] inline f32 sin(f32 x) { return (f32)sin((f64)x); }
[[nodiscard]] inline f32 cos(f32 x) { return (f32)cos((f64)x); }
[[nodiscard]] inline f32 atan2(f32 y, f32 x) { return (f32)atan2((f64)y, (f64)x); }
[[nodiscard]] inline SinCos<f32> sincos(f32 x) {
    const SinCos<f64> result = sincos((f64)x);
    return {.sin = (f32)result.sin, .cos = (f32)result.cos};
}

// exact at t = 0 and t = 1, never past b for t in between
template <typename T>
[[nodiscard]] constexpr T lerp(T a, T b, T t) {
    if((a <= 0 && b >= 0) || (a >= 0 && b <= 0)) return t * b + (1 - t) * a;
    if(t == 1) return b;
    const T x = a + t * (b - a);
    return (t > 1) == (b > a) ? (b < x ? x : b) : (b > x ? x : b);
}

}  // namespace Mc
