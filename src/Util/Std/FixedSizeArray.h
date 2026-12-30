// Copyright (c) 2025, WH, All rights reserved.
#pragma once

#include "Algorithms.h"
#include "StdAssert.h"
#include "UniquePtr.h"

#include <iterator>
#include <memory>
#include <vector>
#include <cstddef>
#include <cstring>  // memcpy

// "fixed-size std::vector", but 2*sizeof(size_t) bytes instead of 3*sizeof(size_t)
template <typename T>
struct FixedSizeArray {
    struct zero_init_t {};
    static inline constexpr zero_init_t zero_init{};

    FixedSizeArray() = default;
    ~FixedSizeArray() = default;

    explicit FixedSizeArray(size_t size) : data_(Mc::make_unique_for_overwrite<T[]>(size)), size_(size) {}
    FixedSizeArray(size_t size, zero_init_t /**/) : data_(Mc::make_unique<T[]>(size)), size_(size) {}

    FixedSizeArray(const FixedSizeArray &other) { assign(other.data(), other.size_); }

    FixedSizeArray &operator=(const FixedSizeArray &other) {
        if(this != &other) assign(other.data(), other.size_);
        return *this;
    }

    FixedSizeArray(FixedSizeArray &&other) noexcept : data_(std::move(other.data_)), size_(other.size_) {
        other.size_ = 0;
    }

    FixedSizeArray &operator=(FixedSizeArray &&other) noexcept {
        if(this != &other) {
            data_ = std::move(other.data_);
            size_ = other.size_;
            other.size_ = 0;
        }
        return *this;
    }

    // move construct/assign from a Mc::unique_ptr<T[]> + size
    explicit FixedSizeArray(Mc::unique_ptr<T[]> &&uptr, size_t size) noexcept : data_(std::move(uptr)), size_(size) {}

    // constructors/assignment operators from a std::vector
    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved)
    explicit FixedSizeArray(std::vector<T> &&vec) noexcept { assign(vec.data(), vec.size()); }

    explicit FixedSizeArray(const std::vector<T> &vec) noexcept { assign(vec.data(), vec.size()); }

    // NOLINTNEXTLINE(cppcoreguidelines-rvalue-reference-param-not-moved)
    FixedSizeArray &operator=(std::vector<T> &&vec) noexcept {
        assign(vec.data(), vec.size());
        return *this;
    }

    FixedSizeArray &operator=(const std::vector<T> &vec) noexcept {
        assign(vec.data(), vec.size());
        return *this;
    }

    [[nodiscard]] constexpr inline T *data() noexcept { return data_.get(); }
    [[nodiscard]] constexpr inline const T *data() const noexcept { return data_.get(); }
    [[nodiscard]] constexpr inline const T &operator[](size_t i) const noexcept {
        MC_STD_ASSERT(!!data_ && "const T &operator[](size_t i) const: !data_");
        MC_STD_ASSERT(i < size_ && "const T &operator[](size_t i) const: i >= size_");
        return data_[i];
    }
    [[nodiscard]] constexpr inline T &operator[](size_t i) noexcept {
        MC_STD_ASSERT(!!data_ && "T &operator[](size_t i): !data_");
        MC_STD_ASSERT(i < size_ && "T &operator[](size_t i): i >= size_");
        return data_[i];
    }

    [[nodiscard]] constexpr inline T &front() noexcept {
        MC_STD_ASSERT(!empty());
        return operator[](0);
    }

    [[nodiscard]] constexpr inline T &back() noexcept {
        MC_STD_ASSERT(!empty());
        return operator[](size_ - 1);
    }

    [[nodiscard]] inline constexpr const T &front() const noexcept {
        MC_STD_ASSERT(!empty());
        return operator[](0);
    }

    [[nodiscard]] inline constexpr const T &back() const noexcept {
        MC_STD_ASSERT(!empty());
        return operator[](size_ - 1);
    }

    [[nodiscard]] constexpr inline size_t size() const noexcept { return size_; }
    [[nodiscard]] constexpr inline bool empty() const noexcept { return size_ == 0; }

    [[nodiscard]] constexpr inline T *begin() noexcept { return data_.get(); }
    [[nodiscard]] constexpr inline T *end() noexcept { return data_.get() + size_; }
    [[nodiscard]] constexpr inline const T *begin() const noexcept { return data_.get(); }
    [[nodiscard]] constexpr inline const T *end() const noexcept { return data_.get() + size_; }

    [[nodiscard]] constexpr inline const T *cbegin() const noexcept { return data_.get(); }
    [[nodiscard]] constexpr inline const T *cend() const noexcept { return data_.get() + size_; }

    void clear() noexcept {
        size_ = 0;
        data_.reset();
    }

   private:
    // replaces the contents with n elements of src. they are moved out of src unless it is const
    template <typename Src>
    void assign(Src *src, size_t n) {
        size_ = n;
        data_ = n ? Mc::make_unique_for_overwrite<T[]>(n) : nullptr;
        if constexpr(std::is_trivially_copyable_v<T>) {
            if(n) memcpy(data_.get(), src, n * sizeof(T));
        } else if constexpr(std::is_const_v<Src>) {
            Mc::copy_n(src, n, data_.get());
        } else {
            Mc::copy_n(std::make_move_iterator(src), n, data_.get());
        }
    }

    Mc::unique_ptr<T[]> data_{nullptr};
    size_t size_{0};
};
