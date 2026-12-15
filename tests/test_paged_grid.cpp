// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit and integration tests for 2-level 32x32 tile-paged per-worker A* scratch (plan item 75, Step MC3).
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "page_alloc.hpp"
#include "paged_grid.hpp"
#include "route_checks.hpp"

using namespace kr;
using kr::detail::kTileCells;
using kr::detail::kTileMask;
using kr::detail::kTileShift;
using kr::detail::kTileSize;
using kr::detail::kTileStep;
using kr::detail::PagedGrid2D;
using kr::detail::PagedGrid3D;
using kr::detail::PagePool;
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
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.classes =
        "    (class power \"PWR0\" \"PWR1\" (circuit (use_via \"Via[0-1]_600:300_um\")) "
        "(rule (width 500) (clearance 250)))\n";
    int k = 0;
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 3; ++col) {
            const std::string a = "A" + std::to_string(k);
            const std::string b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 2000.0 + col * 6500.0, 2000.0 + row * 3800.0});
            s.comps.push_back({"TP1", b, 5500.0 + col * 6500.0, 3200.0 + row * 3800.0});
            const std::string name = k < 2 ? ("PWR" + std::to_string(k)) : ("N" + std::to_string(k));
            s.nets.push_back({name, {a + "-1", b + "-1"}});
            ++k;
        }
    }
    s.nets.push_back({"CROSS0", {"A0-1", "B11-1"}});
    s.nets.push_back({"CROSS1", {"A3-1", "B8-1"}});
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

        for (int t : {4, 8}) {
            o_flat.threads = t;
            const RouteResult rt = route_board(b, o_flat);
            check_sound(b, rt);
            CHECK(rt.scratch_tiles.scratch_mode == "flat");
            CHECK(session_str(b, rt) == ses_flat_1);
            CHECK(rt.expansions == r_flat_1.expansions);
            CHECK(rt.connections_routed == r_flat_1.connections_routed);
        }

        // Forced tile-paged mode: routes bit-identically to flat across 1t, 4t, and 8t.
        RouterOptions o_paged = test_opts();
        o_paged.wide_batch = wide;
        o_paged.force_paged_scratch = true;
        for (int t : {1, 4, 8}) {
            o_paged.threads = t;
            const RouteResult rp = route_board(b, o_paged);
            check_sound(b, rp);
            CHECK(rp.scratch_tiles.scratch_mode == "paged");
            CHECK(rp.scratch_tiles.contexts_ready >= 1);
            CHECK(rp.scratch_tiles.node_tiles_peak_sum > 0);
            CHECK(rp.scratch_tiles.slab_bytes_total > 0);
            CHECK(rp.scratch_tiles.slab_frees == 0);
            CHECK(session_str(b, rp) == ses_flat_1);
            CHECK(rp.expansions == r_flat_1.expansions);
            CHECK(rp.connections_routed == r_flat_1.connections_routed);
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
