///////////////////////////////////////////////////////////////////////////////
// Matrices.h
// ==========
// NxN Matrix Math classes
//
// API compatible with the original McEngine Matrices.h (by Song Ho Ahn)
// (some of the Matrix4 operations are copied to maintain the original semantics)
//
// The elements of the matrix are stored as column major order.
// | 0 2 |    | 0 3 6 |    |  0  4  8 12 |
// | 1 3 |    | 1 4 7 |    |  1  5  9 13 |
//            | 2 5 8 |    |  2  6 10 14 |
//                         |  3  7 11 15 |
///////////////////////////////////////////////////////////////////////////////

#pragma once
#ifndef MATH_MATRICES_H
#define MATH_MATRICES_H

#include "Matrices_fwd.h"
#include "Vectors.h"

#include <cmath>

inline constexpr float MATRIX_FLOAT_EPSILON = 0.00001f;

template <int N>
struct Matrix {
    using col_type = vec::tvec<N, float>;

    float m[N * N];

    constexpr Matrix() : Matrix(1.0f) {}  // identity matrix
    constexpr explicit Matrix(float diagonal) : m{} {
        for(int i = 0; i < N; i++) m[i * (N + 1)] = diagonal;
    }
    constexpr explicit Matrix(const float *src) : m{} { set(src); }
    template <typename... F>
        requires(sizeof...(F) == N * N)
    constexpr Matrix(F... values) : m{static_cast<float>(values)...} {}  // column-major order

    constexpr void set(const float *src) {
        for(int i = 0; i < N * N; i++) m[i] = src[i];
    }

    constexpr void setRow(int index, const col_type &v) {
        for(int col = 0; col < N; col++) m[col * N + index] = v[col];
    }

    constexpr void setColumn(int index, const col_type &v) {
        for(int row = 0; row < N; row++) m[index * N + row] = v[row];
    }

    [[nodiscard]] constexpr col_type getColumn(int index) const {
        const int i = index * N;
        if constexpr(N == 2)
            return {m[i], m[i + 1]};
        else if constexpr(N == 3)
            return {m[i], m[i + 1], m[i + 2]};
        else
            return {m[i], m[i + 1], m[i + 2], m[i + 3]};
    }

    [[nodiscard]] const float *get() const { return m; }

    [[nodiscard]] constexpr float getDeterminant() const {
        const Matrix adj = adjugate();
        float det = 0.0f;
        for(int col = 0; col < N; col++) det += m[col] * adj.m[col * N];
        return det;
    }

    constexpr Matrix &identity() { return *this = Matrix(); }

    constexpr Matrix &transpose() {
        for(int col = 0; col < N; col++) {
            for(int row = col + 1; row < N; row++) {
                const float tmp = m[col * N + row];
                m[col * N + row] = m[row * N + col];
                m[row * N + col] = tmp;
            }
        }
        return *this;
    }

    // becomes the identity if the matrix isn't invertible
    Matrix &invert() {
        const float det = getDeterminant();
        if(std::fabs(det) <= MATRIX_FLOAT_EPSILON) return identity();
        *this = adjugate();
        for(float &v : m) v /= det;
        return *this;
    }

    // transform matrix operations
    Matrix &translate(float x, float y, float z)
        requires(N == 4)
    {
        m[0] += m[3] * x;
        m[4] += m[7] * x;
        m[8] += m[11] * x;
        m[12] += m[15] * x;
        m[1] += m[3] * y;
        m[5] += m[7] * y;
        m[9] += m[11] * y;
        m[13] += m[15] * y;
        m[2] += m[3] * z;
        m[6] += m[7] * z;
        m[10] += m[11] * z;
        m[14] += m[15] * z;

        return *this;
    }

    Matrix &translate(const vec3 &v)
        requires(N == 4)
    {
        return translate(v.x, v.y, v.z);
    }

    Matrix &rotate(float angle, const vec3 &axis)
        requires(N == 4)
    {
        return rotate(angle, axis.x, axis.y, axis.z);
    }

    Matrix &rotate(float angle, float x, float y, float z)
        requires(N == 4)
    {
        float c = std::cos(vec::radians(angle));  // cosine
        float s = std::sin(vec::radians(angle));  // sine
        float c1 = 1.0f - c;                      // 1 - c

        float m0 = m[0], m4 = m[4], m8 = m[8], m12 = m[12], m1 = m[1], m5 = m[5], m9 = m[9], m13 = m[13], m2 = m[2],
              m6 = m[6], m10 = m[10], m14 = m[14];

        // build rotation matrix components
        float r0 = x * x * c1 + c;
        float r1 = x * y * c1 + z * s;
        float r2 = x * z * c1 - y * s;
        float r4 = x * y * c1 - z * s;
        float r5 = y * y * c1 + c;
        float r6 = y * z * c1 + x * s;
        float r8 = x * z * c1 + y * s;
        float r9 = y * z * c1 - x * s;
        float r10 = z * z * c1 + c;

        // multiply rotation matrix
        m[0] = r0 * m0 + r4 * m1 + r8 * m2;
        m[1] = r1 * m0 + r5 * m1 + r9 * m2;
        m[2] = r2 * m0 + r6 * m1 + r10 * m2;
        m[4] = r0 * m4 + r4 * m5 + r8 * m6;
        m[5] = r1 * m4 + r5 * m5 + r9 * m6;
        m[6] = r2 * m4 + r6 * m5 + r10 * m6;
        m[8] = r0 * m8 + r4 * m9 + r8 * m10;
        m[9] = r1 * m8 + r5 * m9 + r9 * m10;
        m[10] = r2 * m8 + r6 * m9 + r10 * m10;
        m[12] = r0 * m12 + r4 * m13 + r8 * m14;
        m[13] = r1 * m12 + r5 * m13 + r9 * m14;
        m[14] = r2 * m12 + r6 * m13 + r10 * m14;

        return *this;
    }

    Matrix &rotateX(float angle)
        requires(N == 4)
    {
        float c = std::cos(vec::radians(angle));
        float s = std::sin(vec::radians(angle));

        float m1 = m[1], m2 = m[2], m5 = m[5], m6 = m[6], m9 = m[9], m10 = m[10], m13 = m[13], m14 = m[14];

        m[1] = m1 * c + m2 * -s;
        m[2] = m1 * s + m2 * c;
        m[5] = m5 * c + m6 * -s;
        m[6] = m5 * s + m6 * c;
        m[9] = m9 * c + m10 * -s;
        m[10] = m9 * s + m10 * c;
        m[13] = m13 * c + m14 * -s;
        m[14] = m13 * s + m14 * c;

        return *this;
    }

    Matrix &rotateY(float angle)
        requires(N == 4)
    {
        float c = std::cos(vec::radians(angle));
        float s = std::sin(vec::radians(angle));

        float m0 = m[0], m2 = m[2], m4 = m[4], m6 = m[6], m8 = m[8], m10 = m[10], m12 = m[12], m14 = m[14];

        m[0] = m0 * c + m2 * s;
        m[2] = m0 * -s + m2 * c;
        m[4] = m4 * c + m6 * s;
        m[6] = m4 * -s + m6 * c;
        m[8] = m8 * c + m10 * s;
        m[10] = m8 * -s + m10 * c;
        m[12] = m12 * c + m14 * s;
        m[14] = m12 * -s + m14 * c;

        return *this;
    }

    Matrix &rotateZ(float angle)
        requires(N == 4)
    {
        float c = std::cos(vec::radians(angle));
        float s = std::sin(vec::radians(angle));

        float m0 = m[0], m1 = m[1], m4 = m[4], m5 = m[5], m8 = m[8], m9 = m[9], m12 = m[12], m13 = m[13];

        m[0] = m0 * c + m1 * -s;
        m[1] = m0 * s + m1 * c;
        m[4] = m4 * c + m5 * -s;
        m[5] = m4 * s + m5 * c;
        m[8] = m8 * c + m9 * -s;
        m[9] = m8 * s + m9 * c;
        m[12] = m12 * c + m13 * -s;
        m[13] = m12 * s + m13 * c;

        return *this;
    }

    Matrix &scale(float s)
        requires(N == 4)
    {
        return scale(s, s, s);
    }

    Matrix &scale(float sx, float sy, float sz)
        requires(N == 4)
    {
        m[0] *= sx;
        m[4] *= sx;
        m[8] *= sx;
        m[12] *= sx;
        m[1] *= sy;
        m[5] *= sy;
        m[9] *= sy;
        m[13] *= sy;
        m[2] *= sz;
        m[6] *= sz;
        m[10] *= sz;
        m[14] *= sz;

        return *this;
    }

    constexpr float operator[](int index) const { return m[index]; }
    constexpr float &operator[](int index) { return m[index]; }

    constexpr bool operator==(const Matrix &) const = default;

   private:
    // the transposed cofactors; indexes m as if row-major, which is fine since adj(transpose(A)) = transpose(adj(A))
    [[nodiscard]] constexpr Matrix adjugate() const {
        const float *a = m;
        if constexpr(N == 2) {
            return {a[3], -a[1], -a[2], a[0]};
        } else if constexpr(N == 3) {
            return {a[4] * a[8] - a[5] * a[7], a[2] * a[7] - a[1] * a[8], a[1] * a[5] - a[2] * a[4],
                    a[5] * a[6] - a[3] * a[8], a[0] * a[8] - a[2] * a[6], a[2] * a[3] - a[0] * a[5],
                    a[3] * a[7] - a[4] * a[6], a[1] * a[6] - a[0] * a[7], a[0] * a[4] - a[1] * a[3]};
        } else {
            // 2x2 minors of the top and bottom row pairs (Laplace expansion)
            const float s0 = a[0] * a[5] - a[4] * a[1];
            const float s1 = a[0] * a[6] - a[4] * a[2];
            const float s2 = a[0] * a[7] - a[4] * a[3];
            const float s3 = a[1] * a[6] - a[5] * a[2];
            const float s4 = a[1] * a[7] - a[5] * a[3];
            const float s5 = a[2] * a[7] - a[6] * a[3];
            const float c0 = a[8] * a[13] - a[12] * a[9];
            const float c1 = a[8] * a[14] - a[12] * a[10];
            const float c2 = a[8] * a[15] - a[12] * a[11];
            const float c3 = a[9] * a[14] - a[13] * a[10];
            const float c4 = a[9] * a[15] - a[13] * a[11];
            const float c5 = a[10] * a[15] - a[14] * a[11];
            return {a[5] * c5 - a[6] * c4 + a[7] * c3,     -a[1] * c5 + a[2] * c4 - a[3] * c3,
                    a[13] * s5 - a[14] * s4 + a[15] * s3,  -a[9] * s5 + a[10] * s4 - a[11] * s3,
                    -a[4] * c5 + a[6] * c2 - a[7] * c1,    a[0] * c5 - a[2] * c2 + a[3] * c1,
                    -a[12] * s5 + a[14] * s2 - a[15] * s1, a[8] * s5 - a[10] * s2 + a[11] * s1,
                    a[4] * c4 - a[5] * c2 + a[7] * c0,     -a[0] * c4 + a[1] * c2 - a[3] * c0,
                    a[12] * s4 - a[13] * s2 + a[15] * s0,  -a[8] * s4 + a[9] * s2 - a[11] * s0,
                    -a[4] * c3 + a[5] * c1 - a[6] * c0,    a[0] * c3 - a[1] * c1 + a[2] * c0,
                    -a[12] * s3 + a[13] * s1 - a[14] * s0, a[8] * s3 - a[9] * s1 + a[10] * s0};
        }
    }
};

template <int N>
constexpr Matrix<N> &operator+=(Matrix<N> &a, const Matrix<N> &b) {
    for(int i = 0; i < N * N; i++) a.m[i] += b.m[i];
    return a;
}

template <int N>
constexpr Matrix<N> &operator-=(Matrix<N> &a, const Matrix<N> &b) {
    for(int i = 0; i < N * N; i++) a.m[i] -= b.m[i];
    return a;
}

template <int N>
constexpr Matrix<N> operator+(Matrix<N> a, const Matrix<N> &b) {
    return a += b;
}

template <int N>
constexpr Matrix<N> operator-(Matrix<N> a, const Matrix<N> &b) {
    return a -= b;
}

template <int N>
constexpr Matrix<N> operator-(Matrix<N> a) {
    for(float &v : a.m) v = -v;
    return a;
}

template <int N>
constexpr Matrix<N> operator*(float s, Matrix<N> a) {
    for(float &v : a.m) v *= s;
    return a;
}

// column vector
template <int N>
constexpr vec::tvec<N, float> operator*(const Matrix<N> &a, const vec::tvec<N, float> &v) {
    vec::tvec<N, float> r = a.getColumn(0) * v.x + a.getColumn(1) * v.y;
    if constexpr(N == 3) r += a.getColumn(2) * v.z;
    if constexpr(N == 4) r += a.getColumn(2) * v.z + a.getColumn(3) * v.w;
    return r;
}

// row vector
template <int N>
constexpr vec::tvec<N, float> operator*(const vec::tvec<N, float> &v, const Matrix<N> &a) {
    const auto dot = [&](int col) { return vec::dot(a.getColumn(col), v); };
    if constexpr(N == 2)
        return {dot(0), dot(1)};
    else if constexpr(N == 3)
        return {dot(0), dot(1), dot(2)};
    else
        return {dot(0), dot(1), dot(2), dot(3)};
}

template <int N>
constexpr Matrix<N> operator*(const Matrix<N> &a, const Matrix<N> &b) {
    Matrix<N> r;
    for(int col = 0; col < N; col++) {
        vec::tvec<N, float> sum = a.getColumn(0) * b.m[col * N];
        for(int k = 1; k < N; k++) sum += a.getColumn(k) * b.m[col * N + k];
        r.setColumn(col, sum);
    }
    return r;
}

template <int N>
constexpr Matrix<N> &operator*=(Matrix<N> &a, const Matrix<N> &b) {
    return a = a * b;
}

// vec3 as a point (w = 1)
constexpr vec3 operator*(const Matrix4 &a, const vec3 &v) { return vec3(a * vec4(v, 1.0f)); }
constexpr vec3 operator*(const vec3 &v, const Matrix4 &a) { return vec3(vec4(v, 1.0f) * a); }

#ifndef BUILD_TOOLS_ONLY
namespace fmt {
template <>
struct formatter<Matrix2> {
    constexpr auto parse(format_parse_context &ctx) const { return ctx.begin(); }
    format_context::iterator format(const Matrix2 &m, format_context &ctx) const;
};

template <>
struct formatter<Matrix3> {
    constexpr auto parse(format_parse_context &ctx) const { return ctx.begin(); }
    format_context::iterator format(const Matrix3 &m, format_context &ctx) const;
};

template <>
struct formatter<Matrix4> {
    constexpr auto parse(format_parse_context &ctx) const { return ctx.begin(); }
    format_context::iterator format(const Matrix4 &m, format_context &ctx) const;
};
}  // namespace fmt
#endif

#endif
