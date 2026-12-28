// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/mlcc_impedance.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <numbers>
#include <sstream>
#include <type_traits>

namespace {
using namespace kr;
using Catch::Approx;
using Z = std::complex<double>;
constexpr double tau = 2*std::numbers::pi;
const MlccCondition condition{"A", 3.3, 25, 0.01};

MlccMeasurement setup() {
    MlccMeasurement m;
    m.condition = condition;
    m.plane = MlccPlane::PartTerminals;
    m.fixture = MlccFixture::Removed;
    m.source = "Analytic reference";
    m.max_frequency_ratio = 2;
    m.uncertainty_ohm = 0.0001;
    return m;
}

MlccTable load(const std::string& data, const MlccMeasurement& m = setup()) {
    std::istringstream stream(data);
    return MlccTable::read(stream, m);
}

TEST_CASE("Use terminal data only at the specified condition and inside the band", "[item555]") {
    const std::string rows = "! Hz R X\n100 1 -3\n200 3 1 ! end\n";
    auto m = setup();
    auto t = load(rows);
    CHECK(t.at(100, condition) == Z(1,-3));
    CHECK(t.at(200, condition) == Z(3,1));
    CHECK(std::abs(t.at(std::sqrt(20000.), condition)-Z(2,-1)) < 1e-14);
    for (const auto& c : std::vector<MlccCondition>{{"B",3.3,25,0.01}, {"A",3,25,0.01},
                                                    {"A",3.3,26,0.01}, {"A",3.3,25,0.02}})
        CHECK_THROWS_AS(t.at(150, c), std::invalid_argument);
    for (double hz : {99., 201., std::numeric_limits<double>::quiet_NaN()})
        CHECK_THROWS_AS(t.at(hz, condition), std::invalid_argument);
    for (const auto* bad : {"", "1 0 0", "0 1 2\n1 1 1", "1 -1 0\n2 1 0", "1 1 2\n1 1 2",
                            "2 0 0\n1 0 0", "1 0 0\n3 0 0", "1 nan 0\n2 0 1", "1 0 0 extra\n2 1 0",
                            "1 0 0\n2 0", "1 0 0\n2 0 1e999"})
        CHECK_THROWS_AS(load(bad), std::invalid_argument);
    for (auto plane : {MlccPlane::Unknown, MlccPlane::Assembly}) {
        m.plane = plane;
        CHECK_THROWS_AS(load(rows, m), std::invalid_argument);
    }
    m = setup();
    for (auto fixture : {MlccFixture::Included, MlccFixture::Unknown}) {
        m.fixture = fixture;
        CHECK_THROWS_AS(load(rows, m), std::invalid_argument);
    }
    m.fixture = MlccFixture::Direct;
    CHECK(load(rows, m).samples().size() == 2);
    m.uncertainty_ohm = -1;
    CHECK_THROWS_AS(load(rows, m), std::invalid_argument);
    m = setup();
    m.condition.ac_rms_v = 0;
    CHECK_THROWS_AS(load(rows, m), std::invalid_argument);
    static_assert(!std::is_convertible_v<MlccTable, PdnPinNetwork>);
    static_assert(!std::is_invocable_v<decltype(audit_pdn_cavity), const KiCadPcb&, PdnCavityRequest,
                                      PdnImpedanceOptions, MlccTable>);
}

TEST_CASE("Convert calibrated Touchstone data at the capacitor terminals", "[item555]") {
    auto m = setup();
    m.calibrated = true;
    m.z0_ohm = 50;
    const Z z(0.12, -0.31);
    for (auto format : {MlccFormat::ReflectionS11, MlccFormat::ShuntS21, MlccFormat::SeriesS21}) {
        m.format = format;
        m.port_order = format == MlccFormat::ReflectionS11 ? "11" : "11 21 12 22";
        std::ostringstream data;
        data << std::setprecision(17) << "# MHz S RI R 50\n";
        const auto s = format == MlccFormat::ReflectionS11 ? (z-50.)/(z+50.) :
                       format == MlccFormat::ShuntS21 ? 2.*z/(50.+2.*z) : 100./(100.+z);
        for (int i : {1,2}) {
            data << i;
            if (format != MlccFormat::ReflectionS11) data << " 0 0";
            data << ' ' << s.real() << ' ' << s.imag();
            if (format != MlccFormat::ReflectionS11) data << " 0 0 0 0";
            data << '\n';
        }
        const auto t = load(data.str(), m);
        CHECK(std::abs(t.at(1.5e6, condition) - z) < 1e-12);
        CHECK(t.measurement().port_order == m.port_order);
        CHECK(t.measurement().z0_ohm == 50);
        m.port_order = "11 12 21 22";
        CHECK_THROWS_AS(load(data.str(), m), std::invalid_argument);
    }
    m.format = MlccFormat::ShuntS21;
    m.port_order = "11 21 12 22";
    CHECK_THROWS_AS(load("# Hz S RI R 50\n1 0 0 1 0 0 0 0 0",m), std::invalid_argument);
    m.format = MlccFormat::SeriesS21;
    CHECK_THROWS_AS(load("# Hz S RI R 50\n1 0 0 0 0 0 0 0 0",m), std::invalid_argument);
    m.format = MlccFormat::ReflectionS11;
    m.port_order = "11";
    CHECK(load("# kHz S MA R 50\n1 0.5 0\n2 0.5 0",m).at(1000,condition).real() == Approx(150));
    CHECK(load("# GHz S DB R 50\n1 -20 0\n2 -20 0",m).at(1e9,condition).real() == Approx(550./9));
    for (auto bad : {"1 0 0\n2 0 0", "# Hz S RI R 50\n1 1 0", "# Hz S RI R 75\n1 0 0\n2 0 0",
                     "# Hz S MA R 50\n1 -1 0", "# Hz S RI R 50\n1 1.2 0", "# m S RI R 50\n1 0 0"})
        CHECK_THROWS_AS(load(bad,m), std::invalid_argument);
    m.calibrated = false;
    CHECK_THROWS_AS(load("# Hz S RI R 50\n1 0 0\n2 0 0",m), std::invalid_argument);
}

PdnPinNetwork network() {
    PdnPinNetwork net;
    net.vrm.enabled = false;
    auto& c = net.capacitors.emplace_back();
    c.reference = "C1";
    c.effective_capacitance_f = 1e-6;
    c.esr_ohm = 0.004;
    c.esl_h = 0.6e-9;
    c.mount_r_ohm = 0.002;
    c.mount_l_h = 0.3e-9;
    c.path_r_ohm = 0.001;
    c.path_l_h = 0.1e-9;
    return net;
}

TEST_CASE("Remove the fixture before adding the board mount and path once", "[item555]") {
    auto net = network();
    auto m = setup();
    m.fixture = MlccFixture::Included;
    CHECK_THROWS_AS(load("1e6 .012 -.1\n2e6 .012 .1",m), std::invalid_argument);
    m.fixture = MlccFixture::Removed;
    auto table = load("1e6 .01 -.1\n2e6 .01 .1",m);
    MlccAcRequest q{"C1",condition,1e6,2e6,std::nullopt,{}};
    auto sweep = sweep_mlcc_pin(net,table,q);
    const auto& first = sweep.points.front();
    CHECK(std::abs(first.z - Z(.013, -.1 + tau*1e6*.4e-9)) < 1e-14);
    CHECK(first.currents_a.at("C1") == Z(1,0));
    CHECK(first.rlc_z == evaluate_pdn_network_impedance(net,1e6));
    CHECK_FALSE(sweep.table_improves_estimate);
    q.target_ohm = std::abs(first.z) + .00005;
    CHECK(sweep_mlcc_pin(net,table,q).points.front().target == MlccTarget::Uncertain);
    q.target_ohm = std::abs(first.z);
    CHECK(sweep_mlcc_pin(net,table,q).crossings.front().hz == 1e6);
    q.withheld = {{1e6,{1,0}}};
    CHECK_THROWS_AS(sweep_mlcc_pin(net,table,q), std::invalid_argument);
    q.withheld = {{1.1e6,{0,0}}};
    CHECK_THROWS_AS(sweep_mlcc_pin(net,table,q), std::invalid_argument);
    q.withheld.clear();
    q.max_hz = 2.1e6;
    CHECK_THROWS_AS(sweep_mlcc_pin(net,table,q), std::invalid_argument);
    q.max_hz = 2e6;
    q.reference = "C2";
    CHECK_THROWS_AS(sweep_mlcc_pin(net,table,q), std::invalid_argument);
    net.capacitors.push_back(net.capacitors.front());
    CHECK_THROWS_AS(sweep_mlcc_pin(net,table,q), std::invalid_argument);
}

TEST_CASE("Retain a better RLC estimate at independent frequencies", "[item555]") {
    auto net = network();
    MlccAcRequest q{"C1",condition,1e6,1e7,std::nullopt,{}};
    std::ostringstream data;
    data << std::setprecision(17);
    for (int i = 0; i <= 100; ++i) {
        const double f = 1e6*std::pow(10., i/100.);
        const double w = tau*f;
        const Z z(.004, w*.6e-9 - 1/(w*1e-6));
        if (i%2 == 0) data << f << ' ' << z.real() << ' ' << z.imag() << '\n';
        else q.withheld.push_back({f,z});
    }
    const auto result = sweep_mlcc_pin(net,load(data.str()),q);
    CHECK(result.max_table_relative < .02);
    CHECK(result.max_rlc_relative < 1e-14);
    CHECK_FALSE(result.table_improves_estimate);
}

// A series RLC and a second loss branch (R in parallel with C).
Z reference(double w) {
    return Z(.004, w*.6e-9 - 1/(w*1e-6)) + 1./Z(1/.018, w*1e-6);
}

TEST_CASE("Two unequal capacitors retain the rail peak and both target crossings", "[item555]") {
    auto net = network();
    auto& c = net.capacitors.emplace_back();
    c.reference = "C2";
    c.effective_capacitance_f = 22e-9;
    c.esr_ohm = .008;
    c.esl_h = .45e-9;
    MlccAcRequest q{"C1",condition,1e6,1e8,.4,{}};
    std::ostringstream data;
    data << std::setprecision(17);
    for (int i = 0; i <= 400; ++i) {
        const double f = 1e6*std::pow(10., i/200.);
        const auto z = reference(tau*f);
        if (i%2 == 0) data << f << ' ' << z.real() << ' ' << z.imag() << '\n';
        else q.withheld.push_back({f,z});
    }
    auto table = load(data.str());
    const auto sweep = sweep_mlcc_pin(net,table,q);
    REQUIRE(sweep.errors.size() == 200);
    CHECK(sweep.max_table_relative <= .02);
    CHECK(sweep.max_rlc_relative > .1);
    CHECK(sweep.table_improves_estimate);
    double max_z = 0, peak_hz = 0;
    for (int i = 0; i <= 20000; ++i) {
        const double f = 1e6*std::pow(10., i/10000.);
        const double w = tau*f;
        const auto a = reference(w) + Z(.003, w*.4e-9);
        const Z b(.008, w*.45e-9 - 1/(w*22e-9));
        const double z = std::abs(a*b/(a+b));
        if (z > max_z) { max_z = z; peak_hz = f; }
    }
    REQUIRE_FALSE(sweep.peaks.empty());
    const auto& p = *std::max_element(sweep.peaks.begin(), sweep.peaks.end(),
                                      [](const auto& x, const auto& y) { return std::abs(x.z) < std::abs(y.z); });
    CHECK(p.hz == Approx(peak_hz).epsilon(.02));
    CHECK(std::abs(p.z) == Approx(max_z).epsilon(.05));
    CHECK(std::abs(p.currents_a.at("C1") + p.currents_a.at("C2") - 1.) < 1e-12);
    const Z mounted = table.at(p.hz,condition) + Z(.003,tau*p.hz*.4e-9);
    CHECK(std::abs(p.z/mounted - p.currents_a.at("C1")) < 1e-12);
    CHECK(p.dominant_capacitor == (std::abs(p.currents_a.at("C1")) > std::abs(p.currents_a.at("C2")) ? "C1" : "C2"));
    REQUIRE(sweep.crossings.size() == 2);
    CHECK(sweep.crossings.front().hz < p.hz);
    CHECK(sweep.crossings.back().hz > p.hz);
    for (const auto& crossing : sweep.crossings) {
        CHECK(std::abs(crossing.z) == Approx(.4));
        CHECK(crossing.target == MlccTarget::Uncertain);
        CHECK(crossing.uncertainty_ohm > 0);
        CHECK(std::isfinite(crossing.uncertainty_ohm));
    }
    net.vrm.enabled = true;
    net.plane_capacitance_f = 1e-9;
    net.pin_series_l_h = 1e-10;
    auto m = setup();
    m.uncertainty_ohm = 10;
    const auto uncertain = sweep_mlcc_pin(net,load(data.str(),m),q);
    CHECK(std::isinf(uncertain.points.front().uncertainty_ohm));
    CHECK(uncertain.points.front().target == MlccTarget::Uncertain);
}

TEST_CASE("Use the cavity ports for measured AC data only", "[item555]") {
    std::ifstream board(KR_SOURCE_DIR "/tests/fixtures/pdn_cavity/rail.kicad_pcb");
    REQUIRE(board.good());
    std::ostringstream content;
    content << board.rdbuf();
    const auto pcb = read_kicad_pcb(content.str());
    auto ports = parse_pdn_cavity("+3V3=U1.1:U2.1:1500:10:50:3.135:3.465");
    PdnImpedanceOptions options;
    options.rail_targets.push_back({"+3V3",3.3,.05,2,.01,5e-9});
    auto report = audit_pdn_impedance(pcb,options);
    const auto& rail = report.rails.at(0);
    const auto& cap = rail.capacitors.at(0);
    const double f = ports.f_max_hz;
    std::ostringstream data;
    data << std::setprecision(17) << f/2 << " 0.1 0\n" << f << ' ' << cap.esr_ohm << ' '
         << tau*f*cap.esl_h - 1/(tau*f*cap.effective_capacitance_f) << '\n';
    auto t = load(data.str());
    MlccAcRequest q{"C1",condition,f/2,f,std::nullopt,{}};
    const auto measured = sweep_mlcc_cavity(pcb,ports,rail,t,q);
    const auto& end = measured.points.back();
    REQUIRE(end.z21);
    CHECK(std::abs(end.z - end.rlc_z) < 1e-10);
    CHECK(std::abs(measured.points.front().z - measured.points.front().rlc_z) > 1e-8);
    CHECK(end.dominant_capacitor == "C1");
    CHECK_FALSE(end.mode.empty());
    CHECK(end.target != MlccTarget::None);
    CHECK(end.uncertainty_ohm > 0);
    auto wrong = rail;
    wrong.rail_voltage_v = 1.8;
    CHECK_THROWS_AS(sweep_mlcc_cavity(pcb,ports,wrong,t,q), std::runtime_error);
    const auto original = audit_pdn_cavity(pcb,ports,options,report);
    REQUIRE(original.ac);
    CHECK(std::abs(original.ac->sweep.back().z11-end.rlc_z) < 1e-10);
    CHECK(std::abs(original.ac->sweep.back().z21-*end.z21) < 1e-10);
    CHECK(original.ac->sweep.front().hz == 0);
    REQUIRE(original.step);
    CHECK(original.step->deck.find("Analytic reference") == std::string::npos);
}
}  // namespace
