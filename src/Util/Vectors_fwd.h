// Copyright (c) 2026, WH, All rights reserved.
// vector forward defs
#ifndef UTIL_VECTORS_FWD_H
#define UTIL_VECTORS_FWD_H

#include "types.h"

namespace vec {
// N components of type T, defined for N = 2, 3, 4 in Vectors.h
template <int N, typename T>
struct tvec;
}  // namespace vec

using bvec2 = vec::tvec<2, bool>;
using bvec3 = vec::tvec<3, bool>;
using bvec4 = vec::tvec<4, bool>;
using dvec2 = vec::tvec<2, f64>;
using dvec3 = vec::tvec<3, f64>;
using dvec4 = vec::tvec<4, f64>;
using vec2 = vec::tvec<2, f32>;
using vec3 = vec::tvec<3, f32>;
using vec4 = vec::tvec<4, f32>;
using ivec2 = vec::tvec<2, i32>;
using ivec3 = vec::tvec<3, i32>;
using ivec4 = vec::tvec<4, i32>;
using lvec2 = vec::tvec<2, i64>;
using lvec3 = vec::tvec<3, i64>;
using lvec4 = vec::tvec<4, i64>;
using u8vec4 = vec::tvec<4, u8>;
using uvec2 = vec::tvec<2, u32>;
using uvec3 = vec::tvec<3, u32>;
using uvec4 = vec::tvec<4, u32>;
using ulvec2 = vec::tvec<2, u64>;
using ulvec3 = vec::tvec<3, u64>;
using ulvec4 = vec::tvec<4, u64>;

#endif
