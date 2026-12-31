// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fuse_copper_footprint_audit.hpp"
#include "kr/finding_order.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <string_view>

namespace {
using namespace kr::reliability_preflight;
using kr::ViaFeature;
constexpr double inf = std::numeric_limits<double>::infinity();

// All curves and fabrication limits in these tests are synthetic.
I2tCurve damage(const char* source, Band band) {
    return {source, {5, 40}, {-40, 100}, {band}};
}

FaultPath path() {
    return {"F1", {10, 30}, {-10, 70},
            {"F1 sheet", {5, 15, 25, 40}, {-40, 20, 50, 100},
             {{4, 5}, {5, 6}, {4, 7}, {4, 6}, {3, 9}, {4, 7}, {4, 6}, {5, 7}, {4, 5}}},
            {{"T1", CopperKind::trace, damage("outer trace", {20, 25})},
             {"V1", CopperKind::via_barrel, damage("barrel", {12, 15})},
             {"N1", CopperKind::pad_escape_neck, damage("neck", {10, 13})}}};
}

PackagePad qfn() {
    kr::ViaProtection vippo;
    vippo.filled = vippo.capped = ViaFeature::Yes;
    return {"QFN", "U1.17", PadFunction::connect, "VSS", "U1 sheet", "VSS",
            4, {2, 3}, std::vector<PadVia>{{"V1", vippo, "Order 7"}}, {250, 255}, {120, 130}};
}

FootprintProcess fab() {
    return {"Fab A", {50, 75}, 100, 75,
            {{"green", {80, 20}}, {"white", {100, 20}}, {"matte black", {80, 25}}, {"red", {85, 15}}}};
}

const Finding& row(const Report& report, std::string_view name) {
    const auto it = std::ranges::find(report.findings, name, &Finding::audit);
    REQUIRE(it != report.findings.end());
    return *it;
}

TEST_CASE("The full path uses the lowest damage band and the interior fuse peak", "[item987]") {
    auto p = path();
    const auto safe = audit_fuse_path(p);
    CHECK(safe.order == Ordering::fuse_clears_first);
    REQUIRE(safe.report.findings.size() == 4);
    const auto& summary = safe.report.findings.front();
    CHECK(summary.details.at("limiting_feature") == "N1");
    CHECK(summary.measurements.at("clearing_a2s_low") == 3);
    CHECK(summary.measurements.at("clearing_a2s_high") == 9);
    CHECK(summary.measurements.at("damage_a2s_low") == 10);
    CHECK(summary.details.at("curve") == "F1 sheet");
    CHECK(to_json(safe.report) == to_json(audit_fuse_path(p).report));

    for (auto& feature : p.copper) {
        const auto initial = feature.damage.cells_a2s;
        feature.damage.cells_a2s = {{1, 2}};
        const auto fault = audit_fuse_path(p);
        CHECK(fault.order == Ordering::copper_fails_first);
        const auto& first = fault.report.findings.at(0);
        CHECK(first.details.at("limiting_feature") == feature.id);
        CHECK(first.details.at("damage_curve") == feature.damage.source);
        CHECK(first.measurements.at("damage_a2s_high") == 2);
        CHECK(kr::finding_group(first.details.at("code")) == kr::FindingGroup::Unreliable);
        feature.damage.cells_a2s = initial;
    }
    p.copper[1].damage.cells_a2s = {{10, 12}};
    const auto tied = audit_fuse_path(p);
    CHECK(tied.report.findings.at(0).details.at("limiting_feature") == "V1");
}

TEST_CASE("The audit withholds the order for contact or overlap at either limit", "[item987]") {
    auto p = path();
    for (auto band : {Band{2, 3}, Band{9, 11}, Band{8, 12}, Band{1, 15}, Band{4, 5}}) {
        p.copper[1].damage.cells_a2s = {band};
        const auto result = audit_fuse_path(p);
        CHECK(result.order == Ordering::indeterminate);
        const auto& first = result.report.findings.at(0);
        CHECK(first.verdict == Verdict::Unassessed);
        CHECK(first.details.at("limiting_feature") == "V1");
        CHECK(first.measurements.at("damage_a2s_low") == band.low);
        CHECK(first.details.at("order") == "indeterminate");
    }
    p.copper[0].damage.cells_a2s = {{1, 2}};
    const auto overlap = audit_fuse_path(p);
    CHECK(overlap.order == Ordering::indeterminate);
    CHECK(to_json(overlap.report).find("\"overall\":\"unassessed\"") != std::string::npos);
    p.copper[1].damage.ambient_edges_c.back() = 69;
    const auto outside = audit_fuse_path(p);
    CHECK(outside.order == Ordering::indeterminate);
    CHECK(std::ranges::all_of(outside.report.findings, [](const auto& r) {
        return r.verdict == Verdict::Unassessed;
    }));
}

TEST_CASE("Current and temperature select every cell on a common edge", "[item987]") {
    auto p = path();
    p.current_a = {5, 14};
    p.ambient_c = {-40, 19};
    p.copper[2].damage.cells_a2s = {{6, 8}};
    CHECK(audit_fuse_path(p).order == Ordering::fuse_clears_first);
    p.current_a = {15, 15};
    p.ambient_c = {20, 20};
    const auto edge = audit_fuse_path(p);
    CHECK(edge.order == Ordering::indeterminate);
    CHECK(edge.report.findings.at(0).measurements.at("clearing_a2s_high") == 9);
    p.current_a = {40, 40};
    p.ambient_c = {100, 100};
    CHECK(audit_fuse_path(p).order == Ordering::fuse_clears_first);
    p.copper[0].damage = {"foil", {5, 30, 40}, {0, 90, 100}, {{1, 2}, {2, 3}, {5, 6}, {2, 3}}};
    CHECK(audit_fuse_path(p).order == Ordering::copper_fails_first);
}

TEST_CASE("Missing data and curves outside their range cannot give an order", "[item987]") {
    auto p = path();
    SECTION("low current") { p.current_a.low = 4; }
    SECTION("high current") { p.current_a.high = 41; }
    SECTION("low temperature") { p.ambient_c.low = -41; }
    SECTION("high temperature") { p.ambient_c.high = 101; }
    SECTION("missing temperature") { p.ambient_c = {}; }
    SECTION("missing upper temperature") { p.ambient_c = {-10}; }
    SECTION("no current") { p.current_a = {0, 0}; }
    SECTION("empty path") { p.copper.clear(); }
    SECTION("no fuse") { p.fuse.clear(); }
    SECTION("no source") { p.clearing.source = "  "; }
    SECTION("duplicate feature") { p.copper[2].id = "T1"; }
    SECTION("missing edge") { p.clearing.current_edges_a.clear(); }
    SECTION("repeated edge") { p.clearing.ambient_edges_c[1] = -40; }
    SECTION("bad range") { p.current_a = {30, 10}; }
    SECTION("invalid edge") { p.clearing.current_edges_a.back() = inf; }
    SECTION("missing cell") { p.clearing.cells_a2s.pop_back(); }
    SECTION("missing row") { p.clearing.cells_a2s.resize(6); }
    SECTION("invalid band") { p.clearing.cells_a2s[4] = {3, 2}; }
    SECTION("zero damage") { p.copper[2].damage.cells_a2s[0].low = 0; }
    SECTION("bad copper limit") { p.copper[0].damage.cells_a2s[0].high = inf; }
    SECTION("unknown feature") { p.copper[0].kind = CopperKind::unknown; }
    SECTION("invalid feature") { p.copper[0].kind = static_cast<CopperKind>(99); }
    SECTION("missing feature name") { p.copper[0].id.clear(); }
    SECTION("invalid temperature") { p.clearing.ambient_edges_c[0] = -300; }
    SECTION("invalid data") { p.clearing.current_edges_a[0] = -1; }
    SECTION("zero fault") { p.clearing.current_edges_a[0] = 0; p.current_a.low = 0; }
    const auto result = audit_fuse_path(p);
    CHECK(result.order == Ordering::indeterminate);
    CHECK(result.report.findings.at(0).verdict == Verdict::Unassessed);
    CHECK(kr::finding_symptom(result.report.findings.at(0).details.at("code")) == "rule-not-supported");
}

TEST_CASE("Only an explicit fill and cap order gives via credit", "[item987]") {
    auto pad = qfn();
    const auto inspect = [&] { return audit_package_pad(pad, fab(), "green"); };
    auto& via = pad.vias->front();
    auto& v = via.protection;
    v.filled = v.capped = ViaFeature::No;
    const auto open = inspect();
    const auto& risk = row(open, "via wicking");
    CHECK(risk.verdict == Verdict::Fail);
    CHECK(risk.details.at("via") == "V1");
    CHECK(risk.details.at("first_assembly_limit") == "true");
    v.tent_front = ViaFeature::Yes;
    const auto tented = inspect();
    CHECK(row(tented, "via wicking").verdict == Verdict::Fail);
    CHECK(row(tented, "via wicking").details.at("tent_front") == "yes");
    v = {};
    CHECK(row(inspect(), "via wicking").verdict == Verdict::Unassessed);
    v.filled = ViaFeature::Yes;
    CHECK(row(inspect(), "via wicking").verdict == Verdict::Unassessed);
    v.capped = ViaFeature::Yes;
    CHECK(row(inspect(), "via wicking").verdict == Verdict::Pass);
    via.process_source.clear();
    CHECK(row(inspect(), "via wicking").verdict == Verdict::Unassessed);
    via.process_source = "Order 7";
    pad.vias->push_back({"V2", {}, {}});
    CHECK(inspect().findings.at(3).verdict == Verdict::Unassessed);
    pad.vias->back().id = "V1";
    CHECK(inspect().findings.at(3).verdict == Verdict::Unassessed);
    pad.vias.reset();
    CHECK(row(inspect(), "via wicking").verdict == Verdict::Unassessed);
}

TEST_CASE("The mask rule uses the exact process and color on the same QFN", "[item987]") {
    auto process = fab();
    const auto inspect = [&](const char* color) { return audit_package_pad(qfn(), process, color); };
    const auto green = inspect("green");
    CHECK(std::ranges::all_of(green.findings, [](const auto& r) { return r.verdict == Verdict::Pass; }));
    CHECK(row(green, "mask dam").measurements.at("dam_um_low") == 80);
    CHECK(row(green, "mask dam").measurements.at("dam_um_high") == 170);
    CHECK(row(inspect("red"), "mask dam").verdict == Verdict::Pass);
    CHECK(row(inspect("white"), "mask dam").verdict == Verdict::Fail);
    const auto black = inspect("matte black");
    CHECK(row(black, "mask dam").verdict == Verdict::Fail);
    CHECK(row(black, "mask dam").measurements.at("dam_um_low") == 70);
    CHECK(row(black, "mask dam").details.at("first_assembly_limit") == "true");
    CHECK(row(inspect("black"), "mask dam").verdict == Verdict::Unassessed);
    process.mask_by_color["green"] = {80, {}};
    CHECK(row(inspect("green"), "mask dam").verdict == Verdict::Unassessed);
    process.mask_by_color["green"] = {80, -1};
    CHECK(row(inspect("green"), "mask dam").verdict == Verdict::Unassessed);
    process.mask_by_color["green"] = {120, 0};
    CHECK(row(inspect("green"), "mask dam").verdict == Verdict::Pass);
}

TEST_CASE("The exposed pad needs a function even when the board says ground", "[item987]") {
    auto pad = qfn();
    const auto inspect = [&] { return audit_package_pad(pad, fab(), "green"); };
    pad.board_net = "GND";
    pad.function = PadFunction::unknown;
    const auto unknown = inspect();
    CHECK(row(unknown, "exposed pad").verdict == Verdict::Unassessed);
    CHECK_FALSE(row(unknown, "exposed pad").details.contains("required_net"));
    CHECK(row(unknown, "paste coverage").verdict == Verdict::Pass);
    pad.function = PadFunction::connect;
    pad.required_net.clear();
    CHECK(row(inspect(), "exposed pad").verdict == Verdict::Unassessed);
    pad.function = PadFunction::isolate;
    CHECK(row(inspect(), "exposed pad").verdict == Verdict::Fail);
    pad.board_net = "";
    CHECK(row(inspect(), "exposed pad").verdict == Verdict::Pass);
    pad.board_net.reset();
    CHECK(row(inspect(), "exposed pad").verdict == Verdict::Unassessed);
    pad.function_source.clear();
    pad.board_net = "";
    CHECK(row(inspect(), "exposed pad").verdict == Verdict::Unassessed);
}

TEST_CASE("Electrical and assembly defects have separate evidence and stable reports", "[item987]") {
    auto pad = qfn();
    pad.board_net = "VDD";
    pad.aperture_area_mm2 = {1.96, 3.1};
    pad.copper_gap_um.low = 249;
    const auto inspect = [&] { return audit_package_pad(pad, fab(), "white"); };
    const auto report = inspect();
    const auto& net = row(report, "exposed pad");
    const auto& paste = row(report, "paste coverage");
    CHECK(net.verdict == Verdict::Fail);
    CHECK(net.details.at("domain") == "electrical");
    CHECK(kr::finding_group(net.details.at("code")) == kr::FindingGroup::CannotWork);
    CHECK(paste.verdict == Verdict::Fail);
    CHECK(paste.details.at("domain") == "assembly");
    CHECK(kr::finding_group(paste.details.at("code")) == kr::FindingGroup::Unreliable);
    CHECK(paste.measurements.at("paste_percent_low") == 49);
    CHECK(paste.measurements.at("paste_percent_high") == 77.5);
    CHECK(paste.details.at("first_assembly_limit") == "true");
    CHECK(row(report, "pad escape").verdict == Verdict::Fail);
    CHECK(row(report, "pad escape").measurements.at("required_um") == 250);
    CHECK_FALSE(row(report, "mask dam").details.contains("first_assembly_limit"));
    CHECK(to_json(report) == to_json(inspect()));
    CHECK(to_html(report) == to_html(inspect()));
}

TEST_CASE("Missing process data cannot give a pass", "[item987]") {
    auto pad = qfn();
    auto process = fab();
    const auto inspect = [&] { return audit_package_pad(pad, process, "green"); };
    pad.package = "DFN";
    pad.aperture_area_mm2 = {2, 3.1};
    CHECK(row(inspect(), "paste coverage").verdict == Verdict::Fail);
    process.paste_percent = {80, 70};
    CHECK(row(inspect(), "paste coverage").verdict == Verdict::Unassessed);
    process = fab();
    pad.pad_area_mm2 = std::numeric_limits<double>::min();
    CHECK(row(inspect(), "paste coverage").verdict == Verdict::Unassessed);
    pad = qfn();
    pad.package = "BGA";
    pad.function = PadFunction::not_exposed;
    process.source.clear();
    CHECK(row(inspect(), "via wicking").verdict == Verdict::Unassessed);
    pad.vias->clear();
    const auto report = inspect();
    REQUIRE(report.findings.size() == 3);
    for (const auto& r : report.findings) CHECK(r.verdict == Verdict::Unassessed);
    pad.pin.clear();
    CHECK(row(inspect(), "pad identity").verdict == Verdict::Unassessed);
}

}  // namespace
