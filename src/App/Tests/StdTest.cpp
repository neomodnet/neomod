// Copyright (c) 2026, kiwec & WH, All rights reserved.
#include "StdTest.h"

#include "Algorithms.h"
#include "ContainerRanges.h"
#include "TestMacros.h"
#include "Engine.h"
#include "RingBuffer.h"
#include "Span.h"
#include "UniquePtr.h"

#include <algorithm>  // the std headers that the replacements are checked against
#include <deque>
#include <memory>
#include <span>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <iterator>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Mc::Tests {

namespace {

struct Lcg {
    u64 state;
    u32 next(u32 bound) {
        this->state = this->state * 6364136223846793005ULL + 1442695040888963407ULL;
        return (u32)(this->state >> 33) % bound;
    }
};

// random, few distinct, sorted, reversed, all equal, organ pipe, sorted with a random tail, descending with pairs of
// equal values and sawtooth inputs in sizes from 0 to 5000
std::vector<std::vector<int>> make_inputs() {
    std::vector<std::vector<int>> inputs;
    Lcg rng{12345};
    for(int size : {0, 1, 2, 3, 15, 16, 17, 31, 64, 100, 1000, 5000}) {
        std::vector<int> random(size), few(size), sorted(size), reversed(size), equal(size, 7), pipe(size), tail(size),
            stairs(size), saw(size);
        for(int i = 0; i < size; i++) {
            random[i] = (int)rng.next(1000000);
            few[i] = (int)rng.next(4);
            sorted[i] = i;
            reversed[i] = size - i;
            pipe[i] = i < size / 2 ? i : size - i;
            tail[i] = i < size - size / 16 ? i : (int)rng.next(size);
            stairs[i] = (size - i) / 2;
            saw[i] = i % 37;
        }
        for(auto *v : {&random, &few, &sorted, &reversed, &equal, &pipe, &tail, &stairs, &saw}) {
            inputs.push_back(std::move(*v));
        }
    }
    return inputs;
}

// whether a and b hold the same values in any order
bool same_values(const std::vector<int> &a, const std::vector<int> &b) {
    return std::is_permutation(a.begin(), a.end(), b.begin(), b.end());
}

// McIlroy's adversary: compares indices whose values it decides lazily, so that every pivot is as bad as possible.
// undecided ("gas") values are larger than every decided one.
struct Adversary {
    std::vector<int> val;
    int gas, solid = 0, candidate = 0;
    i64 compares = 0;

    explicit Adversary(int n) : val(n, n), gas(n) {}

    bool less(int x, int y) {
        this->compares++;
        if(this->val[x] == this->gas && this->val[y] == this->gas) {
            this->val[x == this->candidate ? x : y] = this->solid++;
        }
        if(this->val[x] == this->gas) {
            this->candidate = x;
        } else if(this->val[y] == this->gas) {
            this->candidate = y;
        }
        return this->val[x] < this->val[y];
    }

    // gives the values never decided their own, still above all the others
    void settle() {
        for(int &v : this->val) {
            if(v == this->gas) v = this->solid++;
        }
    }
};

struct Base {
    virtual ~Base() = default;
};
struct Derived final : Base {
    NOCOPY_NOMOVE(Derived)
   public:
    int *deleted;
    explicit Derived(int *deleted) : deleted(deleted) {}
    ~Derived() override { ++*this->deleted; }
};
struct Unrelated {};
struct Incomplete;

// what a unique_ptr can be made from has to be the same for both, implicitly and explicitly
template <typename To, typename From>
constexpr bool same_conversions = std::is_convertible_v<std::unique_ptr<From>, std::unique_ptr<To>> ==
                                      std::is_convertible_v<Mc::unique_ptr<From>, Mc::unique_ptr<To>> &&
                                  std::is_assignable_v<std::unique_ptr<To> &, std::unique_ptr<From>> ==
                                      std::is_assignable_v<Mc::unique_ptr<To> &, Mc::unique_ptr<From>> &&
                                  std::is_constructible_v<std::unique_ptr<To>, std::remove_extent_t<From> *> ==
                                      std::is_constructible_v<Mc::unique_ptr<To>, std::remove_extent_t<From> *> &&
                                  std::is_convertible_v<std::remove_extent_t<From> *, std::unique_ptr<To>> ==
                                      std::is_convertible_v<std::remove_extent_t<From> *, Mc::unique_ptr<To>>;

template <typename To, typename... From>
constexpr bool same_conversions_from = (same_conversions<To, From> && ...);
template <typename... To>
constexpr bool same_conversions_all = (same_conversions_from<To, Base, const Base, Derived, const Derived, Unrelated,
                                                             Base[], const Base[], Derived[], const Derived[]> &&
                                       ...);
static_assert(same_conversions_all<Base, const Base, Derived, const Derived, Unrelated, Base[], const Base[], Derived[],
                                   const Derived[]>);

// ditto for a span, from everything that has contiguous elements or looks like it could
template <typename T, typename... From>
constexpr bool same_span_conversions =
    ((std::is_convertible_v<From, std::span<T>> == std::is_convertible_v<From, Mc::span<T>>) && ...);
template <typename T>
constexpr bool same_span_conversions_from_all =
    same_span_conversions<T, std::vector<int> &, const std::vector<int> &, std::vector<int>, std::array<int, 3> &,
                          const std::array<int, 3> &, std::array<int, 3>, std::array<const int, 3> &, int (&)[3],
                          const int (&)[3], std::vector<long> &, std::vector<int *> &, std::vector<bool> &,
                          std::string &, const std::string &, std::string, std::string_view, std::string_view &,
                          std::initializer_list<int>, int *, int, std::nullptr_t, std::vector<Derived> &,
                          std::vector<Derived *> &>;
static_assert(same_span_conversions_from_all<int> && same_span_conversions_from_all<const int> &&
              same_span_conversions_from_all<char> && same_span_conversions_from_all<const char> &&
              same_span_conversions_from_all<int *> && same_span_conversions_from_all<int *const> &&
              same_span_conversions_from_all<const int *const> && same_span_conversions_from_all<const bool> &&
              same_span_conversions_from_all<const Base> && same_span_conversions_from_all<Base *const>);
static_assert(std::is_convertible_v<Mc::span<int>, Mc::span<const int>> &&
              !std::is_convertible_v<Mc::span<const int>, Mc::span<int>> &&
              !std::is_convertible_v<Mc::span<Derived>, Mc::span<const Base>>);
// libraries take and return the std one
static_assert(std::is_convertible_v<Mc::span<const int>, std::span<const int>> &&
              std::is_convertible_v<std::span<const int>, Mc::span<const int>>);
static_assert(std::is_same_v<decltype(Mc::span{std::declval<std::vector<int> &>()}), Mc::span<int>> &&
              std::is_same_v<decltype(Mc::span{std::declval<const std::vector<int> &>()}), Mc::span<const int>> &&
              std::is_same_v<decltype(Mc::span{std::declval<const int *>(), 3}), Mc::span<const int>>);
static_assert(std::is_trivially_copyable_v<Mc::span<int>> && sizeof(Mc::span<int>) == 2 * sizeof(int *));

struct EmptyDeleter {
    void operator()(int *p) const { delete p; }
};
struct CountingDeleter {
    int *deleted;
    void operator()(int *p) const {
        ++*this->deleted;
        delete p;
    }
};
using Function = void (*)(int *);
using VoidFunction = void (*)(void *);

static_assert(sizeof(Mc::unique_ptr<int>) == sizeof(int *) && sizeof(Mc::unique_ptr<int[]>) == sizeof(int *));
static_assert(sizeof(Mc::unique_ptr<int, EmptyDeleter>) == sizeof(int *));
static_assert(std::is_nothrow_move_constructible_v<Mc::unique_ptr<int>>);  // moved, not copied, by a growing vector
static_assert(!std::is_copy_constructible_v<Mc::unique_ptr<int>> && !std::is_copy_assignable_v<Mc::unique_ptr<int>>);
static_assert(!std::is_default_constructible_v<Mc::unique_ptr<int, Function>> &&
              !std::is_constructible_v<Mc::unique_ptr<int, Function>, int *>);

// only its owner has to know the type
struct Owner {
    Owner();
    ~Owner();
    NOCOPY_NOMOVE(Owner)
   public:
    Mc::unique_ptr<Incomplete> held;
};
struct Incomplete {
    int value{7};
};
Owner::Owner() : held(Mc::make_unique<Incomplete>()) {}
Owner::~Owner() = default;

}  // namespace

StdTest::StdTest() { logRaw("StdTest created"); }

void StdTest::update() {
    if(m_done) return;
    m_done = true;

    this->testAlgorithms();
    this->testUniquePtr();
    this->testSpan();
    this->testRingBuffer();

    TEST_PRINT_RESULTS("StdTest");
    engine->shutdown();
}

void StdTest::testAlgorithms() {
    const auto inputs = make_inputs();
    const auto greater = [](int a, int b) { return a > b; };

    TEST_SECTION("min and max");
    {
        TEST_ASSERT_EQ(Mc::min(3, 5), 3, "min");
        TEST_ASSERT_EQ(Mc::max(3, 5), 5, "max");
        TEST_ASSERT_EQ(Mc::min({4, 2, 8}), 2, "min of an initializer list");
        TEST_ASSERT_EQ(Mc::max({4, 2, 8}), 8, "max of an initializer list");
        TEST_ASSERT_EQ(Mc::clamp(12, 0, 10), 10, "clamp lowers a value above the range");
        TEST_ASSERT_EQ(Mc::clamp(-2, 0, 10), 0, "clamp raises a value below the range");
        TEST_ASSERT_EQ(Mc::clamp(4, 0, 10), 4, "clamp keeps a value inside the range");
        const int nine = 9, one = 1;
        const auto [lo, hi] = Mc::minmax(nine, one);
        TEST_ASSERT(lo == 1 && hi == 9, "minmax");
        // std::min and std::max return the first argument on a tie
        const std::pair<int, int> a{1, 0}, b{1, 1};
        const auto by_first = [](const auto &x, const auto &y) { return x.first < y.first; };
        TEST_ASSERT(Mc::min(a, b, by_first).second == 0, "min returns the first argument on a tie");
        TEST_ASSERT(Mc::max(a, b, by_first).second == 0, "max returns the first argument on a tie");
        const std::array v{3, 9, 1, 9, 1};
        TEST_ASSERT(Mc::min_element(v.begin(), v.end()) - v.begin() == 2, "min_element finds the first smallest value");
        TEST_ASSERT(Mc::max_element(v.begin(), v.end()) - v.begin() == 1, "max_element finds the first largest value");
    }

    TEST_SECTION("sort");
    {
        bool sorted = true, permuted = true, sorted_desc = true;
        for(const auto &in : inputs) {
            auto v = in;
            Mc::sort(v.begin(), v.end());
            sorted = sorted && Mc::is_sorted(v.begin(), v.end());
            permuted = permuted && same_values(v, in);
            auto d = in;
            Mc::sort(d.begin(), d.end(), greater);
            sorted_desc = sorted_desc && Mc::is_sorted(d.begin(), d.end(), greater);
        }
        TEST_ASSERT(sorted, "sort orders every input");
        TEST_ASSERT(permuted, "sort keeps the same values");
        TEST_ASSERT(sorted_desc, "sort honors the comparator");

        bool strings = true;
        for(const auto &in : inputs) {
            std::vector<std::string> v, sv;
            for(int x : in) v.push_back(std::to_string(x % 50));
            sv = v;
            Mc::sort(v.begin(), v.end());
            Mc::stable_sort(sv.begin(), sv.end());
            strings = strings && Mc::is_sorted(v.begin(), v.end()) && v == sv &&
                      Mc::none_of(v.begin(), v.end(), [](const std::string &e) { return e.empty(); });
        }
        TEST_ASSERT(strings, "sort and stable_sort keep every string intact");
    }

    TEST_SECTION("stable_sort");
    {
        bool stable = true, permuted = true;
        for(const auto &in : inputs) {
            std::vector<std::pair<int, int>> v;
            v.reserve(in.size());
            for(int i = 0; i < (int)in.size(); i++) v.emplace_back(in[i] % 8, i);
            Mc::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
            for(size_t i = 1; i < v.size(); i++) {
                const bool ordered =
                    v[i - 1].first < v[i].first || (v[i - 1].first == v[i].first && v[i - 1].second < v[i].second);
                stable = stable && ordered;
            }
            std::vector<bool> seen(v.size(), false);
            for(const auto &[key, index] : v) {
                permuted = permuted && !seen[index] && key == in[index] % 8;
                seen[index] = true;
            }
        }
        TEST_ASSERT(stable, "stable_sort keeps equal elements in their original order");
        TEST_ASSERT(permuted, "stable_sort keeps the same elements");

        std::vector<std::vector<int>> moveonly(40);
        for(int i = 0; i < 40; i++) moveonly[i] = std::vector<int>(1, (i * 7) % 40);
        Mc::stable_sort(moveonly.begin(), moveonly.end(), [](const auto &a, const auto &b) { return a[0] < b[0]; });
        bool ok = true;
        for(int i = 0; i < 40; i++) ok = ok && moveonly[i].size() == 1 && moveonly[i][0] == i;
        TEST_ASSERT(ok, "stable_sort moves non-trivial elements");
    }

    TEST_SECTION("partial_sort, nth_element and heaps");
    {
        bool partial = true, nth = true, heap = true;
        for(const auto &in : inputs) {
            if(in.empty()) continue;
            auto full = in;
            Mc::sort(full.begin(), full.end());

            auto p = in;
            const size_t k = p.size() / 3;
            Mc::partial_sort(p.begin(), p.begin() + (std::ptrdiff_t)k, p.end());
            partial =
                partial && Mc::equal(p.begin(), p.begin() + (std::ptrdiff_t)k, full.begin()) && same_values(p, in);

            auto n = in;
            const size_t mid = n.size() / 2;
            Mc::nth_element(n.begin(), n.begin() + (std::ptrdiff_t)mid, n.end());
            bool split = n[mid] == full[mid];
            for(size_t i = 0; i < mid; i++) split = split && n[i] <= n[mid];
            for(size_t i = mid; i < n.size(); i++) split = split && n[i] >= n[mid];
            nth = nth && split && same_values(n, in);

            std::vector<int> h;
            for(int x : in) {
                h.push_back(x);
                Mc::push_heap(h.begin(), h.end());
            }
            std::vector<int> popped;
            while(!h.empty()) {
                Mc::pop_heap(h.begin(), h.end());
                popped.push_back(h.back());
                h.pop_back();
            }
            heap = heap && Mc::is_sorted(popped.begin(), popped.end(), greater) && same_values(popped, in);
        }
        TEST_ASSERT(partial, "partial_sort puts the smallest elements in order at the front");
        TEST_ASSERT(nth, "nth_element places the nth element and splits around it");
        TEST_ASSERT(heap, "push_heap and pop_heap pop in descending order");
    }

    TEST_SECTION("worst-case pivots");
    {
        // without its heap fallback, nth_element takes ~4.7M compares here instead of ~120k
        constexpr int n = 5000;
        const double nlogn = n * std::log2(n);
        std::vector<int> ids(n);
        for(int i = 0; i < n; i++) ids[i] = i;

        Adversary a(n);
        // decided up front so that sort sees neither sorted nor descending input and goes on to the quicksort: ascending
        // at first, then a drop
        a.val[0] = 1;
        a.val[1] = 2;
        a.val[2] = 0;
        a.solid = 3;
        auto v = ids;
        Mc::sort(v.begin(), v.end(), [&a](int x, int y) { return a.less(x, y); });
        a.settle();
        bool sorted = true;
        for(int i = 1; i < n; i++) sorted = sorted && a.val[v[i - 1]] < a.val[v[i]];
        TEST_ASSERT(sorted && (double)a.compares < 6 * nlogn, "sort stays O(n log n) on worst-case pivots");

        Adversary b(n);
        auto w = ids;
        const int mid = n / 2;
        Mc::nth_element(w.begin(), w.begin() + mid, w.end(), [&b](int x, int y) { return b.less(x, y); });
        b.settle();
        bool split = true;
        for(int i = 0; i < n; i++) split = split && (i < mid) == (b.val[w[i]] < b.val[w[mid]]);
        TEST_ASSERT(split && (double)b.compares < 4 * nlogn, "nth_element stays O(n log n) on worst-case pivots");
    }

    TEST_SECTION("merge and set operations");
    {
        const std::vector<int> a{1, 2, 2, 4, 7}, b{2, 3, 4, 4, 8};
        std::vector<int> out;
        Mc::merge(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
        TEST_ASSERT((out == std::vector<int>{1, 2, 2, 2, 3, 4, 4, 4, 7, 8}), "merge");
        out.clear();
        Mc::set_difference(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
        TEST_ASSERT((out == std::vector<int>{1, 2, 7}), "set_difference");
        out.clear();
        Mc::set_union(a.begin(), a.end(), b.begin(), b.end(), std::back_inserter(out));
        TEST_ASSERT((out == std::vector<int>{1, 2, 2, 3, 4, 4, 7, 8}), "set_union");
        const std::vector<int> sub{2, 4};
        TEST_ASSERT(Mc::includes(a.begin(), a.end(), sub.begin(), sub.end()), "includes accepts a subset");
        TEST_ASSERT(!Mc::includes(sub.begin(), sub.end(), a.begin(), a.end()), "includes rejects a superset");

        std::vector<std::pair<int, int>> m{{1, 0}, {3, 1}, {5, 2}, {1, 3}, {3, 4}, {6, 5}};
        Mc::inplace_merge(m.begin(), m.begin() + 3, m.end(),
                          [](const auto &x, const auto &y) { return x.first < y.first; });
        const std::vector<std::pair<int, int>> merged{{1, 0}, {1, 3}, {3, 1}, {3, 4}, {5, 2}, {6, 5}};
        TEST_ASSERT(m == merged, "inplace_merge is stable");
    }

    TEST_SECTION("binary search");
    {
        const std::vector<int> v{1, 3, 3, 3, 5, 8};
        TEST_ASSERT(Mc::lower_bound(v.begin(), v.end(), 3) - v.begin() == 1, "lower_bound");
        TEST_ASSERT(Mc::upper_bound(v.begin(), v.end(), 3) - v.begin() == 4, "upper_bound");
        TEST_ASSERT(Mc::lower_bound(v.begin(), v.end(), 9) == v.end(), "lower_bound returns end for a larger value");
        TEST_ASSERT(Mc::binary_search(v.begin(), v.end(), 5), "binary_search finds a present value");
        TEST_ASSERT(!Mc::binary_search(v.begin(), v.end(), 4), "binary_search misses an absent value");
        TEST_ASSERT(Mc::partition_point(v.begin(), v.end(), [](int x) { return x < 5; }) - v.begin() == 4,
                    "partition_point");

        const Mc::ranges::iota indices(10u, 20u);
        const auto squared_at_least_200 = Mc::ranges::lower_bound(indices, 200u, {}, [](unsigned i) { return i * i; });
        TEST_ASSERT(*squared_at_least_200 == 15u, "lower_bound searches an iota with a projection");
        TEST_ASSERT(indices.end() - indices.begin() == 10, "iota spans its range");
    }

    TEST_SECTION("modifying");
    {
        std::vector<int> v{1, 1, 2, 2, 2, 3, 1};
        v.erase(Mc::unique(v.begin(), v.end()), v.end());
        TEST_ASSERT((v == std::vector<int>{1, 2, 3, 1}), "unique");

        // libc++ empties a std::string that is moved onto itself. these checks catch such a move.
        std::vector<std::string> s{"a", "b", "b", "c", "a", "a"};
        s.erase(Mc::unique(s.begin(), s.end()), s.end());
        TEST_ASSERT((s == std::vector<std::string>{"a", "b", "c", "a"}),
                    "unique keeps the elements before a duplicate");
        std::vector<std::string> sp{"x1", "x2", "y1", "x3", "y2"};
        Mc::stable_partition(sp.begin(), sp.end(), [](const std::string &e) { return e[0] == 'x'; });
        TEST_ASSERT((sp == std::vector<std::string>{"x1", "x2", "x3", "y1", "y2"}),
                    "stable_partition keeps the leading elements");

        std::vector<int> r{1, 2, 3, 4, 5};
        Mc::reverse(r.begin(), r.end());
        TEST_ASSERT((r == std::vector<int>{5, 4, 3, 2, 1}), "reverse");
        const auto it = Mc::rotate(r.begin(), r.begin() + 2, r.end());
        TEST_ASSERT((r == std::vector<int>{3, 2, 1, 5, 4}) && it - r.begin() == 3, "rotate");

        std::vector<int> p{1, 2, 3, 4, 5, 6, 7};
        const auto even = [](int x) { return x % 2 == 0; };
        const auto split = Mc::stable_partition(p.begin(), p.end(), even);
        TEST_ASSERT((p == std::vector<int>{2, 4, 6, 1, 3, 5, 7}) && split - p.begin() == 3, "stable_partition");
        std::vector<int> q{1, 2, 3, 4, 5, 6, 7};
        const auto qsplit = Mc::partition(q.begin(), q.end(), even);
        TEST_ASSERT(
            qsplit - q.begin() == 3 && Mc::all_of(q.begin(), qsplit, even) && Mc::none_of(qsplit, q.end(), even),
            "partition");

        std::vector<int> f(4);
        Mc::fill(f.begin(), f.end(), 9);
        Mc::fill_n(f.begin(), 2, 1);
        TEST_ASSERT((f == std::vector<int>{1, 1, 9, 9}), "fill and fill_n");
        Mc::replace(f.begin(), f.end(), 9, 4);
        Mc::replace_if(f.begin(), f.end(), [](int x) { return x == 1; }, 0);
        TEST_ASSERT((f == std::vector<int>{0, 0, 4, 4}), "replace and replace_if");
        std::vector<int> t(4);
        Mc::transform(f.begin(), f.end(), t.begin(), [](int x) { return x + 1; });
        TEST_ASSERT((t == std::vector<int>{1, 1, 5, 5}), "transform");
        TEST_ASSERT(Mc::count(t.begin(), t.end(), 5) == 2 && Mc::count_if(t.begin(), t.end(), even) == 0,
                    "count and count_if");

        std::vector<std::pair<int, char>> keyed{{1, 'a'}, {1, 'b'}, {2, 'c'}, {1, 'd'}, {3, 'e'}, {3, 'f'}};
        keyed.erase(Mc::ranges::unique(keyed, {}, &std::pair<int, char>::first), keyed.end());
        TEST_ASSERT((keyed == std::vector<std::pair<int, char>>{{1, 'a'}, {2, 'c'}, {1, 'd'}, {3, 'e'}}),
                    "ranges::unique compares projections and keeps the first of each run");
        const auto odd_split =
            Mc::ranges::stable_partition(keyed, [](int k) { return k % 2 == 1; }, &std::pair<int, char>::first);
        TEST_ASSERT((keyed == std::vector<std::pair<int, char>>{{1, 'a'}, {1, 'd'}, {3, 'e'}, {2, 'c'}}) &&
                        odd_split == keyed.begin() + 3,
                    "ranges::stable_partition with a projection");
        std::string letters(keyed.size(), ' ');
        const auto letters_end = Mc::ranges::transform(
            keyed, letters.begin(), [](char c) { return (char)(c - 32); }, &std::pair<int, char>::second);
        TEST_ASSERT(letters == "ADEC" && letters_end == letters.end(), "ranges::transform with a projection");
        Mc::ranges::fill(letters, 'z');
        TEST_ASSERT(letters == "zzzz", "ranges::fill");
    }

    TEST_SECTION("comparisons");
    {
        constexpr std::string_view hay = "the quick brown fox", needle = "brown", missing = "brawn";
        TEST_ASSERT(Mc::search(hay.begin(), hay.end(), needle.begin(), needle.end()) - hay.begin() == 10, "search");
        TEST_ASSERT(Mc::search(hay.begin(), hay.end(), missing.begin(), missing.end()) == hay.end(),
                    "search misses an absent needle");
        constexpr std::string_view a = "abc", b = "abd", c = "ab";
        TEST_ASSERT(Mc::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end()), "lexicographical_compare");
        TEST_ASSERT(!Mc::lexicographical_compare(a.begin(), a.end(), c.begin(), c.end()),
                    "lexicographical_compare puts a prefix first");
        TEST_ASSERT(
            Mc::equal(a.begin(), a.end(), a.begin(), a.end()) && !Mc::equal(a.begin(), a.end(), c.begin(), c.end()),
            "equal");
        static_assert(Mc::is_sorted(c.begin(), c.end()));
    }

    TEST_SECTION("same results as std");
    {
        // only results std fully specifies: no order among equal elements unless the algorithm is stable
        bool sorts = true, selects = true, searches = true, modifies = true, sets = true, heaps = true;
        const auto by_key = [](const auto &a, const auto &b) { return a.first < b.first; };
        const auto even = [](int x) { return x % 2 == 0; };
        for(const auto &in : inputs) {
            const auto n = (std::ptrdiff_t)in.size();
            const auto same = [&in](auto ours, auto theirs) {
                auto a = in, b = in;
                ours(a);
                theirs(b);
                return a == b;
            };
            std::vector<int> sorted = in;
            std::sort(sorted.begin(), sorted.end());

            sorts = sorts && same([&](auto &v) { Mc::sort(v.begin(), v.end(), greater); },
                                  [&](auto &v) { std::sort(v.begin(), v.end(), greater); });
            std::vector<std::pair<int, int>> keyed;
            keyed.reserve(in.size());
            for(int i = 0; i < (int)n; i++) keyed.emplace_back(in[i] % 8, i);
            auto mk = keyed, sk = keyed;
            Mc::stable_sort(mk.begin(), mk.end(), by_key);
            std::stable_sort(sk.begin(), sk.end(), by_key);
            sorts = sorts && mk == sk;
            mk = keyed;
            sk = keyed;
            for(auto *v : {&mk, &sk}) {
                std::stable_sort(v->begin(), v->begin() + n / 2, by_key);
                std::stable_sort(v->begin() + n / 2, v->end(), by_key);
            }
            Mc::inplace_merge(mk.begin(), mk.begin() + n / 2, mk.end(), by_key);
            std::inplace_merge(sk.begin(), sk.begin() + n / 2, sk.end(), by_key);
            sorts = sorts && mk == sk;
            // numbers sort with a quicksort: a comparator that sees only the high bits shows whether equal ones kept
            // their order
            std::vector<i64> mh(in.size()), sh;
            for(int i = 0; i < (int)n; i++) mh[i] = (i64)in[i] * 8192 + i;
            sh = mh;
            const auto high = [](i64 a, i64 b) { return a >> 13 < b >> 13; };
            Mc::stable_sort(mh.begin(), mh.end(), high);
            std::stable_sort(sh.begin(), sh.end(), high);
            sorts = sorts && mh == sh;

            if(n > 0) {
                auto p = in, q = in;
                Mc::partial_sort(p.begin(), p.begin() + n / 3, p.end(), greater);
                std::partial_sort(q.begin(), q.begin() + n / 3, q.end(), greater);
                selects = selects && std::equal(p.begin(), p.begin() + n / 3, q.begin());
                p = in;
                Mc::nth_element(p.begin(), p.begin() + n / 2, p.end(), greater);
                selects = selects && p[n / 2] == sorted[n - 1 - n / 2];
            }
            selects = selects && Mc::min_element(in.begin(), in.end()) == std::min_element(in.begin(), in.end()) &&
                      Mc::max_element(in.begin(), in.end()) == std::max_element(in.begin(), in.end());

            for(const int probe : {-1, 3, 7, 500000, in.empty() ? 0 : in[n / 2], 2000000}) {
                const auto below = [probe](int x) { return x < probe; };
                searches = searches &&
                           Mc::lower_bound(sorted.begin(), sorted.end(), probe) ==
                               std::lower_bound(sorted.begin(), sorted.end(), probe) &&
                           Mc::upper_bound(sorted.begin(), sorted.end(), probe) ==
                               std::upper_bound(sorted.begin(), sorted.end(), probe) &&
                           Mc::binary_search(sorted.begin(), sorted.end(), probe) ==
                               std::binary_search(sorted.begin(), sorted.end(), probe) &&
                           Mc::partition_point(sorted.begin(), sorted.end(), below) ==
                               std::partition_point(sorted.begin(), sorted.end(), below) &&
                           Mc::find(in.begin(), in.end(), probe) == std::find(in.begin(), in.end(), probe) &&
                           Mc::count(in.begin(), in.end(), probe) == std::count(in.begin(), in.end(), probe);
            }
            const auto needle = in.begin() + n / 4, needle_end = needle + Mc::min<std::ptrdiff_t>(3, n - n / 4);
            searches = searches &&
                       Mc::search(in.begin(), in.end(), needle, needle_end) ==
                           std::search(in.begin(), in.end(), needle, needle_end) &&
                       Mc::is_sorted(in.begin(), in.end()) == std::is_sorted(in.begin(), in.end()) &&
                       Mc::lexicographical_compare(in.begin(), in.end(), sorted.begin(), sorted.end()) ==
                           std::lexicographical_compare(in.begin(), in.end(), sorted.begin(), sorted.end()) &&
                       Mc::equal(in.begin(), in.end(), sorted.begin(), sorted.end()) == (in == sorted);

            modifies = modifies &&
                       same([](auto &v) { v.erase(Mc::unique(v.begin(), v.end()), v.end()); },
                            [](auto &v) { v.erase(std::unique(v.begin(), v.end()), v.end()); }) &&
                       same([&](auto &v) { Mc::stable_partition(v.begin(), v.end(), even); },
                            [&](auto &v) { std::stable_partition(v.begin(), v.end(), even); }) &&
                       same([&](auto &v) { Mc::rotate(v.begin(), v.begin() + n / 3, v.end()); },
                            [&](auto &v) { std::rotate(v.begin(), v.begin() + n / 3, v.end()); }) &&
                       same([](auto &v) { Mc::reverse(v.begin(), v.end()); },
                            [](auto &v) { std::reverse(v.begin(), v.end()); });

            // the sorted halves as two sorted inputs that overlap in values
            std::vector<int> left(in.begin(), in.begin() + n / 2), right(in.begin() + n / 2, in.end());
            std::sort(left.begin(), left.end());
            std::sort(right.begin(), right.end());
            const auto both = [](auto ours, auto theirs) {
                std::vector<int> a, b;
                ours(std::back_inserter(a));
                theirs(std::back_inserter(b));
                return a == b;
            };
            sets =
                sets &&
                both([&](auto out) { Mc::merge(left.begin(), left.end(), right.begin(), right.end(), out); },
                     [&](auto out) { std::merge(left.begin(), left.end(), right.begin(), right.end(), out); }) &&
                both([&](auto out) { Mc::set_difference(left.begin(), left.end(), right.begin(), right.end(), out); },
                     [&](auto out) {
                         std::set_difference(left.begin(), left.end(), right.begin(), right.end(), out);
                     }) &&
                both([&](auto out) { Mc::set_union(left.begin(), left.end(), right.begin(), right.end(), out); },
                     [&](auto out) { std::set_union(left.begin(), left.end(), right.begin(), right.end(), out); }) &&
                Mc::includes(sorted.begin(), sorted.end(), left.begin(), left.end()) &&
                Mc::includes(left.begin(), left.end(), right.begin(), right.end()) ==
                    std::includes(left.begin(), left.end(), right.begin(), right.end());

            auto h = in;
            Mc::make_heap(h.begin(), h.end());
            heaps = heaps && std::is_heap(h.begin(), h.end());
            Mc::sort_heap(h.begin(), h.end());
            heaps = heaps && h == sorted;
        }
        TEST_ASSERT(sorts, "sort, stable_sort and inplace_merge match std");
        TEST_ASSERT(selects, "partial_sort, nth_element, min_element and max_element match std");
        TEST_ASSERT(searches, "the searches and comparisons match std");
        TEST_ASSERT(modifies, "unique, stable_partition, rotate and reverse match std");
        TEST_ASSERT(sets, "merge and the set operations match std");
        TEST_ASSERT(heaps, "make_heap builds a heap std accepts and sort_heap sorts it");
    }

    TEST_SECTION("adaptive sorting");
    {
        // comparisons per element on 5000 elements: sort and stable_sort recognize sorted, reversed and equal input
        constexpr int n = 5000;
        std::vector<int> sorted(n), reversed(n), flat(n, 3);
        for(int i = 0; i < n; i++) {
            sorted[i] = i;
            reversed[i] = n - i;
        }
        const auto per_element = [](auto algorithm, std::vector<int> v) {
            i64 count = 0;
            algorithm(v, [&count](int a, int b) {
                count++;
                return a < b;
            });
            return Mc::is_sorted(v.begin(), v.end()) ? (double)count / (double)v.size() : 1e9;
        };
        const auto run_sort = [](auto &v, auto comp) { Mc::sort(v.begin(), v.end(), comp); };
        const auto run_stable_sort = [](auto &v, auto comp) { Mc::stable_sort(v.begin(), v.end(), comp); };
        for(const auto *in : {&sorted, &reversed, &flat}) {
            TEST_ASSERT(per_element(run_sort, *in) < 4, "sort is linear on sorted, reversed and equal input");
            TEST_ASSERT(per_element(run_stable_sort, *in) < 1.01,
                        "stable_sort is linear on sorted, reversed and equal input");
        }
        i64 count = 0;
        auto s = sorted;
        Mc::nth_element(s.begin(), s.begin() + n / 3, s.end(), [&count](int a, int b) {
            count++;
            return a < b;
        });
        TEST_ASSERT(count < 3 * (i64)n && s == sorted, "nth_element is linear on sorted input");

        // runs that hold equal elements, descending ones among them, keep the order of those
        bool stable_ok = true;
        for(const auto &in : inputs) {
            std::vector<std::pair<int, int>> mk, sk;
            mk.reserve(in.size());
            for(int i = 0; i < (int)in.size(); i++) mk.emplace_back(in[i], i);
            sk = mk;
            const auto by_key = [](const auto &a, const auto &b) { return a.first < b.first; };
            Mc::stable_sort(mk.begin(), mk.end(), by_key);
            std::stable_sort(sk.begin(), sk.end(), by_key);
            stable_ok = stable_ok && mk == sk;
        }
        TEST_ASSERT(stable_ok, "stable_sort keeps the order of equal elements in natural runs");
    }

    TEST_SECTION("merges, selections and rotations of every size");
    {
        const auto by_key = [](const auto &a, const auto &b) { return a.first < b.first; };
        bool merges = true, partial = true, nth = true;
        for(const auto &in : inputs) {
            const auto n = (std::ptrdiff_t)in.size();
            std::vector<int> sorted = in;
            std::sort(sorted.begin(), sorted.end());
            for(const std::ptrdiff_t split : {(std::ptrdiff_t)1, n / 64, n / 3, n - n / 64, n - 1}) {
                if(split < 0 || split > n) continue;
                std::vector<std::pair<int, int>> mk;
                mk.reserve(in.size());
                for(int i = 0; i < (int)n; i++) mk.emplace_back(in[i] % 64, i);
                std::stable_sort(mk.begin(), mk.begin() + split, by_key);
                std::stable_sort(mk.begin() + split, mk.end(), by_key);
                auto sk = mk;
                Mc::inplace_merge(mk.begin(), mk.begin() + split, mk.end(), by_key);
                std::inplace_merge(sk.begin(), sk.begin() + split, sk.end(), by_key);
                merges = merges && mk == sk;
            }
            if(n == 0) continue;
            for(const std::ptrdiff_t k : {(std::ptrdiff_t)1, n / 16, n / 8, n / 8 + 1, n / 2, n - 1, n}) {
                if(k < 1 || k > n) continue;
                auto p = in;
                Mc::partial_sort(p.begin(), p.begin() + k, p.end());
                partial = partial && std::equal(p.begin(), p.begin() + k, sorted.begin()) && same_values(p, in);
            }
            for(const std::ptrdiff_t pos : {(std::ptrdiff_t)0, n / 3, n - 1}) {
                auto q = in;
                Mc::nth_element(q.begin(), q.begin() + pos, q.end());
                bool split_ok = q[pos] == sorted[pos] && same_values(q, in);
                for(std::ptrdiff_t i = 0; i < n; i++)
                    split_ok = split_ok && (i < pos ? q[i] <= q[pos] : q[i] >= q[pos]);
                nth = nth && split_ok;
            }
        }
        TEST_ASSERT(merges, "inplace_merge matches std for lopsided splits");
        TEST_ASSERT(partial, "partial_sort picks the smallest elements in order for any count");
        TEST_ASSERT(nth, "nth_element places any position");

        bool rotations = true;
        for(int n = 0; n <= 40; n++) {
            for(int mid = 0; mid <= n; mid++) {
                std::vector<int> a(n);
                std::vector<std::string> s(n);
                for(int i = 0; i < n; i++) {
                    a[i] = i;
                    s[i] = std::to_string(i) + std::string(20, 'x');
                }
                auto b = a;
                auto t = s;
                const auto ra = Mc::rotate(a.begin(), a.begin() + mid, a.end());
                const auto rb = std::rotate(b.begin(), b.begin() + mid, b.end());
                Mc::rotate(s.begin(), s.begin() + mid, s.end());
                std::rotate(t.begin(), t.begin() + mid, t.end());
                rotations = rotations && a == b && ra - a.begin() == rb - b.begin() && s == t;
            }
        }
        TEST_ASSERT(rotations, "rotate matches std at every split");

        // lengths on both sides of where memmove takes over, also onto an overlapping range that starts first
        bool copies = true;
        for(int n = 0; n <= 300; n++) {
            std::vector<int> src(n), dst(n + 8, -1), shift(n + 5);
            for(int i = 0; i < n; i++) src[i] = i * 7;
            for(int i = 0; i < n + 5; i++) shift[i] = i;
            copies = copies && Mc::copy(src.begin(), src.end(), dst.begin() + 3) == dst.begin() + 3 + n &&
                     std::equal(src.begin(), src.end(), dst.begin() + 3);
            Mc::copy_n(shift.begin() + 5, n, shift.begin());
            for(int i = 0; i < n; i++) copies = copies && shift[i] == i + 5;
            const std::string bytes(n, 'a');
            std::string out;
            Mc::copy(bytes.begin(), bytes.end(), std::back_inserter(out));
            copies = copies && out == bytes;
        }
        TEST_ASSERT(copies, "copy and copy_n of any length, also onto an overlapping range that starts first");
    }

    TEST_SECTION("partitions and searches");
    {
        const auto even = [](int x) { return x % 2 == 0; };
        bool partitions = true;
        for(const auto &in : inputs) {
            auto p = in;
            const auto split = Mc::partition(p.begin(), p.end(), even);
            partitions = partitions && Mc::all_of(p.begin(), split, even) && Mc::none_of(split, p.end(), even) &&
                         same_values(p, in);
            auto a = in, b = in;
            const auto sa = Mc::stable_partition(a.begin(), a.end(), even);
            const auto sb = std::stable_partition(b.begin(), b.end(), even);
            partitions = partitions && a == b && sa - a.begin() == sb - b.begin();
        }
        TEST_ASSERT(partitions, "partition and stable_partition split every input");

        // small alphabets, so that partial matches are common
        Lcg rng{777};
        bool searches = true;
        const auto ieq = [](char x, char y) { return (x | 0x20) == (y | 0x20); };
        for(int len = 0; len <= 60; len++) {
            std::string hay(len, 'a');
            for(auto &c : hay) c = "aAbB"[rng.next(4)];
            for(int needle_len = 1; needle_len <= 5; needle_len++) {
                std::string needle(needle_len, 'a');
                for(auto &c : needle) c = "aAbB"[rng.next(4)];
                searches = searches &&
                           Mc::search(hay.begin(), hay.end(), needle.begin(), needle.end()) ==
                               std::search(hay.begin(), hay.end(), needle.begin(), needle.end()) &&
                           Mc::search(hay.begin(), hay.end(), needle.begin(), needle.end(), ieq) ==
                               std::search(hay.begin(), hay.end(), needle.begin(), needle.end(), ieq);
            }
        }
        TEST_ASSERT(searches, "search matches std with and without a predicate");
    }

    TEST_SECTION("blocked comparisons");
    {
        // the loops over whole blocks in find, equal, lexicographical_compare, is_sorted, min_element and max_element,
        // with a single different element at every position around the block sizes
        bool ok = true;
        const auto check = [&ok]<typename T>(T base, T other) {
            for(int n = 0; n <= 70; n++) {
                const std::vector<T> a(n, base);
                for(int pos = 0; pos <= n; pos++) {
                    std::vector<T> b = a;
                    if(pos < n) b[pos] = other;
                    const std::vector<T> longer = [&] {
                        auto l = b;
                        l.push_back(base);
                        return l;
                    }();
                    ok = ok && Mc::find(b.begin(), b.end(), other) == std::find(b.begin(), b.end(), other);
                    ok = ok && Mc::equal(a.begin(), a.end(), b.begin(), b.end()) == (pos == n) &&
                         !Mc::equal(b.begin(), b.end(), longer.begin(), longer.end()) &&
                         Mc::equal(b.begin(), b.end(), longer.begin()) && Mc::ranges::equal(b, b);
                    ok = ok &&
                         Mc::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end()) ==
                             std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end()) &&
                         Mc::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end()) ==
                             std::lexicographical_compare(b.begin(), b.end(), a.begin(), a.end()) &&
                         Mc::lexicographical_compare(b.begin(), b.end(), longer.begin(), longer.end()) ==
                             std::lexicographical_compare(b.begin(), b.end(), longer.begin(), longer.end());
                    ok = ok && Mc::is_sorted(b.begin(), b.end()) == std::is_sorted(b.begin(), b.end());
                    ok = ok && Mc::min_element(b.begin(), b.end()) == std::min_element(b.begin(), b.end()) &&
                         Mc::max_element(b.begin(), b.end()) == std::max_element(b.begin(), b.end());
                }
            }
        };
        check((u8)1, (u8)2);
        check((u8)2, (u8)1);
        check((i32)5, (i32)-3);
        check((i32)-3, (i32)5);
        check((i64)1 << 40, (i64)7);
        check(1.5f, -2.f);
        const std::array<int, 2> targets{};
        check(&targets[1], &targets[0]);
        TEST_ASSERT(ok, "the blocked loops match std at every position");
    }
}

void StdTest::testUniquePtr() {
    TEST_SECTION("unique_ptr ownership");
    {
        int deleted = 0;
        {
            Mc::unique_ptr<Derived> p = Mc::make_unique<Derived>(&deleted);
            Mc::unique_ptr<Derived> q = std::move(p);
            TEST_ASSERT(!p && p == nullptr && q && q != nullptr, "moving leaves the source empty");
            TEST_ASSERT_EQ(deleted, 0, "moving deletes nothing");
            Mc::unique_ptr<Base> base = std::move(q);
            TEST_ASSERT(!q && base, "a derived type moves into a pointer to its base");
        }
        TEST_ASSERT_EQ(deleted, 1, "going out of scope deletes once, through the base");

        auto p = Mc::make_unique<Derived>(&deleted);
        p = Mc::make_unique<Derived>(&deleted);
        TEST_ASSERT_EQ(deleted, 2, "assigning deletes the old object");
        p.reset(new Derived(&deleted));
        TEST_ASSERT_EQ(deleted, 3, "reset deletes the old object");
        Derived *raw = p.release();
        TEST_ASSERT(!p && deleted == 3, "release gives the object away");
        p.reset(raw);
        p = nullptr;
        TEST_ASSERT(!p && deleted == 4, "assigning null deletes");
        p.reset();
        TEST_ASSERT_EQ(deleted, 4, "resetting an empty one does nothing");

        std::vector<Mc::unique_ptr<Derived>> many;
        for(int i = 0; i < 100; i++) many.push_back(Mc::make_unique<Derived>(&deleted));
        TEST_ASSERT_EQ(deleted, 4, "a growing vector moves its elements");
        many.clear();
        TEST_ASSERT_EQ(deleted, 104, "clearing the vector deletes them all");

        auto a = Mc::make_unique<int>(1), b = Mc::make_unique<int>(2);
        const int *const first = a.get();
        swap(a, b);
        TEST_ASSERT(*a == 2 && *b == 1 && b.get() == first, "swap exchanges the objects");
        TEST_ASSERT(a == a && a != b && ((a < b) == (a.get() < b.get())), "comparing compares the addresses");
        TEST_ASSERT_EQ(Owner{}.held->value, 7, "a type that is incomplete where the member is declared");
    }

    TEST_SECTION("unique_ptr reset order");
    {
        struct Watcher {
            Mc::unique_ptr<Watcher> *owner;
            bool *sawItself;
            ~Watcher() { *this->sawItself |= this->owner->get() == this; }
        };
        bool sawItself = false;
        Mc::unique_ptr<Watcher> p;
        p.reset(new Watcher{&p, &sawItself});
        p.reset(new Watcher{&p, &sawItself});
        p.reset();
        TEST_ASSERT(!sawItself, "reset replaces the pointer before deleting");
    }

    TEST_SECTION("unique_ptr arrays and deleters");
    {
        auto zeroed = Mc::make_unique<int[]>(64);
        int sum = 0;
        for(int i = 0; i < 64; i++) sum += zeroed[i];
        TEST_ASSERT_EQ(sum, 0, "make_unique zeroes an array");
        auto raw = Mc::make_unique_for_overwrite<int[]>(4);
        raw[3] = 5;
        TEST_ASSERT_EQ(raw[3], 5, "make_unique_for_overwrite makes an array");

        int deleted = 0;
        {
            const CountingDeleter counting{&deleted};
            Mc::unique_ptr<int, CountingDeleter> p{new int{3}, counting};
            Mc::unique_ptr<int, CountingDeleter> q = std::move(p);
            TEST_ASSERT(q.get_deleter().deleted == &deleted && deleted == 0, "the deleter moves along");
            const Mc::unique_ptr<int, CountingDeleter> none{nullptr, counting};
        }
        TEST_ASSERT_EQ(deleted, 1, "the deleter runs once, and not for null");
        const Mc::unique_ptr<int, Function> withFunction{new int{4}, [](int *p) { delete p; }};
        TEST_ASSERT_EQ(*withFunction, 4, "a function as the deleter");
        const Mc::unique_ptr<void, VoidFunction> opaque{new int{6}, [](void *p) { delete static_cast<int *>(p); }};
        TEST_ASSERT_EQ(*static_cast<int *>(opaque.get()), 6, "a pointer to void");
    }
}

void StdTest::testSpan() {
    TEST_SECTION("span");
    std::vector<int> v(10);
    for(int i = 0; i < 10; i++) v[i] = i;
    const std::span<const int> expected{v};
    const Mc::span<const int> s{v};
    const auto same = [](Mc::span<const int> a, std::span<const int> b) {
        return a.data() == b.data() && a.size() == b.size() && a.size_bytes() == b.size_bytes() &&
               a.empty() == b.empty() && std::equal(a.begin(), a.end(), b.begin(), b.end()) &&
               std::equal(a.rbegin(), a.rend(), b.rbegin(), b.rend());
    };
    bool parts = true;
    for(uSz n = 0; n <= v.size(); n++) {
        parts = parts && same(s.first(n), expected.first(n)) && same(s.last(n), expected.last(n)) &&
                same(s.subspan(n), expected.subspan(n));
        for(uSz m = 0; m <= v.size() - n; m++) parts = parts && same(s.subspan(n, m), expected.subspan(n, m));
    }
    TEST_ASSERT(parts, "first, last and subspan of every size match std");
    TEST_ASSERT(same(s, expected) && same({v.data() + 2, v.data() + 5}, expected.subspan(2, 3)), "from two pointers");
    TEST_ASSERT(s.front() == 0 && s.back() == 9 && s[4] == 4, "element access");
    TEST_ASSERT(Mc::span<int>{}.empty() && Mc::span<int>{}.data() == nullptr, "an empty one");

    const Mc::span<int> writable{v};
    writable[3] = 33;
    for(int &i : writable.subspan(8)) i = -1;
    TEST_ASSERT(v[3] == 33 && v[8] == -1 && v[9] == -1, "writing through a span");
}

void StdTest::testRingBuffer() {
    TEST_SECTION("RingBuffer");
    static_assert(std::forward_iterator<Mc::RingBuffer<int>::iterator>);
    static_assert(std::forward_iterator<Mc::RingBuffer<int>::const_iterator>);

    // long enough to not fit into the small string buffer
    const auto text = [](int i) { return "a string on the heap, number " + std::to_string(i); };
    const auto same = [](const Mc::RingBuffer<std::string> &a, const std::deque<std::string> &b) {
        if(a.size() != b.size() || a.empty() != b.empty()) return false;
        for(uSz i = 0; i < b.size(); i++) {
            if(a[i] != b[i]) return false;
        }
        return std::equal(a.begin(), a.end(), b.begin(), b.end()) &&
               (b.empty() || (a.front() == b.front() && a.back() == b.back()));
    };

    Mc::RingBuffer<std::string> ring;
    std::deque<std::string> expected;
    TEST_ASSERT(same(ring, expected), "an empty one");

    // grows and shrinks over and over, so that it wraps around and grows while wrapped
    Lcg rng{99};
    bool matches = true;
    for(int i = 0; i < 5000; i++) {
        const bool growing = (i / 250) % 2 == 0;
        if(expected.empty() || rng.next(10) < (growing ? 7u : 3u)) {
            ring.push_back(text(i));
            expected.push_back(text(i));
        } else {
            ring.pop_front();
            expected.pop_front();
        }
        matches = matches && same(ring, expected);
    }
    TEST_ASSERT(matches, "pushes and pops match std::deque");

    bool newest = true;
    for(int i = 0; i < 100; i++) {
        ring.push_back(text(i));
        while(ring.size() > 5) ring.pop_front();
        newest = newest && ring.size() == 5 && ring.back() == text(i) && (i < 4 || ring.front() == text(i - 4));
    }
    TEST_ASSERT(newest, "popping the front while there are too many keeps the newest");

    Mc::RingBuffer<std::string> own;
    own.push_back(text(0));
    for(int i = 0; i < 100; i++) own.push_back(own.front());
    TEST_ASSERT(Mc::ranges::all_of(own, [&](const std::string &s) { return s == text(0); }),
                "adding one of its own elements while growing");

    Mc::RingBuffer<std::string> moved{std::move(own)};
    TEST_ASSERT(moved.size() == 101 && own.empty(), "moving takes the elements");
    own.push_back(text(1));
    moved = std::move(own);
    TEST_ASSERT(moved.size() == 1 && moved.front() == text(1) && own.empty(), "assigning replaces the elements");
    for(std::string &s : moved) s = text(2);
    TEST_ASSERT(moved[0] == text(2), "writing through an iterator");
    moved.clear();
    moved.push_back(text(3));
    TEST_ASSERT(moved.size() == 1 && moved.back() == text(3), "adding after clearing");

    int deleted = 0;
    {
        Mc::RingBuffer<Mc::unique_ptr<Derived>> owners;
        for(int i = 0; i < 20; i++) owners.push_back(Mc::make_unique<Derived>(&deleted));
        TEST_ASSERT_EQ(deleted, 0, "growing deletes nothing");
        for(int i = 0; i < 5; i++) owners.pop_front();
        TEST_ASSERT_EQ(deleted, 5, "popping deletes the front");
        for(int i = 0; i < 30; i++) owners.emplace_back(new Derived(&deleted));
        TEST_ASSERT_EQ(deleted, 5, "growing while wrapped deletes nothing");
    }
    TEST_ASSERT_EQ(deleted, 50, "going out of scope deletes the rest once");
}

}  // namespace Mc::Tests
