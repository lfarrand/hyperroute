// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {

using kr::FindingGroup;
using kr::FindingOrder;
using kr::FindingRecord;
using kr::Vec2;

std::string pad(const std::string& number, const std::string& net, const std::string& type, double x,
                const std::string& layer = "F.Cu", double angle = 0) {
    std::ostringstream o;
    o << "(pad \"" << number << "\" smd rect (at " << x << " 0 " << angle << ") (size 0.4 0.8) (layers \"" << layer << "\")";
    if (!net.empty()) o << " (net \"" << net << "\")";
    if (!type.empty()) o << " (pintype \"" << type << "\")";
    o << ")\n";
    return o.str();
}

std::string part(const std::string& ref, const std::string& place, const std::string& pads, const std::string& layer = "F.Cu") {
    return "(footprint \"Lib:P\" (layer \"" + layer + "\") (at " + place + ") (attr smd)\n(property \"Reference\" \"" + ref +
           "\") (property \"Value\" \"V\")\n" + pads + ")\n";
}

std::string board(const std::string& items) {
    return "(kicad_pcb (version 20260206) (generator \"test\")\n(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) "
           "(25 \"Edge.Cuts\" user))\n(gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill no) "
           "(layer \"Edge.Cuts\"))\n" + items + ")\n";
}

// Pin 3 of U1 is an open input. U2 has an open output. The part has an angle of 90 degrees.
std::string amplifier(const std::string& layer = "F.Cu", const std::string& ref = "U1") {
    const auto pads = [&](const std::string& last, const std::string& type) {
        return pad("1", "IN", "input", 0, layer, 90) + pad("2", "GND", "power_in", 1, layer, 90) + pad("3", last, type, 2, layer, 90);
    };
    return board(part(ref, "10 10 90", pads("ALONE", "input"), layer) + part("U2", "20 10 90", pads("OUT", "output"), layer) +
                 "(segment (start 10 10) (end 20 10) (width 0.2) (layer \"" + layer + "\") (net \"IN\"))\n"
                 "(segment (start 10 9) (end 20 9) (width 0.2) (layer \"" + layer + "\") (net \"GND\"))\n"
                 "(via (at 12 9) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"GND\"))\n");
}

struct Audited {
    kr::KiCadPcb pcb;
    kr::UnifiedAuditResult result;
};

Audited audit(const std::string& text) {
    Audited a{kr::read_kicad_pcb(text), {}};
    a.result = kr::run_unified_board_audit(a.pcb);
    return a;
}

FindingRecord record(const std::string& code, const std::string& object, const std::string& severity = "warning",
                     std::optional<double> measured = {}, std::optional<double> limit = {}) {
    FindingRecord f;
    f.code = code;
    f.check = "test";
    f.object = object;
    f.severity = severity;
    f.message = "text of " + object;
    f.measured = measured;
    f.limit = limit;
    f.limit_kind = limit ? "minimum" : "";
    f.units = "um";
    return f;
}

FindingOrder order_of(std::vector<FindingRecord> records) { return {kr::order_findings(std::move(records)), {}}; }

int row_of(const FindingOrder& order, const std::string& code, const std::string& object) {
    for (const auto& row : order.rows)
        if (row.findings.front().code == code && row.findings.front().object == object) return row.number;
    return 0;
}

const FindingRecord& only(const FindingOrder& order, const std::string& code) {
    const FindingRecord* found = nullptr;
    for (const auto& row : order.rows)
        for (const auto& f : row.findings)
            if (f.code == code) {
                REQUIRE(found == nullptr);
                found = &f;
            }
    REQUIRE(found != nullptr);
    return *found;
}

std::string element(const std::string& svg, const std::string& id) {
    const auto start = svg.find("id=\"" + id + "\"");
    REQUIRE(start != std::string::npos);
    return svg.substr(start, svg.find("</g>", start) - start);
}

kr::detail::JsonValue parsed(const std::string& text) {
    kr::detail::JsonValue root;
    std::string error;
    const bool good = kr::detail::StrictJsonParser(text).parse(root, error);
    INFO(error);
    REQUIRE(good);
    return root;
}

std::string read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream data;
    data << in.rdbuf();
    return data.str();
}

}  // namespace

TEST_CASE("Each finding code has one group and the groups are in order", "[finding-order]") {
    std::set<std::string_view> codes;
    auto last = FindingGroup::CannotWork;
    for (const auto& row : kr::finding_group_table()) {
        CHECK(codes.insert(row.code).second);
        CHECK(row.group >= last);
        CHECK(kr::finding_group(row.code) == row.group);
        last = row.group;
    }
    CHECK(kr::finding_group("pin.open_input") == FindingGroup::CannotWork);
    CHECK(kr::finding_group("copper_touching") == FindingGroup::CannotWork);
    CHECK(kr::finding_group("plane_void") == FindingGroup::Unreliable);
    CHECK(kr::finding_group("pin.open_output") == FindingGroup::QualityOrCost);
    CHECK_THROWS_AS(kr::finding_group("no.such_code"), std::logic_error);
    CHECK_THROWS_AS(kr::order_findings({record("no.such_code", "U1")}), std::logic_error);
}

TEST_CASE("Each code links to a symptom in the offline report only", "[finding-order]") {
    std::vector<FindingRecord> records;
    for (const auto& row : kr::finding_group_table()) records.push_back(record(std::string(row.code), "U1"));
    const auto order = order_of(records);
    const auto html = kr::render_finding_order_html(order);
    CHECK(html.find("https://") == std::string::npos);
    CHECK(kr::format_finding_order_json(order).find("troubleshooting") == std::string::npos);
    std::set<std::string> pages;
    for (const auto& row : kr::finding_group_table()) {
        const std::string slug(row.symptom);
        pages.insert(slug);
        CHECK(html.find("<a href=\"#troubleshooting-" + slug + "\"><code>" + std::string(row.code) + "</code></a>") != std::string::npos);
        const auto target = "id=\"troubleshooting-" + slug + "\"";
        REQUIRE(html.find(target) != std::string::npos);
        CHECK(html.find(target) == html.rfind(target));
    }
    CHECK(pages.size() == 7);
    CHECK(html.find("Safe next step") != std::string::npos);
}

TEST_CASE("The group comes before the severity and the distance from the limit", "[finding-order]") {
    std::vector<FindingRecord> records = {
        record("silkscreen_hazard", "R1", "error"),
        record("solder_mask_hazard", "R2", "error", 10, 100),
        record("solder_mask_hazard", "R3", "error", 90, 100),
        record("solder_mask_hazard", "R4", "note", 1, 100),
        record("solder_mask_hazard", "R5", "error", 0, 100),
        record("solder_mask_hazard", "R6", "", 50, 100),
        record("pin.open_input", "U1", "note"),
    };
    const std::vector<std::string> expected = {"U1", "R5", "R2", "R3", "R6", "R4", "R1"};
    for (int turn = 0; turn < 7; ++turn) {
        std::rotate(records.begin(), records.begin() + 1, records.end());
        const auto rows = kr::order_findings(records);
        REQUIRE(rows.size() == expected.size());
        for (std::size_t i = 0; i < rows.size(); ++i) {
            CHECK(rows[i].number == static_cast<int>(i) + 1);
            CHECK(rows[i].findings.front().object == expected[i]);
        }
    }
}

TEST_CASE("Joined findings keep each finding and its facts", "[finding-order]") {
    auto a = record("solder_mask_hazard", "R1 pin 1", "warning", 80, 100), b = a, c = a;
    a.position_um = Vec2{1000, 2000};
    b.position_um = Vec2{3000, 2000};
    c.measured = 20;
    auto other_code = record("silkscreen_hazard", "R1 pin 1");
    auto other_object = record("solder_mask_hazard", "R1 pin 2", "warning", 80, 100);
    const auto order = order_of({a, other_code, b, other_object, c});
    REQUIRE(order.rows.size() == 3);
    REQUIRE(order.rows[0].findings.size() == 3);
    CHECK(order.rows[0].findings[0].measured == 20);  // The worst one is first.
    CHECK(order.rows[0].findings[1].position_um->x == 1000);
    CHECK(order.rows[0].findings[2].position_um->x == 3000);
    CHECK(order.findings_in(FindingGroup::Unreliable) == 4);
    CHECK(order.rows_in(FindingGroup::Unreliable) == 2);
    CHECK(order.findings_in(FindingGroup::QualityOrCost) == 1);
    CHECK(order.findings_in(FindingGroup::CannotWork) == 0);

    const auto root = parsed(kr::format_finding_order_json(order));
    const auto& rows = root.obj_val.at("rows").arr_val;
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].obj_val.at("count").num_val == 3);
    CHECK(rows[0].obj_val.at("findings").arr_val.size() == 3);
    CHECK(rows[0].obj_val.at("findings").arr_val[2].obj_val.at("position_mm").arr_val[0].num_val == 3);
    CHECK(root.obj_val.at("groups").arr_val[1].obj_val.at("findings").num_val == 4);
    const auto html = kr::render_finding_order_html(order);
    CHECK(html.find("<summary>3 findings</summary>") != std::string::npos);
    CHECK(html.find("<li>3, 2 mm, 80 um: text of R1 pin 1</li>") != std::string::npos);
}

TEST_CASE("Finding numbers select a row and a joined finding", "[finding-order]") {
    CHECK(kr::parse_finding_number("12")->number == 12);
    CHECK(kr::parse_finding_number("12")->member == 1);
    CHECK(kr::parse_finding_number("12.3")->member == 3);
    for (const auto* bad : {"", "0", "-1", "1.", ".1", "1.0", "1.2.3", "+1", " 1", "1x", "99999999999"}) {
        INFO(bad);
        CHECK_FALSE(kr::parse_finding_number(bad));
    }
    const auto order = order_of({record("pin.open_input", "U1"), record("pin.open_input", "U1")});
    CHECK(kr::find_finding(order, {1, 2}) == &order.rows[0].findings[1]);
    CHECK(kr::find_finding(order, {1, 3}) == nullptr);
    CHECK(kr::find_finding(order, {2, 1}) == nullptr);
    CHECK(kr::find_finding(order, {0, 1}) == nullptr);
    CHECK(kr::find_finding(order, {1, 0}) == nullptr);
}

TEST_CASE("The audit puts an open input before the other findings", "[finding-order]") {
    const auto a = audit(amplifier());
    const auto& order = a.result.finding_order;
    REQUIRE(!order.rows.empty());
    const auto& first = order.rows.front().findings.front();
    CHECK(first.code == "pin.open_input");
    CHECK(first.object == "U1 pin 3");
    CHECK(first.net == "ALONE");
    CHECK(first.message == "Pin 3 of U1 (V) has the type input and has no connection to a different pin.");
    CHECK(first.position_um->x == Catch::Approx(10000));
    CHECK(first.position_um->y == Catch::Approx(8000));
    CHECK(order.findings_in(FindingGroup::CannotWork) == 1);
    CHECK(row_of(order, "pin.open_output", "U2 pin 3") > 1);

    const auto json = kr::format_unified_audit_json(a.result);
    const auto document = parsed(json);
    const auto& rows = document.obj_val.at("finding_order").obj_val.at("rows").arr_val;
    REQUIRE(rows.size() == order.rows.size());
    CHECK(rows[0].obj_val.at("group").str_val == "circuit_cannot_work");
    CHECK(json.find("\"object\":\"U1 pin 3\",\"count\":1") != std::string::npos);
    const auto html = kr::render_unified_audit_html(a.result);
    const auto section = html.find("id=\"finding-order\"");
    CHECK(section < html.find("Stackup Layers"));
    CHECK(html.find("The circuit cannot work: 1 finding<") != std::string::npos);
    // The order does not change the verdict: a pass has the same first finding.
    CHECK(a.result.verdict.exit_code == audit(amplifier("B.Cu")).result.verdict.exit_code);
}

TEST_CASE("The faults that the verdict only counts are in the finding order", "[finding-order]") {
    const auto open = audit(board(part("R1", "10 10", pad("1", "N", "passive", 0)) + part("R2", "20 10", pad("1", "N", "passive", 0))));
    const auto& order = open.result.finding_order;
    REQUIRE(!order.rows.empty());
    const auto& f = order.rows.front().findings.front();
    CHECK(f.code == "unrouted_connection");
    CHECK(f.measured == 1);
    CHECK_FALSE(f.position_um);
    kr::UnifiedAuditResult empty;
    CHECK(kr::build_finding_order(empty, open.pcb, 0, 0).rows.empty());
    CHECK(only(kr::build_finding_order(empty, open.pcb, 0, 7), "drc_violation").measured == 7);

    kr::NetBoundsResult bound;
    bound.passed = false;
    empty.board_audit.net_bounds = {bound, bound};
    empty.board_audit.placement_intent.resize(2);
    empty.board_audit.placement_intent[0].status = "fail";
    empty.board_audit.placement_intent[1].status = "pass";
    const auto faults = kr::build_finding_order(empty, open.pcb, 0, 0);
    CHECK(faults.without_code == std::vector<std::pair<std::string, int>>{{"net_bounds", 2}, {"placement_intent", 1}});
    CHECK(kr::format_finding_order_json(faults).find("{\"check\":\"net_bounds\",\"failed\":2}") != std::string::npos);
    CHECK(kr::render_finding_order_html(faults).find("2 failed results of <code>net_bounds</code>") != std::string::npos);
}

// One finding of each report. The check fails if the collector forgets one.
TEST_CASE("The finding order has the findings of each audit", "[finding-order]") {
    const auto pcb = kr::read_kicad_pcb(amplifier());
    kr::UnifiedAuditResult r;
    auto& b = r.board_audit;
    b.open_pins.findings.push_back({kr::OpenPinIssue::Input, "U1", "V", "3", "", "input", "ALONE", "F.Cu", "", {10000, 8000}});
    b.open_pins.notes.push_back({kr::OpenPinIssue::Output, "U2", "", "3", "Q", "output", "OUT", "F.Cu", "", {20000, 8000}});
    kr::SemanticSilkscreenFinding marker;
    marker.kind = kr::SemanticSilkscreenKind::MisplacedPin1Marker;
    marker.component_ref = "U2";
    marker.pin_number = "1";
    marker.position_um = {5000, 5000};
    marker.pin_position_um = Vec2{20000, 10000};
    marker.distance_to_target_um = 15811;
    auto no_pin = marker;
    no_pin.kind = kr::SemanticSilkscreenKind::MissingPin1Marker;
    no_pin.pin_position_um.reset();
    b.semantic_silkscreen.findings = {marker, no_pin};
    kr::ImpedanceDeviationFinding impedance;
    impedance.net_name = "IN";
    impedance.layer = "F.Cu";
    impedance.end_um = {1000, 0};
    impedance.measured_ohm = 80;
    impedance.target_ohm = 100;
    b.si.impedance_deviations = {impedance};
    kr::ReferencePlaneSplitFinding split;
    split.net_name = "IN";
    split.signal_layer = "F.Cu";
    split.reference_layer = "B.Cu";
    split.gap_length_um = 400;
    b.si.reference_splits = {split};
    kr::ReturnViaFinding far;
    far.via_pos_um = {12000, 9000};
    far.nearest_return_via_um = 5000;
    b.si.return_via_findings = {far};
    kr::SignalEdgeFinding plane_edge;
    plane_edge.kind = kr::SignalEdgeKind::PlaneEdge;
    plane_edge.net_name = "CLK";
    plane_edge.signal_layer = "F.Cu";
    plane_edge.reference_layer = "In1.Cu";
    plane_edge.min_distance_h = 1.5;
    plane_edge.limit_h = 3.0;
    plane_edge.worst_pos_um = {15000, 10000};
    plane_edge.worst_edge_pos_um = {15000, 9700};
    kr::SignalEdgeFinding board_edge = plane_edge;
    board_edge.kind = kr::SignalEdgeKind::BoardEdge;
    board_edge.worst_pos_um = {18000, 500};
    board_edge.worst_edge_pos_um = {18000, 0};
    b.signal_boundaries.edge_findings = {plane_edge, board_edge};
    kr::ForeignRegionFinding foreign_reg;
    foreign_reg.net_name = "DIG";
    foreign_reg.region_name = "Analog";
    foreign_reg.region_kind = "analog_rf";
    foreign_reg.layers = {"F.Cu"};
    foreign_reg.length_inside_um = 4000;
    foreign_reg.sample_pos_um = {25000, 15000};
    foreign_reg.sample_end_um = {27000, 15000};
    b.signal_boundaries.foreign_region_findings = {foreign_reg};
    kr::GateLoopHazard separation, area;
    separation.loop_name = "A";
    separation.max_separation_mm = 3;
    separation.max_allowed_separation_mm = 2;
    area.loop_name = "B";
    area.loop_area_mm2 = 9;
    area.max_allowed_loop_area_mm2 = 5;
    b.si.gate_loop_hazards = {separation, area};
    kr::MergedPlaneAntipadSlotFinding slot, web;
    slot.slot_length_um = 2000;
    web.min_web_um = 50;
    web.centroid_um = {1000, 1000};
    b.antipad_sliver.merged_plane_antipad_slots = {slot, web};
    kr::SameNetEtchSliverFinding sliver;
    sliver.reference_a = "U1.1";
    sliver.reference_b = "track";
    sliver.gap_um = 40;
    b.antipad_sliver.same_net_etch_slivers = {sliver};
    kr::DiffChannelAuditReport channel;
    channel.channel_name = "USB";
    kr::ChannelFinding leg, part_finding;
    leg.kind = "channel_open_leg";
    leg.leg = "P";
    leg.measured_value = 1;
    part_finding.kind = "channel_esd_pad_disconnected";
    part_finding.component = "U2";
    part_finding.measured_value = 3;
    part_finding.limit_value = 1;
    part_finding.units = "mm";
    channel.findings = {leg, part_finding};
    b.diff_channels = {channel};

    const auto hygiene = [&](kr::HygieneKind kind, std::string reference, std::optional<double> measured, std::optional<double> limit) {
        kr::HygieneFinding h;
        h.kind = kind;
        h.reference = std::move(reference);
        h.net_name = "IN";
        h.layer = "F.Cu";
        h.measured_value = measured;
        h.threshold_value = limit;
        b.hygiene.findings.push_back(h);
    };
    hygiene(kr::HygieneKind::OrphanStub, "", 700, {});
    hygiene(kr::HygieneKind::DanglingVia, "", 1, 2);
    hygiene(kr::HygieneKind::AcuteAcidTrap, "", 45, 89.5);
    hygiene(kr::HygieneKind::AwkwardPadEntry, "U1.1", 0, 5);
    hygiene(kr::HygieneKind::MountingHoleClearance, "U1.", 100, 500);
    hygiene(kr::HygieneKind::SilkscreenHazard, "U2:fp_line vs U1.2", {}, {});
    hygiene(kr::HygieneKind::SolderMaskHazard, "via#1 vs via#2", 50, 100);

    kr::FabLimitFinding ring;
    ring.code = "below_min_pth_annular_ring";
    ring.subject = "U1-2";
    ring.measured_um = 50;
    ring.limit_um = 100;
    auto zone = ring;
    zone.code = "copper_to_board_edge";
    zone.subject = "zone:GND";
    zone.layer = "B.Cu";
    b.fab_profile.hard_limit_findings = {ring, zone};
    kr::FabSurchargeFinding small;
    small.code = "small_via_surcharge";
    small.subject = "via:";
    small.drill_um = 150;
    b.fab_profile.surcharge_findings = {small};
    kr::FabViaProtectionFinding protection;
    protection.code = "via_protection_not_offered";
    protection.subject = "2 vias";
    b.fab_profile.via_protection_findings = {protection};
    kr::FabDrillViolation drill;
    drill.rule_id = "fab-rules.max-drill";
    drill.footprint_ref = "U2";
    drill.pad_number = "2";
    drill.drill_um = 7000;
    drill.limit_um = 6300;
    r.fab_drills.violations = {drill};
    kr::DrillAspectFinding aspect{};
    aspect.kind = kr::DrillEntityKind::Via;
    aspect.position_um = {12000, 9000};
    aspect.depth_um = 1600;
    aspect.diameter_um = 100;
    aspect.ratio = 16;
    r.fab_drills.aspect_findings = {aspect};
    kr::InsideCornerFinding corner, in_part;
    in_part.reference = "U1";
    b.inside_corners.findings = {corner, in_part};

    kr::DecouplingFinding cap;
    cap.rule_id = "decoupling-review.decoupling-too-far";
    cap.ic_ref = "U1";
    cap.pin_number = "2";
    cap.distance_basis = "routed_copper";
    cap.routed_distance_um = 12000;
    r.decoupling.findings = {cap};
    kr::CommutationLoopResult loop;
    loop.input_capacitor.state = kr::InputCapacitorState::Warning;
    loop.input_capacitor.code = "converter-review.input-capacitor-too-far";
    loop.input_capacitor.converter_ref = "U2";
    loop.input_capacitor.input_pad = "2";
    loop.input_capacitor.limit_mm = 5;
    loop.input_capacitor.capacitor = kr::InputCapacitorCandidate{};
    loop.input_capacitor.capacitor->path_mm = 10.8;
    b.commutation_loops.loops = {loop, kr::CommutationLoopResult{}};
    kr::PowerStageAuditFinding missing, neck;
    missing.zone_name = "SW";
    neck.code = kr::PowerStageAuditCode::NeckTooNarrow;
    neck.terminal = "U1.2";
    neck.measured_value = 100;
    neck.required_value = 500;
    neck.position_um = {10000, 9000};
    b.power_stage_pours.findings = {missing, neck};
    kr::VminCaseSignoffResult vmin;
    vmin.findings = {{"vmin.pin_undervoltage", "error", "U1-2", "low"}, {"vmin.power_track_ampacity", "error", "track 7", "hot"}};
    kr::ViaCurrentReport current;
    current.findings = {{"dc.via_barrel_current", "error", "GND", "v", {12000, 9000}, 3, 2, "hot"}};
    vmin.via_currents = {current};
    b.vmin_signoff = {vmin};
    kr::SenseTapAuditResult tap;
    kr::SenseTapViolation tap_violation;
    tap_violation.sense_pin = "U1:1";
    tap_violation.dist_to_allowed_um = 900;
    tap_violation.tap_radius_um = 300;
    tap.tap_violations = {tap_violation};
    kr::QuietZoneViolation quiet;
    quiet.sense_net = "IN";
    quiet.measured_clearance_um = 100;
    quiet.min_clearance_um = 200;
    tap.quiet_violations = {quiet};
    b.sense_tap_audit.sense_taps = {tap};

    kr::AssemblyPlacementFinding heat;
    heat.primary_ref = "U1";
    heat.primary_pad = "1";
    heat.secondary_ref = "U2";
    heat.secondary_pad = "1";
    heat.measured_mm = 1;
    heat.threshold_mm = 2.7;
    auto head = heat;
    head.audit_class = kr::AssemblyAuditClass::HoleHeadClear;
    head.primary_ref = "via@12.000,9.000";
    b.assembly_placement.findings = {heat, head};
    b.assembly_variant.emplace();
    b.assembly_variant->findings = {{kr::AssemblyIssue::Missing, "id", "U1", "absent"}, {kr::AssemblyIssue::Unassessed, "file", "", "no data"}};
    b.pick_and_place.emplace();
    kr::PositionFinding moved{kr::PositionIssue::X, "id", "U2", "moved"};
    moved.error = 2;
    moved.limit = 0.1;
    moved.units = "mm";
    b.pick_and_place->findings = {moved};
    b.tool_access.emplace();
    b.tool_access->findings = {{kr::ToolAccessIssue::Fixed, "U1", "U2", -100, 200}, {kr::ToolAccessIssue::Cycle, "", "", {}, 0}};
    kr::PlacementLegalityViolation gap, unknown;
    gap.kind = kr::PlacementViolationKind::CourtyardGap;
    gap.part_ref = "U1";
    gap.other_ref = "U2";
    unknown.kind = kr::PlacementViolationKind::RuleNotEvaluated;
    unknown.rule = "gap";
    b.placement_rules.findings = {gap, unknown};
    b.rule_coverage.emplace();
    b.rule_coverage->diagnostics = {{"rule_coverage.unused-net-class", "warning", "HV", "unused", {}}};
    kr::InsulationPairResult pair;
    pair.a = "HV";
    pair.b = "LV";
    pair.air_distance_mm = 1;
    kr::InsulationCheck low, none, pass;
    low.requirement = "clearance";
    low.required_mm = 3;
    low.result = kr::InsulationResult::Fail;
    low.finding = kr::InsulationFindingKind::ClearanceLow;
    low.reasons = {"The air", "is short."};
    none.finding = kr::InsulationFindingKind::InputMissing;
    pair.checks = {low, none, pass};
    b.insulation.pairs = {pair};
    kr::ProtectionCheckReport check;
    kr::ProtectionStateReport state;
    kr::ProtectionResult normal, isolation;
    normal.status = kr::ProtectionStatus::Fail;
    normal.finding = kr::ProtectionFindingKind::OpenNormalPath;
    normal.from = "U1.1";
    isolation.finding = kr::ProtectionFindingKind::Unassessed;
    isolation.from = "J9.1";
    state.connections = {normal, kr::ProtectionResult{}};
    state.isolation = {isolation};
    check.states = {state};
    b.protection_checks = {check};
    kr::ElectricalIntentObligation bad, on_board, good;
    bad.rule_id = "electrical-intent.commutation-loop";
    bad.status = kr::ObligationStatus::Violated;
    bad.layer = "F.Cu";
    bad.net_name = "IN";
    bad.measured_value = 9;
    bad.limit_value = 5;
    on_board = bad;
    on_board.rule_id = "electrical-intent.thermal-dc-signoff";
    on_board.layer = "board";
    on_board.reference = "U1";
    good.status = kr::ObligationStatus::Verified;
    r.finding_witnesses.obligations = {bad, on_board, good};

    const auto order = kr::build_finding_order(r, pcb, 0, 0);
    int total = 0;
    for (const auto g : kr::kFindingGroups) total += order.findings_in(g);
    CHECK(total == 2 + 2 + 1 + 1 + 1 + 3 + 2 + 2 + 1 + 2 + 7 + 4 + 2 + 2 + 1 + 1 + 2 + 3 + 2 + 2 + 2 + 1 + 2 + 2 + 1 + 2 + 2 + 2);

    CHECK(only(order, "MisplacedPin1Marker").position_um->x == 20000);  // The pin, and not the mark.
    CHECK(only(order, "MisplacedPin1Marker").end_um->x == 5000);
    CHECK(only(order, "MissingPin1Marker").position_um->x == 5000);
    CHECK(only(order, "si.impedance-deviation").limit_kind == "target");
    CHECK(only(order, "plane_void").object == "net IN on F.Cu");
    CHECK(only(order, "si.return-via-proximity").object == "via at 12, 9 mm");
    CHECK(only(order, "si.plane-edge-proximity").units == "H");
    CHECK(only(order, "si.board-edge-proximity").other == "Edge.Cuts");
    CHECK(only(order, "si.foreign-region-crossing").units == "mm");
    CHECK(only(order, "channel_open_leg").object == "channel USB leg P");
    CHECK(only(order, "channel_esd_pad_disconnected").limit_kind == "maximum");
    CHECK_FALSE(only(order, "orphan_stub").limit);
    CHECK(only(order, "dangling_via").units == "layers");
    CHECK(only(order, "acute_acid_trap").units == "deg");
    CHECK_FALSE(only(order, "awkward_pad_entry").measured);  // The angle is permitted, so it is not the cause.
    CHECK(only(order, "awkward_pad_entry").object == "U1 pin 1");
    CHECK(only(order, "mounting_hole_clearance").object == "U1");
    CHECK(only(order, "silkscreen_hazard").object == "U1 pin 2");
    CHECK(only(order, "solder_mask_hazard").object == "via#1 vs via#2");
    CHECK(only(order, "below_min_pth_annular_ring").net == "GND");
    CHECK(only(order, "copper_to_board_edge").object == "zone of net GND on B.Cu");
    CHECK(only(order, "small_via_surcharge").object == "via without a net");
    CHECK(only(order, "via_protection_not_offered").object == "2 vias");
    CHECK(only(order, "fab-rules.max-drill").object == "U2 pin 2");
    CHECK(only(order, "fab-rules.max-drill-aspect").units == "ratio");
    CHECK(only(order, "decoupling-review.decoupling-too-far").measured == 12000);
    CHECK(only(order, "converter-review.input-capacitor-too-far").measured == 10.8);
    CHECK_FALSE(only(order, "power_stage.missing_zone").position_um);
    CHECK(only(order, "power_stage.neck_too_narrow").object == "U1 pin 2");
    CHECK(only(order, "vmin.pin_undervoltage").position_um->y == Catch::Approx(9000));
    CHECK(only(order, "vmin.power_track_ampacity").object == "track 7");
    CHECK(only(order, "SenseTapViolation").object == "U1 pin 1");
    CHECK(only(order, "hole-head-clear").object == "via@12.000,9.000");
    CHECK(only(order, "assembly.missing").position_um->x == 10000);
    CHECK(only(order, "assembly.unassessed").object == "file");
    CHECK(only(order, "tool.fixed").limit_kind == "minimum");
    CHECK(only(order, "rule_not_evaluated").object == "rule gap");
    CHECK(only(order, "rule_coverage.unused-net-class").object == "HV");
    CHECK(only(order, "insulation.clearance-low").message == "clearance: The air is short.");
    CHECK(only(order, "protection_open_normal_path").position_um->x == Catch::Approx(10000));
    CHECK_FALSE(only(order, "protection_unassessed").position_um);
    CHECK(only(order, "electrical-intent.commutation-loop").position_um);
    CHECK_FALSE(only(order, "electrical-intent.thermal-dc-signoff").position_um);
    parsed(kr::format_finding_order_json(order));

    // Each finding has a page.
    for (const auto& row : order.rows)
        for (int member = 1; member <= static_cast<int>(row.findings.size()); ++member)
            CHECK(kr::render_finding_page_svg(pcb, order, {row.number, member}, "b").ends_with("</svg>\n"));
}

TEST_CASE("The mark is on the correct pad of a rotated part on each side", "[finding-page]") {
    // KiCad turns +X to -Y for 90 degrees. The file of a part on the back has mirrored coordinates already.
    for (const std::string layer : {"F.Cu", "B.Cu"}) {
        INFO(layer);
        const auto a = audit(amplifier(layer));
        const auto svg = kr::render_finding_page_svg(a.pcb, a.result.finding_order, {1, 1}, "amp");
        CHECK(element(svg, "mark").find("<circle cx=\"10000\" cy=\"8000\"") != std::string::npos);
        CHECK(element(svg, "board-mark").find("<circle cx=\"10000\" cy=\"8000\"") != std::string::npos);
        // The pad is 0.4 mm by 0.8 mm. Its angle makes 0.8 mm the width.
        const auto shape = element(svg, "pad");
        for (const auto* corner : {"9600,7800", "10400,7800", "10400,8200", "9600,8200"})
            CHECK(shape.find(corner) != std::string::npos);
        CHECK(svg.find("The copper near the finding, layer " + layer) != std::string::npos);
        CHECK((svg.find("through the board.") != std::string::npos) == (layer == "B.Cu"));
        CHECK(svg == kr::render_finding_page_svg(a.pcb, a.result.finding_order, {1, 1}, "amp"));
    }
}

TEST_CASE("A finding page has the numbers, the scale and the facts", "[finding-page]") {
    const auto pcb = kr::read_kicad_pcb(amplifier());
    auto f = record("solder_mask_hazard", "U1 pin 2", "error", 97.781, 100);
    f.reference = "U1";
    f.pad = "2";
    f.net = "GND";
    f.layer = "F.Mask";
    f.other = "zone";
    f.position_um = Vec2{10000, 9000};
    f.end_um = Vec2{12000, 9000};
    auto second = f;
    second.measured = 99;
    const auto order = order_of({f, second});
    const auto svg = kr::render_finding_page_svg(pcb, order, {1, 2}, "amp");
    CHECK(svg.find("docs/troubleshooting/more-drc-errors.md") != std::string::npos);
    for (const auto* text : {">1</text>", ">2</text>", ">3</text>", ">U1</text>", ">2 mm</text>", ">99 um</text>", ">100 um (minimum)</text>",
                             ">solder_mask_hazard</text>", ">test</text>", ">error</text>", ">F.Mask</text>", ">x 10 mm, y 9 mm</text>",
                             "layer F.Cu</text>", ">Finding 1.2 of 1</text>", ">Board: amp</text>", ">The circuit can be unreliable</text>",
                             "This is finding 2 of 2"}) {
        INFO(text);
        CHECK(svg.find(text) != std::string::npos);
    }
    CHECK(svg.find(">U2</text>") == std::string::npos);  // This part is not near the finding.
    CHECK(element(svg, "span").find("x1=\"10000\" y1=\"9000\" x2=\"12000\" y2=\"9000\"") != std::string::npos);
    const auto joined = svg.substr(svg.find("class=\"joined\""), 120);
    CHECK(joined.find("cx=\"10000\"") != std::string::npos);
    CHECK_THROWS_AS(kr::render_finding_page_svg(pcb, order, {1, 3}, "amp"), std::invalid_argument);
}

TEST_CASE("Labels do not go on other labels and the circle is at the finding", "[finding-page]") {
    // Five pads with a pitch of 0.05 mm. Their numbers do not fit, but the number of the finding's pad does.
    std::string pads;
    for (int i = 0; i < 5; ++i)
        pads += "(pad \"" + std::to_string(11 + i) + "\" smd rect (at " + std::to_string(0.05 * i) + " 0) (size 0.03 0.8) (layers \"F.Cu\") (net \"N\"))\n";
    const auto pcb = kr::read_kicad_pcb(board(part("U1", "10 10", pads) + part("U2", "10.1 10", pad("1", "M", "", 0))));
    auto f = record("copper_spacing_violation", "U1 pin 13", "", 20, 90);
    f.message.clear();
    for (int i = 0; i < 60; ++i) f.message += "word ";
    f.reference = "U1";
    f.pad = "13";
    f.layer = "F.Cu";
    f.position_um = Vec2{10100, 10000};
    const auto at_pad = kr::render_finding_page_svg(pcb, order_of({f}), {1, 1}, "b");
    CHECK(at_pad.find(">13</text>") != std::string::npos);
    for (const auto* other : {">12</text>", ">14</text>"}) CHECK(at_pad.find(other) == std::string::npos);
    CHECK(at_pad.find("pad numbers do not fit in the picture.") != std::string::npos);
    CHECK(at_pad.find(">U1</text>") != std::string::npos);
    CHECK(at_pad.find(">U2</text>") != std::string::npos);
    // The name of U2 goes below its pad, because the name of U1 is above it.
    CHECK(at_pad.find("y=\"10579\" font-size=\"152\">U2</text>") != std::string::npos);
    CHECK(at_pad.find(std::string(108, 'x')) == std::string::npos);
    for (std::size_t i = at_pad.find(">word"); i != std::string::npos; i = at_pad.find(">word", i + 1))
        CHECK(at_pad.find('<', i) - i <= 109);

    // The position is nearer to pad 13, but the finding is about pad 12.
    f.pad = "12";
    f.position_um = Vec2{10100, 9700};
    const auto beside = kr::render_finding_page_svg(pcb, order_of({f}), {1, 1}, "b");
    CHECK(element(at_pad, "mark").find("r=\"454\"") != std::string::npos);
    CHECK(element(beside, "mark").find("cx=\"10100\" cy=\"9700\" r=\"196\"") != std::string::npos);
    CHECK(element(beside, "pad").find("10035,9600") != std::string::npos);
    CHECK(element(beside, "pad").find("10085,9600") == std::string::npos);
}

TEST_CASE("A finding without a position gives a page that says so", "[finding-page]") {
    const auto pcb = kr::read_kicad_pcb(amplifier());
    auto f = record("rule_coverage.unused-net-class", "HV", "");
    const auto svg = kr::render_finding_page_svg(pcb, order_of({f}), {1, 1}, "amp");
    CHECK(svg.find("This finding has no position on the board, so the page has no picture.") != std::string::npos);
    CHECK(svg.find("The check gives no measured value.") != std::string::npos);
    CHECK(svg.find("The check gives no limit.") != std::string::npos);
    CHECK(svg.find("The check gives no severity.") != std::string::npos);
    CHECK(svg.find("id=\"mark\"") == std::string::npos);
    CHECK(svg.find("viewBox=\"0 0 1200") != std::string::npos);
}

TEST_CASE("The page clips copper areas and shows round shapes, arcs and a board without an edge", "[finding-page]") {
    const std::string items =
        part("U1", "10 10", "(pad \"1\" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers \"*.Cu\") (net \"A\"))\n"
                            "(pad \"2\" smd oval (at 1.5 0) (size 0.4 0.9) (layers \"F.Cu\") (net \"B\"))\n") +
        "(arc (start 10 10) (mid 11 9) (end 12 10) (width 0.2) (layer \"F.Cu\") (net \"A\"))\n"
        "(zone (net \"A\") (net_name \"A\") (layer \"F.Cu\") (hatch edge 0.5) (polygon (pts (xy -50 -50) (xy 90 -50) (xy 90 90) (xy -50 90)))\n"
        "(filled_polygon (layer \"F.Cu\") (pts (xy -50 -50) (xy 90 -50) (xy 90 90) (xy -50 90))))\n";
    const std::string head = "(kicad_pcb (version 20260206) (generator \"test\")\n(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n";
    auto f = record("via_to_copper", "U1 pin 1");
    f.net = "A";
    f.layer = "Edge.Cuts";
    f.reference = "U1";
    f.pad = "1";
    f.position_um = Vec2{10000, 10000};
    const auto svg = kr::render_finding_page_svg(kr::read_kicad_pcb(head + items + ")\n"), order_of({f}), {1, 1}, "b");
    CHECK(svg.find("<polygon points=\"12500,7500 12500,12500 7500,12500 7500,7500\"/>") != std::string::npos);
    CHECK(svg.find("-50000") == std::string::npos);
    // The ends of pad 2 are half circles that go to the ends of its box.
    CHECK(svg.find(" A200 200 0 0 1 11500,9550 A200 200 0 0 1 ") != std::string::npos);
    CHECK(svg.find(" A200 200 0 0 1 11500,10450 A200 200 0 0 1 ") != std::string::npos);
    CHECK(svg.find("id=\"pad\"") < svg.find("class=\"holes\""));  // The red pad does not hide its hole.
    CHECK(element(svg, "pad").find("<circle cx=\"10000\" cy=\"10000\" r=\"500\"") != std::string::npos);
    const auto round = kr::render_finding_page_svg(
        kr::read_kicad_pcb(head + "(gr_circle (center 10 10) (end 20 10) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n" + items + ")\n"),
        order_of({f}), {1, 1}, "b");
    CHECK(round.find("class=\"edge\"") != std::string::npos);
    CHECK(round.find("L20000,10000") != std::string::npos);
}

TEST_CASE("Text from a board cannot add markup to a page or to the report", "[finding-page]") {
    const std::string bad = "U1<script>&\"' \xE2\x80\xAE\x01\xFF";
    CHECK(kr::finding_text(bad) == "U1&lt;script&gt;&amp;&quot;&#39; \xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD");
    CHECK(kr::finding_text("\xCE\xA9 \xF0\x9F\x99\x82\n") == "\xCE\xA9 \xF0\x9F\x99\x82 ");
    for (const auto* invalid : {"\xC0\x80", "\xED\xA0\x80", "\xEF\xBF\xBF", "\xF4\x90\x80\x80", "\xE2\x80", "\xE0\x80\x80"}) {
        const auto text = kr::finding_text(invalid);
        CHECK(text.starts_with("\xEF\xBF\xBD"));
    }
    const auto a = audit(amplifier("F.Cu", "U1<script>&'"));
    const auto svg = kr::render_finding_page_svg(a.pcb, a.result.finding_order, {1, 1}, "a<b");
    const auto html = kr::render_unified_audit_html(a.result);
    for (const auto& page : {svg, html}) {
        CHECK(page.find("<script") == std::string::npos);
        CHECK(page.find("U1&lt;script&gt;&amp;&#39; pin 3") != std::string::npos);
    }
    CHECK(svg.find("Board: a&lt;b") != std::string::npos);
    parsed(kr::format_unified_audit_json(a.result));

    auto f = record("pin.open_input", std::string(200, 'x'), "note");
    f.message = std::string(5000, 'y');
    const auto cut = kr::render_finding_page_svg(a.pcb, order_of({f}), {1, 1}, "b");
    CHECK(cut.find("[140 more characters]") != std::string::npos);
    CHECK(cut.find("[3800 more characters]") != std::string::npos);
    CHECK(cut.size() < 10000);
}

TEST_CASE("Skip a pad label that has only UTF-8 continuation bytes", "[finding-page]") {
    auto pcb = kr::read_kicad_pcb(amplifier());
    auto& pad = pcb.footprints.front().pads.front();
    auto f = record("pin.open_input", "U1");
    f.layer = "F.Cu";
    f.position_um = pad.position_um;
    pad.pad_number = "\x80\xBF";
    const auto svg = kr::render_finding_page_svg(pcb, order_of({f}), {1, 1}, "board");
    CHECK(svg.find("\xEF\xBF\xBD") == std::string::npos);
    CHECK(svg.find("U1") != std::string::npos);
}

TEST_CASE("Non-finite measurements and limits sort as absent values", "[finding-order]") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const auto item = [](const char* name, double value, double limit) {
        return record("plane_void", name, "warning", value, limit);
    };
    std::vector<FindingRecord> items{item("a", nan, 2), item("b", 1, nan), item("c", inf, 3),
                                     item("d", 3, -inf), item("e", 1, 3), item("f", 0, 3)};
    for (std::size_t n = 0; n < items.size(); ++n) {
        const auto rows = kr::order_findings(items);
        REQUIRE(rows.size() == 6);
        for (std::size_t i = 0; i < rows.size(); ++i)
            CHECK(rows[i].findings.front().object == std::string(1, "feabcd"[i]));
        std::rotate(items.begin(), items.begin() + 1, items.end());
    }
    auto x = item("same", nan, 1), y = item("same", nan, 2);
    x.position_um = Vec2{nan, 2};
    const auto joined = kr::order_findings({y, x});
    REQUIRE(joined.front().findings.size() == 2);
    CHECK(joined.front().findings.front().limit == 1);
}

TEST_CASE("Finding values have units and a finite number", "[finding-page]") {
    CHECK(kr::finding_value(80.4999, "um") == "80.5 um");
    CHECK(kr::finding_value(9181.6, "um") == "9.182 mm");
    CHECK(kr::finding_value(-0.00001, "mm") == "0 mm");
    CHECK(kr::finding_value(16, "ratio") == "16");
    CHECK(kr::finding_value(std::numeric_limits<double>::quiet_NaN(), "um").empty());
    kr::UnifiedAuditResult r;
    kr::HygieneFinding h;
    h.pos_um = {std::numeric_limits<double>::infinity(), 0};
    h.measured_value = std::numeric_limits<double>::quiet_NaN();
    r.board_audit.hygiene.findings = {h};
    const auto order = kr::build_finding_order(r, kr::read_kicad_pcb(board("")), 0, 0);
    CHECK_FALSE(order.rows[0].findings[0].position_um);
    CHECK_FALSE(order.rows[0].findings[0].measured);
}

TEST_CASE("The command writes the selected finding pages", "[finding-page][cli]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("kr_test_finding_page_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    const auto path = [&](const char* name) { return (dir / name).string(); };
    std::ofstream(path("amp.kicad_pcb"), std::ios::binary) << amplifier();
    const auto run = [&](std::vector<std::string> more, std::string* errors = nullptr) {
        std::vector<std::string> args = {"--pcb-in", path("amp.kicad_pcb")};
        args.insert(args.end(), more.begin(), more.end());
        std::ostringstream out, err;
        const int code = kr::run_cli(args, out, err);
        if (errors) *errors = err.str();
        return code;
    };
    const int plain = run({"--audit-board"});
    CHECK(run({"--finding-page", "1=" + path("one.svg"), "--finding-page", "2=" + path("two.svg"), "--threads", "1"}) == plain);
    const auto one = read(path("one.svg"));
    CHECK(one.find(">U1 pin 3</text>") != std::string::npos);
    CHECK(read(path("two.svg")).find(">Finding 2 of ") != std::string::npos);
    CHECK(run({"--finding-page", "1=" + path("four.svg"), "--threads", "4"}) == plain);
    CHECK(read(path("four.svg")) == one);

    std::string errors;
    CHECK(run({"--finding-page", "1=" + path("no.svg"), "--finding-page", "999=" + path("no2.svg"), "--audit-json", path("no.json")}, &errors) ==
          kr::kExitUsage);
    CHECK(errors.find("--finding-page 999.1: the report has") != std::string::npos);
    CHECK_FALSE(fs::exists(path("no.svg")));
    CHECK_FALSE(fs::exists(path("no.json")));
    for (const auto& value : {std::string("1"), std::string("x=a.svg"), "0=" + path("a.svg"), "1=" + path("a.html"), std::string("1="), std::string()}) {
        INFO(value);
        CHECK(run({"--finding-page", value}) == kr::kExitUsage);
    }
    CHECK(run({"--finding-page"}) == kr::kExitUsage);
    CHECK(run({"--finding-page", "1=" + path("a.svg"), "--finding-page", "2=" + path("a.svg")}) == kr::kExitUsage);
    CHECK(run({"--finding-page", "1=" + path("a.svg"), "--report-html", path("a.svg")}) == kr::kExitUsage);
    CHECK(run({"--finding-page", "1=" + path("a.svg"), "--input", path("x.dsn"), "--output", path("x.ses")}, &errors) == kr::kExitUsage);
    CHECK(errors.find("requires a standalone audit") != std::string::npos);
    CHECK_FALSE(fs::exists(path("a.svg")));
    CHECK(run({"--finding-page", "1=" + (dir / "none" / "a.svg").string()}, &errors) == kr::kExitError);
    std::ostringstream out, err;
    CHECK(kr::run_cli({"--finding-page", "1=" + path("a.svg")}, out, err) == kr::kExitUsage);  // Without a board.
    fs::remove_all(dir);
}
