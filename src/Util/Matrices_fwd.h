// Copyright (c) 2026, WH, All rights reserved.
// matrix forward defs
#ifndef UTIL_MATRICES_FWD_H
#define UTIL_MATRICES_FWD_H

// N x N floats, defined for N = 2, 3, 4 in Matrices.h
template <int N>
struct Matrix;

using Matrix2 = Matrix<2>;
using Matrix3 = Matrix<3>;
using Matrix4 = Matrix<4>;

#endif
