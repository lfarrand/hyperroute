// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit and integration tests for 2-level 32x32 tile-paged per-worker A* scratch (plan item 75, Step MC3).
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "heuristic.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "page_alloc.hpp"
#include "paged_grid.hpp"
#include "route_checks.hpp"

using namespace kr;
using kr::detail::FineBackwardHeuristic;
using kr::detail::kTileCells;
using kr::detail::kTileMask;
using kr::detail::kTileShift;
using kr::detail::kTileSize;
using kr::detail::kTileStep;
using kr::detail::PagedGrid2D;
using kr::detail::PagedGrid3D;
using kr::detail::PagedScratchInput;
using kr::detail::PagedScratchPlan;
using kr::detail::PagePool;
using kr::detail::plan_paged_scratch;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

struct alignas(16) TestNode {
    float g = 0.0f;
    int32_t parent = -1;
    uint32_t seen = 0;
    uint8_t dir = 9;
    uint8_t flags = 0;
    uint8_t since_via = 255;
    uint8_t pad = 0;
};
static_assert(sizeof(TestNode) == 16);

struct alignas(8) TestSite {
    uint32_t seen = 0;
    uint16_t occ = 0;
    uint8_t own = 0;
    uint8_t own_stamp = 0;
};
static_assert(sizeof(TestSite) == 8);

RouterOptions test_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string session_str(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "paged", "paged.dsn");
    return os.str();
}

void check_sound(const Board& b, const RouteResult& r) {
    CHECK(verify_routes(b, r, test_opts()).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    int complete = 0;
    for (std::size_t n = 0; n < r.nets.size(); ++n) {
        if (r.nets[n].complete() && r.nets[n].connections > 0) {
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
            ++complete;
        }
    }
    CHECK(complete > 0);
}

Board multiclass_board() {
    BoardSpec s;
    s.w = 30000;
    s.h = 18000;
    s.layers = 2;
    s.classes =
        "    (class power \"PWR0\" \"PWR1\" (circuit (use_via \"Via[0-1]_600:300_um\")) "
        "(rule (width 500) (clearance 250)))\n";
    // 16 disjoint 2-pin nets across two net classes plus 2 crossing nets on dedicated pads
    // (18 routable nets total) so 16-thread determinism tests genuinely exercise 16 workers.
    int k = 0;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            const std::string a = "A" + std::to_string(k);
            const std::string b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 2000.0 + col * 6500.0, 2000.0 + row * 4000.0});
            s.comps.push_back({"TP1", b, 5500.0 + col * 6500.0, 3200.0 + row * 4000.0});
            const std::string name = k < 2 ? ("PWR" + std::to_string(k)) : ("N" + std::to_string(k));
            s.nets.push_back({name, {a + "-1", b + "-1"}});
            ++k;
        }
    }
    s.comps.push_back({"TP1", "C0", 2000.0, 16500.0});
    s.comps.push_back({"TP1", "D0", 27500.0, 16500.0});
    s.nets.push_back({"CROSS0", {"C0-1", "D0-1"}});
    s.comps.push_back({"TP1", "C1", 27500.0, 1200.0});
    s.comps.push_back({"TP1", "D1", 2000.0, 15200.0});
    s.nets.push_back({"CROSS1", {"C1-1", "D1-1"}});
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("paged_grid: lazy allocation preserves default values and allocates zero pages on reads", "[paged_grid]") {
    PagedGrid3D<TestNode> g3;
    CHECK(g3.empty());
    g3.init(4, 100, 75);
    CHECK_FALSE(g3.empty());
    CHECK(g3.tx() == 4);
    CHECK(g3.ty() == 3);
    CHECK(g3.tiles_per_layer() == 12);
    CHECK(g3.total_tiles() == 48);
    CHECK(g3.allocated_tiles() == 0);
    CHECK(g3.slab_bytes() == 0);

    // Read-only accessors never materialize tiles and return exact default-initialized T{}.
    for (int l = 0; l < 4; ++l) {
        CHECK(g3.try_get(l, 0, 0) == nullptr);
        CHECK(g3.try_get_mut(l, 99, 74) == nullptr);
        const TestNode& def = g3.get(l, 50, 40);
        CHECK(def.g == 0.0f);
        CHECK(def.parent == -1);
        CHECK(def.seen == 0u);
        CHECK(def.dir == 9u);
        CHECK(def.flags == 0u);
        CHECK(def.since_via == 255u);
        const std::size_t tid2d = g3.tile_id_2d(50, 40);
        const std::size_t off = PagedGrid3D<TestNode>::tile_off(50, 40);
        CHECK(g3.try_get_mut_at_tile(l, tid2d, off) == nullptr);
        CHECK(g3.get_at_tile(l, tid2d, off).parent == -1);
    }
    CHECK(g3.get_idx(static_cast<std::size_t>(2) * 100 * 75 + 33 * 100 + 67).since_via == 255u);
    CHECK(g3.try_get_mut_idx(static_cast<std::size_t>(2) * 100 * 75 + 33 * 100 + 67) == nullptr);
    CHECK(g3.allocated_tiles() == 0);
    CHECK(g3.slab_bytes() == 0);

    // Mutating a single cell allocates exactly one tile and preserves non-zero defaults elsewhere in it.
    TestNode& w = g3.mut(2, 67, 33);
    w.g = 42.5f;
    w.parent = 1234;
    w.seen = 7u;
    w.flags = 0x15u;
    CHECK(g3.allocated_tiles() == 1);
    CHECK(g3.peak_tiles() == 1);
    CHECK(g3.get(2, 67, 33).g == 42.5f);
    CHECK(g3.get(2, 67, 33).parent == 1234);
    CHECK(g3.get(2, 66, 33).parent == -1);
    CHECK(g3.get(2, 66, 33).dir == 9u);
    CHECK(g3.get(2, 66, 33).since_via == 255u);
    const std::size_t lin = (static_cast<std::size_t>(2) * 75 + 33) * 100 + 67;
    CHECK(g3.get_idx(lin).seen == 7u);
    CHECK(g3.get_idx(lin).flags == 0x15u);

    // Same lazy guarantees for PagedGrid2D.
    PagedGrid2D<TestSite> g2;
    g2.init(100, 75);
    CHECK(g2.total_tiles() == 12);
    CHECK(g2.try_get(67, 33) == nullptr);
    CHECK(g2.get(67, 33).seen == 0u);
    CHECK(g2.get_idx(33 * 100 + 67).occ == 0u);
    CHECK(g2.try_get_mut_idx(33 * 100 + 67) == nullptr);
    CHECK(g2.allocated_tiles() == 0);

    g2.mut_idx(33 * 100 + 67).own = 1u;
    CHECK(g2.allocated_tiles() == 1);
    CHECK(g2.get(67, 33).own == 1u);
    CHECK(g2.get(66, 33).own == 0u);
}

TEST_CASE("paged_grid: interior kTileStep and cross-tile boundary 8-neighbor access match coordinates", "[paged_grid]") {
    constexpr int kDx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    constexpr int kDy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
    constexpr int nl = 3, nx = 97, ny = 66;
    PagedGrid3D<TestNode> grid;
    grid.init(nl, nx, ny);

    auto tag = [&](int l, int x, int y) -> uint32_t {
        return static_cast<uint32_t>((l * ny + y) * nx + x + 1);
    };
    for (int l = 0; l < nl; ++l) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                grid.mut(l, x, y).seen = tag(l, x, y);
            }
        }
    }
    CHECK(grid.allocated_tiles() == grid.total_tiles());

    // Verify interior fast path (kTileStep) and tile-boundary cells across every coordinate.
    for (int l = 0; l < nl; ++l) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const int lx = x & kTileMask;
                const int ly = y & kTileMask;
                const bool interior = lx > 0 && lx < kTileMask && ly > 0 && ly < kTileMask;
                const std::size_t off = PagedGrid3D<TestNode>::tile_off(x, y);
                TestNode* tptr = grid.tile_ptr(l, x, y);
                REQUIRE(tptr != nullptr);
                CHECK(tptr[off].seen == tag(l, x, y));
                for (int d = 0; d < 8; ++d) {
                    const int xx = x + kDx[d];
                    const int yy = y + kDy[d];
                    if (xx < 0 || xx >= nx || yy < 0 || yy >= ny) continue;
                    if (interior) {
                        CHECK(tptr[static_cast<std::ptrdiff_t>(off) + kTileStep[d]].seen == tag(l, xx, yy));
                    } else {
                        CHECK(grid.get(l, xx, yy).seen == tag(l, xx, yy));
                    }
                }
            }
        }
    }

    // Generation-wrap style clear via for_each_tile touches all materialized cells.
    grid.for_each_tile([](TestNode* tile, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) tile[i].seen = 0u;
    });
    CHECK(grid.get(0, 0, 0).seen == 0u);
    CHECK(grid.get(2, 96, 65).seen == 0u);
}

TEST_CASE("paged_grid: sparse 1000x1000x4 grid stays under 1 MiB and recycles slabs without leaks", "[paged_grid]") {
    PagedGrid3D<TestNode> grid;
    grid.init(4, 1000, 1000);
    // Flat would be 4,000,000 * 16 B = 64 MiB.
    CHECK(grid.total_tiles() == 4u * 32u * 32u);

    // Touch 100 localized cells (x=500..519 crosses tile boundary 512: 2 tiles/layer * 4 layers = 8 tiles).
    for (int i = 0; i < 100; ++i) {
        const int x = 500 + (i % 20);
        const int y = 500 + (i / 20);
        grid.mut(i % 4, x, y).seen = static_cast<uint32_t>(i + 1);
    }
    CHECK(grid.allocated_tiles() == 8);
    const std::size_t total_mem = grid.slab_bytes() + grid.dir_bytes();
    CHECK(total_mem < 1024u * 1024u);  // < 1 MiB vs 64 MiB flat!

    // Grow across many tiles, verify tile pointers stay valid during slab growth, then recycle.
    TestNode* first_tile_ptr = grid.tile_ptr(0, 500, 500);
    REQUIRE(first_tile_ptr != nullptr);
    for (int ty = 0; ty < 12; ++ty) {
        for (int tx = 0; tx < 12; ++tx) {
            grid.mut(0, tx * kTileSize + 3, ty * kTileSize + 5).seen = 999u;
        }
    }
    CHECK(grid.tile_ptr(0, 500, 500) == first_tile_ptr);  // pointer stability across slab growth
    CHECK(grid.allocated_tiles() >= 144);
    const std::size_t peak_before = grid.peak_tiles();
    const std::size_t slab_bytes_peak = grid.slab_bytes();
    CHECK(slab_bytes_peak > 1024u * 1024u);

    // Recycle retaining at most 512 KiB of warm slabs: excess slabs are released, active tiles reset.
    grid.recycle(512u * 1024u);
    CHECK(grid.allocated_tiles() == 0);
    CHECK(grid.peak_tiles() == peak_before);
    CHECK(grid.recycle_count() == 1);
    CHECK(grid.slab_bytes() <= 512u * 1024u);
    CHECK(grid.slab_bytes() > 0);
    CHECK(grid.try_get(0, 500, 500) == nullptr);
    CHECK(grid.get(0, 500, 500).seen == 0u);
    CHECK(grid.get(0, 500, 500).parent == -1);

    // Reusing retained warm slabs re-initializes recycled cells cleanly without new OS allocations.
    const std::size_t retained = grid.slab_bytes();
    grid.mut(1, 10, 10).seen = 77u;
    CHECK(grid.allocated_tiles() == 1);
    CHECK(grid.slab_bytes() == retained);
    CHECK(grid.get(1, 10, 10).seen == 77u);
    CHECK(grid.get(1, 11, 10).parent == -1);
    CHECK(grid.get(1, 11, 10).seen == 0u);

    // Move construction and assignment transfer ownership cleanly.
    PagedGrid3D<TestNode> moved(std::move(grid));
    CHECK(moved.get(1, 10, 10).seen == 77u);
    CHECK(moved.allocated_tiles() == 1);
    PagedGrid3D<TestNode> assigned;
    assigned.init(1, 32, 32);
    assigned.mut(0, 0, 0).seen = 5u;
    assigned = std::move(moved);
    CHECK(assigned.get(1, 10, 10).seen == 77u);
    assigned.clear_values();
    CHECK(assigned.get(1, 10, 10).seen == 0u);
    CHECK(assigned.get(1, 10, 10).parent == -1);

    // PagedGrid2D sparse footprint, for_each_tile, clear_values, recycle, and move assignment.
    PagedGrid2D<TestSite> g2;
    g2.init(1000, 1000);
    for (int ty = 0; ty < 10; ++ty)
        for (int tx = 0; tx < 10; ++tx) g2.mut(tx * kTileSize + 1, ty * kTileSize + 2).seen = 55u;
    CHECK(g2.allocated_tiles() == 100);
    g2.for_each_tile([](TestSite* tile, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) tile[i].seen = 0u;
    });
    CHECK(g2.get(1, 2).seen == 0u);
    g2.mut(1, 2).occ = 42u;
    g2.clear_values();
    CHECK(g2.get(1, 2).occ == 0u);
    g2.recycle(256u * 1024u);
    CHECK(g2.allocated_tiles() == 0);
    CHECK(g2.recycle_count() == 1);
    CHECK(g2.slab_bytes() <= 256u * 1024u);
    PagedGrid2D<TestSite> g2_assigned;
    g2_assigned = std::move(g2);
    g2_assigned.mut(5, 5).own = 1u;
    CHECK(g2_assigned.get(5, 5).own == 1u);
}

TEST_CASE("paged_grid: flat mode provides contiguous PagePool storage and zero tile overhead", "[paged_grid]") {
    PagePool pool;
    pool.configure(true);
    pool.refuse_for_test(true);
    {
        PagedGrid3D<TestNode> g3;
        g3.init_flat(2, 64, 48, &pool, "nodes");
        CHECK(g3.is_flat());
        CHECK_FALSE(g3.empty());
        REQUIRE(g3.flat_data() != nullptr);
        CHECK(g3.total_tiles() == 2u * 2u * 2u);
        CHECK(g3.allocated_tiles() == 0);
        CHECK(g3.peak_tiles() == 0);
        CHECK(g3.slab_bytes() == 0);
        CHECK(g3.dir_bytes() == 0);
        CHECK(g3.recycle_count() == 0);

        g3.mut(1, 33, 25).seen = 42u;
        const std::size_t lin = (static_cast<std::size_t>(1) * 48 + 25) * 64 + 33;
        CHECK(g3.flat_data()[lin].seen == 42u);
        CHECK(g3.get_idx(lin).seen == 42u);
        CHECK(g3.try_get(1, 33, 25) == g3.flat_data() + lin);
        CHECK(g3.try_get_mut_idx(lin) == g3.flat_data() + lin);
        g3.mut_idx(lin).parent = 99;
        CHECK(g3.get(1, 33, 25).parent == 99);

        // recycle and recycle_warm are no-ops in flat mode.
        g3.recycle(0);
        g3.recycle_warm(0);
        CHECK(g3.get(1, 33, 25).seen == 42u);
        CHECK(g3.recycle_count() == 0);

        // for_each_tile and for_each_initialized_tile visit the full flat buffer.
        std::size_t visited = 0;
        g3.for_each_initialized_tile([&](TestNode* p, std::size_t count) {
            visited += count;
            for (std::size_t i = 0; i < count; ++i) p[i].seen = 0u;
        });
        CHECK(visited == static_cast<std::size_t>(2) * 64 * 48);
        CHECK(g3.get(1, 33, 25).seen == 0u);

        g3.clear_values();
        CHECK(g3.get(1, 33, 25).parent == -1);

        // Move construction and assignment keep flat_data() valid and clear moved-from state.
        g3.mut(0, 5, 6).seen = 77u;
        PagedGrid3D<TestNode> moved(std::move(g3));
        CHECK(moved.is_flat());
        CHECK(moved.get(0, 5, 6).seen == 77u);
        CHECK(g3.flat_data() == nullptr);
        PagedGrid3D<TestNode> assigned;
        assigned = std::move(moved);
        CHECK(assigned.is_flat());
        CHECK(assigned.get(0, 5, 6).seen == 77u);
        CHECK(moved.flat_data() == nullptr);

        // PagedGrid2D flat mode.
        PagedGrid2D<TestSite> g2;
        g2.init_flat(64, 48, &pool, "sites");
        CHECK(g2.is_flat());
        REQUIRE(g2.flat_data() != nullptr);
        g2.mut(12, 34).own = 1u;
        const std::size_t lin2 = static_cast<std::size_t>(34) * 64 + 12;
        CHECK(g2.get_idx(lin2).own == 1u);
        CHECK(g2.try_get(12, 34) == g2.flat_data() + lin2);
        CHECK(g2.try_get_mut_idx(lin2) == g2.flat_data() + lin2);
        g2.recycle_warm(0);
        CHECK(g2.get(12, 34).own == 1u);
        g2.for_each_initialized_tile([](TestSite* p, std::size_t count) {
            for (std::size_t i = 0; i < count; ++i) p[i].seen = 3u;
        });
        CHECK(g2.get(0, 0).seen == 3u);
        g2.clear_values();
        CHECK(g2.get(0, 0).seen == 0u);
        CHECK(g2.get(12, 34).own == 0u);
    }
    CHECK(pool.stats().bytes == 0);
}

TEST_CASE("paged_grid: recycle_warm skips zero-fill and avoids OS slab churn within retain cap", "[paged_grid]") {
    PagedGrid3D<TestNode> g;
    g.init(2, 512, 512);
    // Touch 20 tiles (crosses multiple slabs: 4 + 8 + 16 = 28 tiles allocated in 3 slabs = 448 KiB).
    for (int t = 0; t < 20; ++t) {
        g.mut(0, (t % 16) * kTileSize + 1, (t / 16) * kTileSize + 2).seen = static_cast<uint32_t>(100 + t);
    }
    const std::size_t slabs_before = g.slab_bytes();
    REQUIRE(slabs_before >= 20u * kTileCells * sizeof(TestNode));
    CHECK(g.slab_frees() == 0);
    CHECK(g.warm_reuses() == 0);

    // Repeat warm recycle 10 times with a generous retain cap (2 MiB): zero slab frees,
    // zero new OS allocations, and every re-acquired tile counts as a warm reuse without zero-fill.
    for (int round = 0; round < 10; ++round) {
        g.recycle_warm(2u * 1024u * 1024u);
        CHECK(g.allocated_tiles() == 0);
        CHECK(g.slab_bytes() == slabs_before);
        CHECK(g.slab_frees() == 0);
        for (int t = 0; t < 20; ++t) {
            TestNode& cell = g.mut(1, (t % 16) * kTileSize + 1, (t / 16) * kTileSize + 2);
            // Warm tile preserved its old `seen` (no std::fill_n!), which a bumped generation skips.
            CHECK(cell.seen == static_cast<uint32_t>(100 + t));
            cell.seen = static_cast<uint32_t>(100 + t);
        }
    }
    CHECK(g.recycle_count() == 10);
    CHECK(g.slab_frees() == 0);
    CHECK(g.warm_reuses() == 200);
    CHECK(g.slab_bytes() == slabs_before);

    // Generation-wrap style clear visits all initialized tiles even after recycle_warm unmapped dir_.
    g.recycle_warm(2u * 1024u * 1024u);
    g.for_each_initialized_tile([](TestNode* p, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) p[i].seen = 0u;
    });
    CHECK(g.mut(0, 1, 2).seen == 0u);

    // Trimming below slabs_before releases only excess slabs and counts slab_frees.
    g.recycle_warm(128u * 1024u);
    CHECK(g.slab_frees() >= 1);
    CHECK(g.slab_bytes() <= 128u * 1024u);
}

TEST_CASE("paged_grid: hysteresis retention avoids slab_frees across repeated pulses and trims genuine spikes",
          "[paged_grid]") {
    constexpr std::size_t kTile3DBytes = kTileCells * sizeof(TestNode);  // 16 KiB
    PagedGrid3D<TestNode> g;
    g.init(2, 1024, 1024);

    // Warm up across 4 slabs: 4 + 8 + 16 + 32 = 60 tiles = 960 KiB.
    for (int t = 0; t < 50; ++t) {
        g.mut(0, (t % 32) * kTileSize + 1, (t / 32) * kTileSize + 2).seen = static_cast<uint32_t>(t + 1);
    }
    const std::size_t warm_slabs_bytes = g.slab_bytes();
    const std::size_t warm_allocs = g.slab_allocs();
    REQUIRE(warm_slabs_bytes == 60u * kTile3DBytes);  // 960 KiB
    REQUIRE(warm_allocs == 4);
    CHECK(g.slab_frees() == 0);

    // Repeated pulses inside the hysteresis band [retain=768 KiB, high_water=1024 KiB]:
    // must produce ZERO slab_frees and ZERO new slab_allocs after warm-up.
    constexpr std::size_t kRetain = 768u * 1024u;
    constexpr std::size_t kHighWater = 1024u * 1024u;
    for (int round = 0; round < 15; ++round) {
        g.recycle_warm(kRetain, kHighWater);
        CHECK(g.allocated_tiles() == 0);
        CHECK(g.slab_bytes() == warm_slabs_bytes);
        CHECK(g.slab_frees() == 0);
        CHECK(g.slab_allocs() == warm_allocs);
        const int pulse_tiles = (round % 2 == 0) ? 55 : 42;
        for (int t = 0; t < pulse_tiles; ++t) {
            g.mut(round % 2, (t % 32) * kTileSize + 3, (t / 32) * kTileSize + 4).seen =
                static_cast<uint32_t>(1000 + round * 100 + t);
        }
    }
    CHECK(g.slab_frees() == 0);
    CHECK(g.slab_allocs() == warm_allocs);
    CHECK(g.warm_reuses() > 0);

    // Cold recycle within hysteresis band also retains slabs without OS churn while resetting values.
    g.recycle(kRetain, kHighWater);
    CHECK(g.slab_frees() == 0);
    CHECK(g.slab_bytes() == warm_slabs_bytes);
    CHECK(g.mut(0, 1, 2).seen == 0u);

    // Genuine outlier spike (> high_water = 1024 KiB): grows slabs, then recycle_warm trims
    // strictly back down to <= kRetain so memory stays bounded.
    for (int t = 0; t < 110; ++t) {
        g.mut(1, (t % 32) * kTileSize + 5, (t / 32) * kTileSize + 6).seen = 777u;
    }
    REQUIRE(g.slab_bytes() > kHighWater);
    const std::size_t spike_allocs = g.slab_allocs();
    CHECK(spike_allocs > warm_allocs);

    g.recycle_warm(kRetain, kHighWater);
    CHECK(g.slab_bytes() <= kRetain);
    CHECK(g.slab_frees() > 0);
    // Exact additive accounting: live slabs + freed slabs == total slab_allocs.
    CHECK(g.slab_allocs() == spike_allocs);

    // Move preserves slab_allocs and flat mode reports 0 slab_allocs.
    PagedGrid3D<TestNode> moved(std::move(g));
    CHECK(moved.slab_allocs() == spike_allocs);
    CHECK(moved.slab_frees() > 0);
    PagedGrid3D<TestNode> flat_g;
    flat_g.init_flat(1, 32, 32);
    CHECK(flat_g.slab_allocs() == 0);

    // PagedGrid2D hysteresis retention + spike trim.
    constexpr std::size_t kTile2DBytes = kTileCells * sizeof(TestSite);  // 8 KiB
    PagedGrid2D<TestSite> g2;
    g2.init(1024, 1024);
    for (int t = 0; t < 50; ++t) g2.mut((t % 32) * kTileSize + 1, (t / 32) * kTileSize + 1).seen = 1u;
    REQUIRE(g2.slab_bytes() == 60u * kTile2DBytes);  // 480 KiB
    const std::size_t g2_allocs = g2.slab_allocs();
    for (int r = 0; r < 8; ++r) {
        g2.recycle_warm(384u * 1024u, 512u * 1024u);
        CHECK(g2.slab_frees() == 0);
        CHECK(g2.slab_allocs() == g2_allocs);
        for (int t = 0; t < 50; ++t) g2.mut((t % 32) * kTileSize + 2, (t / 32) * kTileSize + 2).seen = 2u;
    }
    CHECK(g2.slab_frees() == 0);
    for (int t = 0; t < 110; ++t) g2.mut((t % 32) * kTileSize + 3, (t / 32) * kTileSize + 3).seen = 3u;
    REQUIRE(g2.slab_bytes() > 512u * 1024u);
    g2.recycle_warm(384u * 1024u, 512u * 1024u);
    CHECK(g2.slab_bytes() <= 384u * 1024u);
    CHECK(g2.slab_frees() > 0);
    CHECK(g2.slab_allocs() > g2_allocs);
    PagedGrid2D<TestSite> g2_flat;
    g2_flat.init_flat(32, 32);
    CHECK(g2_flat.slab_allocs() == 0);
}

TEST_CASE("paged_grid: plan_paged_scratch unlocks 16 workers on 60M-cell grids at 2 GiB and caps tight budgets",
          "[paged_grid]") {
    // Synthetic video-16x dimensions (~58.91M cells, 2.36M coarse nodes): default 2 GiB unlocks 16 workers.
    PagedScratchInput v16;
    v16.nl = 4;
    v16.nx = 6528;
    v16.ny = 2256;
    v16.cf = 5;
    v16.cnx = 1306;
    v16.cny = 452;
    v16.hsx = (v16.nx + 3) >> 2;
    v16.hsy = (v16.ny + 3) >> 2;
    v16.occ_tables = 1;
    v16.want = 16;
    v16.max_scratch_mb = 2048.0;
    v16.global_route = true;

    const PagedScratchPlan p16 = plan_paged_scratch(v16);
    CHECK(p16.use_paged);
    CHECK(p16.flat_fit == 1);
    CHECK(p16.paged_fit >= 16);
    CHECK(p16.workers == 16);
    CHECK(p16.dir_bytes_per_ctx < 4u * 1024u * 1024u);
    CHECK(p16.ctx0_limits.node_high_water_bytes > p16.ctx0_limits.node_retain_bytes);
    CHECK(p16.worker_limits.node_high_water_bytes > p16.worker_limits.node_retain_bytes);
    CHECK(p16.ctx0_limits.node_retain_bytes >= p16.worker_limits.node_retain_bytes);
    CHECK(p16.ctx0_limits.node_recycle_tiles >= 1);
    CHECK(p16.worker_limits.node_recycle_tiles >= 1);

    // Even with 2 occ_tables and 32 requested threads on video-16x, 2 GiB unlocks >= 16 workers.
    PagedScratchInput v16_occ2 = v16;
    v16_occ2.occ_tables = 2;
    v16_occ2.want = 32;
    const PagedScratchPlan p16_occ2 = plan_paged_scratch(v16_occ2);
    CHECK(p16_occ2.use_paged);
    CHECK(p16_occ2.workers >= 16);

    // video-4x (51.53M cells) and video-8x (58.86M cells) also unlock >= 16 workers at 2 GiB.
    PagedScratchInput v4 = v16;
    v4.nx = 6114;
    v4.ny = 2107;
    v4.cf = 10;
    v4.cnx = 612;
    v4.cny = 211;
    v4.hsx = (v4.nx + 3) >> 2;
    v4.hsy = (v4.ny + 3) >> 2;
    CHECK(plan_paged_scratch(v4).workers == 16);

    // Tight --max-scratch-mb caps on 60M-cell grid respect the soft concurrency budget contract
    // (#discussion_r4936460849): when even 1 worker's fixed tables exceed max_scratch_mb (128 MiB
    // vs ~182 MiB heuristic + corridor tables), `fixed_exceeds_budget` is flagged, workers clamps
    // to 1, paged mode activates to avoid the ~1.46 GiB flat allocation, and slab high-water caps
    // clamp to 0 so touched slabs release on recycle.
    PagedScratchInput g60;
    g60.nl = 4;
    g60.nx = 6000;
    g60.ny = 2500;
    g60.cf = 5;
    g60.cnx = 1200;
    g60.cny = 500;
    g60.hsx = 1500;
    g60.hsy = 625;
    g60.occ_tables = 1;
    g60.want = 16;

    g60.max_scratch_mb = 128.0;
    const PagedScratchPlan p128 = plan_paged_scratch(g60);
    CHECK(p128.use_paged);
    CHECK(p128.workers == 1);
    CHECK(p128.fixed_exceeds_budget);
    CHECK(p128.ctx0_limits.node_high_water_bytes == 0);
    CHECK(p128.ctx0_limits.site_high_water_bytes == 0);
    CHECK(p128.ctx0_limits.occ_high_water_bytes == 0);
    CHECK(p128.ctx0_limits.forbid_high_water_bytes == 0);
    CHECK(p128.ctx0_limits.fheur_high_water_bytes == 0);

    g60.max_scratch_mb = 256.0;
    const PagedScratchPlan p256 = plan_paged_scratch(g60);
    CHECK(p256.use_paged);
    CHECK_FALSE(p256.fixed_exceeds_budget);
    CHECK(p256.workers <= 2);

    g60.max_scratch_mb = 512.0;
    const PagedScratchPlan p512 = plan_paged_scratch(g60);
    CHECK(p512.use_paged);
    CHECK_FALSE(p512.fixed_exceeds_budget);
    CHECK(p512.workers >= p256.workers);
    CHECK(p512.workers < 16);

    g60.max_scratch_mb = 1024.0;
    const PagedScratchPlan p1024 = plan_paged_scratch(g60);
    CHECK(p1024.use_paged);
    CHECK_FALSE(p1024.fixed_exceeds_budget);
    CHECK(p1024.workers >= p512.workers);

    g60.max_scratch_mb = 2048.0;
    const PagedScratchPlan p2048 = plan_paged_scratch(g60);
    CHECK(p2048.use_paged);
    CHECK_FALSE(p2048.fixed_exceeds_budget);
    CHECK(p2048.workers == 16);

    auto check_aggregate_hw_within_budget = [](const PagedScratchInput& in, const PagedScratchPlan& plan) {
        CHECK_FALSE(plan.fixed_exceeds_budget);
        const std::size_t occ_n = static_cast<std::size_t>(std::max(0, in.occ_tables));
        const std::size_t ctx0_hw = plan.ctx0_limits.node_high_water_bytes + plan.ctx0_limits.site_high_water_bytes +
                                    occ_n * plan.ctx0_limits.occ_high_water_bytes +
                                    plan.ctx0_limits.forbid_high_water_bytes;
        const std::size_t worker_hw = plan.worker_limits.node_high_water_bytes +
                                      plan.worker_limits.site_high_water_bytes +
                                      occ_n * plan.worker_limits.occ_high_water_bytes +
                                      plan.worker_limits.forbid_high_water_bytes;
        // Note: fheur_high_water_bytes is already included inside ctx0_fixed_bytes / worker_fixed_bytes.
        const std::size_t total_hw = plan.ctx0_fixed_bytes +
                                     static_cast<std::size_t>(plan.workers) * plan.worker_fixed_bytes + ctx0_hw +
                                     static_cast<std::size_t>(std::max(0, plan.workers - 1)) * worker_hw;
        CHECK(total_hw <= static_cast<std::size_t>(in.max_scratch_mb * 1048576.0));
        // Hysteresis headroom stays strictly inside each pool's share (including fheur).
        CHECK(plan.ctx0_limits.node_retain_bytes < plan.ctx0_limits.node_high_water_bytes);
        CHECK(plan.worker_limits.node_retain_bytes < plan.worker_limits.node_high_water_bytes);
        CHECK(plan.ctx0_limits.fheur_retain_bytes < plan.ctx0_limits.fheur_high_water_bytes);
        CHECK(plan.worker_limits.fheur_retain_bytes < plan.worker_limits.fheur_high_water_bytes);
    };

    // Aggregate HIGH-WATER slab retention + all fixed tables (including heur + fheur hysteresis)
    // must fit strictly inside the configured budget (#discussion_r4935541880, #discussion_r4936461064).
    check_aggregate_hw_within_budget(v16, p16);
    check_aggregate_hw_within_budget(g60, p2048);
    check_aggregate_hw_within_budget(g60, p1024);
    check_aggregate_hw_within_budget(g60, p512);
    check_aggregate_hw_within_budget(g60, p256);

    // Continuous, monotonic concurrency scaling with zero step cliff around 118 MiB flat_per_ctx
    // (#discussion_r4936461120): increasing 2000x1100x2 -> 2000x1110x2 (occ_tables=1, want=32,
    // 2 GiB) must not drop workers from 31 to 17, and 20-worker coldfire-scale boards keep 20.
    {
        PagedScratchInput med;
        med.nl = 2;
        med.nx = 2000;
        med.ny = 1100;
        med.cf = 10;
        med.cnx = 200;
        med.cny = 110;
        med.hsx = 500;
        med.hsy = 275;
        med.occ_tables = 1;
        med.want = 32;
        med.max_scratch_mb = 2048.0;
        const PagedScratchPlan pm1100 = plan_paged_scratch(med);
        med.ny = 1110;
        med.cny = 111;
        med.hsy = 278;
        const PagedScratchPlan pm1110 = plan_paged_scratch(med);
        med.ny = 1200;
        med.cny = 120;
        med.hsy = 300;
        const PagedScratchPlan pm1200 = plan_paged_scratch(med);
        CHECK(pm1100.use_paged);
        CHECK(pm1110.use_paged);
        CHECK(pm1100.workers >= 20);
        CHECK(pm1110.workers == pm1100.workers);
        CHECK(pm1200.paged_fit <= pm1110.paged_fit);
        CHECK(pm1110.paged_fit <= pm1100.paged_fit);
        check_aggregate_hw_within_budget(med, pm1200);
    }

    // Under --wide-batch / boxed-in via pockets (worker_heur == true), every worker context can
    // allocate cx.heur + cx.fheur (#discussion_r4935541934): concurrency and aggregate high-water
    // retention account for per-worker heuristic tables cleanly within the configured budget.
    PagedScratchInput g60_wb = g60;
    g60_wb.worker_heur = true;
    g60_wb.max_scratch_mb = 2048.0;
    const PagedScratchPlan p_wb_2g = plan_paged_scratch(g60_wb);
    CHECK(p_wb_2g.use_paged);
    CHECK(p_wb_2g.ctx0_fixed_bytes == 0);
    CHECK(p_wb_2g.worker_fixed_bytes ==
          p_wb_2g.dir_bytes_per_ctx + p_wb_2g.coarse_bytes_per_ctx + p_wb_2g.heur_bytes_per_ctx);
    CHECK(p_wb_2g.workers < p2048.workers);
    CHECK(p_wb_2g.workers >= 7);
    check_aggregate_hw_within_budget(g60_wb, p_wb_2g);

    g60_wb.max_scratch_mb = 4096.0;
    const PagedScratchPlan p_wb_4g = plan_paged_scratch(g60_wb);
    CHECK(p_wb_4g.use_paged);
    CHECK(p_wb_4g.workers >= 15);
    check_aggregate_hw_within_budget(g60_wb, p_wb_4g);

    g60_wb.max_scratch_mb = 4300.0;
    const PagedScratchPlan p_wb_43 = plan_paged_scratch(g60_wb);
    CHECK(p_wb_43.use_paged);
    CHECK(p_wb_43.workers == 16);
    check_aggregate_hw_within_budget(g60_wb, p_wb_43);

    // Single-worker runs (want == 1: --threads 1, --batch-size 1, or 1-net board) still select
    // paged scratch when a single flat context would exceed max_scratch_mb (#discussion_r4935541996,
    // #discussion_r4936111518), including single-class medium grids where `per_ctx` exceeds
    // `flat_per_ctx` due to forbid/coarse/heuristic reservations absent from `flat_per_ctx`.
    for (const bool wh : {false, true}) {
        PagedScratchInput g60_1t = g60;
        g60_1t.want = 1;
        g60_1t.worker_heur = wh;
        g60_1t.max_scratch_mb = 128.0;
        const PagedScratchPlan p1t = plan_paged_scratch(g60_1t);
        CHECK(p1t.use_paged);
        CHECK(p1t.workers == 1);

        // Exact regression for #discussion_r4936111518: 1200x800x2 single-class grid
        // (occ_tables = 0, flat_per_ctx = 36.62 MiB) under a 20 MiB cap with want = 1.
        PagedScratchInput sc;
        sc.nl = 2;
        sc.nx = 1200;
        sc.ny = 800;
        sc.cf = 50;
        sc.cnx = 24;
        sc.cny = 16;
        sc.hsx = 300;
        sc.hsy = 200;
        sc.occ_tables = 0;
        sc.want = 1;
        sc.worker_heur = wh;
        sc.max_scratch_mb = 20.0;
        const PagedScratchPlan psc = plan_paged_scratch(sc);
        CHECK(psc.use_paged);
        CHECK(psc.workers == 1);
    }

    // Small board where flat already fits all requested workers (including want == 1) stays flat.
    PagedScratchInput small;
    small.nl = 2;
    small.nx = 200;
    small.ny = 150;
    small.hsx = 50;
    small.hsy = 38;
    small.want = 8;
    small.max_scratch_mb = 2048.0;
    const PagedScratchPlan ps = plan_paged_scratch(small);
    CHECK_FALSE(ps.use_paged);
    CHECK(ps.workers == 8);
    small.want = 1;
    CHECK_FALSE(plan_paged_scratch(small).use_paged);

    // Empty grid edge case stays safe.
    PagedScratchInput empty;
    const PagedScratchPlan pe = plan_paged_scratch(empty);
    CHECK(pe.workers == 1);
}

TEST_CASE("paged_grid: real pools respect aggregate post-recycle budget under both ordinary and 2 MiB large pages",
          "[paged_grid][pages]") {
    // Regression for #discussion_r4936460974: 1200x800x2 single-class grid under a 20 MiB cap.
    // Under 2 MiB large pages, undersized pools (sites, forbid) whose high_water_bytes < 2 MiB
    // release their last slab on recycle() so total post-recycle storage stays <= 20 MiB.
    PagedScratchInput sc;
    sc.nl = 2;
    sc.nx = 1200;
    sc.ny = 800;
    sc.cf = 50;
    sc.cnx = 24;
    sc.cny = 16;
    sc.hsx = 300;
    sc.hsy = 200;
    sc.occ_tables = 0;
    sc.want = 1;
    sc.max_scratch_mb = 20.0;
    const PagedScratchPlan plan = plan_paged_scratch(sc);
    REQUIRE(plan.use_paged);
    REQUIRE_FALSE(plan.fixed_exceeds_budget);
    const auto& lim = plan.ctx0_limits;
    const std::size_t budget_bytes = static_cast<std::size_t>(sc.max_scratch_mb * 1048576.0);
    // Non-slab fixed tables = ctx0_fixed + worker_fixed minus the budgeted fheur slab high-water
    // (which is measured directly via the real fheur pool below).
    const std::size_t non_slab_fixed =
        plan.ctx0_fixed_bytes + plan.worker_fixed_bytes - lim.fheur_high_water_bytes;

    for (const bool use_large : {false, true}) {
        PagePool pool;
        if (use_large) {
            pool.configure(true);
            pool.refuse_for_test(true);
        }
        PagePool* pp = use_large ? &pool : nullptr;
        PagedGrid3D<TestNode> nodes;
        PagedGrid2D<TestSite> sites;
        PagedGrid3D<uint32_t> forbid;
        PagedGrid3D<uint64_t> fheur;
        nodes.init(sc.nl, sc.nx, sc.ny, pp, "nodes");
        sites.init(sc.nx, sc.ny, pp, "sites");
        forbid.init(sc.nl, sc.nx, sc.ny, pp, "forbid");
        fheur.init(sc.nl, sc.nx, sc.ny);

        // Touch tiles across all four pools so every pool allocates at least one slab.
        for (int ty = 0; ty < 20; ++ty) {
            for (int tx = 0; tx < 20; ++tx) {
                nodes.mut(0, tx * kTileSize + 1, ty * kTileSize + 1).seen = 1u;
                sites.mut(tx * kTileSize + 1, ty * kTileSize + 1).seen = 1u;
                forbid.mut(0, tx * kTileSize + 1, ty * kTileSize + 1) = 1u;
                fheur.mut(0, tx * kTileSize + 1, ty * kTileSize + 1) = 1u;
            }
        }
        nodes.recycle_warm(lim.node_retain_bytes, lim.node_high_water_bytes);
        sites.recycle_warm(lim.site_retain_bytes, lim.site_high_water_bytes);
        forbid.recycle_warm(lim.forbid_retain_bytes, lim.forbid_high_water_bytes);
        fheur.recycle_warm(lim.fheur_retain_bytes, lim.fheur_high_water_bytes);

        CHECK(nodes.slab_bytes() <= lim.node_high_water_bytes);
        CHECK(sites.slab_bytes() <= lim.site_high_water_bytes);
        CHECK(forbid.slab_bytes() <= lim.forbid_high_water_bytes);
        CHECK(fheur.slab_bytes() <= lim.fheur_high_water_bytes);
        if (use_large) {
            // Sites and forbid high-water caps sit below 2 MiB, so their single large-page slab
            // must be released cleanly on recycle() and re-acquiring a tile afterward stays valid.
            CHECK(sites.slab_bytes() == 0);
            CHECK(forbid.slab_bytes() == 0);
            CHECK(sites.slab_frees() >= 1);
            CHECK(forbid.slab_frees() >= 1);
        }
        const std::size_t live_slabs =
            nodes.slab_bytes() + sites.slab_bytes() + forbid.slab_bytes() + fheur.slab_bytes();
        CHECK(non_slab_fixed + live_slabs <= budget_bytes);

        // Re-acquiring after a full last-slab release re-initializes cleanly.
        sites.mut(3, 4).seen = 99u;
        CHECK(sites.get(3, 4).seen == 99u);
        CHECK(sites.get(4, 4).seen == 0u);
    }
}

TEST_CASE("paged_grid: FineBackwardHeuristic hysteresis avoids slab churn across repeated 1025-tile builds",
          "[paged_grid]") {
    // Regression for #discussion_r4936461064: with planner's 8 MiB retain / 12 MiB high-water
    // budget, repeated FineBackwardHeuristic builds touching >1024 tiles (> 8 MiB) must reuse
    // slabs with zero slab_frees, while a spike past 12 MiB trims back down to <= 8 MiB.
    PagedScratchInput g60;
    g60.nl = 4;
    g60.nx = 6000;
    g60.ny = 2500;
    g60.cf = 5;
    g60.cnx = 1200;
    g60.cny = 500;
    g60.hsx = 1500;
    g60.hsy = 625;
    g60.occ_tables = 1;
    g60.want = 16;
    g60.max_scratch_mb = 2048.0;
    const PagedScratchPlan plan = plan_paged_scratch(g60);
    const auto& lim = plan.ctx0_limits;
    REQUIRE(lim.fheur_retain_bytes == 8u * 1024u * 1024u);
    REQUIRE(lim.fheur_high_water_bytes == 10u * 1024u * 1024u);

    // 1152x1152x2 grid = 36x36x2 = 2592 tiles (20.25 MiB full).
    constexpr int kNl = 2, kNx = 1152, kNy = 1152;
    FineBackwardHeuristic fh;
    fh.init(kNl, kNx, kNy, /*flat=*/false, lim.fheur_recycle_tiles, lim.fheur_retain_bytes,
            lim.fheur_high_water_bytes);

    auto encode = [](int l, int x, int y) { return (l * kNy + y) * kNx + x; };
    auto decode = [](int n, int& l, int& x, int& y) {
        const int plane = kNx * kNy;
        l = n / plane;
        const int rem = n - l * plane;
        y = rem / kNx;
        x = rem - y * kNx;
    };
    const std::vector<std::array<float, 8>> dir_step(
        static_cast<std::size_t>(kNl),
        std::array<float, 8>{1.0f, 1.41421356f, 1.0f, 1.41421356f, 1.0f, 1.41421356f, 1.0f, 1.41421356f});
    auto pass_ok = [](int, int, int, int) { return 1.0f; };
    auto edge_ok = [](int, int, int, int, int, int, int, int) { return true; };
    auto via_ok = [](int, int, int, int) { return 2.0f; };

    // Seed 1,089 distinct tiles (33x33 on layer 0 -> > 1,024 tiles = 8 MiB retain, < 10 MiB
    // high-water) via goal cells, stopping after 2 expansions so the test exercises
    // build()/next_gen()/recycle() in milliseconds.
    std::vector<int> goals_mid;
    goals_mid.reserve(33u * 33u);
    for (int ty = 0; ty < 33; ++ty) {
        for (int tx = 0; tx < 33; ++tx) {
            goals_mid.push_back(encode(0, tx * kTileSize + 1, ty * kTileSize + 1));
        }
    }
    const std::vector<int> sources = {encode(0, 1, 1)};
    long long exp = 0;
    const bool ok0 = fh.build(goals_mid, sources, 0, 0, kNx - 1, kNy - 1, /*no_track_layers=*/0u, /*allow_vias=*/false,
                              1.0f, 0.0f, dir_step, decode, pass_ok, edge_ok, via_ok, exp, /*max_expansions=*/2);
    REQUIRE(ok0);
    REQUIRE(fh.allocated_tiles() >= 1025);
    REQUIRE(fh.slab_bytes() > lim.fheur_retain_bytes);
    REQUIRE(fh.slab_bytes() <= lim.fheur_high_water_bytes);
    const std::size_t warm_allocs = fh.slab_allocs();
    const std::size_t warm_bytes = fh.slab_bytes();
    CHECK(fh.slab_frees() == 0);

    // Repeat >1,024-tile builds across both next_gen() (inside build()) and explicit recycle():
    // zero slab_frees and zero new slab_allocs within the [8 MiB .. 12 MiB] hysteresis band.
    for (int r = 0; r < 4; ++r) {
        if (r % 2 == 1) {
            CHECK(fh.recycle());
            CHECK(fh.slab_frees() == 0);
            CHECK(fh.slab_bytes() == warm_bytes);
        }
        exp = 0;
        const bool ok =
            fh.build(goals_mid, sources, 0, 0, kNx - 1, kNy - 1, /*no_track_layers=*/0u, /*allow_vias=*/false, 1.0f,
                     0.0f, dir_step, decode, pass_ok, edge_ok, via_ok, exp, /*max_expansions=*/2);
        REQUIRE(ok);
        CHECK(fh.slab_frees() == 0);
        CHECK(fh.slab_allocs() == warm_allocs);
        CHECK(fh.slab_bytes() == warm_bytes);
    }

    // Genuine outlier spike across both layers (2,000 tiles -> > 12 MiB slabs): recycle() trims
    // slabs back down to <= 8 MiB retain_bytes.
    std::vector<int> goals_spike = goals_mid;
    goals_spike.reserve(2000u);
    for (int ty = 0; ty < 30; ++ty) {
        for (int tx = 0; tx < 31; ++tx) {
            goals_spike.push_back(encode(1, tx * kTileSize + 1, ty * kTileSize + 1));
        }
    }
    exp = 0;
    const bool ok_spike =
        fh.build(goals_spike, sources, 0, 0, kNx - 1, kNy - 1, /*no_track_layers=*/0u, /*allow_vias=*/true, 1.0f, 0.0f,
                 dir_step, decode, pass_ok, edge_ok, via_ok, exp, /*max_expansions=*/2);
    REQUIRE(ok_spike);
    REQUIRE(fh.slab_bytes() > lim.fheur_high_water_bytes);
    CHECK(fh.recycle());
    CHECK(fh.slab_frees() > 0);
    CHECK(fh.slab_bytes() <= lim.fheur_retain_bytes);
}

TEST_CASE("paged_grid: PagePool integration tracks and releases tile slabs cleanly", "[paged_grid][pages]") {
    PagePool pool;
    pool.configure(true);
    pool.refuse_for_test(true);
    {
        PagedGrid3D<TestNode> g3;
        g3.init(2, 400, 200, &pool, "nodes");
        g3.mut(0, 10, 10).seen = 1u;
        CHECK(g3.slab_bytes() >= 2u * 1024u * 1024u);
        const auto s = pool.stats();
        CHECK(s.bytes == g3.slab_bytes());
        CHECK(s.first_refusal.has_value());
    }
    CHECK(pool.stats().bytes == 0);
}

TEST_CASE("paged_grid: hybrid dispatch selects flat when flat fits and paged when forced or budget-constrained, routing identically across modes and thread counts",
          "[paged_grid][router]") {
    const Board b = multiclass_board();
    for (const bool wide : {false, true}) {
        // Default on a small/medium board: flat_fit >= want -> flat mode with zero tile overhead.
        RouterOptions o_flat = test_opts();
        o_flat.wide_batch = wide;
        o_flat.threads = 1;
        const RouteResult r_flat_1 = route_board(b, o_flat);
        check_sound(b, r_flat_1);
        const std::string ses_flat_1 = session_str(b, r_flat_1);
        CHECK(r_flat_1.scratch_tiles.scratch_mode == "flat");
        CHECK(r_flat_1.scratch_tiles.contexts_ready == 1);
        CHECK(r_flat_1.scratch_tiles.tiles_3d_total > 0);
        CHECK(r_flat_1.scratch_tiles.tiles_2d_total > 0);
        CHECK(r_flat_1.scratch_tiles.node_tiles_peak_sum == 0);
        CHECK(r_flat_1.scratch_tiles.slab_bytes_total == 0);
        CHECK(r_flat_1.scratch_tiles.recycles == 0);

        for (int t : {4, 8, 16}) {
            o_flat.threads = t;
            const RouteResult rt = route_board(b, o_flat);
            check_sound(b, rt);
            CHECK(rt.workers == t);
            CHECK(rt.scratch_tiles.scratch_mode == "flat");
            CHECK(session_str(b, rt) == ses_flat_1);
            CHECK(rt.expansions == r_flat_1.expansions);
            CHECK(rt.connections_routed == r_flat_1.connections_routed);
        }

        // Forced tile-paged mode: routes bit-identically to flat across 1t, 4t, 8t, and 16t.
        RouterOptions o_paged = test_opts();
        o_paged.wide_batch = wide;
        o_paged.force_paged_scratch = true;
        for (int t : {1, 4, 8, 16}) {
            o_paged.threads = t;
            const RouteResult rp = route_board(b, o_paged);
            check_sound(b, rp);
            CHECK(rp.workers == t);
            CHECK(rp.scratch_tiles.scratch_mode == "paged");
            CHECK(rp.scratch_tiles.contexts_ready >= 1);
            CHECK(rp.scratch_tiles.node_tiles_peak_sum > 0);
            CHECK(rp.scratch_tiles.slab_bytes_total > 0);
            CHECK(rp.scratch_tiles.slab_frees == 0);
            CHECK(session_str(b, rp) == ses_flat_1);
            CHECK(rp.expansions == r_flat_1.expansions);
            CHECK(rp.connections_routed == r_flat_1.connections_routed);
        }

        // Tight scratch budget caps workers safely while preserving exact bit-identity.
        RouterOptions o_tight = test_opts();
        o_tight.wide_batch = wide;
        o_tight.threads = 16;
        o_tight.max_scratch_mb = 0.001;
        const RouteResult r_tight = route_board(b, o_tight);
        check_sound(b, r_tight);
        CHECK(r_tight.workers == 1);
        CHECK(session_str(b, r_tight) == ses_flat_1);
        CHECK(r_tight.expansions == r_flat_1.expansions);
    }

    // Fine-grid multi-class board exercising allocate()'s direct plan_paged_scratch() dispatch:
    // 1. Multi-worker constrained budget selects paged scratch cleanly.
    // 2. Single-worker (threads = 1, batch_size = 1) switches to paged when a single flat context
    //    exceeds max_scratch_mb (#discussion_r4935541996).
    // 3. No oversized flat nodes/sites buffer is ever allocated before paged mode activates
    //    (#discussion_r4935542071), verified via PagePool large_pages.arrays accounting.
    {
        BoardSpec fs;
        fs.w = 24000;
        fs.h = 16000;
        fs.layers = 2;
        fs.classes =
            "    (class power \"PWR0\" (circuit (use_via \"Via[0-1]_600:300_um\")) "
            "(rule (width 500) (clearance 250)))\n";
        for (int i = 0; i < 6; ++i) {
            const std::string a = "FA" + std::to_string(i);
            const std::string b2 = "FB" + std::to_string(i);
            fs.comps.push_back({"TP1", a, 2500.0 + i * 3200.0, 4000.0});
            fs.comps.push_back({"TP1", b2, 2500.0 + i * 3200.0, 6000.0});
            fs.nets.push_back({i == 0 ? "PWR0" : ("FN" + std::to_string(i)), {a + "-1", b2 + "-1"}});
        }
        const Board fb = read_dsn(make_dsn(fs));
        RouterOptions o_ref1 = test_opts();
        o_ref1.grid_um = 20.0;
        o_ref1.threads = 1;
        const RouteResult r_ref1 = route_board(fb, o_ref1);
        check_sound(fb, r_ref1);
        CHECK(r_ref1.scratch_tiles.scratch_mode == "flat");
        const long long flat_nodes_bytes =
            static_cast<long long>(r_ref1.grid_nx) * static_cast<long long>(r_ref1.grid_ny) * 2LL * 16LL;
        const long long flat_sites_bytes =
            static_cast<long long>(r_ref1.grid_nx) * static_cast<long long>(r_ref1.grid_ny) * 8LL;
        REQUIRE(flat_nodes_bytes > 20LL * 1024LL * 1024LL);
        REQUIRE(flat_sites_bytes > 2LL * 1024LL * 1024LL);

        RouterOptions o_fine = o_ref1;
        o_fine.threads = 6;
        o_fine.max_scratch_mb = 250.0;
        const RouteResult r_fine = route_board(fb, o_fine);
        check_sound(fb, r_fine);
        CHECK(r_fine.scratch_tiles.scratch_mode == "paged");
        CHECK(r_fine.workers >= 4);
        CHECK(session_str(fb, r_fine) == session_str(fb, r_ref1));
        CHECK(r_fine.expansions == r_ref1.expansions);

        // threads = 1 + tight budget below a single flat context: selects paged immediately inside
        // allocate() BEFORE init_ctx(ctx_[0]) with zero oversized flat buffer allocation, both
        // with and without --wide-batch (#discussion_r4935541996, #discussion_r4936111518,
        // #discussion_r4936461267). ScopedForceLargePageRefusal records every >= 2 MiB allocation
        // in PagePool::events_ permanently across the whole run, so any transient pre-recalibration
        // flat buffer would be caught even if subsequently freed.
        for (const bool wb : {false, true}) {
            RouterOptions o_wb_ref = o_ref1;
            o_wb_ref.wide_batch = wb;
            const RouteResult r_wb_ref = wb ? route_board(fb, o_wb_ref) : r_ref1;

            RouterOptions o_1t_tight = o_wb_ref;
            o_1t_tight.threads = 1;
            o_1t_tight.batch_size = 1;
            o_1t_tight.max_scratch_mb = 20.0;
            o_1t_tight.large_pages = true;
            kr::detail::clear_last_page_stats();
            RouteResult r_1t_tight;
            {
                kr::detail::ScopedForceLargePageRefusal refusal;
                r_1t_tight = route_board(fb, o_1t_tight);
            }
            check_sound(fb, r_1t_tight);
            CHECK(r_1t_tight.scratch_tiles.scratch_mode == "paged");
            CHECK(r_1t_tight.workers == 1);
            CHECK(session_str(fb, r_1t_tight) == session_str(fb, r_wb_ref));
            CHECK(r_1t_tight.expansions == r_wb_ref.expansions);

            bool found_live_nodes = false;
            for (const auto& arr : r_1t_tight.large_pages.arrays) {
                if (arr.name == "nodes") {
                    found_live_nodes = true;
                    CHECK(arr.bytes < flat_nodes_bytes);
                }
            }
            CHECK(found_live_nodes);

            const auto& ps = kr::detail::last_page_stats();
            REQUIRE(ps.has_value());
            bool found_event_nodes = false;
            for (const auto& ev : ps->events) {
                if (ev.name == "nodes") {
                    found_event_nodes = true;
                    CHECK(static_cast<long long>(ev.bytes) < flat_nodes_bytes);
                } else if (ev.name == "sites") {
                    CHECK(static_cast<long long>(ev.bytes) < flat_sites_bytes);
                }
            }
            CHECK(found_event_nodes);
        }
    }

    // End-to-end single-class 1200x800x2 board (occ_tables = 0, flat ~36.62 MiB) with a 20 MiB
    // cap and want = 1 (#discussion_r4936111518): selects paged under both default and --wide-batch.
    {
        BoardSpec scs;
        scs.w = 24000;
        scs.h = 16000;
        scs.layers = 2;
        for (int i = 0; i < 4; ++i) {
            const std::string a = "SA" + std::to_string(i);
            const std::string b2 = "SB" + std::to_string(i);
            scs.comps.push_back({"TP1", a, 3000.0 + i * 4000.0, 4000.0});
            scs.comps.push_back({"TP1", b2, 3000.0 + i * 4000.0, 6000.0});
            scs.nets.push_back({"SN" + std::to_string(i), {a + "-1", b2 + "-1"}});
        }
        const Board sb = read_dsn(make_dsn(scs));
        for (const bool wb : {false, true}) {
            RouterOptions o_sc_ref = test_opts();
            o_sc_ref.grid_um = 20.0;
            o_sc_ref.threads = 1;
            o_sc_ref.wide_batch = wb;
            const RouteResult r_sc_ref = route_board(sb, o_sc_ref);
            check_sound(sb, r_sc_ref);
            CHECK(r_sc_ref.scratch_tiles.scratch_mode == "flat");

            RouterOptions o_sc_tight = o_sc_ref;
            o_sc_tight.max_scratch_mb = 20.0;
            const RouteResult r_sc_tight = route_board(sb, o_sc_tight);
            check_sound(sb, r_sc_tight);
            CHECK(r_sc_tight.scratch_tiles.scratch_mode == "paged");
            CHECK(r_sc_tight.workers == 1);
            CHECK(session_str(sb, r_sc_tight) == session_str(sb, r_sc_ref));
            CHECK(r_sc_tight.expansions == r_sc_ref.expansions);
        }
    }

    // Paged mode with --large-pages tracks tile slabs cleanly and matches flat output.
    RouterOptions o_lp = test_opts();
    o_lp.threads = 2;
    o_lp.large_pages = true;
    o_lp.force_paged_scratch = true;
    const RouteResult r_lp = route_board(b, o_lp);
    check_sound(b, r_lp);
    CHECK(r_lp.scratch_tiles.scratch_mode == "paged");
    CHECK(r_lp.large_pages.requested);
    RouterOptions o_ref = test_opts();
    o_ref.threads = 2;
    const RouteResult r_ref = route_board(b, o_ref);
    CHECK(session_str(b, r_lp) == session_str(b, r_ref));
    CHECK(r_lp.expansions == r_ref.expansions);
}
