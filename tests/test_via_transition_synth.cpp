// SPDX-License-Identifier: AGPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "kr/via_transition_synth.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>

namespace {
using namespace kr;
using Synth = ViaTransitionSynthesizer;

ViaTransitionSpec launch() {
    ViaTransitionSpec s{};
    s.stack = {{200, 200, 300, 400, 500}, 35, 20, 2, 4, 0.016};
    s.data_rate_gbps = 16;
    s.target_ohm = 100;
    return s;
}

constexpr ViaTransitionLayout tight{400, 1100, 6};
const std::vector<int> openings{400, 450, 500, 550, 600, 650, 700, 750, 800, 850, 900, 950, 1000};
const std::vector<int> distances{900, 1100, 1250, 1400, 1600, 1800, 2000};

detail::JsonValue read_json(const std::string& text) {
    detail::JsonValue root;
    std::string error;
    const bool ok = detail::StrictJsonParser(text).parse(root, error);
    INFO(error);
    REQUIRE(ok);
    return root;
}

TEST_CASE("A via resonance crossing the band proposes a guarded point depth", "[via_transition_synth]") {
    REQUIRE(std::abs(*Synth::quarter_wave_ghz(1000, 4) - 37.47405725) < 1e-12);
    REQUIRE_FALSE(Synth::quarter_wave_ghz(0, 4));
    REQUIRE_THROWS_AS(Synth::quarter_wave_ghz(-1, 4), std::invalid_argument);
    REQUIRE_THROWS_AS(Synth::quarter_wave_ghz(100, 0), std::invalid_argument);
    auto s = launch();
    const auto r = Synth::evaluate(s, tight);
    REQUIRE(r.nominal.residual_um == 1322.5);
    REQUIRE(r.harmonics_ghz == std::array<double, 3>{8, 24, 40});
    REQUIRE(r.resonance_in_band == std::array<bool, 3>{false, false, true});
    REQUIRE(r.corners.size() == 4);
    REQUIRE(r.proposed_backdrill_um == 1095);
    REQUIRE_FALSE(r.spec.backdrill_um);
    s.backdrill_um = r.proposed_backdrill_um;
    const auto cut = Synth::evaluate(s, tight);
    REQUIRE(cut.nominal.residual_um == 302.5);
    REQUIRE_FALSE(cut.resonance_in_band.back());
    REQUIRE_FALSE(cut.proposed_backdrill_um);
    REQUIRE(cut.worst.sdd21 > r.worst.sdd21);
    s.backdrill_um = 1096;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s.backdrill_um = 175;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
}

TEST_CASE("A lossless open stub at Nyquist reflects the incident differential wave", "[via_transition_synth]") {
    auto s = launch();
    s.stack.loss_tangent = 0;
    s.data_rate_gbps = 2 * *Synth::quarter_wave_ghz(1322.5, 4);
    const auto r = Synth::evaluate(s, tight);
    REQUIRE(r.resonance_in_band.front());
    REQUIRE(std::abs(r.nominal.worst.sdd11 - 1) < 1e-12);
    REQUIRE(r.nominal.worst.sdd21 < 1e-12);
    REQUIRE(r.nominal.worst.scd21 < 1e-12);
    REQUIRE_FALSE(read_json(r.json()).obj_val.at("full_wave_extracted").bool_val);
}

TEST_CASE("Only a safe effective backdrill can be suggested", "[via_transition_synth]") {
    auto s = launch();
    s.data_rate_gbps = 11;
    auto r = Synth::evaluate(s, tight);
    REQUIRE(*r.nominal.resonance_ghz > r.harmonics_ghz.back());
    REQUIRE(r.resonance_in_band.back());
    REQUIRE(r.proposed_backdrill_um);
    s.data_rate_gbps = 10;
    REQUIRE_FALSE(Synth::evaluate(s, tight).proposed_backdrill_um);
    s.data_rate_gbps = 64;
    r = Synth::evaluate(s, tight);
    REQUIRE(r.resonance_in_band.front());
    REQUIRE_FALSE(r.proposed_backdrill_um);
    s.data_rate_gbps = 16;
    s.fab.backdrill_oversize_um = 30;
    REQUIRE_FALSE(Synth::evaluate(s, tight).proposed_backdrill_um);
    s.backdrill_um = 900;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s.backdrill_um.reset();
    s.fab.backdrill_oversize_um = 600;
    REQUIRE_FALSE(Synth::evaluate(s, tight).proposed_backdrill_um);
}

TEST_CASE("All eight manufacturing corners bound the linear mixed-mode amplitudes", "[via_transition_synth]") {
    auto s = launch();
    s.backdrill_um = 1095;
    const auto r = Synth::evaluate(s, tight);
    std::set<std::tuple<int, int, double>> seen;
    auto worst = r.nominal.worst;
    for (const auto& c : r.corners) {
        REQUIRE(std::abs(c.registration_um) == 25);
        REQUIRE(std::abs(c.depth_error_um) == 100);
        REQUIRE((c.thickness_scale == 0.95 || c.thickness_scale == 1.05));
        seen.emplace(c.registration_um, c.depth_error_um, c.thickness_scale);
        REQUIRE(c.residual_um >= 142.5);
        REQUIRE(c.residual_um <= 462.5);
        REQUIRE(c.inductance_nh > 0);
        REQUIRE(c.capacitance_pf > 0);
        REQUIRE(std::abs(c.tdr_reflection) < 1);
        REQUIRE(c.worst.sdd11 <= 1);
        REQUIRE(c.worst.sdd21 >= 0);
        REQUIRE(c.worst.scd21 <= 1);
        worst.sdd11 = std::max(worst.sdd11, c.worst.sdd11);
        worst.sdd21 = std::min(worst.sdd21, c.worst.sdd21);
        worst.scd21 = std::max(worst.scd21, c.worst.scd21);
    }
    REQUIRE(seen.size() == 8);
    REQUIRE(r.worst.sdd11 == worst.sdd11);
    REQUIRE(r.worst.sdd21 == worst.sdd21);
    REQUIRE(r.worst.scd21 == worst.scd21);
    REQUIRE(r.worst.sdd11 > r.nominal.worst.sdd11);
    s.fab.depth_tolerance_um = s.fab.registration_um = 0;
    s.fab.thickness_fraction = 0;
    REQUIRE(Synth::evaluate(s, tight).corners.size() == 1);
}

TEST_CASE("The legal search matches three impedances and improves the 100 ohm launch", "[via_transition_synth]") {
    auto s = launch();
    s.backdrill_um = 1095;
    for (double target : {85., 90., 100.}) {
        CAPTURE(target);
        s.target_ohm = target;
        const auto r = Synth::optimize(s, openings, distances);
        const auto baseline = Synth::evaluate(s, {400, r.layout.return_radius_um, r.layout.return_count});
        REQUIRE(std::abs(r.nominal.z_diff_ohm - target) < std::abs(baseline.nominal.z_diff_ohm - target));
        REQUIRE(std::abs(r.nominal.z_diff_ohm - target) < 1.5);
        if (target == 100) {
            const auto before = Synth::evaluate(s, tight);
            REQUIRE(r.worst.sdd11 < before.worst.sdd11);
            REQUIRE(r.worst.sdd21 > before.worst.sdd21);
            REQUIRE(r.worst.scd21 < before.worst.scd21);
        }
    }
}

TEST_CASE("Shifting a mirrored ring converts differential power to common mode", "[via_transition_synth]") {
    auto s = launch();
    s.backdrill_um = 1000;
    for (int count : {2, 4, 6}) {
        CAPTURE(count);
        const auto balanced = Synth::evaluate(s, {500, 1500, count});
        const auto shifted = Synth::evaluate(s, {500, 1500, count, 150});
        REQUIRE(balanced.returns_um.size() == static_cast<std::size_t>(count));
        REQUIRE_FALSE(balanced.asymmetric_returns);
        REQUIRE(balanced.nominal.worst.scd21 < 1e-12);
        REQUIRE(shifted.asymmetric_returns);
        REQUIRE(shifted.nominal.worst.scd21 > 1e-5);
        REQUIRE(shifted.worst.scd21 > balanced.worst.scd21);
        REQUIRE(std::abs(shifted.worst.scd21 - Synth::evaluate(s, {500, 1500, count, -150}).worst.scd21) < 1e-12);
    }
}

TEST_CASE("Invalid material, fabrication or geometry cannot produce a candidate", "[via_transition_synth]") {
    auto s = launch();
    for (auto g : {ViaTransitionLayout{399, 1100, 6}, {400, 700, 2}, {400, 1100, 3}, {500, 1400, 4, 250},
                   {900, 1100, 6}, {400, 1100, 2, 1200}, {400, -1, 4}})
        REQUIRE_THROWS_AS(Synth::evaluate(s, g), std::invalid_argument);
    REQUIRE_THROWS_AS(Synth::optimize(s, {399}, {2000}), std::invalid_argument);
    REQUIRE_THROWS_AS(Synth::optimize(s, {}, distances), std::invalid_argument);
    REQUIRE(Synth::optimize(s, {399, 400}, {700, 1100}).layout.antipad_radius_um == 400);
    s.fab.hole_gap_um = 701;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s.fab.hole_gap_um = 700;
    REQUIRE(Synth::evaluate(s, {400, 1100, 2}).returns_um.size() == 2);
    s.fab.hole_gap_um = 901;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s = launch();
    s.fab.annular_ring_um = 76;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s = launch();
    s.fab.depth_tolerance_um = -1;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s = launch();
    s.entry_width_um = 0;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s = launch();
    s.stack.loss_tangent = std::numeric_limits<double>::quiet_NaN();
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s = launch();
    s.stack.dielectric_um[3] = 0;
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
    s = launch();
    s.data_rate_gbps = std::numeric_limits<double>::infinity();
    REQUIRE_THROWS_AS(Synth::evaluate(s, tight), std::invalid_argument);
}

TEST_CASE("Reusing the launch requires the characterized stack envelope", "[via_transition_synth]") {
    const auto s = launch();
    const auto r = Synth::evaluate(s, tight);
    auto actual = s.stack;
    actual.dielectric_um = {210, 210, 315, 420, 525};
    REQUIRE(r.compatible(actual));
    REQUIRE(Synth::fixture(r, actual).kicad_pcb.find("(thickness 0.525000)") != std::string::npos);
    actual.dielectric_um[3] = 400;
    REQUIRE_FALSE(r.compatible(actual));
    REQUIRE_THROWS_AS(Synth::fixture(r, actual), std::invalid_argument);
    actual.dielectric_um = {220, 220, 330, 440, 550};
    REQUIRE_FALSE(r.compatible(actual));
    actual = s.stack;
    actual.er_eff = 3.9;
    REQUIRE_FALSE(r.compatible(actual));
    actual = s.stack;
    actual.exit_layer = 3;
    REQUIRE_FALSE(r.compatible(actual));
}

TEST_CASE("A real four-port cutout contains ordered signals, returns and reference openings", "[via_transition_synth]") {
    auto s = launch();
    for (int taper : {0, 350}) {
        s.taper_um = taper;
        if (taper) s.backdrill_um = 1095;
        auto r = Synth::optimize(s, openings, distances);
        const auto f = Synth::fixture(r, s.stack);
        REQUIRE(f.bottom_point_depth_um == s.backdrill_um);
        REQUIRE(f.tool_diameter_um == 450);
        REQUIRE(f.point_height_um == 75);
        const auto data = export_em3d_cutout(f.kicad_pcb, f.request);
        const auto again = Synth::fixture(r, s.stack);
        REQUIRE(export_em3d_cutout(again.kicad_pcb, again.request) == data);
        const auto doc = read_json(data).obj_val;
        REQUIRE(doc.at("excluded").arr_val.empty());
        REQUIRE(doc.at("stackup").arr_val.size() == 11);
        const auto& ports = doc.at("request").obj_val.at("ports").arr_val;
        REQUIRE(ports.size() == 4);
        REQUIRE(ports[0].obj_val.at("name").str_val == "in_P");
        REQUIRE(ports[3].obj_val.at("name").str_val == "out_N");
        int vias = 0, planes = 0, launches = 0;
        for (const auto& item : doc.at("geometry").arr_val) {
            const auto& fields = item.obj_val;
            const auto& kind = fields.at("kind").str_val;
            if (kind == "via") {
                REQUIRE(fields.at("drill_nm").int_val == s.drill_um * 1000);
                ++vias;
            }
            if (kind != "zone") continue;
            if (fields.at("net").str_val == "GND") {
                REQUIRE(fields.at("cutouts").arr_val.size() == 1);
                REQUIRE(fields.at("fills").arr_val.at(0).obj_val.at("points").arr_val.size() > 128);
                ++planes;
            } else {
                const auto vertices = fields.at("fills").arr_val.at(0).obj_val.at("points").arr_val.size();
                REQUIRE(vertices == (taper ? 6u : 4u));
                ++launches;
            }
        }
        REQUIRE(vias == r.layout.return_count + 2);
        REQUIRE(planes == 4);
        REQUIRE(launches == 4);
    }
}

TEST_CASE("Search order and duplicates preserve a strict, unqualified JSON screen", "[via_transition_synth]") {
    auto s = launch();
    auto a = openings, b = distances;
    const auto r = Synth::optimize(s, a, b);
    std::reverse(a.begin(), a.end());
    std::reverse(b.begin(), b.end());
    b.push_back(b.front());
    REQUIRE(Synth::optimize(s, a, b).json() == r.json());
    const auto doc = read_json(r.json()).obj_val;
    REQUIRE(doc.at("compliance").str_val == "indeterminate");
    REQUIRE_FALSE(doc.at("full_wave_extracted").bool_val);
    REQUIRE(doc.at("corners").arr_val.size() == 4);
    REQUIRE(doc.at("proposed_backdrill_um").int_val == 1095);
    REQUIRE(doc.at("geometry").obj_val.at("bottom_point_depth_um").kind == detail::JsonValue::Kind::Null);
    s.backdrill_um = 1095;
    const auto cut = read_json(Synth::evaluate(s, tight).json()).obj_val;
    REQUIRE(cut.at("corners").arr_val.size() == 8);
    REQUIRE(cut.at("proposed_backdrill_um").kind == detail::JsonValue::Kind::Null);
}
}  // namespace
