// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_document.hpp"
#include "kr/live_process_rules.hpp"
#include "kr/audit_report.hpp"
#include "kr/dual_limit_drc.hpp"
#include "kr/local_clearance.hpp"
#include "kr/router.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

std::shared_ptr<const RegionalStackMap> stack(bool reference = true) {
    StackupModel model;
    model.library.materials["core"] = {0, 0, 4.5, 0.01, 1e9};
    auto& foils = model.regions["board"].foils;
    for (const std::string layer : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
        auto& foil = foils.emplace_back();
        foil.layer = layer;
        foil.thickness_um = 35;
        foil.reference_plane = layer == "In1.Cu" && reference;
        if (layer != "B.Cu") foil.below.push_back({"core", PlyKind::Core, 200});
    }
    return std::make_shared<RegionalStackMap>(RegionalSidecar{
        R"({"schema_version":1,"stackup_zones":[{"kind":"rigid",
             "polygon_nm":[[0,0],[6000000,0],[6000000,6000000],[0,6000000]],
             "copper_layers":["F.Cu","In1.Cu","In2.Cu","B.Cu"]}],
             "coverlay_openings":[],"bend_zones":[],"stiffeners":[]})",
        model.to_json(),
        R"({"schema_version":1,"zones":[{"id":"main","stack":"board","kind":"rigid",
             "foils":{"F.Cu":"F","In1.Cu":"G","In2.Cu":"I","B.Cu":"B"},
             "min_width_um":50,"impedance_width_um":0,"via_spans":[],"surface_plies":[]}]})"});
}

const std::string signal = R"((segment (start 1 2) (end 4 2) (width 0.2) (layer "F.Cu") (net "A") (uuid "a")))";
const std::string neck = R"(
    (segment (start 1 2) (end 2 2) (width 0.2) (layer "F.Cu") (net "A") (uuid "a"))
    (segment (start 2 2) (end 3 2) (width 0.06) (layer "F.Cu") (net "A") (uuid "neck"))
    (segment (start 3 2) (end 4 2) (width 0.2) (layer "F.Cu") (net "A") (uuid "end")))";
const std::string plane = R"((zone (net "GND") (layer "In1.Cu") (uuid "plane")
    (filled_polygon (layer "In1.Cu") (pts (xy 0 0) (xy 6 0) (xy 6 6) (xy 0 6)))))";

std::string neighbour(const std::string& y, const std::string& layer = "F.Cu") {
    return "(segment (start 1 " + y + ") (end 4 " + y + ") (width 0.2) (layer \"" + layer +
           "\") (net \"B\") (uuid \"b\"))";
}

GuiSnapshot snapshot(std::uint64_t revision, const std::string& copper) {
    auto design = std::make_shared<GuiDesign>();
    design->board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
        (net 1 "A") (net 2 "B") (net 3 "C") (net 4 "GND"))" + copper + ")";
    for (const auto& node : parse_kicad_sexpr(design->board).items)
        if (const auto* id = node.find("uuid"))
            design->object_keys.emplace(node.byte_start, "uuid:" + id->atom_at(1));
    return {revision, design};
}

struct Checks {
    LocalClearance local;
    LiveProcessChecker process;
    SiRules paths;
    ClearanceFallback fallback{};

    Checks() {
        paths.stack = stack();
        paths.paths["A"] = {{1000, 2000}, "GND", 70, 15, 70, 0.1, 10};
        paths.parallel_gap_um = 300;
        paths.max_parallel_um = 1500;
    }

    SiReport step(const std::string& copper, bool clean = true) {
        const auto input = snapshot(++paths.revision, copper);
        auto result = local.check(input, ClearanceMode::compare_with_full, &paths);
        REQUIRE(result.si);
        CHECK(result.fallback != ClearanceFallback::parity_mismatch);
        CHECK(result.agrees_with(complete_clearance(input)));
        fallback = result.fallback;
        CHECK(result.problems.empty());
        CHECK(result.findings.empty() == clean);
        auto pcb = read_kicad_pcb(input.design->board);
        LiveProcessBoard live;
        live.revision = input.revision;
        live.outline = Shape::rect(0, 0, 6000, 6000);
        live.routed = std::make_shared<SiDraft>(SiDraft{pcb, paths});
        REQUIRE(process.begin(input.revision));
        CHECK_FALSE(process.current());
        CHECK(process.preview(live).si == result.si);
        REQUIRE(process.settle(live));
        CHECK(process.current()->si == result.si);
        std::ranges::reverse(pcb.segments);
        for (auto& s : pcb.segments) std::swap(s.start_um, s.end_um);
        for (auto& a : pcb.arcs) std::swap(a.start_um, a.end_um);
        BoardAuditOptions options;
        options.si.routed = paths;
        const auto saved = audit_board(pcb, nullptr, options);
        CHECK(result.si->revision == input.revision);
        CHECK(saved.si.routed == result.si);

        DualLimitProject project;
        FabCapabilityProfile profile;
        profile.min_track_width_um = 50;
        const auto geometry = reconcile_dual_limit_drc(pcb, project, profile);
        project.si = paths;
        const auto checked = reconcile_dual_limit_drc(pcb, project, profile);
        CHECK(checked.si == result.si);
        CHECK(checked.findings == geometry.findings);
        CHECK(format_fab_profile_audit_json(checked.production) == format_fab_profile_audit_json(geometry.production));
        return *result.si;
    }
};

TEST_CASE("A clear trace can have a signed step or a load reflection", "[routed-si]") {
    Checks checks;
    CHECK(checks.step(signal + plane).status == "screening_clear");
    SECTION("narrow section") {
        auto report = checks.step(plane + neck);
        REQUIRE(report.findings.size() == 3);
        for (const auto& f : report.findings) {
            if (f.code == "impedance") {
                CHECK(f.measured > f.limit + f.values.at("tolerance_ohm"));
                CHECK(f.subject == "neck");
            } else {
                REQUIRE(f.code == "impedance_step");
                const auto a = f.values.at("from_ohm"), b = f.values.at("to_ohm");
                CHECK(f.measured == Approx((b - a) / (b + a)));
                CHECK((f.measured > 0) == (f.position_nm.x == 2000000));
            }
        }
    }
    SECTION("low load") {
        checks.paths.paths.at("A").load_ohm = 25;
        auto report = checks.step(signal + plane);
        REQUIRE(report.findings.size() == 1);
        const auto& f = report.findings.front();
        REQUIRE(f.code == "termination");
        const double z = f.values.at("from_ohm");
        CHECK(f.measured == Approx((25 - z) / (25 + z)));
        CHECK(f.position_nm.x == 4000000);
        CHECK(f.limit == 0.1);
    }
}

TEST_CASE("Each routed risk follows edits to the constrained path", "[routed-si]") {
    Checks checks;
    std::string track = signal;
    std::string other;
    SECTION("neck") { track = neck; }
    SECTION("load") { checks.paths.paths.at("A").load_ohm = 25; }
    SECTION("aggressor") { other = neighbour("2.45"); }

    const auto original = checks.step(plane + track + other);
    REQUIRE(original.status == "findings");
    // Move the path down the board. Move the declared driver with it.
    auto moved = track;
    for (std::size_t i = 0; (i = moved.find(" 2)", i)) != std::string::npos; ++i) moved[i + 1] = '4';
    checks.paths.paths.at("A").driver_um.y = 4000;
    const auto after = checks.step(plane + moved + other);
    if (other.empty()) {
        REQUIRE(after.findings.size() == original.findings.size());
        for (const auto& marker : after.findings) CHECK(marker.position_nm.y == 4000000);
    } else {
        CHECK(after.status == "screening_clear");
    }
    CHECK(checks.step(plane + other).status == "unassessed");
    CHECK(checks.step(plane + moved + other).findings == after.findings);
    checks.paths.paths.at("A").driver_um.y = 2000;
    CHECK(checks.step(plane + track + other).findings == original.findings);
    auto inner = track;
    for (std::size_t i = 0; (i = inner.find("F.Cu", i)) != std::string::npos;)
        inner.replace(i, 4, "In2.Cu");
    CHECK(checks.step(plane + inner + other).status == "unassessed");
    CHECK(checks.step(track + other).status == "unassessed");
    CHECK(checks.step(plane + track + other).findings == original.findings);
}

TEST_CASE("A reversed arc gives the same split and reflection evidence", "[routed-si]") {
    Checks checks;
    checks.paths.paths.at("A").load_ohm = 25;
    const auto report = checks.step(R"(
        (arc (start 1 2) (mid 2.5 3.5) (end 4 2) (width 0.2) (layer "F.Cu") (net "A") (uuid "arc"))
        (zone (net "GND") (layer "In1.Cu") (uuid "plane")
          (filled_polygon (layer "In1.Cu") (pts (xy 0 0) (xy 3 0) (xy 3 6) (xy 0 6)))))");
    REQUIRE(report.findings.size() == 2);
    CHECK(report.findings.front().code == "return_split");
    CHECK(report.findings.back().code == "termination");
}

TEST_CASE("Moving an aggressor updates both victims beyond the clearance limit", "[routed-si]") {
    Checks checks;
    const auto traces = plane + signal +
        R"((segment (start 1 4) (end 4 4) (width 0.2) (layer "F.Cu") (net "C") (uuid "c")))";
    checks.paths.paths["C"] = {{1000, 4000}, "GND", 70, 15, 70, 0.1, 10};
    const auto first = checks.step(traces + neighbour("2.45"));
    REQUIRE(first.findings.size() == 1);
    CHECK(first.findings.front().net == "A");
    const auto moved = checks.step(traces + neighbour("3.55"));
    CHECK(checks.fallback == ClearanceFallback::none);
    REQUIRE(moved.findings.size() == 1);
    CHECK(moved.findings.front().net == "C");
    CHECK(moved.findings.front().subject == "B");
    CHECK(moved.findings.front().values.at("gap_um") == 250);
    CHECK(checks.step(traces).findings.empty());
    CHECK(checks.step(traces + neighbour("3.55")).findings == moved.findings);
    CHECK(checks.step(traces + neighbour("3.55", "In2.Cu")).findings.empty());
    CHECK(checks.step(traces + neighbour("2.1"), false).status == "findings");
}

TEST_CASE("The matched NEXT bound encloses the coupled network and uses the aggressor edge", "[routed-si]") {
    Checks checks;
    checks.paths.paths["B"] = {{1000, 2400}, "GND", 70, 15, 70, 0.1, 10};
    const auto copper = signal + plane + neighbour("2.4");
    auto fast = checks.step(copper);
    REQUIRE(fast.findings.size() == 2);
    // The PEX coupon gives C in pF/m and L in nH/m.
    constexpr double kb = 0.25 * (10.723 / (80.799 + 10.723) + 82.137 / 375.113);
    for (const auto& f : fast.findings) {
        CHECK(f.code == "parallel_run");
        CHECK(f.evidence.find("upper bound") != std::string::npos);
        CHECK(f.values.at("matched_next_bound") >= kb);
    }
    checks.paths.paths.at("B").edge_ps = 200;
    auto slow = checks.step(copper);
    REQUIRE(slow.findings.size() == 2);
    for (const auto& f : slow.findings) {
        CHECK(f.values.at("edge_ps") == (f.net == "A" ? 200 : 10));
        CHECK((f.values.at("matched_next_bound") < 0.5) == (f.net == "A"));
    }
}

TEST_CASE("Refills and stack changes invalidate the return path without a trace edit", "[routed-si]") {
    Checks checks;
    auto missing = checks.step(signal);
    REQUIRE(missing.status == "unassessed");
    REQUIRE_FALSE(missing.findings.empty());
    CHECK(missing.findings.front().evidence.find("In1.Cu") != std::string::npos);
    auto split = checks.step(signal + R"((zone (net "GND") (layer "In1.Cu") (uuid "plane")
        (filled_polygon (layer "In1.Cu") (pts (xy 0 0) (xy 3 0) (xy 3 6) (xy 0 6)))))");
    CHECK(checks.fallback == ClearanceFallback::zone_refill);
    REQUIRE(split.findings.size() == 1);
    CHECK(split.findings.front().code == "return_split");
    CHECK(split.findings.front().measured == Approx(1000));
    CHECK(checks.step(signal + plane).status == "screening_clear");
    checks.paths.stack = stack(false);
    CHECK(checks.step(signal + plane).status == "unassessed");
    checks.paths.stack = stack();
    CHECK(checks.step(signal + plane).status == "screening_clear");
}

TEST_CASE("Stale inputs cannot replace markers or advance the clearance cache", "[routed-si]") {
    Checks checks;
    auto input = snapshot(1, signal + plane);
    CHECK_THROWS_AS(checks.local.check(input, ClearanceMode::local, &checks.paths), std::invalid_argument);
    SECTION("missing edge time") { checks.paths.paths.at("A").edge_ps = 0; }
    SECTION("missing load") { checks.paths.paths.at("A").load_ohm = 0; }
    SECTION("missing reference") { checks.paths.paths.at("A").reference_net.clear(); }
    SECTION("missing stack") { checks.paths.stack.reset(); }
    SECTION("missing frequency") { checks.paths.frequency_hz = 0; }
    SECTION("missing impedance") { checks.paths.paths.at("A").target_ohm = 0; }
    SECTION("invalid limit") { checks.paths.paths.at("A").max_abs_gamma = 2; }
    SECTION("signal as reference") { checks.paths.paths.at("A").reference_net = "A"; }
    SECTION("missing signal net") {
        checks.paths.paths.clear();
        checks.paths.paths[""] = {};
    }
    SECTION("no paths") { checks.paths.paths.clear(); }
    auto unassessed = checks.step(signal + plane);
    REQUIRE(unassessed.status == "unassessed");
    CHECK_THROWS_AS(checks.local.check(input, ClearanceMode::local, &checks.paths), std::invalid_argument);
    const auto pcb = read_kicad_pcb(input.design->board);
    BoardAuditOptions options;
    options.si.routed = checks.paths;
    auto saved = audit_board(pcb, nullptr, options);
    const auto json = format_board_audit_json(saved);
    CHECK(json.find(format_si_json(unassessed)) != std::string::npos);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
    const auto& routed = root.obj_val.at("signal_integrity").obj_val.at("routed").obj_val;
    CHECK(routed.at("status").str_val == "unassessed");
    CHECK(routed.at("revision").int_val == 1);
    REQUIRE_FALSE(routed.at("findings").arr_val.empty());
    CHECK_FALSE(routed.at("findings").arr_val.front().obj_val.at("evidence").str_val.empty());
    saved.si.routed.reset();
    CHECK(format_board_audit_json(saved) == format_board_audit_json(audit_board(pcb)));
}

TEST_CASE("The unified audit publishes routed markers without changing the grade", "[routed-si]") {
    Checks checks;
    checks.paths.revision = 12;
    checks.paths.paths.at("A").load_ohm = 25;
    SECTION("load reflection") {}
    SECTION("missing load") { checks.paths.paths.at("A").load_ohm = 0; }
    const auto pcb = read_kicad_pcb(snapshot(12, signal + plane).design->board);
    UnifiedAuditOptions options;
    options.board_audit.si.routed = checks.paths;
    const auto baseline = grade_kicad_pcb(pcb);
    const auto grade = grade_kicad_pcb(pcb, nullptr, options);
    CHECK(grade.violation_ids == baseline.violation_ids);
    CHECK(grade.objective_score == baseline.objective_score);
    const auto report = run_unified_board_audit(pcb, nullptr, options);
    REQUIRE(report.board_audit.si.routed);
    const auto& si = *report.board_audit.si.routed;
    REQUIRE(si.findings.size() == 1);
    const auto& marker = si.findings.front();
    CHECK(finding_group(marker.code) == FindingGroup::Unreliable);
    CHECK(format_unified_audit_json(report).find(format_si_json(si)) != std::string::npos);
    const auto html = render_unified_audit_html(report);
    CHECK(html.find("No signal-integrity findings.") == std::string::npos);
    CHECK(html.find(si.status) != std::string::npos);
    CHECK(html.find(marker.evidence) != std::string::npos);
    if (marker.code == "termination") CHECK(html.find("from_ohm") != std::string::npos);
    bool found = false;
    for (const auto& row : report.finding_order.rows) {
        for (const auto& f : row.findings) {
            if (f.code != marker.code) continue;
            found = true;
            CHECK(f.severity == "advisory");
            CHECK(f.message == marker.evidence);
            CHECK(f.other == marker.subject);
            if (marker.code == "unassessed") {
                CHECK_FALSE(f.measured);
                CHECK_FALSE(f.limit);
            } else {
                REQUIRE(f.position_um);
                CHECK(f.position_um->x == 4000);
                CHECK(f.measured == marker.measured);
                CHECK(f.limit == marker.limit);
                CHECK(f.limit_kind == "maximum");
            }
        }
    }
    CHECK(found);
}

TEST_CASE("The route verifier and clearance check keep the same gap limit", "[routed-si]") {
    Checks checks;
    Board board;
    board.layers = {{"F.Cu"}, {"B.Cu"}};
    board.nets.resize(2);
    board.nets[0].name = "A";
    board.nets[1].name = "B";
    for (auto& net : board.nets) net.clearance = board.default_clearance;
    RouterOptions options;
    options.clearance_margin_um = options.routed_margin_um = 0;
    RouteResult result;
    result.nets.resize(2);
    result.nets[0].wires.push_back({0, 200, {{1000, 2000}, {4000, 2000}}});
    for (const double y : {2450., 2399., 2400.}) {
        result.nets[1].wires = {{0, 200, {{1000, y}, {4000, y}}}};
        const auto violations = verify_routes(board, result, options);
        CHECK(violations.empty() == (y >= 2400));
        auto report = checks.step(signal + plane + neighbour(std::to_string(y / 1000)), violations.empty());
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings.front().code == "parallel_run");
    }
}

}  // namespace
