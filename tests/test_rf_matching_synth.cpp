// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_matching_synth.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Synth = RfMatchingSynthesizer;
using Vna = VnaDeembedder;
using C = std::complex<double>;
constexpr double tau = 2 * std::numbers::pi;
constexpr auto L = MatchPartKind::inductor;
constexpr auto cap = MatchPartKind::capacitor;

RfModel ideal() {
    RfModel m;
    m.q = m.srf_hz = std::numeric_limits<double>::infinity();
    return m;
}

RfMatchRequest request() {
    RfMatchRequest r;
    r.loads = {{1e9, {25, -25}}};
    r.inductor = r.capacitor = ideal();
    r.series = RfSeries::continuous;
    r.topologies = {RfTopology::L};
    return r;
}

VnaSweep load_sweep() {
    return Vna::read("! antenna\n# GHz S RI R 50\r\n1 -.2 -.4 ! feed\n2 .13 .25\n", "feed");
}

VnaSweep fixture() {
    return Vna::read("# MHz S RI R 50\n1000 .15 .05 .7 -.1 .68 0 -.1 0\n"
                     "2000 .11 -.03 .6 -.2 .67 -.1 .1 .08\n", "test", "feed");
}

TEST_CASE("RF Touchstone imports preserve planes, units and complex convention", "[rf_matching]") {
    auto s = load_sweep();
    REQUIRE(s.raw.starts_with("! antenna"));
    REQUIRE(s.bins[1].hz == 2e9);
    REQUIRE(std::abs(Vna::impedance(s)[0].ohm - C(25, -25)) < 1e-12);
    const auto db = Vna::read("# khz s db r 75\n1000 -20 -90\n", "feed");
    REQUIRE(db.reference_ohm == 75);
    REQUIRE(db.bins[0].hz == 1e6);
    REQUIRE(std::abs(db.bins[0].s11 - C(0, -0.1)) < 1e-12);
    const auto ma = Vna::read("# Hz S MA R 50\n1 .5 0\n2 .5 10", "feed");
    REQUIRE(ma.phase_advance);
    REQUIRE_FALSE(fixture().phase_advance);
    for (const auto& text : {"", "1 0 0", "# Hz S RI R -1\n1 0 0", "# X S RI R 50\n1 0 0",
                             "# Hz S RI R 50\n1 0 0 0", "# Hz S RI R 50\n1 0 0\n1 0 0",
                             "# Hz Z MA R 50\n1 1 0", "# Hz S MA R 50\n1 -1 0",
                             "# Hz S RI R 50\n1 2 0", "# Hz S RI R 50\n1 0"}) {
        REQUIRE_THROWS_AS(Vna::read(text, "in"), std::invalid_argument);
    }
    REQUIRE_THROWS(Vna::read("# Hz S RI R 50\n1 .6 0 .6 0 .6 0 .6 0", "a", "b"));
    REQUIRE_THROWS(Vna::impedance(Vna::read("# Hz S RI R 50\n1 .999999999999 0", "a")));
}

TEST_CASE("RF asymmetric fixture removal, phase extension and repeats", "[rf_matching]") {
    auto load = load_sweep();
    for (auto f : {fixture(), Vna::reverse(fixture())}) {
        load.port1 = f.port2;
        auto measured = Vna::embed(load, f);
        REQUIRE(measured.port1 == f.port1);
        REQUIRE(measured.raw.empty());
        const auto& b = f.bins.front();
        const C g = load.bins[0].s11;
        REQUIRE(std::abs(measured.bins[0].s11 - (b.s11 + b.s21 * g * b.s12 / (1. - b.s22 * g))) < 1e-12);
        auto back = Vna::remove(measured, f);
        REQUIRE(Vna::agrees(back, load, 1e-12));
        REQUIRE(Vna::agrees(measured, Vna::embed(back, f), 1e-12));
        auto shifted = Vna::extend(measured, 125e-12, "connector");
        REQUIRE(std::abs(shifted.bins[0].s11 - C(0, 1) * measured.bins[0].s11) < 1e-12);
        REQUIRE(Vna::agrees(Vna::extend(shifted, -125e-12, f.port1), measured, 1e-12));
        back.bins[1].s11 += 0.02;
        REQUIRE_FALSE(Vna::agrees(back, load, 0.01));
        REQUIRE_THROWS(Vna::remove(shifted, f));
        f.bins[0].s21 = 1e-11;
        REQUIRE_THROWS(Vna::remove(measured, f));
        f.bins[0].hz *= 0.99;
        REQUIRE_THROWS(Vna::remove(measured, f));
    }
}

TEST_CASE("RF OSL transfers ideal standards through a lossy error box", "[rf_matching]") {
    auto load = load_sweep();
    auto f = fixture();
    auto standard = [&](double gamma) {
        auto s = load;
        for (auto& b : s.bins) b.s11 = gamma;
        return Vna::embed(s, f);
    };
    auto m = Vna::embed(load, f);
    auto recovered = Vna::osl(m, standard(1), standard(-1), standard(0), "feed");
    REQUIRE(Vna::agrees(load, recovered, 1e-12));
    REQUIRE_THROWS(Vna::osl(m, standard(1), standard(1), standard(0), "feed"));
    REQUIRE_THROWS(Vna::osl(m, standard(1), standard(-1), standard(0), ""));
}

TEST_CASE("RF reciprocal 2x thru splits in ABCD including loss and mismatched ports", "[rf_matching]") {
    // Two 10 ohm series sections or two matched lines with |S21| = 0.8.
    const auto thru = Vna::read("# GHz S RI R 50\n1 .16666666666666666 0 .8333333333333333 0 "
                                ".8333333333333333 0 .16666666666666666 0\n"
                                "2 0 0 0 -.64 0 -.64 0 0", "test", "far");
    auto half = Vna::half_thru(thru, "feed");
    REQUIRE(std::abs(half.bins[0].s11 - 1. / 11) < 1e-12);
    REQUIRE(std::abs(half.bins[0].s21 - 10. / 11) < 1e-12);
    REQUIRE(std::abs(half.bins[1].s21 - std::polar(0.8, -tau / 8)) < 1e-12);
    auto measured = load_sweep();
    measured.port1 = "test";
    measured.bins[0].s11 = (C(35, -25) - 50.) / (C(35, -25) + 50.);
    measured.bins[1].s11 *= C(0, -.64);
    REQUIRE(Vna::agrees(load_sweep(), Vna::remove(measured, half), 1e-12));
    REQUIRE_THROWS(Vna::half_thru(fixture(), "x"));
    REQUIRE_THROWS(Vna::half_thru(Vna::read("# Hz S RI R 50\n1 0 0 -1 0 -1 0 0 0", "a", "b"), "x"));
}

TEST_CASE("RF analytical conjugate match and Smith trajectory include both L orientations", "[rf_matching]") {
    auto r = request();
    for (const auto& load : {RfLoad{2.4e9, 25}, RfLoad{1e9, {25, -25}}, RfLoad{1e9, {90, 10}}}) {
        r.loads = {load};
        for (auto topology : {RfTopology::L, RfTopology::Pi, RfTopology::T}) {
            r.topologies = {topology};
            r.limits.max_gamma = 1e-6;
            const auto result = Synth::synthesize(r);
            REQUIRE(result);
            REQUIRE(result->topology == topology);
            REQUIRE(result->stages.size() == (topology == RfTopology::L ? 2 : 3));
            CAPTURE(load.ohm, topology, result->stages.size());
            REQUIRE(result->worst_gamma < 1e-12);
            REQUIRE(result->minimum_gain > 1 - 1e-12);
            const auto& t = result->traces.front();
            REQUIRE(t.gamma.size() == result->stages.size() + 1);
            C z = load.ohm;
            for (std::size_t k = 0; k < t.gamma.size(); ++k) {
                REQUIRE(std::abs(t.impedance_ohm[k] - z) < 1e-9);
                REQUIRE(std::abs(t.gamma[k] - (z - 50.) / (z + 50.)) < 1e-12);
                if (k == result->stages.size()) break;
                const auto& stage = result->stages[k];
                const C jw(0, tau * load.hz);
                const C part = stage.part.kind == L ? jw * stage.part.value : 1. / (jw * stage.part.value);
                z = stage.site.shunt ? 1. / (1. / z + 1. / part) : z + part;
            }
        }
    }
    r = request();
    auto result = Synth::synthesize(r);
    REQUIRE(result);
    REQUIRE(std::abs(result->stages[0].part.value - 50 / (tau * 1e9)) < 1e-20);
    REQUIRE(std::abs(result->stages[1].part.value - .02 / (tau * 1e9)) < 1e-23);
    r.source_ohm = C(60, 15);
    result = Synth::synthesize(r);
    REQUIRE(result);
    REQUIRE(std::abs(result->traces[0].impedance_ohm.back() - std::conj(r.source_ohm)) < 1e-10);
}

std::vector<MatchStage> population() {
    auto coil = ideal(), c = ideal();
    coil.q = 50;
    c.q = 100;
    return {{{"L1", false}, {"coil", L, 8.2e-9, coil}}, {{"C1", true}, {"chip", cap, 3.3e-12, c}}};
}

TEST_CASE("RF finite Q power balance rejects dissipative false matches", "[rf_matching]") {
    auto r = request();
    auto stages = population();
    auto t = Synth::evaluate(r.loads.front(), 50, stages);
    REQUIRE(std::abs(t.impedance_ohm.back() - C(52.1413, -4.1796)) < .0001);
    REQUIRE(std::abs(std::norm(t.gamma.back()) - .002110) < 1e-6);
    REQUIRE(std::abs(t.transducer_gain - .947960) < 1e-6);
    REQUIRE(std::abs(t.dissipated[0] - .039073) < 1e-6);
    REQUIRE(std::abs(t.dissipated[1] - .010857) < 1e-6);
    REQUIRE(std::abs(t.insertion_loss_db + 10 * std::log10(t.transducer_gain)) < 1e-12);
    stages[0].part.model.q = 2;
    auto lossy = Synth::evaluate(r.loads.front(), 50, stages);
    REQUIRE(lossy.transducer_gain < t.transducer_gain);
    REQUIRE(lossy.insertion_loss_db > t.insertion_loss_db);
    stages.resize(1);
    stages[0].part.model.measured = Vna::read(
        "# GHz S RI R 50\n1 0 0 .316227766016838 0 .316227766016838 0 0 0", "in", "out");
    auto open = Vna::impedance(Vna::read("# GHz S RI R 50\n1 1 0", "feed"));
    auto pad = Synth::evaluate(open[0], 50, stages);
    REQUIRE(std::abs(std::abs(pad.gamma.back()) - 0.1) < 1e-12);
    REQUIRE(std::abs(pad.dissipated[0] - 0.99) < 1e-12);
    REQUIRE(pad.transducer_gain == 0);
    REQUIRE(std::isinf(pad.insertion_loss_db));
    r.stock = {stages.front().part};
    r.limits.max_gamma = 0.2;
    REQUIRE_FALSE(Synth::synthesize(r));
}

TEST_CASE("RF E-series kits search neighbors and both sides of a decade", "[rf_matching]") {
    REQUIRE(Synth::snap(9.9, RfSeries::E24) == 10);
    REQUIRE(Synth::snap(9.8, RfSeries::E96) == 9.76);
    REQUIRE(Synth::snap(1.001, RfSeries::E24) == 1);
    REQUIRE(Synth::snap(2.34, RfSeries::continuous) == 2.34);
    REQUIRE_THROWS(Synth::snap(-1, RfSeries::E96));
    auto r = request();
    r.inductor.q = 50;
    r.capacitor.q = 100;
    for (auto series : {RfSeries::E24, RfSeries::E96}) {
        r.series = series;
        const auto result = Synth::synthesize(r);
        REQUIRE(result);
        REQUIRE(result->worst_gamma < .05);
        REQUIRE(result->minimum_gain > .94);
        for (const auto& stage : result->stages)
            REQUIRE(std::abs(Synth::snap(stage.part.value, series) / stage.part.value - 1) < 1e-12);
    }
    r.loads = {{2.4e9, 25}};
    r.dc_block = r.shunt_inductor = true;
    auto high_pass = Synth::synthesize(r);
    REQUIRE(high_pass);
    REQUIRE(high_pass->stages[0].part.kind == cap);
    REQUIRE(high_pass->stages[1].part.kind == L);
}

TEST_CASE("RF SRF, pad ownership, return and frequency gaps gate populations", "[rf_matching]") {
    auto r = request();
    auto stages = population();
    auto& m = stages[0].part.model;
    for (double srf : {0., 0.9e9, 1e9 / 0.7}) {
        m.srf_hz = srf;
        REQUIRE_THROWS(Synth::evaluate(r.loads[0], 50, stages));
    }
    m.srf_hz = 5e9;
    m.esr_ohm = 0.3;
    stages[1].part.model.esl_h = .3e-9;
    const auto bare = Synth::evaluate(r.loads[0], 50, stages);
    stages[0].site.pad_f = .2e-12;
    stages[1].site.return_h = .2e-9;
    const auto mounted = Synth::evaluate(r.loads[0], 50, stages);
    REQUIRE(std::abs(mounted.gamma.back() - bare.gamma.back()) > .001);
    m.includes_pads = true;
    REQUIRE_THROWS(Synth::evaluate(r.loads[0], 50, stages));
    m.includes_pads = false;
    stages[1].part.model.esl_h = 10e-9;
    REQUIRE_THROWS(Synth::evaluate(r.loads[0], 50, stages));
    r.inductor = {};
    REQUIRE_FALSE(Synth::synthesize(r));
    r.inductor = ideal();
    r.inductor.srf_hz = 1.2e9;
    REQUIRE_FALSE(Synth::synthesize(r));
    r.inductor = ideal();
    r.sites = {{"A", false}, {"B", true, 0, 0, "OTHER"}};
    REQUIRE_FALSE(Synth::synthesize(r));
    r.sites.back().return_net = r.ground;
    r.sites[1].reference = "A";
    REQUIRE_FALSE(Synth::synthesize(r));
    r.sites.clear();
    r.loads.clear();
    REQUIRE_THROWS(Synth::synthesize(r));
}

TEST_CASE("RF SMD two-ports participate in stock search with no second Q penalty", "[rf_matching]") {
    auto r = request();
    auto parts = population();
    r.sites = {parts[0].site, parts[1].site};
    auto& model = parts[0].part.model;
    // A series j50 ohm element in a 50 ohm system.
    model.measured = Vna::read("# GHz S RI R 50\n1 .2 .4 .8 -.4 .8 -.4 .2 .4", "a", "b");
    model.q = 1;
    parts[1].part = {"cap", cap, .02 / (tau * 1e9), ideal()};
    r.stock = {parts[0].part, parts[1].part, {"missing", L, 1e-9, {}}};
    r.limits.max_gamma = 1e-6;
    auto result = Synth::synthesize(r);
    REQUIRE(result);
    REQUIRE(result->stages[0].part.id == "coil");
    REQUIRE(result->stages[1].part.id == "cap");
    REQUIRE(result->minimum_gain > 1 - 1e-12);
    parts[0].site.shunt = true;
    auto t = Synth::evaluate({1e9, 50}, 50, {parts[0]});
    REQUIRE(std::abs(t.impedance_ohm.back() - C(25, 25)) < 1e-10);
    r.loads.push_back({1.2e9, {25, -25}});
    REQUIRE_FALSE(Synth::synthesize(r));
    REQUIRE_THROWS(Synth::evaluate(r.loads.back(), 50, parts));
}

TEST_CASE("RF two-band dispersive sweeps select a single optimum Pi or T population", "[rf_matching]") {
    for (auto topology : {RfTopology::Pi, RfTopology::T}) {
        auto r = request();
        r.topologies = {topology};
        const bool pi = topology == RfTopology::Pi;
        r.sites = {{"M1", pi}, {"M2", !pi}, {"M3", pi}};
        r.stock = {{"a", L, 3.3e-9, ideal()}, {"b", cap, 1.8e-12, ideal()}, {"c", L, 2.2e-9, ideal()}};
        std::ostringstream data;
        data << std::setprecision(17) << "# GHz S RI R 50\n";
        for (double f : {0.9, 1.8}) {
            C z = 50;
            for (int k : {2, 1, 0}) {
                const C jw(0, tau * f * 1e9);
                const auto& part = r.stock[k];
                C x = part.kind == L ? jw * part.value : 1. / (jw * part.value);
                z = r.sites[k].shunt ? 1. / (1. / z - 1. / x) : z - x;
            }
            const C g = (z - 50.) / (z + 50.);
            data << f << ' ' << g.real() << ' ' << g.imag() << '\n';
        }
        r.loads = Vna::impedance(Vna::read(data.str(), "feed"));
        auto result = Synth::synthesize(r);
        REQUIRE(result);
        REQUIRE(result->traces.size() == 2);
        REQUIRE(result->worst_gamma < 1e-12);
        for (std::size_t i = 0; i < 3; ++i) REQUIRE(result->stages[i].part.id == r.stock[i].id);
        // Perturb a repeat and compare with an independent enumeration.
        r.loads.push_back({1.8e9, r.loads.back().ohm + C(2, 3)});
        double optimum = 1;
        for (const auto& a : r.stock)
            for (const auto& b : r.stock)
                for (const auto& c : r.stock) {
                    std::vector<MatchStage> s{{r.sites[0], a}, {r.sites[1], b}, {r.sites[2], c}};
                    double worst = 0;
                    for (const auto& load : r.loads)
                        worst = std::max(worst, std::abs(Synth::evaluate(load, 50, s).gamma.back()));
                    optimum = std::min(optimum, worst);
                }
        result = Synth::synthesize(r);
        REQUIRE(result);
        REQUIRE(std::abs(result->worst_gamma - optimum) < 1e-12);
        r.limits.max_gamma = optimum / 2;
        REQUIRE_FALSE(Synth::synthesize(r));
    }
}

TEST_CASE("RF uniform trials repeat, cover corners and respect tracking groups", "[rf_matching]") {
    auto r = request();
    auto stages = population();
    stages[0].part.model.tolerance = 0.05;
    stages[1].part.model.absolute_tolerance = .05e-12;
    r.limits.max_gamma = 0.05;
    const auto report = Synth::sensitivity(r, stages, 512, 73);
    const auto repeat = Synth::sensitivity(r, stages, 512, 73);
    REQUIRE(report.passed == repeat.passed);
    REQUIRE(report.worst_loss_db == repeat.worst_loss_db);
    REQUIRE(report.worst_gamma == repeat.worst_gamma);
    REQUIRE(report.corners == 4);
    REQUIRE(report.failed_corners > 0);
    REQUIRE(report.yield > 0);
    REQUIRE(report.yield < 1);
    REQUIRE(report.yield == static_cast<double>(report.passed) / 512);
    REQUIRE(report.passed != Synth::sensitivity(r, stages, 512, 11).passed);
    for (double i : {-1., 1.}) {
        for (double j : {-1., 1.}) {
            auto corner = stages;
            corner[0].part.value *= 1 + .05 * i;
            corner[1].part.value += j * .05e-12;
            const auto t = Synth::evaluate(r.loads.front(), 50, corner);
            REQUIRE(report.worst_gamma + 1e-12 >= std::abs(t.gamma.back()));
            REQUIRE(report.worst_loss_db + 1e-12 >= t.insertion_loss_db);
        }
    }
    for (auto& stage : stages) stage.part.model.tolerance_group = "lot";
    REQUIRE(Synth::sensitivity(r, stages, 16, 73).corners == 2);
    REQUIRE_THROWS(Synth::sensitivity(r, stages, 0, 0));
    stages[0].part.model.tolerance = 1;
    REQUIRE_THROWS(Synth::sensitivity(r, stages, 16, 73));
}

TEST_CASE("RF patch JSON keeps fitted references and SI values synchronized", "[rf_matching]") {
    auto r = request();
    auto stages = population();
    r.sites = {stages[0].site, stages[1].site};
    r.stock = {stages[0].part, stages[1].part};
    r.stock[0].id = "coil\\test\"1";
    auto result = Synth::synthesize(r);
    REQUIRE(result);
    const auto json = result->patch_json();
    REQUIRE(json == Synth::synthesize(r)->patch_json());
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    const auto& edits = root.obj_val.at("edits").arr_val;
    REQUIRE(edits.size() == 2);
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const auto& fields = edits[i].obj_val;
        const auto& stage = result->stages[i];
        REQUIRE(fields.at("reference").str_val == stage.site.reference);
        REQUIRE(fields.at("bom").obj_val.at("part").str_val == stage.part.id);
        REQUIRE(fields.at("bom").obj_val.at("value_si").num_val == stage.part.value);
        REQUIRE(fields.at("schematic").obj_val.at("value_si").num_val == stage.part.value);
    }
    REQUIRE(edits[1].obj_val.at("pcb").obj_val.at("return").str_val == r.ground);
    result->stages[0].part.id = "invalid\n";
    REQUIRE_THROWS(result->patch_json());
}

TEST_CASE("RF dense wideband optimization respects all bins and beats the bare load", "[rf_matching]") {
    auto r = request();
    r.series = RfSeries::E24;
    r.inductor.q = 50;
    r.capacitor.q = 100;
    r.loads.clear();
    for (int i = -10; i <= 10; ++i)
        r.loads.push_back({1e9 + i * 1e6, C(25, -25 + .1 * i)});
    r.limits.max_gamma = .1;
    auto match = Synth::synthesize(r);
    REQUIRE(match);
    REQUIRE(match->traces.size() == r.loads.size());
    REQUIRE(match->minimum_gain > .93);
    REQUIRE(match->worst_gamma < .1);
    r.loads[3].ohm = 1.;  // Between optimization seeds.
    REQUIRE_FALSE(Synth::synthesize(r));
    r.loads[3].ohm = 0;
    REQUIRE_FALSE(Synth::synthesize(r));
    r.inductor.measured = fixture();
    REQUIRE_THROWS(Synth::synthesize(r));
}

TEST_CASE("RF a nearly matched series resistance cannot win on return loss alone", "[rf_matching]") {
    auto r = request();
    r.loads = {{1e9, 40}};
    r.sites = {{"A", false}, {"B", true}};
    auto resistor = ideal();
    resistor.esr_ohm = 10;
    r.stock = {{"lead", L, 1e-15, resistor}, {"land", cap, 1e-18, ideal()}};
    const auto t = Synth::evaluate(r.loads[0], 50, {{r.sites[0], r.stock[0]}, {r.sites[1], r.stock[1]}});
    REQUIRE(std::abs(t.gamma.back()) < 1e-6);
    REQUIRE(t.transducer_gain > r.limits.min_gain);
    REQUIRE(t.transducer_gain < .81);
    r.limits.max_gamma = 1e-6;
    REQUIRE_FALSE(Synth::synthesize(r));
}
}  // namespace
