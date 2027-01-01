// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/multidomain_pdn_gen7.hpp"

#include "kr/dc_drop_bottleneck.hpp"
#include "kr/kicad_pcb.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::pdn;
using Catch::Approx;

TEST_CASE("Extracted ground neck couples balanced rail currents to a quiet tap", "[item898]") {
    dc_drop::Network copper;
    copper.stackup = ThermalDcStackup::make_uniform(2, 35, 1565);
    copper.materials.ambient_c = 20;
    copper.nodes = {{"tap", {10000, 0}}, {"VRM", {0, 0}}, {"cpu", {11000, 0}}, {"adc", {10000, 1000}}};
    copper.branches = {{"neck", 1, 0, dc_drop::Kind::Trace, 1000},
                       {"fast", 0, 2, dc_drop::Kind::Trace, 500},
                       {"quiet", 0, 3, dc_drop::Kind::Trace, 100}};
    DcNetSolveResult rail;
    rail.ok = true;
    rail.net = "Vcore";
    rail.total_current_a = 3;
    std::vector<Return> taps{thermal_return(rail, 2), {"VA", 3, .2}, {"ref", 0, 0}, {"VRM", 1, 0}};
    auto rows = extracted_return(copper, 1, taps);
    constexpr double sheet = 1000 / (58e6 * 35e-6); // Milliohms per square
    CHECK(rows.at(1).contribution_mv.at("Vcore") == Approx(sheet * 30));
    CHECK(rows[1].total_mv == Approx(sheet * 34));
    CHECK(rows[0].total_mv == Approx(sheet * 38));
    CHECK(rows.at(2).total_mv == Approx(sheet * 32));
    CHECK(rows.at(3).total_mv == 0);
    CHECK_THROWS(extracted_return(copper, 4, taps));
    copper.branches[0].kind = dc_drop::Kind::Pour;
    CHECK_THROWS(extracted_return(copper, 1, taps));
    rail.current_imbalance_a = 1;
    CHECK_THROWS(thermal_return(rail, 2));
    rail.ok = false;
    CHECK_THROWS(thermal_return(rail, 2));
}

TEST_CASE("Shared RL neck and series decoupler give the analytical two-port matrix", "[item898]") {
    Network net{3, {{1, 0, .005, 2e-9}, {0, 1, .012, .3e-9, 1e-6}, {2, 1, .002}, {1, 3, .006}}};
    const std::vector<Port> taps{{"CPU", 2, 0, 2, 1e-9}, {"ADC", 3, 0, .25, 1e-9}};
    auto dc = shared_return(net, {{"CPU", 2, 2}, {"ADC", 3, .25}});
    CHECK(dc.at(0).total_mv == Approx(15.25));
    CHECK(dc.at(1).total_mv == Approx(12.75));
    CHECK(dc[1].contribution_mv.at("CPU") == Approx(10));
    using C = std::complex<double>;
    for (double hz : {1e3, 3e6, 40e6}) {
        double w = 2 * std::numbers::pi * hz;
        C neck{.005, w * 2e-9}, cap{.012, w * .3e-9 - 1 / (w * 1e-6)};
        C common = neck * cap / (neck + cap);
        const auto z = port_impedance(net, taps, hz);
        CHECK(std::abs(z.at(0).at(0) - (.002 + common)) < 1e-12);
        CHECK(std::abs(z[0].at(1) - common) < 1e-12);
        CHECK(std::abs(z.at(1).at(0) - common) < 1e-12);
        CHECK(std::abs(z[1].at(1) - (.006 + common)) < 1e-12);
    }
    CHECK_THROWS(port_impedance(net, taps, 0));
    CHECK_THROWS(port_impedance(net, {taps[0], taps[0]}, 1));
    CHECK_THROWS(shared_return({1, {{1, 0, 0, 1e-9}}}, {{"a", 1, 1}}));
    // This ratio loses significant digits in the voltage across the short link.
    CHECK_THROWS(shared_return({2, {{1, 0, 1}, {1, 2, 1e-13}}}, {{"a", 2, 1}}));
}

TEST_CASE("Inductive ground bounce follows R I plus L dI/dt on both sides of ramp corners", "[item898]") {
    const Network net{3, {{0, 1, .01}, {0, 2, .02}, {3, 0, .005, 1e-9}}};
    int count = 0;
    transient(net, {{"switch", 1, 3, 2, 5e-9, 1e-9}, {"quiet", 2, 3, 0, 1e-9}}, 1e-10, 90,
              [&](double, std::span<const Sample> row) {
                  ++count;
                  const double i = std::clamp((count - 10) / 25., 0., 2.);
                  const double bounce = 5 * i + (count > 10 && count <= 60 ? 400 : 0);
                  CHECK(row[0].ground_mv == Approx(bounce).margin(1e-8));
                  CHECK(row[0].droop_mv == Approx(bounce + 10 * i).margin(1e-8));
                  CHECK(row[1].droop_mv == Approx(bounce).margin(1e-8));
              });
    CHECK(count == 90);
    // A rounded sum of start and rise must still fit at the last sample.
    const Network r{1, {{0, 1, .01}}};
    CHECK(transient(r, {{"tap", 1, 0, 1, .2, .1}}, .01, 30).worst.mv == Approx(10));
    CHECK_THROWS(transient(r, {{"tap", 1, 0, 1, .2, .1}}, .01, 29));
}

Network bga() {
    return {7, {{0, 1, .008, 1e-9}, {1, 2, .004, .5e-9}, {2, 3, .002, .15e-9}, {2, 4, .003, .25e-9},
                {5, 7, .001, .1e-9}, {6, 7, .002, .15e-9}, {7, 0, .005, .3e-9},
                {2, 7, .009, .25e-9, 2e-6}, {3, 5, .010, .05e-9, 100e-9}, {4, 6, .012, .08e-9, 80e-9}}};
}

const std::vector<Port> groups{{"A", 3, 5, 1.5, 5e-9}, {"B", 4, 6, 1., 8e-9}};

#ifndef _WIN32
TEST_CASE("Live ngspice checks both BGA droop and ground waveforms", "[item898][ngspice]") {
    if (!std::getenv("KR_TEST_NGSPICE")) SKIP("Set KR_TEST_NGSPICE=1 with ngspice installed");
    // Use only this fixed deck. Use Gear 2 to damp voltage ringing at ramp corners.
    // Limit the step to 2 ps and resample at 100 ps.
    auto* pipe = popen(R"deck(ngspice -n -b <<'END_DECK'
Two pin groups with a common plane and return
Vreg in 0 1
Rreg in n1 8m
Lreg n1 1 1n
Rp 1 np 4m
Lp np 2 .5n
Ra 2 na 2m
La na 3 .15n
Rb 2 nb 3m
Lb nb 4 .25n
Rga 5 nga 1m
Lga nga 7 .1n
Rgb 6 ngb 2m
Lgb ngb 7 .15n
Rg 7 ng 5m
Lg ng 0 .3n
Rbulk 2 nbulk 9m
Lbulk nbulk cbulk .25n
Cbulk cbulk 7 2u
Rca 3 nca 10m
Lca nca ca .05n
Ca ca 5 100n
Rcb 4 ncb 12m
Lcb ncb cb .08n
Cb cb 6 80n
Ia 3 5 PWL(0 0 5n 1.5)
Ib 4 6 PWL(0 0 8n 1)
.options method=gear maxord=2
.control
tran 100p 50n 0 2p
let da = 1000*(1-v(3,5))
let dbb = 1000*(1-v(4,6))
let ga = 1000*v(5)
let gb = 1000*v(6)
linearize da dbb ga gb
set wr_singlescale
wrdata /dev/stdout da dbb ga gb
quit
.endc
.end
END_DECK
)deck", "r");
    REQUIRE(pipe != nullptr);
    std::vector<std::array<double, 5>> spice;
    char line[512];
    while (std::fgets(line, sizeof(line), pipe)) {
        std::istringstream in(line);
        in.imbue(std::locale::classic());
        std::array<double, 5> r{};
        if (in >> r[0] >> r[1] >> r[2] >> r[3] >> r[4]) spice.push_back(r);
    }
    REQUIRE(pclose(pipe) == 0);
    REQUIRE(spice.size() == 501);
    std::size_t step = 0;
    double worst = 0;
    transient(bga(), groups, 5e-12, 10000, [&](double t, std::span<const Sample> row) {
        if (++step % 20) return;
        const auto& ref = spice.at(step / 20);
        REQUIRE(t == Approx(ref[0]));
        for (std::size_t i = 0; i < 2; ++i) {
            const double drop = std::abs(row[i].droop_mv - ref[i + 1]);
            const double ground = std::abs(row[i].ground_mv - ref[i + 3]);
            REQUIRE(std::isfinite(drop + ground));
            worst = std::max({worst, drop, ground});
        }
    });
    CHECK(step == 10000);
    CAPTURE(worst);
    CHECK(worst < .001);
}
#endif

RoutedPairLeg routed_leg() {
    const auto pcb = read_kicad_pcb(R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (footprint "Source" (layer "F.Cu") (at 1 1)
        (property "Reference" "U1")
        (pad "1" smd rect (at 0 0) (size .3 .3) (layers "F.Cu") (net "D_P"))
        (pad "2" smd rect (at 0 1) (size .3 .3) (layers "F.Cu") (net "D_N")))
      (footprint "Load" (layer "B.Cu") (at 6 1)
        (property "Reference" "U2")
        (pad "1" smd rect (at 0 0) (size .3 .3) (layers "B.Cu") (net "D_P"))
        (pad "2" smd rect (at 0 1) (size .3 .3) (layers "B.Cu") (net "D_N")))
      (segment (start 1 1) (end 3 1) (width .2) (layer "F.Cu") (net "D_P") (uuid "s1"))
      (via (at 3 1) (size .6) (drill .3) (layers "F.Cu" "B.Cu") (net "D_P") (uuid "v1"))
      (segment (start 3 1) (end 6 1) (width .2) (layer "B.Cu") (net "D_P") (uuid "s2"))
      (segment (start 1 2) (end 3 2) (width .2) (layer "F.Cu") (net "D_N") (uuid "n1"))
      (via (at 3 2) (size .6) (drill .3) (layers "F.Cu" "B.Cu") (net "D_N") (uuid "vn"))
      (segment (start 3 2) (end 6 2) (width .2) (layer "B.Cu") (net "D_N") (uuid "n2"))
    ))pcb");
    DiffPairIntent pair;
    pair.name = "D";
    pair.net_p = "D_P";
    pair.net_n = "D_N";
    return inspect_routed_diff_pair(pcb, pair).leg_p;
}

TEST_CASE("Pre-layout trial locates planted timing and stackup errors on routed copper", "[item898]") {
    auto leg = routed_leg();
    REQUIRE(leg.complete);
    const Budget total{10, 50, 2, 85, 8};
    std::vector<PlannedSection> plan{{"F.Cu", "", {1, 10, 1, 85, 5}},
                                     {"F.Cu", "In1.Cu", {1, 4, 1, 85, 3}},
                                     {"In1.Cu", "", {2, 20, 1, 85, 5}}};
    std::vector<Section> models{{"s1", Kind::Trace, .75, 6, .5, 85},
                                {"v1", Kind::Via, 1, 6, -1, 80},
                                {"s2", Kind::Trace, .5, 5, 0, 85}};
    const auto trial = compare_layout(total, plan, leg, models);
    CHECK_FALSE(trial.order_changed);
    CHECK(trial.layer_changes == std::vector<std::string>{"v1", "s2"});
    CHECK(trial.measured.at(2).delay_ps == 15);
    CHECK(trial.electrical.delay_ps == 33);
    CHECK(trial.electrical.signed_skew_ps == 0);
    const auto& errors = trial.electrical.overruns;
    REQUIRE(errors.size() == 4);
    CHECK(errors[0].id == "s1");
    CHECK(errors[0].metric == "loss_db");
    CHECK(errors[0].excess == .5);
    CHECK(errors[1].metric == "delay_ps");
    CHECK(errors[1].excess == 2);
    CHECK(errors[2].id == "v1");
    CHECK(errors[2].metric == "delay_ps");
    CHECK(errors[2].excess == 2);
    CHECK(errors[3].metric == "impedance_error_ohm");
    CHECK(errors[3].excess == 2);
    std::swap(models[0], models[2]);
    CHECK(compare_layout(total, plan, leg, models).order_changed);
    CHECK_THROWS(compare_layout(total, {}, leg, models));
    leg.unused_via_count = 1;
    CHECK_THROWS(compare_layout(total, plan, leg, models));
    leg.unused_via_count = 0;
    leg.spans.at(0).layer.clear();
    CHECK_THROWS(compare_layout(total, plan, leg, models));
}

TEST_CASE("PDN7 boundaries require independent complete S-parameter models", "[item898]") {
    for (auto link : {Link::Pcie7, Link::Cei224G, Link::Ddr5Cudimm}) {
        const auto& p = profile(link);
        CAPTURE(p.name);
        CHECK(p.mask.source.table.starts_with("HyperRoute PDN7 r1"));
        CHECK_FALSE(p.mask.source.revision.empty());
        CHECK(p.modulation == (link == Link::Ddr5Cudimm ? "NRZ" : "PAM4"));
        CHECK(p.mask.knots.back().ghz == p.gt_s / (link == Link::Ddr5Cudimm ? 2 : 4));
        ChannelMeasurement m;
        m.name = "lane";
        m.impedance_ohm = *p.mask.impedance_ohm + *p.mask.tolerance_ohm;
        m.signed_skew_ps = -*p.mask.skew_ps;
        Model pkg{"package", p.mask.knots}, ch{"channel", p.mask.knots};
        for (auto& point : pkg.samples) point.insertion_db = 0;
        auto report = assess_report(link, pkg, ch, m);
        REQUIRE(report.status == "pass");
        REQUIRE(report.channel_checks.size() == 8);
        CHECK(report.channel_checks.back().margin == 0);
        CHECK(format_protocol_report_json(report).find(p.mask.source.revision) != std::string::npos);
        CHECK(format_protocol_report_html(report).find(p.mask.source.table) != std::string::npos);
        for (auto* model : {&pkg, &ch}) {
            const auto original = *model;
            for (auto& point : model->samples) {
                const auto knot = point;
                *point.insertion_db += .01;
                CHECK(assess(link, pkg, ch, m) == Status::Fail);
                point = knot;
                *point.return_db -= .01;
                CHECK(assess(link, pkg, ch, m) == Status::Fail);
                point.insertion_db.reset();
                CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
                point = knot;
                point.return_db = std::numeric_limits<double>::infinity();
                CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
                point = knot;
            }
            model->id = "  ";
            CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
            *model = original;
            model->samples[1].ghz = model->samples[0].ghz;
            CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
            *model = original;
            model->samples.clear();
            CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
            *model = original;
        }
        CHECK(assess(link, pkg, pkg, m) == Status::Unassessed);
        *m.impedance_ohm += .001;
        CHECK(assess(link, pkg, ch, m) == Status::Fail);
        m.impedance_ohm = p.mask.impedance_ohm;
        *m.signed_skew_ps -= .001;
        CHECK(assess(link, pkg, ch, m) == Status::Fail);
        CHECK(assess(link, {}, ch, m) == Status::Unassessed);
        CHECK(assess(link, pkg, {}, m) == Status::Unassessed);
        pkg.samples[0].insertion_db = ch.samples[0].insertion_db = std::numeric_limits<double>::max();
        CHECK(assess(link, pkg, ch, m) == Status::Unassessed);
    }
}

TEST_CASE("Three serial and four-worker analyses have identical output bytes", "[item898]") {
    auto run = [] {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::hexfloat;
        for (const auto& row : shared_return(bga(), {{"cpu", 5, 1.5}, {"io", 6, 1}})) {
            out << row.rail << row.total_mv;
            for (const auto& [id, mv] : row.contribution_mv) out << id << mv;
        }
        for (const auto& row : port_impedance(bga(), groups, 3e6))
            for (auto z : row) out << z;
        const auto result = transient(bga(), groups, 5e-12, 4000, [&](double time, std::span<const Sample> row) {
            out << time;
            for (auto sample : row) out << sample.ground_mv << sample.droop_mv;
        });
        const auto& p = profile(Link::Pcie7);
        ChannelMeasurement m;
        m.impedance_ohm = 85;
        m.signed_skew_ps = 0;
        out << format_protocol_report_json(assess_report(p.link, {"p", p.mask.knots}, {"c", p.mask.knots}, m));
        const auto trial = compare_route({1, 10, 1, 85, 5}, routed_leg(),
                                         {{"s1", Kind::Trace, 1, 6, .5, 85}, {"v1", Kind::Via, 1, 6, -1, 80},
                                          {"s2", Kind::Trace, .5, 5, 0, 85}});
        for (const auto& over : trial.overruns) out << over.id << over.metric << over.excess;
        out << result.worst.group << result.worst.mv << result.worst.time_s;
        return out.str();
    };
    const auto expected = run();
    for (int repeat = 0; repeat < 3; ++repeat) {
        CHECK((run() == expected));
        std::array<std::future<std::string>, 4> jobs;
        for (auto& job : jobs) job = std::async(std::launch::async, run);
        for (auto& job : jobs) CHECK((job.get() == expected));
    }
}
} // namespace
