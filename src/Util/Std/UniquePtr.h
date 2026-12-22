// Copyright (c) 2026, WH, All rights reserved.
// std::unique_ptr (without D::pointer), but cheap to compile
#pragma once

#include "StdAssert.h"

#include <compare>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace Mc {

template <typename T>
struct default_delete {
    constexpr default_delete() noexcept = default;
    template <typename U>
        requires(std::is_convertible_v<U *, T *>)
    constexpr default_delete(const default_delete<U> & /*other*/) noexcept {}

    constexpr void operator()(T *p) const noexcept {
        static_assert(sizeof(T) > 0, "can't delete an incomplete type");
        delete p;
    }
};

template <typename T>
struct default_delete<T[]> {
    constexpr default_delete() noexcept = default;
    template <typename U>
        requires(std::is_convertible_v<U (*)[], T (*)[]>)
    constexpr default_delete(const default_delete<U[]> & /*other*/) noexcept {}

    constexpr void operator()(T *p) const noexcept {
        static_assert(sizeof(T) > 0, "can't delete an incomplete type");
        delete[] p;
    }
};

template <typename T, typename D = default_delete<T>>
class unique_ptr {
   public:
    using element_type = std::remove_extent_t<T>;
    using pointer = element_type *;
    using deleter_type = D;

    // a deleter that is a function pointer has to be given one
    constexpr unique_ptr() noexcept
        requires(!std::is_pointer_v<D>)
    = default;
    constexpr unique_ptr(std::nullptr_t) noexcept
        requires(!std::is_pointer_v<D>)
    {}
    constexpr explicit unique_ptr(pointer ptr) noexcept
        requires(!std::is_pointer_v<D>)
        : p(ptr) {}
    constexpr unique_ptr(pointer ptr, D deleter) noexcept : p(ptr), d(std::move(deleter)) {}

    // an array of a derived type can't be used as one of its base
    template <typename U>
        requires(std::is_array_v<T> && !std::is_convertible_v<U (*)[], element_type (*)[]>)
    explicit unique_ptr(U *) = delete;

    constexpr unique_ptr(unique_ptr &&o) noexcept : p(o.release()), d(std::move(o.d)) {}
    template <typename U, typename E>
        requires(std::is_convertible_v<U *, T *> && std::is_convertible_v<E, D>)
    constexpr unique_ptr(unique_ptr<U, E> &&o) noexcept : p(o.release()), d(std::move(o.get_deleter())) {}

    constexpr ~unique_ptr() {
        if(this->p) this->d(this->p);
    }

    constexpr unique_ptr &operator=(unique_ptr &&o) noexcept {
        this->reset(o.release());
        this->d = std::move(o.d);
        return *this;
    }
    template <typename U, typename E>
        requires(std::is_convertible_v<U *, T *> && std::is_assignable_v<D &, E>)
    constexpr unique_ptr &operator=(unique_ptr<U, E> &&o) noexcept {
        this->reset(o.release());
        this->d = std::move(o.get_deleter());
        return *this;
    }
    constexpr unique_ptr &operator=(std::nullptr_t) noexcept {
        this->reset();
        return *this;
    }

    unique_ptr(const unique_ptr &) = delete;
    unique_ptr &operator=(const unique_ptr &) = delete;

    [[nodiscard]] constexpr pointer get() const noexcept { return this->p; }
    [[nodiscard]] constexpr D &get_deleter() noexcept { return this->d; }
    [[nodiscard]] constexpr const D &get_deleter() const noexcept { return this->d; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return this->p != nullptr; }

    constexpr std::add_lvalue_reference_t<element_type> operator*() const noexcept
        requires(!std::is_array_v<T>)
    {
        MC_STD_ASSERT(this->p);
        return *this->p;
    }
    constexpr pointer operator->() const noexcept
        requires(!std::is_array_v<T>)
    {
        return this->p;
    }
    constexpr std::add_lvalue_reference_t<element_type> operator[](std::size_t i) const noexcept
        requires(std::is_array_v<T>)
    {
        MC_STD_ASSERT(this->p);
        return this->p[i];
    }

    // gives up ownership without deleting
    constexpr pointer release() noexcept {
        pointer ret = this->p;
        this->p = nullptr;
        return ret;
    }

    constexpr void reset(pointer ptr = nullptr) noexcept {
        pointer old = this->p;
        this->p = ptr;
        if(old) this->d(old);
    }
    template <typename U>
        requires(std::is_array_v<T> && !std::is_convertible_v<U (*)[], element_type (*)[]>)
    void reset(U *) = delete;

    constexpr void swap(unique_ptr &o) noexcept {
        using std::swap;
        swap(this->p, o.p);
        swap(this->d, o.d);
    }

   private:
    pointer p{nullptr};
#ifdef _MSC_VER
    [[msvc::no_unique_address]]
#else
    [[no_unique_address]]
#endif
    D d{};
};

template <typename T, typename D>
constexpr void swap(unique_ptr<T, D> &a, unique_ptr<T, D> &b) noexcept {
    a.swap(b);
}

template <typename T, typename D, typename U, typename E>
[[nodiscard]] constexpr bool operator==(const unique_ptr<T, D> &a, const unique_ptr<U, E> &b) noexcept {
    return a.get() == b.get();
}
template <typename T, typename D>
[[nodiscard]] constexpr bool operator==(const unique_ptr<T, D> &a, std::nullptr_t) noexcept {
    return !a;
}
template <typename T, typename D, typename U, typename E>
[[nodiscard]] constexpr auto operator<=>(const unique_ptr<T, D> &a, const unique_ptr<U, E> &b) noexcept {
    return std::compare_three_way{}(a.get(), b.get());
}

template <typename T, typename... Args>
    requires(!std::is_array_v<T>)
[[nodiscard]] constexpr unique_ptr<T> make_unique(Args &&...args) {
    return unique_ptr<T>(new T(std::forward<Args>(args)...));
}
// n value-initialized (zeroed) elements
template <typename T>
    requires(std::is_unbounded_array_v<T>)
[[nodiscard]] constexpr unique_ptr<T> make_unique(std::size_t n) {
    return unique_ptr<T>(new std::remove_extent_t<T>[n]());
}

// without initializing anything that has no default constructor
template <typename T>
    requires(!std::is_array_v<T>)
[[nodiscard]] constexpr unique_ptr<T> make_unique_for_overwrite() {
    return unique_ptr<T>(new T);
}
template <typename T>
    requires(std::is_unbounded_array_v<T>)
[[nodiscard]] constexpr unique_ptr<T> make_unique_for_overwrite(std::size_t n) {
    return unique_ptr<T>(new std::remove_extent_t<T>[n]);
}

}  // namespace Mc
