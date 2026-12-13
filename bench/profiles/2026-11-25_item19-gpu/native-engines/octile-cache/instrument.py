# SPDX-License-Identifier: AGPL-3.0-or-later
"""Enable an isolated native experiment for the fine-search goal-box octile heuristic."""
import argparse
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    search = args.source / "src/router_search.cpp"
    cmake = args.source / "CMakeLists.txt"
    source = search.read_text()
    marker = "namespace kr::grid_router {\n"
    original = """        const double mn = static_cast<double>(dx < dy ? dx : dy);
        const double mx = static_cast<double>(dx < dy ? dy : dx);
        return static_cast<float>((mx - mn + mn * kSqrt2) * hw);"""
    capture = "    auto octile_h = [tx0, ty0, tx1, ty1, hw](int x, int y) {"
    if any(source.count(s) != 1 for s in (marker, original, capture)) or "HR_OCTILE_CACHE" in source:
        raise ValueError("unexpected source or instrumentation already applied")
    source = source.replace(marker, marker + r"""
#ifdef HR_OCTILE_CACHE
namespace {
constexpr unsigned octile_side = 64;

float exact_octile(int dx, int dy, double weight) {
    const double mn = static_cast<double>(dx < dy ? dx : dy);
    const double mx = static_cast<double>(dx < dy ? dy : dx);
    return static_cast<float>((mx - mn + mn * kSqrt2) * weight);
}

struct OctileCache {
    bool initialized = false;
    std::uint64_t weight_bits{};
    float distance[octile_side][octile_side];

    void prepare(double weight) {
        const auto bits = std::bit_cast<std::uint64_t>(weight);
        if (initialized && weight_bits == bits) return;
        for (unsigned y = 0; y < octile_side; ++y)
            for (unsigned x = 0; x < octile_side; ++x)
                distance[y][x] = exact_octile(x, y, weight);
        weight_bits = bits;
        initialized = true;
    }

#ifdef HR_OCTILE_AUDIT
    unsigned long long hits{}, misses{};
    ~OctileCache() {
        std::fprintf(stderr, "octile cache hits=%llu fallback=%llu\n", hits, misses);
    }
#endif
};

thread_local OctileCache octile_cache;
} // namespace
#endif
""").replace('#include "router_internal.hpp"', '''#include "router_internal.hpp"

#ifdef HR_OCTILE_CACHE
#include <bit>
#include <cstdint>
#ifdef HR_OCTILE_AUDIT
#include <cstdio>
#include <cstdlib>
#endif
#endif''').replace(capture, '''#ifdef HR_OCTILE_CACHE
    auto& cache = octile_cache;
    cache.prepare(hw);
    auto octile_h = [tx0, ty0, tx1, ty1, hw, &cache](int x, int y) {
#else
''' + capture + '''
#endif''').replace(original, """#ifdef HR_OCTILE_CACHE
        if (static_cast<unsigned>(dx | dy) < octile_side) {
            const float result = cache.distance[dy][dx];
#ifdef HR_OCTILE_AUDIT
            ++cache.hits;
            if (std::bit_cast<std::uint32_t>(result) !=
                std::bit_cast<std::uint32_t>(exact_octile(dx, dy, hw))) std::abort();
#endif
            return result;
        }
#ifdef HR_OCTILE_AUDIT
        ++cache.misses;
#endif
        return exact_octile(dx, dy, hw);
#else
""" + original + """
#endif""")
    search.write_text(source)
    with cmake.open("a") as out:
        out.write("""
option(HR_OCTILE_CACHE "Experimental fine-search goal-box distance lookup" OFF)
option(HR_OCTILE_AUDIT "Audit cached distances against the scalar expression" OFF)
if(HR_OCTILE_CACHE)
  set_property(SOURCE src/router_search.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_OCTILE_CACHE)
  if(HR_OCTILE_AUDIT)
    set_property(SOURCE src/router_search.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_OCTILE_AUDIT)
  endif()
endif()
""")


if __name__ == "__main__":
    main()
