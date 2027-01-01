// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hazard_explorer_cockpit.hpp"
#include "kr/canvas_3d_collision.hpp"
#include "kr/electrical_drc_pack.hpp"
#include "kr/gui_document.hpp"
#include "kr/input_sha256.hpp"
#include "kr/ipc4761_dfsc_altfit.hpp"
#include "kr/live_dfx_engine.hpp"
#include "kr/regional_stack_si.hpp"
#include "kr/si_canvas_heatmaps.hpp"
#include "kr/z_axis_clearance.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <utility>

namespace {
using namespace kr;
using namespace kr::hazard;
using S = std::string;

Revision sample(bool reverse) {
    Reports reports;
    FindingRecord f;
    f.object = "trace";
    f.net = "CLK";
    f.reference = "U1";
    f.layer = "F.Cu";
    f.position_um = Vec2{0, 0};
    f.end_um = Vec2{70, 0};
    f.measured = 70;
    f.limit = 90;
    f.units = "um";
    f.severity = "critical";
    JoinedFinding joined;
    for (S check : {"drc", "insulation", "emc_audit", "assembly_variant", "fab_profile", "test_access"}) {
        f.check = check;
        f.code = check + "-gap";
        joined.findings.push_back(f);
    }
    joined.findings.push_back(f);
    if (reverse) std::reverse(joined.findings.begin(), joined.findings.end());
    reports.audit.rows.push_back(joined);
    reports.audit.without_code.emplace_back("unknown", 2);
    reports.add(dfx::Finding{dfx::Defect::AcidTrap, "track", "", "F.Cu", 25, 5, 8, 60}, "CLK");
    reports.add(dfx::Finding{dfx::Defect::StarvedThermal, "pad", "", "F.Cu", 25, 5, 1, 4}, "CLK");
    reports.add(edrc::Finding{"flight", "CLK", "pin", "long", 190, 100, false}, f);
    reports.add({"via", dfsc::AssessmentStatus::Fail, {"tent", "cap"}}, Domain::IPC4761, f);
    reports.add({"R1", dfsc::AssessmentStatus::Unassessed, {}}, Domain::DFSC, f);
    reports.add({"ok", dfsc::AssessmentStatus::Pass, {}}, Domain::DFSC, f);
    reports.add(ZFinding{"CLK", "GND", "F.Cu", "B.Cu", "a", "b", 12, 13, 0, 20, 2, 3,
                         {1000, 2000, 0}, {3000, 4000, 12000}, true, true});
    reports.add(CanvasContact{"J1", "lid", 1, 2, 3, 4, -0.2, {1, 2, 3}, {1, 2, 3.2}}, 0.5);
    reports.add(SiFinding{"s", "Z0", "CLK", "track", "F.Cu", {3500, 4100}, 65, 50, "ohm", "check", {}});
    si_canvas::Segment span{};
    span.end.cursor.board.x_nm = 5000;
    span.begin.values.drop_mv = 90;
    reports.add(span, si_canvas::Field::DropMv, "VCC", 80, "mV");
    reports.add(span, si_canvas::Field::NextMv, "CLK", 30, "mV");
    Revision r;
    r.name = "A";
    r.copper["local"] = {"CLK", "F.Cu", Shape::capsule({0, 0}, {40, 0}, 5)};
    r.copper["far"] = {"VCC", "B.Cu", Shape::circle({9000, 9000}, 20)};
    reports.append_to(r);
    return r;
}

TEST_CASE("Cockpit retains every joined member and native checker witness", "[hazard][897]") {
    auto r = sample(false);
    Cockpit c;
    c.load(r);
    auto& e = c.review();
    CHECK(c.changes().size() == 21);
    CHECK(e.group({Dimension::Domain}).size() == 13);
    const Filter filter{{Domain::DRC}, {Severity::Critical}, {"CLK"}, {"U1"}, {"F.Cu"}, {Status::Open}};
    const auto groups = e.group({Dimension::Domain, Dimension::Severity, Dimension::Net, Dimension::Component,
                                 Dimension::Layer, Dimension::Status}, filter);
    const auto id = groups.at({"DRC", "Critical", "CLK", "U1", "F.Cu", "Open"}).at(0);
    const auto w = c.witness(id);
    CHECK(w.arrow);
    CHECK(w.diagram.label == "70 um measured, 90 um required");
    CHECK(w.diagram.zoom.x0 == -200);
    CHECK(w.footprint.x1 == 170);
    CHECK(w.layer == "F.Cu");
    CHECK(w.copper == std::vector<S>{"local"});
    CHECK(c.copper(w.copper.front()).net == "CLK");
    for (const auto& f : r.findings) {
        if (!f.located) CHECK_FALSE(c.witness(f.id).arrow);
        if (f.rule == "Clearance3D/Z clearance") CHECK(f.to.y == 4);
        if (f.rule == "PI/Voltage drop") CHECK(f.measured == 90);
    }
    for (int pass = 0; pass < 3; ++pass) {
        Cockpit replay;
        replay.load(sample(pass % 2));
        CHECK(std::as_const(replay).review().audit_json() == e.audit_json());
    }
    Reports bad;
    CHECK_THROWS(bad.add({"x", dfsc::AssessmentStatus::Fail, {}}, Domain::PI, {}));
}

TEST_CASE("Revision diff retains new hazards and isolates waiver changes", "[hazard][897]") {
    Cockpit c;
    auto r = sample(false);
    c.load(r);
    const auto original = r.findings.size();
    auto& e = c.review();
    const auto old = r.findings.back().id;
    r.findings.pop_back();
    auto& near = r.findings.front();
    const auto id = near.id;
    auto far = near;
    far.id = "remote";
    far.footprint = {8900, 8900, 9100, 9100};
    far.located = true;
    far.from = far.to = {9000, 9000};
    r.findings.push_back(far);
    c.load(r);
    CHECK(c.fixed().contains(old));
    e.comment(id, {"1", "", "A", "inspect", "123"});
    e.comment(id, {"2", "1", "B", "OK", "124"});
    CHECK(e.undo());
    CHECK(e.at(id).review.comments.size() == 1);
    CHECK(e.redo());
    e.flag(id, true);
    CHECK(e.undo());
    CHECK_FALSE(e.at(id).review.flagged);
    CHECK(e.redo());
    e.waive({id, "remote"}, "A", "test \"gap\"", "125");
    CHECK(e.undo());
    CHECK(e.at("remote").review.status == Status::Open);
    CHECK(e.redo());
    CHECK(e.at(id).review.waiver->timestamp == "125");
    CHECK(e.at(id).review.waiver->fingerprint.size() == 64);
    detail::JsonValue json;
    S error;
    const auto log = e.audit_json();
    REQUIRE(detail::StrictJsonParser(log).parse(json, error));
    const auto& events = json.obj_val.at("events").arr_val;
    CHECK(events.at(3).obj_val.at("timestamp").str_val == "124");
    CHECK(events.at(9).obj_val.at("items").arr_val.size() == 2);
    r.name = "B";
    auto fresh = far;
    fresh.id = "new";
    r.findings.push_back(fresh);
    bool both = false;
    SECTION("boundary of a new rule") { r.rules["edge"] = {"gap >= 2", Box{0, 0, 10, 10}}; }
    SECTION("geometric change") { r.copper.at("local").shape.b.x += 0.0001; }
    SECTION("unseen revisions") { r.continuity_lost = both = true; }
    SECTION("common rule change") { r.common_evidence = "new rules"; both = true; }
    c.load(r);
    CHECK(c.changes().size() == original + 1);
    CHECK(c.changes().at(id) == Change::WaiverInvalidated);
    CHECK(c.changes().at("remote") == (both ? Change::WaiverInvalidated : Change::Persisting));
    CHECK(c.changes().at("new") == Change::New);
    CHECK(e.at("new").review.status == Status::Open);
    CHECK(e.at(id).review.flagged);
    CHECK(e.at(id).review.comments.back().revision == "A");
    CHECK(e.at(id).review.comments.back().parent == "1");
    CHECK_FALSE(e.undo());
}

TEST_CASE("Three review replays keep every new ID at a shared witness", "[hazard][897]") {
    S baseline;
    for (int pass = 0; pass < 3; ++pass) {
        Cockpit c;
        auto r = sample(pass == 1);
        c.load(r);
        auto& e = c.review();
        const auto id = r.findings.front().id;
        const auto fixed = r.findings.back().id;
        const auto unchanged = r.findings.at(1).id;
        e.comment(id, {"root", "", "Lee", "verify", "100"});
        e.comment(id, {"reply", "root", "Sam", "done", "101"});
        e.flag(id, true);
        e.waive({id, unchanged}, "Sam", "reviewed", "102");
        REQUIRE(e.undo());
        REQUIRE(e.redo());
        r.name = "B";
        r.findings.pop_back();
        r.findings.front().required += 1;
        for (int i = 0; i < 100; ++i) {
            auto extra = r.findings.front();
            extra.id = "new/" + std::to_string(i);
            r.findings.push_back(std::move(extra));
        }
        std::rotate(r.findings.begin(), r.findings.begin() + pass, r.findings.end());
        c.load(r);
        REQUIRE(c.changes().size() == r.findings.size() + 1);
        CHECK(c.changes().at(id) == Change::WaiverInvalidated);
        CHECK(c.changes().at(fixed) == Change::Fixed);
        CHECK(c.changes().at(unchanged) == Change::Persisting);
        for (int i = 0; i < 100; ++i) {
            const auto key = "new/" + std::to_string(i);
            CHECK(c.changes().at(key) == Change::New);
            CHECK(e.at(key).review.status == Status::Open);
        }
        if (pass == 0) baseline = e.audit_json();
        else CHECK(e.audit_json() == baseline);
    }
}

TEST_CASE("Supplementary checker input uses stable domain scoped IDs and rejects partial reports", "[hazard][897]") {
    const auto sha = input_sha256("board");
    const S header = "{\"board_sha256\":\"" + sha + "\",\"findings\":";
    const S row = R"({"id":"42","domain":"EMC","severity":"info","net":"a","component":"C1","layer":"F.Cu",
      "rule":"spacing","definition":"min 95","witness_um":[0,0,200,200,10,15,40,15],
      "measured":30,"required":95,"unit":"um"})";
    Revision r;
    r.name = "X";
    CHECK_THROWS(attach(r, "{", sha));
    CHECK_THROWS(attach(r, header + "[]}", "wrong"));
    CHECK_THROWS(attach(r, header + "null}", sha));
    CHECK_THROWS(attach(r, header + "[" + row + "," + row + "]}", sha));
    CHECK_THROWS(attach(r, header + "[" + S(row).replace(row.find("EMC"), 3, "Bad") + "]}", sha));
    CHECK_THROWS(attach(r, header + "[" + S(row).replace(row.find("30"), 2, "null") + "]}", sha));
    CHECK_THROWS(attach(r, header + "[" + S(row).replace(row.find("\"a\""), 3, "1") + "]}", sha));
    CHECK(r.findings.empty());
    attach(r, header + "[" + row + "," + S(row).replace(row.find("EMC"), 3, "DRC") + "]}", sha);
    Cockpit c;
    c.load(r);
    CHECK(c.changes().size() == 2);
    c.review().waive({"external/EMC/42", "external/DRC/42"}, "Lee", "screen");
    r.rules.at("external/EMC/spacing").definition += " changed";
    c.load(r);
    CHECK(c.changes().at("external/EMC/42") == Change::WaiverInvalidated);
    CHECK(c.changes().at("external/DRC/42") == Change::Persisting);
}

TEST_CASE("Native board snapshot captures DFx and DRC on one and four workers", "[hazard][897]") {
    GuiDesign d;
    d.board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (net "GND")
      (gr_rect (start 0 0) (end 40 20) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))
      (footprint "R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
        (pad "1" smd rect (at 0 0) (size 4 2) (layers "F.Cu") (net "GND")))
      (segment (start 12 10) (end 28 10) (width 0.05) (layer "F.Cu") (net "GND"))
      (segment (start 12 17) (end 28 17) (width 0.35) (layer "B.Cu") (net "GND"))
      (via (at 25 10) (size 2) (drill 1) (layers "F.Cu" "B.Cu") (net "GND"))
      (arc (start 14 7) (mid 17 4) (end 20 7) (width 0.4) (layer "F.Cu") (net "GND"))
      (zone (net "GND") (layer "F.Cu") (name "Return")
        (polygon (pts (xy 28 2) (xy 38 2) (xy 38 8) (xy 28 8)))
        (filled_polygon (layer "F.Cu") (pts (xy 29 3) (xy 37 3) (xy 37 7) (xy 29 7))))))";
    d.project = R"({"board":{"design_settings":{"rules":{"min_track_width":0.20}}}})";
    d.rules = "(version 1)";
    Cockpit c;
    c.load(inspect(d, "A", 1));
    const auto groups = c.review().group({Dimension::Domain});
    REQUIRE(groups.contains({"LiveDFx"}));
    const auto id = c.review().group({Dimension::Domain, Dimension::Severity}).at({"DRC", "Error"}).at(0);
    for (int i = 0; i < 3; ++i) {
        Cockpit other;
        other.load(inspect(d, "A", 4));
        CHECK(other.review().audit_json() == c.review().audit_json());
    }
    c.review().waive({id}, "A", "screen");
    d.board.replace(d.board.find("0.35"), 4, "0.31");
    c.load(inspect(d, "B"));
    REQUIRE(c.review().at(id).review.status == Status::Waived);
    SECTION("local") { d.board.replace(d.board.find("width 0.05) (layer"), 10, "width 0.06"); }
    SECTION("project") { d.project->replace(d.project->find("0.20"), 4, "0.25"); }
    SECTION("custom") { *d.rules += "\n(rule gap (constraint clearance (min 0.3mm)))"; }
    c.load(inspect(d, "C"));
    CHECK(c.changes().at(id) == Change::WaiverInvalidated);
}
} // namespace
