// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <string>
#include <string_view>
#include <vector>

#include "kr/placement_io.hpp"
#include "kr/thermal_placement.hpp"

using namespace kr;

namespace {

PlacerBoard make_rect_board(const std::string& name, double w_mm, double h_mm) {
    PlacerBoard b;
    b.name = name;
    const double w = w_mm * 1000.0;
    const double h = h_mm * 1000.0;
    b.outline_um = {{0.0, 0.0}, {w, 0.0}, {w, h}, {0.0, h}};
    return b;
}

PlacerPart make_part(
    const std::string& ref,
    double x_mm,
    double y_mm,
    double half_w_mm,
    double half_h_mm,
    bool locked = false,
    PlacerSide side = PlacerSide::Front) {
    PlacerPart p;
    p.ref = ref;
    p.pos_um = {x_mm * 1000.0, y_mm * 1000.0};
    p.local_courtyard_um = {
        -half_w_mm * 1000.0, -half_h_mm * 1000.0,
        half_w_mm * 1000.0, half_h_mm * 1000.0};
    p.locked = locked;
    p.side = side;
    p.pins = {
        PlacerPin{"1", "", {-0.5 * half_w_mm * 1000.0, 0.0}, 200.0, false},
        PlacerPin{"2", "", {0.5 * half_w_mm * 1000.0, 0.0}, 200.0, false},
    };
    return p;
}

void connect_pin(PlacerBoard& b, const std::string& ref, const std::string& pin_name,
                 const std::string& net_name) {
    for (auto& p : b.parts) {
        if (p.ref == ref) {
            for (auto& pin : p.pins) {
                if (pin.name == pin_name) {
                    pin.net_name = net_name;
                    return;
                }
            }
        }
    }
}

void add_net(PlacerBoard& b, const std::string& name, double weight = 1.0) {
    PlacerNet n;
    n.name = name;
    n.weight = weight;
    b.nets.push_back(std::move(n));
}

const PlacerPart& find_part(const PlacerBoard& b, std::string_view ref) {
    for (const auto& p : b.parts) {
        if (p.ref == ref) return p;
    }
    FAIL("part not found: " << ref);
    return b.parts.front();
}

const ThermalPartEval& find_eval(const std::vector<ThermalPartEval>& parts,
                                 std::string_view ref) {
    for (const auto& p : parts) {
        if (p.ref == ref) return p;
    }
    FAIL("thermal eval not found: " << ref);
    return parts.front();
}

// Synthetic board modelled after Lee's example: a high-power buck inductor (L1, 2.5 W)
// beside derating capacitors (C1, C2, C3, explicit limit 65 C / 40 C rise) plus a
// locked power input connector (J1), switcher IC (U1), and load resistors (R1, R2).
struct SyntheticInductorCapBenchmark {
    PlacerBoard board;
    std::vector<ThermalPartSpec> specs;
    PlacerOptions placer_opt;
    ThermalPlacementCopperModel copper;
};

SyntheticInductorCapBenchmark make_synthetic_inductor_cap_benchmark() {
    SyntheticInductorCapBenchmark bm;
    // Physically realistic 100 mm x 70 mm buck converter PCB so 2.5 W inductor heating
    // exceeds the 65 C (40 C rise) capacitor limit when clustered, and can be cooled
    // back below the limit by thermal-aware separation.
    bm.board = make_rect_board("synthetic_inductor_cap_derating", 100.0, 70.0);

    // Locked input connector on left edge anchors the power stage.
    bm.board.parts.push_back(make_part("J1", 8.0, 35.0, 3.0, 4.0, /*locked=*/true));
    // High-power buck inductor (large 10 mm x 10 mm body) and controller IC.
    bm.board.parts.push_back(make_part("L1", 25.0, 35.0, 5.0, 5.0, /*locked=*/false));
    bm.board.parts.push_back(make_part("U1", 18.0, 22.0, 3.0, 3.0, /*locked=*/false));
    // Electrolytic / ceramic output capacitors with explicit derating limits.
    bm.board.parts.push_back(make_part("C1", 36.0, 35.0, 2.5, 2.5, /*locked=*/false));
    bm.board.parts.push_back(make_part("C2", 36.0, 44.0, 2.5, 2.5, /*locked=*/false));
    bm.board.parts.push_back(make_part("C3", 36.0, 26.0, 2.5, 2.5, /*locked=*/false));
    // Output load resistors near right side.
    bm.board.parts.push_back(make_part("R1", 80.0, 45.0, 2.0, 1.5, /*locked=*/false));
    bm.board.parts.push_back(make_part("R2", 80.0, 25.0, 2.0, 1.5, /*locked=*/false));

    // Nets pull L1 toward J1/U1 and pull C1..C3 right next to L1 when thermal term is OFF.
    add_net(bm.board, "VIN", 1.5);
    connect_pin(bm.board, "J1", "1", "VIN");
    connect_pin(bm.board, "U1", "1", "VIN");

    add_net(bm.board, "SW", 2.0);
    connect_pin(bm.board, "U1", "2", "SW");
    connect_pin(bm.board, "L1", "1", "SW");

    add_net(bm.board, "VOUT", 1.5);
    connect_pin(bm.board, "L1", "2", "VOUT");
    connect_pin(bm.board, "C1", "1", "VOUT");
    connect_pin(bm.board, "C2", "1", "VOUT");
    connect_pin(bm.board, "C3", "1", "VOUT");
    connect_pin(bm.board, "R1", "1", "VOUT");
    connect_pin(bm.board, "R2", "1", "VOUT");

    add_net(bm.board, "GND", 0.8);
    connect_pin(bm.board, "J1", "2", "GND");
    connect_pin(bm.board, "C1", "2", "GND");
    connect_pin(bm.board, "C2", "2", "GND");
    connect_pin(bm.board, "C3", "2", "GND");
    connect_pin(bm.board, "R1", "2", "GND");
    connect_pin(bm.board, "R2", "2", "GND");

    // Explicit thermal specs from part data (never guessed by component refdes).
    bm.specs = {
        ThermalPartSpec{"L1", 2.5, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"U1", 0.6, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"C1", 0.0, std::nullopt, 65.0, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"C2", 0.0, std::nullopt, 65.0, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"C3", 0.0, std::nullopt, 65.0, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"R1", 0.1, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"R2", 0.1, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
    };

    bm.placer_opt.mode = PlacerMode::All;
    bm.placer_opt.courtyard_margin_um = 500.0;
    bm.placer_opt.placement_grid_um = 500.0;
    bm.placer_opt.seed = 7;

    bm.copper.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    bm.copper.layer_copper_fill_fraction = {0.35, 0.35};
    return bm;
}

// Custom facet with comma decimal separator and dot thousands grouping to verify locale safety.
struct CommaDecimalPunct : std::numpunct<char> {
    char do_decimal_point() const override { return ','; }
    char do_thousands_sep() const override { return '.'; }
    std::string do_grouping() const override { return "\3"; }
};

}  // namespace

TEST_CASE("Thermal placement: zero-power byte-for-byte identity with item 46 placer",
          "[thermal_placement]") {
    auto bm = make_synthetic_inductor_cap_benchmark();
    bm.board.keepouts.push_back(PlacerKeepout::from_box("KO1", {24000.0, 0.0, 30000.0, 6000.0}));

    // All part powers explicitly 0.0 W (even with temp limits set).
    std::vector<ThermalPartSpec> zero_specs = bm.specs;
    for (auto& s : zero_specs) s.power_w = 0.0;

    const PlacerResult base = place_board(bm.board, {}, bm.placer_opt);
    REQUIRE(base.ok);

    ThermalPlacementOptions th_opt;
    th_opt.thermal_weight = 4.0;
    const ThermalPlacementResult th = place_board_with_thermals(
        bm.board, zero_specs, {}, bm.placer_opt, bm.copper, th_opt);
    REQUIRE(th.ok);
    REQUIRE(th.report.used_zero_power_fast_path);
    REQUIRE(th.report.simulated);
    REQUIRE(th.report.disclaimer == kThermalDcDisclaimer);
    REQUIRE(th.report.legality.ok);

    // Byte-for-byte identity of every part coordinate, rotation, side, HPWL, and placer JSON.
    REQUIRE(th.board.parts.size() == base.board.parts.size());
    for (std::size_t i = 0; i < base.board.parts.size(); ++i) {
        const auto& a = base.board.parts[i];
        const auto& b = th.board.parts[i];
        REQUIRE(a.ref == b.ref);
        REQUIRE(std::bit_cast<std::uint64_t>(a.pos_um.x) ==
                std::bit_cast<std::uint64_t>(b.pos_um.x));
        REQUIRE(std::bit_cast<std::uint64_t>(a.pos_um.y) ==
                std::bit_cast<std::uint64_t>(b.pos_um.y));
        REQUIRE(std::bit_cast<std::uint64_t>(a.angle_deg) ==
                std::bit_cast<std::uint64_t>(b.angle_deg));
        REQUIRE(a.side == b.side);
    }
    REQUIRE(std::bit_cast<std::uint64_t>(th.report.hpwl_um) ==
            std::bit_cast<std::uint64_t>(base.report.final_weighted_hpwl_um));
    REQUIRE(th.report.placer_report.to_json() == base.report.to_json());

    // Also verify thermal_weight == 0.0 with non-zero powers reproduces item 46 byte-for-byte,
    // while still reporting simulated full-solver temperatures for comparison.
    ThermalPlacementOptions zero_weight_opt;
    zero_weight_opt.thermal_weight = 0.0;
    const ThermalPlacementResult zw = place_board_with_thermals(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, zero_weight_opt);
    REQUIRE(zw.ok);
    REQUIRE(zw.report.used_zero_power_fast_path);
    REQUIRE(zw.report.full_solves_run == 1);
    REQUIRE(zw.report.final_peak_rise_c > 5.0);
    for (std::size_t i = 0; i < base.board.parts.size(); ++i) {
        REQUIRE(std::bit_cast<std::uint64_t>(zw.board.parts[i].pos_um.x) ==
                std::bit_cast<std::uint64_t>(base.board.parts[i].pos_um.x));
        REQUIRE(std::bit_cast<std::uint64_t>(zw.board.parts[i].pos_um.y) ==
                std::bit_cast<std::uint64_t>(base.board.parts[i].pos_um.y));
    }
}

TEST_CASE("Thermal placement: two heat sources move apart under thermal term alone",
          "[thermal_placement]") {
    PlacerBoard board = make_rect_board("two_hot_sources", 60.0, 40.0);
    board.parts.push_back(make_part("Q1", 27.0, 20.0, 3.0, 3.0));
    board.parts.push_back(make_part("Q2", 33.0, 20.0, 3.0, 3.0));
    add_net(board, "N1", 1.0);
    connect_pin(board, "Q1", "1", "N1");
    connect_pin(board, "Q2", "1", "N1");

    PlacerOptions p_opt;
    p_opt.mode = PlacerMode::All;
    p_opt.courtyard_margin_um = 500.0;
    p_opt.placement_grid_um = 500.0;

    std::vector<ThermalPartSpec> specs{
        ThermalPartSpec{"Q1", 1.5, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"Q2", 1.5, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
    };

    ThermalPlacementCopperModel copper;
    copper.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    copper.layer_copper_fill_fraction = {0.5, 0.5};

    ThermalPlacementOptions off_opt;
    off_opt.thermal_weight = 0.0;
    const ThermalPlacementResult off = place_board_with_thermals(
        board, specs, {}, p_opt, copper, off_opt);
    REQUIRE(off.ok);
    const double sep_off =
        norm(find_part(off.board, "Q1").pos_um - find_part(off.board, "Q2").pos_um);

    ThermalPlacementOptions pure_th_opt;
    pure_th_opt.wirelength_weight = 0.0;
    pure_th_opt.thermal_weight = 2.0;
    const ThermalPlacementResult on = place_board_with_thermals(
        board, specs, {}, p_opt, copper, pure_th_opt);
    REQUIRE(on.ok);
    REQUIRE(on.report.legality.ok);
    REQUIRE(verify_placement_legality(on.board, {}, p_opt, &board).ok);

    const double sep_on =
        norm(find_part(on.board, "Q1").pos_um - find_part(on.board, "Q2").pos_um);
    CHECK(sep_on > sep_off + 15000.0);
    CHECK(on.report.final_peak_rise_c < off.report.final_peak_rise_c);
}

TEST_CASE("Thermal placement: hot part moves away from limited part and honors hard constraints",
          "[thermal_placement]") {
    PlacerBoard board = make_rect_board("hot_vs_limited_fenced", 60.0, 40.0);
    // Locked sensitive part named "R99" (explicit limit — proves limits never depend on refdes!).
    // Also add "C1" with NO temp_limit_c to prove "C" prefix is never guessed as limited.
    board.parts.push_back(make_part("R99", 10.0, 20.0, 2.5, 2.5, /*locked=*/true));
    board.parts.push_back(make_part("U1", 18.0, 20.0, 3.0, 3.0, /*locked=*/false));
    board.parts.push_back(make_part("C1", 50.0, 20.0, 2.0, 2.0, /*locked=*/false));
    board.keepouts.push_back(PlacerKeepout::from_box("KO_MID", {25000.0, 15000.0, 30000.0, 25000.0}));

    add_net(board, "SIG", 1.0);
    connect_pin(board, "R99", "2", "SIG");
    connect_pin(board, "U1", "1", "SIG");

    // Hard fence confines U1 to [6..36 mm] x [6..34 mm], so hard constraints bind cleanly.
    FloorplanSpec fp;
    FloorplanBlock blk;
    blk.name = "hot_zone";
    blk.domain = "power";
    blk.refs = {"U1"};
    blk.hard_fence_um = FloorplanBox{6000.0, 6000.0, 36000.0, 34000.0};
    blk.hard_fence_exclusive = false;
    fp.blocks.push_back(blk);

    PlacerOptions p_opt;
    p_opt.mode = PlacerMode::All;
    p_opt.courtyard_margin_um = 500.0;
    p_opt.placement_grid_um = 500.0;

    std::vector<ThermalPartSpec> specs{
        ThermalPartSpec{"U1", 2.0, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"R99", 0.0, std::nullopt, 55.0, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"C1", 0.0, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
    };

    ThermalPlacementCopperModel copper;
    copper.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    copper.layer_copper_fill_fraction = {0.4, 0.4};

    ThermalPlacementOptions off_opt;
    off_opt.thermal_weight = 0.0;
    const ThermalPlacementResult off = place_board_with_thermals(
        board, specs, fp, p_opt, copper, off_opt);
    REQUIRE(off.ok);

    ThermalPlacementOptions on_opt;
    on_opt.thermal_weight = 8.0;
    on_opt.full_solve_every_k_steps = 2;
    const ThermalPlacementResult on = place_board_with_thermals(
        board, specs, fp, p_opt, copper, on_opt);
    REQUIRE(on.ok);
    REQUIRE(on.report.legality.ok);
    REQUIRE(on.report.legality.hard_fence_violation_count == 0);
    REQUIRE(on.report.legality.keepout_collision_count == 0);
    REQUIRE(on.report.legality.locked_part_moved_count == 0);
    REQUIRE(verify_placement_legality(on.board, fp, p_opt, &board).ok);

    const double dist_off =
        norm(find_part(off.board, "U1").pos_um - find_part(off.board, "R99").pos_um);
    const double dist_on =
        norm(find_part(on.board, "U1").pos_um - find_part(on.board, "R99").pos_um);
    CHECK(dist_on > dist_off + 5000.0);

    // Verify "R99" got explicit limit treatment and "C1" had NO guessed limit.
    const auto& r99_off = find_eval(off.report.parts, "R99");
    const auto& r99_on = find_eval(on.report.parts, "R99");
    const auto& c1_on = find_eval(on.report.parts, "C1");
    REQUIRE(r99_on.limit_c.has_value());
    REQUIRE(*r99_on.limit_c == Catch::Approx(55.0));
    REQUIRE_FALSE(c1_on.limit_c.has_value());
    REQUIRE(c1_on.margin_violation_c == 0.0);
    CHECK(r99_on.full_solver_rise_c < r99_off.full_solver_rise_c - 1.5);
}

TEST_CASE("The thermal search obeys the gap rules of the board", "[thermal_placement][placement_rules]") {
    PlacerBoard board = make_rect_board("gap_rule", 40.0, 30.0);
    board.parts.push_back(make_part("U1", 10.0, 15.0, 3.0, 3.0, /*locked=*/true));
    board.parts.push_back(make_part("U2", 15.0, 15.0, 3.0, 3.0, /*locked=*/false));
    board.parts.push_back(make_part("C1", 20.0, 15.0, 2.0, 2.0, /*locked=*/false));
    add_net(board, "SIG", 1.0);
    connect_pin(board, "U1", "1", "SIG");
    connect_pin(board, "U2", "1", "SIG");
    connect_pin(board, "C1", "1", "SIG");
    KiCadDesignRules rules;
    rules.placement_rules = parse_placement_rules(
        "(rule gap (constraint courtyard_clearance (min 2mm)))"
        "(rule rim (constraint physical_clearance (min 3mm)) (condition \"B.Layer == 'Edge.Cuts'\"))");
    PlacementBoard one;  // Each part of the board has the class of this part.
    one.parts.resize(1);
    one.parts[0].front_courtyard.bbox_um = Box{0.0, 0.0, 1.0, 1.0};
    board.rules = PlacementRuleTable::build(one, rules);

    PlacerOptions options;
    options.mode = PlacerMode::All;
    const std::vector<ThermalPartSpec> specs{
        ThermalPartSpec{"U1", 1.0, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"U2", 2.0, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt}};
    ThermalPlacementCopperModel copper;
    copper.stackup = ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    copper.layer_copper_fill_fraction = {0.4, 0.4};
    ThermalPlacementOptions thermal;
    thermal.thermal_weight = 8.0;
    const auto res = place_board_with_thermals(board, specs, {}, options, copper, thermal);
    REQUIRE(res.ok);
    CHECK(verify_placement_legality(res.board, {}, options, &board).ok);
    for (std::size_t i = 0; i < 3; ++i) {
        const Box a = placer_part_courtyard_world(res.board.parts[i]);
        CHECK(std::min({a.x0, a.y0, 40000.0 - a.x1, 30000.0 - a.y1}) >= 3000.0 - 0.1);
        for (std::size_t j = 0; j < i; ++j) {
            const Box b = placer_part_courtyard_world(res.board.parts[j]);
            CHECK(std::hypot(std::max({0.0, a.x0 - b.x1, b.x0 - a.x1}),
                             std::max({0.0, a.y0 - b.y1, b.y0 - a.y1})) >= 2010.0 - 0.1);
        }
    }
}

TEST_CASE("Thermal placement: Lee's synthetic inductor + derating capacitors benchmark & trade-off",
          "[thermal_placement]") {
    const auto bm = make_synthetic_inductor_cap_benchmark();

    ThermalPlacementOptions off_opt;
    off_opt.thermal_weight = 0.0;
    off_opt.full_solve_every_k_steps = 3;
    const ThermalPlacementResult off = place_board_with_thermals(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, off_opt);
    REQUIRE(off.ok);
    REQUIRE(off.report.legality.ok);

    ThermalPlacementOptions on_opt;
    on_opt.thermal_weight = 4.0;
    on_opt.full_solve_every_k_steps = 3;
    const ThermalPlacementResult on = place_board_with_thermals(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, on_opt);
    REQUIRE(on.ok);
    REQUIRE(on.report.legality.ok);
    REQUIRE(on.report.simulated);
    REQUIRE(on.report.disclaimer == kThermalDcDisclaimer);
    REQUIRE(on.report.full_solves_run >= 2);
    REQUIRE(verify_placement_legality(on.board, {}, bm.placer_opt, &bm.board).ok);

    // Independently verify using item 45's full 3D solver (solve_placement_thermal_full ->
    // solve_thermal_steady) that capacitor temperature rise is strictly lower by > 2.0 C.
    const ThermalSolveResult full_off =
        solve_placement_thermal_full(off.board, bm.specs, bm.copper, off_opt);
    const ThermalSolveResult full_on =
        solve_placement_thermal_full(on.board, bm.specs, bm.copper, on_opt);
    REQUIRE(full_off.ok);
    REQUIRE(full_on.ok);

    auto max_cap_rise = [&](const PlacerBoard& b, const ThermalSolveResult& sol) -> double {
        double best = 0.0;
        for (const char* ref : {"C1", "C2", "C3"}) {
            const auto& p = find_part(b, ref);
            const double rise = sol.sample_temp_c(0, p.pos_um) - on_opt.ambient_temp_c;
            best = std::max(best, rise);
        }
        return best;
    };

    const double cap_rise_off = max_cap_rise(off.board, full_off);
    const double cap_rise_on = max_cap_rise(on.board, full_on);
    INFO("Synthetic Lee inductor/cap benchmark: cap_rise_off=" << cap_rise_off
         << " C, cap_rise_on=" << cap_rise_on << " C, delta=" << (cap_rise_off - cap_rise_on)
         << " C, hpwl_off=" << off.report.hpwl_um << " um, hpwl_on=" << on.report.hpwl_um << " um");
    CHECK(cap_rise_off - cap_rise_on > 2.0);
    CHECK(on.report.final_peak_limited_rise_c < off.report.final_peak_limited_rise_c - 2.0);

    // Weight trade-off sweep: peak capacitor rise decreases monotonically as weight increases.
    const std::vector<double> weights{0.0, 0.25, 1.0, 4.0, 16.0};
    const ThermalTradeoffSweepResult sweep = sweep_thermal_weight_tradeoff(
        bm.board, bm.specs, weights, {}, bm.placer_opt, bm.copper, on_opt);
    REQUIRE(sweep.ok);
    REQUIRE(sweep.simulated);
    REQUIRE(sweep.disclaimer == kThermalDcDisclaimer);
    REQUIRE(sweep.points.size() == weights.size());

    for (std::size_t i = 0; i < sweep.points.size(); ++i) {
        REQUIRE(sweep.points[i].ok);
        REQUIRE(sweep.points[i].legal);
        REQUIRE(sweep.points[i].simulated);
        if (i > 0) {
            INFO("weight[" << i - 1 << "]=" << sweep.points[i - 1].thermal_weight
                 << " rise=" << sweep.points[i - 1].peak_limited_rise_c
                 << " -> weight[" << i << "]=" << sweep.points[i].thermal_weight
                 << " rise=" << sweep.points[i].peak_limited_rise_c);
            CHECK(sweep.points[i].peak_limited_rise_c <=
                  sweep.points[i - 1].peak_limited_rise_c);
        }
    }
    CHECK(sweep.points.front().peak_limited_rise_c - sweep.points.back().peak_limited_rise_c > 2.0);
    CHECK(sweep.points.back().hpwl_um >= sweep.points.front().hpwl_um);

    const std::string sweep_json = sweep.to_json();
    CHECK(sweep_json.find("\"simulated\": true") != std::string::npos);
    CHECK(sweep_json.find(kThermalDcDisclaimer) != std::string::npos);

    // Regression test: verify monotone trade-off curve holds across different placer seeds
    // (different initial legal basins, matching cross-platform baseline variations).
    for (std::uint64_t alt_seed : {std::uint64_t{1}, std::uint64_t{42}}) {
        PlacerOptions alt_popt = bm.placer_opt;
        alt_popt.seed = alt_seed;
        const ThermalTradeoffSweepResult alt_sw = sweep_thermal_weight_tradeoff(
            bm.board, bm.specs, weights, {}, alt_popt, bm.copper, on_opt);
        REQUIRE(alt_sw.ok);
        REQUIRE(alt_sw.points.size() == weights.size());
        for (std::size_t i = 0; i < alt_sw.points.size(); ++i) {
            REQUIRE(alt_sw.points[i].ok);
            REQUIRE(alt_sw.points[i].legal);
            if (i > 0) {
                CHECK(alt_sw.points[i].peak_limited_rise_c <=
                      alt_sw.points[i - 1].peak_limited_rise_c);
            }
        }
        CHECK(alt_sw.points.front().peak_limited_rise_c -
                  alt_sw.points.back().peak_limited_rise_c >
              2.0);
    }
}

TEST_CASE("Thermal placement: 20-candidate kernel vs full-solver Spearman rho >= 0.90 & edge correction",
          "[thermal_placement]") {
    const auto bm = make_synthetic_inductor_cap_benchmark();

    // Configuration 1: Uniform 2-layer board (stated per-layer copper fill).
    ThermalPlacementOptions opt_2l;
    opt_2l.thermal_cell_size_um = 2000.0;
    const ThermalRankingCorrelationResult corr_2l = evaluate_kernel_ranking_correlation(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, opt_2l, 20, 42);
    REQUIRE(corr_2l.ok);
    REQUIRE(corr_2l.simulated);
    REQUIRE(corr_2l.disclaimer == kThermalDcDisclaimer);
    REQUIRE(corr_2l.num_candidates == 20);
    REQUIRE(corr_2l.candidates.size() == 20);
    for (const auto& c : corr_2l.candidates) {
        REQUIRE(c.legal);
    }
    INFO("Uniform 2L 20-candidate Spearman rho = " << corr_2l.spearman_rho
         << ", max_temp_err = " << corr_2l.max_temp_error_c << " C");
    CHECK(corr_2l.spearman_rho >= 0.90);

    // Configuration 2: Uneven / partial-plane 4-layer board with explicit pours & thermal vias.
    ThermalPlacementCopperModel copper_4l;
    copper_4l.stackup = ThermalDcStackup::make_uniform(4, 35.0, 400.0);
    copper_4l.layer_copper_fill_fraction = {0.30, 1.0, 0.30, 0.30};
    // Full GND plane on In1.Cu (layer 1).
    CopperPour gnd_plane;
    gnd_plane.net = "GND";
    gnd_plane.layer = 1;
    gnd_plane.outline_um = {{0.0, 0.0}, {100000.0, 0.0}, {100000.0, 70000.0}, {0.0, 70000.0}};
    copper_4l.pours.push_back(gnd_plane);
    // Partial power plane on In2.Cu (layer 2) covering only the left half (uneven copper!).
    CopperPour pwr_half;
    pwr_half.net = "VIN";
    pwr_half.layer = 2;
    pwr_half.outline_um = {{0.0, 0.0}, {50000.0, 0.0}, {50000.0, 70000.0}, {0.0, 70000.0}};
    copper_4l.pours.push_back(pwr_half);
    // Add thermal stitching vias on left side.
    for (int k = 0; k < 4; ++k) {
        CopperVia v;
        v.net = "GND";
        v.pos_um = {20000.0 + k * 5000.0, 35000.0};
        v.top_layer = 0;
        v.bot_layer = 3;
        copper_4l.vias.push_back(v);
    }

    ThermalPlacementOptions opt_4l;
    opt_4l.thermal_cell_size_um = 2000.0;
    const ThermalRankingCorrelationResult corr_4l = evaluate_kernel_ranking_correlation(
        bm.board, bm.specs, {}, bm.placer_opt, copper_4l, opt_4l, 20, 77);
    REQUIRE(corr_4l.ok);
    REQUIRE(corr_4l.num_candidates == 20);
    INFO("Uneven 4L 20-candidate Spearman rho = " << corr_4l.spearman_rho
         << ", max_temp_err = " << corr_4l.max_temp_error_c << " C");
    CHECK(corr_4l.spearman_rho >= 0.90);

    const std::string corr_json = corr_4l.to_json();
    CHECK(corr_json.find("\"spearman_rho\"") != std::string::npos);
    CHECK(corr_json.find(kThermalDcDisclaimer) != std::string::npos);

    // Verify periodic full-solver correction strictly reduces adiabatic edge-position error!
    PlacerBoard edge_board = make_rect_board("edge_correction_check", 60.0, 40.0);
    // Put a 2.5 W heat source right in the bottom-left corner (where adiabatic boundary
    // reflections make the true 3D solver noticeably hotter than the center-sampled kernel).
    edge_board.parts.push_back(make_part("L1", 4.0, 4.0, 3.0, 3.0, /*locked=*/true));
    edge_board.parts.push_back(make_part("C1", 11.0, 4.0, 2.0, 2.0, /*locked=*/true));
    std::vector<ThermalPartSpec> edge_specs{
        ThermalPartSpec{"L1", 2.5, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"C1", 0.0, std::nullopt, 65.0, 5.0, std::nullopt, std::nullopt},
    };

    const ThermalPlacementKernel kern =
        build_thermal_placement_kernel(edge_board, bm.copper, opt_2l);
    REQUIRE(kern.ok);

    const ThermalSuperpositionResult bare =
        evaluate_thermal_superposition(edge_board, edge_specs, kern, opt_2l, nullptr);
    REQUIRE(bare.ok);

    const FullSolveCorrection corr =
        compute_full_solver_correction(edge_board, edge_specs, kern, bm.copper, opt_2l, 1, 0);
    REQUIRE(corr.valid);
    REQUIRE(corr.full_solve_count == 1);
    // Edge placement has real measurable bare-kernel error (> 0.5 C).
    CHECK(corr.max_abs_error_c > 0.5);

    const ThermalSuperpositionResult corrected =
        evaluate_thermal_superposition(edge_board, edge_specs, kern, opt_2l, &corr);
    REQUIRE(corrected.ok);

    double err_after = 0.0;
    for (std::size_t i = 0; i < corrected.parts.size(); ++i) {
        err_after = std::max(
            err_after, std::abs(corrected.parts[i].predicted_rise_c - corr.full_rise_c[i]));
    }
    CHECK(err_after < 1e-6);
    CHECK(err_after < corr.max_abs_error_c);
}

TEST_CASE("Thermal placement: 1t == 4t bit-identical determinism & custom-locale JSON safety",
          "[thermal_placement]") {
    const auto bm = make_synthetic_inductor_cap_benchmark();

    ThermalPlacementOptions opt1;
    opt1.thermal_weight = 2.0;
    opt1.full_solve_every_k_steps = 3;
    opt1.threads = 1;

    ThermalPlacementOptions opt4 = opt1;
    opt4.threads = 4;

    const ThermalPlacementResult r1 = place_board_with_thermals(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, opt1);
    const ThermalPlacementResult r4 = place_board_with_thermals(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, opt4);
    REQUIRE(r1.ok);
    REQUIRE(r4.ok);
    REQUIRE(r1.report.deterministic_hash == r4.report.deterministic_hash);
    REQUIRE(r1.board.parts.size() == r4.board.parts.size());
    for (std::size_t i = 0; i < r1.board.parts.size(); ++i) {
        REQUIRE(std::bit_cast<std::uint64_t>(r1.board.parts[i].pos_um.x) ==
                std::bit_cast<std::uint64_t>(r4.board.parts[i].pos_um.x));
        REQUIRE(std::bit_cast<std::uint64_t>(r1.board.parts[i].pos_um.y) ==
                std::bit_cast<std::uint64_t>(r4.board.parts[i].pos_um.y));
    }

    // Superposition standalone 1t == 4t bit-identical check.
    const ThermalSuperpositionResult sp1 =
        evaluate_thermal_superposition(r1.board, bm.specs, r1.kernel, opt1, &r1.final_correction);
    const ThermalSuperpositionResult sp4 =
        evaluate_thermal_superposition(r1.board, bm.specs, r1.kernel, opt4, &r1.final_correction);
    REQUIRE(sp1.ok);
    REQUIRE(sp4.ok);
    REQUIRE(sp1.deterministic_hash == sp4.deterministic_hash);
    for (std::size_t i = 0; i < sp1.parts.size(); ++i) {
        REQUIRE(std::bit_cast<std::uint64_t>(sp1.parts[i].kernel_rise_c) ==
                std::bit_cast<std::uint64_t>(sp4.parts[i].kernel_rise_c));
        REQUIRE(std::bit_cast<std::uint64_t>(sp1.parts[i].predicted_rise_c) ==
                std::bit_cast<std::uint64_t>(sp4.parts[i].predicted_rise_c));
    }

    // 20-candidate ranking correlation 1t == 4t bit-identical check.
    const ThermalRankingCorrelationResult c1 = evaluate_kernel_ranking_correlation(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, opt1, 20, 123);
    const ThermalRankingCorrelationResult c4 = evaluate_kernel_ranking_correlation(
        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, opt4, 20, 123);
    REQUIRE(c1.ok);
    INFO(c4.error);
    REQUIRE(c4.ok);
    REQUIRE(std::bit_cast<std::uint64_t>(c1.spearman_rho) ==
            std::bit_cast<std::uint64_t>(c4.spearman_rho));
    REQUIRE(c1.to_json() == c4.to_json());

    // Custom global locale JSON safety: swap global locale to comma-decimal and verify identical JSON.
    const std::string classic_report_json = r1.report.to_json();
    const std::string classic_corr_json = c1.to_json();
    const ThermalTradeoffSweepResult sw = sweep_thermal_weight_tradeoff(
        bm.board, bm.specs, {0.0, 1.0}, {}, bm.placer_opt, bm.copper, opt1);
    const std::string classic_sweep_json = sw.to_json();

    const std::locale prev_loc = std::locale::global(
        std::locale(std::locale::classic(), new CommaDecimalPunct()));
    const std::string custom_report_json = r1.report.to_json();
    const std::string custom_corr_json = c1.to_json();
    const std::string custom_sweep_json = sw.to_json();
    std::locale::global(prev_loc);

    REQUIRE(custom_report_json == classic_report_json);
    REQUIRE(custom_corr_json == classic_corr_json);
    REQUIRE(custom_sweep_json == classic_sweep_json);
    CHECK(classic_report_json.find("\"simulated\": true") != std::string::npos);
    CHECK(classic_report_json.find(kThermalDcDisclaimer) != std::string::npos);
}

TEST_CASE("Thermal placement: Spearman rank correlation, options, back-side, theta_ja & invalid guards",
          "[thermal_placement]") {
    // Spearman unit checks (monotone +1, reversed -1, ties, degenerate).
    CHECK(spearman_rank_correlation({1.0, 2.0, 3.0, 4.0}, {10.0, 20.0, 30.0, 40.0}) ==
          Catch::Approx(1.0));
    CHECK(spearman_rank_correlation({1.0, 2.0, 3.0, 4.0}, {40.0, 30.0, 20.0, 10.0}) ==
          Catch::Approx(-1.0));
    CHECK(spearman_rank_correlation({1.0, 2.0, 2.0, 4.0}, {1.0, 2.0, 2.0, 4.0}) ==
          Catch::Approx(1.0));
    CHECK(spearman_rank_correlation({1.0}, {1.0}) == 0.0);
    CHECK(spearman_rank_correlation({1.0, 1.0, 1.0}, {1.0, 2.0, 3.0}) == 0.0);
    CHECK(spearman_rank_correlation({1.0, std::numeric_limits<double>::quiet_NaN()}, {1.0, 2.0}) ==
          0.0);

    // Locked-only board with non-zero power, package_area_mm2, theta_ja_c_per_w, and Back side.
    PlacerBoard locked_board = make_rect_board("locked_only", 40.0, 30.0);
    locked_board.parts.push_back(make_part("U1", 15.0, 15.0, 3.0, 3.0, /*locked=*/true,
                                           PlacerSide::Front));
    locked_board.parts.push_back(make_part("U2", 25.0, 15.0, 2.0, 2.0, /*locked=*/true,
                                           PlacerSide::Back));
    std::vector<ThermalPartSpec> locked_specs{
        ThermalPartSpec{"U1", 1.0, 30.0, 90.0, 5.0, 25.0, 45.0},
        ThermalPartSpec{"U2", 0.5, 30.0, 85.0, 5.0, 12.0, std::nullopt},
    };
    ThermalPlacementCopperModel copper_1l;
    copper_1l.stackup = ThermalDcStackup::make_uniform(1, 35.0, 0.0);
    copper_1l.stackup.single_layer_substrate_um = 1600.0;
    copper_1l.layer_copper_fill_fraction = {0.5};

    const ThermalPlacementResult locked_res = place_board_with_thermals(
        locked_board, locked_specs, {}, {}, copper_1l, {});
    REQUIRE(locked_res.ok);
    REQUIRE(locked_res.report.moves_accepted == 0);
    REQUIRE(locked_res.report.full_solves_run == 1);
    const auto& u1_ev = find_eval(locked_res.report.parts, "U1");
    // theta_ja = 45 C/W * 1.0 W ensures predicted rise >= 45 C.
    CHECK(u1_ev.predicted_rise_c >= 45.0);
    CHECK(u1_ev.ambient_temp_c == Catch::Approx(30.0));

    // Side-flip + rotation test on a 2-layer board with allowed_rotations_deg.
    PlacerBoard flip_board = make_rect_board("flip_rot", 40.0, 30.0);
    PlacerPart p1 = make_part("H1", 20.0, 15.0, 3.0, 2.0, false, PlacerSide::Front);
    p1.allowed_rotations_deg = {0, 90};
    p1.allow_side_flip = true;
    PlacerPart p2 = make_part("S1", 20.0, 15.0, 2.0, 2.0, true, PlacerSide::Front);
    p2.pos_um = {12000.0, 15000.0};
    flip_board.parts = {p1, p2};
    add_net(flip_board, "N", 1.0);
    connect_pin(flip_board, "H1", "1", "N");
    connect_pin(flip_board, "S1", "2", "N");
    PlacerOptions flip_popt;
    flip_popt.allow_side_flip = true;
    flip_popt.courtyard_margin_um = 500.0;
    std::vector<ThermalPartSpec> flip_specs{
        ThermalPartSpec{"H1", 1.5, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        ThermalPartSpec{"S1", 0.0, std::nullopt, 50.0, 5.0, std::nullopt, std::nullopt},
    };
    const ThermalPlacementResult flip_res = place_board_with_thermals(
        flip_board, flip_specs, {}, flip_popt, {}, {});
    REQUIRE(flip_res.ok);
    REQUIRE(flip_res.report.legality.ok);

    // Invalid input guards: negative power, NaN/Inf, zero area, bad options, duplicate refs.
    const auto bm = make_synthetic_inductor_cap_benchmark();

    {
        auto bad_specs = bm.specs;
        bad_specs[0].power_w = -0.5;
        auto r = place_board_with_thermals(bm.board, bad_specs);
        CHECK_FALSE(r.ok);
        CHECK_FALSE(r.report.error.empty());
    }
    {
        auto bad_specs = bm.specs;
        bad_specs[0].power_w = std::numeric_limits<double>::quiet_NaN();
        CHECK_FALSE(place_board_with_thermals(bm.board, bad_specs).ok);
    }
    {
        auto bad_specs = bm.specs;
        bad_specs[0].power_w = std::numeric_limits<double>::infinity();
        CHECK_FALSE(place_board_with_thermals(bm.board, bad_specs).ok);
    }
    {
        auto bad_specs = bm.specs;
        bad_specs[0].margin_c = -1.0;
        CHECK_FALSE(place_board_with_thermals(bm.board, bad_specs).ok);
    }
    {
        auto bad_specs = bm.specs;
        bad_specs[0].temp_limit_c = std::numeric_limits<double>::quiet_NaN();
        CHECK_FALSE(place_board_with_thermals(bm.board, bad_specs).ok);
    }
    {
        auto bad_specs = bm.specs;
        bad_specs[0].ambient_temp_c = std::numeric_limits<double>::infinity();
        CHECK_FALSE(place_board_with_thermals(bm.board, bad_specs).ok);
    }
    {
        auto bad_specs = bm.specs;
        bad_specs[0].package_area_mm2 = 0.0;
        CHECK_FALSE(place_board_with_thermals(bm.board, bad_specs).ok);
    }
    {
        auto bad_specs = bm.specs;
        bad_specs[0].theta_ja_c_per_w = -2.0;
        CHECK_FALSE(place_board_with_thermals(bm.board, bad_specs).ok);
    }
    {
        std::vector<ThermalPartSpec> dup_specs{
            ThermalPartSpec{"L1", 1.0, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
            ThermalPartSpec{"L1", 2.0, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        };
        CHECK_FALSE(place_board_with_thermals(bm.board, dup_specs).ok);
    }
    {
        std::vector<ThermalPartSpec> empty_ref{
            ThermalPartSpec{"", 1.0, std::nullopt, std::nullopt, 5.0, std::nullopt, std::nullopt},
        };
        CHECK_FALSE(place_board_with_thermals(bm.board, empty_ref).ok);
    }
    {
        PlacerBoard zero_area;
        zero_area.name = "zero_area";
        zero_area.outline_um = {{0.0, 0.0}, {1000.0, 0.0}, {2000.0, 0.0}};
        CHECK_FALSE(build_thermal_placement_kernel(zero_area).ok);
        CHECK_FALSE(place_board_with_thermals(zero_area, bm.specs).ok);
    }
    {
        ThermalPlacementOptions bad_opt;
        bad_opt.film_coeff_w_m2k = 0.0;
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bm.copper, bad_opt).ok);

        bad_opt = {};
        bad_opt.ambient_temp_c = std::numeric_limits<double>::quiet_NaN();
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bm.copper, bad_opt).ok);

        bad_opt = {};
        bad_opt.thermal_weight = -1.0;
        CHECK_FALSE(place_board_with_thermals(bm.board, bm.specs, {}, bm.placer_opt, bm.copper, bad_opt).ok);

        bad_opt = {};
        bad_opt.full_solve_every_k_steps = 0;
        CHECK_FALSE(place_board_with_thermals(bm.board, bm.specs, {}, bm.placer_opt, bm.copper, bad_opt).ok);

        bad_opt = {};
        bad_opt.max_thermal_passes = -1;
        CHECK_FALSE(place_board_with_thermals(bm.board, bm.specs, {}, bm.placer_opt, bm.copper, bad_opt).ok);

        bad_opt = {};
        bad_opt.thermal_cell_size_um = 0.0;
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bm.copper, bad_opt).ok);

        bad_opt = {};
        bad_opt.threads = 0;
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bm.copper, bad_opt).ok);
    }
    {
        ThermalPlacementCopperModel bad_cu;
        bad_cu.layer_copper_fill_fraction = {0.5, 1.5};
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bad_cu).ok);

        bad_cu.layer_copper_fill_fraction = {0.5};
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bad_cu).ok);

        bad_cu = {};
        bad_cu.stackup.layer_thickness_um.clear();
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bad_cu).ok);

        bad_cu = {};
        bad_cu.stackup.layer_thickness_um = {35.0, -5.0};
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bad_cu).ok);

        bad_cu = {};
        bad_cu.stackup.dielectric_um.clear();
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bad_cu).ok);

        bad_cu = {};
        bad_cu.stackup.dielectric_um = {-100.0};
        CHECK_FALSE(build_thermal_placement_kernel(bm.board, bad_cu).ok);
    }
    {
        // Invalid kernel passed to superposition and correction.
        ThermalPlacementKernel invalid_k;
        CHECK(invalid_k.sample_rise_c_per_w(PlacerSide::Front, PlacerSide::Front, {0.0, 0.0}) == 0.0);
        CHECK_FALSE(evaluate_thermal_superposition(bm.board, bm.specs, invalid_k).ok);
        CHECK_FALSE(compute_full_solver_correction(bm.board, bm.specs, invalid_k).valid);
    }
    {
        // Invalid sweep weights and ranking candidate count.
        CHECK_FALSE(sweep_thermal_weight_tradeoff(bm.board, bm.specs, {}).ok);
        CHECK_FALSE(sweep_thermal_weight_tradeoff(bm.board, bm.specs, {-1.0}).ok);
        CHECK_FALSE(evaluate_kernel_ranking_correlation(
                        bm.board, bm.specs, {}, bm.placer_opt, bm.copper, {}, 1)
                        .ok);
    }
}

TEST_CASE("The thermal mask removes conduction and convection at a cutout", "[thermal_placement][item96]") {
    ThermalDcBoard b;
    b.domain_um = {0, 0, 10000, 8000};
    b.thermal_outline_um = make_rect_board("mask", 10, 8).outline_um;
    b.thermal_cutouts_um = {{{4000, 2000}, {6000, 2000}, {6000, 6000}, {4000, 6000}}};
    b.stackup = ThermalDcStackup::make_uniform(1);
    b.heat_sources.push_back({"U1", 0, b.domain_um, 0.072});
    ThermalDcOptions opt;
    opt.cell_size_um = 1000;
    const auto t = solve_thermal_steady(b, opt);
    REQUIRE(t.ok);
    // The 72 active cells each lose 1 mW from two faces at 10 W/(m^2 K).
    CHECK(t.max_rise_c == Catch::Approx(50));
    CHECK(t.min_temp_c == Catch::Approx(75));
    CHECK(t.sample_temp_c(0, {4000, 3000}) == Catch::Approx(75));
    CHECK(t.temp_at(0, 4, 3) == 25);
    CHECK(t.energy_balance_rel_err < 1e-9);
    std::vector<double> load(80);
    load[34] = 1;
    CHECK_FALSE(solve_thermal_steady(b, opt, &load).ok);
    b.heat_sources[0].footprint_um = {4100, 2100, 5900, 5900};
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
    b.thermal_cutouts_um[0].clear();
    CHECK_FALSE(solve_thermal_steady(b, opt).ok);
}

TEST_CASE("Empirical Green functions reduce probe error on irregular boards", "[thermal_placement][item96]") {
    for (bool sink : {false, true}) {
        auto b = make_rect_board("synthetic", 60, 50);
        ThermalPlacementCopperModel copper;
        if (sink) {
            copper.fixed_temps.push_back({-1, {0, 0, 6000, 20000}, 25});
        } else {
            b.outline_um = {{0, 0}, {60000, 0}, {60000, 20000}, {24000, 20000},
                            {24000, 50000}, {0, 50000}};
            b.cutouts_um = {{{8000, 20000}, {14000, 20000}, {14000, 30000}, {8000, 30000}}};
        }
        b.parts = {make_part("U1", 17, 11, 1, 1), make_part("U2", 43, 9, 1, 1, false, PlacerSide::Back),
                   make_part("P1", 7, 9, 1, 1), make_part("P2", 17, 39, 1, 1),
                   make_part("P3", 53, 15, 1, 1)};
        std::vector<ThermalPartSpec> specs(2);
        specs[0].ref = "U1";
        specs[0].power_w = 1;
        specs[1].ref = "U2";
        specs[1].power_w = 0.5;
        ThermalPlacementOptions opt;
        opt.thermal_cell_size_um = 1000;
        const auto mirror = build_thermal_placement_kernel(b, copper, opt);
        REQUIRE(mirror.ok);
        opt.empirical_green = true;
        const auto green = build_thermal_placement_kernel(b, copper, opt);
        INFO(green.error);
        REQUIRE(green.ok);
        REQUIRE(green.green_samples.size() >= 4);
        const auto full = solve_placement_thermal_full(b, specs, copper, opt);
        REQUIRE(full.ok);
        CHECK(full.energy_balance_rel_err < 1e-6);
        if (sink) CHECK(full.q_dirichlet_w > 0);
        else CHECK(full.temp_at(0, 45, 35) == 25);

        // Use one full solution for both errors. No periodic residual enters either estimate.
        const auto a = compute_full_solver_correction(b, specs, mirror, copper, opt);
        const auto c = compute_full_solver_correction(b, specs, green, copper, opt);
        REQUIRE(a.valid);
        REQUIRE(c.valid);
        CHECK(a.full_rise_c == c.full_rise_c);
        CAPTURE(sink, full.max_rise_c, full.energy_balance_rel_err, a.rms_error_c, c.rms_error_c,
                a.max_abs_error_c, c.max_abs_error_c, a.kernel_rise_c, c.kernel_rise_c, c.full_rise_c);
        CHECK(c.rms_error_c < a.rms_error_c);
        CHECK(c.max_abs_error_c < a.max_abs_error_c);
        const auto first = evaluate_thermal_superposition(b, specs, green, opt);
        opt.threads = 4;
        std::reverse(b.parts.begin(), b.parts.end());
        const auto second = evaluate_thermal_superposition(b, specs, green, opt);
        REQUIRE(first.ok);
        REQUIRE(second.ok);
        CHECK(first.deterministic_hash == second.deterministic_hash);
        CHECK(first.thermal_penalty == second.thermal_penalty);
        CHECK(first.peak_rise_c == second.peak_rise_c);
    }
}

TEST_CASE("A Green function requires a valid boundary and a complete solve", "[thermal_placement][item96]") {
    auto b = make_rect_board("mask", 20, 20);
    ThermalPlacementOptions opt;
    opt.empirical_green = true;
    ThermalPlacementCopperModel copper;
    copper.fixed_temps.push_back({-1, {0, 0, 2000, 2000}, std::numeric_limits<double>::infinity()});
    const auto bad = build_thermal_placement_kernel(b, copper, opt);
    CHECK_FALSE(bad.ok);
    CHECK(bad.error == "invalid fixed temperature boundary");
    copper.fixed_temps.clear();
    b.cutouts_um.push_back(b.outline_um);
    const auto empty = build_thermal_placement_kernel(b, copper, opt);
    CHECK_FALSE(empty.ok);
    CHECK(empty.error == "no cell center is on the board");
}

TEST_CASE("Parallel workers retain every candidate on a small grid", "[thermal_placement][item96]") {
    auto b = make_rect_board("parallel", 16, 16);
    b.parts = {make_part("U1", 4, 4, 1, 1), make_part("U2", 12, 12, 1, 1)};
    std::vector<ThermalPartSpec> specs(1);
    specs[0].ref = "U1";
    specs[0].power_w = 0.1;
    ThermalPlacementOptions opt;
    opt.thermal_cell_size_um = 2000;
    opt.empirical_green = true;
    auto rank = [&] {
        return evaluate_kernel_ranking_correlation(b, specs, {}, {}, {}, opt, 16, 96);
    };
    const auto serial = rank();
    REQUIRE(serial.ok);
    opt.threads = 4;
    for (int repeat = 0; repeat < 3; ++repeat) {
        const auto parallel = rank();
        INFO(parallel.error);
        REQUIRE(parallel.ok);
        CHECK(parallel.candidates.size() == 16);
        const bool identical = parallel.to_json() == serial.to_json();
        CHECK(identical);
    }
}

TEST_CASE("Reject a non-finite part correction before the temperature clamp", "[thermal_placement][item96]") {
    auto b = make_rect_board("correction", 8, 8);
    b.parts.push_back(make_part("U1", 4, 4, 0.5, 0.5));
    ThermalPlacementOptions opt;
    opt.empirical_green = true;
    const auto kernel = build_thermal_placement_kernel(b, {}, opt);
    REQUIRE(kernel.ok);
    FullSolveCorrection c;
    c.valid = true;
    c.canonical_refs = {"U1"};
    c.residual_c = {std::numeric_limits<double>::quiet_NaN()};
    auto evaluate = [&] { return evaluate_thermal_superposition(b, {}, kernel, opt, &c); };
    CHECK_FALSE(evaluate().ok);
    c.residual_c = {0};
    c.full_rise_c = {std::numeric_limits<double>::infinity()};
    CHECK_FALSE(evaluate().ok);
    c.full_rise_c = {std::numeric_limits<double>::max()};
    opt.ambient_temp_c = std::numeric_limits<double>::max();
    CHECK_FALSE(evaluate().ok);
}

TEST_CASE("Full placement correction uses the junction once across worker counts",
          "[thermal_placement][item152]") {
    auto board = make_rect_board("junction", 16, 16);
    board.parts = {make_part("U2", 12, 12, 1, 1), make_part("U1", 4, 4, 1, 1),
                   make_part("U3", 4, 12, 1, 1), make_part("U4", 12, 4, 1, 1)};
    ThermalPartSpec hot;
    hot.ref = "U2";
    hot.power_w = 0.1;
    hot.theta_ja_c_per_w = 10000;
    hot.package.theta_jb_c_per_w = 12;
    hot.package.theta_jc_c_per_w = 3;
    hot.package.t_j_max_c = 110;
    hot.package.exposed_pins = {"2"};
    ThermalPlacementOptions opt;
    opt.threads = 1;
    opt.thermal_cell_size_um = 1000;
    const auto kernel = build_thermal_placement_kernel(board, {}, opt);
    REQUIRE(kernel.ok);
    const auto correction = compute_full_solver_correction(board, {hot}, kernel, {}, opt);
    REQUIRE(correction.valid);
    REQUIRE(correction.packages.size() == 4);
    CHECK_FALSE(correction.packages[0].junction_rise_c);
    const auto& pkg = correction.packages[1];
    REQUIRE(pkg.junction_rise_c);
    REQUIRE(pkg.case_rise_c);
    CHECK(pkg.exposed);
    CHECK(pkg.to_board_w + pkg.to_air_w == Catch::Approx(hot.power_w));
    const auto one = evaluate_thermal_superposition(board, {hot}, kernel, opt, &correction);
    REQUIRE(one.ok);
    const auto& u2 = find_eval(one.parts, "U2");
    CHECK(u2.predicted_rise_c == Catch::Approx(*pkg.junction_rise_c));
    CHECK(u2.predicted_rise_c < 100);
    CHECK(u2.limit_c == hot.package.t_j_max_c);
    opt.threads = 4;
    const auto four = evaluate_thermal_superposition(board, {hot}, kernel, opt, &correction);
    REQUIRE(four.ok);
    CHECK(find_eval(four.parts, "U2").predicted_rise_c == u2.predicted_rise_c);
    CHECK(four.thermal_penalty == one.thermal_penalty);
    CHECK(four.deterministic_hash == one.deterministic_hash);
    ThermalPlacementReport report;
    report.parts = four.parts;
    CHECK(report.to_json().find("junction_pads") != std::string::npos);

    ThermalPlacementCopperModel copper;
    copper.pads.push_back({"", "U2", "2", 0, -1, -1, Shape::circle({0, 0}, 200),
                           {0, 0}, 0, -1, "pad"});
    const auto moved = solve_placement_thermal_full(board, {hot}, copper, opt);
    REQUIRE(moved.ok);
    CHECK(moved.packages.at(0).exposed);
    // Both physical pads now share pin 2. A fixed boundary at each pin makes
    // a collapsed pair give a different junction temperature.
    board.parts[0].pins[0].name = "2";
    copper.pads.push_back(copper.pads.front());
    copper.fixed_temps = {{0, {0, 0, 12000, 16000}, 25}, {0, {12000, 0, 16000, 16000}, 45}};
    hot.package.theta_jc_c_per_w.reset();
    const auto split = solve_placement_thermal_full(board, {hot}, copper, opt);
    REQUIRE(split.ok);
    REQUIRE(split.packages.at(0).junction_rise_c);
    CHECK(*split.packages[0].junction_rise_c == Catch::Approx(11.2));
    hot.package.theta_jb_c_per_w = -1;
    CHECK_FALSE(solve_placement_thermal_full(board, {hot}, copper, opt).ok);
}

namespace {

void check_package_grid(const PlacerBoard& board, const ThermalPartSpec& spec,
                        const ThermalPlacementCopperModel& copper, std::vector<CopperPad> expected) {
    ThermalPlacementOptions options;
    options.thermal_cell_size_um = 500;
    options.pcg_rtol = 1e-10;
    const auto actual = solve_placement_thermal_full(board, {spec}, copper, options);
    INFO(actual.error);
    REQUIRE(actual.ok);
    ThermalDcBoard direct;
    direct.domain_um = board.outline_bbox();
    direct.stackup = copper.stackup;
    direct.materials.film_coeff_w_m2k = options.film_coeff_w_m2k;
    direct.pads = std::move(expected);
    const auto& part = board.parts.front();
    const int face = part.side == PlacerSide::Front ? 0 : direct.stackup.num_layers() - 1;
    direct.heat_sources.push_back({part.ref, face, placer_part_courtyard_world(part),
                                   spec.power_w, spec.package});
    ThermalDcOptions dc;
    dc.cell_size_um = options.thermal_cell_size_um;
    dc.pcg_atol = 1e-13;
    const auto reference = solve_thermal_steady(direct, dc);
    INFO(reference.error);
    REQUIRE(reference.ok);
    REQUIRE(reference.packages.at(0).junction_rise_c);
    REQUIRE(actual.packages.at(0).exposed);
    CHECK(actual.packages[0].junction_rise_c == reference.packages[0].junction_rise_c);
    CHECK(actual.cell_temp_c == reference.cell_temp_c);
}

}  // namespace

TEST_CASE("QFN pads retain their own faces and plated spans before and after routing",
          "[thermal_placement][item152]") {
    auto board = make_rect_board("QFN_ThermalVias", 16, 16);
    board.parts.push_back(make_part("U1", 8, 8, 4, 4));
    auto& part = board.parts.front();
    part.pins = {{"56", "", {-1500, 0}, 1200}, {"57", "", {2000, 0}, 750},
                 {"3", "", {500, 1000}, 500, true}};
    part.pins[0].layer = 0;
    part.pins[1].layer = 3;
    part.pins[0].exposed = part.pins[1].exposed = true;
    part.pins[2].layer = part.pins[2].top_layer = 0;
    part.pins[2].bot_layer = 2;
    part.pins[2].drill_um = 300;
    ThermalPartSpec hot;
    hot.ref = "U1";
    hot.power_w = 0.1;
    hot.package.theta_jb_c_per_w = 8;
    ThermalPlacementCopperModel copper;
    copper.stackup = ThermalDcStackup::make_uniform(4, 35, 1600);
    copper.layer_copper_fill_fraction.assign(4, 0);
    const auto geometry = [](bool back) {
        const Vec2 a{back ? 9500.0 : 6500.0, 8000};
        const Vec2 b{back ? 6000.0 : 10000.0, 8000};
        const Vec2 c{back ? 7500.0 : 8500.0, 9000};
        std::vector<CopperPad> pads = {
            {"", "U1", "56", back ? 3 : 0, -1, -1, Shape::circle(a, 1200), a, 0, -1, "front"},
            {"", "U1", "57", back ? 0 : 3, -1, -1, Shape::circle(b, 750), b, 0, -1, "rear"},
            {"", "U1", "3", back ? 1 : 0, back ? 1 : 0, back ? 3 : 2, Shape::circle(c, 500), c, 300, -1, "via"}};
        pads[0].exposed = pads[1].exposed = true;
        return pads;
    };
    for (bool routed : {false, true}) {
        if (routed) {
            copper.pads = geometry(false);
            copper.pad_poses["U1"] = {{8000, 8000}, 0, false};
        }
        for (bool back : {false, true}) {
            CAPTURE(routed, back);
            part.side = back ? PlacerSide::Back : PlacerSide::Front;
            check_package_grid(board, hot, copper, geometry(back));
        }
    }
}

TEST_CASE("A rotated package keeps separate rectangles with the same pin number",
          "[thermal_placement][item152]") {
    auto board = make_rect_board("duplicate EP", 20, 20);
    board.parts.push_back(make_part("U1", 9, 10, 5, 5));
    auto& part = board.parts.front();
    part.pins = {{"EP", "", {-1000, 2000}}, {"EP", "", {1500, -2000}}};
    ThermalPartSpec hot;
    hot.ref = "U1";
    hot.power_w = 0.2;
    hot.package.theta_jb_c_per_w = 10;
    ThermalPlacementCopperModel copper;
    copper.layer_copper_fill_fraction = {0, 0};
    // The original part is at (12, 9) mm and 90 degrees. Reverse the copper order.
    copper.pad_poses["U1"] = {{12000, 9000}, 90, false};
    copper.pads = {
        {"", "U1", "EP", 0, -1, -1, Shape::rect(13500, 10000, 14500, 11000), {14000, 10500}, 0, -1, "B"},
        {"", "U1", "EP", 0, -1, -1, Shape::rect(8000, 7500, 12000, 8500), {10000, 8000}, 0, -1, "A"}};
    for (auto& pad : copper.pads) pad.exposed = true;
    part.angle_deg = 180;
    for (bool back : {false, true}) {
        CAPTURE(back);
        part.side = back ? PlacerSide::Back : PlacerSide::Front;
        const int face = back ? 1 : 0;
        const double ax = back ? 8000 : 10000;
        const double bx = back ? 10500 : 7500;
        auto expected = copper.pads;
        expected[0].layer = expected[1].layer = face;
        expected[0].center_um = {bx, 12000};
        expected[0].shape_um = Shape::rect(bx - 500, 11500, bx + 500, 12500);
        expected[1].center_um = {ax, 8000};
        expected[1].shape_um = Shape::rect(ax - 500, 6000, ax + 500, 10000);
        check_package_grid(board, hot, copper, expected);
    }
}

TEST_CASE("A rejected last sample leaves the last legal pose intact", "[thermal_placement][item179]") {
    auto b = make_rect_board("tight", 10, 10);
    b.parts = {make_part("R1", 5, 5, 4.9, 4.9)};
    PlacerOptions options;
    options.placement_grid_um = 1000;
    ThermalPartSpec source;
    source.ref = "R1";
    source.power_w = 0.1;
    const auto result = evaluate_kernel_ranking_correlation(b, {source}, {}, options, {}, {}, 20, 179);
    INFO(result.error);
    REQUIRE(result.ok);
    REQUIRE(result.candidates.size() == 20);
    for (const auto& c : result.candidates) {
        CHECK(c.legal);
        CHECK(c.full_solver_score_c == result.candidates.front().full_solver_score_c);
    }
}
