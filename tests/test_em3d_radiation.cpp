// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_radiation.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr;
constexpr double pi = std::numbers::pi;
constexpr double eta = 1.25663706212e-6 * 299792458;
constexpr RadiationPower unit{1, 1, 0, 0, 1, true, true};

std::string board(std::string extra = "") {
    return R"((kicad_pcb (version 20260206)
      (layers (0 "F.Cu" signal) (2 "B.Cu" power) (25 "Edge.Cuts" user))
      (setup (stackup
        (layer "F.Mask" (type "Top Solder Mask") (thickness 0.02) (epsilon_r 3) (loss_tangent 0.01))
        (layer "F.Cu" (type "copper") (thickness 0.1))
        (layer "dielectric 1" (type "core") (material "FR4")
          (thickness 0.8) (epsilon_r 3.4) (loss_tangent 0.015))
        (layer "B.Cu" (type "copper") (thickness 0.1))
        (layer "B.Mask" (type "Bottom Solder Mask") (thickness 0.02) (epsilon_r 3) (loss_tangent 0.01))))
      (gr_rect (start 0 0) (end 8 6) (layer "Edge.Cuts") (width 0.05))
      (footprint "Launch" (layer "F.Cu") (at 2.9 3)
        (property "Reference" "J1")
        (pad "1" smd custom (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net "SIG")
          (options (anchor circle)) (primitives (gr_poly (pts
            (xy -1.1 -2) (xy 3.3 -2) (xy 3.3 2) (xy -1.1 2)) (width 0) (fill yes)))))
      (zone (net "GND") (layer "B.Cu")
        (polygon (pts (xy 0 0) (xy 8 0) (xy 8 6) (xy 0 6)))
        (filled_polygon (layer "B.Cu") (pts (xy 0 0) (xy 8 0) (xy 8 6) (xy 0 6))))
    )" + extra + ")";
}

Em3dRadiationScene example() {
    Em3dRadiationScene s;
    s.padding_um = 10000;
    s.pitch_um = 800;
    s.frequencies_hz = {8e9, 10e9, 12e9};
    s.origin_um = {4000, 3000, 500};
    Em3dFeed feed;
    feed.terminals = {"feed", {{"J1", "1"}, "F.Cu", "SIG", Vec2{2900, 3000}},
                      {{}, "B.Cu", "GND", Vec2{2900, 3000}}};
    feed.width_um = 300;
    s.feeds.push_back(feed);
    return s;
}

TEST_CASE("Radiation export retains the polygon, whole return, masks and feed surfaces", "[em3d_radiation]") {
    auto s = example();
    s.boundary = "ABC";
    s.objects.push_back({"post", "SIG", {4900, 2800, -4000}, {5300, 3200, 0}, 1, 0, 5.8e7});
    const auto text = export_em3d_radiation(board(), s);
    REQUIRE(text == export_em3d_radiation(board(), s));
    detail::JsonValue doc;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(doc, error));
    const auto& root = doc.obj_val;
    CHECK(root.at("schema_version").int_val == 2);
    CHECK(root.at("board").obj_val.at("excluded").arr_val.empty());
    CHECK(root.at("board").obj_val.at("geometry").arr_val.size() == 2);
    CHECK(text.find("polygons") != std::string::npos);
    CHECK(root.at("mask").arr_val.size() == 2);
    CHECK(root.at("airbox_nm").arr_val[0].arr_val[2].int_val == -14000000);
    const auto& p = root.at("ports").arr_val[0].obj_val;
    CHECK(p.at("signal_nm").arr_val[2].int_val == 100000);
    CHECK(p.at("return_nm").arr_val[2].int_val == 900000);
    auto load = s.feeds.front();
    load.terminals.name = "tuning";
    load.terminals.signal.position_um = load.terminals.return_conductor.position_um = Vec2{5000, 3000};
    load.ohm = 0;
    load.henry = 1e-9;
    s.loads.push_back(load);
    CHECK(export_em3d_radiation(board(), s).find("\"passive\":true") != std::string::npos);
    s.feeds.front().kind = "coax";
    REQUIRE_THROWS(export_em3d_radiation(board(), s));
    s.feeds.front().shell_closed = true;
    s.feeds.front().offset_um = -30;
    CHECK(export_em3d_radiation(board(), s).find("coax") != std::string::npos);
}

TEST_CASE("Invalid material, clipped copper, unsupported feed and thin air are refused", "[em3d_radiation]") {
    auto s = example();
    SECTION("padding") { s.padding_um = 9300; }
    SECTION("mesh") { s.pitch_um = 0; }
    SECTION("sweep") { s.frequencies_hz.push_back(2); }
    SECTION("plane") { s.feeds[0].normal = 3; }
    SECTION("modal") { s.feeds[0].kind = "unknown"; }
    SECTION("oblique") { s.feeds[0].terminals.return_conductor.position_um = Vec2{3100, 3000}; }
    SECTION("contact") { s.feeds[0].terminals.signal.position_um = Vec2{0, 0}; }
    SECTION("box") { s.objects.push_back({"post", "SIG", {}, {}, 1, 0, 1}); }
    SECTION("origin") { s.origin_um[0] = 1e5; }
    SECTION("clip") {
        REQUIRE_THROWS(export_em3d_radiation(board(
            "(segment (start 4 2) (end 9 2) (width 0.1) (layer B.Cu) (net GND))"), s));
        return;
    }
    REQUIRE_THROWS_AS(export_em3d_radiation(board(), s), std::invalid_argument);
}

FarFieldGrid isotropic(double watts = 1) {
    return {4, 8, std::vector<PolarizedField>(40, {std::sqrt(watts * eta / (2*pi)), {}})};
}

TEST_CASE("Exact cell weights integrate both caps and preserve the isotropic power budget", "[em3d_radiation]") {
    const auto m = far_field_metrics(isotropic(), {}, unit);
    REQUIRE(m.gain == FdtdGain::valid);
    CHECK(std::abs(m.radiated_w - 1) < 1e-14);
    CHECK(std::abs(*m.eta_rad - 1) < 1e-14);
    CHECK(std::abs(*m.eta_tot - 1) < 1e-14);
    CHECK(std::abs(10 * std::log10(*m.sphere.front().directivity)) < 1e-12);
    CHECK(m.vswr == 1);
    CHECK(m.s11_db == -INFINITY);
    CHECK(m.e_plane == std::vector<std::size_t>{0, 8, 16, 24, 32, 28, 20, 12});
    CHECK(m.h_plane[2] == 18);
    CHECK(m.azimuth.size() == 8);
    const auto lossy = far_field_metrics(isotropic(.6), {.3, .4}, {1, .75, 0, .15, .6, true, true});
    REQUIRE(lossy.gain == FdtdGain::valid);
    CHECK(lossy.vswr == 3);
    CHECK(std::abs(lossy.s11_db + 6.020599913) < 1e-8);
    CHECK(std::abs(*lossy.eta_rad - .8) < 1e-12);
    CHECK(std::abs(*lossy.eta_tot - .6) < 1e-12);
    CHECK(std::abs(*lossy.sphere[0].ieee_gain - .8) < 1e-12);
    CHECK(std::abs(*lossy.sphere[0].realized_gain - .6) < 1e-12);
}

TEST_CASE("Half-wave current pattern integrates to 2.15 dBi and has two nulls", "[em3d_radiation]") {
    FarFieldGrid grid{360, 8, {}};
    for (unsigned t = 0; t <= 360; ++t) {
        const double theta = t*pi/360;
        const double amplitude = t && t < 360 ? std::cos(pi/2 * std::cos(theta))/std::sin(theta) : 0;
        for (unsigned p = 0; p < 8; ++p) grid.fields.push_back({amplitude, {}});
    }
    const auto m = far_field_metrics(grid, 0, {});
    const auto d = *m.sphere[180*8].directivity;
    CHECK(std::abs(d - 1.643) < .003);
    CHECK(std::abs(10*std::log10(d) - 2.15) < .01);
    CHECK_FALSE(m.sphere.front().rhcp);
    CHECK_FALSE(m.sphere.back().axial_ratio_db);
    CHECK_FALSE(m.sphere.front().realized_gain);
}

TEST_CASE("Quadrature exchanges circular channels while a linear field has infinite AR", "[em3d_radiation]") {
    for (int sign : {-1, 1}) {
        auto grid = isotropic();
        for (auto& field : grid.fields) {
            field.e_theta /= std::sqrt(2.0);
            field.e_phi = EmPhasor(0, sign) * field.e_theta;
        }
        const auto m = far_field_metrics(grid, 0, unit);
        const auto& p = m.sphere[18];
        REQUIRE(p.axial_ratio_db == 0);
        CHECK(std::abs(p.cross - p.field.e_theta) < 1e-12);
        CHECK(std::abs(p.co + p.field.e_phi) < 1e-12);
        CHECK(10 * std::log10(*(sign < 0 ? p.lhcp_gain : p.rhcp_gain)) == -INFINITY);
        CHECK(std::abs(*(sign < 0 ? p.rhcp_gain : p.lhcp_gain) - 1) < 1e-12);
    }
    CHECK(far_field_metrics(isotropic(), 0, unit).sphere.front().axial_ratio_db == INFINITY);
}

TEST_CASE("Unverified or inconsistent power cannot release gain", "[em3d_radiation]") {
    auto p = unit;
    auto grid = isotropic();
    SECTION("excess") { grid = isotropic(1.001); }
    SECTION("loss") { p.loss_w = .06; }
    SECTION("flux") { p.flux_w = .9; }
    SECTION("weak") { p.resolution_w = 1; }
    SECTION("missing loss") { p.loss_w.reset(); }
    SECTION("uncalibrated") { p.calibrated = false; }
    SECTION("mesh") { p.converged = false; }
    SECTION("null") { grid = isotropic(0); }
    SECTION("passivity") {
        CHECK(far_field_metrics(grid, 1.01, unit).gain == FdtdGain::invalid_port);
        return;
    }
    SECTION("cut") {
        grid.fields.pop_back();
        CHECK_THROWS(far_field_metrics(grid, 0, unit));
        return;
    }
    const auto m = far_field_metrics(grid, 0, p);
    CHECK_FALSE(m.eta_rad);
    CHECK_FALSE(m.sphere[5].realized_gain);
    CHECK_FALSE(m.sphere[0].ieee_gain);
    if (m.radiated_w > 1.0001) CHECK(m.gain == FdtdGain::imbalance);
}

TEST_CASE("Bandwidth includes separate crossings and band-edge truncation", "[em3d_radiation]") {
    const auto b = impedance_bands({1, 2, 3, 4, 5}, {0, .4, .8, .4, 0});
    REQUIRE(b.minus10_db.size() == 2);
    REQUIRE(b.minus6_db.size() == 2);
    CHECK(std::abs(b.minus10_db[0].bandwidth_hz() - std::sqrt(.1)/.4) < 1e-10);
    CHECK(b.minus6_db[1].high_hz == 5);
    CHECK(b.minus6_db[1].low_hz < b.minus10_db[1].low_hz);
    CHECK_THROWS(impedance_bands({2, 1}, {0, 0}));
}

TEST_CASE("A delayed pulse preserves fidelity while dispersion lowers it", "[em3d_radiation]") {
    std::vector<double> hz;
    std::vector<EmPhasor> h, pulse(16, 1);
    for (int i = 0; i < 16; ++i) {
        hz.push_back(3e9 + i*1e8);
        h.push_back(std::polar(0.25, -2*pi*i*3/16));
    }
    const auto ideal = uwb_response(hz, h, pulse);
    CHECK(ideal.gdv_s < 1e-20);
    CHECK(std::abs(ideal.sff - 1) < 1e-12);
    CHECK(std::abs(ideal.impulse[3] - .25) < 1e-12);
    CHECK(std::abs(ideal.delay_s[0] - 3.0/16e8) < 1e-20);
    h[8] *= EmPhasor{0, 1};
    const auto distorted = uwb_response(hz, h, pulse);
    CHECK(distorted.gdv_s > 1e-9);
    CHECK(distorted.sff < .99);
    h[8] = 0;
    CHECK_THROWS(uwb_response(hz, h, pulse));
}

std::string adapter_record() {
    std::string text = R"json({"schema":"kr.em3d.far_field","schema_version":1,"units":"peak_rE_V",
        "convention":"exp(+jwt)","source":"feed","origin_m":[0,0,0],"theta_intervals":2,"phi_count":4,
        "bins":[{"hz":1e9,"s11":[0,0],"incident_w":1,"accepted_w":1,"flux_w":1,"fields":[)json";
    for (int i = 0; i < 12; ++i) {
        if (i) text += ',';
        text += "[[7.74,0],[0,0]]";
    }
    return text + "]}]}";
}

TEST_CASE("Complex offline bins retain origin and need two matching meshes", "[em3d_radiation]") {
    const auto a = read_em3d_far_field(adapter_record());
    REQUIRE(a.size() == 1);
    CHECK(a[0].source == "feed");
    CHECK(a[0].grid.fields[3].e_theta == EmPhasor(7.74, 0));
    CHECK_FALSE(a[0].power.calibrated);
    CHECK(radiation_converged(a, a));
    auto b = a;
    SECTION("origin") { b[0].origin_m[2] = 1; }
    SECTION("grid") { b[0].grid.phi_count = 8; }
    SECTION("S11") { b[0].s11 = .03; }
    SECTION("gain") { b[0].grid.fields[0].e_theta = 9; }
    SECTION("empty") { b.clear(); }
    SECTION("power") { b[0].power.accepted_w = 0; }
    SECTION("reflection minimum") {
        auto first = a;
        first.push_back(a[0]);
        first[1].hz *= 1.02;
        first[1].s11 = .01;
        b = first;
        b[0].s11 = .015;
        CHECK_FALSE(radiation_converged(first, b));
        return;
    }
    CHECK_FALSE(radiation_converged(a, b));
    CHECK_THROWS(read_em3d_far_field("not JSON"));
    auto partial = adapter_record();
    partial.erase(partial.find("[[7.74"), std::string("[[7.74,0],[0,0]],").size());
    CHECK_THROWS(read_em3d_far_field(partial));
}

TEST_CASE("Yee companion preserves both complex components and agrees with native intensity and flux",
          "[em3d_radiation]") {
    FieldMesh mesh;
    mesh.pass = true;
    for (int i = -5; i <= 5; ++i) mesh.x.push_back(i*12000);
    mesh.y = mesh.z = mesh.x;
    FdtdBox box{{2, 2, 2}, {8, 8, 8}};
    FdtdRequest request;
    request.cpml = {1, 1, 1};
    constexpr double hz = 1e9;
    FdtdHuygens native(mesh, request, box, "feed", {hz});
    PolarizedHuygens surface(mesh, request, box, hz, {});
    PolarizedHuygens shifted(mesh, request, box, hz, {0, 0, .01});
    CHECK_THROWS(surface.flux_w());
    CHECK_THROWS(surface.pattern(8, 8));
    FdtdResult frame;
    frame.dt = 1/(8*hz);
    frame.fields.resize(1331);
    CHECK_THROWS(surface.sample(frame));
    for (frame.steps = 1; frame.steps <= 8; ++frame.steps) {
        const double phase = pi * frame.steps / 4;
        for (std::size_t n = 0; n < frame.fields.size(); ++n) {
            const auto layer = n / 121;
            const double z = static_cast<double>(layer) - 5;
            frame.fields[n] = {std::cos(phase), std::sin(phase), 0,
                -z*std::sin(phase-pi/8)/eta, z*std::cos(phase-pi/8)/eta, 0};
        }
        native.sample(frame);
        surface.sample(frame);
        shifted.sample(frame);
    }
    const auto ground = native.pattern(0, {1, 1, 0, 0}, 8, 8);
    const auto grid = surface.pattern(8, 8);
    const auto metrics = far_field_metrics(grid, 0, {});
    CHECK(surface.flux_w() > 0);
    CHECK(std::abs(ground.flux_w - surface.flux_w()) < 1e-15);
    for (std::size_t i = 0; i < metrics.sphere.size(); ++i)
        CHECK(std::abs(ground.pattern[i].watts_per_sr - metrics.sphere[i].watts_per_sr) < 1e-15);
    const auto pole = grid.fields[0];
    REQUIRE(std::abs(pole.e_theta) > 1e-5);
    CHECK(std::abs(pole.e_phi/pole.e_theta - EmPhasor(0, -1)) < 1e-10);
    CHECK(std::abs(shifted.pattern(8, 8).fields[0].e_theta / pole.e_theta -
                   std::polar(1.0, -2*pi*hz*.01/299792458)) < 1e-10);
    box.low[1] = 1;
    CHECK_THROWS(PolarizedHuygens(mesh, request, box, hz, {}));
}


// Fields of a centre-fed sinusoidal wire, unit peak feed current and one metre
// wavelength. Evaluate only the exterior needed by the two recording surfaces.
EmPhasor wire_field(const EmPoint& q, int component) {
    const auto [x, y, z] = q;
    const double rho = std::hypot(x, y);
    if (std::max(rho, std::abs(z)) < .3) return {};
    const EmPhasor j{0, 1};
    auto wave = [&](double dz) {
        const double r = std::hypot(rho, dz);
        return std::polar(1/(4*pi*r), -2*pi*r);
    };
    const auto top = wave(z-.25), bottom = wave(z+.25);
    if (component == 2) return -j * eta * (top + bottom);
    if (component == 5 || rho == 0) return {};
    if (component < 2) {
        const auto radial = j*eta*((z-.25)*top + (z+.25)*bottom)/rho;
        return radial * q[component]/rho;
    }
    const auto azimuth = j*(top*std::hypot(rho, z-.25) + bottom*std::hypot(rho, z+.25))/rho;
    return azimuth * (component == 3 ? -y : x)/rho;
}

TEST_CASE("A moved closed surface preserves half-wave power and absolute broadside phase", "[em3d_radiation]") {
    constexpr double hz = 299792458;
    FieldMesh mesh;
    mesh.pass = true;
    for (int i = -13; i <= 13; ++i) mesh.x.push_back(i*40000);
    mesh.y = mesh.z = mesh.x;
    FdtdRequest request;
    request.cpml = {1, 1, 1};
    PolarizedHuygens inner(mesh, request, {{4, 4, 4}, {22, 22, 22}}, hz, {});
    PolarizedHuygens outer(mesh, request, {{3, 3, 3}, {23, 23, 23}}, hz, {});
    FdtdResult frame;
    frame.dt = 1/(8*hz);
    const auto n = mesh.x.size();
    frame.fields.resize(n*n*n);
    for (frame.steps = 1; frame.steps <= 8; ++frame.steps) {
        for (int d = 0; d < 6; ++d) {
            const auto phase = std::polar(1.0, (frame.steps - (d < 3 ? 0 : .5))*pi/4);
            for (std::size_t k = 0; k < n; ++k)
                for (std::size_t u = 0; u < n; ++u)
                    for (std::size_t v = 0; v < n; ++v) {
                        EmPoint q{mesh.x[v], mesh.y[u], mesh.z[k]};
                        for (int axis = 0; axis < 3; ++axis)
                            q[axis] = q[axis]*1e-6 + ((d < 3) == (d%3 == axis) ? .02 : 0);
                        frame.fields[v+n*(u+n*k)][d] = std::real(phase*wire_field(q, d));
                    }
        }
        inner.sample(frame);
        outer.sample(frame);
    }
    const auto a = far_field_metrics(inner.pattern(24, 16), 0, {});
    const auto b = far_field_metrics(outer.pattern(24, 16), 0, {});
    CHECK(std::abs(a.radiated_w/b.radiated_w - 1) < .03);
    CHECK(std::abs(b.radiated_w/36.56 - 1) < .03);
    CHECK(std::abs(b.radiated_w/outer.flux_w() - 1) < .03);
    const auto& broadside = b.sphere[12*16];
    CHECK(std::abs(10*std::log10(*broadside.directivity) - 2.15) < .1);
    CHECK(std::abs(broadside.field.e_theta/EmPhasor(0, eta/(2*pi)) - 1.0) < .03);
    CHECK(std::abs(broadside.field.e_phi) < 1e-9);
}

TEST_CASE("A native shielded launch keeps port phase and suppresses radiation", "[em3d_radiation]") {
    FieldMesh m;
    m.pass = true;
    m.conductors = {"signal", "ground", "shield"};
    for (int i = 0; i <= 10; ++i) m.x.push_back(i*10000);
    m.y = m.z = m.x;
    for (std::size_t x = 3; x < 7; ++x)
        for (std::size_t y = 3; y < 7; ++y) {
            m.copper.push_back({x, y, 3, 2, false});
            m.copper.push_back({x, y, 7, 2, false});
            if (x == 3 || x == 6 || y == 3 || y == 6)
                for (std::size_t z = 3; z < 7; ++z) m.copper.push_back({x, y, z, 2, true});
        }
    m.copper.push_back({4, 4, 4, 0, false});
    m.copper.push_back({4, 4, 5, 1, false});
    FdtdPort p{{0, 4}, {1, 5}, FdtdDirection::positive_x, 5, {5}, 50, {50},
               {1e9, 3e9, FdtdLoss::conductivity}, {1.9e9, 2e9, 2.1e9}, 4e8};
    FdtdRequest r;
    r.steps = r.step_limit = 600;
    r.cpml = {1, 1, 1};
    std::size_t frames = 0;
    r.observe = [&](const FdtdResult&) { ++frames; };
    const FdtdBox box{{2, 2, 2}, {8, 8, 8}};
    auto solve = [&] { return solve_polarized_fdtd(m, r, p, box, "gap", {.05, .05, .05}, 4, 8); };
    const auto bins = solve();
    REQUIRE(bins.size() == 3);
    CHECK(frames == 600);
    for (const auto& b : bins) {
        CHECK(b.power.incident_w == 1);
        CHECK(std::abs(b.power.accepted_w - (1 - std::norm(b.s11))) < 1e-8);
        CHECK(std::abs(*b.power.flux_w) < 1e-20);
        CHECK(std::abs(b.grid.fields[0].e_theta) < 1e-10);
    }
    r.steps = 10;
    CHECK_THROWS(solve());
    p.plane = 2;
    CHECK_THROWS(solve());
}

}  // namespace
