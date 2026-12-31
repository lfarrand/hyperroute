// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/placer_hip.hpp"

#ifdef KR_ITEM217_CLI
#include "kr/cli.hpp"

#include <iostream>

// Standalone sweep only. Compile the unmodified route loop with its single
// grid call redirected here. The ordinary command still uses the CPU placer.
namespace kr {
static std::string filter;
GpuPlacerResult item217_grid(const PlacerBoard& board, const FloorplanSpec& floorplan,
                             const GpuPlacerOptions& options, const PlacerRouteScorer& scorer) {
    auto request = options;
    request.device = filter;
    auto result = hip_placer::place(board, floorplan, request, scorer);
    if (result.adapter) {
        const auto& d = *result.adapter;
        std::cout << "HIP " << d.ordinal << ' ' << d.gcnArchName << ' ' << d.integrated << ' '
                  << d.totalGlobalMem << ' ' << d.multiProcessorCount << ' ' << d.wave_size << '\n';
    }
    return result;
}
}  // namespace kr

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--device-name") {
            if (++i == argc || !*argv[i] || !kr::filter.empty()) return kr::kExitUsage;
            kr::filter = argv[i];
        } else {
            args.emplace_back(argv[i]);
        }
    }
    return kr::run_cli(args, std::cout, std::cerr);
}
#else
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <limits>

namespace {
using namespace kr;
using hip_placer::place;

PlacerBoard fixture() {
    PlacerBoard b;
    b.outline_um = {{1000, 2000}, {51000, 2000}, {51000, 32000}, {1000, 32000}};
    b.nets = {{"A", 2, 0}, {"B", 1, 0}};
    for (int i = 0; i < 6; ++i) {
        PlacerPart p;
        p.ref = std::string("U") + std::to_string(i);
        p.pos_um = {5000.0 + i * 3000, 5000};
        p.locked = i == 0;
        p.side = i == 5 ? PlacerSide::Back : PlacerSide::Front;
        p.local_courtyard_um = {-1000, -800, 1000, 800};
        p.pins = {{"1", "A", {-300, 0}, 100, false}, {"2", "B", {300, 0}, 100, false}};
        b.parts.push_back(p);
    }
    return b;
}

FloorplanSpec fence() {
    FloorplanBlock block;
    block.name = "west";
    block.refs = {"U1"};
    block.hard_fence_um = FloorplanBox{2000, 3000, 24000, 30000};
    block.hard_fence_exclusive = false;
    FloorplanSpec f;
    f.blocks.push_back(block);
    return f;
}

PlacerRouteScore score(const PlacerBoard&, std::uint64_t) {
    return {true, 0, 2, 2, 0, 1000, 0};
}

TEST_CASE("Item 217 selects by discrete capability even when the APU is first", "[hip_placer]") {
    using hip_placer::select_device;
    const std::vector<hip_placer::Device> devices{
        {0, "780M", "gfx1103", true, 100, 120, 32, 1},
        {2, "small", "gfx1100", false, 10, 120, 32, 1},
        {3, "large", "gfx1100", false, 24, 80, 32, 1},
        {5, "RX 7900 XTX", "gfx1100", false, 24, 96, 32, 1},
        {6, "other", "gfx900", false, 40, 128, 64, 1}};
    REQUIRE(select_device(devices)->ordinal == 5);
    CHECK(select_device(devices, "mall")->ordinal == 2);
    CHECK_FALSE(select_device(devices, "780M"));
    CHECK_FALSE(select_device({}));
}

TEST_CASE("Item 217 verifies and ranks every start and repeats all pose bits", "[hip_placer]") {
    auto b = fixture();
    b.parts[2].allowed_rotations_deg = {0, 90, 180, 270};
    const auto f = fence();
    GpuPlacerOptions o;
    std::vector<std::uint64_t> first;
    std::string report;
    for (int repeat = 0; repeat < 3; ++repeat) {
        std::vector<std::uint64_t> bits;
        unsigned calls = 0, kept = 0;
        o.keep_route = [&] { ++kept; };
        if (repeat) o.device = "7900 XTX";
        const auto r = place(b, f, o, [&](const PlacerBoard& c, std::uint64_t seed) {
            REQUIRE(seed == o.placement.seed + calls);
            const auto legality = verify_placement_legality(c, f, o.placement, &b);
            REQUIRE(legality.ok);
            CHECK(legality.courtyard_overlap_count == 0);
            CHECK(legality.hard_fence_violation_count == 0);
            CHECK(c.parts[0].pos_um.x == 5000);
            CHECK(c.parts[0].pos_um.y == 5000);
            CHECK(c.parts.back().side == PlacerSide::Back);
            const auto box = placer_part_courtyard_world(c.parts[1]);
            CHECK(box.x0 >= 2000);
            CHECK(box.x1 <= 24000);
            for (const auto& p : c.parts) {
                CHECK(is_part_on_board(c, p));
                for (double v : {p.pos_um.x, p.pos_um.y, p.angle_deg})
                    bits.push_back(std::bit_cast<std::uint64_t>(v));
                bits.push_back(static_cast<unsigned>(p.side));
            }
            const auto k = calls++;
            return PlacerRouteScore{true, k == 4, k == 0 ? 1 : 2, 2, k == 1 ? 1 : 0,
                                    k == 2 ? 2000.0 : k >= 4 ? 50.0 : 1000.0, 0};
        });
        INFO(r.to_json());
        REQUIRE(r.board);
        REQUIRE(calls == 8);
        CHECK(r.scored == r.starts);
        CHECK(r.selected_start == 5);
        CHECK(kept == 5);
#ifdef KR_HIP_PLACER
        REQUIRE(r.adapter);
        REQUIRE_FALSE(r.adapter->integrated);
        REQUIRE(r.adapter->device_name == "AMD Radeon RX 7900 XTX");
        REQUIRE(r.adapter->gcnArchName == "gfx1100");
        REQUIRE(r.variant == "hip-grid-lse");
        REQUIRE(r.fallback_reason.empty());
#else
        REQUIRE_FALSE(r.adapter);
        REQUIRE(r.variant == "cpu-grid-lse");
        REQUIRE_FALSE(r.fallback_reason.empty());
#endif
        if (!repeat) {
            first = bits;
            report = r.to_json();
        }
        CHECK(first == bits);
        CHECK(report == r.to_json());
    }
}

TEST_CASE("Item 217 fallback starts over on the CPU and preserves the grid reference", "[hip_placer]") {
    GpuPlacerOptions o;
    o.device = "780M";
    o.placement.max_global_iters = 3;
    auto b = fixture();
    auto fallback = place(b, {}, o, score);
    REQUIRE(fallback.board);
    CHECK_FALSE(fallback.adapter);
    CHECK_FALSE(fallback.fallback_reason.empty());
    o.cpu_reference = true;
    const auto cpu = place(b, {}, o, score);
    REQUIRE(cpu.board);
    CHECK(cpu.fallback_reason.empty());
    fallback.fallback_reason.clear();
    CHECK(cpu.to_json() == fallback.to_json());
    for (std::size_t i = 0; i < b.parts.size(); ++i) {
        CHECK(cpu.board->parts[i].pos_um.x == fallback.board->parts[i].pos_um.x);
        CHECK(cpu.board->parts[i].pos_um.y == fallback.board->parts[i].pos_um.y);
    }
}

TEST_CASE("Item 217 uses the odd pose buffer and both gradient terms", "[hip_placer]") {
    auto b = fixture();
    GpuPlacerOptions o;
    o.starts = 1;
    o.placement.max_global_iters = 3;
    o.placement.density_weight = 0;
    for (auto& n : b.nets) n.weight = 0;
    auto poses = [&] {
        const auto r = place(b, {}, o, score);
        REQUIRE(r.board);
#ifdef KR_HIP_PLACER
        REQUIRE(r.fallback_reason.empty());
#endif
        std::vector<double> values;
        for (const auto& p : r.board->parts) {
            values.push_back(p.pos_um.x);
            values.push_back(p.pos_um.y);
        }
        return values;
    };
    const auto initial = poses();
    b.nets[0].weight = 1;
    const auto wire = poses();
    CHECK(wire != initial);
    o.cpu_reference = true;
    CHECK(poses() == wire);
    o.cpu_reference = false;
    b.nets[0].weight = 0;
    o.placement.density_weight = 100;
    CHECK(poses() != initial);
}

TEST_CASE("Item 217 rejects invalid inputs, illegal poses and unusable routes", "[hip_placer]") {
    auto b = fixture();
    FloorplanSpec f;
    GpuPlacerOptions o;
    o.placement.max_global_iters = 3;
    PlacerRouteScorer route = score;
    SECTION("no router") { route = {}; }
    SECTION("no starts") { o.starts = 0; }
    SECTION("invalid board") { b.outline_um.clear(); }
    SECTION("out of float range") { b.nets.front().weight = 1e100; }
    SECTION("underflow") { o.placement.lse_gamma_um = 1e-100; }
    SECTION("infeasible fence") {
        f = fence();
        f.blocks[0].hard_fence_um = FloorplanBox{2000, 3000, 2001, 3001};
    }
    SECTION("off-board pad") { b.parts[0].pos_um.x = 0; }
    SECTION("locked overlap") {
        b.parts[1].locked = true;
        b.parts[1].pos_um = b.parts[0].pos_um;
    }
    SECTION("non-finite length") {
        route = [](const PlacerBoard&, std::uint64_t) {
            return PlacerRouteScore{true, 0, 2, 2, 0, std::numeric_limits<double>::infinity(), 0};
        };
    }
    const auto r = place(b, f, o, route);
    CHECK_FALSE(r.board);
    CHECK_FALSE(r.error.empty());
}
}  // namespace
#endif
