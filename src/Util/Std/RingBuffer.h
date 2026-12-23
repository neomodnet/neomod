// Copyright (c) 2026, WH, All rights reserved.
// queue in one block of memory: elements are added at the back and removed at the front without moving the others.
// it grows when full. to keep only the newest n, pop the front while there are more
#pragma once

#include "StdAssert.h"
#include "types.h"

#include <cstddef>
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>

namespace Mc {

template <typename T>
class RingBuffer {
    template <typename E>  // T or const T
    class Iterator {
       public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = E *;
        using reference = E &;

        Iterator() noexcept = default;

        [[nodiscard]] E &operator*() const noexcept { return this->ptr[this->pos & this->mask]; }
        [[nodiscard]] E *operator->() const noexcept { return &**this; }
        Iterator &operator++() noexcept {
            this->pos++;
            return *this;
        }
        Iterator operator++(int) noexcept {
            const Iterator old = *this;
            this->pos++;
            return old;
        }
        [[nodiscard]] bool operator==(const Iterator &other) const noexcept { return this->pos == other.pos; }

       private:
        friend class RingBuffer;
        Iterator(E *ptr, uSz mask, uSz pos) noexcept : ptr(ptr), mask(mask), pos(pos) {}

        E *ptr{nullptr};
        uSz mask{0};
        uSz pos{0};  // not wrapped
    };

   public:
    using value_type = T;
    using size_type = uSz;
    using difference_type = std::ptrdiff_t;
    using reference = T &;
    using const_reference = const T &;
    using iterator = Iterator<T>;
    using const_iterator = Iterator<const T>;

    RingBuffer() noexcept = default;
    ~RingBuffer() {
        this->clear();
        ::operator delete(this->ptr);
    }

    RingBuffer(const RingBuffer &) = delete;
    RingBuffer &operator=(const RingBuffer &) = delete;

    RingBuffer(RingBuffer &&other) noexcept
        : ptr(std::exchange(other.ptr, nullptr)),
          cap(std::exchange(other.cap, 0)),
          head(std::exchange(other.head, 0)),
          count(std::exchange(other.count, 0)) {}
    RingBuffer &operator=(RingBuffer &&other) noexcept {
        RingBuffer taken{std::move(other)};
        std::swap(this->ptr, taken.ptr);
        std::swap(this->cap, taken.cap);
        std::swap(this->head, taken.head);
        std::swap(this->count, taken.count);
        return *this;
    }

    [[nodiscard]] uSz size() const noexcept { return this->count; }
    [[nodiscard]] bool empty() const noexcept { return this->count == 0; }

    // 0 is the front (the oldest element)
    [[nodiscard]] T &operator[](uSz i) noexcept {
        MC_STD_ASSERT(i < this->count);
        return this->ptr[(this->head + i) & (this->cap - 1)];
    }
    [[nodiscard]] const T &operator[](uSz i) const noexcept {
        MC_STD_ASSERT(i < this->count);
        return this->ptr[(this->head + i) & (this->cap - 1)];
    }
    [[nodiscard]] T &front() noexcept { return (*this)[0]; }
    [[nodiscard]] const T &front() const noexcept { return (*this)[0]; }
    [[nodiscard]] T &back() noexcept { return (*this)[this->count - 1]; }
    [[nodiscard]] const T &back() const noexcept { return (*this)[this->count - 1]; }

    [[nodiscard]] iterator begin() noexcept { return {this->ptr, this->cap - 1, this->head}; }
    [[nodiscard]] iterator end() noexcept { return {this->ptr, this->cap - 1, this->head + this->count}; }
    [[nodiscard]] const_iterator begin() const noexcept { return {this->ptr, this->cap - 1, this->head}; }
    [[nodiscard]] const_iterator end() const noexcept { return {this->ptr, this->cap - 1, this->head + this->count}; }

    template <typename... Args>
    T &emplace_back(Args &&...args) {
        T *added{nullptr};
        if(this->count < this->cap) {
            added = &this->ptr[(this->head + this->count) & (this->cap - 1)];
            ::new(static_cast<void *>(added)) T(std::forward<Args>(args)...);
        } else {
            static_assert(alignof(T) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);
            const uSz newCap = this->cap > 0 ? this->cap * 2 : 8;  // always a power of two
            T *const bigger = static_cast<T *>(::operator new(newCap * sizeof(T)));
            // before the others are moved, since args may refer to one of them
            added = &bigger[this->count];
            ::new(static_cast<void *>(added)) T(std::forward<Args>(args)...);
            for(uSz i = 0; i < this->count; i++) {
                T &old = (*this)[i];
                ::new(static_cast<void *>(&bigger[i])) T(std::move(old));
                old.~T();
            }
            ::operator delete(this->ptr);
            this->ptr = bigger;
            this->cap = newCap;
            this->head = 0;
        }
        this->count++;
        return *added;
    }
    void push_back(const T &value) { this->emplace_back(value); }
    void push_back(T &&value) { this->emplace_back(std::move(value)); }

    void pop_front() noexcept {
        this->front().~T();
        this->head = (this->head + 1) & (this->cap - 1);
        this->count--;
    }

    // keeps the memory
    void clear() noexcept {
        if constexpr(!std::is_trivially_destructible_v<T>) {
            for(T &element : *this) element.~T();
        }
        this->head = this->count = 0;
    }

   private:
    T *ptr{nullptr};
    uSz cap{0};  // a power of two, or 0
    uSz head{0};
    uSz count{0};
};

}  // namespace Mc
