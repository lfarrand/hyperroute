// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/guard_tia_seebeck_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/spice_sim.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <future>
#include <limits>
#include <sstream>

namespace {
using namespace kr;
using Catch::Approx;

// A radial sample of the fixture thermal profile. The heat source is at
// (0,0). The coupon assumes 10 K mm/W spreading and 25 C at infinity.
double regulator(double x_mm, double y_mm) {
    return 25 + 1.5 * 10 / std::hypot(x_mm, y_mm);
}

GuardTiaInput coupon() {
    const auto pcb = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/tests/fixtures/ada4530-guard.kicad_pcb");
    GuardTiaInput in;
    auto &g = in.layout;
    g.region = {4000, 5000, 16000, 15000};
    const auto &fp = pcb.footprints.at(0);
    const auto pads = pcb.root.items.at(fp.top_level_index).find_all("pad");
    REQUIRE(fp.value == "ADA4530-1");
    REQUIRE(fp.pads.size() == 11);
    g.summing_net = fp.pads[0].net_name;
    g.summing_node = {fp.pads[0].copper_shape_world().bbox()};
    g.feedback_input = fp.pads[1].copper_shape_world().bbox();
    REQUIRE(fp.pads[0].net_name == fp.pads[1].net_name);
    g.output_pad = fp.pads[2].copper_shape_world().bbox();
    g.output_net = fp.pads[2].net_name;
    for (std::size_t face = 0; face < 2; ++face) {
        g.faces[face].legend_ink.emplace(); // no visible ink on the coupon
        for (std::size_t i = 0; i < 4; ++i) {
            const auto k = 3 + face * 4 + i;
            const auto &pad = fp.pads[k];
            REQUIRE(pad.on_layer(face ? "B.Cu" : "F.Cu"));
            REQUIRE(pads.at(k)->find("layers")->atom_at(2) == (face ? "B.Mask" : "F.Mask"));
            const auto b = pad.copper_shape_world().bbox();
            g.faces[face].bars[i] = {b, b, pad.net_name};
        }
    }
    for (const auto &v : pcb.vias)
        g.stitches.push_back({v.position_um, v.net_name, v.via_type == "through"});
    for (const auto &layer : pcb.layers)
        if (layer.is_copper) ++g.copper_layers;
    REQUIRE(g.copper_layers == 4);
    REQUIRE(pcb.segments.empty());
    REQUIRE(pcb.zones.empty());
    g.inner_voids.assign(2, {8000, 8500, 12000, 11500});
    // Screening assumptions for this coupon. No device limits are implicit.
    in.drive = {GuardSource::buffer, "GUARD", "synthetic coupon limit", 1e-4, 1000, 8, 20};
    in.tia = {1e6, 2e6, 1e9, 0.03, 1, 8, 1, 2000};
    in.pitch_um = 150;
    in.film = {85, 1e13};
    in.output_minus_input_v = 5;
    in.bulk_ohm = 1e17;
    in.leakage_limit_fa = 1;
    in.offset_limit_uv = 0.5;
    // Fig. 3 at 300 K, xNi=0.40 (41.2 wt% Ni), rounded to the nearest uV/K.
    in.metals["Alloy 42"] = {-32, "https://arxiv.org/html/2410.09545v2#S3.F3"};
    in.metals["Cu"] = {1.94, "https://pmc.ncbi.nlm.nih.gov/articles/PMC10623571/"};
    in.legs[0] = {{"Cu", "Alloy 42", regulator(5, 1)}, {"Alloy 42", "Cu", 25}};
    in.legs[1] = {{"Cu", "Alloy 42", regulator(5, -1)}, {"Alloy 42", "Cu", 25}};
    return in;
}

void narrow(GuardCoupon &g) {
    for (auto &face : g.faces) {
        auto &left = face.bars[2];
        left.mask_opening.x1 = left.copper.x1 = 8800;
    }
}

void rejects(const GuardTiaInput &in, const std::string &fault) {
    const auto r = audit_guard_tia_seebeck(in);
    CHECK_FALSE(r.approved());
    CHECK(std::ranges::find(r.faults, fault) != r.faults.end());
}

TEST_CASE("ADA4530-1 guard intercepts film current but leaves bulk leakage", "[1037]") {
    auto in = coupon();
    auto r = audit_guard_tia_seebeck(in);
    CAPTURE(r.faults);
    REQUIRE(r.approved());
    const auto &l = *r.leakage;
    CHECK(l.bulk_fa == Approx(0.05));
    CHECK(l.guarded_surface_fa > 0);
    CHECK(l.bare_fa > 100 * l.guarded_fa);
    CHECK(l.guarded_fa > l.bulk_fa);
    in.drive.source = GuardSource::input_reference;
    in.drive.offset_v = 0;
    r = audit_guard_tia_seebeck(in);
    REQUIRE(r.approved());
    CHECK(r.leakage->guarded_fa == Approx(0.05).margin(1e-5));
    in.bulk_ohm = 1e15;
    rejects(in, "leakage over budget");
    in.film.sheet_ohm.reset();
    rejects(in, "leakage unassessed");
    in.bulk_ohm = 0;
    rejects(in, "leakage unassessed");
}

TEST_CASE("ADA4530-1 rejects wrong guards and artwork bridges on either face", "[1037]") {
    const auto original = coupon();
    auto in = original;
    in.drive.source = GuardSource::tia_output;
    rejects(in, "output-driven guard");
    in = original;
    in.drive.net = "OUT";
    rejects(in, "output-driven guard");
    in = original;
    in.drive.qualification.clear();
    rejects(in, "unqualified guard source");
    in = original;
    in.drive.offset_v.reset();
    rejects(in, "unqualified guard source");
    for (int i : {0, 1}) {
        in = original;
        in.layout.faces[i].bars[0].net = "OUT";
        rejects(in, "output-driven guard");
        in = original;
        in.layout.faces[i].bars[2].mask_opening.y1 -= 0.01;
        rejects(in, "solder-mask bridge");
        in = original;
        in.layout.faces[i].legend_ink->push_back({12400, 7800, 12401, 9000});
        rejects(in, "legend bridge or unknown opening");
        in = original;
        in.layout.faces[i].bars[3].copper.y0 += 1;
        rejects(in, "open guard or exposed input");
        in = original;
        in.layout.inner_voids[i].x1 = 10999;
        rejects(in, "inner copper cutout incomplete");
    }
    in = original;
    in.layout.feedback_input.x1 = 12100;
    rejects(in, "guard touches input");
    in = original;
    in.layout.summing_node.push_back({2000, 9000, 3000, 10100});
    rejects(in, "open guard or exposed input");
    in = original;
    in.layout.stitches[0].net = "OUT";
    rejects(in, "output-driven guard");
    in = original;
    in.layout.stitches[0].through = false;
    rejects(in, "missing guard stitch");
    in = original;
    in.layout.summing_node.clear();
    rejects(in, "missing input or output geometry");
    in.layout.summing_node.push_back({});
    rejects(in, "invalid summing node");
}

bool live_spice() {
#ifdef _WIN32
    std::size_t n = 0;
    return getenv_s(&n, nullptr, 0, "KR_TEST_NGSPICE") == 0 && n > 1;
#else
    return std::getenv("KR_TEST_NGSPICE") != nullptr;
#endif
}

TEST_CASE("ADA4530-1 gap changes loaded TIA phase margin and guard drive", "[1037]") {
    auto in = coupon();
    for (int step = 0; step < 3; ++step) {
        if (step == 1) narrow(in.layout);
        if (step == 2) in.tia.feedback_pf = 0.15;
        const auto r = audit_guard_tia_seebeck(in);
        CAPTURE(step, r.faults);
        REQUIRE(r.stability);
        const auto &s = *r.stability;
        CHECK(s.gap_um == (step ? 200 : 1000));
        CHECK(s.guard_pf == (step ? 10 : 2));
        CHECK(s.input_pf == 10 + s.guard_pf);
        CHECK(s.drive_pf == 8 + s.guard_pf);
        CHECK(s.spice_deg == Approx(s.analytic_deg).margin(0.005));
        CHECK((s.analytic_deg < 45) == (step == 1));
        CHECK(r.approved() == (step != 1));
        if (step == 1) rejects(in, "phase margin below 45 deg");
        if (live_spice()) {
            SpiceOptions opts;
            opts.engine = "ngspice";
            const auto ac = simulate_spice(s.deck, opts);
            REQUIRE(ac.passed);
            const double measured = ac.probes.at(0).metrics.at("phase_margin");
            CHECK(measured == Approx(s.analytic_deg).margin(0.005));
            CHECK((measured < 45) == (step == 1));
        }
    }
    in.drive.qualified_limit_pf = 17;
    rejects(in, "guard load exceeds qualification");
    in.drive.qualified_limit_pf = 18;
    REQUIRE(audit_guard_tia_seebeck(in).approved());
    in.drive.load_pf = 0;
    rejects(in, "TIA or guard drive unassessed");
}

TEST_CASE("Signed junctions on both legs cancel only on a common isotherm", "[1037]") {
    auto in = coupon();
    // Midpoint 5 mm from the 1.5 W source. Rotate a radial 2 mm pair by 90 degrees.
    in.legs[0][0].local_c = regulator(4, 0);
    in.legs[1][0].local_c = regulator(6, 0);
    auto r = audit_guard_tia_seebeck(in);
    REQUIRE(r.emf);
    CHECK_FALSE(r.approved());
    const double expected = (-32 - 1.94) * 1.5 * 10 * (1. / 4 - 1. / 6);
    CHECK(r.emf->offset_uv == Approx(expected));
    std::swap(in.legs[0], in.legs[1]);
    CHECK(audit_guard_tia_seebeck(in).emf.value().offset_uv == Approx(-expected));
    in.legs[0][0].local_c = regulator(5, 1);
    in.legs[1][0].local_c = regulator(5, -1);
    r = audit_guard_tia_seebeck(in);
    REQUIRE(r.approved());
    CHECK(std::abs(r.emf->offset_uv) < 0.5);
    in.legs[1][1].local_c = 26;
    CHECK(audit_guard_tia_seebeck(in).emf.value().offset_uv == Approx(-33.94));
}

TEST_CASE("Missing electrical and material data withhold approval", "[1037]") {
    const auto original = coupon();
    for (auto field : {&TiaModel::diode_pf, &TiaModel::amplifier_pf, &TiaModel::feedback_pf, &TiaModel::stray_pf}) {
        auto in = original;
        (in.tia.*field).reset();
        rejects(in, "TIA or guard drive unassessed");
    }
    auto in = original;
    in.output_minus_input_v.reset();
    rejects(in, "leakage unassessed");
    in = original;
    in.tia.guard_pf_um = 0;
    rejects(in, "TIA or guard drive unassessed");
    in = original;
    in.tia.gain_bandwidth_hz = 0.001;
    rejects(in, "TIA or guard drive unassessed");
    in = original;
    in.metals.at("Alloy 42").uv_per_k = std::numeric_limits<double>::quiet_NaN();
    rejects(in, "thermal EMF unassessed");
    in = original;
    in.metals.at("Alloy 42").uv_per_k.reset();
    rejects(in, "thermal EMF unassessed");
    in = original;
    in.metals["Cu"].measurement.clear();
    rejects(in, "thermal EMF unassessed");
    in = original;
    in.legs[0][1].local_c.reset();
    rejects(in, "thermal EMF unassessed");
    in = original;
    in.legs[0].pop_back();
    rejects(in, "thermal EMF unassessed");
}

std::string bytes(const GuardTiaInput &in) {
    auto r = audit_guard_tia_seebeck(in);
    const auto &l = r.leakage.value();
    const auto &s = r.stability.value();
    const auto &e = r.emf.value();
    std::ostringstream out;
    out << std::hexfloat << r.approved() << '\n' << l.bare_surface_fa << ' ' << l.guarded_surface_fa
        << ' ' << l.bulk_fa << ' ' << l.bare_fa << ' ' << l.guarded_fa << '\n'
        << s.gap_um << ' ' << s.guard_pf << ' ' << s.input_pf << ' ' << s.drive_pf << ' ' << s.limit_pf
        << ' ' << s.analytic_deg << ' ' << s.spice_deg << '\n' << s.deck
        << e.leg_uv[0] << ' ' << e.leg_uv[1] << ' ' << e.offset_uv << '\n';
    for (const auto &fault : r.faults) out << fault << '\n';
    return out.str();
}

TEST_CASE("Guard budgets replay byte for byte on one and four threads", "[1037]") {
    auto in = coupon();
    narrow(in.layout);
    const auto single = bytes(in);
    for (int run = 0; run < 3; ++run) {
        CHECK(bytes(in) == single);
        std::array<std::future<std::string>, 4> jobs;
        for (auto &job : jobs) job = std::async(std::launch::async, bytes, in);
        for (auto &job : jobs) CHECK(job.get() == single);
    }
}
} // namespace
