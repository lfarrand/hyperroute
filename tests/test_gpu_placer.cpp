#include "kr/gpu_placer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstdlib>
#include <limits>

namespace {
using namespace kr;

PlacerBoard fixture() {
    PlacerBoard board;
    board.outline_um = {{1000, 2000}, {51000, 2000}, {51000, 32000}, {1000, 32000}};
    board.nets = {{"A", 2.0, 0.0}, {"B", 1.0, 0.0}};
    for (int i = 0; i < 6; ++i) {
        PlacerPart part;
        part.ref = "U" + std::to_string(i);
        part.pos_um = {5000.0 + i * 3000, 5000};
        part.locked = i == 0;
        part.local_courtyard_um = {-1000, -800, 1000, 800};
        if (i == 5) part.side = PlacerSide::Back;
        part.pins.push_back({"1", "A", {-300, 0}, 100, false});
        part.pins.push_back({"2", "B", {300, 0}, 100, false});
        board.parts.push_back(part);
    }
    return board;
}

GpuPlacerOptions settings() {
    GpuPlacerOptions options;
    options.starts = 4;
    options.placement.max_global_iters = 5;
    return options;
}

using Poses = std::vector<std::uint64_t>;

Poses poses(const PlacerBoard& board) {
    Poses result;
    for (const auto& part : board.parts) {
        for (double value : {part.pos_um.x, part.pos_um.y, part.angle_deg})
            result.push_back(std::bit_cast<std::uint64_t>(value));
        result.push_back(static_cast<std::uint64_t>(part.side));
    }
    return result;
}

PlacerRouteScore legal_score(const PlacerBoard&, std::uint64_t) {
    return {true, 0, 2, 2, 0, 1000, 0};
}

TEST_CASE("The grid placer repeats every start and checks each board before routing", "[gpu_placer]") {
    auto options = settings();
    SECTION("Use the selected device") {}
    SECTION("Use the CPU reference") { options.cpu_reference = true; }
    const auto board = fixture();
    FloorplanSpec floorplan;
    FloorplanBlock block;
    block.name = "left";
    block.refs = {"U1"};
    block.hard_fence_um = FloorplanBox{2000, 3000, 24000, 30000};
    block.hard_fence_exclusive = false;
    floorplan.blocks.push_back(block);
    std::vector<Poses> first;
    unsigned kept = 0;
    options.keep_route = [&] { ++kept; };
    std::string report;
    for (int repeat = 0; repeat < 3; ++repeat) {
        std::vector<Poses> seen;
        const auto result = place_board_gpu(board, floorplan, options,
            [&](const PlacerBoard& candidate, std::uint64_t seed) {
                const auto check = verify_placement_legality(candidate, floorplan, options.placement, &board);
                CHECK(check.ok);
                CHECK(check.courtyard_overlap_count == 0);
                CHECK(check.courtyard_overlap_area_um2 == 0);
                CHECK(candidate.parts.front().pos_um.x == 5000);
                CHECK(candidate.parts.front().pos_um.y == 5000);
                const auto box = placer_part_courtyard_world(candidate.parts[1]);
                CHECK(box.x0 >= 2000);
                CHECK(box.x1 <= 24000);
                CHECK(seed == options.placement.seed + seen.size());
                seen.push_back(poses(candidate));
                auto score = legal_score(candidate, seed);
                if (seen.size() == 1) score.routed_connections = 1;
                return score;
            });
        INFO(result.to_json());
        REQUIRE(result.board);
        REQUIRE(seen.size() == options.starts);
        CHECK(result.scored == seen.size());
        CHECK(seen[0] != seen[1]);
        CHECK(result.selected_start == 1);
        CHECK(kept == 2);
        kept = 0;
        CHECK(poses(*result.board) == seen[1]);
        CHECK_FALSE(result.device.empty());
        CHECK_FALSE(result.driver.empty());
        CHECK(result.to_json().find("\"device\":\"" + result.device + "\"") != std::string::npos);
        CHECK(result.to_json().find("\"driver\":\"" + result.driver + "\"") != std::string::npos);
        CHECK(result.to_json().find("\"variant\":\"" + result.variant + "\"") != std::string::npos);
#ifdef __APPLE__
        if (!options.cpu_reference && std::getenv("KR_REQUIRE_METAL_PLACER")) {
            REQUIRE(result.fallback_reason.empty());
            REQUIRE(result.variant == "metal-grid-lse");
        }
#endif
        if (!options.cpu_reference && result.fallback_reason.empty()) {
            CHECK((result.variant == "vulkan-grid-lse" || result.variant == "metal-grid-lse"));
            CHECK(result.driver != "none");
        } else {
            CHECK(result.device == "CPU");
            CHECK(result.variant == "cpu-grid-lse");
        }
        if (repeat == 0) {
            first = seen;
            report = result.to_json();
        }
        CHECK(seen == first);
        CHECK(result.to_json() == report);
    }
}

TEST_CASE("The grid and the net weights both change the search", "[gpu_placer]") {
    auto options = settings();
    SECTION("Use the selected device") {}
    SECTION("Use the CPU reference") { options.cpu_reference = true; }
    auto board = fixture();
    options.placement.density_weight = 0;
    for (auto& net : board.nets) net.weight = 0;
    const auto initial = place_board_gpu(board, {}, options, legal_score);
    REQUIRE(initial.board);
    board.nets.front().weight = 1;
    const auto wire = place_board_gpu(board, {}, options, legal_score);
    REQUIRE(wire.board);
    auto baseline = *initial.board;
    baseline.nets = board.nets;
    CHECK(compute_weighted_hpwl(*wire.board) < compute_weighted_hpwl(baseline));
    board.nets.front().weight = 0;
    options.placement.density_weight = 20;
    const auto density = place_board_gpu(board, {}, options, legal_score);
    REQUIRE(density.board);
    CHECK(poses(*density.board) != poses(*initial.board));
}

TEST_CASE("An unavailable device uses the CPU reference and leaves the default placer unchanged", "[gpu_placer]") {
    const auto board = fixture();
    const auto before = place_board(board);
    REQUIRE(before.ok);
    auto options = settings();
    options.device = "No such Vulkan adapter";
    const auto fallback = place_board_gpu(board, {}, options, legal_score);
    REQUIRE(fallback.board);
    CHECK_FALSE(fallback.fallback_reason.empty());
    CHECK(fallback.device == "CPU");
    options.cpu_reference = true;
    const auto reference = place_board_gpu(board, {}, options, legal_score);
    REQUIRE(reference.board);
    CHECK(reference.fallback_reason.empty());
    CHECK(poses(*fallback.board) == poses(*reference.board));
    const auto after = place_board(board);
    CHECK(poses(after.board) == poses(before.board));
    CHECK(after.report.to_json() == before.report.to_json());
}

TEST_CASE("The grid placer rejects invalid inputs and illegal starts", "[gpu_placer]") {
    auto board = fixture();
    auto options = settings();
    FloorplanSpec floorplan;
    SECTION("No start") { options.starts = 0; }
    SECTION("The step is invalid") { options.placement.lse_gamma_um = 0; }
    SECTION("The smoothing length exceeds the shader range") {
        options.placement.lse_gamma_um = std::numeric_limits<double>::max();
    }
    SECTION("The input has no outline") { board.outline_um.clear(); }
    SECTION("No quarter turn is permitted") { board.parts[2].allowed_rotations_deg = {45}; }
    SECTION("The locked parts overlap") {
        board.parts[1].locked = true;
        board.parts[1].pos_um = board.parts[0].pos_um;
    }
    SECTION("The locked part is outside its hard fence") {
        FloorplanBlock block;
        block.name = "right";
        block.refs = {"U0"};
        block.hard_fence_um = FloorplanBox{26000, 3000, 49000, 30000};
        floorplan.blocks.push_back(block);
    }
    unsigned calls = 0;
    const auto result = place_board_gpu(board, floorplan, options, [&](const PlacerBoard&, std::uint64_t) {
        ++calls;
        return PlacerRouteScore{};
    });
    CHECK(calls == 0);
    CHECK_FALSE(result.board);
    CHECK_FALSE(result.error.empty());
    CHECK(result.to_json().find("\"selected_start\":null") != std::string::npos);
}

TEST_CASE("A failed route or a new violation cannot win", "[gpu_placer]") {
    auto options = settings();
    options.cpu_reference = true;
    auto result = place_board_gpu(fixture(), {}, options, [](const PlacerBoard&, std::uint64_t seed) {
        return PlacerRouteScore{seed % 2 == 0, int(seed % 2 == 0), 2, 2, 0, 1000, 0};
    });
    CHECK(result.scored == options.starts);
    CHECK_FALSE(result.board);
    CHECK_FALSE(result.error.empty());
    result.device = "A\"B\\C\n";
    CHECK(result.to_json().find("A\\\"B\\\\C\\u000a") != std::string::npos);
}
}  // namespace
