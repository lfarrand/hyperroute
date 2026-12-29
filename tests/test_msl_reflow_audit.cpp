// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "kr/kicad_pcb.hpp"
#include "kr/msl_reflow_audit.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;
using enum ReflowStage;
using enum ReflowAlloy;
using Auditor = MslReflowAuditor;

constexpr int hour = 3600;
const ReflowProfile hot{SAC305, 260};
const ReflowProfile low{SnBi, 185};
const ReflowProfile lead{SnPb, 220};
const std::vector<ReflowPass> two_sides{{Bottom, hour, hot}, {Top, 2 * hour, hot}};

KiCadFootprint footprint(std::string ref, std::string side = "B.Cu") {
    KiCadFootprint fp;
    fp.reference = std::move(ref);
    fp.layer = std::move(side);
    fp.mpn = "AX-01";
    return fp;
}

ReflowPart device(Msl level = Msl::M3) {
    ReflowPart p;
    p.ordering_code = "AX-01";
    p.msl = level;
    p.rated_peak_c = 260;
    p.max_reflow_passes = 3;
    p.thickness_mm = 1;
    p.body_volume_mm3 = 50;
    p.mass_g = 0.05;
    p.wettable_area_mm2 = 6;
    p.lot = "A1";
    p.dry_pack = DryPack::Verified;
    p.opened_s = 0;
    return p;
}

MslReflowReport run(const ReflowPart& p, const std::vector<ReflowPass>& passes = two_sides) {
    KiCadPcb board;
    board.footprints.push_back(footprint("U1"));
    return Auditor::audit(board, {{"U1", p}}, passes);
}

bool has(const ReflowAssessment& a, std::string_view code, std::size_t pass = 0) {
    return std::any_of(a.findings.begin(), a.findings.end(), [&](const auto& f) {
        return f.code == code && f.pass == pass;
    });
}

detail::JsonValue parse(const MslReflowReport& report) {
    detail::JsonValue root;
    std::string error;
    const auto json = report.json();
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    return root;
}

TEST_CASE("Floor life includes previous exposure and continues after first reflow", "[msl676]") {
    for (const auto& [msl, life] : std::map<Msl, int>{{Msl::M2, 8760}, {Msl::M2A, 672}, {Msl::M3, 168},
                                                     {Msl::M4, 72}, {Msl::M5, 48}, {Msl::M5A, 24}}) {
        auto p = device(msl);
        p.prior_exposure_h = life - 1;
        const auto report = run(p);
        const auto& a = report.parts.front();
        REQUIRE(a.floor_limit_h == life);
        CHECK(a.exposures[0].floor_used_h == life);
        CHECK(a.exposures[1].floor_used_h == life + 1);
        CHECK_FALSE(has(a, "floor_life_exceeded", 1));
        CHECK(has(a, "floor_life_exceeded", 2));
        CHECK(a.bake_required);
        const auto row = parse(report).obj_val.at("parts").arr_val.at(0);
        CHECK(row.obj_val.at("dry_pack_required").bool_val);
        CHECK(row.obj_val.at("dry_before_pack").bool_val == (msl != Msl::M2));
    }
    auto p = device(Msl::M1);
    p.opened_s.reset();
    p.dry_pack = DryPack::Unknown;
    p.rh_percent = 85;
    CHECK(run(p).clear());
    CHECK(run(p).json().find("unlimited") != std::string::npos);
    p.rh_percent = 86;
    CHECK(has(run(p).parts[0], "ambient_outside_floor_limits", 1));
}

TEST_CASE("A qualified bake restarts the clock, MSL 6 needs both bake and label", "[msl676]") {
    auto p = device(Msl::M6);
    CHECK(has(run(p).parts[0], "missing_time_on_label"));
    CHECK(has(run(p).parts[0], "label_bake_required", 1));
    CHECK(run(p).traveler().find("supplier bake") != std::string::npos);
    p.bake_completed_s = hour;
    p.label_limit_h = 1;
    p.prior_exposure_h = 200;
    CHECK(run(p).clear());
    CHECK(run(p).traveler().find("mandatory label bake") != std::string::npos);
    p.label_limit_h = 0.5;
    CHECK(has(run(p).parts[0], "floor_life_exceeded", 2));
    CHECK_FALSE(run(p).parts[0].bake);
    p = device();
    p.dry_pack = DryPack::Wet;
    p.bake_completed_s = hour + 1;
    const auto a = run(p).parts[0];
    CHECK(has(a, "wet_pack_requires_bake", 1));
    CHECK_FALSE(has(a, "wet_pack_requires_bake", 2));
    CHECK(a.bake_required);
    p.bake_completed_s = hour;
    CHECK(run(p).clear());
    p.bake_completed_s.reset();
    p.dry_pack = DryPack::Unknown;
    p.opened_s = 2 * hour;
    CHECK(has(run(p).parts[0], "dry_pack_unverified", 1));
    CHECK(has(run(p).parts[0], "opening_time_unknown_or_late", 1));
}

TEST_CASE("User bake options follow thickness, MSL and length of overrun", "[msl676]") {
    auto p = device(Msl::M4);
    auto schedule = [&](double thickness, int excess) {
        p.thickness_mm = thickness;
        p.prior_exposure_h = 72 + excess - 2;
        return run(p).parts[0].bake;
    };
    CHECK(schedule(0.4, 72).value().hours_125 == 1);
    CHECK(schedule(0.8, 73).value().hours_125 == 4);
    CHECK(schedule(1.4, 72).value().hours_125 == 6);
    CHECK(schedule(1.4, 73).value().hours_125 == 9);
    CHECK(schedule(1.41, 72).value().hours_125 == 20);
    CHECK(schedule(2, 73).value().hours_125 == 34);
    CHECK(schedule(2, 73).value().hours_90 == 120);
    CHECK(schedule(2, 73).value().hours_40 == 1128);
    CHECK(schedule(2.01, 72).value().hours_125 == 48);
    CHECK_FALSE(schedule(4.51, 73));
    p.stacked_die_or_large_bga = true;
    CHECK(schedule(3, 73).value().hours_125 == 96);
    CHECK_FALSE(schedule(3, 73).value().hours_90);
    CHECK(run(p).traveler().find("96 h") != std::string::npos);
    p.ambient_c = 31;
    CHECK_FALSE(schedule(1, 73));
    p = device(Msl::M2);
    p.ambient_c = 29;
    p.rh_percent = 55;
    p.prior_exposure_h = 8760;
    CHECK_FALSE(run(p).parts[0].bake_required);
    CHECK_FALSE(run(p).clear());
}

TEST_CASE("A later bake cannot erase an earlier expired pass or downgrade its required bake", "[msl676]") {
    auto p = device(Msl::M5A);
    p.thickness_mm = 1.6;
    p.prior_exposure_h = 100;
    p.bake_completed_s = 2 * hour;
    const auto a = run(p, {{Bottom, hour, hot}, {Top, 27 * hour, hot}}).parts[0];
    CHECK(a.exposures[0].floor_used_h == 101);
    CHECK(a.exposures[1].floor_used_h == 25);
    CHECK(has(a, "floor_life_exceeded", 1));
    CHECK(has(a, "floor_life_exceeded", 2));
    CHECK(a.bake.value().hours_125 == 48);
    p.rh_percent = 65;
    p.prior_exposure_h = 0;
    const auto outside = run(p);
    CHECK(outside.parts[0].bake_required);
    CHECK_FALSE(outside.parts[0].bake);
}

TEST_CASE("Package classification boundaries differ across reflow alloys", "[msl676]") {
    CHECK(Auditor::classification_c(SAC305, 1.59, 2500) == 260);
    CHECK(Auditor::classification_c(SAC305, 1.6, 349) == 260);
    CHECK(Auditor::classification_c(SAC305, 1.6, 350) == 250);
    CHECK(Auditor::classification_c(SAC305, 2.5, 2000) == 250);
    CHECK(Auditor::classification_c(SAC305, 2.5, 2001) == 245);
    CHECK(Auditor::classification_c(SAC305, 2.51, 349) == 250);
    CHECK(Auditor::classification_c(SAC305, 2.51, 350) == 245);
    CHECK(Auditor::classification_c(SnPb, 2.49, 349) == 235);
    CHECK(Auditor::classification_c(SnPb, 2.5, 349) == 220);
    CHECK(Auditor::classification_c(SnPb, 1, 350) == 220);
    CHECK(Auditor::classification_c(SnBi, 3, 5000) == 190);
    CHECK_THROWS_AS(Auditor::classification_c(SAC305, 0, 350), std::invalid_argument);
}

TEST_CASE("A double-sided assembly exposes only fitted and heated parts on each pass", "[msl676]") {
    KiCadPcb board;
    board.footprints = {footprint("U2"), footprint("L1"), footprint("J1", "F.Cu"),
                        footprint("U1"), footprint("R1"), footprint("U3")};
    board.footprints.back().dnp = true;
    std::map<std::string, ReflowPart> evidence;
    for (const auto& fp : board.footprints) evidence[fp.reference] = device();
    evidence["J1"].rated_peak_c = 240;
    evidence["L1"].mass_g = 3;
    evidence["U1"].msl = Msl::M4;
    evidence["U1"].prior_exposure_h = 71;
    evidence["U1"].max_reflow_passes = 2;
    evidence["U2"].max_reflow_passes = 1;
    evidence["R1"].rated_peak_c.reset();
    auto recipe = two_sides;
    recipe.push_back({WaveSelective, 3 * hour, lead, {"U1"}});
    const auto report = Auditor::audit(board, evidence, recipe);
    REQUIRE(report.parts.size() == 5);
    const auto& rows = report.parts;
    CHECK(rows[0].reference == "J1");
    CHECK(rows[0].exposures.size() == 1);
    CHECK(has(rows[0], "rated_peak_exceeded", 2));
    CHECK(has(rows[1], "drop_risk_move_to_front_or_glue", 2));
    CHECK(has(rows[2], "missing_peak_rating"));
    CHECK(has(rows[3], "floor_life_exceeded", 2));
    CHECK(has(rows[3], "max_reflow_passes_exceeded", 3));
    CHECK(has(rows[4], "max_reflow_passes_exceeded", 2));
    CHECK(rows[4].exposures.size() == 2);
    CHECK_FALSE(report.clear());
    CHECK(report.traveler().find("125 C for 6 h") != std::string::npos);
    CHECK(report.traveler().find("rated_peak_exceeded | rated 240 C") != std::string::npos);
    CHECK(report.traveler().find("max_reflow_passes_exceeded | limit 2") != std::string::npos);
    CHECK(report.traveler().find("0.5 g/mm^2") != std::string::npos);
    CHECK_FALSE(parse(report).obj_val.at("clear").bool_val);
    std::reverse(board.footprints.begin(), board.footprints.end());
    const auto again = Auditor::audit(board, evidence, recipe);
    CHECK(again.json() == report.json());
    CHECK(again.traveler() == report.traveler());
}

TEST_CASE("Mixed alloys, profile bounds and package peak are independent", "[msl676]") {
    auto p = device();
    p.ball_alloy = SAC305;
    CHECK(has(run(p, {{Bottom, 0, low}}).parts[0], "snbi_sac_non_wetting", 1));
    CHECK(parse(run(p)).obj_val.at("parts").arr_val.at(0).obj_val.at("ball_alloy").str_val == "SAC305");
    p.ball_alloy = SnPb;
    CHECK(has(run(p, {{Bottom, 0, low}}).parts[0], "brittle_bi_pb", 1));
    p.ball_alloy.reset();
    p.thickness_mm = 2.5;
    p.body_volume_mm3 = 2000;
    CHECK(has(run(p).parts[0], "classification_peak_exceeded", 1));
    p.body_volume_mm3.reset();
    CHECK(has(run(p).parts[0], "package_dimensions_missing", 1));
    CHECK(run(p, {{Bottom, 0, low}}).clear());
    p = device();
    ReflowProfile custom{SAC305, 238, 60, 3, 6};
    CHECK(has(run(p, {{Bottom, 0, custom}}).parts[0], "peak_outside_profile", 1));
    custom.custom = true;
    CHECK(run(p, {{Bottom, 0, custom}}).clear());
    custom.tal_s = 151;
    CHECK(has(run(p, {{Bottom, 0, custom}}).parts[0], "tal_or_ramp_outside_classification_profile", 1));
    custom.tal_s = 90;
    custom.ramp_up_c_s = 3.1;
    CHECK_FALSE(run(p, {{Bottom, 0, custom}}).clear());
    p.max_reflow_passes = 4;
    CHECK(has(run(p, {{Bottom, 0, hot}, {Top, 1, hot}, {Top, 2, hot}, {Top, 3, hot}}).parts[0],
              "supplier_review_over_three_passes", 4));
}

TEST_CASE("Retention screens inverted remelt only and records explicit glue dots", "[msl676]") {
    auto p = device();
    CHECK(run(p).clear()); // small QFN
    p.mass_g = 0.003;
    p.wettable_area_mm2 = 1;
    CHECK(run(p).clear()); // 0603
    p.mass_g = 0.0465;
    const auto edge = run(p);
    CHECK(has(edge.parts[0], "borderline_retention", 2));
    CHECK(edge.parts[0].findings.front().severity == ReflowSeverity::Review);
    p.mass_g = 3;
    p.wettable_area_mm2 = 12;
    const auto heavy = run(p);
    CHECK(heavy.parts[0].loading_g_mm2 == 0.25);
    CHECK(has(heavy.parts[0], "drop_risk_move_to_front_or_glue", 2));
    CHECK(heavy.traveler().find("heuristic") != std::string::npos);
    CHECK(run(p, {{Bottom, 0, hot}, {Top, 1, low}}).clear());
    CHECK(run(p, {{Top, 0, hot}, {Bottom, 1, hot}}).clear());
    p.glue_dot_required = true;
    CHECK(run(p).clear());
    CHECK(run(p).traveler().find("apply and verify adhesive") != std::string::npos);
    p.glue_dot_required = false;
    p.wettable_area_mm2.reset();
    CHECK(has(run(p).parts[0], "retention_data_missing", 2));
}

TEST_CASE("Missing evidence never inherits a safe MSL or a similar ordering code", "[msl676]") {
    auto p = device(Msl::Unknown);
    p.max_reflow_passes.reset();
    p.lot = "lot\"\\\n";
    const auto report = run(p);
    CHECK_FALSE(report.clear());
    CHECK(has(report.parts[0], "missing_msl"));
    CHECK(has(report.parts[0], "missing_pass_rating"));
    CHECK(report.parts[0].findings.front().severity == ReflowSeverity::Unassessed);
    CHECK(report.traveler().find("unassessed") != std::string::npos);
    const auto row = parse(report).obj_val.at("parts").arr_val.at(0);
    CHECK(row.obj_val.at("lot").str_val == p.lot);
    CHECK(row.obj_val.at("msl").str_val == "unknown");
    CHECK(row.obj_val.at("dry_pack_required").kind == detail::JsonValue::Kind::Null);
    p = device();
    p.ordering_code += "-R";
    CHECK(has(run(p).parts[0], "ordering_code_unverified"));
    CHECK(has(run(p).parts[0], "missing_peak_rating"));
    KiCadPcb board;
    board.footprints.push_back(footprint("U1"));
    const auto missing = Auditor::audit(board, {}, {});
    CHECK(has(missing.parts[0], "missing_msl"));
    CHECK(has(missing.parts[0], "missing_lot"));
    CHECK(has(missing.parts[0], "no_placement_pass"));
    CHECK_FALSE(missing.clear());
    board.footprints.push_back(footprint("U1"));
    CHECK_THROWS_AS(Auditor::audit(board, {}, {}), std::invalid_argument);
}

TEST_CASE("Malformed measurements and impossible pass sequences are rejected", "[msl676]") {
    auto p = device();
    CHECK_THROWS_AS(run(p, {{Bottom, 2, hot}, {Top, 1, hot}}), std::invalid_argument);
    CHECK_THROWS_AS(run(p, {{Bottom, 1, hot, {"U1"}}}), std::invalid_argument);
    CHECK_THROWS_AS(run(p, {{WaveSelective, 1, hot, {"U2"}}}), std::invalid_argument);
    CHECK_THROWS_AS(run(p, {{WaveSelective, 1, hot, {"U1"}}}), std::invalid_argument);
    p.opened_s = -1;
    CHECK_THROWS_AS(run(p), std::invalid_argument);
    p.opened_s = 1;
    p.bake_completed_s = 0;
    CHECK_THROWS_AS(run(p), std::invalid_argument);
    p.bake_completed_s.reset();
    p.prior_exposure_h = -1;
    CHECK_THROWS_AS(run(p), std::invalid_argument);
    p.prior_exposure_h = 0;
    p.mass_g = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(run(p), std::invalid_argument);
}

} // namespace
