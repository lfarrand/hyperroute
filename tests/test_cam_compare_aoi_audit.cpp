// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cam_compare_aoi_audit.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::factory;
using Catch::Approx;
using D = DeltaKind;

bool has(const Comparison& report, D kind) {
    return std::any_of(report.deltas.begin(), report.deltas.end(), [&](const auto& d) { return d.kind == kind; });
}

void valid_json(const std::string& text) {
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(value, error));
}

const Process limits{20, 100, 0.01, 100, 50, {{"RF", 15}}};

CamFiles plots(bool compensated, int gap = 100, int overlap = 10, std::string drill = "0.300") {
    const std::string header = "%FSLAX43Y43*%\n%MOMM*%\n%TF.FileFunction,Copper,L";
    const std::string apertures = compensated ? "%ADD10C,0.115*%\n%ADD11C,0.615*%\n"
                                              : "%ADD10C,0.100*%\n%ADD11C,0.600*%\n";
    const std::string rf = compensated ? "" : "%TO.N,RF*%\n";
    const std::string other = compensated ? "" : "%TO.N,OTHER*%\n";
    const std::string pad = rf + "D11*\nX0Y0D03*\n";
    const auto y = std::to_string(100 + gap);
    const auto x = std::to_string(2100 - overlap);
    const auto top = header + "1,Top*%\n" + apertures + pad +
        "D10*\nX0Y0D02*\nX2000Y0D01*\nX" + x + "Y0D02*\nX5000Y0D01*\n" +
        other + "X1000Y" + y + "D02*\nX4000Y" + y + "D01*\nM02*\n";
    const auto bottom = header + "2,Bot*%\n" + apertures + pad + "M02*\n";
    return {{top, bottom}, {"M48\n;#@! TF.FileFunction,Plated,1,2,PTH\nMETRIC,TZ\nT01C" +
                            drill + "\n%\nG90\nG05\nT01\nX0.000Y0.000\nM30\n"}};
}

void replace(std::string& text, const std::string& from, const std::string& to) {
    text.replace(text.find(from), from.size(), to);
}

TEST_CASE("CAM matches copper by layer and centre line and drills by land", "[cam-compare]") {
    const auto design = plots(false);
    auto eq = plots(true, 100, 10, "0.340");
    const auto report = compare_cam_files(design, eq, limits);
    REQUIRE(report.pass());
    CHECK(report.etch_um == Approx(15));
    CHECK(report.flash_um == Approx(15));
    CHECK(report.drill_resize_um == Approx(40));
    CHECK(has(report, D::Etch));
    CHECK(has(report, D::Plating));
    CHECK(report.returned.size() == 5);
    const auto text = cam_json(report);
    valid_json(text);
    std::reverse(eq.copper.begin(), eq.copper.end());
    replace(eq.copper.back(), "X0Y0D02*\nX2000Y0D01", "X2000Y0D02*\nX0Y0D01");
    CHECK(cam_json(compare_cam_files(design, eq, limits)) == text);
    CHECK(cam_json(compare_cam_files(design, eq, limits)) == text);
}

TEST_CASE("A permitted etch change cannot waive electrical failures", "[cam-compare]") {
    SECTION("a uniform gain closes a gap") {
        const auto r = compare_cam_files(plots(false, 10), plots(true, 10), limits);
        CHECK_FALSE(r.pass());
        CHECK(has(r, D::Etch));
        CHECK(has(r, D::Short));
    }
    SECTION("a uniform loss breaks a track") {
        auto eq = plots(true);
        replace(eq.copper[0], "0.115", "0.085");
        const auto r = compare_cam_files(plots(false), eq, limits);
        CHECK_FALSE(r.pass());
        CHECK(has(r, D::Etch));
        CHECK(has(r, D::Open));
        CHECK_FALSE(has(r, D::UnexpectedWidth));
    }
    SECTION("a sliver survives without contact") {
        const auto r = compare_cam_files(plots(false, 55), plots(true, 55), limits);
        CHECK_FALSE(r.pass());
        CHECK(has(r, D::Sliver));
        CHECK_FALSE(has(r, D::Short));
        CHECK(cam_json(r).find(R"("value_um":40)") != std::string::npos);
    }
    SECTION("a larger bore consumes the ring") {
        const auto r = compare_cam_files(plots(false), plots(false, 100, 10, "0.380"),
                                         Process{20, 100, 0.01, 115, 50});
        CHECK(has(r, D::Plating));
        CHECK(has(r, D::Ring));
        CHECK_FALSE(r.pass());
    }
    SECTION("controlled impedance has a separate limit") {
        auto strict = limits;
        strict.max_width_shift_um["RF"] = 14;
        const auto r = compare_cam_files(plots(false), plots(true), strict);
        CHECK(has(r, D::ImpedanceWidth));
        CHECK_FALSE(r.pass());
        CHECK_FALSE(has(r, D::UnexpectedWidth));
    }
    SECTION("a new unlabelled stroke bridges the two nets") {
        auto eq = plots(true);
        replace(eq.copper[0], "M02*", "X1500Y0D02*X1500Y200D01*M02*");
        const auto r = compare_cam_files(plots(false), eq, limits);
        CHECK(has(r, D::Added));
        CHECK(has(r, D::Short));
    }
    SECTION("a severed track loses the connection between two pads") {
        auto d = plots(false);
        auto eq = plots(true);
        for (auto* files : {&d, &eq})
            replace(files->copper[0], "X0Y0D03*", "X0Y0D03*X5200Y0D03*");
        replace(eq.copper[0], "X2090Y0D02*\nX5000Y0D01*", "");
        const auto r = compare_cam_files(d, eq, limits);
        CHECK(has(r, D::Removed));
        CHECK(has(r, D::Open));
    }
}

TEST_CASE("CAM rejects incomplete or ambiguous evidence", "[cam-compare]") {
    auto d = plots(false), eq = plots(true);
    auto process = limits;
    SECTION("absent limits") { process = {}; }
    SECTION("unknown controlled net") { process.max_width_shift_um["typo"] = 1; }
    SECTION("absent layer") { eq.copper.pop_back(); }
    SECTION("duplicate layer") { eq.copper[1] = eq.copper[0]; }
    SECTION("undeclared layer") { replace(eq.copper[0], "Copper,L1", "Copper"); }
    SECTION("unknown command") { replace(eq.copper[0], "M02*", "BAD*M02*"); }
    SECTION("no end command") { replace(eq.copper[1], "M02*", ""); }
    SECTION("malformed aperture") { replace(eq.copper[0], "0.115", "bad"); }
    SECTION("subtractive plot") { replace(eq.copper[0], "D11*", "%LPC*%D11*"); }
    SECTION("missing design labels") { d = plots(true); }
    SECTION("invalid drill") { replace(eq.drills[0], "M30", "M39"); }
    SECTION("unresolved drill") { replace(eq.drills[0], "X0.000", "X2.500"); }
    SECTION("unknown span") { replace(eq.drills[0], "Plated,1,2", "Plated,1,9"); }
    CHECK_THROWS(compare_cam_files(d, eq, process));
}

TEST_CASE("Structured CAM reports keep exact witnesses", "[cam-compare]") {
    Artwork design{{"line", {"RF", "F", Shape::capsule({0, 0}, {400, 0}, 50), 0, {}, {}, 10}},
                   {"guard\"", {"G", "F", Shape::rect(50, 100, 250, 300), 0, {}, {}, {}}}};
    auto eq = design;
    eq.at("line").copper.r = 57.5;
    auto r = compare_cam(design, eq, limits);
    CHECK(has(r, D::ImpedanceWidth));
    CHECK(has(r, D::Sliver));
    CHECK(r.returned.at("guard\"").copper.pts.size() == 4);
    valid_json(cam_json(r));
    eq.at("line").copper.r = 100;
    CHECK(has(compare_cam(design, eq, limits), D::Short));
    eq.at("line").layer = "B";
    CHECK_THROWS(compare_cam(design, eq, limits));
}

TEST_CASE("CAM measures both dimensions of rectangular flashes", "[cam-compare]") {
    auto d = plots(false), eq = plots(true);
    replace(d.copper[0], "M02*", "%ADD12R,0.400X0.200*%D12*X8000Y0D03*M02*");
    replace(eq.copper[0], "M02*", "%ADD12R,0.415X0.215*%D12*X8000Y0D03*M02*");
    CHECK(compare_cam_files(d, eq, limits).pass());
    replace(eq.copper[0], "0.215", "0.225");
    CHECK(has(compare_cam_files(d, eq, limits), D::Geometry));
}

TEST_CASE("A changed return label cannot hide a short", "[cam-compare]") {
    auto eq = plots(true, 10);
    replace(eq.copper[0], "X1000Y110", "%TO.N,RF*%X1000Y110");
    const auto r = compare_cam_files(plots(false, 10), eq, limits);
    CHECK(has(r, D::Reassigned));
    CHECK(has(r, D::Short));
    CHECK_FALSE(r.pass());
}

TEST_CASE("Missing traces and conflicting layers fail closed", "[cam-compare]") {
    auto eq = plots(true);
    replace(eq.copper[0], "X1000Y200D02*\nX4000Y200D01*", "");
    CHECK(has(compare_cam_files(plots(false), eq, limits), D::Open));
    replace(eq.copper[0], "L1,Top", "L1,Bot");
    CHECK_THROWS(compare_cam_files(plots(false), eq, limits));
}

TEST_CASE("Coaxial blind holes on different spans do not share a barrel", "[cam-compare]") {
    auto files = plots(false);
    const auto pad = files.copper.back();
    files.copper.resize(4, pad);
    replace(files.copper[1], "L2,Bot", "L2,Inr");
    replace(files.copper[2], "L2,Bot", "L3,Inr");
    replace(files.copper[3], "L2,Bot", "L4,Bot");
    for (int n : {2, 3}) replace(files.copper[n], "TO.N,RF", "TO.N,OTHER");
    files.drills.push_back(files.drills.front());
    replace(files.drills[1], "Plated,1,2", "Plated,3,4");
    CHECK(compare_cam_files(files, files, limits).pass());
    auto eq = files;
    eq.drills.pop_back();
    const auto r = compare_cam_files(files, eq, limits);
    CHECK(has(r, D::UnexpectedDrill));
    CHECK(has(r, D::Open));
    CHECK_FALSE(r.pass());
}

const Fillet joint{"R1", "1", Mount::Surface, {0, 0}, 0};
const Station side{"side", Modality::Optical, 0, 45};
const Station top{"top", Modality::Optical};
const Station beam{"beam", Modality::Xray, 0, 45};
const Body connector{"J2", {1000, -500, 1500, 500}, 0, 2500};
const Body shield{"SH1", {-100, -100, 100, 100}, 500, 1200};
const Body capacitor{"C7", {2000, -500, 3000, 500}, 0, 5000, true, false, 0, true};

TEST_CASE("Each viewing sector keeps all intersections and the nearest blocker", "[cam-compare]") {
    const Fillet clear{"J3", "A", Mount::ThroughHole, {0, 3000}, 150};
    const auto rows = inspect({joint, clear}, {connector, capacitor}, {side, top});
    REQUIRE(rows.size() == 2);
    const auto& a = rows[0];
    CHECK(a.visibility == 0.5);
    REQUIRE(a.rays.size() == 2);
    CHECK(a.rays[0].blocked);
    CHECK_FALSE(a.rays[1].blocked);
    REQUIRE(a.blocked.size() == 1);
    CHECK(a.blocked[0].blocker == "J2");
    CHECK(a.blocked[0].height_um == 2500);
    CHECK(a.blocked[0].entry_um.x == Approx(1000));
    CHECK(a.blocked[0].entry_z_um == Approx(1000));
    CHECK(a.blocked[0].horizon_deg == Approx(68.19859051));
    REQUIRE(a.intersections.size() == 2);
    CHECK(a.intersections[1].blocker == "C7");
    CHECK(rows[1].visibility == 1);
    CHECK(rows[1].intersections.empty());
    const auto text = inspection_json(rows);
    valid_json(text);
    CHECK(inspection_json(inspect({clear, joint}, {capacitor, connector}, {top, side})) == text);
    auto blocked = inspect({joint}, {shield, connector}, {top, side}).front();
    CHECK(blocked.visibility == 0);
    CHECK(blocked.blocked.back().blocker == "SH1");
    CHECK(blocked.blocked.back().horizon_deg == 90);
}

TEST_CASE("AOI respects the exact solid, face and rim directions", "[cam-compare]") {
    auto cap = capacitor;
    CHECK(inspect({joint}, {cap}, {side}).front().visibility == 0);
    CHECK(inspect({joint}, {cap}, {top}).front().visibility == 1);
    cap.bounds = {-500, -500, 500, 500};
    CHECK(inspect({joint}, {cap}, {top}).front().visibility == 0);
    cap.bounds = {-3000, -500, -2000, 500};
    CHECK(inspect({joint}, {cap}, {side}).front().visibility == 1);
    auto tangent = joint;
    tangent.position.y = 500;
    CHECK(inspect({tangent}, {capacitor}, {side}).front().visibility == 0);
    tangent.position.y += 1;
    CHECK(inspect({tangent}, {capacitor}, {side}).front().visibility == 1);
    auto rotated = connector;
    rotated.rotation_deg = 90;
    tangent.position.y = 300;
    CHECK(inspect({tangent}, {rotated}, {side}).front().visibility == 1);
    auto cone = side;
    cone.half_angle_deg = 35;
    cone.rim_rays = 4;
    const auto row = inspect({joint}, {connector}, {cone}).front();
    CHECK(row.rays.size() == 5);
    CHECK(row.visibility > 0);
    CHECK(row.visibility < 1);
    auto back = side;
    back.id = "back";
    back.bottom = true;
    rotated.bottom = true;
    auto tht = joint;
    tht.bottom = true;
    tht.mount = Mount::ThroughHole;
    const auto both = inspect({joint, tht}, {rotated}, {side, back});
    CHECK(both.front().visibility == 1);
    CHECK(both.back().visibility == 0);
}

TEST_CASE("AXI keeps the transmitting body and the opaque shadow", "[cam-compare]") {
    auto transparent = connector;
    transparent.xray_opaque = false;
    const auto xray = inspect({joint}, {transparent}, {beam}).front();
    CHECK(xray.visibility == 1);
    CHECK(xray.rays.front().overlap);
    CHECK(xray.rays.front().attenuation_risk);
    const auto rows = inspect({joint}, {transparent, capacitor}, {beam});
    REQUIRE(rows[0].blocked.size() == 1);
    CHECK(rows[0].blocked.front().blocker == "C7");
    CHECK(rows[0].intersections.front().opaque == false);
    CHECK(rows[0].visibility == 0);
    valid_json(inspection_json(rows));
}

TEST_CASE("Missing heights or cones cannot certify visibility", "[cam-compare]") {
    auto bad = connector;
    bad.top_um = 0;
    CHECK_THROWS(inspect({joint}, {bad}, {top}));
    bad.top_um = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS(inspect({joint}, {bad}, {top}));
    CHECK_THROWS(inspect({joint}, {}, {}));
    auto back = top;
    back.bottom = true;
    CHECK_THROWS(inspect({joint}, {}, {back}));
    CHECK_THROWS(inspect({}, {}, {side}));
    auto cone = top;
    cone.half_angle_deg = 30;
    CHECK_THROWS(inspect({joint}, {}, {cone}));
}

} // namespace
