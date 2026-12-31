// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hip_wave_tables.hpp"

#ifdef KR_ENABLE_HIP_WAVE_TABLES
#include "kr/input_sha256.hpp"
#endif

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::hip_wave;

std::vector<TileRect> all(Grid g) {
    std::vector<TileRect> tiles;
    for (int l = 0; l < g.layers; ++l) tiles.push_back({l, 0, 0, g.width - 1, g.height - 1});
    return tiles;
}

void check_exact(std::span<const Cell> expected, std::span<const Cell> cells) {
    const auto parity = verify(expected, cells);
    REQUIRE(parity.mismatched_cells == 0);
    REQUIRE(parity.distance_mismatches == 0);
    REQUIRE(parity.overestimated_cells == 0);
}

std::vector<Cell> checked(FrozenWave w) {
    const auto s = std::make_shared<const FrozenWave>(std::move(w));
    HipWaveTableRing<2> ring;
    auto result = ring.read(1, [&] { return s; }, all(s->grid));
    check_exact(cpu_reference(*s), result.cells);
#ifdef KR_ENABLE_HIP_WAVE_TABLES
    REQUIRE(ring.telemetry().full_table_copies == 1);
    REQUIRE(result.readback_bytes == result.full_table_bytes);
#endif
    return result.cells;
}

TEST_CASE("HIP wave samples closed shapes and counts overlaps on each layer", "[hip_wave]") {
    const auto cells = checked({1, 1, {5, 3, 3, 1, -2, -1},
        {{Kind::Segment, 0, 0, 1, 0, -1, 0, 0},
         {Kind::Via, 0, 1, 0, 0, 0, 0, 1},
         {Kind::Pad, 0, 0, 1, 1, 0, 0, 0},
         {Kind::Zone, 0, 0, 0, 0, -2, -1, 0},
         {Kind::Segment, 0, 0, 0, 0, 0, 0, 0}}});
    CHECK(cells[7] == Cell{15, 5, 0});
    CHECK(cells[0] == Cell{8, 1, 0});
    CHECK(cells[6] == Cell{11, 3, 0});
    CHECK(cells[15 + 6] == Cell{2, 1, 0});
    CHECK(cells[15 + 5] == Cell{0, 0, 1});
    CHECK(cells[15 + 1] == Cell{0, 0, 0});  // sqrt(2) - 1
    CHECK(cells[30] == Cell{});
    CHECK(checked({1, 2, {1, 1, 1, 1}, {}}).front() == Cell{});
}

TEST_CASE("HIP wave exact projection, caps and wide products", "[hip_wave]") {
    auto sample = [](Copper p, int x, int y) {
        return checked({1, 2, {1, 1, 1, 1, x, y}, {p}}).front();
    };
    const Copper line{Kind::Segment, 0, 0, 0, 0, 30, 40, 5};
    CHECK(sample(line, 11, 23) == Cell{1, 1, 0});  // 5 nm normal
    CHECK(sample(line, 10, 23) == Cell{0, 0, 0});  // 5.8 nm normal
    CHECK(sample(line, 0, 25) == Cell{0, 0, 10});
    CHECK(sample(line, -6, -8) == Cell{0, 0, 5});
    CHECK(sample(line, 36, 48) == Cell{0, 0, 5});
    CHECK(sample({Kind::Pad, 0, 0, 11, 11, 2, 2, 2}, 14, 15) == Cell{0, 0, 3});
    const Copper big{Kind::Segment, 0, 0, -1000000000, -1000000000, 1000000000, 1000000000, 1000000000};
    CHECK(sample(big, -1000000000, 1000000000) == Cell{0, 0, 414213562});
    CHECK(sample(big, 500000000, -500000000) == Cell{1, 1, 0});
    CHECK(sample({Kind::Zone, 0, 0, 0, 0, 0, 0}, INT32_MAX, INT32_MAX) == Cell{0, 0, 3037000498u});
}

TEST_CASE("HIP wave planning unions overlapping, adjacent and repeated windows", "[hip_wave]") {
    const Grid g{6, 4, 2, 1};
    std::array<TileRect, 5> tiles{{{1, 0, 0, 1, 0}, {0, 1, 0, 3, 1}, {0, 3, 1, 5, 1},
                                  {0, 1, 0, 3, 1}, {0, 0, 2, 5, 3}}};
    const std::vector<Run> expected{{1, 3, 0}, {7, 19, 3}};
    CHECK(plan_tiles(g, tiles) == expected);
    std::reverse(tiles.begin(), tiles.end());
    CHECK(plan_tiles(g, tiles) == expected);
    CHECK(plan_tiles(g, {}).empty());
    CHECK(plan_tiles(g, all(g)) == std::vector<Run>{{0, 48, 0}});
    for (auto bad : std::array<TileRect, 4>{{{2, 0, 0, 0, 0}, {0, -1, 0, 0, 0},
                                             {0, 1, 0, 0, 0}, {0, 0, 0, 0, 4}}})
        CHECK_THROWS_AS(plan_tiles(g, {&bad, 1}), std::invalid_argument);
}

TEST_CASE("HIP wave rejects malformed geometry and detects parity errors", "[hip_wave]") {
    for (auto g : std::array<Grid, 4>{{{0, 1, 1, 1}, {1, 1, 1, 0},
                                       {INT32_MAX, 2, 1, 1}, {2, 1, 1, 1, INT32_MAX}}})
        CHECK_THROWS_AS(cpu_reference({1, 1, g, {}}), std::invalid_argument);
    for (auto bad : std::array<Copper, 6>{{{Kind::Via, 0, 0, 0, 0, 1, 0}, {Kind::Pad, 0, 1, 0, 0, 0, 0},
                                           {Kind::Zone, 0, 0, 0, 0, 1, 1, 1}, {Kind::Pad, 0, 0, 0, 0, 1, 1, -1},
                                           {Kind::Segment, 0, 0, INT32_MIN, 0, 1, 1}, {Kind(16), 0, 0, 0, 0, 0, 0}}})
        CHECK_THROWS_AS(cpu_reference({1, 1, {1, 1, 1, 1}, {bad}}), std::invalid_argument);
    const std::array<Cell, 2> ref{{{1, 1, 0}, {0, 0, 3}}}, bad{{{2, 1, 1}, {0, 1, 2}}};
    const auto parity = verify(ref, bad);
    CHECK(parity.mismatched_cells == 2);
    CHECK(parity.distance_mismatches == 2);
    CHECK(parity.overestimated_cells == 1);
    CHECK_THROWS_AS(verify(ref, {}), std::invalid_argument);
}

TEST_CASE("HIP wave ring fences changes before and during readback", "[hip_wave]") {
    HipWaveTableRing<2> ring;
    const Grid g{4, 4, 1, 1};
    auto make = [g](unsigned epoch, unsigned revision, int x) {
        return std::make_shared<const FrozenWave>(FrozenWave{epoch, revision, g, {{Kind::Via, 0, 0, x, 0, x, 0}}});
    };
    const auto a = make(1, 1, 0), b = make(1, 2, 1), c = make(2, 2, 2), d = make(2, 2, 3);
    const std::array<TileRect, 1> tile{{{0, 0, 0, 3, 0}}};
    CHECK_FALSE(ring.busy(1));
    CHECK_THROWS_AS(ring.prefetch(1, nullptr), std::invalid_argument);
    ring.prefetch(1, a);
    ring.prefetch(2, b);
    ring.prefetch(1, a);
    CHECK(ring.telemetry().builds == 2);
    CHECK(ring.read(1, [&] { return a; }, {}).cells.empty());
    CHECK(ring.telemetry().transfers == 0);
    int calls = 0;
    auto result = ring.read(1, [&] { return ++calls == 1 ? b : c; }, tile);
    CHECK(calls == 4);
#ifdef KR_ENABLE_HIP_WAVE_TABLES
    CHECK(ring.telemetry().transfers == 2);
    CHECK(ring.telemetry().readback_bytes == 2 * result.readback_bytes);
#endif
    CHECK(result.epoch == 2);
    CHECK(result.revision == 2);
    CHECK(result.cells[2].count == 1);
    CHECK(ring.telemetry().invalidations == 2);
    CHECK(ring.read(1, [&] { return d; }, tile).cells[3].count == 1);
    CHECK(ring.read(2, [&] { return b; }, tile).cells[1].count == 1);
    CHECK(ring.telemetry().builds == 5);
    CHECK_FALSE(ring.busy(2));
    CHECK(ring.read(3, [&] { return a; }, tile).cells[0].count == 1);
    CHECK(ring.telemetry().invalidations == 3);
    CHECK_THROWS_AS(ring.read(3, [&] { return ++calls % 2 ? a : b; }, tile), std::runtime_error);
    CHECK(ring.telemetry().full_table_copies == 0);
}

Snapshot dense_wave() {
    FrozenWave wave{4, 21, {256, 256, 4, 100000, -100000, -100000}, {}};
    std::uint32_t seed = 213;
    auto next = [&seed](unsigned limit) {
        seed = seed * 1664525u + 1013904223u;
        return int((seed >> 8) % limit);
    };
    for (int i = 0; i < 2048; ++i) {
        const int x = next(25600000), y = next(25600000), layer = next(4);
        const int r = next(120000);
        switch (i % 4) {
        case 0:
            wave.copper.push_back({Kind::Segment, layer, layer, x, y,
                                   x + next(1600000) - 800000, y + next(1600000) - 800000, r});
            break;
        case 1:
            wave.copper.push_back({Kind::Via, layer, 3, x, y, x, y, r});
            break;
        case 2:
            wave.copper.push_back({Kind::Pad, layer, layer, x, y, x + 160000, y + 120000, r});
            break;
        default:
            wave.copper.push_back({Kind::Zone, layer, layer, x, y, x + 380000, y + 470000});
        }
    }
    return std::make_shared<const FrozenWave>(std::move(wave));
}

TEST_CASE("HIP dense wave stays resident through selective reads and slot reuse", "[hip_wave][dense]") {
    auto state = dense_wave();
    const Source current = [&] { return state; };
    const auto reference = cpu_reference(*state);
    REQUIRE(reference.size() == 262144);
    HipWaveTableRing<2> ring;
    const auto& stats = ring.telemetry();
    const std::array<TileRect, 3> tiles{{{0, 32, 16, 95, 79}, {0, 64, 48, 127, 111}, {3, 0, 0, 63, 63}}};
    auto previous = ring.read(0, current, tiles);
    REQUIRE(previous.cells.size() == 3 * 64 * 64 - 32 * 32);
    REQUIRE(previous.runs.size() == 160);
    CHECK(stats.builds == 1);
    CHECK(stats.full_table_copies == 0);
#ifdef KR_ENABLE_HIP_WAVE_TABLES
    REQUIRE(stats.backend == Backend::Hip);
    REQUIRE(stats.vram_resident);
    REQUIRE_FALSE(stats.device_name.empty());
    CHECK(stats.upload_bytes == state->copper.size() * sizeof(Copper) + previous.runs.size() * sizeof(Run));
    CHECK(stats.transfers == 1);
    CHECK(stats.readback_bytes == previous.cells.size() * sizeof(Cell));
    CHECK(stats.readback_bytes * 100 < previous.full_table_bytes * 15);
    std::cout << stats.device_name << " resident=" << stats.vram_resident << " partial=" << stats.readback_bytes
              << "/" << previous.full_table_bytes << " transfers=" << stats.transfers << '\n';
    constexpr int repeats = 5;
    // Golden digest of the layer-major little-endian (flags, count, nm) triples.
    constexpr auto digest = "e3bd2fa302d775736ef60325026e7b23144e8be91662caca5a0688756c00757f";
    int observed_overlap = 0;
#else
    CHECK(stats.backend == Backend::CpuFallback);
    CHECK_FALSE(stats.vram_resident);
    CHECK(stats.upload_bytes == 0);
    CHECK(previous.readback_bytes == 0);
    constexpr int repeats = 1;
#endif
    for (int k = 1; k <= repeats; ++k) {
        ring.prefetch(k, state);
        // Finish the preceding wave's CPU checks after submitting the next one.
        for (auto r : previous.runs) {
            REQUIRE(std::equal(previous.cells.begin() + r.packed_offset,
                               previous.cells.begin() + r.packed_offset + r.count, reference.begin() + r.first));
        }
#ifdef KR_ENABLE_HIP_WAVE_TABLES
        observed_overlap += ring.busy(k);
#else
        CHECK_FALSE(ring.busy(k));
#endif
        // Reconstruct the table only in this parity test. Each request reads
        // 1/32 of the grid and no production path asks for an implicit copy.
        std::vector<Cell> table;
        for (int layer = 0; layer < 4; ++layer) {
            for (int y = 0; y < 256; y += 32) {
                const TileRect stripe{layer, 0, y, 255, y + 31};
                const auto part = ring.read(k, current, {&stripe, 1});
                REQUIRE(part.cells.size() == 8192);
                table.insert(table.end(), part.cells.begin(), part.cells.end());
            }
        }
        CHECK(stats.builds == unsigned(k + 1));
        check_exact(reference, table);
        previous = ring.read(k, current, tiles);
#ifdef KR_ENABLE_HIP_WAVE_TABLES
        static_assert(sizeof(Cell) == 12);
        const auto sha = kr::input_sha256({reinterpret_cast<const char*>(table.data()), table.size() * sizeof(Cell)});
        REQUIRE(sha == digest);
        std::cout << "wave=" << k << " cells=" << table.size() << " sha256=" << sha << '\n';
        CHECK(stats.transfers == 1 + 33 * unsigned(k));
        CHECK(stats.readback_bytes == (k + 1) * previous.readback_bytes + k * previous.full_table_bytes);
#endif
    }
#ifdef KR_ENABLE_HIP_WAVE_TABLES
    // Completion timing is diagnostic. Correctness must also hold when the GPU finishes early.
    std::cout << "prefetch still busy after CPU work=" << observed_overlap << "/" << repeats
              << " full_table_copies=" << stats.full_table_copies << '\n';
#endif
    CHECK(stats.full_table_copies == 0);
    CHECK(stats.invalidations == 0);

    // Replace an outstanding dense submission before its first read. Keep
    // the same grid so a missing fence would silently return plausible cells.
    ring.prefetch(repeats + 1, state);
    state = std::make_shared<const FrozenWave>(FrozenWave{4, 22, state->grid, {}});
    const auto replaced = ring.read(repeats + 1, current, tiles);
    CHECK(replaced.revision == 22);
    CHECK(stats.invalidations == 1);
    CHECK(stats.builds == repeats + 3);
    REQUIRE(replaced.cells.size() == previous.cells.size());
    CHECK(std::all_of(replaced.cells.begin(), replaced.cells.end(), [](Cell c) { return c == Cell{}; }));
    CHECK(replaced.cells != previous.cells);
    CHECK(stats.full_table_copies == 0);
}

}  // namespace
