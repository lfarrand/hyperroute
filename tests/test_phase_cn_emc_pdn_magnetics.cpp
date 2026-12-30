// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/connector_esd_corridor.hpp"
#include "kr/inductor_stray_nearfield.hpp"
#include "kr/capacitor_eol_aging.hpp"
#include "kr/feedthrough_esl_audit.hpp"
#include "kr/ssc_cdr_replay.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace {
using namespace kr;
using Catch::Approx;
constexpr double missing = std::numeric_limits<double>::quiet_NaN();
constexpr double pi = std::numbers::pi;

TEST_CASE("795 delivered contact charge and tab slew use independent stress limits", "[cn][795]") {
    ShellConnection s{};
    CHECK_FALSE(audit_shell(s, 8).assessed);
    s.traced = true;
    CHECK(audit_shell(s, 8).bond == ShellBond::Floating);
    CHECK_FALSE(audit_shell(s, 8).findings.empty());
    s.bleed_ohm = 1e6;
    CHECK_FALSE(audit_shell(s, 8).assessed);
    s.capacitance_f = 4.7e-9;
    CHECK_FALSE(audit_shell(s, 8).assessed);
    for (int kv : {4, 8}) {
        s.rating_v = 50;
        const auto r = audit_shell(s, kv);
        REQUIRE(r.assessed);
        CHECK(r.bond == ShellBond::HybridRC);
        CHECK(r.bleed_s == Approx(.0047));
        CHECK(std::round(r.residual_v) == (kv == 4 ? 124 : 249));
        REQUIRE(r.findings.size() == 1);
        CHECK(r.findings[0] == "emc.shell_rc_cap_overvoltage");
        s.rating_v = 1000;
        CHECK(audit_shell(s, kv).findings.empty());
        CHECK(audit_shell(s, kv).assessed);
    }
    s.rating_v = missing;
    CHECK_FALSE(audit_shell(s, 8).assessed);
    s.direct = true;
    CHECK_FALSE(audit_shell(s, 8).assessed);
    s.tab_h = .8e-9;
    s.via_h = .2e-9;
    s.tabs = s.stitching_vias = 1;
    const auto one = audit_shell(s, 8);
    REQUIRE(one.assessed);
    CHECK(one.injected_a == Approx(30));
    CHECK(one.spike_v == Approx(37.5));
    CHECK(one.bond == ShellBond::DirectGround);
    CHECK_FALSE(one.findings.empty());
    s.tabs = s.stitching_vias = 4;
    CHECK(audit_shell(s, 8).spike_v == Approx(9.375));
    CHECK(audit_shell(s, 8).findings.empty());
    s.stitching_vias = 1;
    CHECK(audit_shell(s, 8).spike_v == Approx(15));
    CHECK_FALSE(audit_shell(s, 6).assessed);
}

TEST_CASE("795 distributed sheet preserves charge around voids and partitions returns", "[cn][795]") {
    EsdSheet b{31, 21, std::vector<unsigned char>(31 * 21, 1), {{30, 10}}, {{{12, 7}, {18, 13}, 5}}};
    const EsdCell src{0, 10};
    const auto opposite = esd_partition(b, src, 30);
    REQUIRE(opposite);
    CHECK(opposite->relative_error < .01);
    CHECK(opposite->exit_a.at(0) == Approx(30).margin(.001));
    CHECK(opposite->crossings.size() == 1);
    CHECK(std::round(opposite->courtyard_inflow_a.at(0)) == 11);
    CHECK(opposite->crossing_code == "emc.esd_return_crosses_sensitive_ic");
    b.exits = {{0, 5}};
    const auto same = esd_partition(b, src, 30);
    REQUIRE(same);
    CHECK(same->crossings.empty());
    CHECK(same->courtyard_inflow_a.at(0) * 3 <= opposite->courtyard_inflow_a.at(0));
    b.exits = {{30, 0}, {30, 20}};
    b.copper[15 + 10 * 31] = 0;
    const auto split = esd_partition(b, src, 30);
    REQUIRE(split);
    CHECK(split->relative_error < .01);
    CHECK(split->exit_a.at(0) == Approx(15).margin(.001));
    CHECK(split->exit_a.at(1) == Approx(15).margin(.001));
    for (int y = 0; y < 21; ++y)
        b.copper[15 + y * 31] = 0;
    CHECK_FALSE(esd_partition(b, src, 30));
    b.exits = {src};
    CHECK_FALSE(esd_partition(b, src, 30));
    b.sensitive[0].first.x = -1;
    CHECK_FALSE(esd_partition(b, src, 30));
    b.copper.clear();
    CHECK_FALSE(esd_partition(b, src, 30));
}

TEST_CASE("798 signed loop and Note 36 ten-construction fixture", "[cn][798]") {
    CHECK(*magnetic_pickup_v(1e-9, 1e6) == Approx(-.001));
    CHECK(*magnetic_pickup_v(-1e-9, 1e6) == Approx(.001));
    CHECK_FALSE(magnetic_pickup_v(missing, 1e6));
    using enum InductorConstruction;
    const InductorConstruction order[] = {UnshieldedDrum, SemiShieldedDrum, PcbSpiral,    ThinFilm,
                                          SpacerGapPot,   MoldedPowder,     ShieldedDrum, Multilayer,
                                          SmdToroid,      CenterPostPot};
    const double expected_mv[] = {7.5, 3.8, 1.8, 1., .85, .83, .67, .44, .094, .036};
    double last = 8;
    for (std::size_t i = 0; i < std::size(order); ++i) {
        auto m = reference_mutual_h(order[i]);
        REQUIRE(m);
        const double mv = -1000 * *magnetic_pickup_v(*m, 1.85e6);
        CHECK(mv < last);
        CHECK(mv == Approx(expected_mv[i]).margin(i < 4 ? .05 : .005));
        last = mv;
    }
    CHECK_FALSE(reference_mutual_h(static_cast<InductorConstruction>(20)));
    const auto spiral = audit_spiral(true, 4.7e-6, .329e-6);
    REQUIRE(spiral);
    CHECK(spiral->loss_fraction == Approx(.93));
    CHECK(spiral->finding == "rf_power.spiral_plane_inductance_collapse");
    CHECK(audit_spiral(false, 4.7e-6, 4.7e-6)->finding.empty());
    CHECK_FALSE(audit_spiral(std::nullopt, 4.7e-6, 4.7e-6));
}

TEST_CASE("798 only qualified impedance at the applied current establishes bead performance", "[cn][798]") {
    const double c = 1 / (2 * pi * 1e6);
    std::vector<BeadPoint> table = {
        {100e6, 0, {100, 0}}, {100e6, .25, {14, 0}}, {1e6, 0, {1, 2}}, {1e6, .25, {std::sqrt(.1), 1}}};
    const auto r = audit_bead(table, .25, 1, c, 0);
    REQUIRE(r.assessed);
    CHECK(r.worst_loss_fraction == Approx(.86));
    CHECK(r.peak_db == Approx(10));
    CHECK(r.peak_hz == 1e6);
    CHECK(r.peaking);
    CHECK_FALSE(audit_bead(table, .2, 1, c, 0).needs_bias_curve);
    CHECK_FALSE(audit_bead(table, .2, 1, c, 0).assessed);
    CHECK(audit_bead(table, .21, 1, c, 0).needs_bias_curve);
    CHECK_FALSE(audit_bead(table, .25, 0, c, 0).assessed);
    CHECK_FALSE(audit_bead({}, .25, 1, c, 0).assessed);
    table.push_back(table.back());
    CHECK_FALSE(audit_bead(table, .25, 1, c, 0).assessed);
    table[0].hz = missing;
    CHECK_FALSE(audit_bead(table, .25, 1, c, 0).assessed);
}

TEST_CASE("798 registered scan rotates into board coordinates and averages the aperture", "[cn][798]") {
    EmFieldBundle b;
    b.board_sha256 = "revision-a";
    b.coordinate_handedness = EmFieldBundle::kTransform;
    b.frequency_hz = 1e6;
    auto& plane = b.planes.emplace_back();
    plane.id = "top";
    plane.z_elevation_mm = 2;
    plane.pitch_mm = 1;
    plane.width = plane.height = 5;
    auto& grid = plane.grids.emplace_back();
    grid.key = {"pose", "run", 1e6};
    grid.magnitudes.assign(25, 1);
    grid.magnitudes[12] = 11;
    ProbeRegistration p{"revision-a", "Z", 2, 2.2, 9000, 1e6, .1, {2, 0}, 90, true, false};
    auto scan = [&](std::string_view rows = "0,0,0.01\r\n2,0,3.25\n4,0,1\n") {
        return compare_nearfield(rows, p, b, "top", grid.key);
    };
    CHECK_FALSE(compare_nearfield("0,0,1", p, b, "absent", grid.key));
    CHECK_FALSE(compare_nearfield("0,0,1", p, b, "top", {"pose", "other", 1e6}));
    auto r = scan();
    REQUIRE(r);
    CHECK(r->absolute);
    CHECK_FALSE(r->samples.at(0).residual);
    CHECK(r->samples.at(1).simulated == Approx(3));
    CHECK(*r->samples.at(1).residual == Approx(.25));
    CHECK(norm(r->measured_peak_mm - Vec2{2, 2}) < 1e-10);
    CHECK(norm(r->measured_peak_mm - r->simulated_peak_mm) <= plane.pitch_mm);
    p.aperture_mm = .3;
    CHECK(scan()->samples.at(1).simulated == 11);
    p.magnitude_only = true;
    CHECK_FALSE(scan()->absolute);
    p.magnitude_only = false;
    p.calibrated = false;
    CHECK_FALSE(scan()->absolute);
    CHECK_FALSE(scan()->samples.at(1).residual);
    p.height_mm = 3;
    CHECK_FALSE(scan());
    p.height_mm = 2;
    p.revision = "revision-b";
    CHECK_FALSE(scan());
    p.revision = b.board_sha256;
    for (auto bad : {"", "0,0,.01", "1,2", "1,2,a", "1,2,nan", "9,9,2", "1,2,3,4"})
        CHECK_FALSE(scan(bad));
    grid.magnitudes[12] = -1;
    CHECK_FALSE(scan());
    const auto key = grid.key;
    plane.grids.push_back(grid);
    CHECK_FALSE(compare_nearfield("0,0,1", p, b, "top", key));
    b.planes.push_back(plane);
    CHECK_FALSE(compare_nearfield("0,0,1", p, b, "top", key));
}

TEST_CASE("799 EEU-FC1E221 thermal and seal limits cannot be silently relaxed", "[cn][799]") {
    SealModel m{2000, 105, 65, 0, .125, 40, RippleHeating::HalvePer5C, 15, {}};
    CHECK(seal_life(m)->years == Approx(3.65).margin(.005));
    CHECK_FALSE(seal_life(m)->outside_validity);
    m.ambient_c = 45;
    CHECK(seal_life(m)->years == Approx(14.61).margin(.005));
    CHECK(seal_life(m)->outside_validity);
    m.ripple_rms_a = 1;
    CHECK(seal_life(m)->rise_c == 5);
    CHECK(seal_life(m)->years == Approx(7.31).margin(.005));
    m.heating = RippleHeating::HalvePer10C;
    CHECK(seal_life(m)->years == Approx(10.33).margin(.005));
    m.ambient_c = 40;
    m.ripple_rms_a = 0;
    CHECK(seal_life(m)->limited);
    CHECK(seal_life(m)->years == 15);
    m.ambient_c = 25;
    CHECK(seal_life(m)->ambient_clamped);
    m.seal_years = 13;
    CHECK(seal_life(m)->years == 13);
    m.seal_years = 20;
    CHECK_FALSE(seal_life(m));
    m.manufacturer_qualification = "qualification-20";
    CHECK(seal_life(m)->years == 20);
    m.heating = RippleHeating::Unknown;
    CHECK_FALSE(seal_life(m));
}

TEST_CASE("799 C0805C106K8PACTU referee time and three-corner buck replay", "[cn][799]") {
    const CeramicCurve x5r{.624, 1, 5, 1};
    CHECK(*aged_mlcc_f(10e-6, x5r, 48) * 1e6 == Approx(6.24));
    CHECK(*aged_mlcc_f(10e-6, x5r, 8760) * 1e6 == Approx(5.53).margin(.005));
    CHECK(*aged_mlcc_f(10e-6, x5r, 87600) * 1e6 == Approx(5.22).margin(.005));
    CHECK(*aged_mlcc_f(10e-6, {.624, .9, 5, 1}, 48) * 1e6 == Approx(5.616));
    CHECK_FALSE(aged_mlcc_f(10e-6, x5r, 0));
    CHECK_FALSE(aged_mlcc_f(10e-6, {.624, 1, 100, 1}, 87600));
    // Note 68 publishes the compensator but not the current-sense gain,
    // slope compensation or step phase. These are fixed fixture assumptions.
    // Use a +1.3% effective L for the precision fixture and check 10 uH below.
    const double zero = 79800 * 479e-12;
    AgingBuck b{12,
                5,
                500e3,
                10.13e-6,
                .075,
                1,
                1,
                1e-6,
                1.13e6,
                zero,
                zero * 322 / 801,
                35e3,
                .04,
                {220e-6, .117, 10e-9},
                {10e-6, .00212, .4e-9},
                x5r,
                .025,
                .15,
                .05,
                {500e3, 1e6}};
    const std::string_view args[] = {"--aging-years", "10"};
    const auto r = rail_aging(b, args);
    REQUIRE(r);
    CHECK(r->small_signal_warning);
    const double ripple_mv[] = {14.3, 23., 27.1}, dip_mv[] = {99, 114, 182};
    for (int i = 0; i < 3; i++) {
        const auto& c = r->corners[i];
        CHECK(c.ripple_v * 1000 == Approx(ripple_mv[i]).margin(.05));
        CHECK(c.droop_v * 1000 == Approx(dip_mv[i]).margin(.5));
        CHECK(c.ripple_breach == (i == 2));
        CHECK(c.droop_breach == (i == 2));
        CHECK(c.impedance_ohm.size() == 2);
    }
    CHECK_FALSE(r->corners[0].impedance_breach);
    CHECK(r->corners[2].impedance_breach);
    CHECK(r->corners[2].can.farads == Approx(176e-6));
    CHECK(r->corners[2].can.esr_ohm == Approx(.234));
    b.inductor_h = 10e-6;
    const auto nominal_l = rail_aging(b, 10);
    REQUIRE(nominal_l);
    for (int i = 0; i < 3; i++) {
        CHECK(nominal_l->corners[i].ripple_v * 1000 == Approx(ripple_mv[i]).epsilon(.015));
        CHECK(nominal_l->corners[i].droop_v * 1000 == Approx(dip_mv[i]).margin(1));
    }
    const std::string_view bad[] = {"--aging-years", "1x"};
    CHECK_FALSE(rail_aging(b, bad));
    CHECK_FALSE(rail_aging(b, std::span(args, 1)));
    b.input_v = 4;
    CHECK_FALSE(rail_aging(b, 10));
    b.check_hz[0] = 0;
    CHECK_FALSE(rail_aging(b, 10));
    b.curve.bias_fraction = missing;
    CHECK_FALSE(rail_aging(b, 10));
}

TEST_CASE("799 pulse hold-up uses charge, inductance and rated current", "[cn][799]") {
    using enum StorageKind;
    for (const auto kind : {Mlcc, Polymer, Electrolytic, Supercap, Lic}) {
        PulseStorage s{kind, {1e-3, .01, 1e-9}, 2, 2, 3.5};
        const auto fast = pulse_holdup(s, 3, 1, 1e-8, 1e-6);
        REQUIRE(fast);
        CHECK(fast->drop_v == Approx(.110005));
        CHECK(fast->sufficient);
        CHECK_FALSE(pulse_holdup(s, 3, 1, 1e-6, .01)->sufficient);
        CHECK_FALSE(pulse_holdup(s, 3, 2.1, 1e-6, 2e-6)->sufficient);
        CHECK_FALSE(pulse_holdup(s, 3, 1, 1e-6, 1e-7));
    }
}

// Native board text. All supply and return geometry is read in KiCad mm.
KiCadPcb mounted_part() {
    return read_kicad_pcb(R"pcb((kicad_pcb (version 20240108) (generator "test")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 1 "IN") (net 2 "OUT") (net 3 "GND")
        (footprint "NFM" (layer "F.Cu") (at 10 10)
          (property "Reference" "C1" (at 0 0) (layer "F.SilkS"))
          (pad "1" smd rect (at -1 0) (size .5 .5) (layers "F.Cu") (net 1 "IN"))
          (pad "2" smd rect (at 0 -1) (size .5 .5) (layers "F.Cu") (net 3 "GND"))
          (pad "3" smd rect (at 1 0) (size .5 .5) (layers "F.Cu") (net 2 "OUT"))
          (pad "2" smd rect (at 0 1) (size .5 .5) (layers "F.Cu") (net 3 "GND")))
        (segment (start 8 10) (end 9 10) (width .2) (layer "F.Cu") (net 1))
        (segment (start 11 10) (end 12 10) (width .2) (layer "F.Cu") (net 2))
        (via (at 10 9) (size .3) (drill .15) (layers "F.Cu" "B.Cu") (net 3))
        (via (at 10 11) (size .3) (drill .15) (layers "F.Cu" "B.Cu") (net 3))
    ))pcb");
}
// Effective 100 MHz lumped values (the published 300 MHz model is multibranch).
constexpr FeedthroughPart model{41e-12, .002, 21.4e-12, .0095, 1e-6, 2, .009, 298e-12, .01};
FeedthroughStack stack() {
    return {"B.Cu", 100e-12, 500e-12, 0};
}

TEST_CASE("800 native cut trace, paired vias, shared return and independent nodal loss", "[cn][800]") {
    auto pcb = mounted_part();
    auto s = stack();
    const auto r = audit_feedthrough(pcb, "C1", "GND", model, s, 1);
    REQUIRE(r.assessed);
    REQUIRE(r.sweep.size() == 100);
    CHECK(r.findings.empty());
    CHECK(r.drop_v == Approx(.004));
    CHECK(r.side_h == Approx(50e-12));
    CHECK(r.sweep[9].loss_db == Approx(55.).margin(.1));
    CHECK(r.sweep[9].baseline_db == Approx(40.).margin(.1));
    for (auto point : r.sweep) {
        using Z = std::complex<double>;
        const double w = 2 * pi * point.hz;
        const Z arm(model.arm_ohm, w * model.arm_h);
        const Z shunt(model.esr_ohm, w * (model.ground_h + 50e-12) - 1 / (w * model.capacitance_f));
        const Z load = arm + 50.;
        const Z parallel = load * shunt / (load + shunt);
        const Z output = parallel / (load + parallel) * 50. / load;
        CHECK(point.loss_db == Approx(-20 * std::log10(std::abs(2. * output))).margin(.001));
    }
    s.shared_h = 100e-12;
    const auto shared = audit_feedthrough(pcb, "C1", "GND", model, s, 3);
    REQUIRE(shared.assessed);
    CHECK(shared.sweep[9].shared_penalty_db > 5);
    CHECK(shared.sweep[9].loss_db + shared.sweep[9].shared_penalty_db == Approx(r.sweep[9].loss_db));
    CHECK(shared.drop_v == Approx(.012));
    REQUIRE(shared.findings.size() == 2);
    CHECK(shared.findings[0] == "pdn.three_term_dc_current_exceeded");
    CHECK(shared.findings[1] == "pdn.three_term_ir_drop_exceeded");
    for (int i = 0; i < 2; i++) {
        auto via = pcb.vias[i];
        pcb.vias[i].position_um.x -= 180;
        via.position_um.x += 180;
        pcb.vias.push_back(via);
    }
    const auto four = audit_feedthrough(pcb, "C1", "GND", model, stack(), 1);
    REQUIRE(four.assessed);
    CHECK(four.stubs_mm[1].size() == 2);
    CHECK(four.sweep[9].loss_db == Approx(58.7).margin(.1));
}

TEST_CASE("800 uncut copper, dogleg stub, missing stack and floating vias", "[cn][800]") {
    auto pcb = mounted_part();
    auto& fp = pcb.footprints.front();
    auto disconnected = pcb;
    disconnected.segments.pop_back();
    CHECK_FALSE(audit_feedthrough(disconnected, "C1", "GND", model, stack(), 1).assessed);
    KiCadArc output_arc;
    output_arc.net_name = "OUT";
    output_arc.layer = "F.Cu";
    output_arc.width_um = 200;
    output_arc.start_um = {11000, 10000};
    output_arc.mid_um = {11500, 10300};
    output_arc.end_um = {12000, 10000};
    disconnected.arcs.push_back(output_arc);
    CHECK(audit_feedthrough(disconnected, "C1", "GND", model, stack(), 1).assessed);
    disconnected.arcs.clear();
    disconnected.footprints.front().pads[2].net_name = "IN";
    CHECK_FALSE(audit_feedthrough(disconnected, "C1", "GND", model, stack(), 1).assessed);
    auto unrelated = pcb.vias.front();
    unrelated.net_name = "OTHER";
    pcb.vias.push_back(unrelated);
    fp.pads[2].net_name = "IN";
    pcb.segments[1].net_name = "IN";
    auto audit = [&]() { return audit_feedthrough(pcb, "C1", "GND", model, stack(), 1); };
    CHECK(audit().wiring == FeedthroughWiring::ThroughCut);
    KiCadZone zone;
    zone.layers = {"F.Cu"};
    zone.net_name = "IN";
    pcb.zones.push_back(zone);
    CHECK_FALSE(audit().assessed);
    auto& fill = pcb.zones.back().filled_polygons.emplace_back();
    fill.layer = "F.Cu";
    fill.pts_um = {{8000, 9000}, {12000, 9000}, {12000, 11000}, {8000, 11000}};
    const auto plane = audit();
    REQUIRE(plane.assessed);
    CHECK(plane.wiring == FeedthroughWiring::NonThroughShunt);
    pcb.zones.clear();
    KiCadArc arc;
    arc.layer = "F.Cu";
    arc.net_name = "IN";
    arc.start_um = {9000, 10000};
    arc.mid_um = {10000, 10300};
    arc.end_um = {11000, 10000};
    arc.width_um = 150;
    pcb.arcs.push_back(arc);
    CHECK(audit().wiring == FeedthroughWiring::NonThroughShunt);
    pcb.arcs.clear();
    auto bridge = pcb.segments[0];
    bridge.start_um = {9000, 10000};
    bridge.end_um = {11000, 10000};
    pcb.segments.push_back(bridge);
    const auto whole = audit();
    REQUIRE(whole.assessed);
    CHECK(whole.wiring == FeedthroughWiring::NonThroughShunt);
    CHECK(whole.findings.at(0) == "pdn.three_term_non_through_plane");
    CHECK(whole.sweep[9].loss_db == Approx(52.8).margin(.1));
    pcb.segments.pop_back();
    pcb.vias[1].position_um.y += 500;
    pcb.vias[0].position_um = {11000, 8000};
    CHECK_FALSE(audit().assessed);
    arc.net_name = "GND";
    arc.start_um = {10000, 9000};
    arc.mid_um = {10000, 8000};
    arc.end_um = {11000, 8000};
    pcb.arcs.push_back(arc);
    const auto curved = audit();
    REQUIRE(curved.assessed);
    CHECK(curved.stubs_mm[0].at(0) == Approx(pi / std::sqrt(2.)).margin(.002));
    pcb.arcs.clear();
    bridge.net_name = "GND";
    bridge.start_um = {10000, 9000};
    bridge.end_um = {10000, 8000};
    pcb.segments.push_back(bridge);
    bridge.start_um = bridge.end_um;
    bridge.end_um = {11000, 8000};
    pcb.segments.push_back(bridge);
    const auto stub = audit();
    REQUIRE(stub.assessed);
    CHECK(stub.findings.at(0) == "pdn.three_term_via_starved");
    CHECK(stub.stubs_mm[0].at(0) == 2);
    CHECK(stub.sweep[9].loss_db == Approx(31.).margin(.1));
    CHECK_FALSE(audit_feedthrough(pcb, "C1", "GND", model, {}, 1).assessed);
    auto unknown = model;
    unknown.rated_a = 0;
    CHECK_FALSE(audit_feedthrough(pcb, "C1", "GND", unknown, stack(), 1).assessed);
    fp.pads[2].net_name.clear();
    CHECK_FALSE(audit().assessed);
    fp.pads[2].net_name = "GND";
    CHECK_FALSE(audit().assessed);
    fp.pads.pop_back();
    CHECK_FALSE(audit().assessed);
}

std::vector<IfSample> pulses(const ClockRecord& clock) {
    std::vector<IfSample> samples;
    // Unit area per nominal period, all harmonics present together.
    for (double t : clock.times_s)
        samples.push_back({t, 1 / 400e3});
    return samples;
}

TEST_CASE("807 calibrated IF, pulse train, stateful detectors and invalid timestamps", "[cn][807]") {
    IfCalibration c{400e3, 9e3, .02, .001, .160, 2};
    std::vector<IfSample> tone{{0, .5}};
    auto r = replay_if(c, ReplayInput::BasebandIQ, tone);
    REQUIRE(r);
    CHECK(std::abs(20 * std::log10(r->peak_v)) < .5);
    CHECK(std::abs(20 * std::log10(r->quasi_peak_v)) < .5);
    CHECK(std::abs(20 * std::log10(r->average_v)) < .5);
    tone.push_back({.01, 0});
    auto gate = replay_if(c, ReplayInput::BasebandIQ, tone);
    CHECK(gate->average_v == Approx(.5).margin(.001));
    CHECK(gate->quasi_peak_v > .99);
    CHECK(gate->average_v < gate->quasi_peak_v);
    auto clk = spread_clock({400e3, 1, 0, 0, c.dwell_s, 1, 1, 0, 0});
    REQUIRE(clk);
    auto train = pulses(*clk);
    auto pulsed = replay_if(c, ReplayInput::RfImpulses, train);
    REQUIRE(pulsed);
    CHECK(std::abs(20 * std::log10(pulsed->quasi_peak_v / 2)) < .5);
    CHECK(std::abs(20 * std::log10(pulsed->average_v / 2)) < .5);
    c.center_hz += c.rbw_hz / 2;
    CHECK(20 * std::log10(replay_if(c, ReplayInput::RfImpulses, train)->quasi_peak_v / 2) ==
          Approx(-6.02).margin(.5));
    train[1].time_s = 0;
    CHECK_FALSE(replay_if(c, ReplayInput::RfImpulses, train));
    c.gain = missing;
    CHECK_FALSE(replay_if(c, ReplayInput::BasebandIQ, tone));
}

TEST_CASE("807 nonuniform triangle plus pseudorandom clock and light-load dropout", "[cn][807]") {
    SpreadClock c{400e3, 1 / 74e-6, 11400, 5500, .04, 1, 2, .24, 100e3};
    const auto modulated = spread_clock(c);
    REQUIRE(modulated);
    CHECK_FALSE(modulated->pfm);
    CHECK(modulated->times_s == spread_clock(c)->times_s);
    const auto inputs = pulses(*modulated);
    c.load_a = .1;
    auto slow = spread_clock(c);
    REQUIRE(slow);
    CHECK(slow->pfm);
    CHECK(slow->times_s[100] == Approx(.001));
    CHECK(slow->times_s.size() < inputs.size() / 3);
    // PFM removes three of four equal-area pulses at the original clock.
    auto folded = replay_if({400e3, 9e3, c.dwell_s, .001, .160, 1}, ReplayInput::RfImpulses, pulses(*slow));
    REQUIRE(folded);
    CHECK(20 * std::log10(folded->quasi_peak_v) == Approx(-12.04).margin(.5));
    c.load_a = 2;
    c.seed = 0;
    CHECK_FALSE(spread_clock(c));
    c.seed = 1;
    c.triangle_peak_hz = c.random_peak_hz = 0;
    const auto steady = pulses(*spread_clock(c));
    for (auto [hz, db] : {std::pair{400e3, -1.}, std::pair{4e6, -10.}, std::pair{30e6, -12.}}) {
        IfCalibration filter{hz, 9e3, c.dwell_s, .001, .160, 1};
        const auto reference = replay_if(filter, ReplayInput::RfImpulses, steady);
        REQUIRE(reference);
        double highest = 0;
        for (int bin = -66; bin <= 66; bin++) {
            filter.center_hz = hz + bin * 3000;
            const auto reading = replay_if(filter, ReplayInput::RfImpulses, inputs);
            REQUIRE(reading);
            highest = std::max(highest, reading->quasi_peak_v);
        }
        CAPTURE(hz);
        CHECK(20 * std::log10(highest / reference->quasi_peak_v) == Approx(db).margin(.5));
    }
}

TEST_CASE("807 downspread closes fixed reference while second order clock tracks", "[cn][807]") {
    RecoveryConfig cfg{RecoveryLoop::GoldenPllV1, 5e9, 4.9e6, .006, 3e-6, 6};
    std::vector<DataTransition> transitions;
    double t = 0;
    for (unsigned bit = 0; bit <= 303030; ++bit) {
        if (bit % 7 != 2 && bit % 7 != 3) transitions.push_back({bit, t});
        const double phase = bit * 33e3 / cfg.bit_rate_hz;
        const double down = .005 * (1 - std::abs(2 * (phase - std::floor(phase)) - 1));
        t += (1 + down) / cfg.bit_rate_hz;
    }
    const auto eye = replay_eye(cfg, transitions);
    REQUIRE(eye);
    CHECK(eye->locked);
    CHECK(eye->fixed_pp_ui == Approx(95).margin(1));
    CHECK(eye->fixed_eye_ui == 0);
    CHECK(eye->tracking_eye_ui >= .99);
    CHECK(eye->tracking_pp_s <= 2e-12);
    CHECK(eye->cycle_slips == 0);
    CHECK(eye->longest_gap_ui == 3);
    CHECK(eye->excluded > 0);
    CHECK(eye->phase_error_s.size() + eye->excluded + 1 == transitions.size());
    cfg.max_gap_ui = 2;
    CHECK_FALSE(replay_eye(cfg, transitions)->locked);
    cfg.max_gap_ui = 6;
    cfg.loop = RecoveryLoop::FirstOrderV1;
    const auto first = replay_eye(cfg, transitions);
    REQUIRE(first);
    CHECK(first->tracking_pp_s > eye->tracking_pp_s);
    cfg.acquisition_s = 0;
    std::vector<DataTransition> drift;
    for (unsigned n = 0; n < 2000; ++n)
        drift.push_back({n, n * 1.02 / cfg.bit_rate_hz});
    auto loss = replay_eye(cfg, drift);
    REQUIRE(loss);
    CHECK_FALSE(loss->locked);
    CHECK(loss->cycle_slips > 0);
    CHECK(loss->tracking_eye_ui == 0);
    const DataTransition jumped[] = {{0, 0}, {1, 1 / cfg.bit_rate_hz}, {2, 6 / cfg.bit_rate_hz}};
    const auto slips = replay_eye(cfg, jumped);
    REQUIRE(slips);
    CHECK(slips->cycle_slips == 4);
    const DataTransition overflow[] = {{0, 0}, {1, 1 / cfg.bit_rate_hz}, {2, 1e12}};
    CHECK_FALSE(replay_eye(cfg, overflow));
    cfg.acquisition_s = 2;
    CHECK_FALSE(replay_eye(cfg, drift));
    drift[1].bit = 0;
    CHECK_FALSE(replay_eye(cfg, drift));
    CHECK_FALSE(replay_eye(cfg, {}));
}
} // namespace
