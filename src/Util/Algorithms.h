// Copyright (c) 2026, kiwec, All rights reserved.
// replacements for <algorithm> function templates
#pragma once

#include "noinclude.h"

#include <cassert>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <new>
#include <type_traits>
#include <utility>

namespace Mc {

// the default comparisons, like std::ranges::less and std::ranges::equal_to. on built-in types, the algorithms recognize
// them to compare whole blocks of elements at a time (see detail::cheap_equality)
struct less {
    template <typename A, typename B>
    constexpr bool operator()(const A& a, const B& b) const {
        return a < b;
    }
};

struct equal_to {
    template <typename A, typename B>
    constexpr bool operator()(const A& a, const B& b) const {
        return a == b;
    }
};

namespace detail {
template <typename It>
concept bidirectional = requires(It it) { --it; };

template <typename It>
concept random_access = requires(It it, std::ptrdiff_t n) {
    it += n;
    it - it;
    it[n];
};

template <typename It>
using deref_t = std::remove_cvref_t<decltype(*std::declval<It&>())>;

// the element type of It, for the algorithms that hold elements outside the range. they don't take iterators that
// yield proxies (std::vector<bool>), since a copy of the proxy would still refer to the element it came from.
template <typename It>
struct iter_value {
    static_assert(std::is_lvalue_reference_v<decltype(*std::declval<It&>())>,
                  "the iterators must yield references to their elements (no std::vector<bool>)");
    using type = deref_t<It>;
};

template <typename It>
using iter_value_t = typename iter_value<It>::type;

// built-in == and < on these types have no side effects and cost next to nothing, so a loop may evaluate them for a
// whole block of elements, past the one that decides the result
template <typename T>
concept cheap_equality = std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_pointer_v<T>;

template <typename It>
constexpr void iter_swap(It a, It b) {
    using std::swap;
    swap(*a, *b);
}

// an unsigned integer as wide as T: a block of comparisons of T collected in it stays in vector lanes of that width
template <std::size_t Size>
struct lane {
    using type = unsigned long long;
};
template <>
struct lane<1> {
    using type = unsigned char;
};
template <>
struct lane<2> {
    using type = unsigned short;
};
template <>
struct lane<4> {
    using type = unsigned int;
};

// the bytes in a big block of first_where. GCC vectorizes a loop over 64-byte blocks of four-byte elements across the
// blocks, with a shuffle per element (3.5x slower than 128-byte ones), while clang scans 64-byte blocks fastest.
#if defined(__GNUC__) && !defined(__clang__)
inline constexpr std::ptrdiff_t big_block_bytes = 128;
#else
inline constexpr std::ptrdiff_t big_block_bytes = 64;
#endif

// the first i in [0, n) for which test(i) holds, or n. checks big blocks of T, then blocks of 16 bytes, without a branch
// per element, so that the compiler vectorizes them. test(i) must be cheap and free of side effects.
template <typename T, typename Test>
constexpr std::ptrdiff_t first_where(std::ptrdiff_t n, Test test) {
    static_assert(sizeof(T) <= 16, "for built-in types only");
    using mask = typename lane<sizeof(T)>::type;
    constexpr std::ptrdiff_t big = big_block_bytes / static_cast<std::ptrdiff_t>(sizeof(T));
    constexpr std::ptrdiff_t small_ = sizeof(T) >= 8 ? 2 : 16 / static_cast<std::ptrdiff_t>(sizeof(T));
    std::ptrdiff_t i = 0;
    for(; n - i >= big; i += big) {
        mask any = 0;
        for(std::ptrdiff_t k = 0; k < big; ++k) any |= mask(test(i + k));
        if(any) break;
    }
    // the finer blocks narrow down a big one that holds a match, or cover the rest
    for(; n - i >= small_; i += small_) {
        mask any = 0;
        for(std::ptrdiff_t k = 0; k < small_; ++k) any |= mask(test(i + k));
        if(any) break;
    }
    while(i < n && !test(i)) ++i;
    return i;
}

// the index of the first position where [first1, first1 + n) and [first2, first2 + n) differ under ==, or n
template <typename It1, typename It2>
constexpr std::ptrdiff_t mismatch_at(It1 first1, It2 first2, std::ptrdiff_t n) {
    return detail::first_where<deref_t<It1>>(n, [&](std::ptrdiff_t i) -> bool { return !(first1[i] == first2[i]); });
}

// whether mismatch_at can stand in for an element-by-element comparison with pred
template <typename It1, typename It2, typename Pred>
inline constexpr bool blocked_equality = std::is_same_v<Pred, equal_to> && random_access<It1> && random_access<It2> &&
                                         cheap_equality<deref_t<It1>> && cheap_equality<deref_t<It2>>;
}  // namespace detail

// ---- min/max ----

template <typename T>
[[nodiscard]] constexpr const T& min([[clang::lifetimebound]] const T& a, [[clang::lifetimebound]] const T& b) {
    return (b < a) ? b : a;
}

template <typename T, typename Comp>
[[nodiscard]] constexpr const T& min([[clang::lifetimebound]] const T& a, [[clang::lifetimebound]] const T& b,
                                     Comp comp) {
    return comp(b, a) ? b : a;
}

template <typename T>
[[nodiscard]] constexpr const T& max([[clang::lifetimebound]] const T& a, [[clang::lifetimebound]] const T& b) {
    return (a < b) ? b : a;
}

template <typename T, typename Comp>
[[nodiscard]] constexpr const T& max([[clang::lifetimebound]] const T& a, [[clang::lifetimebound]] const T& b,
                                     Comp comp) {
    return comp(a, b) ? b : a;
}

template <typename T>
[[nodiscard]] constexpr T min(std::initializer_list<T> il) {
    const T* best = il.begin();
    for(const T* it = il.begin(); it != il.end(); ++it) {
        if(*it < *best) best = it;
    }
    return *best;
}

template <typename T>
[[nodiscard]] constexpr T max(std::initializer_list<T> il) {
    const T* best = il.begin();
    for(const T* it = il.begin(); it != il.end(); ++it) {
        if(*best < *it) best = it;
    }
    return *best;
}

template <typename T>
[[nodiscard]] constexpr std::pair<const T&, const T&> minmax(const T& a, const T& b) {
    return (b < a) ? std::pair<const T&, const T&>(b, a) : std::pair<const T&, const T&>(a, b);
}

template <typename T>
[[nodiscard]] constexpr const T& clamp([[clang::lifetimebound]] const T& v, [[clang::lifetimebound]] const T& lo,
                                       [[clang::lifetimebound]] const T& hi) {
    assert(!(hi < lo) && "clamp bounds are inverted");
    return (v < lo) ? lo : (hi < v) ? hi : v;
}

// ---- non-modifying ----

template <typename It, typename Pred>
[[nodiscard]] constexpr It find_if(It first, It last, Pred pred) {
    for(; first != last; ++first) {
        if(pred(*first)) break;
    }
    return first;
}

template <typename It, typename Pred>
[[nodiscard]] constexpr It find_if_not(It first, It last, Pred pred) {
    for(; first != last; ++first) {
        if(!pred(*first)) break;
    }
    return first;
}

template <typename It, typename T>
[[nodiscard]] constexpr It find(It first, It last, const T& val) {
    if constexpr(detail::random_access<It> && detail::cheap_equality<detail::deref_t<It>> &&
                 detail::cheap_equality<T>) {
        return first + detail::first_where<detail::deref_t<It>>(
                           last - first, [&](std::ptrdiff_t i) -> bool { return first[i] == val; });
    } else {
        for(; first != last; ++first) {
            if(*first == val) break;
        }
        return first;
    }
}

template <typename It, typename Comp = less>
[[nodiscard]] constexpr It min_element(It first, It last, Comp comp = {}) {
    if constexpr(std::is_same_v<Comp, less> && detail::random_access<It> && std::is_integral_v<detail::deref_t<It>>) {
        // the smallest value in a reduction that the compiler can vectorize, then its first position
        if(const auto n = last - first; n >= 32) {
            auto smallest = first[0];
            for(std::ptrdiff_t i = 1; i < n; ++i) smallest = first[i] < smallest ? first[i] : smallest;
            return Mc::find(first, last, smallest);
        }
    }
    It best = first;
    if(first == last) return best;
    while(++first != last) {
        if(comp(*first, *best)) best = first;
    }
    return best;
}

template <typename It, typename Comp = less>
[[nodiscard]] constexpr It max_element(It first, It last, Comp comp = {}) {
    if constexpr(std::is_same_v<Comp, less> && detail::random_access<It> && std::is_integral_v<detail::deref_t<It>>) {
        if(const auto n = last - first; n >= 32) {
            auto largest = first[0];
            for(std::ptrdiff_t i = 1; i < n; ++i) largest = largest < first[i] ? first[i] : largest;
            return Mc::find(first, last, largest);
        }
    }
    It best = first;
    if(first == last) return best;
    while(++first != last) {
        if(comp(*best, *first)) best = first;
    }
    return best;
}

template <typename It, typename Pred>
[[nodiscard]] constexpr bool any_of(It first, It last, Pred pred) {
    return Mc::find_if(first, last, pred) != last;
}

template <typename It, typename Pred>
[[nodiscard]] constexpr bool all_of(It first, It last, Pred pred) {
    return Mc::find_if_not(first, last, pred) == last;
}

template <typename It, typename Pred>
[[nodiscard]] constexpr bool none_of(It first, It last, Pred pred) {
    return Mc::find_if(first, last, pred) == last;
}

template <typename It, typename Pred>
[[nodiscard]] constexpr std::ptrdiff_t count_if(It first, It last, Pred pred) {
    std::ptrdiff_t n = 0;
    for(; first != last; ++first) {
        if(pred(*first)) ++n;
    }
    return n;
}

template <typename It, typename T>
[[nodiscard]] constexpr std::ptrdiff_t count(It first, It last, const T& val) {
    std::ptrdiff_t n = 0;
    for(; first != last; ++first) {
        if(*first == val) ++n;
    }
    return n;
}

template <typename It1, typename It2, typename Pred = equal_to>
[[nodiscard]] constexpr bool equal(It1 first1, It1 last1, It2 first2, It2 last2, Pred pred = {}) {
    if constexpr(detail::random_access<It1> && detail::random_access<It2>) {
        const auto n = last1 - first1;
        if(n != last2 - first2) return false;
        if constexpr(detail::blocked_equality<It1, It2, Pred>) {
            return detail::mismatch_at(first1, first2, n) == n;
        } else {
            for(; first1 != last1; ++first1, ++first2) {
                if(!pred(*first1, *first2)) return false;
            }
            return true;
        }
    } else {
        for(; first1 != last1 && first2 != last2; ++first1, ++first2) {
            if(!pred(*first1, *first2)) return false;
        }
        return first1 == last1 && first2 == last2;
    }
}

template <typename It1, typename It2, typename Pred = equal_to>
[[nodiscard]] constexpr bool equal(It1 first1, It1 last1, It2 first2, Pred pred = {}) {
    if constexpr(detail::blocked_equality<It1, It2, Pred>) {
        const auto n = last1 - first1;
        return detail::mismatch_at(first1, first2, n) == n;
    } else {
        for(; first1 != last1; ++first1, ++first2) {
            if(!pred(*first1, *first2)) return false;
        }
        return true;
    }
}

template <typename It1, typename It2, typename Pred = equal_to>
[[nodiscard]] constexpr It1 search(It1 first, It1 last, It2 s_first, It2 s_last, Pred pred = {}) {
    if(s_first == s_last) return first;
    if constexpr(detail::random_access<It1> && detail::random_access<It2>) {
        const auto needle = s_last - s_first;
        if(last - first < needle) return last;
        // one past the last position where a match fits
        const It1 starts_end = last - (needle - 1);
        if constexpr(detail::blocked_equality<It1, It2, Pred>) {
            // positions where both the first and the last element match are rare even when the first alone is common,
            // so blocks of them scan fast. then the elements between them decide.
            const detail::deref_t<It2> head = s_first[0];
            const detail::deref_t<It2> tail = s_first[needle - 1];
            for(;; ++first) {
                const It1 at = first;
                first += detail::first_where<detail::deref_t<It1>>(
                    starts_end - at, [at, head, tail, needle](std::ptrdiff_t i) -> bool {
                        // both comparisons without a branch between them
                        return static_cast<unsigned>(at[i] == head) &
                               static_cast<unsigned>(at[i + (needle - 1)] == tail);
                    });
                if(first == starts_end) return last;
                if(needle <= 2 || detail::mismatch_at(first + 1, s_first + 1, needle - 2) == needle - 2) return first;
            }
        } else {
            for(;; ++first) {
                // the next position where the first element matches, then the rest
                while(first != starts_end && !pred(*first, *s_first)) ++first;
                if(first == starts_end) return last;
                std::ptrdiff_t matched = 1;
                while(matched < needle && pred(first[matched], s_first[matched])) ++matched;
                if(matched == needle) return first;
            }
        }
    } else {
        for(;; ++first) {
            It1 it = first;
            for(It2 s = s_first;; ++it, ++s) {
                if(s == s_last) return first;
                if(it == last) return last;
                if(!pred(*it, *s)) break;
            }
        }
    }
}

template <typename It1, typename It2, typename Comp = less>
[[nodiscard]] constexpr bool lexicographical_compare(It1 first1, It1 last1, It2 first2, It2 last2, Comp comp = {}) {
    using V1 = detail::deref_t<It1>;
    using V2 = detail::deref_t<It2>;
    // the first difference under == decides, which is what < does for integers (but not for NaN)
    if constexpr(std::is_same_v<Comp, less> && detail::random_access<It1> && detail::random_access<It2> &&
                 (std::is_integral_v<V1> || std::is_enum_v<V1>) && (std::is_integral_v<V2> || std::is_enum_v<V2>)) {
        const auto n1 = last1 - first1;
        const auto n2 = last2 - first2;
        const auto n = n1 < n2 ? n1 : n2;
        const auto i = detail::mismatch_at(first1, first2, n);
        return i < n ? first1[i] < first2[i] : n1 < n2;
    } else {
        for(; first1 != last1 && first2 != last2; ++first1, ++first2) {
            if(comp(*first1, *first2)) return true;
            if(comp(*first2, *first1)) return false;
        }
        return first1 == last1 && first2 != last2;
    }
}

template <typename It, typename Comp = less>
[[nodiscard]] constexpr bool is_sorted(It first, It last, Comp comp = {}) {
    if(first == last) return true;
    if constexpr(std::is_same_v<Comp, less> && detail::random_access<It> && std::is_arithmetic_v<detail::deref_t<It>>) {
        const auto pairs = last - first - 1;
        return detail::first_where<detail::deref_t<It>>(
                   pairs, [&](std::ptrdiff_t i) -> bool { return first[i + 1] < first[i]; }) == pairs;
    } else {
        for(It next = first; ++next != last; first = next) {
            if(comp(*next, *first)) return false;
        }
        return true;
    }
}

// ---- binary search (random access) ----

template <typename It, typename Pred>
[[nodiscard]] constexpr It partition_point(It first, It last, Pred pred) {
    // halves a fixed number of times for a given length, so that the compiler can pick the half with a select instead
    // of a branch that mispredicts half the time
    auto len = last - first;
    if(len == 0) return first;
    while(len > 1) {
        const auto half = len / 2;
        first = pred(*(first + half)) ? first + half : first;
        len -= half;
    }
    return pred(*first) ? first + 1 : first;
}

template <typename It, typename T, typename Comp = less>
[[nodiscard]] constexpr It lower_bound(It first, It last, const T& val, Comp comp = {}) {
    return Mc::partition_point(first, last, [&](const auto& e) -> bool { return comp(e, val); });
}

template <typename It, typename T, typename Comp = less>
[[nodiscard]] constexpr It upper_bound(It first, It last, const T& val, Comp comp = {}) {
    return Mc::partition_point(first, last, [&](const auto& e) -> bool { return !comp(val, e); });
}

template <typename It, typename T, typename Comp = less>
[[nodiscard]] constexpr bool binary_search(It first, It last, const T& val, Comp comp = {}) {
    first = Mc::lower_bound(first, last, val, comp);
    return first != last && !comp(val, *first);
}

// ---- scratch storage ----

namespace detail {
// raw storage for up to capacity elements of T, on the stack when that fits in a few hundred bytes, else allocated on
// first use. it holds no objects of its own: users construct the ones they need and destroy them again.
template <typename T>
class scratch {
   public:
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
    explicit scratch(std::ptrdiff_t capacity) : capacity(capacity) {}
    ~scratch() {
        if(this->data == reinterpret_cast<T*>(this->local)) return;
        if constexpr(alignof(T) > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
            ::operator delete(this->data, std::align_val_t{alignof(T)});
        } else {
            ::operator delete(this->data);
        }
    }
    scratch(const scratch&) = delete;
    scratch& operator=(const scratch&) = delete;
    scratch(scratch&&) = delete;
    scratch& operator=(scratch&&) = delete;

    T* get() {
        if(!this->data) {
            const auto bytes = static_cast<std::size_t>(this->capacity) * sizeof(T);
            if(bytes <= sizeof(this->local)) {
                this->data = reinterpret_cast<T*>(this->local);
            } else if constexpr(alignof(T) > __STDCPP_DEFAULT_NEW_ALIGNMENT__) {
                this->data = static_cast<T*>(::operator new(bytes, std::align_val_t{alignof(T)}));
            } else {
                this->data = static_cast<T*>(::operator new(bytes));
            }
        }
        return this->data;
    }

   private:
    T* data = nullptr;
    std::ptrdiff_t capacity;
    // raw storage: users construct what they need in it
    alignas(T) unsigned char local[256];  // NOLINT(cppcoreguidelines-pro-type-member-init,hicpp-member-init)
};

// move-constructs [first, last) into the raw storage at out, returns the end of the new objects
template <typename It, typename T>
T* move_construct(It first, It last, T* out) {
    for(; first != last; ++first, ++out) ::new(static_cast<void*>(out)) T(std::move(*first));
    return out;
}

template <typename T>
void destroy(T* first, T* last) {
    if constexpr(!std::is_trivially_destructible_v<T>) {
        for(; first != last; ++first) first->~T();
    }
}

template <typename It>
constexpr std::ptrdiff_t distance(It first, It last) {
    if constexpr(random_access<It>) {
        return last - first;
    } else {
        std::ptrdiff_t n = 0;
        for(; first != last; ++first) ++n;
        return n;
    }
}
}  // namespace detail

// ---- modifying ----

namespace detail {
// whether copying from It to Out copies the bytes of contiguous ranges
template <typename It, typename Out>
concept bitwise_copy =
    std::contiguous_iterator<It> && std::contiguous_iterator<Out> && std::is_trivially_copyable_v<deref_t<It>> &&
    std::is_same_v<decltype(*std::declval<Out&>()), deref_t<It>&>;

// copies n elements between contiguous ranges, with memmove from 256 bytes on: the plain loop is faster below that,
// slower above (up to 1.7x for big ranges). like std::copy, the destination may overlap the source if it starts first.
template <typename It, typename Out>
constexpr Out copy_bytes(It first, std::ptrdiff_t n, Out out) {
    using T = deref_t<It>;
    if !consteval {
        if(n * static_cast<std::ptrdiff_t>(sizeof(T)) >= 256) {
            std::memmove(&*out, &*first, static_cast<std::size_t>(n) * sizeof(T));
            return out + n;
        }
    }
    for(std::ptrdiff_t i = 0; i < n; ++i) out[i] = first[i];
    return out + n;
}
}  // namespace detail

template <typename It, typename Out>
constexpr Out copy(It first, It last, Out out) {
    if constexpr(detail::bitwise_copy<It, Out>) {
        return detail::copy_bytes(first, last - first, out);
    } else {
        for(; first != last; ++first, ++out) *out = *first;
        return out;
    }
}

template <typename It, typename Size, typename Out>
constexpr Out copy_n(It first, Size n, Out out) {
    if constexpr(detail::bitwise_copy<It, Out>) {
        return detail::copy_bytes(first, n > 0 ? static_cast<std::ptrdiff_t>(n) : 0, out);
    } else {
        for(Size i = 0; i < n; ++i, ++first, ++out) *out = *first;
        return out;
    }
}

template <typename It, typename T>
constexpr void fill(It first, It last, const T& val) {
    for(; first != last; ++first) *first = val;
}

template <typename It, typename Size, typename T>
constexpr It fill_n(It first, Size n, const T& val) {
    for(Size i = 0; i < n; ++i, ++first) *first = val;
    return first;
}

template <typename It, typename Out, typename Op>
constexpr Out transform(It first, It last, Out out, Op op) {
    for(; first != last; ++first, ++out) *out = op(*first);
    return out;
}

template <typename It, typename T>
constexpr void replace(It first, It last, const T& old_value, const T& new_value) {
    for(; first != last; ++first) {
        if(*first == old_value) *first = new_value;
    }
}

template <typename It, typename Pred, typename T>
constexpr void replace_if(It first, It last, Pred pred, const T& new_value) {
    for(; first != last; ++first) {
        if(pred(*first)) *first = new_value;
    }
}

template <typename It, typename Pred = equal_to>
[[nodiscard]] constexpr It unique(It first, It last, Pred pred = {}) {
    if(first == last) return last;
    // start at the first adjacent pair of equals, so that no element is ever moved onto itself
    It next = first;
    while(++next != last && !pred(*first, *next)) first = next;
    if(next == last) return last;
    while(++next != last) {
        if(!pred(*first, *next)) *++first = std::move(*next);
    }
    return ++first;
}

template <typename It>
constexpr void reverse(It first, It last) {
    if constexpr(detail::random_access<It>) {
        // the loop of libc++: clang vectorizes it with less overhead on short ranges than a counted one
        if(first == last) return;
        for(; first < --last; ++first) detail::iter_swap(first, last);
    } else {
        while(first != last && first != --last) {
            detail::iter_swap(first, last);
            ++first;
        }
    }
}

template <typename It>
constexpr It rotate(It first, It middle, It last) {
    if(first == middle) return last;
    if(middle == last) return first;
    if constexpr(detail::random_access<It>) {
        std::ptrdiff_t left = middle - first;
        std::ptrdiff_t right = last - middle;
        const It result = first + right;
        // swaps the shorter side with the block next to it until the rest is in place (libc++). the blocks never
        // overlap, so the compiler vectorizes the swaps.
        const auto swap_blocks = [](It a, It b, std::ptrdiff_t len) {
            for(const It end = a + len; a != end; ++a, ++b) detail::iter_swap(a, b);
        };
        for(;;) {
            // a single element moves around the others, which shift by one: an indexed loop, which the compiler turns
            // into a memmove
            if(left == 1) {
                detail::iter_value_t<It> val = std::move(first[0]);
                for(std::ptrdiff_t i = 0; i < right; ++i) first[i] = std::move(first[i + 1]);
                first[right] = std::move(val);
                return result;
            }
            if(right == 1) {
                detail::iter_value_t<It> val = std::move(first[left]);
                for(std::ptrdiff_t i = left; i > 0; --i) first[i] = std::move(first[i - 1]);
                first[0] = std::move(val);
                return result;
            }
            if(left <= right) {
                do {
                    swap_blocks(first, first + left, left);
                    first += left;
                    right -= left;
                } while(left <= right);
                if(right == 0) return result;
            } else {
                do {
                    swap_blocks(first + (left - right), first + left, right);
                    left -= right;
                } while(left > right);
                if(left == 0) return result;
            }
        }
    } else {
        Mc::reverse(first, middle);
        Mc::reverse(middle, last);
        Mc::reverse(first, last);
        It result = first;
        for(It it = middle; it != last; ++it) ++result;
        return result;
    }
}

template <typename It, typename Pred>
constexpr It partition(It first, It last, Pred pred) {
    if constexpr(detail::bidirectional<It>) {
        // swaps the first element that belongs on the right with the last one that belongs on the left
        for(;; ++first) {
            for(;; ++first) {
                if(first == last) return first;
                if(!pred(*first)) break;
            }
            for(--last;; --last) {
                if(first == last) return first;
                if(pred(*last)) break;
            }
            detail::iter_swap(first, last);
        }
    } else {
        first = Mc::find_if_not(first, last, pred);
        if(first == last) return first;
        for(It it = first; ++it != last;) {
            if(pred(*it)) {
                detail::iter_swap(it, first);
                ++first;
            }
        }
        return first;
    }
}

template <typename It, typename Pred>
It stable_partition(It first, It last, Pred pred) {
    // the leading elements that pass and the trailing ones that fail are in place already
    first = Mc::find_if_not(first, last, pred);
    if(first == last) return first;
    It scan_end = last;
    if constexpr(detail::bidirectional<It>) {
        do {
            --scan_end;
        } while(scan_end != first && !pred(*scan_end));
        if(scan_end == first) return first;
        // *scan_end passes
        last = scan_end;
        ++last;
    }
    // *first fails. the elements that pass move forward in place, the ones that fail wait in the scratch storage.
    using T = detail::iter_value_t<It>;
    detail::scratch<T> buf(detail::distance(first, last));
    T* const failed = buf.get();
    T* failed_end = failed;
    ::new(static_cast<void*>(failed_end++)) T(std::move(*first));
    It out = first;
    It it = first;
    for(++it; it != scan_end; ++it) {
        if(pred(*it)) {
            *out = std::move(*it);
            ++out;
        } else {
            ::new(static_cast<void*>(failed_end++)) T(std::move(*it));
        }
    }
    if constexpr(detail::bidirectional<It>) {
        *out = std::move(*scan_end);
        ++out;
    }
    const It split = out;
    for(T* p = failed; p != failed_end; ++p, ++out) *out = std::move(*p);
    detail::destroy(failed, failed_end);
    return split;
}

// ---- sorted ranges ----

template <typename It1, typename It2, typename Out, typename Comp = less>
constexpr Out merge(It1 first1, It1 last1, It2 first2, It2 last2, Out out, Comp comp = {}) {
    for(; first1 != last1 && first2 != last2; ++out) {
        if(comp(*first2, *first1)) {
            *out = *first2;
            ++first2;
        } else {
            *out = *first1;
            ++first1;
        }
    }
    return Mc::copy(first2, last2, Mc::copy(first1, last1, out));
}

template <typename It1, typename It2, typename Out, typename Comp = less>
constexpr Out set_difference(It1 first1, It1 last1, It2 first2, It2 last2, Out out, Comp comp = {}) {
    while(first1 != last1) {
        if(first2 == last2) return Mc::copy(first1, last1, out);
        if(comp(*first1, *first2)) {
            *out = *first1;
            ++out;
            ++first1;
        } else {
            if(!comp(*first2, *first1)) ++first1;
            ++first2;
        }
    }
    return out;
}

template <typename It1, typename It2, typename Out, typename Comp = less>
constexpr Out set_union(It1 first1, It1 last1, It2 first2, It2 last2, Out out, Comp comp = {}) {
    for(; first1 != last1; ++out) {
        if(first2 == last2) return Mc::copy(first1, last1, out);
        if(comp(*first2, *first1)) {
            *out = *first2;
            ++first2;
        } else {
            // both comparisons before the store, which could alias the elements: then clang turns the step into
            // selects (1.7x faster on random input)
            if(!comp(*first1, *first2)) ++first2;
            *out = *first1;
            ++first1;
        }
    }
    return Mc::copy(first2, last2, out);
}

template <typename It1, typename It2, typename Comp = less>
[[nodiscard]] constexpr bool includes(It1 first1, It1 last1, It2 first2, It2 last2, Comp comp = {}) {
    for(; first2 != last2; ++first1) {
        if(first1 == last1 || comp(*first2, *first1)) return false;
        if(!comp(*first1, *first2)) ++first2;
    }
    return true;
}

// ---- heaps (random access) ----

namespace detail {
// moves val into the heap [first, first + len) through the empty slot at index hole. Deep says that val likely belongs
// near the bottom, as when it comes from the end of the heap.
template <bool Deep, typename It, typename Comp>
constexpr void sift_hole(It first, std::ptrdiff_t len, std::ptrdiff_t hole, iter_value_t<It>&& val, Comp& comp) {
    using T = iter_value_t<It>;
    constexpr bool cheap = std::is_arithmetic_v<T> || std::is_enum_v<T>;
    std::ptrdiff_t child = 2 * hole + 1;
    if constexpr(Deep && !cheap) {
        // the hole descends along the larger children to the bottom, then val climbs back to its place: one comparison
        // per level on the way down (Floyd). the branch on the larger child lets the loads of the next level start
        // before the comparison is done.
        const std::ptrdiff_t top = hole;
        for(; child + 1 < len; child = 2 * hole + 1) {
            if(comp(first[child], first[child + 1])) ++child;
            first[hole] = std::move(first[child]);
            hole = child;
        }
        if(child + 1 == len) {
            first[hole] = std::move(first[child]);
            hole = child;
        }
        for(std::ptrdiff_t parent = (hole - 1) / 2; hole > top && comp(first[parent], val); parent = (hole - 1) / 2) {
            first[hole] = std::move(first[parent]);
            hole = parent;
        }
    } else {
        // val sinks until no child is larger, two comparisons per level. for cheap comparisons, each compiler turns
        // the choice of the larger child into a select only in its own form of the loop (the other form branches, 2x
        // slower).
#if defined(__GNUC__) && !defined(__clang__)
        if constexpr(cheap) {
            for(; child + 1 < len; child = 2 * hole + 1) {
                const T a = first[child];
                const T b = first[child + 1];
                const bool right = comp(a, b);
                const T larger = right ? b : a;
                if(!comp(val, larger)) {
                    first[hole] = std::move(val);
                    return;
                }
                first[hole] = larger;
                hole = child + right;
            }
            if(child + 1 == len && comp(val, first[child])) {
                first[hole] = std::move(first[child]);
                hole = child;
            }
            first[hole] = std::move(val);
            return;
        }
#endif
        for(; child < len; child = 2 * hole + 1) {
            if(child + 1 < len && comp(first[child], first[child + 1])) ++child;
            if(!comp(val, first[child])) break;
            first[hole] = std::move(first[child]);
            hole = child;
        }
    }
    first[hole] = std::move(val);
}
}  // namespace detail

template <typename It, typename Comp = less>
constexpr void make_heap(It first, It last, Comp comp = {}) {
    const std::ptrdiff_t len = last - first;
    for(std::ptrdiff_t i = len / 2 - 1; i >= 0; --i) {
        detail::sift_hole<false>(first, len, i, detail::iter_value_t<It>(std::move(first[i])), comp);
    }
}

template <typename It, typename Comp = less>
constexpr void push_heap(It first, It last, Comp comp = {}) {
    std::ptrdiff_t i = (last - first) - 1;
    if(i <= 0) return;
    detail::iter_value_t<It> val = std::move(first[i]);
    while(i > 0) {
        const std::ptrdiff_t parent = (i - 1) / 2;
        if(!comp(first[parent], val)) break;
        first[i] = std::move(first[parent]);
        i = parent;
    }
    first[i] = std::move(val);
}

template <typename It, typename Comp = less>
constexpr void pop_heap(It first, It last, Comp comp = {}) {
    const std::ptrdiff_t len = last - first;
    if(len <= 1) return;
    detail::iter_value_t<It> val = std::move(first[len - 1]);
    first[len - 1] = std::move(first[0]);
    detail::sift_hole<true>(first, len - 1, 0, std::move(val), comp);
}

template <typename It, typename Comp = less>
constexpr void sort_heap(It first, It last, Comp comp = {}) {
    for(; last - first > 1; --last) Mc::pop_heap(first, last, comp);
}

// ---- sorting (random access) ----

// the helpers below that run once per partition, merge or gallop are neverinline: inlined, they cost a lot of compile
// time per instantiation for no measurable speed

namespace detail {
inline constexpr std::ptrdiff_t insertion_sort_threshold = 24;
// selection only needs nth in place, so partitioning on stays cheaper than an insertion sort down to smaller ranges
inline constexpr std::ptrdiff_t select_insertion_threshold = 8;
inline constexpr std::ptrdiff_t ninther_threshold = 128;

// leaves the smallest middle - first elements in [first, middle) as a heap, so that their largest is at first
template <typename It, typename Comp>
neverinline constexpr void heap_select(It first, It middle, It last, Comp& comp) {
    Mc::make_heap(first, middle, comp);
    const std::ptrdiff_t len = middle - first;
    for(It it = middle; it != last; ++it) {
        if(comp(*it, *first)) {
            iter_value_t<It> val = std::move(*it);
            *it = std::move(*first);
            detail::sift_hole<true>(first, len, 0, std::move(val), comp);
        }
    }
}

// the fallback of the quicksorts after too many bad pivots: worst case O(n log n), but slow, so out of line
template <typename It, typename Comp>
neverinline constexpr void heap_sort(It first, It last, Comp& comp) {
    Mc::make_heap(first, last, comp);
    Mc::sort_heap(first, last, comp);
}

// the iterators step with ++ and -- like in the libc++ insertion sort: clang compiles that into a faster inner loop than
// first + 1 and i - 1
template <typename It, typename Comp>
constexpr void insertion_sort(It first, It last, Comp& comp) {
    if(first == last) return;
    It i = first;
    for(++i; i != last; ++i) {
        It j = i;
        --j;
        if(comp(*i, *j)) {
            iter_value_t<It> val = std::move(*i);
            It k = j;
            j = i;
            do {
                *j = std::move(*k);
                j = k;
            } while(j != first && comp(val, *--k));
            *j = std::move(val);
        }
    }
}

// insertion sort for a range whose predecessor *(first - 1) is no greater than any of its elements. origin is the
// start of the whole range, for the bounds check in debug builds.
template <typename It, typename Comp>
constexpr void unguarded_insertion_sort(It first, It last, [[maybe_unused]] It origin, Comp& comp) {
    for(It i = first; i != last; ++i) {
        It j = i - 1;
        if(!comp(*i, *j)) continue;
        iter_value_t<It> val = std::move(*i);
        It hole = i;
        do {
            *hole = std::move(*j);
            hole = j;
            assert(j != origin && "the comparator isn't a strict weak ordering");
        } while(comp(val, *--j));
        *hole = std::move(val);
    }
}

// insertion sort that gives up once it has moved more than limit elements. returns whether the range ended up sorted.
template <typename It, typename Comp>
neverinline constexpr bool partial_insertion_sort(It first, It last, Comp& comp, std::ptrdiff_t limit = 8) {
    if(first == last) return true;
    std::ptrdiff_t moved = 0;
    for(It i = first + 1; i != last; ++i) {
        It j = i - 1;
        if(!comp(*i, *j)) continue;
        iter_value_t<It> val = std::move(*i);
        It hole = i;
        do {
            *hole = std::move(*j);
            hole = j;
        } while(hole != first && comp(val, *--j));
        *hole = std::move(val);
        moved += i - hole;
        if(moved > limit) return i + 1 == last;
    }
    return true;
}

template <typename It, typename Comp>
constexpr void sort2(It a, It b, Comp& comp) {
    if(comp(*b, *a)) detail::iter_swap(a, b);
}

template <typename It, typename Comp>
neverinline constexpr void sort3(It a, It b, It c, Comp& comp) {
    detail::sort2(a, b, comp);
    detail::sort2(b, c, comp);
    detail::sort2(a, b, comp);
}

// moves the pivot to *first: the median of three elements, or of three medians of three on larger ranges. leaves an
// element no smaller than the pivot after it and one no greater than it, which the partitions rely on.
template <typename It, typename Comp>
neverinline constexpr void choose_pivot(It first, It last, Comp& comp) {
    const std::ptrdiff_t size = last - first;
    const std::ptrdiff_t half = size / 2;
    if(size > ninther_threshold) {
        detail::sort3(first, first + half, last - 1, comp);
        detail::sort3(first + 1, first + (half - 1), last - 2, comp);
        detail::sort3(first + 2, first + (half + 1), last - 3, comp);
        detail::sort3(first + (half - 1), first + half, first + (half + 1), comp);
        detail::iter_swap(first, first + half);
    } else {
        detail::sort3(first + half, first, last - 1, comp);
    }
}

// swaps some elements of both sides of a lopsided partition, so that the next pivots of patterned input differ
template <typename It>
constexpr void break_patterns(It first, It pivot, It last) {
    const std::ptrdiff_t l_size = pivot - first;
    const std::ptrdiff_t r_size = last - (pivot + 1);
    if(l_size >= insertion_sort_threshold) {
        detail::iter_swap(first, first + l_size / 4);
        detail::iter_swap(pivot - 1, pivot - l_size / 4);
        if(l_size > ninther_threshold) {
            detail::iter_swap(first + 1, first + (l_size / 4 + 1));
            detail::iter_swap(first + 2, first + (l_size / 4 + 2));
            detail::iter_swap(pivot - 2, pivot - (l_size / 4 + 1));
            detail::iter_swap(pivot - 3, pivot - (l_size / 4 + 2));
        }
    }
    if(r_size >= insertion_sort_threshold) {
        detail::iter_swap(pivot + 1, pivot + (1 + r_size / 4));
        detail::iter_swap(last - 1, last - r_size / 4);
        if(r_size > ninther_threshold) {
            detail::iter_swap(pivot + 2, pivot + (2 + r_size / 4));
            detail::iter_swap(pivot + 3, pivot + (3 + r_size / 4));
            detail::iter_swap(last - 2, last - (1 + r_size / 4));
            detail::iter_swap(last - 3, last - (2 + r_size / 4));
        }
    }
}

template <typename It>
struct partition_result {
    It pivot;
    bool already_partitioned;
};

// partitions [first, last) around the pivot *first, with the elements equal to it on the right. returns where the
// pivot ends up, and whether no element had to move.
template <typename It, typename Comp>
neverinline constexpr partition_result<It> partition_right(const It begin, const It end, Comp& comp) {
    iter_value_t<It> pivot = std::move(*begin);
    It first = begin;
    It last = end;
    // choose_pivot left an element no smaller than the pivot, which stops this scan
    do {
        ++first;
        assert(first != end && "the comparator isn't a strict weak ordering");
    } while(comp(*first, pivot));
    // the scan from the right needs a guard unless an element smaller than the pivot came before *first
    if(first - 1 == begin) {
        while(first < last) {
            --last;
            if(comp(*last, pivot)) break;
        }
    } else {
        do {
            assert(last - 1 != begin && "the comparator isn't a strict weak ordering");
            --last;
        } while(!comp(*last, pivot));
    }
    const bool already_partitioned = first >= last;
    if constexpr(std::is_arithmetic_v<iter_value_t<It>>) {
        if(!already_partitioned) {
            // BlockQuicksort (Edelkamp and Weiss): notes which elements of a block are on the wrong side without
            // branching on the comparisons, then swaps them in bulk
            detail::iter_swap(first, last);
            ++first;
            constexpr int block = 64;
            unsigned char offsets_l[block];
            unsigned char offsets_r[block];
            It base_l = first;
            It base_r = last;
            int num_l = 0, num_r = 0, start_l = 0, start_r = 0;
            while(first < last) {
                const std::ptrdiff_t unknown = last - first;
                const std::ptrdiff_t split_l = num_l == 0 ? (num_r == 0 ? unknown / 2 : unknown) : 0;
                const std::ptrdiff_t split_r = num_r == 0 ? unknown - split_l : 0;
                if(split_l >= block) {
                    for(int i = 0; i < block; ++i) {
                        offsets_l[num_l] = static_cast<unsigned char>(i);
                        num_l += !comp(first[i], pivot);
                    }
                    first += block;
                } else {
                    for(int i = 0; i < split_l; ++i) {
                        offsets_l[num_l] = static_cast<unsigned char>(i);
                        num_l += !comp(first[i], pivot);
                    }
                    first += split_l;
                }
                if(split_r >= block) {
                    for(int i = 1; i <= block; ++i) {
                        offsets_r[num_r] = static_cast<unsigned char>(i);
                        num_r += comp(*(last - i), pivot);
                    }
                    last -= block;
                } else {
                    for(int i = 1; i <= split_r; ++i) {
                        offsets_r[num_r] = static_cast<unsigned char>(i);
                        num_r += comp(*(last - i), pivot);
                    }
                    last -= split_r;
                }
                const int num = num_l < num_r ? num_l : num_r;
                if(num_l == num_r) {
                    // exact pairs, as on descending input, where a swap per pair keeps the partition O(n)
                    for(int i = 0; i < num; ++i) {
                        detail::iter_swap(base_l + offsets_l[start_l + i], base_r - offsets_r[start_r + i]);
                    }
                } else if(num > 0) {
                    // otherwise a cycle through all of them, which moves each element once
                    It l = base_l + offsets_l[start_l];
                    It r = base_r - offsets_r[start_r];
                    iter_value_t<It> tmp = std::move(*l);
                    *l = std::move(*r);
                    for(int i = 1; i < num; ++i) {
                        l = base_l + offsets_l[start_l + i];
                        *r = std::move(*l);
                        r = base_r - offsets_r[start_r + i];
                        *l = std::move(*r);
                    }
                    *r = std::move(tmp);
                }
                num_l -= num;
                num_r -= num;
                start_l += num;
                start_r += num;
                if(num_l == 0) {
                    start_l = 0;
                    base_l = first;
                }
                if(num_r == 0) {
                    start_r = 0;
                    base_r = last;
                }
            }
            // what is left of one side's block goes to the boundary
            if(num_l) {
                while(num_l--) detail::iter_swap(base_l + offsets_l[start_l + num_l], --last);
                first = last;
            }
            if(num_r) {
                while(num_r--) detail::iter_swap(base_r - offsets_r[start_r + num_r], first++);
                last = first;
            }
        }
    } else {
        while(first < last) {
            detail::iter_swap(first, last);
            do {
                ++first;
                assert(first != end && "the comparator isn't a strict weak ordering");
            } while(comp(*first, pivot));
            do {
                assert(last - 1 != begin && "the comparator isn't a strict weak ordering");
                --last;
            } while(!comp(*last, pivot));
        }
    }
    const It pivot_pos = first - 1;
    if(pivot_pos != begin) *begin = std::move(*pivot_pos);
    *pivot_pos = std::move(pivot);
    return {pivot_pos, already_partitioned};
}

// partitions [first, last) around the pivot *first, with the elements equal to it on the left, and returns where the
// pivot ends up. for a pivot equal to the predecessor of the range: everything left of it is then equal to it.
template <typename It, typename Comp>
neverinline constexpr It partition_left(const It begin, const It end, Comp& comp) {
    iter_value_t<It> pivot = std::move(*begin);
    It first = begin;
    It last = end;
    // choose_pivot left an element no greater than the pivot, which stops this scan
    do {
        --last;
        assert(last != begin && "the comparator isn't a strict weak ordering");
    } while(comp(pivot, *last));
    if(last + 1 == end) {
        while(first < last) {
            ++first;
            if(comp(pivot, *first)) break;
        }
    } else {
        do {
            ++first;
            assert(first != end && "the comparator isn't a strict weak ordering");
        } while(!comp(pivot, *first));
    }
    while(first < last) {
        detail::iter_swap(first, last);
        do {
            --last;
            assert(last != begin && "the comparator isn't a strict weak ordering");
        } while(comp(pivot, *last));
        do {
            ++first;
            assert(first != end && "the comparator isn't a strict weak ordering");
        } while(!comp(pivot, *first));
    }
    *begin = std::move(*last);
    *last = std::move(pivot);
    return last;
}

constexpr int floor_log2(std::ptrdiff_t n) {
    int log = 0;
    while(n >>= 1) ++log;
    return log;
}

// pattern-defeating quicksort (Orson Peters): introsort that finishes sorted runs with an insertion sort, puts runs of
// equal elements in place in one pass, and shuffles around bad pivots before it falls back to a heap
template <typename It, typename Comp>
constexpr void pdqsort_loop(It first, It last, const It origin, Comp& comp, int bad_allowed) {
    for(;;) {
        const std::ptrdiff_t size = last - first;
        if(size < insertion_sort_threshold) {
            if(first == origin) {
                detail::insertion_sort(first, last, comp);
            } else {
                detail::unguarded_insertion_sort(first, last, origin, comp);
            }
            return;
        }
        detail::choose_pivot(first, last, comp);
        // the predecessor is the pivot of an earlier partition, no greater than anything here: when the pivot equals
        // it, every element equal to the pivot is in place
        if(first != origin && !comp(*(first - 1), *first)) {
            first = detail::partition_left(first, last, comp) + 1;
            continue;
        }
        const auto [pivot, already_partitioned] = detail::partition_right(first, last, comp);
        const std::ptrdiff_t l_size = pivot - first;
        const std::ptrdiff_t r_size = last - (pivot + 1);
        if(l_size < size / 8 || r_size < size / 8) {
            if(--bad_allowed == 0) {
                detail::heap_sort(first, last, comp);
                return;
            }
            detail::break_patterns(first, pivot, last);
        } else if(already_partitioned && detail::partial_insertion_sort(first, pivot, comp) &&
                  detail::partial_insertion_sort(pivot + 1, last, comp)) {
            return;
        }
        detail::pdqsort_loop(first, pivot, origin, comp, bad_allowed);
        first = pivot + 1;
    }
}

// introselect on the partitions of pdqsort_loop: narrows down on the side holding nth
template <typename It, typename Comp>
constexpr void select_nth(It first, It nth, It last, Comp& comp) {
    const It origin = first;
    int bad_allowed = detail::floor_log2(last - first);
    for(;;) {
        const std::ptrdiff_t size = last - first;
        if(size <= select_insertion_threshold) {
            if(first == origin) {
                detail::insertion_sort(first, last, comp);
            } else {
                detail::unguarded_insertion_sort(first, last, origin, comp);
            }
            return;
        }
        detail::choose_pivot(first, last, comp);
        if(first != origin && !comp(*(first - 1), *first)) {
            const It equal_end = detail::partition_left(first, last, comp) + 1;
            if(nth < equal_end) return;
            first = equal_end;
            continue;
        }
        const auto [pivot, already_partitioned] = detail::partition_right(first, last, comp);
        if(pivot == nth) return;
        const bool left = nth < pivot;
        const std::ptrdiff_t l_size = pivot - first;
        const std::ptrdiff_t r_size = last - (pivot + 1);
        if(l_size < size / 8 || r_size < size / 8) {
            if(--bad_allowed == 0) {
                const It lo = left ? first : pivot + 1;
                detail::heap_select(lo, nth + 1, left ? pivot : last, comp);
                if(lo != nth) detail::iter_swap(lo, nth);
                return;
            }
            detail::break_patterns(first, pivot, last);
        } else if(already_partitioned && (left ? detail::partial_insertion_sort(first, pivot, comp)
                                               : detail::partial_insertion_sort(pivot + 1, last, comp))) {
            // the side holding nth was sorted already
            return;
        }
        if(left) {
            last = pivot;
        } else {
            first = pivot + 1;
        }
    }
}
}  // namespace detail

template <typename It, typename Comp = less>
constexpr void sort(It first, It last, Comp comp = {}) {
    if(last - first < 2) return;
    // input that is sorted already, or descending, takes a single pass. a comparison or two tell other input apart.
    It it = first + 1;
    if(comp(*it, *first)) {
        for(++it; it != last && !comp(*(it - 1), *it); ++it) {
        }
        if(it == last) {
            Mc::reverse(first, last);
            return;
        }
    } else {
        for(++it; it != last && !comp(*it, *(it - 1)); ++it) {
        }
        if(it == last) return;
    }
    detail::pdqsort_loop(first, last, first, comp, detail::floor_log2(last - first));
}

template <typename It, typename Comp = less>
constexpr void nth_element(It first, It nth, It last, Comp comp = {}) {
    if(nth == last) return;
    detail::select_nth(first, nth, last, comp);
}

template <typename It, typename Comp = less>
constexpr void partial_sort(It first, It middle, It last, Comp comp = {}) {
    if(first == middle) return;
    if((middle - first) * 8 < last - first) {
        // few elements to pick: one comparison with the largest picked so far per element
        detail::heap_select(first, middle, last, comp);
        Mc::sort_heap(first, middle, comp);
    } else if(middle == last) {
        Mc::sort(first, last, comp);
    } else {
        // many: select the last of them in linear time, then sort the ones before it
        detail::select_nth(first, middle - 1, last, comp);
        Mc::sort(first, middle - 1, comp);
    }
}

// ---- stable sorting (random access) ----

namespace detail {
// comparisons of these elements are cheap and compile without branches, so partitioning them costs no mispredictions:
// they sort faster with a stable quicksort than with merges
template <typename T>
concept branchless_order = std::is_arithmetic_v<T> || std::is_enum_v<T>;

// elements that are cheap to move and, most likely, to compare: plain values. pointers usually get compared by what they
// point to.
template <typename T>
concept cheap_element = std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> && sizeof(T) <= 64;

// the length that short runs get extended to with an insertion sort, picked so that n divided by it is a power of two
// or slightly less, which keeps the merges of random input balanced. for cheap elements, it is between 32 and 64: an
// insertion sort mispredicts about one branch per element, a merge half a branch per element and level. otherwise it
// is between 8 and 16, which saves comparisons.
template <typename T>
constexpr std::ptrdiff_t min_run_length(std::ptrdiff_t n) {
    constexpr std::ptrdiff_t most = cheap_element<T> ? 64 : 16;
    if(n <= most) return n;
    std::ptrdiff_t rounded_up = 0;
    for(; n >= most; n >>= 1) rounded_up |= n & 1;
    return n + rounded_up;
}

// the length of the run at first: non-descending, or strictly descending, which gets reversed (it holds no equal
// elements whose order the reversal could swap)
template <typename It, typename Comp>
std::ptrdiff_t take_run(It first, It last, Comp& comp) {
    It it = first + 1;
    if(it == last) return 1;
    if(comp(*it, *first)) {
        for(++it; it != last && comp(*it, *(it - 1)); ++it) {
        }
        Mc::reverse(first, it);
    } else {
        for(++it; it != last && !comp(*it, *(it - 1)); ++it) {
        }
    }
    return it - first;
}

// where a balanced merge tree over a range of n elements would split the runs [s1, s1 + n1) and [s1 + n1, s1 + n1 + n2):
// the depth of the node joining them (powersort, Munro and Wild). merging runs in this order is nearly optimal.
constexpr int run_power(std::ptrdiff_t s1, std::ptrdiff_t n1, std::ptrdiff_t n2, std::ptrdiff_t n) {
    // twice the midpoints of both runs, compared bit by bit as fractions of n
    std::ptrdiff_t a = 2 * s1 + n1;
    std::ptrdiff_t b = a + n1 + n2;
    int power = 0;
    for(;;) {
        ++power;
        if(a >= n) {
            a -= n;
            b -= n;
        } else if(b >= n) {
            return power;
        }
        a <<= 1;
        b <<= 1;
    }
}

// the partition point of pred in [first, last), searched from the front: exponentially, then binary, so that it costs
// few comparisons when the answer is near first
template <typename It, typename Pred>
neverinline It gallop_front(It first, It last, Pred pred) {
    const std::ptrdiff_t len = last - first;
    std::ptrdiff_t lo = 0;
    std::ptrdiff_t probe = 0;
    while(probe < len && pred(first[probe])) {
        lo = probe + 1;
        probe = 2 * probe + 1;
    }
    return Mc::partition_point(first + lo, first + (probe < len ? probe : len), pred);
}

// the partition point of pred in [first, last), searched from the back
template <typename It, typename Pred>
neverinline It gallop_back(It first, It last, Pred pred) {
    const std::ptrdiff_t len = last - first;
    std::ptrdiff_t hi = len;
    std::ptrdiff_t probe = 1;
    while(probe <= len && !pred(*(last - probe))) {
        hi = len - probe;
        probe = 2 * probe + 1;
    }
    return Mc::partition_point(first + (probe <= len ? len - probe + 1 : 0), first + hi, pred);
}

// walks the range before an iterator backwards, so that one forward merge serves both directions
template <typename It>
struct backward {
    It base;
    constexpr decltype(auto) operator*() const { return *(this->base - 1); }
    constexpr decltype(auto) operator[](std::ptrdiff_t n) const { return *(this->base - (n + 1)); }
    constexpr backward& operator++() {
        --this->base;
        return *this;
    }
    constexpr backward operator+(std::ptrdiff_t n) const { return {this->base - n}; }
    constexpr std::ptrdiff_t operator-(const backward& other) const { return other.base - this->base; }
    constexpr bool operator==(const backward&) const = default;
};

// comp with its arguments swapped, which orders a backward walk
template <typename Comp>
struct flipped {
    Comp* comp;
    template <typename A, typename B>
    constexpr bool operator()(const A& a, const B& b) const {
        return (*this->comp)(b, a);
    }
};

// an output iterator into raw storage: assigning to *out constructs the element there
template <typename T>
struct construct_out {
    T* p;
    struct slot {
        T* p;
        template <typename V>
        slot& operator=(V&& v) {
            ::new(static_cast<void*>(this->p)) T(std::forward<V>(v));
            return *this;
        }
    };
    slot operator*() const { return {this->p}; }
    construct_out& operator++() {
        ++this->p;
        return *this;
    }
};

// merges [l, l_end) and [r, r_end) into out, taking from l on ties. unless Disjoint, out may run into [r, r_end) from
// behind, as in a merge back into the range that r is part of: whatever is left of r is in place already. Runs says that
// these are natural runs of a sort, which interleave in stretches or regular patterns rather than at random.
template <bool Disjoint, bool Runs, typename L, typename R, typename Out, typename Comp>
void merge_into(L l, L l_end, R r, R r_end, Out out, Comp& comp) {
    if constexpr(Runs && branchless_order<deref_t<L>>) {
        // only the side just taken from can run out. checking just that one keeps the arms apart, so that clang doesn't
        // turn them into selects: natural runs merge faster with their well predicted branches. other numbers get the
        // selects, which take random input faster.
        if(l != l_end && r != r_end) {
            for(;;) {
                if(comp(*r, *l)) {
                    *out = std::move(*r);
                    ++out;
                    if(++r == r_end) break;
                } else {
                    *out = std::move(*l);
                    ++out;
                    if(++l == l_end) break;
                }
            }
        }
    } else {
        for(; l != l_end; ++out) {
            if(r == r_end) {
                for(; l != l_end; ++l, ++out) *out = std::move(*l);
                return;
            }
            if(comp(*r, *l)) {
                *out = std::move(*r);
                ++r;
            } else {
                *out = std::move(*l);
                ++l;
            }
        }
    }
    for(; l != l_end; ++l, ++out) *out = std::move(*l);
    if constexpr(Disjoint) {
        for(; r != r_end; ++r, ++out) *out = std::move(*r);
    }
}

// merge_into for runs that follow each other in long stretches: a run that wins 7 times in a row likely goes on, so its
// stretch gets galloped to the end and moved in one go (timsort). the bookkeeping slows down merges of interleaved runs.
template <bool Disjoint, typename L, typename R, typename Out, typename Comp>
void merge_galloping(L l, L l_end, R r, R r_end, Out out, Comp& comp) {
    // wins in a row: of r when positive, of l when negative
    std::ptrdiff_t streak = 0;
    while(l != l_end && r != r_end) {
        if(comp(*r, *l)) {
            *out = std::move(*r);
            ++r;
            streak = streak > 0 ? streak + 1 : 1;
        } else {
            *out = std::move(*l);
            ++l;
            streak = streak < 0 ? streak - 1 : -1;
        }
        ++out;
        if(streak == 7 || streak == -7) {
            // the searches see the elements, not the iterators, which can then stay in registers
            if(l != l_end && r != r_end) {
                if(streak > 0) {
                    const R end = detail::gallop_front(
                        r, r_end, [&comp, &lv = *l](const auto& e) -> bool { return comp(e, lv); });
                    for(; r != end; ++r, ++out) *out = std::move(*r);
                } else {
                    const L end = detail::gallop_front(
                        l, l_end, [&comp, &rv = *r](const auto& e) -> bool { return !comp(rv, e); });
                    for(; l != end; ++l, ++out) *out = std::move(*l);
                }
            }
            streak = 0;
        }
    }
    for(; l != l_end; ++l, ++out) *out = std::move(*l);
    if constexpr(Disjoint) {
        for(; r != r_end; ++r, ++out) *out = std::move(*r);
    }
}

// merge_into, galloping when a much shorter run promises long stretches, or when the runs mostly follow each other (the
// middle of the left one comes before the first quarter of the right one), except for plain structs: for those, the
// galloping bookkeeping measured slower than the comparisons it saves. small merges don't gain enough from it to pay
// for the probe.
template <bool Disjoint, bool Runs, typename L, typename R, typename Out, typename Comp>
neverinline void merge_any(L l, L l_end, R r, R r_end, Out out, Comp& comp) {
    using T = deref_t<L>;
    const std::ptrdiff_t n1 = l_end - l;
    const std::ptrdiff_t n2 = r_end - r;
    if(n1 + n2 >= 64 && (8 * (n1 < n2 ? n1 : n2) < (n1 < n2 ? n2 : n1) ||
                         (!(cheap_element<T> && std::is_class_v<T>) && comp(l[n1 / 2], r[n2 / 4])))) {
        detail::merge_galloping<Disjoint>(l, l_end, r, r_end, out, comp);
    } else {
        detail::merge_into<Disjoint, Runs>(l, l_end, r, r_end, out, comp);
    }
}

// narrows the merge of the sorted ranges [first, mid) and [mid, last) down to the elements that move: the leading ones
// no greater than *mid and the trailing ones no smaller than *(mid - 1) are in place already
template <typename It, typename Comp>
void trim_merge(It& first, It mid, It& last, Comp& comp) {
    first = detail::gallop_front(first, mid, [&](const auto& e) -> bool { return !comp(*mid, e); });
    last = detail::gallop_back(mid, last, [&](const auto& e) -> bool { return comp(e, *(mid - 1)); });
}

// merges the sorted ranges [first, mid) and [mid, last) in place. b is raw storage with room for the shorter one.
template <bool Runs, typename It, typename T, typename Comp>
void merge_runs(It first, It mid, It last, T* b, Comp& comp) {
    if(mid - first <= last - mid) {
        // the left run moves out and merges forward
        T* const b_end = detail::move_construct(first, mid, b);
        detail::merge_any<false, Runs>(b, b_end, mid, last, first, comp);
        detail::destroy(b, b_end);
    } else {
        // the right run moves out and merges backward, taking from it on ties
        T* const b_end = detail::move_construct(mid, last, b);
        flipped<Comp> backward_comp{&comp};
        detail::merge_any<false, Runs>(backward<T*>{b_end}, backward<T*>{b}, backward<It>{mid}, backward<It>{first},
                                       backward<It>{last}, backward_comp);
        detail::destroy(b, b_end);
    }
}

// a run of stable_sort: [start, start + len) of the range, or of the buffer when buffered
struct sort_run {
    std::ptrdiff_t start, len;
    int power;
    bool buffered;
};

// merges the run b into the run a before it. each merge moves the elements from the range into the buffer or back
// once, except when most of them are in place already: then the moving ones merge in place.
template <typename It, typename T, typename Comp>
void merge_adjacent(It first, T* buf, sort_run& a, const sort_run& b, Comp& comp) {
    const std::ptrdiff_t n = a.len + b.len;
    It lo = first + a.start;
    const It mid = lo + a.len;
    It hi = mid + b.len;
    T* const blo = buf + a.start;
    T* const bmid = blo + a.len;
    T* const bhi = bmid + b.len;
    if(a.buffered && b.buffered) {
        detail::merge_any<true, true>(blo, bmid, bmid, bhi, lo, comp);
        detail::destroy(blo, bhi);
        a.buffered = false;
    } else if(a.buffered) {
        detail::merge_any<false, true>(blo, bmid, mid, hi, lo, comp);
        detail::destroy(blo, bmid);
        a.buffered = false;
    } else if(b.buffered) {
        flipped<Comp> backward_comp{&comp};
        detail::merge_any<false, true>(backward<T*>{bhi}, backward<T*>{bmid}, backward<It>{mid}, backward<It>{lo},
                                       backward<It>{hi}, backward_comp);
        detail::destroy(bmid, bhi);
    } else if(comp(*mid, *(mid - 1))) {
        if(n >= 64) detail::trim_merge(lo, mid, hi, comp);
        const std::ptrdiff_t n1 = mid - lo;
        const std::ptrdiff_t n2 = hi - mid;
        // only a comparator that isn't a strict weak ordering empties a side
        if(n1 == 0 || n2 == 0) {
            a.len = n;
            return;
        }
        // merging in place moves the shorter side twice: cheaper when it is much shorter, or when fewer elements move
        // than stay in place
        const std::ptrdiff_t shorter = n1 < n2 ? n1 : n2;
        if(8 * shorter < n - shorter || shorter <= n - (n1 + n2)) {
            detail::merge_runs<true>(lo, mid, hi, blo, comp);
        } else {
            const It l0 = first + a.start;
            construct_out<T> out{detail::move_construct(l0, lo, blo)};
            detail::merge_any<true, true>(lo, mid, mid, hi, out, comp);
            detail::move_construct(hi, l0 + n, bhi - (l0 + n - hi));
            a.buffered = true;
        }
    }
    a.len = n;
}

// the integer type whose bits order T: T itself, or the underlying type of an enum
template <typename T>
using radix_int_t =
    typename std::conditional_t<std::is_enum_v<T>, std::underlying_type<T>, std::type_identity<T>>::type;

template <typename T>
concept radix_sortable = (std::is_integral_v<T> || std::is_enum_v<T>) && !std::is_same_v<radix_int_t<T>, bool>;

// sorts integers in their natural order with an LSD radix sort on their bytes, moving them between the range and a
// buffer once per byte, except for the bytes that all of them share
template <typename It>
void radix_sort(It first, std::ptrdiff_t n) {
    using T = iter_value_t<It>;
    using I = radix_int_t<T>;
    using U = std::make_unsigned_t<I>;
    constexpr int bytes = sizeof(U);
    // signed integers order like their bits with the sign bit flipped
    constexpr U flip = std::is_signed_v<I> ? static_cast<U>(static_cast<U>(1) << (bytes * 8 - 1)) : U{0};
    const auto key = [](const T& v) -> U { return static_cast<U>(static_cast<U>(static_cast<I>(v)) ^ flip); };
    std::ptrdiff_t counts[bytes][256] = {};
    for(std::ptrdiff_t i = 0; i < n; ++i) {
        const U k = key(first[i]);
        for(int b = 0; b < bytes; ++b) ++counts[b][(k >> (8 * b)) & 0xff];
    }
    scratch<T> buf(n);
    T* const tmp = buf.get();
    bool in_tmp = false;
    for(int b = 0; b < bytes; ++b) {
        std::ptrdiff_t* const bucket = counts[b];
        const auto digit = [b, &key](const T& v) -> int { return static_cast<int>((key(v) >> (8 * b)) & 0xff); };
        if(bucket[digit(in_tmp ? tmp[0] : first[0])] == n) continue;
        // where each digit starts
        for(std::ptrdiff_t d = 0, start = 0; d < 256; ++d) {
            const std::ptrdiff_t count = bucket[d];
            bucket[d] = start;
            start += count;
        }
        if(in_tmp) {
            for(std::ptrdiff_t i = 0; i < n; ++i) first[bucket[digit(tmp[i])]++] = tmp[i];
        } else {
            for(std::ptrdiff_t i = 0; i < n; ++i) tmp[bucket[digit(first[i])]++] = first[i];
        }
        in_tmp = !in_tmp;
    }
    if(in_tmp) {
        for(std::ptrdiff_t i = 0; i < n; ++i) first[i] = tmp[i];
    }
}

template <bool Quick, typename It, typename T, typename Comp>
void sort_runs(It first, std::ptrdiff_t n, std::ptrdiff_t len, T* buf, Comp& comp);

// partitions [first, first + n) stably: the elements for which goes_left holds come first, the others after them. each
// element goes into the raw storage buf without a branch, the ones going right from the back, then they all move back.
// returns how many went left.
template <typename It, typename T, typename Pred>
neverinline std::ptrdiff_t partition_stable(It first, std::ptrdiff_t n, T* buf, Pred goes_left) {
    T* rev = buf + n;
    std::ptrdiff_t left = 0;
    for(std::ptrdiff_t i = 0; i < n; ++i) {
        const bool l = goes_left(first[i]);
        --rev;
        (l ? buf : rev)[left] = first[i];
        left += l;
    }
    for(std::ptrdiff_t i = 0; i < left; ++i) first[i] = buf[i];
    for(std::ptrdiff_t i = left; i < n; ++i) first[i] = buf[n - 1 - (i - left)];
    return left;
}

// the index of the median of first[a], first[b] and first[c]
template <typename It, typename Comp>
constexpr std::ptrdiff_t median_of_3(It first, std::ptrdiff_t a, std::ptrdiff_t b, std::ptrdiff_t c, Comp& comp) {
    const bool ab = comp(first[a], first[b]);
    if(ab != comp(first[a], first[c])) return a;
    return comp(first[b], first[c]) == ab ? b : c;
}

// stable quicksort (driftsort, Peters and Bergdoll) of [first, first + n) for elements with a branchless_order, using the
// raw storage buf for n elements. ancestor is an earlier pivot, no greater than any element here: when the pivot equals
// it, the elements equal to it get put in place in one pass, which makes few distinct values cheap.
template <typename It, typename T, typename Comp>
void quicksort_stable(It first, std::ptrdiff_t n, T* buf, Comp& comp, const T* ancestor, int bad_allowed) {
    for(;;) {
        if(n <= 20) {
            detail::insertion_sort(first, first + n, comp);
            return;
        }
        if(bad_allowed-- == 0) {
            detail::sort_runs<false>(first, n, detail::take_run(first, first + n, comp), buf, comp);
            return;
        }
        // the median of three, or of three medians of three
        const std::ptrdiff_t e = n / 8;
        const std::ptrdiff_t h = n / 2;
        const std::ptrdiff_t p =
            n < 64 ? detail::median_of_3(first, 0, h, n - 1, comp)
                   : detail::median_of_3(first, detail::median_of_3(first, 0, e, 2 * e, comp),
                                         detail::median_of_3(first, h - e, h, h + e, comp),
                                         detail::median_of_3(first, n - 1 - 2 * e, n - 1 - e, n - 1, comp), comp);
        const T pivot = first[p];
        std::ptrdiff_t left = 0;
        if(!ancestor || comp(*ancestor, pivot)) {
            left = detail::partition_stable(first, n, buf, [&](const T& e) -> bool { return comp(e, pivot); });
        }
        if(left == 0) {
            // the pivot equals the ancestor, or nothing is smaller: the elements equal to it are in place on the left
            const std::ptrdiff_t equal =
                detail::partition_stable(first, n, buf, [&](const T& e) -> bool { return !comp(pivot, e); });
            first += equal;
            n -= equal;
            ancestor = nullptr;
            continue;
        }
        detail::quicksort_stable(first + left, n - left, buf, comp, &pivot, bad_allowed);
        n = left;
    }
}

// sorts [first, first + n) stably, given the length len of the run at first: takes the runs it has (reversing
// descending ones) and merges them in powersort order, so that sorted or reversed input costs O(n). short runs get
// extended with an insertion sort, or with Quick, the stretches without long runs get a stable quicksort. the merges move
// runs into the raw storage buf for n elements, which mirrors the range, and back.
template <bool Quick, typename It, typename T, typename Comp>
void sort_runs(It first, std::ptrdiff_t n, std::ptrdiff_t len, T* buf, Comp& comp) {
    // the powers on the stack increase strictly from the bottom, and none exceeds the bits of n
    sort_run stack[sizeof(std::ptrdiff_t) * 8 + 2];
    int depth = 0;
    // with Quick, the runs shorter than this get no merges of their own
    const std::ptrdiff_t min_run = Quick ? 32 : detail::min_run_length<T>(n);
    // with Quick, the long run that ended a stretch for the quicksort
    std::ptrdiff_t next = 0;
    for(std::ptrdiff_t start = 0;;) {
        if constexpr(Quick) {
            if(len < min_run) {
                std::ptrdiff_t end = start + len;
                while(end < n) {
                    next = detail::take_run(first + end, first + n, comp);
                    if(next >= min_run) break;
                    end += next;
                    next = 0;
                }
                len = end - start;
                detail::quicksort_stable(first + start, len, buf + start, comp, static_cast<const T*>(nullptr),
                                         2 * detail::floor_log2(len));
            }
        } else if(len < 8) {
            // a longer run stays as it is: when the elements after it form runs too, extending it would shift it for
            // nearly every element added
            const std::ptrdiff_t extended = Mc::min(min_run, n - start);
            detail::insertion_sort(first + start, first + (start + extended), comp);
            len = extended;
        }
        if(depth > 0) {
            const sort_run& prev = stack[depth - 1];
            const int power = detail::run_power(prev.start, prev.len, len, n);
            for(; depth > 1 && stack[depth - 2].power > power; --depth) {
                detail::merge_adjacent(first, buf, stack[depth - 2], stack[depth - 1], comp);
            }
            stack[depth - 1].power = power;
        }
        stack[depth++] = {start, len, 0, false};
        start += len;
        if(start == n) break;
        len = next ? next : detail::take_run(first + start, first + n, comp);
        next = 0;
    }
    for(; depth > 1; --depth) detail::merge_adjacent(first, buf, stack[depth - 2], stack[depth - 1], comp);
    if(stack[0].buffered) {
        for(std::ptrdiff_t i = 0; i < n; ++i) first[i] = std::move(buf[i]);
        detail::destroy(buf, buf + n);
    }
}
}  // namespace detail

// a natural merge sort: takes the runs the input has and merges them, so that sorted, reversed or partly sorted input
// costs little (see detail::sort_runs). integers without long runs take a radix sort instead, other numbers a stable
// quicksort.
template <typename It, typename Comp = less>
void stable_sort(It first, It last, Comp comp = {}) {
    using T = detail::iter_value_t<It>;
    const std::ptrdiff_t n = last - first;
    if(n < 2) return;
    // short ranges sort fastest with an insertion sort, after reversing a descending start (whose elements are all
    // distinct)
    if(n <= (detail::branchless_order<T> ? 64 : detail::cheap_element<T> ? 32 : 16)) {
        if(comp(first[1], first[0])) detail::take_run(first, last, comp);
        detail::insertion_sort(first, last, comp);
        return;
    }
    // so do a few more if they are nearly sorted: the insertion sort gives up once that costs more than merges would
    if(detail::cheap_element<T> && n <= 128 && detail::partial_insertion_sort(first, last, comp, n)) return;
    const std::ptrdiff_t len = detail::take_run(first, last, comp);
    // sorted, or reversed into order
    if(len == n) return;
    if constexpr(std::is_same_v<Comp, less> && detail::radix_sortable<T>) {
        // integers in their natural order go through a radix sort, unless runs make the merges cheaper
        if(n >= 1024 && len < n / 32) {
            detail::radix_sort(first, n);
            return;
        }
    }
    detail::scratch<T> storage(n);
    detail::sort_runs<detail::branchless_order<T>>(first, n, len, storage.get(), comp);
}

template <typename It, typename Comp = less>
void inplace_merge(It first, It middle, It last, Comp comp = {}) {
    if(first == middle || middle == last || !comp(*middle, *(middle - 1))) return;
    // small merges skip looking for the elements in place, since the search costs more there than it can save
    if(last - first >= 64) detail::trim_merge(first, middle, last, comp);
    // only a comparator that isn't a strict weak ordering empties a side
    if(first == middle || middle == last) return;
    detail::scratch<detail::iter_value_t<It>> buf(Mc::min(middle - first, last - middle));
    detail::merge_runs<false>(first, middle, last, buf.get(), comp);
}

}  // namespace Mc
