// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/stackup_dispersion.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

StackupModel fixture(LineGeometry geometry, double copper = 18) {
    StackupModel model;
    model.library.materials["cloth"] = {2116, 55, 4, 0.015, 1e9};
    auto& region = model.regions["rigid"];
    const bool strip = geometry == LineGeometry::Stripline || geometry == LineGeometry::AsymmetricStripline;
    const bool broad = geometry == LineGeometry::Broadside;
    const int count = strip || broad ? 4 : 2;
    for (int i = 0; i < count; ++i) {
        auto& foil = region.foils.emplace_back();
        foil.layer = i == 0 ? "F.Cu" : i == count - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        foil.thickness_um = copper;
        foil.weight_oz_ft2 = 0.5;
        foil.reference_plane = (i == 0 && count == 4) || (i == 1 && count == 2) || (i == 2 && strip) || i == 3;
        if (i + 1 == count) continue;
        double height = 200;
        if (i == 1 && geometry == LineGeometry::AsymmetricStripline) height = 300;
        if (i == 1 && broad) height = 400;
        foil.below.push_back({"cloth", i == 1 ? PlyKind::Core : PlyKind::Prepreg, height});
    }
    return model;
}

StackupTrace trace(LineGeometry geometry, bool differential = false) {
    const bool buried = geometry == LineGeometry::Stripline || geometry == LineGeometry::AsymmetricStripline ||
                        geometry == LineGeometry::Broadside;
    return {"rigid", buried ? "In1.Cu" : "F.Cu", geometry, 1e9, 200, 0, differential,
            geometry == LineGeometry::Broadside ? 0.0 : 150.0, 100};
}

// Principal value of the loss integral over the declared band. Subtract
// f*loss(f) to remove the pole and integrate its contribution exactly.
double hilbert(const MaterialLibrary& lib, double f) {
    constexpr double lo = 1e6, hi = 1e11;
    constexpr int bins = 10000;
    const double step = std::log(hi / lo) / bins;
    const auto loss = [&](double x) { return -lib.sample("cloth", x).epsilon.imag(); };
    const double lf = loss(f);
    double sum = 0;
    for (int i = 0; i < bins; ++i) {
        const double x = lo * std::exp((i + 0.5) * step);
        sum += x * (x * loss(x) - f * lf) / (x * x - f * f);
    }
    const double correction = 0.5 * lf * std::log((hi - f) / (hi + f) * (f + lo) / (f - lo));
    return 2 / std::numbers::pi * (step * sum + correction);
}

TEST_CASE("Dispersion matches the reference and Kramers-Kronig loss integral", "[stackup_dispersion]") {
    auto lib = fixture(LineGeometry::Microstrip).library;
    const auto ref = lib.sample("cloth", 1e9);
    CHECK(ref.dk() == Approx(4));
    CHECK(ref.df() == Approx(0.015));
    double previous = 10;
    for (int i = 0; i <= 50; ++i) {
        const double hz = 1e6 * std::pow(10.0, i / 10.0);
        const auto sample = lib.sample("cloth", hz);
        CHECK(sample.dk() < previous);
        CHECK(sample.dk() > 1);
        CHECK(sample.df() > 0);
        CHECK(sample.epsilon == lib.sample("cloth", hz).epsilon);
        previous = sample.dk();
    }
    // Put both pole cutoffs inside the band. Differencing cancels the
    // optical term and most of the unobserved tails (residual < 2e-7).
    auto& m = lib.materials.at("cloth");
    m.pole_low_hz = 1e7;
    m.pole_high_hz = 1e10;
    const double change = lib.sample("cloth", 1e8).dk() - lib.sample("cloth", 1e9).dk();
    CHECK(change == Approx(hilbert(lib, 1e8) - hilbert(lib, 1e9)).margin(3e-7));
    m.df = 0;
    CHECK(lib.sample("cloth", 1e11).dk() == 4);
    CHECK(lib.sample("cloth", 1e6).df() == 0);
}

TEST_CASE("No extrapolation or dielectric inference from glass weave", "[stackup_dispersion]") {
    MaterialLibrary lib;
    for (int style : {106, 1080, 2116, 3313, 7628}) {
        lib.materials["unknown"] = {style, 48};
        CHECK_NOTHROW(lib.validate());
        CHECK_THROWS_WITH(lib.sample("unknown", 1e9), ContainsSubstring("unverified"));
    }
    CHECK_THROWS_AS(lib.sample("missing", 1e9), std::invalid_argument);
    auto& m = lib.materials.at("unknown");
    m = {106, 65, 3.8, 0.012, 1e9, 1e8, 1e10};
    for (double hz : {0.0, 1e6, 1e11, std::numeric_limits<double>::quiet_NaN()})
        CHECK_THROWS_WITH(lib.sample("unknown", hz), ContainsSubstring("frequency"));
    m.pole_low_hz = m.pole_high_hz;
    CHECK_THROWS_AS(lib.validate(), std::invalid_argument);
    m.pole_low_hz = 1e3;
    m.df = 1;
    CHECK_THROWS_WITH(lib.validate(), ContainsSubstring("permittivity"));
    m = {42, 50};
    CHECK_THROWS_AS(lib.validate(), std::invalid_argument);
    m = {1080, 101};
    CHECK_THROWS_AS(lib.validate(), std::invalid_argument);
}

TEST_CASE("Foil models increase conductor loss and phase delay independently of dielectric loss",
          "[stackup_dispersion]") {
    const FoilRoughness hb{FoilFinish::HammerstadBekkadal, 1.2};
    const auto spheres = FoilRoughness::cannonball(0.8);
    CHECK(spheres.area_ratio == Approx(13 * std::numbers::pi / 9));
    // At 10 GHz the 20 C copper skin depth is 0.6608284963 um.
    CHECK(hb.loss_factor(1e10) == Approx(1.8641971852).epsilon(1e-9));
    CHECK(spheres.loss_factor(1e10) == Approx(4.1408151181).epsilon(1e-9));
    for (const auto& rough : {hb, spheres}) {
        auto model = fixture(LineGeometry::Microstrip);
        auto q = trace(LineGeometry::Microstrip);
        ImpedanceSynthesizer smooth(model);
        model.regions.at("rigid").foils[0].bottom = rough;
        ImpedanceSynthesizer one_face(model);
        model.regions.at("rigid").foils[0].top = rough;
        ImpedanceSynthesizer both(model);
        double factor = 1, loss = 0;
        for (double f : {1e6, 1e7, 1e8, 1e9, 1e10, 1e11}) {
            q.frequency_hz = f;
            CHECK(rough.loss_factor(f) > factor);
            factor = rough.loss_factor(f);
            const auto a = smooth.solve(q), b = one_face.solve(q), d = both.solve(q);
            CHECK(a.conductor_db_per_m < b.conductor_db_per_m);
            CHECK(b.conductor_db_per_m < d.conductor_db_per_m);
            CHECK(d.conductor_db_per_m > loss);
            CHECK(a.delay.ps_per_mm < d.delay.ps_per_mm);
            CHECK(a.dielectric_db_per_m == d.dielectric_db_per_m);
            loss = d.conductor_db_per_m;
        }
    }
    CHECK(hb.loss_factor(1e11) < 2);
    CHECK_THROWS_AS(FoilRoughness::cannonball(0).loss_factor(1e9), std::invalid_argument);
    CHECK_THROWS_AS(hb.loss_factor(1e12), std::invalid_argument);
}

TEST_CASE("Thin foil analytical impedance references", "[stackup_dispersion]") {
    // Independent zero-thickness values at Er = 4 and h = 200 um.
    // Cohn: eta'/[4 K(k)/K'(k)], k=tanh(pi*w/(2*b)). For odd broadside
    // excitation the midplane is an electric wall, hence exactly twice
    // the symmetric stripline value when the pair gap is 2h.
    struct Reference { LineGeometry geometry; double width, ohm; };
    const Reference values[] = {
        {LineGeometry::Microstrip, 400, 50.8106330866},  // Hammerstad-Jensen, w/h = 2
        {LineGeometry::Stripline, 200, 50.2162253925},
        {LineGeometry::AsymmetricStripline, 200, 55.3349129548}, // Cohn half spaces 200/300
        {LineGeometry::CPWG, 200, 64.1151824488},       // Veyres-Fouad Hanna, g/h = 1/2
        {LineGeometry::CPW, 200, 79.5393620203},        // finite substrate sinh mapping
        {LineGeometry::Broadside, 200, 100.4324507851}
    };
    for (const auto& r : values) {
        CAPTURE(r.ohm);
        const bool broad = r.geometry == LineGeometry::Broadside;
        auto q = trace(r.geometry, broad);
        q.width_um = r.width;
        const ImpedanceSynthesizer solver(fixture(r.geometry, broad ? 0.01 : 1e-6));
        const auto result = solver.solve(q);
        CHECK(result.impedance_ohm == Approx(r.ohm).epsilon(broad ? 0.005 : 1e-6));
        CHECK_FALSE(result.equation.empty());
        CHECK(result.delay.source == "estimated");
    }
}

TEST_CASE("Finite thickness broadside odd mode matches the half-domain PEX field solve",
          "[stackup_dispersion]") {
    const ImpedanceSynthesizer solver(fixture(LineGeometry::Broadside));
    auto q = trace(LineGeometry::Broadside, true);
    for (double gap : {120, 240, 400}) {
        q.spacing_um = gap;
        PexLineCrossSection half;
        half.topology = PexLineTopology::Stripline;
        half.h1_um = gap / 2;
        half.h2_um = 200;
        half.er1 = half.er2 = 4;
        half.copper_thickness_um = 18;
        half.conductors = {{0, q.width_um}};
        const auto field = solve_pex_line_2d_mom(half, q.frequency_hz);
        REQUIRE(field.valid);
        const auto estimate = solver.solve(q);
        CHECK(estimate.impedance_ohm == Approx(2 * field.z0_ohm.at(0)).epsilon(0.005));
        CHECK_FALSE(estimate.pex);
        q.differential = false;
        CHECK(solver.solve(q).impedance_ohm > estimate.impedance_ohm / 2);
        q.differential = true;
    }
}

TEST_CASE("A frequency sweep follows the material on either outer face", "[stackup_dispersion]") {
    for (auto geometry : {LineGeometry::CPWG, LineGeometry::Microstrip}) {
        auto m = fixture(geometry);
        auto& r = m.regions.at("rigid");
        r.front = StackupPly{"cloth", PlyKind::SolderMask, 18};
        const ImpedanceSynthesizer front(m);
        r.back = r.front;
        r.front.reset();
        r.foils.front().reference_plane = true;
        r.foils.back().reference_plane = false;
        const ImpedanceSynthesizer back(m);
        auto q = trace(geometry);
        double previous = 0;
        for (double f : {1e6, 1e8, 1e9, 1e10, 1e11}) {
            q.frequency_hz = f;
            q.layer = "F.Cu";
            const auto upper = front.solve(q);
            q.layer = "B.Cu";
            const auto lower = back.solve(q);
            CHECK(upper.impedance_ohm == lower.impedance_ohm);
            CHECK(upper.delay.ps_per_mm == lower.delay.ps_per_mm);
            CHECK(upper.impedance_ohm > previous);
            previous = upper.impedance_ohm;
        }
    }
}

TEST_CASE("Single and differential width and gap synthesis recover the original trace", "[stackup_dispersion]") {
    for (auto geometry : {LineGeometry::Microstrip, LineGeometry::Stripline, LineGeometry::AsymmetricStripline,
                          LineGeometry::CPWG, LineGeometry::Broadside, LineGeometry::CPW}) {
        ImpedanceSynthesizer solver(fixture(geometry));
        for (bool differential : {false, true}) {
            CAPTURE(static_cast<int>(geometry), differential);
            auto q = trace(geometry, differential);
            q.etch_um = 7;
            const auto nominal = solver.solve(q);
            const auto target = nominal.impedance_ohm;
            auto solved = solver.synthesize(q, SynthesisAxis::Width, target, 90, 390);
            CHECK(solved.width_um == Approx(q.width_um).margin(1e-6));
            CHECK(solver.solve(solved).impedance_ohm == Approx(target).epsilon(1e-9));
            CHECK(solved.width_um == solver.synthesize(q, SynthesisAxis::Width, target, 90, 390).width_um);
            q.etch_um = 0;
            CHECK(solver.solve(q).impedance_ohm < target);
            q.etch_um = 7;
            if (differential) {
                const bool broad = geometry == LineGeometry::Broadside;
                solved = solver.synthesize(q, SynthesisAxis::Spacing, target, 100, broad ? 600 : 300);
                CHECK(solved.spacing_um == Approx(broad ? 400 : 150).margin(1e-5));
            }
            if (geometry == LineGeometry::CPW || geometry == LineGeometry::CPWG) {
                solved = solver.synthesize(q, SynthesisAxis::GroundGap, target, 65, 200);
                CHECK(solved.ground_gap_um == Approx(100).margin(1e-5));
            }
        }
    }
}

TEST_CASE("PEX and delay estimates use the chosen zone, pressed plies and coating", "[stackup_dispersion]") {
    auto m = fixture(LineGeometry::Microstrip);
    auto q = trace(LineGeometry::Microstrip, true);
    auto& rigid = m.regions.at("rigid");
    m.library.materials["film"] = {0, 0, 3.3, 0.03, 1e9};
    m.regions["flex"] = rigid;
    rigid.foils[0].below = {{"cloth", PlyKind::Prepreg, 50, 3, 2}, {"film", PlyKind::Core, 100}};
    const auto bare = ImpedanceSynthesizer(m).solve(q);
    REQUIRE(bare.pex);
    CHECK(bare.pex->h1_um == 200);
    CHECK(bare.pex->er1 == Approx(2 / (1 / 4.0 + 1 / 3.3)).margin(0.001));
    CHECK(bare.pex->conductors.size() == 2);
    CHECK(bare.pex->conductors[1].center_x_um == 350);
    CHECK(solve_pex_line_2d_mom(*bare.pex, q.frequency_hz).valid);
    rigid.front = StackupPly{"film", PlyKind::SolderMask, 20};
    const ImpedanceSynthesizer coated(m);
    const auto loaded = coated.solve(q);
    CHECK(loaded.impedance_ohm < bare.impedance_ohm);
    CHECK(loaded.delay.ps_per_mm > bare.delay.ps_per_mm);
    CHECK(loaded.dielectric_db_per_m > bare.dielectric_db_per_m);
    q.region = "flex";
    CHECK(coated.solve(q).impedance_ohm != loaded.impedance_ohm);
    auto sl = trace(LineGeometry::AsymmetricStripline);
    const auto buried = ImpedanceSynthesizer(fixture(sl.geometry)).solve(sl);
    REQUIRE(buried.pex);
    CHECK(buried.pex->h1_um == 300);
    CHECK(buried.pex->h2_um == 200);
    CHECK(buried.delay.ps_per_mm == Approx(6.67).margin(0.1));
    CHECK(buried.dielectric_db_per_m == Approx(20 / std::log(10.0) * std::numbers::pi * 1e9 * 2 * 0.015 / 299792458));
}

TEST_CASE("Sampled board stack feeds the native length and extraction models", "[stackup_dispersion]") {
    auto m = fixture(LineGeometry::Stripline);
    auto& r = m.regions.at("rigid");
    r.front = StackupPly{"cloth", PlyKind::SolderMask, 10};
    r.back = StackupPly{"cloth", PlyKind::Coverlay, 25};
    r.foils.front().below = {{"cloth", PlyKind::Prepreg, 50, 2, 2}, {"cloth", PlyKind::Core, 100}};
    auto board = read_kicad_pcb(m.to_kicad_pcb("rigid"));
    const auto before = StackupDelayModel::build(board);
    board.stackup = m.sample_stackup(board, "rigid", 1e10);
    const auto after = StackupDelayModel::build(board);
    REQUIRE_FALSE(after.used_fallback);
    REQUIRE(board.stackup.solder_masks.size() == 2);
    const auto sample = m.library.sample("cloth", 1e10);
    CHECK(board.stackup.solder_masks.back().epsilon_r.value() == sample.dk());
    CHECK(board.stackup.dielectrics.at(1).loss_tangent.value() == sample.df());
    CHECK(board.stackup.dielectrics_between("F.Cu", "In1.Cu").size() == 2);
    CHECK(after.track_ps_per_mm(1, 200) < before.track_ps_per_mm(1, 200));
    const auto q = trace(LineGeometry::Stripline);
    const auto band = ImpedanceSynthesizer(m).sensitivity(q, {});
    CHECK(band.min_ohm < band.nominal.impedance_ohm);
    CHECK(band.max_ohm > band.nominal.impedance_ohm);
    CHECK_THROWS_AS(m.sample_stackup({}, "rigid", 1e9), std::invalid_argument);
    r.foils.front().layer = "wrong";
    CHECK_THROWS_AS(m.sample_stackup(board, "rigid", 1e9), std::invalid_argument);
}

TEST_CASE("Manufacturing bands enclose every simultaneous process corner", "[stackup_dispersion]") {
    auto model = fixture(LineGeometry::Microstrip);
    auto& foil = model.regions.at("rigid").foils.front();
    foil.below.front().tolerance_um = 10;
    auto q = trace(LineGeometry::Microstrip);
    const ImpedanceSynthesizer solver(model);
    const auto band = solver.sensitivity(q, {12, 2, 0.1});
    CHECK(band.min_ohm < band.nominal.impedance_ohm);
    CHECK(band.max_ohm > band.nominal.impedance_ohm);
    CHECK(band.max_db_per_m > band.min_db_per_m);
    for (double w : {188, 212}) for (double t : {16, 20}) {
        for (double dk : {3.9, 4.1}) for (double h : {190, 210}) {
            foil.thickness_um = t;
            foil.below.front().pressed_um = h;
            model.library.materials.at("cloth").dk = dk;
            q.width_um = w;
            const auto point = ImpedanceSynthesizer(model).solve(q);
            const double loss = point.dielectric_db_per_m + point.conductor_db_per_m;
            CHECK(point.impedance_ohm >= band.min_ohm - 1e-9);
            CHECK(point.impedance_ohm <= band.max_ohm + 1e-9);
            CHECK(loss >= band.min_db_per_m - 1e-9);
            CHECK(loss <= band.max_db_per_m + 1e-9);
        }
    }
    CHECK_THROWS_AS(solver.sensitivity(q, {-1, 0, 0}), std::invalid_argument);
    CHECK_THROWS_AS(solver.sensitivity(q, {0, 19, 0}), std::invalid_argument);
    CHECK_THROWS_AS(solver.sensitivity(q, {0, 0, 4}), std::invalid_argument);
}

TEST_CASE("Unusable cross sections and unreachable targets fail explicitly", "[stackup_dispersion]") {
    auto m = fixture(LineGeometry::Microstrip);
    auto q = trace(LineGeometry::Microstrip);
    const ImpedanceSynthesizer solver(m);
    CHECK_THROWS_AS(solver.synthesize(q, SynthesisAxis::Spacing, 50, 100, 300), std::invalid_argument);
    CHECK_THROWS_AS(solver.synthesize(q, SynthesisAxis::GroundGap, 50, 100, 300), std::invalid_argument);
    CHECK_THROWS_AS(solver.synthesize(q, SynthesisAxis::Width, 500, 100, 300), std::invalid_argument);
    CHECK_THROWS_AS(solver.synthesize(q, SynthesisAxis::Width, 50, 300, 100), std::invalid_argument);
    const auto z = solver.solve(q).impedance_ohm;
    CHECK(solver.synthesize(q, SynthesisAxis::Width, z, 200, 300).width_um == 200);
    CHECK(solver.synthesize(q, SynthesisAxis::Width, z, 100, 200).width_um == 200);
    m.regions.at("rigid").foils.back().reference_plane = false;
    CHECK_THROWS_WITH(ImpedanceSynthesizer(m).solve(q), ContainsSubstring("reference plane"));
    q.geometry = LineGeometry::CPW;
    q.differential = true;
    q.spacing_um = 1;
    CHECK_THROWS_WITH(solver.solve(q), ContainsSubstring("pair gap"));
    q.geometry = LineGeometry::CPWG;
    q.ground_gap_um = 0;
    CHECK_THROWS_AS(solver.solve(q), std::invalid_argument);
    q = trace(LineGeometry::Microstrip);
    q.width_um = 1e6;
    CHECK_THROWS_AS(solver.solve(q), std::invalid_argument);
    q.etch_um = q.width_um;
    CHECK_THROWS_AS(solver.solve(q), std::invalid_argument);
    q = trace(LineGeometry::Stripline);
    CHECK_THROWS_AS(solver.solve(q), std::invalid_argument);
    CHECK_THROWS_AS(ImpedanceSynthesizer(fixture(LineGeometry::AsymmetricStripline)).solve(q),
                    std::invalid_argument);
    auto broad = fixture(LineGeometry::Broadside);
    q = trace(LineGeometry::Broadside, true);
    broad.regions.at("rigid").foils[2].thickness_um += 1;
    CHECK_THROWS_WITH(ImpedanceSynthesizer(broad).solve(q), ContainsSubstring("mirrored"));
    q.region = "missing";
    CHECK_THROWS_AS(solver.solve(q), std::invalid_argument);
}

TEST_CASE("Ordered stackup and material manifest conserve board thickness across both formats",
          "[stackup_dispersion]") {
    auto model = fixture(LineGeometry::Broadside);
    auto& r = model.regions.at("rigid");
    const std::string film = "film \"A\" \\ clear";
    model.library.materials[film] = {0, 0, 3.2, 0.02, 2e9};
    r.front = StackupPly{film, PlyKind::SolderMask, 12};
    r.back = StackupPly{film, PlyKind::Coverlay, 25};
    r.foils[1].top = FoilRoughness::cannonball(0.7);
    r.foils[1].bottom = {FoilFinish::HammerstadBekkadal, 0.4};
    r.foils[0].below = {{"cloth", PlyKind::Prepreg, 50, 3, 2}, {"cloth", PlyKind::Prepreg, 100}};
    r.board_um = 872;
    CHECK(r.thickness_um() == 872);
    model.regions["flex"] = fixture(LineGeometry::Microstrip).regions.at("rigid");
    const auto json = model.to_json();
    const auto board = model.to_kicad_pcb("rigid");
    CHECK(json.find('\r') == json.npos);
    CHECK(board.find('\r') == board.npos);
    CHECK(StackupModel::from_json(json).to_json() == json);
    const auto parsed = read_kicad_pcb(board);
    CHECK(parsed.stackup.copper_layers.size() == 4);
    CHECK(parsed.stackup.solder_masks.size() == 2);
    CHECK(parsed.stackup.dielectrics.size() == 4);
    CHECK(parsed.stackup.board_thickness_um.value() == Approx(872));
    const auto imported = StackupModel::from_kicad_pcb(board);
    CHECK(imported.to_json() == json);
    CHECK(imported.to_kicad_pcb("rigid") == board);
    const auto q = trace(LineGeometry::Broadside, true);
    CHECK(ImpedanceSynthesizer(imported).solve(q).impedance_ohm ==
          ImpedanceSynthesizer(model).solve(q).impedance_ohm);
    auto incomplete = board;
    incomplete.replace(incomplete.find("kr.stackup.json:"), 16, "other:");
    CHECK_THROWS_WITH(StackupModel::from_kicad_pcb(incomplete), ContainsSubstring("incomplete"));
    auto stale = board;
    const auto field = stale.find("(epsilon_r 4)");
    REQUIRE(field != stale.npos);
    stale.replace(field, 13, "(epsilon_r 5)");
    CHECK_THROWS_WITH(StackupModel::from_kicad_pcb(stale), ContainsSubstring("conflicts"));
    CHECK_THROWS_AS(StackupModel::from_json(json + "x"), std::invalid_argument);
    auto version = json;
    version.replace(version.find(":1,"), 3, ":2,");
    CHECK_THROWS_AS(StackupModel::from_json(version), std::invalid_argument);
    auto kind = json;
    kind.replace(kind.find("prepreg"), 7, "unknown");
    CHECK_THROWS_AS(StackupModel::from_json(kind), std::invalid_argument);
    r.board_um = 871;
    CHECK_THROWS_WITH(model.validate(), ContainsSubstring("thickness"));
}

TEST_CASE("Plain native stack imports retain scalar data without asserting broadband validity",
          "[stackup_dispersion]") {
    const auto board = R"((kicad_pcb (version 20260206)
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
        (setup (stackup
          (layer "F.Cu" (type "copper") (thickness 0.018))
          (layer "dielectric 1" (type "prepreg") (thickness 0.10) (material "glass")
             (epsilon_r 4.1) (loss_tangent 0.02) addsublayer (thickness 0.10)
             (material "glass") (epsilon_r 4.2) (loss_tangent 0.018))
          (layer "B.Cu" (type "copper") (thickness 0.018))))))";
    auto m = StackupModel::from_kicad_pcb(board);
    CHECK(m.library.materials.size() == 2);
    CHECK(m.library.materials.at("glass").dk == 4.1);
    CHECK(m.regions.at("board").thickness_um() == 236);
    auto q = trace(LineGeometry::Microstrip);
    q.region = "board";
    CHECK_THROWS_WITH(ImpedanceSynthesizer(m).solve(q), ContainsSubstring("reference plane"));
    m.regions.at("board").foils.back().reference_plane = true;
    CHECK_THROWS_WITH(ImpedanceSynthesizer(m).solve(q), ContainsSubstring("unverified"));
    for (auto& entry : m.library.materials) entry.second.reference_hz = 1e9;
    CHECK(ImpedanceSynthesizer(m).solve(q).impedance_ohm > 0);
    CHECK_THROWS_AS(StackupModel::from_kicad_pcb("(kicad_pcb)"), std::invalid_argument);
}

TEST_CASE("Stack editing rejects duplicates, gaps and invalid cured dimensions", "[stackup_dispersion]") {
    auto m = fixture(LineGeometry::Microstrip);
    auto& foils = m.regions.at("rigid").foils;
    auto& p = foils.front().below.front();
    SECTION("repeated copper") { foils.back().layer = foils.front().layer; }
    SECTION("zero thickness") { foils.front().thickness_um = 0; }
    SECTION("dielectric after last copper") { foils.back().below.push_back(p); }
    SECTION("invalid ply count") { p.count = 0; }
    SECTION("coating in substrate") { p.kind = PlyKind::Coverlay; }
    SECTION("press tolerance") { p.tolerance_um = p.pressed_um; }
    SECTION("unknown material") { p.material = "missing"; }
    SECTION("missing region") { m.regions.clear(); }
    SECTION("illegal name") { foils[0].layer = "line\nbreak"; }
    CHECK_THROWS_AS(m.to_json(), std::invalid_argument);
}
}  // namespace
