// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/poc_choke_ladder_audit.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>
#include <string>

namespace {
using namespace kr;
using Catch::Approx;
using C = std::complex<double>;
constexpr double pi = std::numbers::pi;

// Make synthetic one-port data from the parallel combination of two impedances.
PocLadderStage choke(const PocChokeLadder& link, double uh, double pf, std::optional<double> damp = {},
                     double esr = .2) {
    PocLadderStage part{esr, pf, 1, damp, {}};
    for (double a : {0., 1.}) {
        PocBiasRow row{a, uh * (1.1 - .2 * a), {}};
        for (double f : link.s11_mhz) {
            const C coil(esr, 2 * pi * f * row.inductance_uh);
            const C cap(0, -1e6 / (2 * pi * f * pf));
            const C z = coil * cap / (coil + cap);
            row.s11.push_back((z - 50.) / (z + 50.));
        }
        part.bias.push_back(row);
    }
    return part;
}

PocChokeLadder control() {
    PocChokeLadder m;
    m.forward = {30, 99};
    m.reverse = {10, 20};
    for (double f = 1; f < 3200; f *= 1.04) m.s11_mhz.push_back(f);
    m.s11_mhz.push_back(3200);
    m.cable_mhz_db = {{1, 0}, {3200, 0}};
    m.supply_v = 12;
    m.required_v = 10;
    m.current_a = .5;
    m.cable_ohm = .6;
    m.cable_delay_ns = 5;
    m.max_insertion_db = 1;
    m.min_return_db = 12;
    m.source = {{choke(m, 22, 1.71)}, 100, 50, false};
    m.camera = m.source;
    return m;
}

bool has(const PocLadderReport& r, PocFault fault) {
    return std::ranges::any_of(r.diagnostics, [=](auto d) { return d.fault == fault; });
}

TEST_CASE("PoC checks both bands and the DC path", "[poc][item804]") {
    auto m = control();
    auto r = audit_poc_choke_ladder(m);
    REQUIRE(r.passed());
    CHECK(r.forward.coverage == 1);
    CHECK(r.reverse.coverage == 1);
    CHECK(r.current_a == .5);
    CHECK(r.drop_v == Approx(.5));
    CHECK(r.camera_v == Approx(11.5));
    CHECK(r.margin_v == Approx(1.5));
    CHECK(r.source.at(0).inductance_uh == Approx(22));
    CHECK(r.camera.at(0).margin_a == Approx(.5));
    CHECK_FALSE(PocLadderReport{}.passed());
    m.forward.high_mhz = 100;
    r = audit_poc_choke_ladder(m);
    CHECK_FALSE(r.passed());
    CHECK(has(r, PocFault::LowIsolation));
    CHECK(r.forward.sweep.back().source_ohm == Approx(997.923).margin(.001));
    m.forward.high_mhz = 99;

    m.camera.coax_to_supply[0].parallel_damping_ohm = .2;
    m.camera.coax_to_supply[0].saturation_a = .25;
    m.required_v = 11.9;
    r = audit_poc_choke_ladder(m);
    REQUIRE_FALSE(r.passed());
    CHECK(r.camera.at(0).current_a == Approx(.25));
    CHECK(r.camera.at(0).inductance_uh == Approx(23.1));
    CHECK(r.camera.at(0).drop_v == Approx(.05));
    CHECK(r.drop_v == Approx(.45));
    CHECK(has(r, PocFault::Saturation));
    CHECK(has(r, PocFault::VoltageDrop));
    CHECK(has(r, PocFault::InsertionLoss));
    CHECK(has(r, PocFault::ReturnLoss));
}

TEST_CASE("PoC matches a parallel resonance and a matched through line", "[poc][item804]") {
    auto m = control();
    const double resonance = 1000 / (2 * pi * std::sqrt(22 * 1.71));
    CHECK(resonance == Approx(27).margin(1.1));
    m.forward = {resonance, 3000};
    m.camera.blocking_nf = m.source.blocking_nf = 1e9;
    auto r = audit_poc_choke_ladder(m);
    REQUIRE_FALSE(r.passed());
    REQUIRE_FALSE(r.forward.sweep.empty());
    auto peak = r.forward.sweep.front();
    CHECK(peak.source_ohm == Approx(22e6 / (1.71 * .2)).margin(2));
    CHECK(peak.insertion_db == Approx(0).margin(.0001));
    CHECK(std::pow(10., -peak.return_db / 20) < 1e-6);
    CHECK(r.forward.sweep.back().camera_ohm == Approx(31).margin(.1));
    CHECK(has(r, PocFault::LowIsolation));
    m.cable_mhz_db = {{1, 3}, {3200, 3}};
    r = audit_poc_choke_ladder(m);
    CHECK(r.forward.sweep.front().insertion_db == Approx(3).margin(.0001));
}

TEST_CASE("PoC finds the inter-stage minimum and checks the order", "[poc][item804]") {
    auto m = control();
    m.forward = {1, 3000};
    m.source.coax_to_supply = {choke(m, .068, .15, 4550), choke(m, .68, .3, 4550),
                               choke(m, 6.8, .55, 4550), choke(m, 100, 1.71, 4550)};
    m.camera = m.source;
    auto r = audit_poc_choke_ladder(m);
    REQUIRE_FALSE(r.passed());
    CHECK(r.forward.coverage >= .86);
    CHECK(r.forward.coverage == Approx(.863).margin(.003));
    REQUIRE(r.forward.holes.size() == 1);
    CHECK(r.forward.holes.front().source_ohm == Approx(251).margin(1));
    CHECK(has(r, PocFault::AntiResonance));
    auto repeat = audit_poc_choke_ladder(m);
    CHECK(repeat.diagnostics == r.diagnostics);
    CHECK(repeat.source == r.source);
    CHECK(repeat.forward.coverage == r.forward.coverage);
    CHECK(repeat.reverse.coverage == r.reverse.coverage);
    REQUIRE(repeat.forward.holes.size() == r.forward.holes.size());
    CHECK(repeat.forward.holes.front().mhz == r.forward.holes.front().mhz);
    REQUIRE(repeat.forward.sweep.size() == r.forward.sweep.size());
    CHECK(std::ranges::equal(repeat.forward.sweep, r.forward.sweep, [](auto a, auto b) {
        return a.mhz == b.mhz && a.source_ohm == b.source_ohm && a.camera_ohm == b.camera_ohm &&
               a.insertion_db == b.insertion_db && a.return_db == b.return_db &&
               a.reverse_return_db == b.reverse_return_db;
    }));

    std::swap(m.camera.coax_to_supply[0], m.camera.coax_to_supply[1]);
    m.source.coax_to_supply[2].saturation_a = .4;
    m.source.block_shorted = true;
    m.camera.blocking_nf.reset();
    r = audit_poc_choke_ladder(m);
    CHECK_FALSE(r.passed());
    CHECK(has(r, PocFault::ShortedBlock));
    CHECK(has(r, PocFault::MissingBlock));
    CHECK(has(r, PocFault::ReversedChoke));
    CHECK(has(r, PocFault::Saturation));
}

TEST_CASE("PoC detects a narrow hole between two close resonances", "[poc][item804]") {
    auto m = control();
    m.forward = {10, 1000};
    m.reverse = {11, 20};
    // At f0 the two reactances cancel. Each winding contributes 125.5 ohms.
    const double f0 = 111.111;
    const double pf = 1e6 / (4 * pi * pi * f0 * f0 * 10);
    const double esr = 125.5 * 1e-8;
    m.camera.coax_to_supply = {choke(m, 10, pf * .9999, {}, esr), choke(m, 10, pf * 1.0001, {}, esr)};
    m.source.coax_to_supply = {choke(m, 100, .05, 5000)};
    const auto r = audit_poc_choke_ladder(m);
    REQUIRE_FALSE(r.passed());
    CHECK(has(r, PocFault::AntiResonance));
    REQUIRE(r.forward.holes.size() == 1);
    CHECK(r.forward.coverage < 1);
    CHECK(r.forward.holes.front().mhz == Approx(f0).margin(.000001));
    CHECK(r.forward.holes.front().camera_ohm == Approx(251).margin(.1));
    CHECK(r.forward.holes.front().source_ohm > 1000);
}

TEST_CASE("PoC assigns a fault to its band or winding", "[poc][item804]") {
    auto m = control();
    m.camera.coax_to_supply.front().saturation_a = .45;
    auto r = audit_poc_choke_ladder(m);
    CHECK_FALSE(r.passed());
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(r.diagnostics.front() == PocDiagnostic{PocFault::Saturation, PocLocation::Camera, 0});
    CHECK(r.camera.at(0).margin_a == Approx(-.05));

    m = control();
    // Only the measured point at the centre of this narrow interval exceeds the limit.
    m.cable_mhz_db = {{1, 0}, {15.11, 0}, {15.110001, 2}, {15.110002, 0}, {3200, 0}};
    r = audit_poc_choke_ladder(m);
    CHECK_FALSE(r.passed());
    REQUIRE(r.diagnostics.size() == 1);
    CHECK(r.diagnostics.front() == PocDiagnostic{PocFault::InsertionLoss, PocLocation::Reverse});

    m = control();
    m.camera.coax_to_supply.push_back(choke(m, 1, .2, 4000));
    r = audit_poc_choke_ladder(m);
    CHECK_FALSE(r.passed());
    CHECK(std::ranges::find(r.diagnostics, PocDiagnostic{PocFault::ReversedChoke, PocLocation::Camera, 1}) !=
          r.diagnostics.end());

    // The second stage has a higher nominal inductance. Bias reverses the order.
    m = control();
    auto second = choke(m, 23, .3);
    second.bias.back() = choke(m, 16, .3).bias.back();
    m.source.coax_to_supply.push_back(second);
    CHECK(has(audit_poc_choke_ladder(m), PocFault::ReversedChoke));
}

TEST_CASE("PoC refuses incomplete evidence at either end", "[poc][item804]") {
    using F = PocFault;
    auto reject = [](F fault, auto edit) {
        auto m = control();
        edit(m);
        auto r = audit_poc_choke_ladder(m);
        CHECK_FALSE(r.passed());
        CHECK(has(r, fault));
        CHECK(r.forward.sweep.empty());
        CHECK(r.reverse.sweep.empty());
        CHECK(r.drop_v == 0);
    };
    reject(F::InvalidInput, [](auto& m) { m.reverse = {}; });
    reject(F::InvalidInput, [](auto& m) { m.cable_delay_ns = 1e8; });
    reject(F::InvalidInput, [](auto& m) {
        m.reverse.high_mhz = 3100;
        m.cable_delay_ns = 2000;
    });
    reject(F::InvalidInput, [](auto& m) { m.forward = {90, 80}; });
    reject(F::InvalidInput, [](auto& m) { m.source.coax_to_supply.clear(); });
    reject(F::InvalidInput, [](auto& m) { m.current_a = std::numeric_limits<double>::infinity(); });
    reject(F::InvalidInput, [](auto& m) { m.source.coax_to_supply[0].parallel_damping_ohm = 0; });
    reject(F::InvalidInput, [](auto& m) { m.camera.coax_to_supply[0].winding_pf = -1; });
    reject(F::MissingBlock, [](auto& m) { m.camera.blocking_nf = 0; });
    reject(F::ShortedBlock, [](auto& m) { m.source.block_shorted = true; });
    reject(F::CableCoverage, [](auto& m) { m.cable_mhz_db.front().first = 10.01; });
    reject(F::CableCoverage, [](auto& m) { m.cable_mhz_db.back().first = 98.99; });
    reject(F::CableCoverage, [](auto& m) { m.cable_mhz_db.clear(); });
    reject(F::CableCoverage, [](auto& m) { m.cable_mhz_db.back().second = -1; });
    reject(F::S11Coverage, [](auto& m) { m.s11_mhz.clear(); });
    // Remove the same sample from all rows. Counts still match but the reverse band has a gap.
    reject(F::S11Coverage, [](auto& m) {
        m.s11_mhz.erase(m.s11_mhz.begin() + 65);
        for (auto* end : {&m.source, &m.camera})
            for (auto& row : end->coax_to_supply.front().bias) row.s11.erase(row.s11.begin() + 65);
    });
    reject(F::S11Coverage, [](auto& m) { m.s11_mhz[1] = 1; });
    reject(F::S11Coverage, [](auto& m) { m.forward.high_mhz = 3201; m.cable_mhz_db.back().first = 3300; });
    reject(F::S11Coverage, [](auto& m) { m.camera.coax_to_supply[0].bias[1].s11.pop_back(); });
    reject(F::S11Coverage, [](auto& m) { m.source.coax_to_supply[0].bias[0].s11.clear(); });
    reject(F::S11Coverage, [](auto& m) {
        m.camera.coax_to_supply.push_back(choke(m, 33, .3));
        m.camera.coax_to_supply.back().bias[0].s11[100] = 1.1;
    });
    reject(F::S11Coverage, [](auto& m) {
        m.camera.coax_to_supply[0].bias[0].s11[65] = {0, std::numeric_limits<double>::quiet_NaN()};
    });
    reject(F::ModelMismatch, [](auto& m) { m.source.coax_to_supply[0].bias[1].s11[100] = 0.; });
    reject(F::BiasCoverage, [](auto& m) { m.source.coax_to_supply[0].bias.clear(); });
    reject(F::BiasCoverage, [](auto& m) { m.camera.coax_to_supply[0].bias[0].current_a = .6; });
    reject(F::BiasCoverage, [](auto& m) { m.camera.coax_to_supply[0].bias[1].current_a = 0; });
    reject(F::BiasCoverage, [](auto& m) { m.current_a = 1.01; });
    reject(F::BiasCoverage, [](auto& m) { m.camera.coax_to_supply[0].bias[0].inductance_uh = 0; });
}

// Use the stored ngspice 45.2 results on hosts without the simulator.
TEST_CASE("PoC agrees with a two-ended ngspice deck", "[poc][item804][ngspice]") {
    const std::array mhz{1., 10., 27., 100., 300., 1000., 3000.};
    std::vector<double> reference{
        14.12978223, 1.49747837, 3.00432760,   6.31795344, 15.71309622, 13.20110980,
        6.24074830, 19.22942602, 13.34806286,  6.25429581, 21.87496391, 13.84207606,
        6.26138600, 27.15702294, 13.79092469,  6.41536162, 27.14012069, 13.04806139,
        6.36776238, 16.80571022, 13.01681605};
#ifndef _WIN32
    if (std::getenv("KR_TEST_NGSPICE")) {
        // Only this fixed deck enters the shell.
        auto* pipe = popen(R"deck(ngspice -n -b <<'END_DECK'
PoC with a matched 6.02 dB pad and a 5 ns cable
Vdrive v 0 dc 0 ac 2
Rsource v in 50
Csource in a 1n
Ra a a1 .2
La a1 a2 .68u
Ca a a2 .30p
Rda a a2 4550
Rb a2 b1 .2
Lb b1 0 22u
Cb a2 0 1.71p
Rpad1 a p 16.6666666666667
Rpad2 p 0 66.6666666666667
Rpad3 p tx 16.6666666666667
Tline tx 0 c 0 Z0=50 TD=5n
Rc c c1 .2
Lc c1 c2 .068u
Cc c c2 .15p
Rdc c c2 4550
Rd c2 d1 .2
Ld d1 0 6.8u
Cd c2 0 .55p
Ccamera c out 2n
Rcamera out load 75
Vreverse load 0 dc 0 ac 0
.control
set numdgt=15
foreach f 1meg 10meg 27meg 100meg 300meg 1g 3g
ac lin 1 $f $f
let il = -db(v(out)*sqrt(50/75))
let rl = -db(v(in)-1)
print il rl
alter @vdrive[acmag]=0
alter @vreverse[acmag]=2
ac lin 1 $f $f
let rr = -db(v(out)-1)
print rr
alter @vdrive[acmag]=2
alter @vreverse[acmag]=0
end
quit
.endc
.end
END_DECK
)deck", "r");
        REQUIRE(pipe != nullptr);
        reference.clear();
        char line[256];
        while (std::fgets(line, sizeof(line), pipe)) {
            std::istringstream input(line);
            input.imbue(std::locale::classic());
            std::string name, equals;
            double db;
            if (input >> name >> equals >> db && equals == "=" && (name == "il" || name == "rl" || name == "rr"))
                reference.push_back(db);
        }
        REQUIRE(pclose(pipe) == 0);
    }
#endif
    REQUIRE(reference.size() == 3 * mhz.size());
    auto m = control();
    m.forward = {1, 3000};
    m.current_a = 0;
    // The test curve has 110 percent of the centre value at zero current.
    m.source = {{choke(m, .68 / 1.1, .30, 4550), choke(m, 22 / 1.1, 1.71)}, 1, 50, false};
    m.camera = {{choke(m, .068 / 1.1, .15, 4550), choke(m, 6.8 / 1.1, .55)}, 2, 75, false};
    m.cable_mhz_db.clear();
    for (double f : mhz) m.cable_mhz_db.emplace_back(f, 20 * std::log10(2.));
    const auto r = audit_poc_choke_ladder(m);
    double max_delta_db = 0;
    std::size_t n = 0;
    for (double f : mhz) {
        const auto it = std::ranges::find(r.forward.sweep, f, &PocPoint::mhz);
        REQUIRE(it != r.forward.sweep.end());
        for (double db : {it->insertion_db, it->return_db, it->reverse_return_db}) {
            const double delta = std::abs(db - reference.at(n++));
            CAPTURE(f, db, delta);
            CHECK(delta < .2);
            max_delta_db = std::max(max_delta_db, delta);
        }
    }
    CAPTURE(max_delta_db);
    CHECK(max_delta_db < .2);
}
} // namespace
