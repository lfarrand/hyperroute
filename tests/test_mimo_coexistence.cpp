// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mimo_coexistence.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;
using std::numbers::pi;
using V = RadioVerdict;

MimoRequest mimo(std::size_t n = 2) {
    MimoRequest r;
    r.state = "50 ohm <closed> & bonded";
    r.network = {2.4e9, FdtdMatrix(n, std::vector<std::complex<double>>(n)), 1e-6};
    r.patterns = MimoPatterns{r.state, r.network.hz, true, 3, 4,
                              std::vector(n, std::vector<MimoField>(12, {1, 0}))};
    r.channel.emplace();
    return r;
}

void valid_json(const std::string& json) {
    detail::JsonValue parsed;
    std::string error;
    const bool ok = detail::StrictJsonParser(json).parse(parsed, error);
    INFO(error);
    REQUIRE(ok);
    CHECK(parsed.kind == detail::JsonValue::Kind::Object);
}

CoexistenceRequest gnss() {
    CoexistenceRequest r;
    r.state = "RX <on> & \"TX\"";
    r.receiver = "GNSS L1";
    r.hz = 1575.42e6;
    r.bandwidth_hz = 2e6;
    r.filter_loss_db = 2;
    r.lna_nf_db = 1;
    r.blocker_dbm = -50;
    r.p1db_dbm = -20;
    r.in_band_limit_dbm = -110;
    RadioTransmitter wifi;
    wifi.name = "Wi-Fi";
    wifi.hz = 2.412e9;
    wifi.bandwidth_hz = 20e6;
    wifi.power_dbm = 20;
    wifi.carrier = {30, 35};
    wifi.noise_dbm_hz = -150;
    wifi.noise_path = RadioPath{40, 0};
    r.transmitters.push_back(wifi);
    return r;
}

RadioBudget budget(const CoexistenceReport& report, const std::string& kind) {
    for (const auto& b : report.budgets) if (b.mechanism == kind) return b;
    throw std::logic_error("Missing " + kind);
}
}  // namespace

TEST_CASE("Embedded ECC distinguishes loss, polarisation and phase", "[mimo]") {
    auto r = mimo();
    r.eta_rad = {0.2, 0.8};
    auto out = MimoAnalyzer::analyze(r);
    CHECK(out.pairs[0].ecc.value() == Approx(1).margin(1e-12));
    CHECK(out.meg[0].value() == Approx(0.5));
    CHECK(out.pairs[0].balance == V::pass);
    CHECK(out.pairs[0].spacing == V::unresolved);
    auto& port = r.patterns->ports[1];
    for (auto& f : port) f = {0, {0, 1}};
    out = MimoAnalyzer::analyze(r);
    CHECK(out.pairs[0].ecc == 0);
    r.channel->xpr = 4;
    out = MimoAnalyzer::analyze(r);
    CHECK(out.meg[0].value() == Approx(0.8));
    CHECK(out.meg[1].value() == Approx(0.2));
    CHECK(out.pairs[0].meg_difference_db.value() == Approx(10 * std::log10(4)));
    CHECK(out.pairs[0].balance == V::fail);

    // A common phase and matched attenuation preserve ECC but change MEG.
    for (auto& f : port) f = {{0, 0.5}, 0};
    out = MimoAnalyzer::analyze(r);
    CHECK(out.pairs[0].ecc.value() == Approx(1));
    CHECK(out.pairs[0].balance == V::fail);
    // Three theta rings have solid-angle weights 1:2:1.
    for (std::size_t k = 4; k < 8; ++k) port[k].e_theta *= -1;
    CHECK(MimoAnalyzer::analyze(r).pairs[0].ecc.value() < 1e-28);
    r.channel->density.assign(12, 0);
    r.channel->density[4] = 2;
    CHECK(MimoAnalyzer::analyze(r).pairs[0].ecc.value() == Approx(1));
}

TEST_CASE("Polarisation weights enter the complex overlap and MEG includes the 3 dB boundary", "[mimo]") {
    auto r = mimo();
    auto& ports = r.patterns->ports;
    for (auto& f : ports[0]) f = {1, {0, 1}};
    for (auto& f : ports[1]) f = {1, {0, -1}};
    CHECK(MimoAnalyzer::analyze(r).pairs[0].ecc == 0);
    r.channel->xpr = 3;
    CHECK(MimoAnalyzer::analyze(r).pairs[0].ecc.value() == Approx(0.25));
    for (double difference : {2.999, 3.0, 3.001}) {
        const double a = std::pow(10.0, -difference / 20);
        for (auto& f : ports[1]) f = {a, {0, a}};
        const auto pair = MimoAnalyzer::analyze(r).pairs[0];
        CHECK(pair.meg_difference_db.value() == Approx(difference));
        CHECK(pair.balance == (difference <= 3 ? V::pass : V::fail));
    }
}

TEST_CASE("Crossed and separated half-wave dipoles on a sphere", "[mimo]") {
    auto r = mimo();
    constexpr unsigned nt = 40, np = 80;
    auto& p = *r.patterns;
    p.theta_count = nt;
    p.phi_count = np;
    // Thin half-wave dipoles along z and x. Project the x dipole onto
    // both spherical unit vectors. The midpoint grid avoids the axial nulls.
    auto dipoles = [&](double wavelengths, bool crossed, double measured_s21) {
        for (auto& v : p.ports) v.clear();
        for (unsigned t = 0; t < nt; ++t) {
            const double theta = pi * (t + 0.5) / nt;
            for (unsigned k = 0; k < np; ++k) {
                const double phi = 2 * pi * (k + 0.5) / np;
                const double x = std::sin(theta) * std::cos(phi);
                const double ez = std::cos(pi / 2 * std::cos(theta)) / std::sin(theta);
                const double ex = std::cos(pi / 2 * x) / (1 - x * x);
                p.ports[0].push_back({ez, 0});
                if (crossed)
                    p.ports[1].push_back({ex * std::cos(theta) * std::cos(phi), -ex * std::sin(phi)});
                else
                    p.ports[1].push_back({std::polar(ez, 2 * pi * wavelengths * x), 0});
            }
        }
        r.network.s[0][1] = r.network.s[1][0] = measured_s21;
        return MimoAnalyzer::analyze(r);
    };
    CHECK(dipoles(0, true, 0).pairs[0].ecc.value() < 1e-24);
    const auto near_pair = dipoles(0.15, false, 0.35);
    const auto far_pair = dipoles(0.5, false, 0.1);
    CHECK(near_pair.pairs[0].ecc.value() > 0.6);
    CHECK(far_pair.pairs[0].ecc.value() < 0.1);
    CHECK(near_pair.isolation[0].verdict == V::fail);
    CHECK(far_pair.isolation[0].verdict == V::pass);
}

TEST_CASE("Withhold ECC for stale, missing, incoherent or zero fields", "[mimo]") {
    auto r = mimo();
    SECTION("Even a perfectly matched isolated S matrix cannot prove diversity") {
        r.patterns.reset();
        for (double eta : {0.5, 0.899, 0.90, 1.0}) {
            r.eta_rad = {1, eta};
            const auto out = MimoAnalyzer::analyze(r);
            CHECK_FALSE(out.meg[0]);
            CHECK_FALSE(out.pairs[0].ecc);
            CHECK(out.field_status == (eta < 0.90 ? "lossy_s_only_refused" : "missing_fields"));
            CHECK(out.tarc[0].maximum == 0);
            CHECK(out.json().find("\"ecc\":null") != std::string::npos);
            valid_json(out.json());
        }
    }
    SECTION("Missing channel") { r.channel.reset(); }
    SECTION("Missing phase") { r.patterns->coherent = false; }
    SECTION("Off-port load changed") { r.state = "open load"; }
    SECTION("Shield bond opened") { r.state = "50 ohm, unbonded"; }
    SECTION("Different frequency") { r.patterns->hz += 1; }
    SECTION("Zero received power") {
        for (auto& f : r.patterns->ports[1]) f = {};
        CHECK(MimoAnalyzer::analyze(r).field_status == "zero_norm");
    }
    const auto out = MimoAnalyzer::analyze(r);
    CHECK_FALSE(out.pairs[0].ecc);
    CHECK(out.pairs[0].balance == V::unresolved);
    CHECK(out.isolation[0].verdict == V::pass);
}

TEST_CASE("TARC finds passive-match blind spots for unequal and quadrature drives", "[mimo]") {
    auto r = mimo();
    r.network.s = {{0.2, -0.2}, {-0.2, 0.2}};
    r.drives = {{1, 1}, {1, 0}};
    auto out = MimoAnalyzer::analyze(r);
    CHECK(out.tarc[0].maximum == Approx(0.4));
    CHECK(out.tarc[0].minimum == 0);
    CHECK(out.tarc[0].worst_phase_deg[1] == 180);
    CHECK(out.tarc[0].verdict == V::fail);
    CHECK(out.tarc[1].maximum == Approx(std::sqrt(0.08)));
    CHECK(out.tarc[1].verdict == V::pass);
    r = mimo(4);
    r.phase_steps = 4;
    r.network.s[0] = {0.2, {0, -0.2}, -0.2, {0, 0.2}};
    for (std::size_t j = 1; j < 4; ++j) r.network.s[j][0] = r.network.s[0][j];
    out = MimoAnalyzer::analyze(r);
    CHECK(out.pairs.size() == 6);
    CHECK(out.isolation.size() == 12);
    CHECK(out.tarc[0].maximum == Approx(std::sqrt((0.64 + 0.12) / 4)));
    const std::vector<double> phases{0, 90, 180, 270};
    CHECK(out.tarc[0].worst_phase_deg == phases);
    CHECK(out.json() == MimoAnalyzer::analyze(r).json());
    valid_json(out.json());
}

TEST_CASE("Isolation floor, layout axes, return paths and keepouts stay independent", "[mimo]") {
    auto r = mimo();
    r.min_isolation_db = 60;
    r.network.isolation_floor = 0.002;
    r.layout = {{0, 0, 0}, {12, 0, 180}};
    using Kind = MimoDecoupler::Kind;
    r.decouplers = {{Kind::neutralisation, 0.1, 0.2, true}, {Kind::ground_slot, 1, 1, false},
                    {Kind::parasitic, 2, 1, true}};
    auto out = MimoAnalyzer::analyze(r);
    CHECK(out.isolation[0].verdict == V::unresolved);
    CHECK(out.pairs[0].spacing == V::fail);
    CHECK(out.pairs[0].orthogonal == V::fail);
    CHECK(out.decouplers[0].clearance() == V::fail);
    CHECK(out.decouplers[1].clearance() == V::pass);
    CHECK(out.decouplers[1].return_path() == V::fail);
    CHECK(out.decouplers[2].return_path() == V::pass);
    valid_json(out.json());
    CHECK(out.html().find("&lt;closed&gt; &amp; bonded") != std::string::npos);
    r.layout[1] = {0, 63, -270};
    out = MimoAnalyzer::analyze(r);
    CHECK(out.pairs[0].spacing == V::pass);
    CHECK(out.pairs[0].orthogonal == V::pass);
}

TEST_CASE("Wi-Fi blocker at GNSS L1 needs five more dB of rejection", "[mimo]") {
    auto r = gnss();
    auto out = CoexistenceAuditor::audit(r);
    const auto row = budget(out, "blocker");
    CHECK(row.input_dbm == -45);
    CHECK(row.margin_db == -5);
    CHECK(row.required_isolation_db == 35);
    CHECK(out.verdict == V::fail);
    CHECK(out.system_nf_db == 3);
    CHECK(out.degradation_db.value() == Approx(10 * std::log10(1 + std::pow(10.0, -1.9))));
    valid_json(out.json());
    CHECK(out.json() == CoexistenceAuditor::audit(r).json());
    CHECK(out.html().find("&lt;on&gt; &amp;") != std::string::npos);
    auto& tx = r.transmitters[0];
    tx.carrier.rejection_db += 5;
    CHECK(CoexistenceAuditor::audit(r).verdict == V::pass);
    r.p1db_dbm = -51;
    CHECK(budget(CoexistenceAuditor::audit(r), "blocker").margin_db == -1);
    r.blocker_dbm.reset();
    r.p1db_dbm.reset();
    CHECK(CoexistenceAuditor::audit(r).verdict == V::unresolved);
}

TEST_CASE("In-band TX noise is independent of the carrier coupling budget", "[mimo]") {
    auto r = gnss();
    auto& tx = r.transmitters[0];
    tx.carrier.isolation_db = 80;
    tx.noise_dbm_hz = -131;
    auto out = CoexistenceAuditor::audit(r);
    CHECK(out.degradation_db.value() == Approx(10 * std::log10(2)));
    CHECK(budget(out, "tx_noise").verdict == V::fail);
    CHECK(budget(out, "blocker").verdict == V::pass);
    CHECK(out.verdict == V::fail);
    tx.noise_path.reset();
    out = CoexistenceAuditor::audit(r);
    CHECK_FALSE(out.degradation_db);
    CHECK(out.verdict == V::unresolved);
    valid_json(out.json());
}

TEST_CASE("LTE and sub-GHz harmonics use their own suppression and coupling", "[mimo]") {
    for (unsigned order : {2u, 3u}) {
        auto r = gnss();
        auto& tx = r.transmitters[0];
        tx.name = order == 2 ? "LTE" : "Sub-GHz";
        tx.carrier = {45, 40};
        tx.hz = (r.hz + r.bandwidth_hz / 2) / order + tx.bandwidth_hz / 2;
        const std::string key = "harmonic_" + std::to_string(order);
        CHECK(CoexistenceAuditor::audit(r).verdict == V::unresolved);
        auto& h = tx.harmonics[order - 2];
        h = RadioHarmonic{60, {30, 35}};
        const auto out = CoexistenceAuditor::audit(r);
        CHECK(budget(out, key).input_dbm == -105);
        CHECK(budget(out, key).required_isolation_db == 35);
        CHECK(out.verdict == V::fail);
        h->path.rejection_db += 5;
        CHECK(CoexistenceAuditor::audit(r).verdict == V::pass);
        h.reset();
        tx.hz += 1;
        CHECK(CoexistenceAuditor::audit(r).verdict == V::pass);
    }
}

TEST_CASE("Simultaneous radios aggregate power and exercise the input intercept", "[mimo]") {
    auto r = gnss();
    r.transmitters[0].carrier = {37, 35};
    auto second = r.transmitters[0];
    second.name = "LTE";
    second.hz = 2 * r.transmitters[0].hz - r.hz;
    r.transmitters.push_back(second);
    auto out = CoexistenceAuditor::audit(r);
    CHECK(budget(out, "blocker").verdict == V::pass);
    CHECK(budget(out, "total_blocker").input_dbm.value() == Approx(-52 + 10 * std::log10(2)));
    CHECK(budget(out, "total_blocker").verdict == V::fail);
    CHECK(budget(out, "im3").verdict == V::unresolved);
    CHECK(out.verdict == V::fail);
    r.blocker_dbm = -40;
    r.iip3_dbm = -25;
    out = CoexistenceAuditor::audit(r);
    CHECK(budget(out, "im3").input_dbm == -106);
    CHECK(out.verdict == V::fail);
    r.iip3_dbm = -20;
    CHECK(CoexistenceAuditor::audit(r).verdict == V::pass);
    for (auto& tx : r.transmitters) tx.noise_dbm_hz = -138;
    out = CoexistenceAuditor::audit(r);
    CHECK(budget(out, "tx_noise").verdict == V::pass);
    CHECK(budget(out, "total_noise").verdict == V::fail);
    CHECK(out.verdict == V::fail);
    r.transmitters[1].noise_dbm_hz.reset();
    out = CoexistenceAuditor::audit(r);
    CHECK(budget(out, "total_noise").verdict == V::unresolved);
    CHECK_FALSE(out.degradation_db);
    CHECK(out.verdict == V::unresolved);
    r.transmitters[1].hz = r.hz;
    CHECK(budget(CoexistenceAuditor::audit(r), "co_channel").verdict == V::fail);
}

TEST_CASE("Malformed pattern, network and radio inputs fail closed", "[mimo]") {
    auto r = mimo();
    auto c = gnss();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    SECTION("Invalid weights") { r.channel->density.assign(12, -1); }
    SECTION("Empty incident channel") { r.channel->density.assign(12, 0); }
    SECTION("Wrong sample count") { r.patterns->ports[1].pop_back(); }
    SECTION("Invalid field") { r.patterns->ports[0][0].e_phi = nan; }
    SECTION("Invalid XPR") { r.channel->xpr = -1; }
    SECTION("Invalid grid") { r.patterns->theta_count = 0; }
    SECTION("Invalid efficiency") { r.eta_rad = {0.8, 1.01}; }
    SECTION("Invalid sweep") { r.phase_steps = 1; }
    SECTION("Missing excitation") { r.drives = {{0, 0}}; }
    SECTION("Active common mode") { r.network.s = {{0.6, 0.6}, {0.6, 0.6}}; }
    SECTION("Non-reciprocal matrix") { r.network.s[1][0] = 0.5; }
    SECTION("Bad matrix") { r.network.s[1].clear(); }
    SECTION("Invalid clearance") { r.decouplers = {{MimoDecoupler::Kind::ground_slot, nan, 0, true}}; }
    SECTION("Invalid radio data") {
        c.transmitters[0].carrier.isolation_db = -10;
        CHECK_THROWS_AS(CoexistenceAuditor::audit(c), std::invalid_argument);
        c = gnss();
        c.iip3_dbm = nan;
        CHECK_THROWS_AS(CoexistenceAuditor::audit(c), std::invalid_argument);
        c = gnss();
        c.bandwidth_hz = 0;
        CHECK_THROWS_AS(CoexistenceAuditor::audit(c), std::invalid_argument);
        return;
    }
    CHECK_THROWS_AS(MimoAnalyzer::analyze(r), std::invalid_argument);
}
