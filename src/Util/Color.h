#pragma once
// Copyright (c) 2025, WH, All rights reserved.
#ifndef MCENGINE_COLOR_H
#define MCENGINE_COLOR_H

#include "noinclude.h"
#include "types.h"

#include <bit>
#include <cstdint>
#include <type_traits>

static_assert(true);  // clangd breaks otherwise... lol

using Channel = u8;
namespace Colors {

template <typename T>
[[nodiscard]] constexpr const T& clamp([[clang::lifetimebound]] const T& v, [[clang::lifetimebound]] const T& lo,
                                       [[clang::lifetimebound]] const T& hi) {
    return (v < lo) ? lo : (hi < v) ? hi : v;
}

template <typename T>
concept Numeric = std::is_arithmetic_v<T>;

// helper to detect if types are "compatible"
template <typename T, typename U>
inline constexpr bool is_compatible_v =
    std::is_same_v<T, U> ||
    // integer literals
    (std::is_integral_v<T> && std::is_integral_v<U> && (std::is_convertible_v<T, U> || std::is_convertible_v<U, T>)) ||
    // same "family" of types (all floating or all integral)
    (std::is_floating_point_v<T> && std::is_floating_point_v<U>) || (std::is_integral_v<T> && std::is_integral_v<U>);

// check if all four types are compatible with each other
template <typename A, typename R, typename G, typename B>
inline constexpr bool all_compatible_v = is_compatible_v<A, R> && is_compatible_v<A, G> && is_compatible_v<A, B> &&
                                         is_compatible_v<R, G> && is_compatible_v<R, B> && is_compatible_v<G, B>;

// argb channels: all compatible, or a floating point alpha with integral rgb (argb(0.5f, 255, 0, 0))
template <typename A, typename R, typename G, typename B>
inline constexpr bool argb_compatible_v =
    all_compatible_v<A, R, G, B> || (std::is_floating_point_v<A> && all_compatible_v<R, G, B, R>);

forceinline constexpr Channel to_byte(Numeric auto value) {
    if constexpr(std::is_floating_point_v<decltype(value)>)
        return static_cast<Channel>(clamp<decltype(value)>(value, 0, 1) * 255);
    else
        return static_cast<Channel>(clamp<std::common_type_t<decltype(value), int>>(value, 0, 255));
}
}  // namespace Colors

// the channels are bytes in r, g, b, a order in memory, like RGBA8 pixels and vertex colors
struct alignas(u32) Color {
    u8 r, g, b, a;

    // not an aggregate on purpose: Color(0xff112233) would compile and only set r
    constexpr Color() = default;

    friend constexpr bool operator==(Color x, Color y) { return std::bit_cast<u32>(x) == std::bit_cast<u32>(y); }

    // float accessors (normalized to 0.0-1.0)
    template <typename T = float>
    [[nodiscard]] constexpr T Rf() const {
        return static_cast<T>(static_cast<float>(this->r) / 255.0f);
    }
    template <typename T = float>
    [[nodiscard]] constexpr T Gf() const {
        return static_cast<T>(static_cast<float>(this->g) / 255.0f);
    }
    template <typename T = float>
    [[nodiscard]] constexpr T Bf() const {
        return static_cast<T>(static_cast<float>(this->b) / 255.0f);
    }
    template <typename T = float>
    [[nodiscard]] constexpr T Af() const {
        return static_cast<T>(static_cast<float>(this->a) / 255.0f);
    }

    constexpr Color& setR(Colors::Numeric auto r) {
        this->r = Colors::to_byte(r);
        return *this;
    }
    constexpr Color& setG(Colors::Numeric auto g) {
        this->g = Colors::to_byte(g);
        return *this;
    }
    constexpr Color& setB(Colors::Numeric auto b) {
        this->b = Colors::to_byte(b);
        return *this;
    }
    constexpr Color& setA(Colors::Numeric auto a) {
        // written as a whole word: a byte store stalls the next read of the whole color
        constexpr int shift = std::endian::native == std::endian::little ? 24 : 0;
        return *this = std::bit_cast<Color>((std::bit_cast<u32>(*this) & ~(0xffu << shift)) |
                                            (static_cast<u32>(Colors::to_byte(a)) << shift));
    }
};
static_assert(sizeof(Color) == 4 && std::is_trivially_copyable_v<Color> && !std::is_aggregate_v<Color>);

namespace Colors {
void hex_color_is_not_0xRRGGBB();  // never defined, calling it ends constant evaluation

// an opaque 0xRRGGBB constant, alpha is always a separate argument
struct Hex {
    consteval Hex(u32 value) : value(value) {
        if(value > 0xffffff) hex_color_is_not_0xRRGGBB();
    }
    u32 value;
};
}  // namespace Colors

// the names give the order of the parameters. channels are 0-255 integers or 0.0-1.0 floats, alpha may be either
template <typename R, typename G, typename B, typename A>
constexpr Color rgba(R r, G g, B b, A a)
    requires Colors::Numeric<A> && Colors::Numeric<R> && Colors::Numeric<G> && Colors::Numeric<B> &&
             Colors::argb_compatible_v<A, R, G, B>
{
    Color color;  // NOLINT
    color.r = Colors::to_byte(r);
    color.g = Colors::to_byte(g);
    color.b = Colors::to_byte(b);
    color.a = Colors::to_byte(a);
    return color;
}

template <typename A, typename R, typename G, typename B>
constexpr Color argb(A a, R r, G g, B b) {
    return rgba(r, g, b, a);
}

template <typename R, typename G, typename B>
constexpr Color rgb(R r, G g, B b)
    requires Colors::Numeric<R> && Colors::Numeric<G> && Colors::Numeric<B> && Colors::all_compatible_v<R, G, B, R>
{
    return rgba(Colors::to_byte(r), Colors::to_byte(g), Colors::to_byte(b), Channel{255});
}

// rgb(0x0c7c99), rgba(0x0c7c99, 0.5f)
constexpr Color rgba(Colors::Hex hex, Colors::Numeric auto a) {
    return rgba(static_cast<u8>(hex.value >> 16), static_cast<u8>(hex.value >> 8), static_cast<u8>(hex.value), a);
}
constexpr Color rgb(Colors::Hex hex) { return rgba(hex, Channel{255}); }

namespace Colors {
constexpr Color scale(Color color, float factor) {
    return argb(color.Af(), color.Rf() * factor, color.Gf() * factor, color.Bf() * factor);
}

constexpr Color invert(Color color) { return argb(color.a, 255 - color.r, 255 - color.g, 255 - color.b); }

constexpr Color multiply(Color color1, Color color2) {
    return rgb(color1.Rf() * color2.Rf(), color1.Gf() * color2.Gf(), color1.Bf() * color2.Bf());
}

constexpr Color add(Color color1, Color color2) {
    return rgb(clamp(color1.Rf() + color2.Rf(), 0.0f, 1.0f), clamp(color1.Gf() + color2.Gf(), 0.0f, 1.0f),
               clamp(color1.Bf() + color2.Bf(), 0.0f, 1.0f));
}

constexpr Color subtract(Color color1, Color color2) {
    return rgb(clamp(color1.Rf() - color2.Rf(), 0.0f, 1.0f), clamp(color1.Gf() - color2.Gf(), 0.0f, 1.0f),
               clamp(color1.Bf() - color2.Bf(), 0.0f, 1.0f));
}

inline constexpr Color BLACK{rgb(0x000000)};
inline constexpr Color RED{rgb(0xff0000)};
inline constexpr Color GREEN{rgb(0x00ff00)};
inline constexpr Color BLUE{rgb(0x0000ff)};
inline constexpr Color WHITE{rgb(0xffffff)};

}  // namespace Colors

#endif /* MCENGINE_COLOR_H */
