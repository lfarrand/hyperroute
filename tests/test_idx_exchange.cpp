// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/idx_exchange.hpp"
#include "kr/board_input.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include "test_environment.hpp"

namespace {
using namespace kr;
const std::string hole = "00000000-0000-4000-8000-000000000001";
const std::string connector = "00000000-0000-4000-8000-000000000002";
const std::string sensor = "00000000-0000-4000-8000-000000000003";
const std::string edge = "00000000-0000-4000-8000-000000000004";
const std::string cut = "00000000-0000-4000-8000-000000000005";
const std::string zone = "00000000-0000-4000-8000-000000000006";
constexpr auto accept = IdxDecision::Accept;
constexpr auto reject = IdxDecision::Reject;

std::string replace(std::string text, const std::string& old, const std::string& next) {
    const auto at = text.find(old);
    REQUIRE(at != text.npos);
    text.replace(at, old.size(), next);
    return text;
}

IdxRevision design() {
    IdxRevision r;
    r.files.board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user "F.Silkscreen")
  (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user) (31 "F.CrtYd" user "F.Courtyard"))
 (setup (pad_to_mask_clearance 0))
 (footprint "MountingHole" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000001") (at 5 5)
  (property "Reference" "MH1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu" "*.Mask")
   (uuid "00000000-0000-4000-8000-000000000007")))
 (footprint "Connector" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000002") (at 10 5)
  (property "Reference" "J1" (at 0 0) (layer "F.SilkS") (hide yes))
  (property "Height" "3" (at 0 0) (layer "F.SilkS") (hide yes))
  (fp_rect (start -1 -1) (end 1 1) (stroke (width 0.05) (type default)) (fill no) (layer "F.CrtYd"))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (uuid "00000000-0000-4000-8000-000000000008")))
 (footprint "Sensor" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000003") (at 18 5)
  (property "Reference" "U1" (at 0 0) (layer "F.SilkS") (hide yes))
  (property "Height" "1" (at 0 0) (layer "F.SilkS") (hide yes))
  (fp_rect (start -1 -1) (end 1 1) (stroke (width 0.05) (type default)) (fill no) (layer "F.CrtYd")))
 (gr_rect (start 0 0) (end 30 20) (stroke (width 0.05) (type default)) (fill no)
  (layer "Edge.Cuts") (uuid "00000000-0000-4000-8000-000000000004"))
 (gr_circle (center 25 15) (end 26 15) (stroke (width 0.05) (type default)) (fill no)
  (layer "Edge.Cuts") (uuid "00000000-0000-4000-8000-000000000005"))
 (zone (net "") (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000000006") (hatch edge 0.5)
  (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints not_allowed))
  (polygon (pts (xy 2 12) (xy 6 12) (xy 6 16) (xy 2 16))))
))";
    r.enclosure = IdxEnclosure{{0, 0}, {32000000, 22000000}, 5000000, 3000000};
    auto& area = r.regions["limit"];
    area.kind = IdxKind::HeightKeepout;
    area.shape = IdxShape::Rect;
    area.points = {{16000000, 2000000}, {21000000, 8000000}};
    area.height = 2000000;
    auto& bend = r.regions["bend"];
    bend.kind = IdxKind::Bend;
    bend.shape = IdxShape::Rect;
    bend.points = {{22000000, 0}, {23000000, 20000000}};
    auto& inside = r.regions["inside"];
    inside.kind = IdxKind::Keepin;
    inside.shape = IdxShape::Rect;
    inside.points = {{1000000, 1000000}, {29000000, 19000000}};
    return r;
}

IdxMessage changes(const IdxMessage& base) {
    auto items = base.items;
    items.at(hole).points.front().x += 1000000;
    items.at(connector).points.front().y += 2000000;
    items.at(sensor).points.front().x += 500000;
    return idx_propose(base, "T2", items);
}

void roundtrip(const IdxMessage& message) {
    const auto xml = idx_xml(message), json = idx_json(message);
    CHECK(idx_xml(read_idx_xml(xml)) == xml);
    CHECK(idx_json(read_idx_json(json)) == json);
    CHECK(idx_json(read_idx_xml(xml)) == json);
    CHECK(idx_xml(read_idx_json(json)) == xml);
}

TEST_CASE("IDX baselines and changes have stable identities and exact units", "[idx][item613]") {
    const auto r = design();
    for (const auto* version : {"3.0", "4.0"}) {
        const auto base = idx_baseline(r, "T1", version);
        REQUIRE(base.items.size() == 9);
        CHECK(base.board_sha256 == input_sha256(r.files.board));
        CHECK(base.items.at(hole).kind == IdxKind::MountingHole);
        CHECK(base.items.at(hole).drill == 2000000);
        CHECK(base.items.at(connector).height == 3000000);
        CHECK(base.items.at(edge).kind == IdxKind::Outline);
        CHECK(base.items.at(cut).kind == IdxKind::Cutout);
        CHECK(base.items.at(zone).kind == IdxKind::Keepout);
        CHECK(idx_xml(base).find("SendInformation") != std::string::npos);
        CHECK(idx_xml(base) == idx_xml(idx_baseline(r, "T1", version)));
        roundtrip(base);
        const auto proposal = changes(base);
        CHECK(proposal.items.size() == 3);
        CHECK(proposal.sequence == 2);
        CHECK(idx_xml(proposal).find("SendChanges") != std::string::npos);
        roundtrip(proposal);
    }
}

TEST_CASE("IDX refuses malformed XML, entities and inconsistent decisions", "[idx][item613]") {
    const auto base = idx_baseline(design(), "T1");
    const auto p = changes(base);
    const auto xml = idx_xml(p), json = idx_json(p);
    for (const auto& bad : std::vector<std::string>{
        "<!DOCTYPE x [<!ENTITY x SYSTEM 'file:///local'>]>" + xml,
        "<!DOCTYPE x [<!ENTITY a 'aaa'><!ENTITY b '&a;&a;'>]>" + xml,
        replace(xml, "T2", "&x;"), replace(xml, "f:EDMDDataSet", "Other"),
        replace(xml, "<f:Sequence>2", "<f:Sequence>3"), replace(xml, "<f:Number>" + hole, "<f:Number>" + sensor),
        replace(xml, "SendChanges", "SendInformation"), xml + "<extra/>", xml.substr(0, xml.size() - 3),
        replace(xml, "UTF-8", "UTF-16"), replace(xml, "<f:Body>", "<f:Body a='b' a='b'>")})
        CHECK_THROWS(read_idx_xml(bad));
    for (const auto& bad : {replace(json, "board-x-right", "other"), replace(json, hole, sensor),
                            replace(json, "6000000", "2147483648"), replace(json, "6000000", "0.5"),
                            replace(json, "\"angle\":0", "\"angle\":0,\"angle\":0"), json + "!"})
        CHECK_THROWS(read_idx_json(bad));
    auto invalid = p;
    invalid.transaction = "T</f:Name>";
    CHECK_THROWS(idx_xml(invalid));
    CHECK_THROWS(idx_propose(base, "T1", p.items));
    CHECK_THROWS(idx_propose(base, "T2", base.items));
    CHECK_THROWS(idx_propose(base, "T3", {{"unknown", p.items.at(hole)}}));
}

TEST_CASE("IDX review compares the base, electrical revision and each proposal", "[idx][item613]") {
    auto r = design();
    const auto base = idx_baseline(r, "T1");
    const auto p = read_idx_xml(idx_xml(changes(base)));
    r.files.board = replace(r.files.board, "(at 5 5)", "(at 5 6)");
    const auto saved = r.files.board;
    const auto review = idx_review(base, r, p);
    CHECK_FALSE(review.at(hole).conflict.empty());
    CHECK(review.at(hole).current->points[0].y == 6000000);
    CHECK(review.at(hole).base.points[0].y == 5000000);
    CHECK(review.at(hole).proposed.points[0].x == 6000000);
    CHECK(review.at(sensor).conflict.empty());
    CHECK(review.at(connector).conflict.empty());
    const IdxDecisions all{{hole, accept}, {connector, reject}, {sensor, accept}};
    CHECK_THROWS(idx_stage(base, r, p, all, {}));
    CHECK_THROWS(idx_stage(base, r, p, {{hole, reject}}, {}));
    const auto no = idx_stage(base, r, p, {{hole, reject}, {sensor, reject}, {connector, reject}}, {});
    roundtrip(no.response);
    CHECK(no.staged.files.board == saved);
    CHECK(r.files.board == saved);
    auto stale = p;
    stale.sequence++;
    CHECK_THROWS(idx_review(base, r, stale));
    stale = p;
    stale.board_sha256.assign(64, '0');
    CHECK_THROWS(idx_review(base, r, stale));
    CHECK_THROWS(idx_review(idx_baseline(r, "T1"), r, p));
    r.files.rules = "(version 1)";
    CHECK_THROWS(idx_review(base, r, p));
}

TEST_CASE("IDX detects electrical edits and nested group locks without a pose change", "[idx][item613]") {
    auto r = design();
    const auto base = idx_baseline(r, "T1");
    const auto p = changes(base);
    r.files.board = replace(r.files.board, "(size 1 1)", "(size 1.2 1)");
    CHECK_FALSE(idx_review(base, r, p).at(connector).conflict.empty());
    r = design();
    r.files.board.insert(r.files.board.size() - 1,
        "(group \"outer\" (uuid \"outer\") (locked yes) (members \"inner\"))"
        "(group \"inner\" (uuid \"inner\") (members \"" + sensor + "\"))");
    const auto grouped = idx_baseline(r, "T3");
    CHECK(grouped.items.at(sensor).locked);
    CHECK_FALSE(idx_review(base, r, p).at(sensor).conflict.empty());
    CHECK_THROWS_AS(idx_stage(grouped, r, changes(grouped),
        {{sensor, accept}, {hole, reject}, {connector, reject}}, {}), std::invalid_argument);
    r.files.board = replace(r.files.board, sensor, connector);
    CHECK_THROWS(idx_baseline(r, "T4"));
}

TEST_CASE("IDX rejects crossed and degenerate mechanical polygons", "[idx][item613]") {
    auto r = design();
    const auto base = idx_baseline(r, "T1");
    auto poly = base.items.at(zone);
    std::swap(poly.points[2], poly.points[3]);
    CHECK_THROWS(idx_propose(base, "T2", {{zone, poly}}));
    poly.points[1] = poly.points[0];
    CHECK_THROWS(idx_propose(base, "T2", {{zone, poly}}));
    r.files.board.insert(r.files.board.size() - 1, R"(
        (gr_line (start 8 12) (end 12 12) (layer "Edge.Cuts") (uuid "line"))
        (gr_arc (start 12 12) (mid 10 14) (end 8 12) (layer "Edge.Cuts") (uuid "arc"))
        (gr_poly (pts (xy 16 12) (xy 18 12) (xy 18 14)) (layer "Edge.Cuts") (uuid "poly"))
    )");
    const auto extra = idx_baseline(r, "T3");
    roundtrip(extra);
    CHECK(extra.items.at("line").shape == IdxShape::Line);
    CHECK(extra.items.at("poly").shape == IdxShape::Polygon);
    auto arc = extra.items.at("arc");
    arc.points[1].y = 12000000;
    CHECK_THROWS(idx_propose(extra, "T4", {{"arc", arc}}));
}

TEST_CASE("IDX rejects lock, enclosure, keepin, bend and courtyard conflicts", "[idx][item613]") {
    auto r = design();
    const auto base = idx_baseline(r, "T1");
    auto check = [&](const std::string& id, const IdxItem& item) {
        const auto p = idx_propose(base, "T2", {{id, item}});
        const auto review = idx_review(base, r, p);
        CHECK_FALSE(review.at(id).conflict.empty());
        CHECK_THROWS_AS(idx_stage(base, r, p, {{id, accept}}, {}), std::invalid_argument);
    };
    auto item = base.items.at(sensor);
    item.points.front().x = 10000000;
    check(sensor, item);
    item = base.items.at(sensor);
    item.height = 3000000;
    check(sensor, item);
    item = base.items.at(connector);
    item.height = 6000000;
    check(connector, item);
    item = base.items.at("inside");
    item.points.front().x = 12000000;
    check("inside", item);
    item = base.items.at("bend");
    item.points.front().x = 17000000;
    check("bend", item);
    item = base.items.at(edge);
    item.points.back().x = 33000000;
    check(edge, item);
    item = base.items.at(zone);
    for (auto& point : item.points) {
        point.x += 6000000;
        point.y -= 9000000;
    }
    check(zone, item);
    r.files.board = replace(r.files.board, "(at 10 5)", "(locked yes) (at 10 5)");
    const auto locked = idx_baseline(r, "T1");
    auto p = changes(locked);
    CHECK(locked.items.at(connector).locked);
    CHECK_FALSE(idx_review(locked, r, p).at(connector).conflict.empty());
    CHECK_THROWS_AS(idx_stage(locked, r, p, {{connector, accept}, {hole, accept}, {sensor, reject}}, {}),
                    std::invalid_argument);
    p.items.at(connector).locked = false;
    CHECK_THROWS(idx_review(locked, r, p));
}

TEST_CASE("IDX checks the combined candidate and fails closed on a missing DRC report", "[idx][item613]") {
    const auto r = design();
    const auto base = idx_baseline(r, "T1");
    auto items = base.items;
    for (const auto& id : {sensor, connector}) items.at(id).points.front().x = 14000000;
    const auto p = idx_propose(base, "T2", items);
    const auto review = idx_review(base, r, p);
    CHECK_FALSE(review.at(sensor).conflict.empty());
    CHECK_FALSE(review.at(connector).conflict.empty());
    CHECK_THROWS_AS(idx_stage(base, r, p, {{sensor, accept}, {connector, accept}}, {}), std::invalid_argument);
    CHECK_THROWS_AS(idx_stage(base, r, p, {{sensor, accept}, {connector, reject}}, {}), std::bad_function_call);
    CHECK(r.files.board == design().files.board);
}

TEST_CASE("IDX decisions survive reverse exchange and stale replies fail", "[idx][item613]") {
    if (!krtest::environment("KR_TEST_IDX")) SKIP("Set KR_TEST_IDX for KiCad 10.0.9.");
    const auto original = design();
    auto current = original;
    current.files.board = replace(current.files.board, "(at 5 5)", "(at 5 6)");
    const auto base = idx_baseline(original, "T1");
    const auto p = read_idx_xml(idx_xml(changes(base)));
    const auto result = idx_stage(base, current, p, {{connector, reject}, {sensor, accept}, {hole, reject}});
    const auto after = idx_baseline(result.staged, "T3");
    CHECK(after.items.at(sensor).points[0].x == 18500000);
    CHECK(after.items.at(connector) == base.items.at(connector));
    CHECK(after.items.at(hole).points[0].y == 6000000);
    CHECK(after.items.at(hole).points[0].x == 5000000);
    CHECK(after.sequence == 2);
    CHECK(idx_baseline(current, "T1").items.at(sensor) == base.items.at(sensor));
    roundtrip(result.response);
    const auto response = read_idx_xml(idx_xml(result.response));
    const auto reverse = idx_apply_response(base, original, p, response);
    const auto received = idx_baseline(reverse, "T3");
    CHECK(received.items.at(sensor) == after.items.at(sensor));
    CHECK(received.items.at(hole) == base.items.at(hole));
    CHECK(received.items.at(connector) == base.items.at(connector));
    CHECK_THROWS(idx_apply_response(base, reverse, p, response, {}));
    CHECK_THROWS(idx_apply_response(base, current, p, response, {}));
    auto other = p;
    other.items.at(sensor).points.front().x++;
    CHECK_THROWS_AS(idx_apply_response(base, original, other, response, {}), std::invalid_argument);
    CHECK_THROWS(read_idx_xml(replace(idx_xml(response), "<v:Value>false", "<v:Value>true")));
}

TEST_CASE("IDX stages mechanical geometry on a KiCad copy and checks electrical clearance", "[idx][item613]") {
    if (!krtest::environment("KR_TEST_IDX")) SKIP("Set KR_TEST_IDX for KiCad 10.0.9.");
    const auto original = design();
    const auto base = idx_baseline(original, "T1", "3.0");
    auto items = base.items;
    items.at(hole).points[0].x += 500000;
    items.at(edge).points[1].x += 1000000;
    items.at(cut).points[1].x += 200000;
    items.at(connector).height = 4000000;
    items.at(connector).angle = 90000;
    items.at(connector).points[0].y += 1000000;
    for (auto& pt : items.at(zone).points) pt.x += 500000;
    items.at("bend").points[1].x += 100000;
    items.at("limit").height += 200000;
    items.at("inside").points[0].x += 200000;
    const auto proposal = idx_propose(base, "T2", items);
    roundtrip(proposal);
    IdxDecisions yes;
    for (const auto& entry : proposal.items) yes[entry.first] = accept;
    const auto staged = idx_stage(base, original, read_idx_xml(idx_xml(proposal)), yes).staged;
    const auto after = idx_baseline(staged, "T3");
    for (auto& [id, expected] : items) {
        expected.source = after.items.at(id).source;
        CHECK(after.items.at(id) == expected);
    }
    const auto runner = kicad_zone_runner();
    const auto before_drc = check_saved_board(original.files, runner);
    const auto after_drc = check_saved_board(staged.files, runner);
    CHECK(after_drc.violations == before_drc.violations);
    CHECK(after_drc.opens == before_drc.opens);
    auto bad = base.items.at(hole);
    bad.points = base.items.at(connector).points;
    const auto conflict = idx_propose(base, "T4", {{hole, bad}});
    CHECK_THROWS_WITH(idx_stage(base, original, conflict, {{hole, accept}}),
                      "KiCad found a new violation or open connection.");
    CHECK(original.files.board == design().files.board);
}

}  // namespace
