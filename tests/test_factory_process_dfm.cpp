// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <numbers>

#include "kr/factory_process_dfm.hpp"

using namespace kr;

namespace {

using Audit = FactoryProcessDfmAuditor;
using Status = FactoryStatus;

bool has(const FactoryReport& report, const std::string& rule) {
    return std::any_of(report.findings.begin(), report.findings.end(),
                       [&](const FactoryFinding& finding) { return finding.rule == rule; });
}

const WaveTool wave{2000, 250, 500, 300};
const PressTool press{1500, 500, 1000, 300};
const CoatingProfile coat{250, 100, 750};
const FinishProfile finishes{"F.Cu", "User.1", "User.2", 250, 500};
const StrainProfile strain{3000, 5000, 15};

KiCadPcb panel(const std::string& extra = {}) {
    return read_kicad_pcb(R"((kicad_pcb (version 20241229) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net "RF")
      (gr_rect (start 0 0) (end 20 15) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
      (segment (start 2 2) (end 4 2) (width 1) (layer "F.Cu") (net "RF"))
      )" + extra + ")");
}

ThievingProfile pattern(ThievingPattern kind) {
    return {"F.Cu", kind, 1000, 400, 500, 300, 1000, 0.1,
            SignalExclusions{{"RF"}, {Shape::rect(7000, 3000, 9000, 12500)}}};
}

}  // namespace

TEST_CASE("Absent factory data cannot certify an operation", "[factory-dfm]") {
    const FactoryBody part{"C", Shape::circle({}, 100), true, {}, false};
    CHECK(Audit::selective_wave({}, {}, {}, {}).status == Status::Unknown);
    CHECK(Audit::press_fit({}, {}, {}).status == Status::Unknown);
    CHECK(Audit::pin_in_paste({}, {}).status == Status::Unknown);
    CHECK(Audit::coating({}, {}).status == Status::Unknown);
    CHECK(Audit::specialty_fab({}, {}).status == Status::Unknown);
    CHECK(Audit::depanel({}, {}, part, StrainPart::Bga, {}, 0).status == Status::Unknown);
    CHECK(Audit::selective_wave(wave, {}, {}, {part}).status == Status::Unknown);
    CHECK(Audit::press_fit(press, {}, {part}).status == Status::Unknown);
    CHECK(Audit::press_fit(PressTool{0, 500, 500, 0}, {}, {}).status == Status::Unknown);
    CHECK(Audit::selective_wave(WaveTool{std::numeric_limits<double>::quiet_NaN(), 0, 0, 0}, {}, {}, {})
              .status == Status::Unknown);
}

TEST_CASE("Wave nozzle sweeps the approach at the specified height on the underside only", "[factory-dfm]") {
    const Transform mirror{{5000, 0}, 0, true};
    FactoryBody part{"R1", mirror.apply(Shape::rect(1000, 1250, 2000, 1600)), true, 500, false};
    const auto check = [&] { return Audit::selective_wave(wave, {}, {8000, 0}, {part}); };
    CHECK(has(check(), "nozzle_collision"));
    part.bottom = false;
    CHECK(check().status == Status::Pass);
    part.bottom = true;
    part.height_um = 499;
    CHECK(check().status == Status::Pass);
    part.height_um = 501;
    part.body = Shape::circle({8000, 1650}, 100);
    CHECK(has(check(), "wave_shadow"));
    part.body = Shape::circle({8000, 1651}, 100);
    CHECK(check().status == Status::Pass);
}

TEST_CASE("Intrusive reflow compares post-shrink metal with barrel plus fillet", "[factory-dfm]") {
    PasteProfile profile{AssemblyClass::Class2, 200, 0.5, 100};
    PasteJoint joint{"J1.2", 1000, std::numbers::pi / 4 - 0.5, 1000, 0.025, {0, 0, 2000, 2000}, {}};
    const auto check = [&] { return Audit::pin_in_paste(profile, joint); };
    const auto result = check();
    CHECK(result.barrel_mm3 == Catch::Approx(0.5));
    CHECK(result.required_metal_mm3 == Catch::Approx(0.4));
    CHECK(result.wet_paste_mm3 == Catch::Approx(0.8));
    CHECK(result.delivered_metal_mm3 == Catch::Approx(0.4));
    CHECK(result.fill_fraction == Catch::Approx(0.75));
    CHECK(result.status == Status::Pass);
    profile.assembly_class = AssemblyClass::Class3;
    CHECK(has(check(), "barrel_underfill"));
    joint.aperture.x1 = 2625;
    joint.adjacent_pads = {Shape::rect(2725, 0, 3000, 1000)};
    CHECK(check().status == Status::Pass);
    joint.aperture.x1 += 1;
    CHECK(has(check(), "paste_bridge"));
    joint.aperture.x1 = 1999;
    profile.assembly_class = AssemblyClass::Class2;
    CHECK(has(check(), "barrel_underfill"));
    joint.pin_area_mm2 = 1;
    CHECK(check().status == Status::Unknown);
}

TEST_CASE("Press insertion reserves separate head and anvil envelopes", "[factory-dfm]") {
    FactoryBody part{"D2", Shape::circle({1600, 0}, 100), true, 501, false};
    const auto check = [&] { return Audit::press_fit(press, {}, {part}); };
    CHECK(has(check(), "anvil_collision"));
    part.height_um = 200;
    CHECK(check().status == Status::Pass);
    part.fragile = true;
    CHECK(has(check(), "anvil_collision"));
    part.bottom = false;
    CHECK(check().status == Status::Pass);
    part.body = Shape::circle({1100, 0}, 100);
    CHECK(has(check(), "head_collision"));
}

TEST_CASE("Coating margins, bleed, capillaries and required coverage are independent", "[factory-dfm]") {
    CoatingSite site{"J3", Shape::rect(0, 0, 500, 500), false, {{-250, -250, 750, 750}}, {}, {}, {}};
    const auto check = [&] { return Audit::coating(coat, site); };
    CHECK(check().status == Status::Pass);
    site.exclusions.front().x0 += 1;
    CHECK(has(check(), "coat_margin"));
    site.exclusions.clear();
    CHECK(has(check(), "missing_exclusion"));
    site.exclusions = {{-250, -250, 750, 750}};
    site.wet_regions = {{-1000, 0, -750, 500}};
    site.channels = {{{-750, 200}, {0, 200}}};
    CHECK(has(check(), "capillary_wick"));
    site.channels.front().insert(site.channels.front().begin() + 1, {-500, 400});
    CHECK(check().status == Status::Pass);
    site.channels.clear();
    site.wet_regions.front().x1 = -100;
    CHECK(has(check(), "coat_bleed"));
    site.must_coat = true;
    CHECK(has(check(), "coat_excluded"));
    CHECK(has(check(), "missing_coat"));
    site.exclusions.clear();
    site.wet_regions = {{-100, -100, 600, 600}};
    CHECK(check().status == Status::Pass);
    site.shadows = {Shape::circle({500, 500}, 50)};
    CHECK(has(check(), "coat_shadow"));
}

TEST_CASE("Finish artwork needs the specified layer and clear plating tools", "[factory-dfm]") {
    FinishFeature feature{"J4", FabFinish::GoldFinger, "F.Cu", Shape::rect(0, 0, 500, 500)};
    const auto far = Shape::rect(1000, 0, 1500, 500);
    const auto near = Shape::rect(749, 0, 1000, 500);
    CHECK(Audit::specialty_fab(finishes, feature).status == Status::Unknown);
    CHECK(Audit::specialty_fab(finishes, feature, far, far).status == Status::Pass);
    const auto report = Audit::specialty_fab(finishes, feature, near, near);
    CHECK(has(report, "finger_bevel"));
    CHECK(has(report, "plating_bar"));
    feature.finish = FabFinish::PeelableMask;
    CHECK(has(Audit::specialty_fab(finishes, feature), "finish_layer"));
    feature.layer = "User.1";
    CHECK(Audit::specialty_fab(finishes, feature).status == Status::Pass);
    feature.finish = FabFinish::CarbonInk;
    CHECK(has(Audit::specialty_fab(finishes, feature), "finish_layer"));
    feature.layer = "User.2";
    CHECK(Audit::specialty_fab(finishes, feature).status == Status::Pass);
}

TEST_CASE("Panel rotation preserves strain grading against a finite score and a wide tab", "[factory-dfm]") {
    const Transform panel_frame{{25000, 12000}, 90, false};
    BreakLine cut{panel_frame.apply(Vec2{}), panel_frame.apply(Vec2{10000, 0}), 200, false};
    FactoryBody part{"C5", panel_frame.apply(Shape::rect(0, 3100, 2000, 4350)), false, {}, true};
    const auto check = [&](Vec2 axis, double length) {
        return Audit::depanel(strain, cut, part, StrainPart::Mlcc, axis, length);
    };
    const auto score = check({0, -1}, 2000);
    REQUIRE(has(score, "score_strain"));
    CHECK(score.findings.at(0).high_risk);
    CHECK_FALSE(check({1, 0}, 2000).findings.at(0).high_risk);
    CHECK_FALSE(check({0, 1}, 1600).findings.at(0).high_risk);
    CHECK(check({}, 2000).status == Status::Unknown);
    cut.half_width_um = 0;
    CHECK(check({0, 1}, 2000).status == Status::Pass);
    cut.mouse_bite = true;
    CHECK(check({1, 0}, 2000).findings.at(0).high_risk);
    for (auto kind : {StrainPart::Bga, StrainPart::Crystal, StrainPart::Qfn, StrainPart::Connector})
        CHECK(has(Audit::depanel(strain, cut, part, kind, {}, 0), "tab_strain"));
    part.body = panel_frame.apply(Shape::circle({20000, 0}, 200));
    CHECK(check({1, 0}, 2000).status == Status::Pass);
}

TEST_CASE("Density targeting never overfills cells or changes signal copper", "[factory-dfm]") {
    const auto board = panel();
    for (auto kind : {ThievingPattern::Dot, ThievingPattern::Square, ThievingPattern::Crosshatch}) {
        const auto p = pattern(kind);
        const auto result = CopperThievingGenerator::generate(board, p);
        INFO(result.issue);
        REQUIRE(result.issue.empty());
        REQUIRE(result.cells.size() == 12);
        REQUIRE_FALSE(result.centres_um.empty());
        CHECK(result.edits.append_raw_elements ==
              CopperThievingGenerator::generate(board, p).edits.append_raw_elements);
        CHECK(result.cells.at(0).before > p.target_fraction);
        CHECK(result.cells.at(0).after == result.cells.at(0).before);
        const double area = 0.04 * (kind == ThievingPattern::Dot ? std::numbers::pi :
                                    kind == ThievingPattern::Square ? 4.0 : 2.5);
        double added = 0;
        for (const auto& cell : result.cells) {
            CHECK(cell.after <= std::max(p.target_fraction, cell.before));
            added += (cell.after - cell.before) * cell.board_mm2;
        }
        CHECK(added == Catch::Approx(area * static_cast<double>(result.centres_um.size())));
        CHECK(result.cells.back().after > result.cells.back().before);
        for (Vec2 c : result.centres_um) {
            CHECK(std::min({c.x, c.y, 20000 - c.x, 15000 - c.y}) >= p.pullback_um + 200);
            CHECK(dist_point_shape(c, p.signals->regions.front()) >= p.signal_gap_um + 200);
            CHECK(dist_point_segment(c, {2000, 2000}, {4000, 2000}) >= p.signal_gap_um + 700);
        }
        const auto edited = read_kicad_pcb(board.write_with_edits(result.edits));
        REQUIRE(edited.segments.size() == 1);
        CHECK(edited.segments.front().net_name == "RF");
        CHECK(edited.segments.front().width_um == 1000);
        CHECK(edited.zones.empty());
        CHECK(edited.footprints.empty());
        const auto tag = kind == ThievingPattern::Dot ? "gr_circle" :
                         kind == ThievingPattern::Square ? "gr_rect" : "gr_poly";
        CHECK(edited.root.find_all(tag).size() == result.centres_um.size() +
              (kind == ThievingPattern::Square ? 1u : 0u));
        CHECK_FALSE(CopperThievingGenerator::generate(edited, p).issue.empty());
    }
}

TEST_CASE("Thieving stays clear of pads, tracks, arcs, vias, fill, cutouts and opposite-side RF", "[factory-dfm]") {
    const auto board = panel(R"(
      (gr_rect (start 12 9) (end 16 13) (layer "Edge.Cuts"))
      (footprint "A" (at 4.5 8.5) (layer "B.Cu")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "B.Cu") (clearance 0.6)))
      (segment (start 2 5) (end 6 5) (width 0.8) (layer "B.Cu"))
      (arc (start 11.5 4.5) (mid 13.5 2.5) (end 15.5 4.5) (width 0.6) (layer "B.Cu"))
      (via (at 17.5 7.5) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu"))
      (zone (layer "B.Cu") (fill yes)
        (polygon (pts (xy 1 11) (xy 5 11) (xy 5 14) (xy 1 14)))
        (filled_polygon (pts (xy 1 11) (xy 4 11) (xy 4 14) (xy 1 14))))
      (zone (layer "F.Cu") (keepout (copperpour not_allowed))
        (polygon (pts (xy 17 1) (xy 19 1) (xy 19 4) (xy 17 4))))
    )");
    auto p = pattern(ThievingPattern::Dot);
    p.layer = "B.Cu";
    p.target_fraction = 1;
    const auto result = CopperThievingGenerator::generate(board, p);
    INFO(result.issue);
    REQUIRE(result.issue.empty());
    REQUIRE_FALSE(result.centres_um.empty());
    REQUIRE(board.zones.size() == 2);
    REQUIRE(board.zones.back().is_keepout);
    for (Vec2 c : result.centres_um) {
        CHECK(dist_point_segment(c, {2000, 2000}, {4000, 2000}) >= 1700);
        CHECK(dist_point_segment(c, {2000, 5000}, {6000, 5000}) >= 900);
        CHECK(dist_point_shape(c, Shape::rect(3500, 7500, 5500, 9500)) >= 800);
        CHECK(board.arcs.at(0).distance_um(c) >= 800);
        CHECK(norm(c - Vec2{17500, 7500}) >= 1000);
        CHECK(dist_point_shape(c, board.zones.front().area()) >= 500);
        CHECK(dist_point_shape(c, board.zones.back().area()) >= 1200);
        CHECK(dist_point_shape(c, Shape::rect(12000, 9000, 16000, 13000)) >= 700);
    }
}

TEST_CASE("A missing inventory, unknown geometry or invalid pitch yields no copper", "[factory-dfm]") {
    const auto board = panel();
    auto p = pattern(ThievingPattern::Square);
    const auto refused = [&](const std::optional<ThievingProfile>& profile) {
        const auto result = CopperThievingGenerator::generate(board, profile);
        CHECK_FALSE(result.issue.empty());
        CHECK(result.edits.empty());
    };
    refused({});
    p.layer = "In3.Cu";
    refused(p);
    p.layer = "F.Cu";
    p.pitch_um = 699;
    refused(p);
    p.pitch_um = 1000;
    p.signals->nets = {"missing"};
    refused(p);
    p.signals->nets.clear();
    p.signals->regions.push_back({});
    refused(p);
    p.signals.reset();
    refused(p);
    const auto empty = read_kicad_pcb(R"((kicad_pcb (version 20241229) (layers (0 "F.Cu" signal))))");
    CHECK_FALSE(CopperThievingGenerator::generate(empty, pattern(ThievingPattern::Dot)).issue.empty());
}
