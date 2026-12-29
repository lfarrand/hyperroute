// SPDX-License-Identifier: AGPL-3.0-or-later
// Item 212. Internal, opt-in comparisons against the router's own cells.
#pragma once
#include "kr/geometry.hpp"

#include <atomic>
#include <cstdint>
#include <new>
#include <span>
#include <vector>

namespace kr::raster {

struct Audit {
    bool request_metal = true;
    std::atomic<std::size_t> stamps{}, zones{}, labels{}, distances{}, cpu_cells{};
};

// The vector owns the entire last page. Metal borrows it until waitUntilCompleted.
// Use the same allocator in every translation unit, including CPU-only callers.
constexpr std::size_t page = 16384;
constexpr std::size_t rounded(std::size_t bytes) { return (bytes + page - 1) / page * page; }

template<class T>
struct Pages {
    using value_type = T;
    Pages() = default;
    template<class U> Pages(const Pages<U>&) noexcept {}
    T* allocate(std::size_t n) {
        if (n > (SIZE_MAX - page + 1) / sizeof(T)) throw std::bad_array_new_length();
        return static_cast<T*>(::operator new(rounded(n * sizeof(T)), std::align_val_t{page}));
    }
    void deallocate(T* p, std::size_t) noexcept { ::operator delete(p, std::align_val_t{page}); }
    bool operator==(const Pages&) const = default;
};
template<class T> using Table = std::vector<T, Pages<T>>;
using Mask = Table<std::uint8_t>;

struct Grid {
    int nx, ny;
    Vec2 first;  // centre, not the lower left corner
    double pitch;
};

// Strict distance < clearance for copper. Zone rings use even-odd crossings,
// except that the plane planner includes all four edges of a rectangle.
enum class Test : unsigned { Clearance, Ring, Closed };
Mask mask(Audit&, Grid, const Shape&, Test, double clearance = 0);
// Stop the experiment before a divergent cell can change a route.
bool checked(bool candidate, bool reference);
struct Islands {
    std::vector<int> ids, sizes;
    int main = -1, count = 0;
    void check(const std::vector<int>& expected_ids, const std::vector<int>& expected_sizes,
               int expected_main, int expected_count) const;
};
Islands canonical(std::span<const int> parent);
Islands cpu_islands(int nx, int ny, std::span<const std::uint8_t> surviving);
Islands islands(Audit&, int nx, int ny, std::span<const std::uint8_t> surviving);
// Zero at seeds. UINT64_MAX everywhere if there are no seeds.
Table<std::uint64_t> edt(Audit&, int nx, int ny, std::span<const std::uint8_t> seeds);

// Private kernel ABI. Coordinates relative to the first centre in exact binary units.
struct Point { std::int32_t x, y; };
struct Params { unsigned nx, ny, pitch, radius, vertices, polygon, test; };
bool metal_mask(const Params&, const Table<Point>&, Mask&);
bool metal_union(unsigned nx, Table<int>&);
bool metal_edt(unsigned nx, unsigned ny, Table<std::uint64_t>&);
}  // namespace kr::raster
