// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/kicad_pcb.hpp"
#include "kr/patch_array_synth.hpp"

#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Synth = PatchArraySynthesizer;
constexpr auto pi = std::numbers::pi;

void check_export(const PatchGeometry& g) {
    const auto mod = parse_kicad_sexpr(g.kicad_mod);
    CHECK(mod.head() == "footprint");
    REQUIRE(mod.find("version"));
    CHECK(mod.find("version")->number_at(1) == kMaxSupportedKiCadPcbVersion);
    const auto pads = mod.find_all("pad");
    REQUIRE(pads.size() == 2);
    CHECK_FALSE(pads[0]->find("net"));
    CHECK_FALSE(pads[1]->find("net"));
    CHECK(pads[1]->find("layers")->atom_at(1) == "B.Cu");
    CHECK(g.kicad_mod.find(PatchArrayDesign::qualification) != std::string::npos);
    const auto board = read_kicad_pcb(g.kicad_pcb);
    CHECK(board.serialize() == g.kicad_pcb);
    const auto* pr = pads[0]->find("primitives");
    REQUIRE(pr);
    const auto* placed = board.root.find("footprint")->find("pad")->find("primitives");
    REQUIRE(placed);
    CHECK(g.kicad_mod.substr(pr->byte_start, pr->byte_end - pr->byte_start) ==
          g.kicad_pcb.substr(placed->byte_start, placed->byte_end - placed->byte_start));
    const auto json = export_em3d_cutout(g.kicad_pcb, g.cutout);
    CHECK(json.find("\"polygons\"") != std::string::npos);
    CHECK(json.find("\"units\":\"nm\"") != std::string::npos);
    for (const auto& port : g.cutout.ports) CHECK(json.find(port.name) != std::string::npos);
}

TEST_CASE("GNSS square includes both fringe extensions and orthogonal hybrid paths", "[patch_array]") {
    PatchArraySpec s;
    s.substrate.height_nm = 1600000;
    for (auto f : {s.l1, s.l2, s.l5}) {
        s.frequency_hz = f;
        for (auto feed : {PatchFeed::Truncated, PatchFeed::Quadrature}) {
            CAPTURE(f, feed);
            s.feed = feed;
            auto d = Synth::synthesize(s);
            REQUIRE(d.elements.size() == 1);
            const auto& e = d.elements[0];
            CHECK(e.width_nm == e.length_nm);
            CHECK(std::abs(e.length_nm + 2 * d.fringe_nm - d.wavelength_nm / (2 * std::sqrt(d.effective_er))) < 0.51);
            if (f == s.l1) CHECK(e.length_nm == 54681935);
            CHECK(d.ground_margin_nm >= d.wavelength_nm / 4);
            REQUIRE(d.axial_ratio_bandwidth_mhz);
            CHECK(*d.axial_ratio_bandwidth_mhz > 0);
            if (feed == PatchFeed::Quadrature) {
                CHECK(std::abs(*d.axial_ratio_bandwidth_mhz * s.loaded_q * 1e6 / f - std::sqrt(0.5)) < 1e-9);
                CHECK(d.truncation_nm == 0);
                CHECK(d.transformer_width_nm > d.corners[0].trace_nm);
                CHECK(d.quarter_wave_nm > 0);
                REQUIRE(d.nominal.cutout.ports.size() == 2);
                CHECK(d.nominal.cutout.ports.back().name == "isolation_50ohm");
            } else {
                CHECK(std::abs(2 * s.loaded_q * std::pow(double(d.truncation_nm) / e.length_nm, 2) - 1) < 1e-6);
                CHECK(d.nominal.cutout.ports.size() == 1);
                CHECK(d.warnings.empty());
                CHECK(std::abs(*d.axial_ratio_bandwidth_mhz * s.loaded_q * 1e6 / f - 0.348) < 1e-9);
            }
            check_export(d.nominal);
        }
    }
}

TEST_CASE("Installed ground, dielectric loss and rough copper are screened", "[patch_array]") {
    PatchArraySpec s;
    s.frequency_hz = s.l1;
    s.feed = PatchFeed::Truncated;
    auto d = Synth::synthesize(s);
    s.ground_margin_nm = d.ground_margin_nm - 1;
    CHECK(Synth::synthesize(s).warnings.size() == 1);
    s.ground_margin_nm = d.ground_margin_nm;
    s.ground_unbroken = false;
    CHECK(Synth::synthesize(s).warnings.size() == 1);
    s = {};
    CHECK(Synth::synthesize(s).warnings.empty());
    s.substrate.fr4 = true;
    CHECK(Synth::synthesize(s).warnings.size() == 1);
    s.substrate.fr4 = false;
    s.substrate.roughness_rms_um = 1.5;
    s.substrate.height_nm = 150000;
    d = Synth::synthesize(s);
    CHECK(d.warnings.size() == 2);
    CHECK(d.roughness_loss_factor > 1.9);
    CHECK(d.roughness_loss_factor < 2);
}

TEST_CASE("Inset dimensions, series links and two corporate tree sizes survive export", "[patch_array]") {
    PatchArraySpec s;
    for (auto f : {24000000000LL, 60000000000LL, 77000000000LL, 79000000000LL, 81000000000LL}) {
        s.frequency_hz = f;
        for (auto feed : {PatchFeed::Inset, PatchFeed::Series, PatchFeed::Corporate}) {
            s.feed = feed;
            s.count = 4;
            CAPTURE(f, feed);
            const auto d = Synth::synthesize(s);
            REQUIRE(d.elements.size() == (feed == PatchFeed::Inset ? 1 : feed == PatchFeed::Series ? 4 : 16));
            const auto& e = d.elements.front();
            if (f == 77000000000LL) {
                CHECK(e.width_nm == 1376528);
                CHECK(e.length_nm == 1064426);
                CHECK(std::abs(d.effective_er - 2.688896497) < 1e-8);
                CHECK(std::abs(d.fringe_nm - 61371.913) < 0.001);
            }
            if (feed == PatchFeed::Series) {
                CHECK(d.pitch_nm == e.length_nm + d.series_link_nm);
                CHECK(d.elements[3].y_nm == 3 * d.pitch_nm);
                CHECK(d.elements[0].weight == 1);
            } else {
                const auto resistance = s.edge_ohm * std::pow(std::cos(pi * d.inset_nm / e.length_nm), 2);
                CHECK(std::abs(resistance - 50) < 0.001);
                if (feed == PatchFeed::Corporate) {
                    CHECK(d.transformer_width_nm < d.corners[0].trace_nm);
                    CHECK(d.quarter_wave_nm > 0);
                    CHECK(d.elements[15].x_nm == 3 * d.pitch_nm);
                    s.count = 2;
                    auto small = Synth::synthesize(s);
                    CHECK(small.elements.size() == 4);
                    check_export(small.nominal);
                    for (std::size_t i = 1; i < small.corners.size(); ++i)
                        check_export(Synth::geometry(s, i));
                    s.count = 4;
                }
            }
            REQUIRE(d.corners.size() == 5);
            check_export(d.nominal);
            for (std::size_t i = 1; i < d.corners.size(); ++i)
                check_export(Synth::geometry(s, i));
        }
    }
}

TEST_CASE("Corporate impedance steps start at the quarter-wave plane", "[patch_array]") {
    PatchArraySpec s;
    s.feed = PatchFeed::Corporate;
    const auto d = Synth::synthesize(s);
    const auto mod = parse_kicad_sexpr(d.nominal.kicad_mod);
    const auto polys = mod.find("pad")->find("primitives")->find_all("gr_poly");
    // At the input the first split runs left. The wider strip starts exactly
    // one quarter-wave left of the port. The second split runs upwards.
    const auto right = polys.at(1)->find("pts")->find_all("xy").at(1);
    const auto bottom = polys.at(3)->find("pts")->find_all("xy").at(2);
    CHECK(std::llround(right->number_at(1) * 1e6) == -d.quarter_wave_nm);
    CHECK(std::llround(bottom->number_at(2) * 1e6) == -d.quarter_wave_nm);
}

TEST_CASE("77 GHz corners keep pitch fixed and detune the fabricated patch", "[patch_array]") {
    PatchArraySpec s;
    s.substrate.dk_tolerance = 0.05;
    const auto d = Synth::synthesize(s);
    REQUIRE(d.corners.size() == 7);
    CHECK(d.corners[0].drift_mhz == 0);
    const double drift[] = {0, 1656.385, 985.352, -960.763, -1588.062};
    for (std::size_t i = 0; i < 5; ++i) {
        const auto& c = d.corners[i];
        CHECK(c.trace_nm == d.corners[0].trace_nm + c.bias_nm);
        CHECK(c.length_nm == d.elements[0].length_nm + c.bias_nm);
        CHECK(std::abs(c.drift_mhz - drift[i]) < 0.001);
        const auto g = Synth::geometry(s, i);
        CHECK((g.kicad_mod == d.nominal.kicad_mod) == (i == 0));
        if (i == 0) CHECK(g.kicad_pcb == d.nominal.kicad_pcb);
    }
    CHECK(d.corners[5].drift_mhz > 0);
    CHECK(d.corners[6].drift_mhz < 0);
    auto low = Synth::geometry(s, 5);
    CHECK(low.kicad_mod == d.nominal.kicad_mod);
    CHECK(low.kicad_pcb != d.nominal.kicad_pcb);
    check_export(low);
    CHECK_THROWS_AS(Synth::geometry(s, 7), std::invalid_argument);
}

TEST_CASE("Grating gate uses the shortest wavelength and rejects unsafe spacing", "[patch_array]") {
    PatchArraySpec s;
    s.feed = PatchFeed::Corporate;
    s.upper_hz = 81000000000;
    s.max_scan_deg = 25;
    auto d = Synth::synthesize(s);
    const double limit = 299792458e9 / 81000000000. / (1 + std::sin(25 * pi / 180));
    CHECK(std::abs(d.spacing_limit_nm - limit) < 1e-6);
    s.pitch_nm = static_cast<std::int64_t>(std::floor(limit));
    CHECK(Synth::synthesize(s).pitch_nm == s.pitch_nm);
    ++s.pitch_nm;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s.pitch_nm = 1000000;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s.feed = PatchFeed::Series;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s.max_scan_deg = 70;
    s.pitch_nm = 0;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
}

TEST_CASE("Array factor resolves steering, taper, phase errors and disabled elements", "[patch_array]") {
    PatchArraySpec s;
    s.feed = PatchFeed::Series;
    s.count = 2;
    auto d = Synth::synthesize(s);
    auto phase = -2 * pi * d.pitch_nm / d.wavelength_nm * std::sin(15 * pi / 180);
    CHECK(std::abs(Synth::array_factor(d, 15, 90) - (1. + std::polar(1., phase)) / 2.) < 1e-12);
    CHECK(std::abs(Synth::array_factor(d, 0, 0, 0, 0, {1., -1.})) < 1e-12);
    CHECK(std::abs(Synth::array_factor(d, 10, 90, 0, 0, {1., 0.})) == 1);
    CHECK_THROWS_AS(Synth::array_factor(d, 0, 0, 0, 0, {0., 0.}), std::invalid_argument);
    CHECK_THROWS_AS(Synth::array_factor(d, 0, 0, 0, 0, {1.}), std::invalid_argument);
    CHECK_THROWS_AS(Synth::array_factor(d, 0, 0, 31), std::invalid_argument);
    CHECK_FALSE(Synth::beam(d, 0, 0).hpbw_deg);
    CHECK_FALSE(Synth::beam(d, 0, 90).sll_db);
    s.count = 4;
    auto uniform = Synth::beam(Synth::synthesize(s), 0, 90);
    REQUIRE(uniform.sll_db);
    CHECK(std::abs(*uniform.sll_db + 11.30334) < 0.001);
    s.taper = PatchTaper::DolphChebyshev;
    for (int n : {4, 7, 8}) {
        s.count = n;
        d = Synth::synthesize(s);
        CHECK(d.elements[0].width_nm == d.elements.back().width_nm);
        CHECK(d.elements[0].width_nm < d.elements[n / 2].width_nm);
        auto b = Synth::beam(d, 0, 90);
        REQUIRE(b.sll_db);
        CHECK(std::abs(*b.sll_db - s.sidelobe_db) < 0.01);
        if (n == 4) CHECK(b.hpbw_deg > uniform.hpbw_deg);
    }
    s = {};
    s.feed = PatchFeed::Corporate;
    d = Synth::synthesize(s);
    const auto l = Synth::beam(d, -20), r = Synth::beam(d, 20);
    REQUIRE(l.hpbw_deg);
    REQUIRE(r.hpbw_deg);
    CHECK(std::abs(*l.hpbw_deg - *r.hpbw_deg) < 1e-9);
    for (double scan : {-20., 0., 20.}) {
        CHECK(std::abs(Synth::array_factor(d, scan, 45, scan, 45)) == 1);
        CHECK(std::abs(Synth::array_factor(d, scan + 5, 45, scan, 45)) < 1);
    }
}

TEST_CASE("Patch inputs refuse nonphysical or unsupported seeds", "[patch_array]") {
    PatchArraySpec s;
    s.substrate.er = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s = {};
    s.edge_ohm = 49;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s = {};
    s.frequency_hz = s.l5;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s.feed = PatchFeed::Truncated;
    s.loaded_q = 0;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s = {};
    s.feed = PatchFeed::Corporate;
    s.count = 3;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s.count = 4;
    s.taper = PatchTaper::DolphChebyshev;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
    s = {};
    s.substrate.height_nm = 1000000;
    CHECK_THROWS_AS(Synth::synthesize(s), std::invalid_argument);
}
}  // namespace

TEST_CASE("Independent patch ports use the KiCad azimuth and require coupled data", "[patch_array]") {
    kr::PatchArraySpec spec;
    spec.feed = kr::PatchFeed::Corporate;
    spec.count = 2;
    using Synth = kr::PatchArraySynthesizer;
    auto design = Synth::synthesize(spec);
    design.elements[2].weight = .7;
    CHECK_THROWS(Synth::finite_array(design, 2, 3, 1));
    CHECK_THROWS(Synth::finite_array(design, 2, 2, 1, 64));
    auto array = Synth::finite_array(design, 2, 2, 1);
    kr::FloquetScan scan{double(spec.frequency_hz), 20, 90};
    CHECK_THROWS(kr::synthesize_active_array(array, scan));
    array.scattering.resize(16);
    array.embedded = {{1., .9, .8, .7}};
    CHECK_THROWS(kr::synthesize_active_array(array, scan));
    array.scattering[2] = array.scattering[8] = .1;
    auto result = kr::synthesize_active_array(array, scan);
    double phase = 2 * std::numbers::pi * design.pitch_nm / design.wavelength_nm *
                   std::sin(20 * std::numbers::pi / 180);
    auto wave = std::polar(.7, phase);
    CHECK(std::abs(result.incident[2] - wave) < 1e-12);
    CHECK(std::abs(result.active_s[0].value() - .1 * wave) < 1e-12);
    CHECK(std::abs(result.field[0] - (1.9 + 1.8 * wave)) < 1e-12);
}

TEST_CASE("Independent rectangular patch arrays use a separable voltage taper", "[patch_array]") {
    kr::PatchGrid grid{5, 8, 15000000, 12000000, kr::PatchTaper::DolphChebyshev, -30};
    const auto array = kr::PatchArraySynthesizer::finite_array(grid, 181);
    REQUIRE(array.positions_m.size() == 40);
    CHECK(std::abs(array.positions_m.back()[0] - .105) < 1e-12);
    CHECK(std::abs(array.positions_m.back()[1] + .048) < 1e-12);
    CHECK(array.taper.front() == array.taper.back());
    CHECK(array.taper[0] < array.taper[3]);
    CHECK(array.taper[3] < array.taper[19]);
    CHECK(array.taper[19] == 1);
    grid.columns = 9;
    CHECK_THROWS(kr::PatchArraySynthesizer::finite_array(grid, 181));
}
