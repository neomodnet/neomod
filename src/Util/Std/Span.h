// Copyright (c) 2026, WH, All rights reserved.
// std::span (without the fixed-size kind), but cheap to compile
#pragma once

#include "StdAssert.h"

#include <cstddef>
#include <iterator>
#include <type_traits>
#include <utility>

namespace Mc {

namespace detail {
template <typename R>
using data_element_t = std::remove_pointer_t<decltype(std::data(std::declval<R &>()))>;

// contiguous elements of type T (which may add a const). temporaries only for a const T
template <typename R, typename T>
concept span_source = requires(R &r) {
    std::data(r);
    std::size(r);
} && std::is_convertible_v<data_element_t<R> (*)[], T (*)[]> && (std::is_lvalue_reference_v<R> || std::is_const_v<T>);
}  // namespace detail

template <typename T>
class span {
   public:
    using element_type = T;
    using value_type = std::remove_cv_t<T>;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using pointer = T *;
    using const_pointer = const T *;
    using reference = T &;
    using const_reference = const T &;
    using iterator = T *;
    using const_iterator = const T *;
    using reverse_iterator = std::reverse_iterator<iterator>;

    constexpr span() noexcept = default;
    constexpr span(T *ptr, size_type count) noexcept : ptr(ptr), count(count) {}
    template <typename U>
        requires(std::is_convertible_v<U (*)[], T (*)[]>)
    constexpr span(T *first, U *last) noexcept : ptr(first), count(static_cast<size_type>(last - first)) {}
    template <typename R>
        requires(!std::is_same_v<std::remove_cvref_t<R>, span> && detail::span_source<R, T>)
    constexpr span(R &&r) noexcept : ptr(std::data(r)), count(std::size(r)) {}

    [[nodiscard]] constexpr T *data() const noexcept { return this->ptr; }
    [[nodiscard]] constexpr size_type size() const noexcept { return this->count; }
    [[nodiscard]] constexpr size_type size_bytes() const noexcept { return this->count * sizeof(T); }
    [[nodiscard]] constexpr bool empty() const noexcept { return this->count == 0; }

    [[nodiscard]] constexpr iterator begin() const noexcept { return this->ptr; }
    [[nodiscard]] constexpr iterator end() const noexcept { return this->ptr + this->count; }
    [[nodiscard]] constexpr reverse_iterator rbegin() const noexcept { return reverse_iterator(this->end()); }
    [[nodiscard]] constexpr reverse_iterator rend() const noexcept { return reverse_iterator(this->begin()); }

    [[nodiscard]] constexpr T &operator[](size_type i) const noexcept {
        MC_STD_ASSERT(i < this->count);
        return this->ptr[i];
    }
    [[nodiscard]] constexpr T &front() const noexcept {
        MC_STD_ASSERT(this->count > 0);
        return this->ptr[0];
    }
    [[nodiscard]] constexpr T &back() const noexcept {
        MC_STD_ASSERT(this->count > 0);
        return this->ptr[this->count - 1];
    }

    [[nodiscard]] constexpr span first(size_type n) const noexcept {
        MC_STD_ASSERT(n <= this->count);
        return {this->ptr, n};
    }
    [[nodiscard]] constexpr span last(size_type n) const noexcept {
        MC_STD_ASSERT(n <= this->count);
        return {this->ptr + (this->count - n), n};
    }
    // everything from offset on
    [[nodiscard]] constexpr span subspan(size_type offset) const noexcept {
        MC_STD_ASSERT(offset <= this->count);
        return {this->ptr + offset, this->count - offset};
    }
    [[nodiscard]] constexpr span subspan(size_type offset, size_type n) const noexcept {
        MC_STD_ASSERT(offset <= this->count && n <= this->count - offset);
        return {this->ptr + offset, n};
    }

   private:
    T *ptr{nullptr};
    size_type count{0};
};

template <typename T>
span(T *, std::size_t) -> span<T>;
template <typename R>
span(R &&) -> span<detail::data_element_t<R>>;

}  // namespace Mc
