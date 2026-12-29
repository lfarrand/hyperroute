// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/em3d_macromodel.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>

namespace {
using namespace kr;
using C = std::complex<double>;
constexpr double tau = 2 * std::numbers::pi;
constexpr std::string_view pcb = R"((kicad_pcb (version 20260206)
  (layers (0 "F.Cu" signal) (2 "B.Cu" power))
  (setup (stackup
    (layer "F.Cu" (type "copper") (thickness 0.035))
    (layer "dielectric 1" (type "core") (material "FR4")
      (thickness 0.2) (epsilon_r 4.1) (loss_tangent 0.018))
    (layer "B.Cu" (type "copper") (thickness 0.035))))
  (footprint "Fixture" (layer "F.Cu") (at 1 1)
    (property "Reference" "J1")
    (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "A"))
    (pad "2" smd rect (at 1 0) (size 0.4 0.2) (layers "F.Cu") (net "B"))
    (pad "3" smd rect (at 2 0) (size 0.4 0.2) (layers "F.Cu") (net "C"))
    (pad "4" smd rect (at 0 1) (size 0.4 0.2) (layers "F.Cu") (net "GND")))))";

struct Fixture {
    Em3dCutout cutout;
    Em3dModelRequest r;
    Em3dTerminal ground{{"J1", "4"}, "F.Cu", "GND"};

    Fixture() {
        cutout.pads.push_back({"J1", ""});
        cutout.ports = {{"in", {{"J1", "1"}, "F.Cu", "A"}, ground},
                        {"out", {{"J1", "2"}, "F.Cu", "B"}, ground}};
        r.ports = {{{"in", 50}, "J1.1", "J1.4"}, {{"out", 50}, "J1.2", "J1.4"}};
        r.reference_ohm = 50;
        r.field_source = "board <A&B>\n\"1\"";
        r.device_source = "package rev 2";
        r.field_includes_package = false;
        r.device_includes_package = true;
        r.parameters = Em3dParameters::impedance;
        // Two series resistors share a parallel RLC to the return.
        for (int k = 0; k <= 32; ++k) {
            const double hz = k * 2e5;
            const C s(0, tau * hz);
            const C z = s * 1e-6 / (1. + s * 1e-6 / 40. + s * s * 1e-15);
            r.samples.push_back({hz, {{10. + z, z}, {z, 20. + z}}});
        }
    }

    Em3dMacromodel model(std::string_view error = {}) const {
        const auto m = make_em3d_macromodel(pcb, cutout, r);
        INFO(m.json);
        detail::JsonValue root;
        std::string why;
        REQUIRE(detail::StrictJsonParser(m.json).parse(root, why));
        CHECK(root.obj_val.at("verdict").str_val == m.verdict);
        CHECK(m.html.find("&lt;A&amp;B&gt;") != std::string::npos);
        CHECK(m.html.find(m.verdict) != std::string::npos);
        if (!error.empty()) {
            CHECK(m.verdict == "unresolved");
            CHECK(m.diagnostic.find(error) != std::string::npos);
            CHECK(m.subckt.empty());
            CHECK(m.body.empty());
        } else {
            REQUIRE(m.verdict == "resolved");
            CHECK(m.subckt == ".subckt em3d J1.1 J1.4 J1.2" +
                  std::string(r.ports.size() == 3 ? " J1.3" : "") + "\n" + m.body + ".ends em3d\n");
            CHECK(m.passivity_margin.value() >= 0);
        }
        return m;
    }
};

bool live() {
#ifdef _WIN32
    std::size_t n = 0;
    return getenv_s(&n, nullptr, 0, "KR_TEST_NGSPICE") == 0 && n > 1;
#else
    return std::getenv("KR_TEST_NGSPICE") != nullptr;
#endif
}

TEST_CASE_METHOD(Fixture, "Field model preserves a two-port RLC step in SPICE", "[em3d_macromodel]") {
    const auto m = model();
    CHECK(m.order == 2);
    CHECK(m.extra_points == 5 * (r.samples.size() - 1));
    CHECK(*m.max_error < 1e-10);
    CHECK(*m.rms_error < 1e-11);
    CHECK(std::abs(*m.passivity_margin - 10) < 1e-8);
    CHECK(m.json.find("sampled") != std::string::npos);
    const std::string drive =
        "Vg J1.4 0 0\nVdrive in 0 pulse(0 1 50n 5n 5n 10u 20u)\n"
        "Rs in J1.1 15\nRl J1.2 0 50\n.tran 1n 3u\n.probe J1.2\n";
    const std::string reference =
        "Ra J1.1 mid 10\nRb J1.2 mid 20\nRt mid J1.4 40\nLt mid J1.4 1u\nCt mid J1.4 1n\n";
    for (const auto* engine : {"native", "ngspice"}) {
        if (std::string_view(engine) == "ngspice" && !live()) continue;
        SpiceOptions options;
        options.engine = engine;
        const auto direct = simulate_spice(reference + drive, options);
        const auto fit = simulate_spice(m.body + drive, options);
        REQUIRE(direct.passed);
        REQUIRE(fit.passed);
        // ngspice adapts the step independently for each network. Check
        // the union of both time grids so that neither trace hides a peak.
        const SpiceWaveform a(direct.axis, direct.probes.at(0).samples);
        const SpiceWaveform b(fit.axis, fit.probes.at(0).samples);
        CHECK(fit.json == simulate_spice(m.body + drive, options).json);
        double peak = 0, delta = 0;
        for (const auto* axis : {&direct.axis, &fit.axis}) {
            for (double t : *axis) {
                const auto v = a.at(t);
                peak = std::max(peak, std::abs(v));
                delta = std::max(delta, std::abs(b.at(t) - v));
            }
        }
        CAPTURE(engine, delta, peak);
        CHECK(peak > 0.1);
        CHECK(delta < 0.01 * peak);
        CHECK(std::abs(fit.probes[0].samples.back()) < 1e-6);
    }
}

TEST_CASE_METHOD(Fixture, "Three-port Touchstone includes continuation rows and Z0", "[em3d_macromodel]") {
    cutout.ports.push_back({"aux", {{"J1", "3"}, "F.Cu", "C"}, ground});
    r.ports.push_back({{"aux", 50}, "J1.3", "J1.4"});
    r.parameters = Em3dParameters::scattering;
    r.samples.clear();
    std::ostringstream table;
    table.imbue(std::locale::classic());
    table << std::setprecision(17) << "! Port[1] = in\n! Port[2] = out\n! Port[3] = aux\n# MHz S RI R 50\n";
    for (int k = 1; k <= 6; ++k) {
        const C s11 = 0.2 / C(1, k);
        table << k << ' ' << s11.real() << ' ' << s11.imag()
              << " .1 0 .2 0 ! row one\n.1 0 0 0 .3 0\n.2 0 .3 0 0 0\n";
    }
    r.touchstone = table.str();
    const auto m = model();
    CHECK(m.order == 1);
    CHECK(m.extra_points == 25);
    CHECK(*m.rms_error < 1e-12);
    CHECK(m.json.find("rational extrapolation") != std::string::npos);
    // With matched source and loads, V3 is S31 times half the drive.
    const auto result = simulate_spice(m.body + "Vg J1.4 0 0\nVin v 0 ac 2\nRs v J1.1 50\n"
                                       "Ra J1.2 0 50\nRb J1.3 0 50\n.ac lin 6 1meg 6meg\n.probe J1.3");
    for (auto v : result.probes.at(0).samples) CHECK(std::abs(v - 0.2) < 1e-11);
    r.touchstone += "! Port[1] = out\n";
    model("port order");
    r.touchstone = table.str();
    r.touchstone.replace(r.touchstone.find("50"), 2, "75");
    model("Z0");
}

TEST_CASE_METHOD(Fixture, "Touchstone rejects malformed and active data", "[em3d_macromodel]") {
    r.parameters = Em3dParameters::scattering;
    r.samples.clear();
    r.pin_hz = 1e6;
    SECTION("polar pairs") {
        r.touchstone = "# kHz S MA R 50\n0 .2 180 0 0 0 0 .1 -180\n1000 .2 90 0 0 0 0 .1 90\n";
        model();
        r.touchstone = "# GHz S DB R 50\n.001 -20 90 -60 0 -60 0 -20 90\n";
        model();
    }
    SECTION("record") { r.touchstone = "# Hz S RI R 50\n1e6 0 0"; model("Incomplete"); }
    SECTION("short") { r.touchstone = "# Hz S RI R 50\n1e6 1 0 0 0 0 0 1 0"; model("Singular"); }
    SECTION("active") {
        r.touchstone = "# Hz S RI R 50\n1e6 .6 0 -.6 0 -.6 0 .6 0";
        CHECK(model("Non-passive").passivity_margin.value() < 0);
    }
    SECTION("infinite before conversion") {
        r.samples = {{1e6, {{std::numeric_limits<double>::infinity(), 0}, {0, 0}}}};
        model("non-finite");
    }
}

TEST_CASE_METHOD(Fixture, "Admittance model reproduces an RL shunt", "[em3d_macromodel]") {
    r.parameters = Em3dParameters::admittance;
    for (auto& p : r.samples) {
        const auto y = 1. / C(10, tau * p.hz * 1e-6);
        p.s = {{0.02 + y, -y}, {-y, 0.01 + y}};
    }
    const auto m = model();
    CHECK(m.order == 1);
    const std::string ac = "Vg J1.4 0 0\nVin J1.1 0 ac 1\n.ac lin 11 1k 10meg\n.probe J1.2\n";
    const auto a = simulate_spice(m.body + ac);
    const auto b = simulate_spice("Ra J1.1 0 50\nRb J1.2 0 100\nRc J1.1 m 10\nL1 m J1.2 1u\n" + ac);
    for (std::size_t i = 0; i < a.axis.size(); ++i)
        CHECK(std::abs(a.probes.at(0).samples.at(i) - b.probes.at(0).samples.at(i)) < 1e-10);
}

TEST_CASE_METHOD(Fixture, "Pin a coupled loop and reject indefinite matrices", "[em3d_macromodel]") {
    r.pin_hz = 1e6;
    r.samples = {{1e6, {{C(2, 4), C(0.5, -2)}, {C(0.5, -2), C(3, 4)}}}};
    const auto m = model();
    CHECK(m.body.find("Kem3d") != std::string::npos);
    const auto result = simulate_spice(m.body + "Vg J1.4 0 0\nI1 0 J1.1 ac 1\n.ac lin 2 1meg 2meg\n.probe J1.2");
    CHECK(std::abs(result.probes[0].samples[0] - C(0.5, -2)) < 1e-10);
    auto& a = r.samples[0].s;
    a[0][1] = a[1][0] = C(0, 5);
    model("positive definite");
    a[0][1] = a[1][0] = 0;
    a[0][0] = C(0, 4);
    model("positive definite");
    r.pin_hz = 2e6;
    model("Missing pin");
    r.pin_hz = 0;
    model("positive impedance");
}

TEST_CASE_METHOD(Fixture, "Pairwise coupling below unity does not prove passivity", "[em3d_macromodel]") {
    cutout.ports.push_back({"aux", {{"J1", "3"}, "F.Cu", "C"}, ground});
    r.ports.push_back({{"aux", 50}, "J1.3", "J1.4"});
    r.pin_hz = 1e6;
    const C self(1, 1), mutual(0, -0.6);
    r.samples = {{1e6, {{self, mutual, mutual}, {mutual, self, mutual}, {mutual, mutual, self}}}};
    model("positive definite");
}

TEST_CASE_METHOD(Fixture, "Field and device reference planes must agree", "[em3d_macromodel]") {
    SECTION("order") { std::swap(r.ports[0], r.ports[1]); model("mismatch"); }
    SECTION("signals") { std::swap(r.ports[0].signal, r.ports[1].signal); model("mismatch"); }
    SECTION("name") { r.ports[0].reference.name = "IN"; model("mismatch"); }
    SECTION("return") { r.ports[1].return_node = "J1.3"; model("mismatch"); }
    SECTION("board") { cutout.ports[1].return_conductor.net = "wrong"; model("em.port_return"); }
    SECTION("invalid board") {
        const auto m = make_em3d_macromodel("(", cutout, r);
        CHECK(m.verdict == "unresolved");
        CHECK_FALSE(m.diagnostic.empty());
    }
    SECTION("missing") { r.ports.clear(); model("port count"); }
    SECTION("Z0") { r.ports[0].reference.ohm = 75; model("mismatch"); }
    SECTION("package") { r.field_includes_package = true; model("Double-counted"); }
    SECTION("unknown") { r.device_includes_package.reset(); model("provenance"); }
}

TEST_CASE_METHOD(Fixture, "Refuse active samples and uncertified rational extrapolation", "[em3d_macromodel]") {
    SECTION("hidden active mode") {
        r.samples[1].s = {{1, -2}, {-2, 1}};
        model("Non-passive field");
    }
    SECTION("unstable pole with positive real samples") {
        for (auto& p : r.samples) {
            const C z = 2. + 1. / C(-1, p.hz / 1e6);
            p.s = {{z, 0}, {0, z}};
        }
        model("Unstable fitted pole");
    }
    SECTION("negative DC") {
        r.samples.erase(r.samples.begin());
        for (auto& p : r.samples) {
            const C z = 1. - 2. / C(1, p.hz / 1e5);
            p.s = {{z, 0}, {0, z}};
        }
        model("passive fit");
    }
    SECTION("negative infinity limit") {
        for (auto& p : r.samples) {
            const C z = 2. / C(1, p.hz / 1e7) - 1.;
            p.s = {{z, 0}, {0, z}};
        }
        model("passive fit");
    }
    SECTION("active resonance between grid points") {
        for (auto& p : r.samples) {
            const C x(0, p.hz / 2.317e6);
            const C z = 1. - 0.002 * x / (1. + 0.001 * x + x * x);
            p.s = {{z, 0}, {0, z}};
        }
        const auto m = model("passive fit");
        CHECK(*m.passivity_margin > 0);
    }
    SECTION("noisy") { r.samples[5].s[0][0] += 5; model("Fit exceeds"); }
    SECTION("wrong dimensions") { r.samples.back().s[0].clear(); model("matrix size"); }
    SECTION("asymmetric") { r.samples.back().s[1][0] += 1; model("reciprocal"); }
    SECTION("non-finite") { r.samples[0].s[0][0] = std::numeric_limits<double>::infinity(); model("non-finite"); }
    SECTION("order") { r.samples[2].hz = 0; model("increase"); }
}

TEST_CASE_METHOD(Fixture, "Macromodel output ignores the numeric locale and signed zero", "[em3d_macromodel]") {
    const auto a = model();
    struct Comma : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    struct Restore {
        std::locale old;
        ~Restore() { std::locale::global(old); }
    } guard;
    std::locale::global(std::locale(guard.old, new Comma));
    r.samples[0].hz = -0.;
    const auto b = model();
    CHECK(a.json == b.json);
    CHECK(a.html == b.html);
    CHECK(a.subckt == b.subckt);
}

}  // namespace
