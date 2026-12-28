// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "test_environment.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/length_match.hpp"
#include "kr/topology_lock.hpp"

namespace {
const std::string first = "00000000-0000-4000-8000-000000000001";
const std::string second = "00000000-0000-4000-8000-000000000002";
const kr::TopologyMove move_bend{first, second, {10000, 10000}, 200, {}};

std::string fixture(const std::string& extra = "") {
    return R"((kicad_pcb (version 20241229) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user)
  (5 "F.SilkS" user) (25 "Edge.Cuts" user))
 (net 0 "") (net 1 "SIG") (net 2 "REF")
 (gr_rect (start -2 0) (end 22 16) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
 (footprint "T:A" (layer "F.Cu") (at 2 10)
  (property "Reference" "A1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG") (uuid "00000000-0000-4000-8000-000000000011")))
 (footprint "T:B" (layer "F.Cu") (at 18 10)
  (property "Reference" "B1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG") (uuid "00000000-0000-4000-8000-000000000012")))
 (footprint "T:C" (layer "F.Cu") (at 10 3)
  (property "Reference" "C1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 2 "REF") (uuid "00000000-0000-4000-8000-000000000013")))
 (footprint "T:D" (layer "B.Cu") (at 10 12)
  (property "Reference" "D1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "B.Cu") (net 2 "REF") (uuid "00000000-0000-4000-8000-000000000014")))
 (segment (start 2 10) (end 10 8) (width 0.2) (layer "F.Cu") (net 1) (uuid "00000000-0000-4000-8000-000000000001"))
 (segment (start 18 10) (end 10 8) (width 0.2) (layer "F.Cu") (net 1) (uuid "00000000-0000-4000-8000-000000000002"))
 (via (at 10 7) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (locked yes) (net 2) (uuid "00000000-0000-4000-8000-000000000003"))
 (segment (start 10 3) (end 10 7) (width 0.2) (layer "F.Cu") (net 2) (uuid "00000000-0000-4000-8000-000000000004"))
 (segment (start 10 7) (end 10 12) (width 0.2) (layer "B.Cu") (net 2) (uuid "00000000-0000-4000-8000-000000000005"))
)" + extra + ")\n";
}

void refused(const std::string& input, const kr::TopologyMove& request, std::string_view reason) {
    auto result = kr::move_with_topology_lock(input, request);
    INFO(result.refusal);
    REQUIRE(result.refusal == reason);
    REQUIRE(result.board == input);
}
}  // namespace

TEST_CASE("Topology lock refuses rigid copper and a shorter path across a pad", "[topology-lock]") {
    auto rigid = fixture();
    rigid.insert(rigid.find("(end 10 8)"), "(locked yes) ");
    refused(rigid, move_bend, "protected");
    auto legacy = fixture();
    legacy.insert(legacy.rfind("(end 10 8)"), "locked ");
    refused(legacy, move_bend, "protected");
    auto shorter = move_bend;
    shorter.target_um.y = 10500;
    auto pad = fixture(R"((footprint "T:X" (layer "F.Cu") (at 10 9)
       (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "REF")
        (uuid "00000000-0000-4000-8000-000000000015"))))");
    refused(pad, shorter, "topology");
    const auto result = kr::move_with_topology_lock(pad, shorter);
    REQUIRE(result.before.passages != result.after.passages);
    REQUIRE(result.after_um > result.before_um);
    // A board cutout has no copper centre to use for an obstacle cut.
    auto cutout = fixture(R"((gr_rect (start 9.7 9) (end 10.3 9.2) (layer "Edge.Cuts")))");
    refused(cutout, move_bend, "sweep");
}

TEST_CASE("Topology lock keeps branch anchors and refuses uncertain contacts", "[topology-lock]") {
    const std::string tail = R"( (width 0.2) (layer "F.Cu") (net 1) (uuid "00000000-0000-4000-8000-000000000006")))";
    refused(fixture("(segment (start 10 8) (end 12 6)" + tail), move_bend, "contact");
    refused(fixture("(segment (start 6 9) (end 6 6)" + tail), move_bend, "contact");
    auto input = fixture("(segment (start 2 10) (end 2 13)" + tail);
    auto result = kr::move_with_topology_lock(input, move_bend);
    REQUIRE(result.refusal.empty());
    REQUIRE(result.before == result.after);
    REQUIRE(result.before.contacts[0].size() == 2);
    REQUIRE(result.before.contacts[1].size() == 1);
    REQUIRE(result.board.find("(segment (start 2 10) (end 2 13)" + tail) != std::string::npos);
}

TEST_CASE("Topology lock protects both the net and the segment metadata", "[topology-lock]") {
    const auto pcb = kr::read_kicad_pcb(fixture());
    kr::KiCadEditSet edit;
    kr::TunedSpanMetadata span;
    span.pair_name = "USB";
    span.tuned_net = "SIG";
    span.tuned_leg = "P";
    span.locked_segment_uuids = {second};
    edit.upsert_properties = {kr::encode_tuned_spans_property({span})};
    refused(pcb.write_with_edits(edit), move_bend, "protected");
    edit.upsert_properties = {kr::encode_protected_nets_property({{"bus", "x", {"REF"}, {first}}})};
    refused(pcb.write_with_edits(edit), move_bend, "protected");
    kr::DiffPairIntent pair;
    pair.name = "USB";
    pair.net_p = "SIG";
    pair.net_n = "REF";
    edit.upsert_properties = {kr::encode_pair_intent_property(pair)};
    refused(pcb.write_with_edits(edit), move_bend, "protected");
    auto request = move_bend;
    request.protected_nets.insert("SIG");
    refused(fixture(), request, "protected");
}

TEST_CASE("Topology lock requires two explicit spans and a clearance gain", "[topology-lock]") {
    auto request = move_bend;
    request.second_uuid.clear();
    refused(fixture(), request, "selection");
    request.second_uuid = first;
    refused(fixture(), request, "selection");
    request.second_uuid = "missing";
    refused(fixture(), request, "selection");
    request = move_bend;
    request.target_um.y = 9000.0001;
    refused(fixture(), request, "resolution");
    request.target_um.y = 7900;
    refused(fixture(), request, "clearance");
    request.target_um.x = 22000;
    refused(fixture(), request, "corridor");
    refused(fixture("(group \"x\" (locked yes))"), move_bend, "unsupported");
    auto ambiguous = fixture();
    ambiguous.replace(ambiguous.find(second), second.size(), first);
    refused(ambiguous, move_bend, "selection");
    auto local = fixture();
    local.insert(local.find("(net 2 \"REF\") (uuid"), "(clearance 7) ");
    refused(local, move_bend, "clearance");
    refused("invalid board\r\n", move_bend, "invalid board");
}

TEST_CASE("Topology lock refuses ambiguous fields on selected and fixed objects", "[topology-lock]") {
    // KiCad sees a rigid lock in the first case and the second start in the
    // next case. Neither interpretation matches the first field alone.
    for (const auto& [where, extra] : std::vector<std::pair<std::string, std::string>>{
             {"(end 10 8)", "(locked no) locked "},
             {"(start 10 3)", "(start 10 10)"},
             {"(start 10 3)", " (locked no) locked"},
             {"(start 2 10)", "(start 10 10)"},
             {"(end 10 7)", "(end 10 10)"},
             {"(at 10 7)", "(at 10 10)"},
             {"(at 10 3)", "(at 10 10)"},
             {"(size 1 1)", "(size 12 12)"},
             {"(layers \"F.Cu\" \"B.Cu\")", "(layers \"B.Cu\" \"F.Cu\")"},
             {"(start -2 0)", "(start 10 10)"}}) {
        CAPTURE(where, extra);
        auto input = fixture();
        input.insert(input.find(where) + where.size(), extra);
        refused(input, move_bend, "ambiguous");
        REQUIRE_THROWS_AS(kr::span_topology(kr::read_kicad_pcb(input), first, second), std::invalid_argument);
    }
    auto unlocked = fixture();
    unlocked.insert(unlocked.find("(end 10 8)"), "(locked no) ");
    auto request = move_bend;
    request.clearance_um = 2490;
    REQUIRE(kr::move_with_topology_lock(unlocked, request).refusal.empty());
    request.clearance_um = 2490.001;
    refused(unlocked, request, "clearance");
}

TEST_CASE("Topology lock compares UUIDs without case and keeps net names distinct", "[topology-lock]") {
    const std::string lower = "abcde000-0000-4000-8000-000000000001";
    const std::string upper = "ABCDE000-0000-4000-8000-000000000001";
    auto input = fixture();
    input.replace(input.find(first), first.size(), lower);
    auto request = move_bend;
    request.first_uuid = upper;
    request.protected_nets.insert("sig");
    const auto control = kr::move_with_topology_lock(input, request);
    REQUIRE(control.refusal.empty());
    REQUIRE(control.board.find(lower) != std::string::npos);
    REQUIRE(kr::span_topology(kr::read_kicad_pcb(control.board), upper, second) == control.before);

    request.first_uuid = lower;
    const auto pcb = kr::read_kicad_pcb(input);
    for (const auto& id : {upper, lower}) {
        kr::KiCadEditSet edit;
        edit.upsert_properties = {kr::encode_protected_nets_property({{"bus", "x", {"REF"}, {id}}})};
        refused(pcb.write_with_edits(edit), request, "protected");
        kr::TunedSpanMetadata span;
        span.pair_name = "USB";
        span.tuned_leg = "P";
        span.tuned_net = "REF";
        span.locked_segment_uuids = {id};
        edit.upsert_properties = {kr::encode_tuned_spans_property({span})};
        refused(pcb.write_with_edits(edit), request, "protected");
    }

    auto collision = input;
    collision.replace(collision.find(second), second.size(), upper);
    request.second_uuid = upper;
    refused(collision, request, "selection");
    request.second_uuid = second;
    for (const auto& marker : {"(at 2 10)", "(start -2 0)", "(hide yes)"}) {
        auto other = input;
        const auto pos = other.find(marker);
        REQUIRE(pos != std::string::npos);
        other.insert(pos, "(uuid \"" + upper + "\") ");
        refused(other, request, "identity");
    }
    auto fixed = input;
    fixed.replace(fixed.find("00000000-0000-4000-8000-000000000003"), upper.size(), upper);
    refused(fixed, request, "identity");
    auto imported = pcb;
    imported.vias.at(0).uuid = upper;
    REQUIRE_THROWS_AS(kr::span_topology(imported, lower, second), std::invalid_argument);
}

TEST_CASE("Topology lock records passages in traversal order", "[topology-lock]") {
    const auto input = fixture(R"(
 (via (at 15 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2) (uuid "00000000-0000-4000-8000-000000000008"))
 (via (at 4 14) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2) (uuid "00000000-0000-4000-8000-000000000009")))");
    auto result = kr::move_with_topology_lock(input, move_bend);
    REQUIRE(result.refusal.empty());
    const auto& cuts = result.before.passages;
    REQUIRE(cuts.front().first.ends_with("009"));
    REQUIRE(cuts.back().first.ends_with("008"));
    REQUIRE(cuts.front().second == -cuts.back().second);
    auto pcb = kr::read_kicad_pcb(result.board);
    REQUIRE(kr::span_topology(pcb, first, second) == result.before);
    const auto reverse = kr::span_topology(pcb, second, first);
    REQUIRE(reverse.passages.front().first == cuts.back().first);
    REQUIRE(reverse.passages.front().second == -cuts.back().second);
    std::swap(pcb.vias[1].uuid, pcb.vias[2].uuid);
    REQUIRE(kr::span_topology(pcb, first, second) != result.before);
}

TEST_CASE("Topology lock follows the selected direction on a vertical path", "[topology-lock]") {
    auto input = fixture();
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {" 2 10)", " 10 2)"}, {" 18 10)", " 10 18)"}, {" 10 8)", " 8 10)"},
             {" 10 7)", " 7 10)"}, {" 10 3)", " 3 10)"}, {" 10 12)", " 12 10)"},
             {"(end 22 16)", "(end 22 22)"}}) {
        for (auto i = input.find(from); i != std::string::npos; i = input.find(from, i + to.size()))
            input.replace(i, from.size(), to);
    }
    auto request = move_bend;
    std::swap(request.first_uuid, request.second_uuid);
    request.target_um.x = 9750.001;
    const auto result = kr::move_with_topology_lock(input, request);
    REQUIRE(result.refusal.empty());
    REQUIRE(result.before == result.after);
    REQUIRE(result.before.anchors_nm.front().y == 18000000);
    REQUIRE(result.board.find("(end 9.750001 10)") != std::string::npos);
}

TEST_CASE("Topology lock increases clearance beside a fixed via", "[topology-lock]") {
    auto input = fixture();
    // KiCad writes the UUID in lower case after import.
    input.replace(input.find("00000000-0000-4000-8000-000000000003"), 8, "ABCDE123");
    auto result = kr::move_with_topology_lock(input, move_bend);
    INFO(result.refusal);
    REQUIRE(result.refusal.empty());
    REQUIRE(result.before == result.after);
    REQUIRE(result.before.layers[0] == "F.Cu");
    REQUIRE(result.before.layers[1] == "F.Cu");
    REQUIRE(result.before.via_spans.size() == 1);
    REQUIRE(result.before.via_spans.contains("abcde123-0000-4000-8000-000000000003"));
    REQUIRE(result.before.via_spans.begin()->second == std::vector<std::string>{"F.Cu", "B.Cu"});
    REQUIRE_FALSE(result.before.passages.empty());
    REQUIRE(result.before_um == Catch::Approx(500));
    REQUIRE(result.after_um == Catch::Approx(2500));
    auto expected = input;
    for (int i = 0; i < 2; ++i) expected.replace(expected.find("(end 10 8)"), 10, "(end 10 10)");
    REQUIRE(result.board == expected);
    if (const auto path = krtest::environment("KR_TOPOLOGY_EXPORT")) {
        std::ofstream out(std::filesystem::path(*path) / "selected.kicad_pcb", std::ios::binary);
        out << result.board;
        std::ofstream original(std::filesystem::path(*path) / "original.kicad_pcb", std::ios::binary);
        original << input;
        original.close();
        REQUIRE(original.good());
        out.close();
        REQUIRE(out.good());
    }
    if (const auto path = krtest::environment("KR_TOPOLOGY_IMPORT")) {
        const auto imported = kr::read_kicad_pcb_file(*path);
        REQUIRE(kr::span_topology(imported, first, second) == result.before);
        REQUIRE(imported.vias.at(0).locked);
        REQUIRE(imported.vias.at(0).position_um.x == 10000);
        REQUIRE(imported.vias.at(0).position_um.y == 7000);
        for (const auto& s : imported.segments)
            if (s.uuid == first || s.uuid == second)
                REQUIRE(kr::dist_point_segment(imported.vias.at(0).position_um, s.start_um, s.end_um) == 3000);
    }
}
