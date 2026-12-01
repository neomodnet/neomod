// Copyright (c) 2025, WH, All rights reserved.
#ifndef UTIL_VECTORS_H
#define UTIL_VECTORS_H

#include "Vectors_fwd.h"

#include <cassert>
#include <cmath>
#include <type_traits>

#ifndef BUILD_TOOLS_ONLY  // avoid an unnecessary dependency on fmt when building tools only
#include "fmt/format.h"
#endif

namespace vec {

// setLength() leaves vectors no longer than this as they are
template <typename T>
inline constexpr T NORMALIZE_EPSILON = std::is_same_v<T, f64> ? 0.000001f / 10e6 : 0.000001f;

template <typename T>
struct tvec<2, T> {
    using value_type = T;

    T x, y;

    tvec() = default;
    constexpr explicit tvec(T s) : x(s), y(s) {}
    constexpr tvec(T x, T y) : x(x), y(y) {}
    template <typename X, typename Y>
    constexpr tvec(X x, Y y) : x(static_cast<T>(x)), y(static_cast<T>(y)) {}
    template <typename U>
    constexpr tvec(const tvec<2, U> &v) : x(static_cast<T>(v.x)), y(static_cast<T>(v.y)) {}
    template <int M, typename U>
        requires(M > 2)
    constexpr explicit tvec(const tvec<M, U> &v) : x(static_cast<T>(v.x)), y(static_cast<T>(v.y)) {}

    constexpr T &operator[](int i) {
        assert(i >= 0 && i < 2);
        return i == 0 ? x : y;
    }
    constexpr const T &operator[](int i) const {
        assert(i >= 0 && i < 2);
        return i == 0 ? x : y;
    }

    constexpr bool operator==(const tvec &) const = default;

    tvec &normalize() { return *this *= T(1) / std::sqrt(dot(*this, *this)); }
    tvec &setLength(T length) {
        return std::sqrt(dot(*this, *this)) > NORMALIZE_EPSILON<T> ? normalize() *= length : *this;
    }
};

template <typename T>
struct tvec<3, T> {
    using value_type = T;

    T x, y, z;

    tvec() = default;
    constexpr explicit tvec(T s) : x(s), y(s), z(s) {}
    constexpr tvec(T x, T y, T z) : x(x), y(y), z(z) {}
    template <typename X, typename Y, typename Z>
    constexpr tvec(X x, Y y, Z z) : x(static_cast<T>(x)), y(static_cast<T>(y)), z(static_cast<T>(z)) {}
    template <typename U, typename Z>
    constexpr tvec(const tvec<2, U> &xy, Z z)
        : x(static_cast<T>(xy.x)), y(static_cast<T>(xy.y)), z(static_cast<T>(z)) {}
    template <typename U>
    constexpr tvec(const tvec<3, U> &v) : x(static_cast<T>(v.x)), y(static_cast<T>(v.y)), z(static_cast<T>(v.z)) {}
    template <typename U>
    constexpr explicit tvec(const tvec<4, U> &v)
        : x(static_cast<T>(v.x)), y(static_cast<T>(v.y)), z(static_cast<T>(v.z)) {}

    constexpr T &operator[](int i) {
        assert(i >= 0 && i < 3);
        return i == 0 ? x : i == 1 ? y : z;
    }
    constexpr const T &operator[](int i) const {
        assert(i >= 0 && i < 3);
        return i == 0 ? x : i == 1 ? y : z;
    }

    constexpr bool operator==(const tvec &) const = default;

    tvec &normalize() { return *this *= T(1) / std::sqrt(dot(*this, *this)); }
    tvec &setLength(T length) {
        return std::sqrt(dot(*this, *this)) > NORMALIZE_EPSILON<T> ? normalize() *= length : *this;
    }
};

template <typename T>
struct tvec<4, T> {
    using value_type = T;

    T x, y, z, w;

    tvec() = default;
    constexpr explicit tvec(T s) : x(s), y(s), z(s), w(s) {}
    constexpr tvec(T x, T y, T z, T w) : x(x), y(y), z(z), w(w) {}
    template <typename X, typename Y, typename Z, typename W>
    constexpr tvec(X x, Y y, Z z, W w)
        : x(static_cast<T>(x)), y(static_cast<T>(y)), z(static_cast<T>(z)), w(static_cast<T>(w)) {}
    template <typename U, typename Z, typename W>
    constexpr tvec(const tvec<2, U> &xy, Z z, W w)
        : x(static_cast<T>(xy.x)), y(static_cast<T>(xy.y)), z(static_cast<T>(z)), w(static_cast<T>(w)) {}
    template <typename U, typename W>
    constexpr tvec(const tvec<3, U> &xyz, W w)
        : x(static_cast<T>(xyz.x)), y(static_cast<T>(xyz.y)), z(static_cast<T>(xyz.z)), w(static_cast<T>(w)) {}
    template <typename U>
    constexpr tvec(const tvec<4, U> &v)
        : x(static_cast<T>(v.x)), y(static_cast<T>(v.y)), z(static_cast<T>(v.z)), w(static_cast<T>(v.w)) {}

    constexpr T &operator[](int i) {
        assert(i >= 0 && i < 4);
        return i == 0 ? x : i == 1 ? y : i == 2 ? z : w;
    }
    constexpr const T &operator[](int i) const {
        assert(i >= 0 && i < 4);
        return i == 0 ? x : i == 1 ? y : i == 2 ? z : w;
    }

    constexpr bool operator==(const tvec &) const = default;

    tvec &normalize() { return *this *= T(1) / std::sqrt(dot(*this, *this)); }
    tvec &setLength(T length) {
        return std::sqrt(dot(*this, *this)) > NORMALIZE_EPSILON<T> ? normalize() *= length : *this;
    }
};

namespace detail {
// f applied per component; the result holds what f returns
template <int N, typename T, typename F>
constexpr auto map(const tvec<N, T> &a, F f) {
    using R = decltype(f(a.x));
    if constexpr(N == 2)
        return tvec<2, R>{f(a.x), f(a.y)};
    else if constexpr(N == 3)
        return tvec<3, R>{f(a.x), f(a.y), f(a.z)};
    else
        return tvec<4, R>{f(a.x), f(a.y), f(a.z), f(a.w)};
}

template <int N, typename T, typename F>
constexpr auto map(const tvec<N, T> &a, const tvec<N, T> &b, F f) {
    using R = decltype(f(a.x, b.x));
    if constexpr(N == 2)
        return tvec<2, R>{f(a.x, b.x), f(a.y, b.y)};
    else if constexpr(N == 3)
        return tvec<3, R>{f(a.x, b.x), f(a.y, b.y), f(a.z, b.z)};
    else
        return tvec<4, R>{f(a.x, b.x), f(a.y, b.y), f(a.z, b.z), f(a.w, b.w)};
}
}  // namespace detail

// component-wise; both operands share T, except the scalar of a compound assignment, which converts
#define VEC_ARITHMETIC_OPERATOR(op, assign_op)                                           \
    template <int N, typename T>                                                         \
    constexpr tvec<N, T> &operator assign_op(tvec<N, T> &a, const tvec<N, T> &b) {       \
        return a = detail::map(a, b, [](T l, T r) { return static_cast<T>(l op r); });   \
    }                                                                                    \
    template <int N, typename T>                                                         \
    constexpr tvec<N, T> &operator assign_op(tvec<N, T> &a, std::type_identity_t<T> s) { \
        return a = detail::map(a, [s](T l) { return static_cast<T>(l op s); });          \
    }                                                                                    \
    template <int N, typename T>                                                         \
    constexpr tvec<N, T> operator op(const tvec<N, T> &a, const tvec<N, T> &b) {         \
        return detail::map(a, b, [](T l, T r) { return static_cast<T>(l op r); });       \
    }                                                                                    \
    template <int N, typename T>                                                         \
    constexpr tvec<N, T> operator op(const tvec<N, T> &a, T s) {                         \
        return detail::map(a, [s](T l) { return static_cast<T>(l op s); });              \
    }                                                                                    \
    template <int N, typename T>                                                         \
    constexpr tvec<N, T> operator op(T s, const tvec<N, T> &b) {                         \
        return detail::map(b, [s](T r) { return static_cast<T>(s op r); });              \
    }

VEC_ARITHMETIC_OPERATOR(+, +=)
VEC_ARITHMETIC_OPERATOR(-, -=)
VEC_ARITHMETIC_OPERATOR(*, *=)
VEC_ARITHMETIC_OPERATOR(/, /=)
#undef VEC_ARITHMETIC_OPERATOR

template <int N, typename T>
constexpr tvec<N, T> operator-(const tvec<N, T> &v) {
    return detail::map(v, [](T c) { return static_cast<T>(-c); });
}

// geometric
template <int N, typename T>
constexpr T dot(const tvec<N, T> &a, const tvec<N, T> &b) {
    const tvec<N, T> p = a * b;
    if constexpr(N == 2)
        return p.x + p.y;
    else if constexpr(N == 3)
        return p.x + p.y + p.z;
    else
        return (p.x + p.y) + (p.z + p.w);
}

template <int N, typename T>
T length(const tvec<N, T> &v) {
    return std::sqrt(dot(v, v));
}

template <int N, typename T>
T distance(const tvec<N, T> &a, const tvec<N, T> &b) {
    return length(b - a);
}

template <int N, typename T>
tvec<N, T> normalize(tvec<N, T> v) {
    return v.normalize();
}

template <typename T>
constexpr tvec<3, T> cross(const tvec<3, T> &a, const tvec<3, T> &b) {
    return {a.y * b.z - b.y * a.z, a.z * b.x - b.z * a.x, a.x * b.y - b.x * a.y};
}

// common
template <int N, typename T>
constexpr tvec<N, T> min(const tvec<N, T> &a, const tvec<N, T> &b) {
    return detail::map(a, b, [](T l, T r) { return r < l ? r : l; });
}

template <int N, typename T>
constexpr tvec<N, T> max(const tvec<N, T> &a, const tvec<N, T> &b) {
    return detail::map(a, b, [](T l, T r) { return l < r ? r : l; });
}

template <int N, typename T>
constexpr tvec<N, T> clamp(const tvec<N, T> &v, const tvec<N, T> &lo, const tvec<N, T> &hi) {
    return min(max(v, lo), hi);
}

template <int N, typename T>
tvec<N, T> abs(const tvec<N, T> &v) {
    return detail::map(v, [](T c) { return static_cast<T>(std::abs(c)); });
}

template <int N, typename T>
tvec<N, T> round(const tvec<N, T> &v) {
    return detail::map(v, [](T c) { return static_cast<T>(std::round(c)); });
}

template <int N, typename T>
tvec<N, T> floor(const tvec<N, T> &v) {
    return detail::map(v, [](T c) { return static_cast<T>(std::floor(c)); });
}

template <int N, typename T>
tvec<N, T> ceil(const tvec<N, T> &v) {
    return detail::map(v, [](T c) { return static_cast<T>(std::ceil(c)); });
}

template <typename T>
    requires(std::is_floating_point_v<T>)
constexpr T radians(T degrees) {
    return degrees * static_cast<T>(0.01745329251994329576923690768489);
}

template <typename T>
    requires(std::is_floating_point_v<T>)
constexpr T degrees(T radians) {
    return radians * static_cast<T>(57.295779513082320876798154814105);
}

// relational
template <int N, typename T>
constexpr tvec<N, bool> lessThan(const tvec<N, T> &a, const tvec<N, T> &b) {
    return detail::map(a, b, [](T l, T r) { return l < r; });
}

template <int N, typename T>
constexpr tvec<N, bool> lessThanEqual(const tvec<N, T> &a, const tvec<N, T> &b) {
    return detail::map(a, b, [](T l, T r) { return l <= r; });
}

template <int N, typename T>
constexpr tvec<N, bool> greaterThan(const tvec<N, T> &a, const tvec<N, T> &b) {
    return detail::map(a, b, [](T l, T r) { return l > r; });
}

template <int N, typename T>
constexpr tvec<N, bool> greaterThanEqual(const tvec<N, T> &a, const tvec<N, T> &b) {
    return detail::map(a, b, [](T l, T r) { return l >= r; });
}

template <int N>
constexpr bool all(const tvec<N, bool> &v) {
    if constexpr(N == 2)
        return v.x && v.y;
    else if constexpr(N == 3)
        return v.x && v.y && v.z;
    else
        return v.x && v.y && v.z && v.w;
}

template <int N>
constexpr bool any(const tvec<N, bool> &v) {
    if constexpr(N == 2)
        return v.x || v.y;
    else if constexpr(N == 3)
        return v.x || v.y || v.z;
    else
        return v.x || v.y || v.z || v.w;
}

}  // namespace vec

#ifndef BUILD_TOOLS_ONLY
template <int N, typename T>
struct fmt::formatter<vec::tvec<N, T>> {
    template <typename ParseContext>
    constexpr auto parse(ParseContext &ctx) const {
        return ctx.begin();
    }

    template <typename FormatContext>
    auto format(const vec::tvec<N, T> &v, FormatContext &ctx) const {
        if constexpr(std::is_floating_point_v<T>) {
            if constexpr(N == 2)
                return fmt::format_to(ctx.out(), "({:.2f}, {:.2f})", v.x, v.y);
            else if constexpr(N == 3)
                return fmt::format_to(ctx.out(), "({:.2f}, {:.2f}, {:.2f})", v.x, v.y, v.z);
            else
                return fmt::format_to(ctx.out(), "({:.2f}, {:.2f}, {:.2f}, {:.2f})", v.x, v.y, v.z, v.w);
        } else {
            if constexpr(N == 2)
                return fmt::format_to(ctx.out(), "({}, {})", v.x, v.y);
            else if constexpr(N == 3)
                return fmt::format_to(ctx.out(), "({}, {}, {})", v.x, v.y, v.z);
            else
                return fmt::format_to(ctx.out(), "({}, {}, {}, {})", v.x, v.y, v.z, v.w);
        }
    }
};
#endif

#endif
