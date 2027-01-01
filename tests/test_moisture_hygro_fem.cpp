// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/moisture_hygro_fem.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/msl_reflow_audit.hpp"
#include "kr/multiphysics_materials.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace {
using namespace kr;
using namespace kr::fem;
constexpr double pi = std::numbers::pi;

MultiphysicsMaterial polymer(double saturation = 1, double beta = .001) {
    MultiphysicsMaterial a{"cured", "Synthetic slab", "AGPL-3.0-or-later", {}};
    a.properties["D_m"] = {"m^2/s", {358.15, 398.15}, {}, {1e-6, 2e-6}};
    a.properties["C_sat"] = {"kg/m^3", {}, {}, {saturation}};
    a.properties["beta_m"] = {"m^3/kg", {}, {}, {beta}};
    return a;
}

Sorption selected(const MultiphysicsMaterial& a) {
    Sorption s;
    s.record = select_material(a, {});
    return s;
}

size_t node(const Mesh& mesh, double x, double y) {
    auto it = std::find(mesh.points.begin(), mesh.points.end(), Vec{x, y, 0});
    REQUIRE(it != mesh.points.end());
    return size_t(it - mesh.points.begin());
}

Moisture slab(int cells = 8, double ratio = 10) {
    Moisture m;
    m.mesh = stack(2, {{1, 0}}, cells, 1);
    for (auto& e : m.mesh.cells)
        if (m.mesh.points[e.nodes.front()][0] >= 1)
            e.material = 1;
    m.materials = {selected(polymer()), selected(polymer(ratio))};
    const auto face = std::vector<size_t>{node(m.mesh, 0, 0), node(m.mesh, 0, 1)};
    m.schedule = {{85, .5, 200, {{face, Exposure::saturation, .85}}},
                  {85, .1, 10, {{face, Exposure::sealed}}},
                  {125, 1, 100, {{face, Exposure::transfer, 0, 10}}}};
    m.bdf2 = true;
    return m;
}

// Crank slab of length 2 with one sealed end. For the two equal layers,
// matching wetness and flux gives tan(k)^2 = 1 / ratio. The eigenfunction
// is sin(k*x) on the left and tan(k)*cos(k*(2-x)) on the right.
double exact_mass(double ratio, double t) {
    double mass = 1 + ratio;
    if (ratio == 1) {
        for (int n = 0; n < 20; ++n) {
            double k = (2 * n + 1) * pi / 4;
            mass -= std::exp(-t * k * k) / (k * k);
        }
    } else {
        for (int n = -10; n <= 10; ++n) {
            double k = std::atan(1 / std::sqrt(ratio)) + n * pi;
            mass -= std::exp(-t * k * k) / (k * k);
        }
    }
    return .85 * mass;
}

TEST_CASE("943 checks Crank uptake and both sides of a material interface", "[moisture943]") {
    for (double ratio : {1., 10.}) {
        constexpr int cells = 128;
        auto m = slab(cells, ratio);
        auto r = diffuse(m);
        INFO(r.unassessed);
        REQUIRE(r.history.size() == 310);
        REQUIRE(r.interface_nodes.size() == 2);
        CHECK(r.properties[0][0].source == "Synthetic slab");
        CHECK(r.properties[0][0].diffusivity_mm2_s == 1);
        CHECK(r.properties[2][0].diffusivity_mm2_s == 2);
        auto& soak = r.history[199];
        double error = std::abs(soak.mass / exact_mass(ratio, .5) - 1);
        double drift = std::abs(r.history[209].mass / soak.mass - 1);
        double balance = 0;
        for (auto& u : r.history) {
            balance = std::max(balance, std::abs((u.mass - r.initial_mass - u.exchange) / u.mass));
            REQUIRE(std::all_of(u.wetness.begin(), u.wetness.end(),
                                [](double w) { return w >= 0 && w <= 1 + 1e-9; }));
            REQUIRE(u.peak_interface_w ==
                    std::max(u.wetness[r.interface_nodes[0]], u.wetness[r.interface_nodes[1]]));
        }
        CAPTURE(ratio, error, drift, balance, soak.mass, r.history.back().mass);
        CHECK(error < .005);
        CHECK(drift < .001);
        CHECK(balance < .002);
        CHECK(r.history.back().mass < soak.mass);

        // Sample the two concentrations at the same node, in different cells.
        for (auto id : r.interface_nodes) {
            std::array<double, 2> c{};
            size_t i = 0;
            for (const auto& e : m.mesh.cells)
                for (auto x : e.nodes) {
                    if (x == id)
                        c[e.material] = soak.concentration[i];
                    ++i;
                }
            CHECK(c[0] > 0);
            CHECK(c[1] == ratio * c[0]);
        }

        // Independent one-sided, second-order slopes of the mean wetness.
        constexpr double h = 2. / cells;
        auto mean = [&](int i) {
            double x = 1 + i * h;
            return .5 * (soak.wetness[node(m.mesh, x, 0)] + soak.wetness[node(m.mesh, x, 1)]);
        };
        double left = (-3 * mean(0) + 4 * mean(-1) - mean(-2)) / (2 * h);
        double right = ratio * (3 * mean(0) - 4 * mean(1) + mean(2)) / (2 * h);
        double flux_error = std::abs(left / right - 1);
        CAPTURE(left, right, flux_error);
        CHECK(left > 0);
        CHECK(flux_error < .005);
    }
}

TEST_CASE("943 preserves water when the saturation changes between stages", "[moisture943]") {
    auto m = slab();
    auto a = polymer();
    a.properties["C_sat"] = {"kg/m^3", {358.15, 398.15}, {}, {1, 2}};
    m.materials = {selected(a), selected(a)};
    m.schedule = {{85, .1, 1, {}}, {105, .1, 1, {}}, {125, .1, 1, {}}};
    m.initial.assign(m.mesh.points.size(), .8);
    m.reference_w = .5;
    auto r = diffuse(m);
    REQUIRE(r.history.size() == 3);
    CHECK(r.properties[1][0].saturation == 1.5);
    CHECK(std::abs(r.history[2].mass - r.initial_mass) < 1e-12);
    CHECK(std::abs(r.history[2].wetness.front() - .4) < 1e-12);
    CHECK(std::abs(r.history[2].swelling.front() + .0002) < 1e-12);
    std::reverse(m.schedule.begin(), m.schedule.end());
    CHECK(diffuse(m).unassessed == "stage requires supersaturation");
}

TEST_CASE("943 rejects incomplete or invalid material data in any stage", "[moisture943]") {
    for (const char* key : {"D_m", "C_sat", "beta_m"}) {
        auto m = slab();
        auto a = polymer();
        auto& input = m.materials[1];
        // Direct fields cannot supply a missing value in a record.
        input = {{{85, 1}, {125, 2}}, 1, .001};
        a.properties.erase(key);
        input.record = select_material(a, {});
        auto missing = diffuse(m, 4);
        CHECK(missing.unassessed == std::string(key) + " property_absent");
        CHECK(missing.history.empty());
        CHECK(hygrothermal(m, {}, {}).unassessed == missing.unassessed);
        a = polymer();
        a.properties[key].unit = "1";
        input.record = select_material(a, {});
        CHECK(diffuse(m).unassessed == std::string(key) + " unit_mismatch");
        a = polymer();
        a.properties[key].temperature_k = {358.15};
        a.properties[key].values.resize(1);
        PropertyContext q;
        q.allow_extrapolation = true;
        input.record = select_material(a, q);
        auto hot = diffuse(m, 4);
        CHECK(hot.unassessed == std::string(key) + " out_of_measured_range");
        CHECK(hot.history.empty());
    }
    auto m = slab();
    m.schedule.back().temperature_c = 126;
    CHECK(diffuse(m, 4).unassessed == "D_m out_of_measured_range");
    CHECK(diffuse(m, 0).unassessed == "invalid worker count");
    m = slab();
    m.materials[1] = selected(polymer(1, -.01));
    CHECK(diffuse(m).unassessed == "invalid beta_m");
    m.materials[1] = selected(polymer(1, 0));
    CHECK(diffuse(m).unassessed.empty());
    m.initial.assign(m.mesh.points.size(), -1e-12);
    CHECK(diffuse(m).unassessed == "invalid initial wetness");
    m.initial.assign(m.mesh.points.size(), 1.01);
    CHECK(diffuse(m).unassessed == "invalid initial wetness");
    m.initial.clear();
    m.schedule.back() = {};
    CHECK(diffuse(m).unassessed == "invalid climate");
    m.schedule.back() = {85, std::numeric_limits<double>::denorm_min(), 2, {}};
    CHECK(diffuse(m).unassessed == "invalid climate");
}

TEST_CASE("943 integrates the surface area of a cylinder and a tetrahedron", "[moisture943]") {
    for (bool solid : {false, true}) {
        Moisture m;
        m.materials = {selected(polymer(2))};
        m.mesh.mode = solid ? Mode::solid : Mode::axisymmetric;
        if (solid) {
            m.mesh.points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            m.mesh.cells = {{{0, 1, 2, 3}}};
        } else {
            m.mesh.points = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
            m.mesh.cells = {{{0, 1, 2}}, {{0, 2, 3}}};
        }
        m.initial.assign(m.mesh.points.size(), 1);
        Surface face{solid ? std::vector<size_t>{0, 1, 2} : std::vector<size_t>{1, 2},
                     Exposure::transfer, 0, 3};
        m.schedule = {{85, .01, 1, {face}}};
        auto r = diffuse(m);
        REQUIRE(r.history.size() == 1);
        const auto& u = r.history.front();
        double area = solid ? .5 : 2 * pi;
        double mean = 0;
        for (size_t i : face.nodes)
            mean += u.wetness[i] / face.nodes.size();
        CHECK(std::abs(r.initial_mass - (solid ? 1. / 3 : 2 * pi)) < 1e-12);
        CHECK(std::abs(u.exchange + .01 * area * 2 * 3 * mean) < 1e-12);
        CHECK(std::abs(u.mass - r.initial_mass - u.exchange) < 1e-12);
        CHECK_FALSE(u.peak_interface_w);
        CHECK_FALSE(reflow_vapor(r, {}, 1).unassessed.empty());
    }
}

TEST_CASE("943 cannot change a handling decision on a dry package", "[moisture943]") {
    KiCadPcb pcb;
    auto& fp = pcb.footprints.emplace_back();
    fp.reference = "U1";
    fp.layer = "F.Cu";
    fp.mpn = "IC";
    ReflowPart p;
    p.ordering_code = fp.mpn;
    p.msl = Msl::M3;
    p.lot = "A1";
    p.opened_s = 0;
    p.dry_pack = DryPack::Verified;
    p.rated_peak_c = 260;
    p.max_reflow_passes = 3;
    p.thickness_mm = 3;
    p.body_volume_mm3 = 500;
    auto audit = MslReflowAuditor::audit(pcb, {{"U1", p}}, {{ReflowStage::Top, 169 * 3600, {}}});
    REQUIRE_FALSE(audit.clear());
    const auto& part = audit.parts.front();
    REQUIRE(part.bake_required);
    REQUIRE(part.exposures.front().classification_c == 245);
    REQUIRE(std::any_of(part.findings.begin(), part.findings.end(), [](const auto& finding) {
        return finding.code == "classification_peak_exceeded" &&
               finding.severity == ReflowSeverity::Conflict;
    }));
    auto before = audit.json();
    auto m = slab();
    m.schedule = {{125, 1, 2, {}}};
    auto& profile = audit.passes.front().profile;
    auto dry = reflow_vapor(diffuse(m), profile, 1);
    CHECK(dry.unassessed.empty());
    CHECK(dry.pressure_ratio == 0);
    CHECK(audit.json() == before);
    m.initial.assign(m.mesh.points.size(), .5);
    auto r = diffuse(m);
    auto wet = reflow_vapor(r, profile, 1.5);
    CHECK(wet.unassessed.empty());
    CHECK(std::abs(wet.saturation_mpa - 3.9762) < .001);
    CHECK(std::abs(wet.partial_mpa - .5 * wet.saturation_mpa) < 1e-12);
    CHECK(wet.pressure_ratio > 1);
    CHECK(audit.json() == before);
    CHECK_FALSE(reflow_vapor(r, profile, 0).unassessed.empty());
    CHECK_FALSE(reflow_vapor(r, profile, std::numeric_limits<double>::denorm_min()).unassessed.empty());
    CHECK_FALSE(reflow_vapor(r, {ReflowAlloy::SAC305, 400}, 1).unassessed.empty());
    CHECK_FALSE(reflow_vapor(diffuse({}), profile, 1).unassessed.empty());
}

Material elastic(double alpha) {
    Material mat;
    mat.stiffness = isotropic(10000, .2);
    mat.alpha.fill(alpha);
    return mat;
}

// Reflect the nodes and the supports about the bond plane. This keeps the
// same order of operations on each degree of freedom.
double warped(int n, bool reverse, double reference) {
    Moisture m;
    m.mesh = stack(10, {{1, 0}, {1, 1}}, 10 * n, n);
    m.materials = {selected(polymer()), selected(polymer(1, .003))};
    m.initial.assign(m.mesh.points.size(), .85);
    m.schedule = {{85, .01, 1, {}}};
    m.reference_w = reference;
    auto left = node(m.mesh, 0, 1), middle = node(m.mesh, 5, 1), right = node(m.mesh, 10, 1);
    if (reverse)
        for (auto& x : m.mesh.points)
            x[1] = 2 - x[1];
    Stage s;
    s.activation_c = 25;
    s.fixed = {{left, 0, 0}, {left, 1, 0}, {right, 1, 0}};
    auto r = hygrothermal(m, {elastic(10e-6), elastic(20e-6)}, s);
    INFO(r.unassessed);
    REQUIRE(r.history.size() == 1);
    return bow(r.history.front(), left, middle, right);
}

TEST_CASE("943 reverses signed bow when the stack is upside down", "[moisture943]") {
    double coarse = warped(4, false, 0), fine = warped(8, false, 0);
    double reverse = warped(8, true, 0), thermal = warped(8, false, .85);
    double shift = std::abs(coarse / fine - 1);
    CAPTURE(coarse, fine, reverse, thermal, shift);
    REQUIRE(std::abs(fine) > 1e-4);
    CHECK(fine == -reverse);
    CHECK(shift < .05);
    // The strain mismatch is 0.0006 from temperature and 0.0017 from moisture.
    CHECK(std::abs(fine / thermal - .0023 / .0006) < 1e-8);
}

TEST_CASE("943 compares the two joint faces against the process limit", "[moisture943]") {
    auto make = [](double span, bool package) {
        JointStrip s;
        auto& m = s.moisture;
        m.mesh = stack(span, {{1, 0}, {1, 1}}, 20, 3);
        m.materials = {selected(polymer()), selected(polymer(1, package ? .003 : .002))};
        m.initial.assign(m.mesh.points.size(), .85);
        m.schedule = {{85, .01, 1, {}}};
        s.materials = {elastic(10e-6), elastic(20e-6)};
        s.stage.activation_c = 25;
        double y = package ? 0 : 2;
        s.face = {node(m.mesh, 0, y), node(m.mesh, span / 2, y), node(m.mesh, span, y)};
        s.stage.fixed = {{s.face[0], 0, 0}, {s.face[0], 1, 0}, {s.face[2], 1, 0}};
        return s;
    };
    auto package = make(10, true), board = make(10, false);
    auto r = joint_opening(package, board, .001, 4);
    REQUIRE(r.unassessed.empty());
    CHECK(r.package_bow_mm > r.board_bow_mm);
    CHECK(r.board_bow_mm > 0);
    CHECK(r.opening_mm == r.package_bow_mm - r.board_bow_mm);
    CHECK(r.margin_mm < 0);
    auto serial = joint_opening(package, board, .001);
    CHECK(serial.package_bow_mm == r.package_bow_mm);
    CHECK(serial.board_bow_mm == r.board_bow_mm);
    CHECK(serial.margin_mm == r.margin_mm);
    CHECK(joint_opening(package, board, .1).margin_mm > 0);
    auto incomplete = board;
    incomplete.face = {};
    CHECK_FALSE(joint_opening(package, incomplete, .1).unassessed.empty());
    CHECK_FALSE(joint_opening(package, board, -1).unassessed.empty());
    CHECK_FALSE(joint_opening(package, make(8, false), .1).unassessed.empty());
    board.moisture.materials[0] = {};
    CHECK_FALSE(joint_opening(package, board, .1).unassessed.empty());
    board.face[1] = board.face[0];
    CHECK_FALSE(joint_opening(package, board, .1).unassessed.empty());
    board.face[1] = board.moisture.mesh.points.size();
    CHECK_FALSE(joint_opening(package, board, .1).unassessed.empty());
}

// Compare the bytes of the fields. Exclude object padding and allocation addresses.
std::string snapshot(unsigned workers) {
    auto m = slab();
    auto r = diffuse(m, workers);
    REQUIRE(r.unassessed.empty());
    auto vapor = reflow_vapor(r, {}, 1);
    REQUIRE(vapor.unassessed.empty());
    Stage stage;
    stage.activation_c = 25;
    stage.fixed = {{node(m.mesh, 0, 0), 0, 0}, {node(m.mesh, 0, 0), 1, 0},
                   {node(m.mesh, 2, 0), 1, 0}};
    auto mech = hygrothermal(m, {elastic(10e-6), elastic(20e-6)}, stage, workers);
    REQUIRE(mech.history.size() == 1);
    std::string bytes;
    auto put = [&](auto x) { bytes.append(reinterpret_cast<const char*>(&x), sizeof(x)); };
    auto field = [&](const auto& values) {
        put(values.size());
        for (auto x : values)
            put(x);
    };
    put(r.initial_mass);
    field(r.interface_nodes);
    for (const auto& row : r.properties)
        for (const auto& a : row) {
            put(a.diffusivity_mm2_s);
            put(a.saturation);
            put(a.beta);
            field(a.source);
        }
    for (const auto& u : r.history) {
        put(u.seconds);
        put(u.mass);
        put(u.exchange);
        put(u.peak_interface_w.value());
        field(u.wetness);
        field(u.concentration);
        field(u.swelling);
    }
    put(vapor.saturation_mpa);
    put(vapor.partial_mpa);
    put(vapor.pressure_ratio);
    const auto& state = mech.history.front();
    for (auto& v : state.displacement)
        field(v);
    for (auto& v : state.reaction)
        field(v);
    for (auto& s : state.samples) {
        field(s.position);
        field(s.stress);
        field(s.strain);
        put(s.volume);
        put(s.cell);
    }
    field(state.balance.force_n);
    field(state.balance.moment_n_mm);
    put(state.balance.free_residual_n);
    return bytes;
}

TEST_CASE("943 reproduces the complete output with one and four workers", "[moisture943]") {
    const auto serial = snapshot(1);
    for (int i = 0; i < 3; ++i)
        for (unsigned workers : {1u, 4u}) {
            CAPTURE(i, workers);
            const bool identical = snapshot(workers) == serial;
            CHECK(identical);
        }
}
} // namespace
