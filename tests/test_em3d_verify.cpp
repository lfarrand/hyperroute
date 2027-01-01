// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <locale>
#include <stdexcept>
#include <utility>

#include "kr/board_input.hpp"
#include "kr/em3d_verify.hpp"
#include "strict_json.hpp"

namespace {

using namespace kr;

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

Em3dCutout request() {
    Em3dCutout r;
    r.pads.push_back({"J1", ""});
    const Em3dTerminal ground{{"J1", "4"}, "F.Cu", "GND"};
    r.ports = {{"in", {{"J1", "1"}, "F.Cu", "A"}, ground},
               {"out", {{"J1", "2"}, "F.Cu", "B"}, ground}};
    return r;
}

Em3dRun run(std::uint64_t elements, double metric) {
    Em3dRun r;
    r.solver_version = "synthetic 1";
    r.threads = 2;
    r.runtime_s = 0.5;
    r.elements = elements;
    r.invalid_elements = 0;
    r.metric = metric;
    r.min_dc_resistance_ohm = 0.02;
    r.ports = {{"in", 50}, {"out", 50}};
    r.samples = {{0, {{0, 1}, {1, 0}}}, {1e9, {{0, {0, 0.75}}, {{0, 0.75}, 0}}}};
    return r;
}

using Object = decltype(detail::JsonValue::obj_val);

Object parse(const std::string& data) {
    detail::JsonValue root;
    std::string error;
    const bool ok = detail::StrictJsonParser(data).parse(root, error);
    INFO(error);
    REQUIRE(ok);
    return root.obj_val;
}

struct Fixture {
    Em3dCutout cutout = request();
    Em3dCheck check{"L (nH)", 0.125, 0.001, std::nullopt};
    Em3dRun coarse = run(100, 7);
    Em3dRun fine = run(800, 8);

    Em3dVerification verify(std::string_view diagnostic = {}) const {
        int calls = 0;
        auto solve = [&](std::string_view bytes, Em3dMesh mesh, const Em3dCheck& declared) {
            REQUIRE(bytes == export_em3d_cutout(pcb, cutout));
            REQUIRE(declared.metric == check.metric);
            REQUIRE(mesh == (calls % 2 == 0 ? Em3dMesh::coarse : Em3dMesh::fine));
            ++calls;
            return mesh == Em3dMesh::coarse ? coarse : fine;
        };
        const auto report = verify_em3d(pcb, cutout, check, solve);
        const auto again = verify_em3d(pcb, cutout, check, solve);
        CHECK(calls == 4);
        CHECK(report.json == again.json);
        CHECK(report.html == again.html);
        INFO(report.json);
        const auto obj = parse(report.json);
        CHECK(obj.at("verdict").str_val == report.verdict);
        CHECK(obj.at("diagnostics").arr_val.size() == report.diagnostics.size());
        if (diagnostic.empty()) {
            CHECK(report.verdict == "pass");
            CHECK(report.diagnostics.empty());
            CHECK(report.html.find("pass</h1>") != std::string::npos);
        } else {
            CHECK(report.verdict == "unresolved");
            CHECK_FALSE(report.diagnostics.empty());
            CHECK(report.json.find(diagnostic) != std::string::npos);
            CHECK(report.html.find(diagnostic) != std::string::npos);
            CHECK(report.html.find("unresolved</h1>") != std::string::npos);
        }
        return report;
    }
};

TEST_CASE("3D EM records both meshes and accepts a delta at the declared limit", "[em3d_verify]") {
    Fixture f;
    const auto result = f.verify();
    CHECK(result.relative_delta == 0.125);
    const auto obj = parse(result.json);
    CHECK(obj.at("cutout_sha256").str_val == input_sha256(export_em3d_cutout(pcb, f.cutout)));
    const auto& a = obj.at("coarse").obj_val;
    const auto& b = obj.at("fine").obj_val;
    CHECK(a.at("elements").int_val == 100);
    CHECK(b.at("elements").int_val == 800);
    CHECK(a.at("solver_version").str_val == "synthetic 1");
    CHECK(b.at("threads").int_val == 2);
    CHECK(a.at("runtime_s").num_val == 0.5);
    CHECK(b.at("max_sigma_upper").num_val == 1);
    CHECK(a.at("ports").arr_val.at(1).obj_val.at("ohm").num_val == 50);
    CHECK(a.at("max_reciprocity_error").num_val == 0);
    CHECK(b.at("frequencies_hz").arr_val.at(1).num_val == 1e9);
    f.coarse.metric = 6;
    const auto shifted = f.verify("relative delta 0.25");
    CHECK(shifted.diagnostics.at(0) == "relative delta 0.25 > 0.125");
    CHECK(shifted.html.find("relative delta 0.25 &gt; 0.125") != std::string::npos);
    f.fine.metric = -0.0;
    CHECK_FALSE(f.verify("undefined relative delta").relative_delta);
    f.coarse.metric = 0;
    CHECK(f.verify().relative_delta == 0);
}

TEST_CASE("3D EM limits complex delta S on adjacent adaptive meshes", "[em3d_verify]") {
    Fixture f;
    f.check.delta_s_max = 0.125;
    f.fine.samples.back().s[1][1] = {0, -0.125};
    const auto report = f.verify();
    CHECK(report.max_delta_s == 0.125);
    CHECK(parse(report.json).at("max_delta_s").num_val == 0.125);
    CHECK(parse(report.json).at("delta_s_max").num_val == 0.125);
    // Equal transmission magnitudes can conceal a phase reversal.
    f.fine.samples.back().s = {{0, {0, -0.75}}, {{0, -0.75}, 0}};
    CHECK(f.verify("maximum delta S 1.5").max_delta_s == 1.5);
    f.fine.samples.back().s.back().clear();
    CHECK_FALSE(f.verify("square S matrix").max_delta_s);
}

TEST_CASE("3D EM blocks bad geometry, ports and limits before either launch", "[em3d_verify]") {
    Fixture f;
    int calls = 0;
    auto solve = [&](std::string_view, Em3dMesh, const Em3dCheck&) {
        ++calls;
        return f.fine;
    };
    const auto malformed = verify_em3d("(", f.cutout, f.check, solve);
    CHECK(malformed.verdict == "unresolved");
    CHECK(malformed.diagnostics.at(0).starts_with("cutout: "));
    f.cutout.ports.front().return_conductor.pad.number = "99";
    auto result = verify_em3d(pcb, f.cutout, f.check, solve);
    CHECK(result.diagnostics.at(0) == "cutout: em.port_return_missing");
    CHECK(parse(result.json).at("coarse").kind == detail::JsonValue::Kind::Null);
    f.cutout = request();
    f.cutout.pads.clear();
    CHECK(verify_em3d(pcb, f.cutout, f.check, solve).diagnostics.at(0) == "cutout: em.region_invalid");
    f.cutout = request();
    f.check = {"  ", std::numeric_limits<double>::quiet_NaN(), -1, 1};
    result = verify_em3d(pcb, f.cutout, f.check, solve);
    CHECK(result.diagnostics.size() == 4);
    CHECK(parse(result.json).at("relative_tolerance").kind == detail::JsonValue::Kind::Null);
    f.check = Fixture{}.check;
    for (double limit : {-0.1, 1.0, std::numeric_limits<double>::quiet_NaN()}) {
        f.check.delta_s_max = limit;
        CHECK(verify_em3d(pcb, request(), f.check, solve).diagnostics.at(0) == "invalid delta S limit");
    }
    CHECK(calls == 0);
    CHECK(verify_em3d(pcb, request(), Fixture{}.check, {}).verdict == "unresolved");
}

TEST_CASE("3D EM rejects an incomplete pair and preserves the adapter error", "[em3d_verify]") {
    Fixture f;
    auto solve = [&](std::string_view, Em3dMesh mesh, const Em3dCheck&) {
        if (mesh == Em3dMesh::fine) throw std::runtime_error("bad <mesh> & \"grid\"\n");
        return f.coarse;
    };
    const auto r = verify_em3d(pcb, f.cutout, f.check, solve);
    CHECK(r.verdict == "unresolved");
    CHECK_FALSE(r.relative_delta);
    CHECK(parse(r.json).at("diagnostics").arr_val.at(0).str_val == "fine: bad <mesh> & \"grid\"\n");
    CHECK(r.html.find("bad &lt;mesh&gt; &amp;") != std::string::npos);
    CHECK(r.html.find("<mesh>") == std::string::npos);
}

TEST_CASE("3D EM tests all frequencies and the full complex spectral norm on both meshes", "[em3d_verify]") {
    Fixture f;
    f.fine.samples[1].s[1][0] = 1.25;
    const auto gain = f.verify("passivity failed");
    REQUIRE(gain.diagnostics.size() == 2);
    CHECK(gain.diagnostics[1].starts_with("fine: 1e+09 Hz, passivity failed"));
    f.fine.samples[1].s[1][0] = {0, -0.75};
    const auto asymmetric = f.verify("reciprocity error at ports 2,1");
    REQUIRE(asymmetric.diagnostics.size() == 1);
    CHECK(asymmetric.diagnostics[0].ends_with("1.5 > 0.001"));
    f.fine = run(800, 8);
    // Equal column norms below one, but the difference mode has gain 1.2.
    f.coarse.samples[0].s = {{0.6, -0.6}, {-0.6, 0.6}};
    f.verify("coarse: 0 Hz, passivity failed");
    f.coarse.samples[0].s = {{0, 1}, {1, 0}};
    f.coarse.samples[1].s = {{0.6, {0, 0.6}}, {{0, 0.6}, -0.6}};
    f.verify("passivity failed");
    f.coarse.samples[1].s[1][1] = 0.6;
    f.verify();
    f.coarse.samples[1].s[0][1] = 1e300;
    f.verify("passivity failed, |S[1,2]|");
}

TEST_CASE("3D EM supports one port and a coupled three-port mode", "[em3d_verify]") {
    Fixture f;
    f.cutout.ports.resize(1);
    f.coarse.ports.resize(1);
    f.fine.ports.resize(1);
    f.coarse.samples = f.fine.samples = {{0, {{-1}}}};
    f.verify();
    f.cutout = request();
    f.cutout.ports.push_back({"third", {{"J1", "3"}, "F.Cu", "C"}, f.cutout.ports[0].return_conductor});
    f.coarse.ports = f.fine.ports = {{"in", 50}, {"out", 50}, {"third", 75}};
    f.coarse.samples = f.fine.samples = {{0, {{0.1, 0.2, 0.3}, {0.2, 0, -0.2}, {0.3, -0.2, 0}}}};
    f.verify();
    f.fine.samples[0].s = {{0.4, 0.4, 0.4}, {0.4, 0.4, 0.4}, {0.4, 0.4, 0.4}};
    f.verify("passivity failed");
}

TEST_CASE("3D EM applies the declared tolerance to a complex rank-one mode", "[em3d_verify]") {
    Fixture f;
    // S = 0.875 * v v^T with v = (1, i/2). Its only nonzero singular value is 1.09375.
    f.fine.samples[1].s = {{0.875, {0, 0.4375}}, {{0, 0.4375}, -0.21875}};
    f.check.scattering_tolerance = 0.1;
    const auto audit = parse(f.verify().json).at("fine").obj_val;
    CHECK(std::abs(audit.at("max_sigma_upper").num_val - 1.09375) < 1e-14);
    f.check.scattering_tolerance = 0.09;
    f.verify("passivity failed");
}

TEST_CASE("3D EM requires controlled refinement and complete finite evidence", "[em3d_verify]") {
    Fixture f;
    auto& r = f.fine;
    SECTION("same mesh") { r.elements = 100; f.verify("more elements"); }
    SECTION("empty mesh") { f.coarse.elements = 0; f.verify("empty mesh"); }
    SECTION("inverted") { r.invalid_elements = 4; f.verify("4 invalid elements"); }
    SECTION("missing quality") { r.invalid_elements.reset(); f.verify("missing mesh quality"); }
    SECTION("version") { r.solver_version.clear(); f.verify("solver version changed"); }
    SECTION("threads") { r.threads = 0; f.verify("thread count changed"); }
    SECTION("order") { std::swap(r.ports[0], r.ports[1]); f.verify("port order differs"); }
    SECTION("reference") { r.ports[1].ohm = 75; f.verify("reference impedances changed"); }
    SECTION("invalid reference") { r.ports[0].ohm = 0; f.verify("invalid reference impedance"); }
    SECTION("runtime") { r.runtime_s = -1; f.verify("invalid runtime"); }
    SECTION("metric") { r.metric.reset(); f.verify("missing or non-finite target"); }
    SECTION("nonfinite") { r.metric = std::numeric_limits<double>::infinity(); f.verify("non-finite target"); }
    SECTION("resistance") { r.min_dc_resistance_ohm = -1; f.verify("invalid DC/low-frequency resistance"); }
    SECTION("DC") { r.samples[0].s[0][0] = {0, 0.1}; f.verify("DC imaginary"); }
    SECTION("missing") { r.samples.clear(); f.verify("missing S samples"); }
    SECTION("frequency") { r.samples[1].hz = 2e9; f.verify("frequency grid changed"); }
    SECTION("duplicate") { r.samples[1].hz = 0; f.verify("unordered frequency"); }
    SECTION("negative") { r.samples[0].hz = -1; f.verify("invalid or unordered"); }
    SECTION("ports") { r.samples[0].s.pop_back(); f.verify("square S matrix"); }
    SECTION("ragged") { r.samples[1].s[1].clear(); f.verify("square S matrix"); }
    SECTION("NaN") { r.samples[1].s[1][1] = std::numeric_limits<double>::quiet_NaN(); f.verify("non-finite S"); }
}

TEST_CASE("3D EM checks the full post-drive energy envelope and terminal fraction", "[em3d_verify]") {
    Fixture f;
    f.check.max_end_energy_fraction = 0.01;
    f.coarse.energy = {100, 2, 1};
    f.verify("missing post-drive energy");
    f.fine.energy = {1, 0.001, 0.002};
    f.verify("energy rose");
    f.fine.energy = {1, -1};
    f.verify("invalid or missing post-drive");
    f.fine.energy = {1, 0.02};
    f.verify("end-energy fraction 0.02");
    f.fine.energy = {1, 0.01};
    CHECK(parse(f.verify().json).at("fine").obj_val.at("end_energy_fraction").num_val == 0.01);
    f.check.max_end_energy_fraction.reset();
    f.verify("missing end-energy limit");
}

TEST_CASE("3D EM canonicalizes signed zeros and escapes report data", "[em3d_verify]") {
    Fixture f;
    f.check.metric = "<gain> & \"x\"\\\t";
    f.coarse.metric = f.fine.metric = -0.0;
    f.fine.runtime_s = -0.0;
    f.check.scattering_tolerance = -0.0;
    const auto a = f.verify();
    CHECK(parse(a.json).at("metric").str_val == f.check.metric);
    CHECK(a.html.find("&lt;gain&gt; &amp;") != std::string::npos);
    f.coarse.metric = f.fine.metric = 0;
    f.fine.runtime_s = 0;
    f.check.scattering_tolerance = 0;
    const auto b = f.verify();
    CHECK(a.json == b.json);
    CHECK(a.html == b.html);
}

TEST_CASE("3D EM report bytes do not depend on the global numeric locale", "[em3d_verify]") {
    struct Punctuation : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
        std::string do_grouping() const override { return "\3"; }
    };
    struct Restore {
        std::locale previous;
        ~Restore() { std::locale::global(previous); }
    };
    Fixture f;
    f.fine.elements = 10000;
    const auto a = f.verify();
    const Restore restore{std::locale::global(std::locale(std::locale::classic(), new Punctuation))};
    const auto b = f.verify();
    CHECK(a.json == b.json);
    CHECK(a.html == b.html);
}

}  // namespace
