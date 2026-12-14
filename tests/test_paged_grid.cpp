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

TEST_CASE("paged_grid: GridRouter routes identically across 1t, 4t, and 8t in default and wide-batch modes",
          "[paged_grid][router]") {
    const Board b = multiclass_board();
    for (const bool wide : {false, true}) {
        RouterOptions o = test_opts();
        o.wide_batch = wide;
        o.threads = 1;
        const RouteResult r1 = route_board(b, o);
        check_sound(b, r1);
        const std::string ses1 = session_str(b, r1);
        CHECK(r1.scratch_tiles.contexts_ready == 1);
        CHECK(r1.scratch_tiles.tiles_3d_total > 0);
        CHECK(r1.scratch_tiles.tiles_2d_total > 0);
        CHECK(r1.scratch_tiles.node_tiles_peak_sum > 0);
        CHECK(r1.scratch_tiles.slab_bytes_total > 0);

        for (int t : {4, 8}) {
            o.threads = t;
            const RouteResult rt = route_board(b, o);
            check_sound(b, rt);
            CHECK(session_str(b, rt) == ses1);
            CHECK(rt.expansions == r1.expansions);
            CHECK(rt.connections_routed == r1.connections_routed);
        }
    }
}
