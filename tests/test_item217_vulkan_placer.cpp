// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/placer_vulkan.hpp"

#ifdef KR_ITEM217_CLI
// Standalone sweep only. Compile place_route_loop.cpp with its grid entry
// redirected to this function so the real CLI and route scorer stay intact.
#include "kr/cli.hpp"
#include <iostream>

namespace kr {
static std::string selector;

GpuPlacerResult place_board_discrete(const PlacerBoard& board, const FloorplanSpec& plan,
                                     const GpuPlacerOptions& options, const PlacerRouteScorer& scorer) {
    auto grid = options;
    grid.device = selector;
    auto result = place_board_vulkan(board, plan, grid,
        [&](const PlacerBoard& candidate, std::uint64_t seed) {
            const auto check = verify_placement_legality(candidate, plan, grid.placement, &board);
            unsigned outside = 0;
            for (const auto& part : candidate.parts)
                if (!part.pins.empty() && !is_part_on_board(candidate, part)) ++outside;
            std::cout << "checked " << check.courtyard_overlap_count << ' ' << check.violations.size()
                      << ' ' << outside << ' ' << check.locked_part_moved_count << '\n';
            return scorer(candidate, seed);
        });
    std::cout << "item217 " << result.to_json() << '\n';
    return std::move(result.placement);
}
}  // namespace kr

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--device-name") {
            if (!kr::selector.empty() || ++i == argc || !*argv[i]) return kr::kExitUsage;
            kr::selector = argv[i];
        } else {
            args.emplace_back(argv[i]);
        }
    }
    return kr::run_cli(args, std::cout, std::cerr);
}
#else
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>

namespace {
using namespace kr;

TEST_CASE("The grid requires a uniquely addressable discrete compute device", "[item217]") {
    VulkanPlacerDevice gpu{"Discrete B", 10, 20, 30, 40, 2, true, 4096, 32, 2048, 8, 64, 64};
    auto integrated = gpu;
    integrated.deviceType = 1;
    integrated.deviceName = "Integrated";
    auto other = gpu;
    other.deviceName = "Discrete A";
    std::array devices{integrated, gpu, other};
    auto automatic = select_placer_device(devices, "", 4096, 8);
    REQUIRE(automatic);
    CHECK(automatic->deviceName == other.deviceName);
    auto selected = select_placer_device(devices, "te B", 4096, 8);
    REQUIRE(selected);
    CHECK(selected->deviceName == gpu.deviceName);
    CHECK_FALSE(select_placer_device(devices, "Integrated", 4096, 8));
    CHECK_FALSE(select_placer_device(devices, "", 4097, 8));
    CHECK_FALSE(select_placer_device(devices, "", 4096, 9));
    CHECK_FALSE(select_placer_device(std::array{gpu, gpu}, "", 4096, 8));
    SECTION("compute queue") { gpu.compute_queue = false; }
    SECTION("push constants") { --gpu.push_bytes; }
    SECTION("shared memory") { --gpu.shared_bytes; }
    SECTION("workgroup size") { --gpu.size_x; }
    SECTION("invocations") { --gpu.invocations; }
    SECTION("unnamed") { gpu.deviceName.clear(); }
    CHECK_FALSE(select_placer_device(std::array{gpu}, "", 4096, 8));
}

TEST_CASE("The host checks the grid shader's instruction boundaries and workgroup", "[item217]") {
    std::array words{0x07230203u, 0x10000u, 0u, 5u, 0u, 0x60010u, 4u, 17u, 64u, 1u, 1u};
    REQUIRE(placer_shader_layout(words));
    CHECK_FALSE(placer_shader_layout({}));
    SECTION("missing group size") { words[5]++; }
    SECTION("bad magic") { words[0] = 0; }
    SECTION("short instruction") { words[5] = 0; }
    SECTION("truncated") { words[5] += 65536; }
    SECTION("different size") { words[8] = 32; }
    CHECK_FALSE(placer_shader_layout(words));
}

TEST_CASE("The Vulkan report keeps raw device identifiers and escapes names", "[item217]") {
    VulkanPlacement report;
    CHECK(report.to_json() == report.placement.to_json());
    report.adapter = VulkanPlacerDevice{"A\"\n", 10, 20, 30, 40, 2, true, 4096, 32, 2048, 8, 64, 64};
    report.placement.device = report.adapter->deviceName;
    CHECK(report.to_json().ends_with(R"("deviceName":"A\u0022\u000a","driverVersion":10,"apiVersion":20,"vendorID":30,"deviceID":40,"deviceType":2})"));
}

TEST_CASE("Eight grid starts keep the locked pose and fence on a dual-sided board", "[item217]") {
    PlacerBoard board;
    board.outline_um = {{1000, 2000}, {51000, 2000}, {51000, 32000}, {1000, 32000}};
    board.nets = {{"A", 2.0, 0.0}, {"B", 1.0, 0.0}};
    for (int i = 0; i < 6; ++i) {
        PlacerPart p;
        p.ref = "U" + std::to_string(i);
        p.pos_um = {5000.0 + i * 3000, 5000};
        p.locked = i == 0;
        p.local_courtyard_um = {-1000, -800, 1000, 800};
        if (i == 5) p.side = PlacerSide::Back;
        p.pins.push_back({"1", "A", {-300, 0}, 100, false});
        p.pins.push_back({"2", "B", {300, 0}, 100, false});
        board.parts.push_back(p);
    }
    FloorplanSpec plan;
    FloorplanBlock block;
    block.name = "left";
    block.refs = {"U1"};
    block.hard_fence_um = FloorplanBox{2000, 3000, 24000, 30000};
    block.hard_fence_exclusive = false;
    plan.blocks.push_back(block);
    GpuPlacerOptions options;
    REQUIRE(options.starts == 8);
    REQUIRE(options.placement.max_global_iters == 120);
    SECTION("selected backend") {}
    SECTION("explicit CPU") { options.cpu_reference = true; }
    SECTION("unavailable adapter") { options.device = "no such adapter"; }
    SECTION("integrated adapter excluded") { options.device = "Radeon(TM) Graphics"; }
    std::vector<std::uint64_t> first;
    std::string report;
    for (unsigned run = 0; run < 2; ++run) {
        std::vector<std::uint64_t> poses;
        unsigned seen = 0;
        const auto result = place_board_vulkan(board, plan, options,
            [&](const PlacerBoard& candidate, std::uint64_t seed) {
                const auto check = verify_placement_legality(candidate, plan, options.placement, &board);
                REQUIRE(check.ok);
                CHECK(check.courtyard_overlap_count == 0);
                CHECK(check.out_of_bounds_count == 0);
                CHECK(check.hard_fence_violation_count == 0);
                CHECK(check.locked_part_moved_count == 0);
                CHECK(seed == options.placement.seed + seen);
                for (const auto& p : candidate.parts) {
                    for (double v : {p.pos_um.x, p.pos_um.y, p.angle_deg})
                        poses.push_back(std::bit_cast<std::uint64_t>(v));
                    poses.push_back(static_cast<std::uint64_t>(p.side));
                }
                // Exercise the real score comparator. The sweep supplies the router.
                const auto k = seen++;
                return PlacerRouteScore{true, int(k == 0), k == 1 ? 9 : 10, 10,
                                        int(k == 2), k == 3 ? 2.0 : 1.0, 0};
            });
        INFO(result.to_json());
        REQUIRE(result.placement.board);
        REQUIRE(seen == 8);
        CHECK(result.placement.selected_start == 4);
#ifdef KR_REQUIRE_RX9070XT
        if (!options.cpu_reference && options.device.empty()) {
            REQUIRE(result.adapter);
            REQUIRE(result.adapter->deviceName == "AMD Radeon RX 9070 XT");
        }
#endif
        if (result.adapter) {
            CHECK_FALSE(options.cpu_reference);
            CHECK(options.device.empty());
            CHECK(result.adapter->deviceType == 2);
            CHECK(result.placement.device == result.adapter->deviceName);
            CHECK(result.placement.driver == std::to_string(result.adapter->driverVersion));
            CHECK(result.placement.variant == "vulkan-grid-lse");
            CHECK(result.placement.fallback_reason.empty());
        } else {
            CHECK(result.placement.device == "CPU");
            CHECK(result.placement.variant == "cpu-grid-lse");
            CHECK(result.placement.fallback_reason.empty() == options.cpu_reference);
        }
        if (!run) {
            first = poses;
            report = result.to_json();
        }
        CHECK(poses == first);
        CHECK(result.to_json() == report);
    }
}
}  // namespace
#endif
