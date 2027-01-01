// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/kicad_pcb_stream.hpp"

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;
constexpr auto preview = UnknownBoardToken::Preview;

const std::string source = R"pcb((kicad_pcb (version 20270101)
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  # (locked_constraint "free")
  (gr_ellipse (center 2 1) (radius 3.00 4) (stroke (end round)))
  (zone (net "Z") (thieving (array 2 3) (spacing 0.15)))
  (footprint "J" (uuid owner) (at 1 2) (layer "F.Cu") (property "Reference" "J1")
    (fp_ellipse (center 0 1) (radius_x 1) (radius_y 2) (stroke (cap square)))
    (pin_to_pad (pin "A\"B") (pad "1"))
    (scale  2 0.50) (pad "1" smd rect (uuid P) (at 0 0) (net "S")))
  (segment (start 1 1) (end 2 2) (layer "F.Cu") (width 0.2) (net "L") (uuid track))
  (geometric_constraint (uuid c) (locked yes) (targets (object (uuid track))))
  (footprint "U" (uuid free) (at 1 2) (property "Reference" "U1")
    (model "U.step" (scale (xyz 9 9 9))))
))pcb";

KiCadEditSet route(std::string net, std::string uuid = "new") {
    KiCadEditSet edits;
    auto& track = edits.add_segments.emplace_back();
    track.start_um = {20000, 30000};
    track.end_um = {21000, 30000};
    track.width_um = 200;
    track.layer = "F.Cu";
    track.net_name = std::move(net);
    track.uuid = std::move(uuid);
    return edits;
}

std::string_view bytes(std::string_view text, const KiCadSExpr& n) {
    return text.substr(n.byte_start, n.byte_end - n.byte_start);
}

TEST_CASE("Preview records retain absolute locations through streaming and a copper edit", "[kicad11][item916]") {
    std::string text;
    for (char c : source) text += c == '\n' ? "\r\n" : std::string(1, c);
    const auto pcb = read_kicad_pcb(text, preview);
    REQUIRE(pcb.preview);
    const auto& audit = *pcb.preview;
    CHECK(audit.count(PreviewKind::Ellipse) == 2);
    CHECK(audit.count(PreviewKind::EndCap) == 2);
    CHECK(audit.count(PreviewKind::Thieving) == 1);
    CHECK(audit.count(PreviewKind::PinToPadMap) == 1);
    CHECK(audit.count(PreviewKind::FootprintScale) == 1);
    CHECK(audit.count(PreviewKind::Constraint) == 1);
    const auto& p = audit.primitives;
    REQUIRE(p.size() == 8);
    CHECK(p[1].cap == "round");
    REQUIRE(p[2].fields.find("array"));
    CHECK(p[2].fields.find("array")->number_at(2) == 3);
    CHECK(p[4].cap == "square");
    REQUIRE(p[5].pin_map.size() == 1);
    CHECK(p[5].pin_map.front().first == "A\"B");
    CHECK(p[5].pin_map.front().second == "1");
    CHECK(p[6].scale == std::vector<double>{2, 0.5});
    CHECK(p[7].diagnostic.code == PreviewSupport::LockedConstraint);
    std::size_t seen = 0;
    visit_kicad_pcb(text, [&](const auto& r) {
        for (const auto& entry : r.preview.primitives) {
            const auto& expected = p.at(seen++);
            CHECK(entry.kind == expected.kind);
            CHECK(entry.top_level_index == r.top_level_index);
            CHECK(entry.top_level_index == expected.top_level_index);
            CHECK(entry.fields.line == expected.fields.line);
            CHECK(entry.diagnostic.offset == expected.fields.byte_start);
            CHECK(entry.diagnostic.message == expected.diagnostic.message);
            CHECK(bytes(text, entry.fields) == bytes(text, expected.fields));
        }
    }, preview);
    CHECK(seen == p.size());
    CHECK(pcb.write_with_edits({}) == text);
    CHECK(read_kicad_pcb(pcb.serialize(), preview).serialize() == text);
    const auto edited = pcb.write_with_edits(route("other"));
    const auto after = read_kicad_pcb(edited, preview);
    REQUIRE(after.segments.size() == 2);
    REQUIRE(after.preview->primitives.size() == p.size());
    for (std::size_t i = 0; i < p.size(); ++i)
        CHECK(bytes(edited, after.preview->primitives[i].fields) == bytes(text, p[i].fields));
    KiCadEditSet undo;
    undo.remove_top_level_indices.push_back(after.segments.back().top_level_index);
    CHECK(after.write_with_edits(undo) == text);
}

TEST_CASE("Preview edits cannot replace an owner or bypass a lock through copper", "[kicad11][item916]") {
    const auto pcb = read_kicad_pcb(source, preview);
    for (const auto& edit : {route("S"), route("L"), route("other", "P"), route("other", "track")})
        CHECK_THROWS_WITH(pcb.write_with_edits(edit), ContainsSubstring("edit refused"));
    for (const auto& p : pcb.preview->primitives) {
        KiCadEditSet remove;
        remove.remove_top_level_indices.push_back(p.top_level_index);
        CHECK_THROWS_WITH(pcb.write_with_edits(remove), ContainsSubstring("edit refused"));
    }
    KiCadEditSet edit;
    edit.replace_top_level_raw.emplace_back(pcb.segments.front().top_level_index, "(gr_line)");
    CHECK_THROWS_WITH(pcb.write_with_edits(edit), ContainsSubstring("edit refused"));
    const auto move = [&](std::size_t index) {
        auto original = std::string(bytes(source, pcb.root.items.at(index)));
        original.replace(original.find("(at 1 2)"), 8, "(at 3 4)");
        edit.replace_top_level_raw.front() = {index, original};
        return pcb.write_with_edits(edit);
    };
    CHECK_THROWS_WITH(move(pcb.footprints.front().top_level_index), ContainsSubstring("edit refused"));
    CHECK(move(pcb.footprints.back().top_level_index).find("(at 3 4)") != std::string::npos);
    edit = {};
    edit.set_pad_zone_connect.push_back({"J1", "1", 2, std::nullopt});
    CHECK_THROWS_WITH(pcb.write_with_edits(edit), ContainsSubstring("edit refused"));
    edit = {};
    edit.append_raw_elements.emplace_back("(via (at 1 3) (net \"L\"))");
    CHECK_THROWS_WITH(pcb.write_with_edits(edit), ContainsSubstring("edit refused"));
    CHECK(pcb.serialize() == source);
}

TEST_CASE("Preview aliases and unbound locks are explicit", "[kicad11][item916]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20261031)
        (thieving_array (spacing 1)) (copper_thieving (array 1 2))
        (pin_to_pad "A" "2") (gr_line (stroke (end (shape butt))))
        (locked_geometric_constraint (uuid only))))", preview);
    REQUIRE(pcb.preview->count(PreviewKind::Thieving) == 2);
    CHECK(pcb.preview->primitives.at(3).cap == "butt");
    REQUIRE(pcb.preview->check_mutation("other"));
    REQUIRE(pcb.preview->check_mutation("other")->code == PreviewSupport::LockedConstraint);
    CHECK_THROWS_WITH(pcb.write_with_edits(route("other")), ContainsSubstring("edit refused"));
    const auto numeric = read_kicad_pcb(R"((kicad_pcb (net 1 "A") (net 2 "B")
        (footprint X (uuid f) (scale (xyz 1 1 2)) (pad "1" smd rect (net 1 "A")))
        (segment (uuid s) (net 1)) (rule_locked (target s))))", preview);
    CHECK_THROWS_WITH(numeric.write_with_edits(route("A")), ContainsSubstring("edit refused"));
    CHECK_NOTHROW(numeric.write_with_edits(route("B")));
    CHECK_THROWS_AS(read_kicad_pcb(source), ParseError);
    CHECK_THROWS_AS(read_kicad_pcb("(kicad_pcb (version 20999999))", preview), ParseError);
    CHECK_THROWS_AS(read_kicad_pcb("(kicad_pcb (future))", preview), ParseError);
    CHECK_THROWS_AS(visit_kicad_pcb("(kicad_pcb (future))", {}, preview), ParseError);
}

TEST_CASE("Malformed preview metadata remains readable and blocks all edits", "[kicad11][item916]") {
    for (const std::string field : {"(gr_ellipse (center 0 1) (radius -1 2))", "(gr_line (stroke (cap)))",
              "(zone (thieving (array 1 bad)))", "(thieving (array 2 1.5))",
              "(thieving bad)", "(constraint (locked yes) (target \"\"))", "(rule_locked maybe)",
              "(pin_to_pad_map (entry A))", "(pin_to_pad (pin A))",
              "(footprint F (uuid f) (scale 0))", "(footprint F (scale (xyz 1 1 1) extra))",
              "(footprint F (scale 1) (scale 2))", "(constraint (locked maybe))", "(locked_constraint)"}) {
        CAPTURE(field);
        const auto text = "(kicad_pcb\n " + field + ")";
        const auto pcb = read_kicad_pcb(text, preview);
        REQUIRE(pcb.preview->check_mutation("other"));
        CHECK(pcb.preview->primitives.front().fields.line == 2);
        CHECK_THROWS_WITH(pcb.write_with_edits(route("other")), ContainsSubstring("Edit refused"));
        CHECK(pcb.serialize() == text);
    }
}

TEST_CASE("A lock without a usable target blocks an unrelated route", "[kicad11][item916]") {
    for (const auto* lock : {"(constraint (locked yes) (uuid only))",
                             "(locked_constraint (target missing))", "(constraint locked)"}) {
        const auto text = std::string("(kicad_pcb ") + lock + ")";
        CHECK_THROWS_WITH(read_kicad_pcb(text, preview).write_with_edits(route("other")),
                          ContainsSubstring("edit refused"));
    }
    const auto board = read_kicad_pcb(R"((kicad_pcb (version 20260206)
        (segment (uuid s) (net "L") (rule_locked yes))
        (gr_line (stroke (end (cap round))))))");
    REQUIRE(board.preview);
    CHECK(board.preview->primitives.at(1).cap == "round");
    CHECK_THROWS_WITH(board.write_with_edits(route("L")), ContainsSubstring("edit refused"));
    CHECK_NOTHROW(board.write_with_edits(route("free")));
    const auto unlocked = read_kicad_pcb("(kicad_pcb (constraint (locked false)))", preview);
    CHECK_FALSE(unlocked.preview->check_mutation());
}
}  // namespace
