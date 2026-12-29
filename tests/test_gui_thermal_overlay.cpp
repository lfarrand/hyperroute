// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_thermal_overlay.hpp"
#include "kr/thermal_dc.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
using namespace kr;
using Catch::Approx;
using Engine = ThermalIrOverlayEngine;
constexpr double hole = std::numeric_limits<double>::quiet_NaN();

ThermalOverlayCase fixture() {
    ThermalOverlayCase c;
    c.scenario = {"bench", 25};
    c.solved_board = {std::string(64, 'a'), {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}, true};
    c.converged = true;
    c.solver = "fixture";
    c.nx = 3;
    c.ny = 2;
    c.x0_mm = -2;
    c.y0_mm = 10;
    c.dx_mm = 2;
    c.dy_mm = 1;
    c.temperature_c = {30, 35, 37, hole, -8, 41,
                       90, 50, 75, hole, -6, 39,
                       55, 80, 75, hole, -5, hole,
                       28, 32, 30, hole, -9, 38};
    c.drop_mv = {0, 2, 1, hole, 1, 4,
                 2, 4, 3, hole, 2, 8,
                 3, 6, 5, hole, 4, 9,
                 4, 8, 7, hole, 8, 16};
    c.rails = {{"core", 16, 12, 0.75}, {"aux", 8, 8, 0.25}};
    c.total_joule_w = 1;
    return c;
}

detail::JsonValue parse(const std::string& json) {
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    return root;
}

TEST_CASE("Every composite cell preserves all winning layer IDs in physical order", "[gui_thermal_overlay]") {
    const auto c = fixture();
    Engine engine(c.solved_board, {c});
    auto view = engine.view();
    for (bool bottom : {false, true}) {
        view.bottom = bottom;
        for (auto quantity : {OverlayQuantity::Thermal, OverlayQuantity::IrDrop}) {
            view.quantity = quantity;
            const auto& field = quantity == OverlayQuantity::Thermal ? c.temperature_c : c.drop_mv;
            // Exercise every nonempty layer subset, with selection in reverse order.
            for (unsigned mask = 1; mask <= 15; ++mask) {
                view.layers.clear();
                for (int j = 3; j >= 0; --j)
                    if (mask & (1u << j)) view.layers.push_back(c.solved_board.layers[j]);
                engine.select(view);
                const auto& f = engine.frame();
                REQUIRE(f.status == OverlayStatus::Ready);
                REQUIRE(f.rgba.size() == 24);
                REQUIRE(f.maximum.size() == 6);
                for (std::size_t i = 0; i < 6; ++i) {
                    double best = -std::numeric_limits<double>::infinity();
                    std::vector<std::string> winners;
                    for (std::size_t j = 0; j < 4; ++j)
                        if (mask & (1u << j)) best = std::max(best, field[6 * j + i]);
                    for (std::size_t j = 0; j < 4; ++j)
                        if ((mask & (1u << j)) && field[6 * j + i] == best)
                            winners.push_back(c.solved_board.layers[j]);
                    const auto col = bottom ? 2 - i % 3 : i % 3;
                    const auto row = i / 3;
                    const auto p = engine.pick_pixel(col, row);
                    REQUIRE(p);
                    CHECK(p->winners == winners);
                    CHECK(p->ix == i % 3);
                    CHECK(p->iy == i / 3);
                    CHECK(p->board.x_mm == -1.0 + 2 * (i % 3));
                    CHECK(p->board.y_mm == 10.5 + row);
                    CHECK(f.rgba[4 * (i / 3 * 3 + col) + 3] == (winners.empty() ? 0 : 255));
                    REQUIRE(p->layer_values.size() == 4);
                    for (std::size_t j = 0; j < 4; ++j) {
                        const double v = field[6 * j + i];
                        if (std::isfinite(v)) CHECK(p->layer_values[j] == v);
                        else CHECK_FALSE(p->layer_values[j]);
                    }
                    if (winners.empty()) {
                        CHECK_FALSE(p->maximum);
                        CHECK(std::isnan(f.maximum[i]));
                    } else {
                        CHECK(p->maximum == best);
                        CHECK(f.maximum[i] == best);
                    }
                }
            }
        }
    }
}

TEST_CASE("Pinned board coordinates survive bottom view, solo, case, ambient and unit switches", "[gui_thermal_overlay]") {
    const auto c = fixture();
    auto next = c;
    next.scenario = {"stress", 85};
    next.temperature_c[14] = 125;
    auto warm = c;
    warm.scenario.ambient_c = 45;
    auto nominal = c;
    nominal.scenario.name = "nominal";
    auto peak = c;
    peak.scenario.name = "peak";
    Engine e(c.solved_board, {c, next, warm, nominal, peak});
    REQUIRE_FALSE(e.solo_winner());
    CHECK_FALSE(e.pick_pixel(3, 0));
    CHECK_FALSE(e.pick({4, 10}));
    CHECK_FALSE(e.pick({-2.001, 11}));
    CHECK_FALSE(e.pick({hole, 10}));
    REQUIRE(e.pick({-2, 10}));
    e.pin({2.125, 10.875});
    auto view = e.view();
    view.bottom = true;
    view.fixed_c = {0, 100};
    view.fixed_mv = {0, 20};
    e.select(view);
    auto check_pin = [&] {
        const auto p = e.pinned();
        REQUIRE(p);
        CHECK(p->board.x_mm == 2.125);
        CHECK(p->board.y_mm == 10.875);
        CHECK(p->ix == 2);
    };
    check_pin();
    CHECK(e.pinned()->winners == std::vector<std::string>{"In1.Cu", "In2.Cu"});
    CHECK_FALSE(e.solo_winner(2));
    REQUIRE(e.solo_winner(1));
    check_pin();
    CHECK(e.pinned()->winners == std::vector<std::string>{"In2.Cu"});
    CHECK(e.frame().peak->maximum == 80);
    CHECK(parse(e.json()).obj_val.at("solo").str_val == "In2.Cu");
    e.restore_composite();
    CHECK(e.pinned()->winners.size() == 2);
    CHECK(e.frame().peak->maximum == 90);
    for (const auto& scenario : e.scenarios()) {
        view.scenario = scenario.scenario;
        e.select(view);
        check_pin();
        CHECK(e.frame().legend[1].label == "25 °C");
        CHECK(e.frame().legend[4].value == 100);
    }
    view.scenario = next.scenario;
    e.select(view);
    CHECK(e.pinned()->maximum == 125);
    CHECK(e.frame().peak->maximum == 125);
    CHECK(e.frame().rgba[0] == 252);
    view.quantity = OverlayQuantity::IrDrop;
    e.select(view);
    check_pin();
    CHECK(e.frame().unit == "mV");
    CHECK(e.pinned()->maximum == 7);
    CHECK(e.frame().peak->maximum == 16);
    CHECK(e.frame().peak->winners.front() == "B.Cu");
    for (const auto& stop : e.frame().legend) CHECK(stop.label.ends_with(" mV"));
    CHECK(e.frame().legend[1].label == "5 mV");
    const auto json = parse(e.json()).obj_val;
    CHECK(e.svg().find("✓ stress  85 °C") != std::string::npos);
    CHECK(e.svg().find("nominal  25 °C") != std::string::npos);
    CHECK(json.at("fixed_scale").bool_val);
    CHECK(json.at("scenarios").arr_val.size() == 5);
    CHECK(json.at("scenarios").arr_val[1].obj_val.at("selected").bool_val);
    CHECK(json.at("rails").arr_val[0].obj_val.at("status").str_val == "FAIL");
    CHECK(json.at("rails").arr_val[1].obj_val.at("status").str_val == "PASS");
    CHECK(json.at("peak_c").num_val == 125);
    CHECK(json.at("total_joule_w").num_val == 1);
    CHECK(json.at("unit").str_val == "mV");
    CHECK(json.at("legend").arr_val.size() == 5);
}

TEST_CASE("A decimal grid boundary belongs to the next cell at a nonzero origin", "[gui_thermal_overlay]") {
    auto c = fixture();
    c.x0_mm = 100;
    c.dx_mm = 0.1;
    const Engine e(c.solved_board, {c});
    REQUIRE(e.pick({100.1, 10}));
    CHECK(e.pick({100.1, 10})->ix == 1);
    CHECK(e.pick({std::nextafter(100.1, 100.0), 10})->ix == 0);
    CHECK_FALSE(e.pick({100.3, 10}));
}

double luminance(std::uint32_t rgb) {
    auto linear = [](unsigned byte) {
        const double v = byte / 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(rgb >> 16) + 0.7152 * linear((rgb >> 8) & 255) + 0.0722 * linear(rgb & 255);
}

TEST_CASE("Inferno brightens strictly and the black or white ring contrasts at every step", "[gui_thermal_overlay]") {
    CHECK(Engine::inferno(0) == 0x000004);
    CHECK(Engine::inferno(64) == 0x57106e);
    CHECK(Engine::inferno(128) == 0xbc3754);
    CHECK(Engine::inferno(191) == 0xf98c0a);
    CHECK(Engine::inferno(255) == 0xfcffa4);
    double prev = -1;
    for (int i = 0; i < 256; ++i) {
        const auto y = luminance(Engine::inferno(static_cast<std::uint8_t>(i)));
        CHECK(y > prev);
        CHECK(std::max((y + 0.05) / 0.05, 1.05 / (y + 0.05)) >= 4.5);
        prev = y;
    }
}

TEST_CASE("The calibrated raster, SVG reticle and HUD agree on physical and display coordinates", "[gui_thermal_overlay]") {
    auto c = fixture();
    c.scenario.name = "A & <B>\n\"";
    c.rails[0].budget_mv.reset();
    Engine e(c.solved_board, {c});
    e.pin({-1, 11.5});
    const auto& f = e.frame();
    REQUIRE(f.peak);
    CHECK(f.peak->board.x_mm == -1);
    CHECK(f.peak->board.y_mm == 10.5);
    CHECK(f.legend.front().label == "-5 °C");
    CHECK(f.legend[2].label == "42.5 °C");
    CHECK(f.legend.back().label == "90 °C");
    CHECK(f.legend[2].rgb == 0xbc3754);
    const auto json = e.json(), svg = e.svg();
    CHECK(json == e.json());
    CHECK(svg == e.svg());
    CHECK(svg.find("A &amp; &lt;B&gt;") != std::string::npos);
    CHECK(svg.find("SIMULATED") != std::string::npos);
    CHECK(svg.find("translate(186.666666667 226.666666667)") != std::string::npos);
    CHECK(svg.find("bullseye") != std::string::npos);
    for (const auto& stop : f.legend) CHECK(svg.find(stop.label) != std::string::npos);
    const auto hud = parse(json).obj_val;
    CHECK(hud.at("case").str_val == c.scenario.name);
    CHECK(hud.at("provenance").str_val == "SIMULATED");
    CHECK(hud.at("pin").obj_val.at("value").kind == detail::JsonValue::Kind::Null);
    CHECK(hud.at("rails").arr_val[0].obj_val.at("status").str_val == "UNASSESSED");
    auto view = e.view();
    view.bottom = true;
    view.fixed_c = {0, 100};
    c.temperature_c = {0, 25, 50, hole, 75, 100};
    c.solved_board.layers = {"F.Cu"};
    Engine ramp(c.solved_board, {c});
    ramp.select(view);
    const std::vector<std::uint8_t> expected{
        188, 55, 84, 255, 87, 16, 110, 255, 0, 0, 4, 255,
        252, 255, 164, 255, 249, 140, 10, 255, 0, 0, 0, 0};
    CHECK(ramp.frame().rgba == expected);
    ramp.select(view);
    CHECK(ramp.frame().rgba == expected);
    CHECK(ramp.svg().find("translate(186.666666667 373.333333333)") != std::string::npos);
    c.temperature_c.assign(6, 0);
    Engine flat(c.solved_board, {c});
    CHECK(flat.frame().peak->maximum == 0);
    CHECK(flat.frame().legend[0].rgb == 0xbc3754);
    CHECK(flat.frame().legend.back().value == 0);
}

TEST_CASE("Invalid inputs clear stale pixels, peaks, readouts and rail verdicts", "[gui_thermal_overlay]") {
    const auto c = fixture();
    const auto board = c.solved_board;
    Engine e(board, {c});
    e.pin({-1, 10.5});
    auto invalid = [](const Engine& engine, OverlayStatus expected = OverlayStatus::Unavailable) {
        const auto& f = engine.frame();
        CHECK(f.status == expected);
        CHECK_FALSE(f.reason.empty());
        CHECK(f.maximum.empty());
        CHECK(f.rgba.empty());
        CHECK_FALSE(f.peak);
        CHECK_FALSE(engine.pinned());
        CHECK_FALSE(engine.pick({-1, 10.5}));
        CHECK_FALSE(engine.delta_from(engine));
        const auto svg = engine.svg();
        CHECK(svg.find("bullseye") == std::string::npos);
        CHECK(svg.find(expected == OverlayStatus::Stale ? "STALE" : "UNAVAILABLE") != std::string::npos);
        const auto hud = parse(engine.json()).obj_val;
        CHECK_FALSE(hud.contains("rails"));
        CHECK_FALSE(hud.contains("peak"));
    };
    auto live = board;
    live.sha256.assign(64, 'b');
    e.update_board(live);
    invalid(e, OverlayStatus::Stale);
    live = board;
    live.fill_current = false;
    e.update_board(live);
    invalid(e, OverlayStatus::Stale);
    e.update_board(board);
    REQUIRE(e.pinned());
    auto bad = c;
    bad.solved_board.fill_current = false;
    invalid(Engine(board, {bad}), OverlayStatus::Stale);
    bad = c;
    bad.solved_board.sha256.assign(64, 'x');
    invalid(Engine(board, {bad}));
    bad = c;
    bad.solved_board.layers.erase(bad.solved_board.layers.begin() + 1);
    bad.temperature_c.erase(bad.temperature_c.begin() + 6, bad.temperature_c.begin() + 12);
    invalid(Engine(board, {bad}));
    bad = c;
    bad.temperature_c.pop_back();
    invalid(Engine(board, {bad}));
    bad = c;
    bad.temperature_c.assign(24, hole);
    invalid(Engine(board, {bad}));
    bad = c;
    bad.converged = false;
    invalid(Engine(board, {bad}));
    bad = c;
    bad.rails[0].drop_mv = hole;
    invalid(Engine(board, {bad}));
    bad = c;
    bad.rails.push_back(c.rails.front());
    invalid(Engine(board, {bad}));
    bad = c;
    bad.nx = std::numeric_limits<std::size_t>::max();
    invalid(Engine(board, {bad}));
    bad = c;
    bad.dx_mm = 0;
    invalid(Engine(board, {bad}));
    bad = c;
    bad.scenario.ambient_c = hole;
    invalid(Engine(board, {bad}));
    invalid(Engine(board, {}));
    invalid(Engine(board, {c, c}));
    auto view = e.view();
    view.layers = {"In7.Cu"};
    e.select(view);
    invalid(e);
    view.layers.clear();
    view.fixed_c = {20, 20};
    e.select(view);
    invalid(e);
    view.quantity = OverlayQuantity::IrDrop;
    e.select(view);
    CHECK(e.frame().status == OverlayStatus::Ready);
    view.scenario.name = "absent";
    e.select(view);
    invalid(e);
}

TEST_CASE("Deltas follow named rails and complete revisions, independent of solo or display units", "[gui_thermal_overlay]") {
    const auto c = fixture();
    Engine before(c.solved_board, {c});
    auto next = c;
    next.solved_board.sha256.assign(64, 'b');
    next.temperature_c[6] = 60;
    next.total_joule_w = 0.875;
    next.rails = {{"aux", 9, 8, 0.5}, {"core", 10, 12, 0.375}};
    Engine after(next.solved_board, {next});
    auto view = after.view();
    view.quantity = OverlayQuantity::IrDrop;
    after.select(view);
    after.pin({-1, 10.5});
    REQUIRE(after.solo_winner());
    auto d = after.delta_from(before);
    REQUIRE(d);
    CHECK(d->peak_c == -10);
    CHECK(d->joule_w == -0.125);
    CHECK(d->rail_mv.at("core") == -6);
    CHECK(d->rail_mv.at("aux") == 1);
    const auto json = parse(after.json(&before)).obj_val.at("delta").obj_val;
    CHECK(json.at("baseline_sha256").str_val == c.solved_board.sha256);
    CHECK(json.at("rail_mV").obj_val.at("aux").num_val == 1);
    CHECK(json.at("peak_c").num_val == -10);
    auto refuse = [&](ThermalOverlayCase other) {
        Engine base(other.solved_board, {other});
        CHECK_FALSE(after.delta_from(base));
        CHECK(parse(after.json(&base)).obj_val.at("delta").kind == detail::JsonValue::Kind::Null);
    };
    auto other = c;
    other.scenario.ambient_c = 45;
    refuse(other);
    other = c;
    other.scenario.name = "stress";
    refuse(other);
    other = c;
    other.rails[0].rail_name = "io";
    refuse(other);
    other = c;
    other.total_joule_w.reset();
    refuse(other);
    other = c;
    other.temperature_c.clear();
    Engine ir_only(other.solved_board, {other});
    ir_only.select(view);
    REQUIRE(ir_only.frame().status == OverlayStatus::Ready);
    CHECK_FALSE(after.delta_from(ir_only));
    CHECK(parse(ir_only.json()).obj_val.at("peak_c").kind == detail::JsonValue::Kind::Null);
}

TEST_CASE("Coupled solver grid, masks, voltage reference and peak feed the overlay", "[gui_thermal_overlay]") {
    ThermalDcBoard b;
    b.domain_um = {0, 0, 4000, 1000};
    b.stackup = ThermalDcStackup::make_uniform(1);
    b.pours.push_back({"V", 0, {{0, 0}, {4000, 0}, {4000, 1000}, {0, 1000}}, {}, "strip"});
    for (int i = 0; i < 2; ++i) {
        CopperPad pad;
        pad.ref = i ? "J2" : "J1";
        pad.net = "V";
        pad.pin = "1";
        pad.id = pad.ref;
        const double x = i ? 3500 : 0;
        pad.shape_um = Shape::rect(x, 0, x + 500, 1000);
        pad.center_um = {x + 250, 500};
        b.pads.push_back(pad);
        b.pad_currents.push_back({"V", pad.ref, "1", i ? -0.25 : 0.25, {}});
    }
    b.heat_sources.push_back({"J1", 0, {0, 0, 500, 500}, 0.001});
    ThermalDcOptions opt;
    opt.cell_size_um = 500;
    opt.compute_bottlenecks = false;
    auto report = solve_coupled_thermal_dc(b, opt);
    INFO(report.error);
    REQUIRE(report.ok);
    REQUIRE(report.converged);
    auto ingest = [&] {
        return ThermalOverlayCase::from_report(report, "bench", std::string(64, 'b'), true, {{"V", 20}});
    };
    const auto c = ingest();
    Engine e(c.solved_board, {c});
    REQUIRE(e.frame().peak);
    const auto& peak = *e.frame().peak;
    CHECK(peak.maximum == report.max_temp_c);
    CHECK(peak.board.x_mm == Approx(report.hottest_pos_um.x / 1000));
    CHECK(peak.board.y_mm == Approx(report.hottest_pos_um.y / 1000));
    const auto& dc = report.dc_results.at(0);
    REQUIRE(c.rails.size() == 1);
    CHECK(c.rails[0].drop_mv == Approx(dc.delta_v_v * 1000));
    CHECK(c.rails[0].budget_mv == 20);
    CHECK(c.total_joule_w == report.q_joule_w);
    auto view = e.view();
    view.quantity = OverlayQuantity::IrDrop;
    e.select(view);
    REQUIRE(e.frame().peak);
    CHECK(*e.frame().peak->maximum == Approx(dc.delta_v_v * 1000));
    report.thermal_result.in_board.assign(c.nx * c.ny, 1);
    report.thermal_result.in_board[1] = 0;
    report.dc_results[0].cell_active[0] = 0;
    const auto masked = ingest();
    CHECK(std::isnan(masked.temperature_c[1]));
    CHECK(std::isnan(masked.drop_mv[1]));
    CHECK(std::isnan(masked.drop_mv[0]));
    CHECK(std::isfinite(masked.temperature_c[0]));
    report.dc_results[0].assumptions.ambient_c += 20;
    CHECK_FALSE(ingest().converged);
    report.dc_results[0].assumptions.ambient_c -= 20;
    report.dc_results[0].cell_active.pop_back();
    CHECK_FALSE(ingest().converged);
    report.thermal_result.in_board.pop_back();
    CHECK_FALSE(ingest().converged);
    report.ok = false;
    CHECK_FALSE(ingest().converged);
}
}  // namespace
