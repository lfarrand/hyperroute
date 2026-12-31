// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/finding_order.hpp"
#include "kr/inductor_stray_field_audit.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace {
using namespace kr;
using Catch::Approx;

TEST_CASE("The cutout and reference loops use the same voltage sign", "[798][magnetics]") {
    using enum InductorConstruction;
    const InductorConstruction builds[] = {CenterPostPot, SmdToroid, Multilayer, ShieldedDrum, MoldedPowder,
                                           SpacerGapPot, ThinFilm, PcbSpiral, SemiShieldedDrum, UnshieldedDrum};
    const double mutual_nh[] = {.0194, .0507, .2381, .3634, .4478, .4595, .5509, .9518, 2.0645, 4.0329};
    for (std::size_t i = 0; i < std::size(builds); ++i) {
        const auto reference = screen_inductor_pickup(builds[i], 1.85e6, false);
        REQUIRE(reference);
        CHECK_FALSE(reference->from_cutout);
        CHECK(reference->signed_mutual_h * 1e9 == Approx(mutual_nh[i]));
        CHECK(reference->voltage_v * 1e3 == Approx(-1.85 * mutual_nh[i]));
    }
    const auto forward = screen_inductor_pickup(PcbSpiral, 1e6, false, 1e-9);
    const auto reverse = screen_inductor_pickup(PcbSpiral, 1e6, true, 1e-9);
    REQUIRE(forward);
    REQUIRE(reverse);
    CHECK(forward->from_cutout);
    CHECK(forward->voltage_v == Approx(-.001));
    CHECK(reverse->voltage_v == -forward->voltage_v);
    CHECK(screen_inductor_pickup(PcbSpiral, 1e6, false, -1e-9).value().voltage_v == reverse->voltage_v);
    CHECK(screen_inductor_pickup(PcbSpiral, 1e6, false, 0).value().voltage_v == 0);
    CHECK_FALSE(screen_inductor_pickup(PcbSpiral, 1e6, false, std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(screen_inductor_pickup(static_cast<InductorConstruction>(10), 1e6, false));
}

TEST_CASE("A partial bead curve cannot supply a peak or a saturation limit", "[798][magnetics]") {
    const double cap = 1 / (2 * std::numbers::pi * 2.4e6);
    std::vector<BeadPoint> curve{{2.4e6, 0, {1, 2}}, {2.4e6, .25, {std::sqrt(.1), 1}},
                                 {100e6, 0, {100, 0}}, {100e6, .25, {14, 0}}};
    const auto result = audit_bead(curve, .25, 1, cap, 0);
    REQUIRE(result.assessed);
    CHECK(result.worst_loss_fraction == Approx(.86));
    CHECK(result.peak_hz == 2.4e6);
    CHECK(result.peak_db == Approx(10));
    CHECK(result.peaking);
    CHECK_FALSE(result.needs_bias_curve);
    const auto damped = audit_bead(curve, .25, 1, cap, 10);
    REQUIRE(damped.assessed);
    CHECK_FALSE(damped.peaking);
    CHECK_FALSE(audit_bead(curve, .25, 1, std::numeric_limits<double>::max(), 0).assessed);
    auto duplicate = curve;
    duplicate.push_back(curve.front());
    CHECK_FALSE(audit_bead(duplicate, .25, 1, cap, 0).assessed);
    CHECK_FALSE(audit_bead({}, .2, 1, cap, 0).needs_bias_curve);
    CHECK(audit_bead({}, .201, 1, cap, 0).needs_bias_curve);
    CHECK_FALSE(audit_bead({}, 1, 1, cap, 0).assessed);
    CHECK(audit_bead({}, 1, 1, 0, 0).needs_bias_curve);
    CHECK_FALSE(audit_bead(curve, .25, 1, 0, 0).needs_bias_curve);
    CHECK_FALSE(audit_bead(curve, .25, 1, 0, 0).assessed);
    CHECK(audit_bead(curve, 0, 1, cap, 0).assessed);
    curve.back().hz = 90e6;
    CHECK(audit_bead(curve, .25, 1, cap, 0).needs_bias_curve);
    curve.pop_back();
    const auto partial = audit_bead(curve, .25, 1, cap, 0);
    CHECK(partial.needs_bias_curve);
    CHECK_FALSE(partial.assessed);
    CHECK_FALSE(partial.peaking);
    CHECK(partial.peak_db == 0);
    CHECK(partial.peak_hz == 0);
    CHECK(partial.worst_loss_fraction == 0);
}

TEST_CASE("The MLCC warning uses the 3 dB limit and a stable peak frequency", "[798][magnetics]") {
    const double cap = 1 / (2 * std::numbers::pi * 1e6);
    // Both points have the same ratio of resistance to capacitive reactance.
    for (double db : {2.999, 3.001}) {
        const double r = std::pow(10., -db / 20);
        std::vector<BeadPoint> curve{{2e6, 0, {1, 2}}, {2e6, .25, {r / 2, .5}},
                                     {1e6, 0, {1, 2}}, {1e6, .25, {r, 1}}};
        const auto result = audit_bead(curve, .25, 1, cap, 0);
        REQUIRE(result.assessed);
        CHECK(result.peak_db == Approx(db));
        CHECK(result.peaking == (db > 3));
        CHECK(result.peak_hz == 1e6);
        std::reverse(curve.begin(), curve.end());
        CHECK(audit_bead(curve, .25, 1, cap, 0).peak_hz == result.peak_hz);
    }
}

TEST_CASE("Only a complete plane under a spiral gives the collapse finding", "[798][magnetics]") {
    const Box coil{0, 0, 35000, 35000};
    Plane plane{0, 1, Shape::rect(-1000, -1000, 36000, 36000).pts, {}};
    const auto solid = audit_spiral_plane(coil, plane);
    REQUIRE(solid);
    CHECK(solid->finding == "rf_power.spiral_plane_inductance_collapse");
    CHECK(finding_group(solid->finding) == FindingGroup::Unreliable);
    CHECK(finding_symptom(solid->finding) == "zone-conflict");
    CHECK(solid->loss_fraction == Approx(.93).margin(.005));
    plane.windows.push_back(Shape::rect(-500, -500, 35500, 35500).pts);
    const auto open = audit_spiral_plane(coil, plane);
    REQUIRE(open);
    CHECK(open->finding.empty());
    CHECK(open->loss_fraction == 0);
    plane.windows[0] = Shape::rect(0, 0, 35000, 35000).pts;
    CHECK(audit_spiral_plane(coil, plane).value().finding.empty());
    plane.windows[0] = Shape::rect(200, 200, 300, 300).pts;
    CHECK_FALSE(audit_spiral_plane(coil, plane));
    plane.windows[0] = Shape::rect(1000, -500, 2000, 35500).pts;
    CHECK_FALSE(audit_spiral_plane(coil, plane));
    plane.windows.clear();
    plane.outline = {{-10, 100}, {100, -10}, {36000, -10}, {36000, 36000}, {-10, 36000}};
    CHECK_FALSE(audit_spiral_plane(coil, plane));
    plane.outline = Shape::rect(0, 0, 35000, 35000).pts;
    CHECK_FALSE(audit_spiral_plane({}, plane));
    CHECK_FALSE(audit_spiral_plane({1, 0, 1, 2}, plane));
    plane.outline[0].x = std::numeric_limits<double>::infinity();
    CHECK_FALSE(audit_spiral_plane(coil, plane));
    plane.outline.clear();
    CHECK_FALSE(audit_spiral_plane(coil, plane));
}

const EmFieldKey key{"p1", "r1", 1e6};

EmFieldBundle field() {
    EmFieldBundle b;
    b.board_sha256 = std::string(64, 'a');
    b.solver_name = "test";
    b.coordinate_handedness = EmFieldBundle::kTransform;
    b.frequency_hz = key.frequency_hz;
    b.curve_unit = "uT";
    b.poses.push_back({key, 0, {}, 0, 0, 0, {}});
    EmFieldGrid grid{key, std::vector<float>(49, 1)};
    grid.magnitudes[24] = 16;
    b.planes.push_back({"probe", "air", EmFieldSide::Stationary, EmFieldQuantity::Bz, 2,
                        {-3, -3}, 1, 7, 7, {grid}});
    b.planes.push_back({"rotor", "air", EmFieldSide::Moving, EmFieldQuantity::Bz, 2,
                        {-3, -3}, 1, 7, 7, {grid}});
    const auto files = encode_em_field_slices(b);
    return decode_em_field_slices(files.json, files.float32_le);
}

std::string metadata() {
    return R"({"revision":")" + std::string(64, 'a') +
           R"(","axis":"Z","height_mm":2,"aperture_mm":2,"rbw_hz":9000,"frequency_hz":1e6,)"
           R"("floor":0.1,"x_mm":0,"y_mm":-2,"angle_deg":90,"calibrated":true})" "\r\n";
}

constexpr auto iq = "x_mm,y_mm,i,q\r\n0,0,0,.1\r\n1,0,-1,0\n2,0,-3,4\n3,0,2,0\n4,0,0,1";
constexpr auto magnitude = "x_mm,y_mm,magnitude\n0,0,1\n2,0,5\n4,0,1\n";

TEST_CASE("A registered probe recovers the peak on the decoded grid", "[798][em-slices]") {
    const auto b = field();
    const auto scan = import_nearfield_scan(metadata() + iq, b, "probe", key);
    REQUIRE(scan);
    CHECK(scan->registration.rbw_hz == 9000);
    CHECK(scan->scope() == "absolute Bz magnitude");
    const auto& result = scan->comparison;
    REQUIRE(result.absolute);
    REQUIRE(result.samples.size() == 5);
    CHECK_FALSE(result.samples.front().residual);
    CHECK(result.samples[2].measured == 5);
    CHECK(result.samples[2].simulated == 4);
    CHECK(result.samples[2].residual == 1);
    CHECK(norm(result.measured_peak_mm) == 0);
    CHECK(norm(result.measured_peak_mm - result.simulated_peak_mm) <= b.planes.front().pitch_mm);
    const auto repeat = import_nearfield_scan(metadata() + iq, b, "probe", key);
    REQUIRE(repeat);
    for (std::size_t i = 0; i < result.samples.size(); ++i) {
        const auto& a = result.samples[i];
        const auto& c = repeat->comparison.samples.at(i);
        CHECK(a.measured == c.measured);
        CHECK(a.simulated == c.simulated);
        CHECK(a.residual == c.residual);
        CHECK(norm(a.board_mm - c.board_mm) == 0);
    }
}

TEST_CASE("An uncalibrated or magnitude scan can only locate a peak", "[798][em-slices]") {
    const auto b = field();
    auto raw = metadata();
    raw.replace(raw.find("true"), 4, "false");
    for (const auto& text : {raw + iq, raw + magnitude, metadata() + magnitude}) {
        const auto scan = import_nearfield_scan(text, b, "probe", key);
        REQUIRE(scan);
        CHECK(scan->scope() == "relative localization only");
        CHECK_FALSE(scan->comparison.absolute);
        CHECK(norm(scan->comparison.measured_peak_mm) == 0);
        for (const auto& sample : scan->comparison.samples) CHECK_FALSE(sample.residual);
    }
}

TEST_CASE("Reject inconsistent scan data before absolute comparison", "[798][em-slices]") {
    auto b = field();
    auto read = [&](const std::string& text) { return import_nearfield_scan(text, b, "probe", key); };
    const std::pair<std::string, std::string> errors[] = {
        {"height_mm\":2", "height_mm\":3"}, {"Z", "X"}, {"1e6", "2e6"}, {"9000", "0"},
        {"true", "\"true\""}, {"true", "null"}, {"calibrated", "unknown"}, {"floor", "noise"},
        {"0.1", "-1"}, {"2,\"rbw", "0,\"rbw"}, {",\"angle_deg\":90", ""}, {"true", "true,\"calibrated\":false"}};
    for (const auto& [from, to] : errors) {
        CAPTURE(from, to);
        auto text = metadata() + iq;
        text.replace(text.find(from), from.size(), to);
        CHECK_FALSE(read(text));
    }
    for (const auto* rows : {"", "x_mm,y_mm,value\n0,0,1", "x_mm,y_mm,i,q\n0,0,1",
                             "x_mm,y_mm,magnitude\n0,0,-1", "x_mm,y_mm,i,q\n0,0,1e308,1.7e308",
                             "x_mm,y_mm,i,q\n0,0,1,2\n0,1,nan,3", "x_mm,y_mm,i,q\n0,0,0,0"})
        CHECK_FALSE(read(metadata() + rows));
    CHECK_FALSE(import_nearfield_scan(metadata() + iq, b, "rotor", key));
    CHECK_FALSE(import_nearfield_scan(metadata() + iq, b, "probe", {"p2", "r1", 1e6}));
    CHECK_FALSE(import_nearfield_scan(metadata() + iq, b, "probe", {"p1", "r2", 1e6}));
    CHECK_FALSE(import_nearfield_scan(metadata() + iq, b, "probe", {"p1", "r1", 2e6}));
    b.planes.front().quantity = EmFieldQuantity::B;
    CHECK_FALSE(read(metadata() + iq));
    b.planes.front().quantity = EmFieldQuantity::Bz;
    b.board_sha256[0] = 'b';
    CHECK_FALSE(read(metadata() + iq));
    b.board_sha256[0] = 'a';
    b.planes.front().z_elevation_mm = 2.01;
    CHECK_FALSE(read(metadata() + iq));
}
}  // namespace
