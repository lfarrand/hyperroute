// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/antenna_detuning.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>

namespace {
using namespace kr;
using Catch::Approx;

constexpr auto pcb = R"((kicad_pcb (version 20260206)
    (layers (0 "F.Cu" signal) (2 "B.Cu" power))
    (setup (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "core" (type "core") (material "FR4")
        (thickness 0.8) (epsilon_r 4.1) (loss_tangent 0.018))
      (layer "B.Cu" (type "copper") (thickness 0.035))))
    (footprint "Feed" (layer "F.Cu") (at 1 1)
      (property "Reference" "J1")
      (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "SIG"))
      (pad "2" smd rect (at 0 1) (size 0.4 0.2) (layers "F.Cu") (net "GND")))))";

Em3dCutout port() {
    Em3dCutout r;
    r.box_um = Box{0, 0, 6000, 3000};
    r.boundary_padding_um = 30000;
    r.ports.push_back({"feed", {{"J1", "1"}, "F.Cu", "SIG"}, {{"J1", "2"}, "F.Cu", "GND"}});
    return r;
}

const std::vector<double> grid{2410, 2420, 2430, 2440, 2450, 2460, 2470, 2480, 2490};
const DetuningBand band{2440, 2460, 10};
const DetuningScene bare{"reference", DetuningHost::FreeSpace, {}};
const DetuningScene closed{"closed", DetuningHost::InEnclosure, {
    {"lid", HostPart::ABS, {0, 0, 1000000}, {6000000, 3000000, 2500000}, 2.8, .015, .1, .003}
}};
using Values = std::vector<double>;
const Values free_db{-2, -6, -10, -14, -25, -14, -10, -6, -2};
const Values loaded_db{-4, -8, -12, -20, -12, -8, -4, -3, -2};

// Synthetic registered one-port and far-field captures. Radiated power is
// specified independently of mismatch, relative to the accepted power.
DetuningCapture capture(const AntennaDetuningSweep& sweep, const DetuningScene& scene,
                        const Values& db = free_db, double efficiency = .8) {
    DetuningCapture c;
    c.scene = scene;
    c.manifest_sha256 = c.field_manifest_sha256 = input_sha256(sweep.manifest(scene));
    c.acquisition = "run-" + scene.id;
    const DetuningBound bound{.1, .05, .02};
    c.uncertainty = {bound, bound, bound, bound};
    std::ostringstream s;
    s << "! synthetic\n# MHz S DB R 50\n";
    for (std::size_t i = 0; i < grid.size(); ++i) {
        s << grid[i] << " " << db[i] << " 0 ! phase\n";
        if (grid[i] < band.low_mhz || grid[i] > band.high_mhz) continue;
        auto& f = c.fields.emplace_back();
        f.source = c.acquisition;
        f.gain = FdtdGain::valid;
        f.hz = grid[i] * 1e6;
        double accepted = 1 - std::pow(10., db[i] / 10);
        f.power = {1, accepted, accepted * (1 - efficiency), 1e-8};
        f.radiated_w = efficiency * accepted;
        f.pattern.push_back({1, 0, f.radiated_w / (4 * std::numbers::pi), {}, {}});
    }
    c.s1p = s.str();
    return c;
}

TEST_CASE("A closed wall shifts the dip, bandwidth and worst mismatch", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto ref = capture(sweep, bare);
    auto installed = capture(sweep, closed, loaded_db, .4);
    installed.fields[0].pattern[0].watts_per_sr *= 2;
    const auto report = sweep.analyze({installed, ref});
    REQUIRE(report.states.size() == 2);
    const auto& row = report.states[1];
    INFO(row.reason);
    REQUIRE(row.status == "assessed");
    REQUIRE(row.match);
    REQUIRE(row.shift);
    const auto& d = *row.shift;
    CHECK(row.match->f0_mhz == 2440);
    CHECK(row.match->lower_mhz == 2425);
    CHECK(row.match->upper_mhz == 2455);
    CHECK(d.delta_f0_mhz == -10);
    CHECK(d.worst_s11_degradation_db == 6);
    CHECK(d.bandwidth_loss_mhz == 10);
    CHECK(d.bandwidth_loss_percent == 25);
    double expected = 10 * std::log10((1 - std::pow(10., -1.4)) / (1 - std::pow(10., -.8)));
    CHECK(d.mismatch_loss_delta_db == Approx(expected));
    CHECK(*d.total_efficiency_drop_db == Approx(expected + 10 * std::log10(2)));
    CHECK(*d.radiation_efficiency_drop_db == Approx(10 * std::log10(2)));
    CHECK(*d.max_directivity_change == Approx(1));
    CHECK(report.efficiency_order == std::vector<std::string>{"reference", "closed"});
    CHECK(report.all_cover_band == false);
    CHECK(report.free_space_tuning_fails_installed);
    CHECK(report.common_shift_possible == true);
    CHECK(report.target_free_space_f0_mhz == 2457.5);
}

TEST_CASE("The host sidecar binds the unmodified cutout, paths and material ranges", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    REQUIRE(sweep.cutout() == export_em3d_cutout(pcb, port()));
    auto host = closed;
    host.volumes.push_back({"battery", HostPart::LiPo, {0, 0, -5000000}, {6000000, 3000000, -1000000}});
    host.volumes.push_back({"frame", HostPart::LcdFrame, {0, 0, 500000}, {6000000, 100000, 600000}});
    host.volumes.push_back({"lead", HostPart::Coax, {0, 500000, 500000}, {6000000, 600000, 600000}});
    auto sidecar = sweep.manifest(host);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(sidecar).parse(root, error));
    CHECK(root.obj_val.at("cutout_sha256").str_val == input_sha256(sweep.cutout()));
    const auto& volumes = root.obj_val.at("volumes").arr_val;
    REQUIRE(volumes.size() == 4);
    CHECK(volumes[0].obj_val.at("part").str_val == "LiPo");
    CHECK(volumes[1].obj_val.at("material").str_val == "PEC");
    CHECK(volumes[2].obj_val.at("part").str_val == "coax");
    CHECK(volumes[3].obj_val.at("tan_d_bound").num_val == .003);
    std::reverse(host.volumes.begin(), host.volumes.end());
    CHECK(sweep.manifest(host) == sidecar);
    auto a = capture(sweep, host, loaded_db);
    host.volumes.front().low_nm[1] += 500000;
    host.volumes.front().high_nm[1] += 500000;
    CHECK(sweep.manifest(host) != sidecar);
    host.id = "rear";
    auto b = capture(sweep, host);
    auto ref = capture(sweep, bare);
    auto report = sweep.analyze({b, ref, a});
    REQUIRE(report.states[1].shift);
    CHECK(report.states[1].shift->delta_f0_mhz == -10);
    REQUIRE(report.states[2].shift);
    CHECK(report.states[2].shift->delta_f0_mhz == 0);
    a.scene.volumes = b.scene.volumes;
    CHECK(sweep.analyze({ref, a}).states.back().status == "unassessed");
}

TEST_CASE("A registered grip needs positive dispersive loss and its own fields", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto host = closed;
    host.host = DetuningHost::HandGrip;
    host.id = "near";
    REQUIRE_THROWS_AS(sweep.manifest(host), std::invalid_argument);
    host.volumes.push_back({"grip", HostPart::Tissue, {0, 0, 3000000}, {6000000, 3000000, 15000000}});
    REQUIRE_THROWS(sweep.manifest(host));
    auto& grip = host.volumes.back();
    grip.tissue = sweep.phantom();
    REQUIRE(grip.tissue.size() == grid.size());
    CHECK(grip.tissue[4].er == 39.2);
    CHECK(grip.tissue[4].sigma_s_m == 1.8);
    CHECK(grip.tissue[5].sigma_s_m == Approx(1.8 + .16 / 15));
    auto near = capture(sweep, host, loaded_db, .2);
    grip.low_nm[2] += 2000000;
    grip.high_nm[2] += 2000000;
    host.id = "far";
    auto far = capture(sweep, host, free_db, .5);
    auto ref = capture(sweep, bare);
    auto report = sweep.analyze({near, far, ref});
    REQUIRE(report.states[2].shift);
    CHECK(report.states[2].shift->delta_f0_mhz == -10);
    CHECK(*report.states[2].shift->radiation_efficiency_drop_db == Approx(10 * std::log10(4)));
    CHECK(report.efficiency_order == std::vector<std::string>{"reference", "far", "near"});
    CHECK(sweep.analyze({ref, far, near}).efficiency_order == report.efficiency_order);
    for (auto state : {DetuningHost::HeadNextToEar, DetuningHost::PocketWear}) {
        host.host = state;
        CHECK(sweep.manifest(host).find("sigma_s_m") != std::string::npos);
    }
    near.scene.volumes.back().tissue[1].sigma_s_m = 0;
    CHECK(sweep.analyze({ref, near}).states[1].status == "unassessed");
    far.fields = ref.fields;
    report = sweep.analyze({ref, far});
    CHECK(report.states[1].status == "match_only");
    CHECK_FALSE(report.states[1].shift->total_efficiency_drop_db);
    CHECK(report.efficiency_order.empty());
}

TEST_CASE("An opposite table shift can make the common tuning window empty", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto table = closed;
    table.id = "desk";
    table.host = DetuningHost::OnTable;
    REQUIRE_THROWS(sweep.manifest(table));
    table.volumes.push_back({"wood", HostPart::Table, {-100, -100, -5000000}, {9000000, 5000000, -2000000},
                             3.4, .04});
    Values right(loaded_db.rbegin(), loaded_db.rend());
    auto report = sweep.analyze({capture(sweep, bare), capture(sweep, closed, loaded_db),
                                 capture(sweep, table, right)});
    CHECK(report.free_space_tuning_fails_installed);
    CHECK(report.common_shift_possible == false);
    CHECK_FALSE(report.target_free_space_f0_mhz);
}

TEST_CASE("Repeat controls and uncertainty prevent false efficiency rankings", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto ref = capture(sweep, bare);
    auto repeat = capture(sweep, closed);
    const auto equal = sweep.analyze({ref, repeat});
    REQUIRE(equal.states[1].shift);
    const auto& d = *equal.states[1].shift;
    CHECK(d.delta_f0_mhz == 0);
    CHECK(d.mismatch_loss_delta_db == 0);
    CHECK(d.worst_s11_degradation_db == 0);
    CHECK(d.bandwidth_loss_percent == 0);
    CHECK(d.total_efficiency_drop_db == 0);
    CHECK(d.max_directivity_change == 0);
    CHECK(equal.efficiency_order.empty());
    CHECK(equal.all_cover_band == true);
    repeat = capture(sweep, closed, free_db, .79);
    CHECK(sweep.analyze({ref, repeat}).efficiency_order.empty());
    repeat = capture(sweep, closed, free_db, .4);
    repeat.uncertainty.repositioning->efficiency_db = 4;
    auto report = sweep.analyze({ref, repeat});
    CHECK(report.efficiency_order.empty());
    CHECK(report.states[1].uncertainty.repositioning->efficiency_db == 4);
    repeat.uncertainty.repositioning.reset();
    CHECK(sweep.analyze({ref, repeat}).efficiency_order.empty());
    repeat.fields[0].pattern[0].theta += .01;
    report = sweep.analyze({ref, repeat});
    CHECK_FALSE(report.states[1].shift->max_directivity_change);
    CHECK(report.states[1].shift->total_efficiency_drop_db.has_value());
    repeat.fields[0].pattern.clear();
    CHECK_FALSE(sweep.analyze({ref, repeat}).states[1].shift->max_directivity_change);
    repeat.fields[1].pattern[0].theta = -1;
    CHECK(sweep.analyze({ref, repeat}).states[1].status == "match_only");
}

TEST_CASE("EM samples, RI and MA agree without any inferred radiation", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto ref = capture(sweep, bare);
    auto em = capture(sweep, closed);
    ref.fields.clear();
    em.fields.clear();
    em.s1p.clear();
    em.reference_ohm = 50;
    std::string ri = "# kHz s ri r 50\n", ma = "# Hz S MA R 50\n";
    for (std::size_t i = 0; i < grid.size(); ++i) {
        double amplitude = .1 + .1 * std::abs(grid[i] - 2450) / 10;
        em.samples.push_back({grid[i] * 1e6, {{{0, amplitude}}}});
        ri += std::to_string(grid[i] * 1000) + " 0 " + std::to_string(amplitude) + "\n";
        ma += std::to_string(grid[i] * 1e6) + " " + std::to_string(amplitude) + " 90\n";
    }
    for (const auto& bytes : {ri, ma}) {
        ref.s1p = bytes;
        auto report = sweep.analyze({ref, em});
        const auto& row = report.states[1];
        REQUIRE(row.status == "match_only");
        REQUIRE(row.shift);
        CHECK(row.shift->delta_f0_mhz == 0);
        CHECK(*row.shift->bandwidth_loss_mhz == Approx(0).margin(1e-10));
        CHECK_FALSE(row.shift->total_efficiency_drop_db);
    }
    em.samples[2].s.clear();
    CHECK(sweep.analyze({ref, em}).states[1].status == "unassessed");
}

TEST_CASE("Omissions and incompatible captures cannot pass an installed envelope", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto ref = capture(sweep, bare);
    auto c = capture(sweep, closed);
    REQUIRE_THROWS(sweep.analyze({c}));
    REQUIRE_THROWS(sweep.analyze({ref, c, c}));
    for (const auto& text : std::vector<std::string>{
            "", "2410 -3 0", "# MHz S DB R 75\n", "# THz S DB R 50\n", "# MHz S DB R 50\n2410 2 0\n",
            "# MHz S DB R 50\n2410 -2 0\n", "# MHz S DB R 50\n2400 -2 0\n", c.s1p + "junk\n"}) {
        c.s1p = text;
        auto report = sweep.analyze({c, ref});
        CHECK(report.states[1].status == "unassessed");
        CHECK_FALSE(report.states[1].reason.empty());
        CHECK_FALSE(report.states[1].shift);
        CHECK_FALSE(report.all_cover_band.has_value());
        CHECK_FALSE(report.target_free_space_f0_mhz);
    }
    c = capture(sweep, closed);
    c.acquisition = ref.acquisition;
    CHECK(sweep.analyze({ref, c}).states[1].status == "unassessed");
    c = capture(sweep, closed);
    c.fields[1].gain = FdtdGain::unresolved;
    CHECK(sweep.analyze({ref, c}).states[1].status == "match_only");
    c = capture(sweep, closed);
    c.fields[1].power.accepted_w = .2;
    CHECK(sweep.analyze({ref, c}).states[1].status == "match_only");
    c = capture(sweep, closed);
    c.fields.front().power.loss_w = .95;
    CHECK(sweep.analyze({ref, c}).states[1].status == "match_only");
    c = capture(sweep, closed);
    c.field_manifest_sha256 = ref.manifest_sha256;
    CHECK(sweep.analyze({ref, c}).states[1].status == "match_only");
    c = capture(sweep, closed);
    ref.s1p.clear();
    CHECK_FALSE(sweep.analyze({ref, c}).states[1].shift);
}

TEST_CASE("A clipped, shallow or ambiguous dip cannot support a tuning target", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto ref = capture(sweep, bare);
    auto clipped = capture(sweep, closed, {-11,-12,-13,-14,-15,-14,-13,-12,-11});
    auto report = sweep.analyze({ref, clipped});
    REQUIRE(report.states[1].match);
    CHECK_FALSE(report.states[1].match->bandwidth_mhz);
    CHECK_FALSE(report.target_free_space_f0_mhz);
    auto shallow = capture(sweep, closed, {-1,-2,-3,-4,-5,-4,-3,-2,-1});
    report = sweep.analyze({ref, shallow});
    CHECK(report.states[1].shift->bandwidth_loss_percent == 100);
    CHECK_FALSE(report.target_free_space_f0_mhz);
    auto flat = capture(sweep, closed, Values(grid.size(), -15));
    CHECK(sweep.analyze({ref, flat}).states[1].status == "unassessed");
    REQUIRE_THROWS(AntennaDetuningSweep(pcb, port(), {2410, 2440, 2460}, band));
    REQUIRE_THROWS(AntennaDetuningSweep(pcb, port(), grid, {2441, 2460, 10}));
    AntennaDetuningSweep out(pcb, port(), {1, 2, 3}, {1, 3, 1});
    CHECK_THROWS(out.phantom());
}

TEST_CASE("All host materials require explicit geometry and dielectric ranges", "[antenna_detuning]") {
    AntennaDetuningSweep sweep(pcb, port(), grid, band);
    auto host = closed;
    auto& wall = host.volumes[0];
    for (auto part : {HostPart::PC, HostPart::PA6_GF30, HostPart::FR4, HostPart::Glass}) {
        wall.part = part;
        CHECK_FALSE(sweep.manifest(host).empty());
    }
    wall.tan_d_bound = wall.tan_d;
    REQUIRE_THROWS(sweep.manifest(host));
    wall = {"body", HostPart::Bezel, {0, 0, 0}, {100, 100, 100}};
    for (auto part : {HostPart::Bezel, HostPart::UsbCable, HostPart::OledFrame, HostPart::Bond, HostPart::Seam}) {
        wall.part = part;
        CHECK(sweep.manifest(host).find(part == HostPart::Seam ? "air" : "PEC") != std::string::npos);
    }
    wall.low_nm = wall.high_nm;
    REQUIRE_THROWS(sweep.manifest(host));
    host = closed;
    host.volumes.push_back(closed.volumes.front());
    CHECK_THROWS(sweep.manifest(host));
}
}  // namespace
