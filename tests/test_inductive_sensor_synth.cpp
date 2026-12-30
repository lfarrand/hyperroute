// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/em3d_contract.hpp"
#include "kr/inductive_sensor_synth.hpp"
#include "kr/input_sha256.hpp"
#include "kr/sexpr.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>

namespace {
using namespace kr::inductive_sensor;
constexpr double pi = std::numbers::pi;
constexpr double invalid = std::numeric_limits<double>::quiet_NaN();

kr::detail::JsonValue parse(const std::string& text) {
    kr::detail::JsonValue result;
    std::string error;
    bool ok = kr::detail::StrictJsonParser(text).parse(result, error);
    INFO(error);
    REQUIRE(ok);
    REQUIRE(result.obj_val.at("schema_version").int_val == 1);
    return result;
}

Sweep sweep() {
    Sweep s;
    s.frequency_hz = 1e6;
    s.conductivity_s_m = 58e6;
    s.tx_current_apk = 0.2;
    for (double gap : {1., 2.})
        for (int i = 0; i < 72; ++i) s.poses.push_back({5. * i, {}, gap});
    return s;
}

SolverRun supplied(const Sweep& s) {
    SolverRun run{"offline fixture", "test-001", kr::input_sha256(manifest(s)), true, {}};
    for (auto p : s.poses) {
        const double x = *p.angle_deg * pi / 90;
        const double m = 1e-9 / *p.air_gap_mm;
        run.values.push_back({m * (std::sin(x) + 0.05 * std::sin(3 * x)), m * std::cos(x)});
    }
    return run;
}

Budget angles(double error) {
    Budget b;
    b.evaluation_id = "bench";
    b.receiver_spacing_mm = 2;
    b.electrical_limit_deg = 0.1;
    b.electrical_cycles_per_turn = 6;
    b.counts_per_turn = 65536;
    for (int i = 0; i < 72; ++i) {
        double x = 5 * i;
        b.evaluation.push_back({std::to_string(i), x, 1, 0, x + error, {}, {}});
    }
    return b;
}

Budget channels() {
    auto b = angles(0);
    b.calibration_id = "training";
    b.trim = Trim{};
    b.trim->sin_gain = 2;
    b.trim->sin_offset_v = 0.1;
    b.trim->cos_offset_v = -0.05;
    for (auto& s : b.evaluation) {
        const double a = *s.angle_deg * pi / 180;
        s.sin_v = std::sin(a) * 0.5 + 0.1;
        s.cos_v = std::cos(a) - 0.05;
        s.angle_deg.reset();
        auto training = s;
        training.id = "cal" + s.id;
        *training.sin_v += 0.001;
        b.calibration.push_back(training);
    }
    return b;
}

TEST_CASE("Series paths, opposed lobes, balanced layer changes and cutout coordinates", "[item731]") {
    using Kind = Copper::Kind;
    const auto a = synthesize();
    REQUIRE(a.petals.size() == 2);
    REQUIRE(a.stator_pcb == synthesize().stator_pcb);
    REQUIRE(a.target_pcb == synthesize().target_pcb);
    const auto stator = kr::parse_sexpr(a.stator_pcb);
    const auto target = kr::parse_sexpr(a.target_pcb);
    REQUIRE(stator.head() == "kicad_pcb");
    REQUIRE(stator.find("gr_circle"));
    REQUIRE(stator.find("version")->atom_at(1) == "20260206");
    REQUIRE(stator.find("footprint")->find_all("pad").size() == 6);
    REQUIRE(target.find("footprint")->find_all("pad").size() == 2);
    REQUIRE(a.design_rules.find("annular_width") != std::string::npos);
    std::map<std::string, std::vector<kr::Vec2>> vias;
    std::size_t traces = 0;
    for (std::size_t i = 0; i < a.stator.size(); ++i) {
        const auto& c = a.stator[i];
        if (c.kind == Kind::Via) vias[c.net].push_back(c.a);
        if (c.kind == Kind::Trace) ++traces;
        if (i && c.net == a.stator[i - 1].net) REQUIRE(kr::norm(c.a - a.stator[i - 1].b) == 0);
        for (std::size_t j = 0; j < i; ++j) {
            const auto& other = a.stator[j];
            if (other.layer != "*" && c.layer != "*" && c.layer != other.layer) continue;
            const double dist = kr::dist_segment_segment(c.a, c.b, other.a, other.b);
            if (c.net != other.net && dist < (c.diameter_mm + other.diameter_mm) / 2 + a.design.clearance_mm)
                FAIL("short or clearance violation");
            if (c.net == other.net && dist == 0 && kr::norm(other.b - c.a) != 0) FAIL("self intersection");
        }
    }
    CHECK(stator.find_all("segment").size() == traces);
    REQUIRE(vias["SIN"].size() == 9);
    REQUIRE(vias["COS"].size() == vias["SIN"].size());
    for (auto net : {"SIN", "COS"}) {
        const auto& points = vias.at(net);
        const double centre = net == std::string("SIN") ? 12 : 20;
        for (int i = 0; i < 4; ++i) {
            CHECK(kr::norm(points[i] + points[(i + 2) % 4]) < 2e-6);
            CHECK(std::abs(kr::norm(points[i]) + kr::norm(points[8 - i]) - 2 * centre) < 2e-6);
        }
        CHECK(std::abs(kr::norm(points[4]) - centre) < 1e-6);
    }
    kr::Em3dCutout cut;
    cut.box_um = kr::Box{-31000, -31000, 31000, 31000};
    cut.boundary_padding_um = 500;
    cut.plating_um = 20;
    cut.ports.push_back({"probe", {{"L1", "1"}, "F.Cu", "TX"}, {{"L1", "3"}, "F.Cu", "SIN"}});
    auto json = parse(kr::export_em3d_cutout(a.stator_pcb, cut));
    CHECK(json.obj_val.at("board_sha256").str_val == kr::input_sha256(a.stator_pcb));
    CHECK(json.obj_val.at("clip_nm").arr_val[0].int_val == -31000000);
}

TEST_CASE("Linear and inner layer synthesis and rule refusals", "[item731]") {
    Design d;
    d.pole_pairs = 3;
    d.inner_rx = true;
    d.tx_layer = "In1.Cu";
    d.linear = true;
    d.target_material = "aluminum";
    const auto a = synthesize(d);
    REQUIRE(a.petals.size() == 3);
    for (const auto* net : {"SIN", "COS"}) {
        CHECK(std::count_if(a.stator.begin(), a.stator.end(),
                            [&](const auto& c) { return c.kind == Copper::Kind::Via && c.net == net; }) == 13);
    }
    CHECK(a.stator_pcb.find("In2.Cu") != std::string::npos);
    CHECK(a.target_pcb.find("gr_rect") != std::string::npos);
    for (auto change : std::vector<void (*)(Design&)>{
             [](Design& x) { x.trace_mm = 0.1; }, [](Design& x) { x.clearance_mm = 0.1; },
             [](Design& x) { x.via_mm = 0.45; }, [](Design& x) { x.drill_mm = 0.2; },
             [](Design& x) { x.tx_layer = "X"; }, [](Design& x) { x.pole_pairs = 0; },
             [](Design& x) { x.tx_inner_mm = invalid; }, [](Design& x) { x.turns = 20; },
             [](Design& x) { x.board_radius_mm = 28.2; }, [](Design& x) { x.target_material = ""; }}) {
        Design bad;
        change(bad);
        CHECK_THROWS_AS(synthesize(bad), std::invalid_argument);
    }
}

TEST_CASE("Per-pose response, orthogonality, distortion and paired air gaps", "[item731]") {
    auto s = sweep();
    auto run = supplied(s);
    auto r = analyze(s, run);
    REQUIRE(r.verdict == "full_wave_verified");
    REQUIRE(r.responses.size() == 144);
    CHECK(std::abs(r.responses[0].cos_mvpk - 0.4 * pi) < 1e-10);
    REQUIRE(r.gap_decay == true);
    REQUIRE(r.spectra.size() == 2);
    for (const auto& spec : r.spectra) {
        CHECK(std::abs(spec.quadrature_error_deg) < 1e-8);
        CHECK(std::abs(spec.sin_thd - 0.05) < 1e-10);
        CHECK(spec.cos_thd < 1e-10);
        REQUIRE(spec.amplitude.size() == 8);
        CHECK(std::abs(spec.amplitude[2].sin_h * spec.air_gap_mm - 5e-11) < 1e-20);
    }
    CHECK(to_json(r) == to_json(analyze(s, run)));
    CHECK(to_html(r) == to_html(analyze(s, run)));
    CHECK(parse(to_json(r)).obj_val.at("verified").bool_val);
    for (std::size_t i = 0; i < s.poses.size(); ++i)
        run.values[i].cos_h = 1e-9 * std::cos((*s.poses[i].angle_deg * 2 + 3) * pi / 180) / *s.poses[i].air_gap_mm;
    CHECK(std::abs(analyze(s, run).spectra.at(0).quadrature_error_deg + 3) < 1e-8);
    run.values.back().sin_h = 1e-6;
    CHECK(analyze(s, run).verdict == "fail");
    run.values.back().sin_h = invalid;
    CHECK(analyze(s, run).verdict == "unassessed");
    run.values.pop_back();
    CHECK(analyze(s, run).verdict == "unassessed");
}

TEST_CASE("Prescreen, asymmetric reductions and solver binding", "[item731]") {
    auto s = sweep();
    auto r = analyze(s);
    REQUIRE(r.verdict == "analytical_prescreen");
    CHECK(r.gap_decay == true);
    CHECK_FALSE(parse(to_json(r)).obj_val.at("verified").bool_val);
    CHECK(r.spectra.at(0).amplitude[0].sin_h > 0);
    auto local = supplied(s);
    local.full_wave_3d = false;
    CHECK(analyze(s, local).verdict == "analytical_prescreen");
    s.poses.resize(36);
    auto undeclared = analyze(s, supplied(s));
    CHECK(undeclared.verdict == "unassessed");
    CHECK(undeclared.reason.find("asymmetric") != std::string::npos);
    s.reduce_rotation = true;
    auto run = supplied(s);
    const auto m = parse(manifest(s));
    CHECK(m.obj_val.at("schema").str_val == "kr.em3d.multipose_sweep");
    CHECK(m.obj_val.at("skips_asymmetric_trace_via_crossings").bool_val);
    CHECK(m.obj_val.at("y_axis").str_val == "down");
    auto reduced = analyze(s, run);
    CHECK(reduced.verdict == "analytical_prescreen");
    CHECK_FALSE(reduced.gap_decay.has_value());
    CHECK_FALSE(parse(to_json(reduced)).obj_val.at("verified").bool_val);
    CHECK(reduced.reason.find("asymmetric") != std::string::npos);
    s.frequency_hz = 2e6;
    CHECK(analyze(s, run).verdict == "unassessed");
    run = supplied(s);
    run.run_id.clear();
    CHECK(analyze(s, run).verdict == "unassessed");
    s.reduce_rotation = false;
    s.design.linear = true;
    s.design.inner_rx = true;
    s.design.ferrite_backing = true;
    for (auto& pose : s.poses) {
        pose.linear_offset_mm = *pose.angle_deg * pi * 16 / 180;
        pose.angle_deg.reset();
    }
    auto linear = analyze(s);
    CHECK(linear.verdict == "analytical_prescreen");
    CHECK(parse(linear.manifest).obj_val.at("ferrite_backing").bool_val);
    CHECK(linear.manifest.find("linear_offset_mm") != std::string::npos);
}

TEST_CASE("Incomplete or inconsistent sweep never verifies", "[item731]") {
    for (auto change : std::vector<void (*)(Sweep&)>{
             [](Sweep& s) { s.frequency_hz.reset(); }, [](Sweep& s) { s.conductivity_s_m.reset(); },
             [](Sweep& s) { s.tx_current_apk = 0; }, [](Sweep& s) { s.poses.back().air_gap_mm.reset(); },
             [](Sweep& s) { s.poses[1].angle_deg = 360; }, [](Sweep& s) { s.poses[0].linear_offset_mm = 0; },
             [](Sweep& s) { s.poses.clear(); }, [](Sweep& s) { s.harmonic_orders = 0; }}) {
        auto s = sweep();
        change(s);
        CHECK_THROWS_AS(manifest(s), std::invalid_argument);
        CHECK(analyze(s).verdict == "unassessed");
    }
    auto s = sweep();
    s.poses[2].angle_deg = 9;
    CHECK(analyze(s, supplied(s)).verdict == "unassessed");
    s = sweep();
    s.poses.pop_back();
    CHECK(analyze(s, supplied(s)).verdict == "unassessed");
    s = sweep();
    auto run = supplied(s);
    for (auto& m : run.values) m.sin_h = 0;
    CHECK(analyze(s, run).verdict == "unassessed");
}

TEST_CASE("Electrical wrap, peak, RMS, eighth order and mechanical counts", "[item731]") {
    auto b = angles(0);
    b.electrical_limit_deg = 0.11;
    for (auto& s : b.evaluation) *s.angle_deg += 0.1 * std::sin(*s.reference_deg * pi / 180);
    auto r = evaluate(b);
    REQUIRE(r.verdict == "pass");
    const auto& row = r.delays.at(0);
    REQUIRE(row.fit.size() == 8);
    CHECK(std::abs(row.peak_deg - 0.1) < 1e-6);
    CHECK(std::abs(row.rms_deg - 0.1 / std::sqrt(2.)) < 1e-6);
    CHECK(std::abs(row.fit[0].sin_deg - 0.1) < 1e-6);
    CHECK(std::abs(row.fit[7].cos_deg) < 1e-6);
    b = angles(0.12);
    auto constant = evaluate(b);
    CHECK(std::abs(constant.delays.at(0).mechanical_peak_deg - 0.02) < 1e-6);
    CHECK(std::abs(constant.delays.at(0).peak_counts - 0.02 * 65536 / 360) < 1e-6);
    b.evaluation[0].reference_deg = 359.99;
    b.evaluation[0].angle_deg = 0.01;
    b.evaluation[1].reference_deg = 0.01;
    b.evaluation[1].angle_deg = 359.99;
    auto wrapped = evaluate(b);
    b.evaluation[0].reference_deg = 360.01;
    CHECK(evaluate(b).verdict == "unassessed");
    const auto& values = wrapped.delays.at(0).samples;
    CHECK(std::abs(values.at(0).corrected_deg - 0.02) < 1e-6);
    CHECK(std::abs(values.at(1).raw_deg + 0.02) < 1e-6);
}

TEST_CASE("Switching edge delay budget and electrical thresholds", "[item731]") {
    auto b = angles(0.0340);
    CHECK(evaluate(b).verdict == "pass");
    CHECK(evaluate(angles(0.1)).verdict == "pass");
    CHECK(evaluate(angles(0.1732)).verdict == "fail");
    for (auto s : angles(0.0340).evaluation) {
        s.id = "late" + s.id;
        s.delay_us = 2;
        b.evaluation.push_back(s);
    }
    b.pickup = Budget::Pickup{1, 2000, 1, 1, 1};
    auto r = evaluate(b);
    REQUIRE(r.verdict == "fail");
    REQUIRE(r.delays.size() == 2);
    CHECK_FALSE(r.delays[0].pass);
    CHECK(r.delays[1].pass);
    CHECK(std::abs(r.delays[1].margin_deg - (0.066 - std::asin(0.002 * std::exp(-2.)) * 180 / pi)) < 1e-6);
    CHECK(to_json(r) == to_json(evaluate(b)));
    CHECK(to_html(r) == to_html(evaluate(b)));
    CHECK(parse(to_json(r)).obj_val.at("delays").arr_val.size() == 2);
    b.pickup->signal_vpk = 1e-5;
    CHECK(evaluate(b).delays.at(0).pickup_deg == 180);
    b.pickup->signal_vpk = 0;
    CHECK(evaluate(b).verdict == "unassessed");
}

TEST_CASE("Calibrated voltage and harmonic trim, disjoint acquisition IDs", "[item731]") {
    auto b = channels();
    b.evaluation_id = "bench</pre><script>\n\"";
    auto r = evaluate(b);
    REQUIRE(r.verdict == "pass");
    CHECK(r.delays[0].raw_peak_deg > 1);
    CHECK(r.delays[0].peak_deg < 1e-6);
    CHECK(parse(to_json(r)).obj_val.at("evaluation_id").str_val == b.evaluation_id);
    CHECK(to_html(r).find("<script>") == std::string::npos);
    b.trim->error[7].cos_deg = 0.05;
    auto fit_result = evaluate(b);
    CHECK(std::abs(fit_result.delays.at(0).fit.at(7).cos_deg + 0.05) < 1e-6);
    for (auto change : std::vector<void (*)(Budget&)>{
             [](Budget& x) { x.trim.reset(); }, [](Budget& x) { x.calibration.clear(); },
             [](Budget& x) { x.calibration.front().sin_v = x.evaluation.front().sin_v; },
             [](Budget& x) { x.calibration_id = x.evaluation_id; },
             [](Budget& x) { x.calibration = x.evaluation; }, [](Budget& x) { x.evaluation[0].air_gap_mm = 2; },
             [](Budget& x) { x.calibration[0].air_gap_mm = 2; },
             [](Budget& x) { x.evaluation[1].reference_deg = 360; },
             [](Budget& x) { x.evaluation[1].sin_v.reset(); }, [](Budget& x) { x.evaluation[1].delay_us.reset(); },
             [](Budget& x) { x.evaluation[1].sin_v = invalid; }, [](Budget& x) { x.receiver_spacing_mm.reset(); },
             [](Budget& x) { x.electrical_limit_deg.reset(); },
             [](Budget& x) { x.electrical_cycles_per_turn = 0; }, [](Budget& x) { x.counts_per_turn = 0; },
             [](Budget& x) { x.trim->sin_gain = invalid; }, [](Budget& x) { x.trim->error[1].sin_deg = invalid; },
             [](Budget& x) { x.evaluation.resize(5); }, [](Budget& x) { x.evaluation.clear(); }}) {
        auto bad = b;
        change(bad);
        auto refused = evaluate(bad);
        CHECK(refused.verdict == "unassessed");
        CHECK_FALSE(refused.reason.empty());
        parse(to_json(refused));
    }
}
} // namespace
