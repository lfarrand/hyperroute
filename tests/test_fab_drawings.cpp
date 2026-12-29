// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fab_drawings.hpp"

#include "kr/board_input.hpp"
#include "kr/gerber_reader.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>

namespace {
using kr::make_fab_drawings;

std::string fixture(const std::string& name) {
    std::ifstream input(std::string(KR_SOURCE_DIR) + "/tests/fixtures/fab_drawings/" + name, std::ios::binary);
    REQUIRE(input.good());
    return {std::istreambuf_iterator<char>(input), {}};
}

std::string replace(std::string text, const std::string& before, const std::string& after) {
    const auto at = text.find(before);
    REQUIRE(at != std::string::npos);
    text.replace(at, before.size(), after);
    return text;
}

std::string remove_node(std::string board, const std::string& start) {
    const auto root = kr::parse_kicad_sexpr(board);
    for (const auto& child : root.items) {
        if (board.compare(child.byte_start, start.size(), start) != 0) continue;
        board.erase(child.byte_start, child.byte_end - child.byte_start);
        return board;
    }
    throw std::runtime_error("Fixture node missing");
}

bool has(const std::string& s, const std::string& text) { return s.find(text) != std::string::npos; }

void clear(const kr::FabDrawings& r) {
    for (const auto& issue : r.issues) WARN(issue);
    REQUIRE(r.releasable());
}

void blocked(const kr::FabDrawings& r, const std::string& reason) {
    REQUIRE_FALSE(r.releasable());
    CHECK(std::any_of(r.issues.begin(), r.issues.end(), [&](const auto& e) { return has(e, reason); }));
    for (const auto& [name, sheet] : r.svg) CHECK(has(sheet, "BLOCKED - DO NOT RELEASE"));
}

std::string config() { return fixture("kr_drawing.json"); }
std::string board() { return fixture("four.kicad_pcb"); }

std::set<std::string> changes(const kr::FabDrawings& r) {
    std::set<std::string> ids;
    for (const auto& key : r.changed) {
        const auto suffix = key.substr(key.find('/') + 1);
        if (suffix != "input" && suffix != "title") ids.insert(key);
    }
    return ids;
}

void check_drills(const std::string& name, const kr::FabDrawings& r, int layers) {
    // KiCad 10.0.9 exports. One G85 slot counts as one hit.
    std::size_t total = 0;
    for (const auto* suffix : {"-PTH.drl", "-NPTH.drl", "-front-in1.drl"}) {
        const auto file = name + suffix;
        kr::InputBudget budget;
        const auto drill = kr::parse_excellon_drill(fixture(file), file, budget, layers);
        REQUIRE_FALSE(drill.holes.empty());
        const auto& table = r.svg.at("drills");
        total += drill.holes.size();
        for (const auto& h : drill.holes) {
            if (h.is_slot) {
                CHECK(h.diameter_um == 800);
                CHECK(std::abs(kr::norm(h.end_um - h.start_um) - 800) < 0.001);
            } else {
                CHECK(h.diameter_um == (drill.plating == kr::GerberDrillPlating::NonPlated ? 800 : 300));
            }
        }
        if (drill.plating == kr::GerberDrillPlating::NonPlated) {
            REQUIRE(drill.holes.size() == 1);
            CHECK(has(table, "NPTH  F.Cu-B.Cu  round 0.8 mm  tolerance +/-0.025  count 1"));
        } else if (drill.span_to == 1) {
            REQUIRE(drill.holes.size() == 1);
            CHECK(has(table, "PTH  F.Cu-In1.Cu  round 0.3 mm  tolerance +/-0.05  count 1"));
        } else {
            CHECK(std::count_if(drill.holes.begin(), drill.holes.end(), [](const auto& h) { return h.is_slot; }) == 1);
            CHECK(has(table, "PTH  F.Cu-B.Cu  slot 0.8 x 1.6 mm  tolerance +/-0.05  count 1"));
            CHECK(has(table, "PTH  F.Cu-B.Cu  round 0.3 mm  tolerance +/-0.05  count " +
                      std::to_string(drill.holes.size() - 1)));
        }
    }
    CHECK(has(r.svg.at("drills"), "Total holes including slots  " + std::to_string(total)));
}
}  // namespace

TEST_CASE("Fab drawings match Excellon and stackup on two variants and layer counts", "[fab_drawings][golden]") {
    for (const std::string name : {"four", "six"}) {
        const auto source = fixture(name + ".kicad_pcb");
        const auto pcb = kr::read_kicad_pcb(source);
        const int layers = name == "four" ? 4 : 6;
        double thickness = 0;
        for (const auto& c : pcb.stackup.copper_layers) thickness += c.thickness_um.value();
        for (const auto& d : pcb.stackup.dielectrics) thickness += d.thickness_um.value();
        for (const auto& m : pcb.stackup.solder_masks) thickness += m.thickness_um.value();
        REQUIRE(thickness == 1600);
        for (const std::string variant : {"Full", "Lite"}) {
            CAPTURE(name, variant);
            const auto t = replace(config(), "Full", variant);
            const auto r = make_fab_drawings(source, t);
            clear(r);
            REQUIRE(r.svg.size() == 9);
            if (layers == 4 && variant == "Full") {
                CHECK(kr::input_sha256(r.pdf) == "0a8ccfe2bd4579ec3753b75e1ddd4e5d2311ee1b4892c2bf5ee9b605dbb50603");
                CHECK(kr::input_sha256(r.svg.at("drills")) ==
                      "49cb855b70525d0a66b80ace4e0dde5c270c77d1b972ae80dd345b83338b1baf");
                CHECK(kr::input_sha256(r.svg.at("top")) ==
                      "b3bb0f214eb710f035e813aafb8e35fccc52bc60d55ac0b90ff3e3b103d1a22c");
            }
            CHECK(r.pdf.starts_with("%PDF-1.4"));
            CHECK(r.pdf.ends_with("%%EOF\n"));
            CHECK(has(r.pdf, "/Count 9 "));
            CHECK(has(r.pdf, " l S\n"));
            CHECK(has(r.record, kr::input_sha256(source)));
            CHECK(has(r.record, kr::input_sha256(t)));
            CHECK(has(r.record, "ee000000-0000-4000-8000-000000000001"));
            for (const auto& [key, sheet] : r.svg) {
                CAPTURE(key);
                CHECK(sheet.starts_with("<svg "));
                CHECK(sheet.ends_with("</svg>\n"));
                CHECK(has(sheet, "REV B    VARIANT " + variant));
                CHECK(has(sheet, "Input SHA-256"));
                CHECK_FALSE(has(sheet, "href="));
            }
            check_drills(name, r, layers);
            CHECK(has(r.svg.at("drill"), "Tool     /     Plating, span and size"));
            CHECK(has(r.svg.at("drill"), "mark/via:"));
            CHECK(has(r.svg.at("drill"), "mark/pad:"));
            CHECK(has(r.svg.at("stackup"), "Ply sum including stated masks  1.6 mm"));
            CHECK(has(r.svg.at("stackup"), "ply/dielectric%201/1"));
            CHECK(has(r.svg.at("stackup"), "In4.Cu") == (layers == 6));
            CHECK(has(r.svg.at("outline"), layers == 4 ? "width 50 mm" : "width 60 mm"));
            CHECK(has(r.svg.at("outline"), layers == 4 ? "height 30 mm" : "height 40 mm"));
            CHECK(has(r.svg.at("impedance"), layers == 4 ? "width 0.36 mm" : "width 0.28 mm"));
            CHECK(has(r.svg.at("impedance"), "hammerstad_jensen"));
            CHECK(has(r.svg.at("notes"), "1.  Remove burrs"));
            CHECK(has(r.svg.at("top"), "J1  FIT"));
            CHECK(has(r.svg.at("top"), "mark/FIT/"));
            CHECK_FALSE(has(r.svg.at("top"), "D1  "));
            CHECK(has(r.svg.at("bottom"), "/K/"));
            CHECK(has(r.svg.at("bottom"), "/A/"));
            for (const auto* key : {"bottom", "bom"})
                CHECK(has(r.svg.at(key), variant == "Lite" ? "D1  DNP" : "D1  FIT"));
            CHECK(has(r.svg.at("bottom"), "#ac2519") == (variant == "Lite"));
            const auto repeat = make_fab_drawings(source, t);
            CHECK((repeat.svg == r.svg));
            CHECK((repeat.pdf == r.pdf));
            CHECK((repeat.record == r.record));
        }
    }
}

TEST_CASE("Reordering drills and pads preserves all sheet bytes", "[fab_drawings][golden]") {
    const auto source = board();
    const auto original = make_fab_drawings(source, config());
    clear(original);
    auto swapped = source;
    for (const auto* key : {"(via ", "(pad \"1\""}) {
        const auto a = swapped.find(key);
        REQUIRE(a != std::string::npos);
        const auto b = swapped.find('\n', a);
        const auto c = swapped.find('(', b);
        auto d = swapped.find('\n', c);
        if (key == std::string_view("(pad \"1\"")) --d;  // Keep the footprint close.
        swapped.replace(a, d - a, swapped.substr(c, d - c) + swapped.substr(b, c - b) + swapped.substr(a, b - a));
    }
    REQUIRE(swapped != source);
    const auto reordered = make_fab_drawings(swapped, config(), original.record);
    clear(reordered);
    CHECK((reordered.pdf == original.pdf));
    CHECK((reordered.svg == original.svg));
    CHECK(reordered.changed.empty());
    CHECK(has(reordered.record, kr::input_sha256(swapped)));
}

TEST_CASE("Revision comparison updates affected dimensions tables and leaders", "[fab_drawings]") {
    const auto source = board();
    const auto t = config();
    const auto base = make_fab_drawings(source, t);
    clear(base);
    SECTION("Move one hole along x by one mm") {
        auto updated = replace(source, "(at 25 25)", "(at 26 25)");
        updated = replace(updated, "(rev \"B\")", "(rev \"C\")");
        const auto r = make_fab_drawings(updated, t, base.record);
        clear(r);
        CHECK(has(base.svg.at("outline"), "Pitch  x  15 mm"));
        CHECK(has(r.svg.at("outline"), "Pitch  x  16 mm"));
        CHECK(has(r.svg.at("outline"), "Offset  y  18 mm"));
        CHECK(has(r.svg.at("outline"), "REV C"));
        CHECK(has(r.svg.at("outline"), "Test point"));
        const auto ids = changes(r);
        CHECK(ids.contains("outline/dimension/Pitch"));
        CHECK(ids.contains("outline/note/datum"));
        for (const auto& id : ids)
            CHECK((id.starts_with("drill/") || id.starts_with("outline/") || id == "notes/revision"));
    }
    SECTION("Add a drill and move and renumber a part") {
        auto updated = replace(source, "(at 48 30)", "(at 49 31)");
        updated = replace(updated, "\"D1\"", "\"D9\"");
        updated = replace(updated, "(segment ", "(via (at 42 40) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") "
                          "(uuid \"new-hole\")) (segment ");
        const auto r = make_fab_drawings(updated, t, base.record);
        clear(r);
        CHECK(has(r.svg.at("drills"), "round 0.3 mm  tolerance +/-0.05  count 2"));
        CHECK(has(r.svg.at("bottom"), "D9  FIT"));
        CHECK(has(r.svg.at("bottom"), "Inspect after reflow"));
        CHECK(changes(r).contains("bottom/note/inspect"));
        CHECK_FALSE(changes(r).contains("outline/dimension/Pitch"));
    }
    SECTION("Change the stackup and trace width") {
        auto updated = replace(source, "(thickness 1.075)", "(thickness 1.175)");
        updated = replace(updated, "(thickness 1.6)", "(thickness 1.7)");
        updated = replace(updated, "(width 0.36)", "(width 0.34)");
        const auto r = make_fab_drawings(updated, t, base.record);
        clear(r);
        CHECK(has(r.svg.at("stackup"), "masks  1.7 mm"));
        CHECK(has(r.svg.at("impedance"), "width 0.34 mm"));
        CHECK_FALSE(has(r.svg.at("impedance"), "width 0.36 mm"));
    }
    SECTION("Select an omitted assembly") {
        const auto r = make_fab_drawings(source, replace(t, "Full", "Lite"), base.record);
        clear(r);
        CHECK(has(r.svg.at("bottom"), "D1  DNP"));
        for (const auto& id : changes(r)) CHECK((id.starts_with("bottom/") || id.starts_with("bom/")));
    }
}

TEST_CASE("Missing and rebound datums never release an obsolete value", "[fab_drawings]") {
    const auto source = board();
    const auto t = config();
    const auto base = make_fab_drawings(source, t);
    clear(base);
    const auto deleted = make_fab_drawings(remove_node(source, "(footprint \"Demo:D\""), t, base.record);
    blocked(deleted, "Orphaned callout note/inspect");
    blocked(deleted, "Orphaned callout part:");
    CHECK_FALSE(has(deleted.svg.at("bottom"), "D1  FIT"));
    CHECK_THROWS(make_fab_drawings(source, t, deleted.record));
    const auto hole = make_fab_drawings(remove_node(source, "(via ("), t, base.record);
    blocked(hole, "Orphaned dimension");
    CHECK_FALSE(has(hole.svg.at("outline"), "Pitch  x"));
    const auto other = replace(source, "aa000000-0000-4000-8000-000000000001", "different-hole");
    blocked(make_fab_drawings(other, t, base.record), "Orphaned callout note/datum");
    const auto rebind = replace(t, "aa000000-0000-4000-8000-000000000001", "aa000000-0000-4000-8000-000000000002");
    blocked(make_fab_drawings(source, rebind, base.record), "Stale binding dimension/Pitch");
}

TEST_CASE("Incomplete geometry and unsafe text block every sheet", "[fab_drawings]") {
    const auto source = board();
    const auto t = config();
    const auto missing = make_fab_drawings(remove_node(source, "(setup"), t);
    blocked(missing, "Stackup thickness unknown");
    blocked(missing, "Impedance unknown");
    CHECK(has(missing.svg.at("stackup"), "masks  unknown"));
    const auto outline = make_fab_drawings(remove_node(source, "(gr_rect"), t);
    blocked(outline, "Board outline unknown");
    CHECK_FALSE(has(outline.svg.at("outline"), "width 50"));
    blocked(make_fab_drawings(replace(source, "1.075", "1.076"), t), "differs from board thickness");
    blocked(make_fab_drawings(remove_node(source, "(title_block"), t), "Board revision unknown");
    blocked(make_fab_drawings(replace(source, "\"B.Fab\"))\n    (pad", "\"B.SilkS\"))\n    (pad"), t), "Body outline unknown");
    blocked(make_fab_drawings(source, replace(t, "Inspect after reflow", std::string(120, 'W'))), "outside sheet");
    blocked(make_fab_drawings(source, replace(t, "Inspect after reflow", "Check \\u03a9")), "glyph data unavailable");
    const auto escaped = make_fab_drawings(source, replace(t, "Interface board", "A < B & C"));
    clear(escaped);
    CHECK(has(escaped.svg.at("top"), "A &lt; B &amp; C"));
    CHECK_THROWS(make_fab_drawings(source, "{}"));
    CHECK_THROWS(make_fab_drawings(source, "{"));
    CHECK_THROWS(make_fab_drawings(source, replace(t, "schema_version\": 1", "schema_version\": 2")));
    CHECK_THROWS(make_fab_drawings(source, replace(t, "Full", "Other")));
    CHECK_THROWS(make_fab_drawings(source, replace(t, "297", "50")));
    CHECK_THROWS(make_fab_drawings(source, replace(t, "bottom", "top")));
    CHECK_THROWS(make_fab_drawings(source, replace(t, "Pitch", "Offset")));
    CHECK_THROWS(make_fab_drawings(source, replace(t, "left", "top")));
    CHECK_THROWS(make_fab_drawings(replace(source, "aa000000-0000-4000-8000-000000000002",
                                            "aa000000-0000-4000-8000-000000000001"), t));
}

TEST_CASE("Board arcs use true extrema and saved edge points", "[fab_drawings]") {
    auto source = replace(board(), "(gr_rect (start 10 20) (end 60 50)", "(gr_circle (center 35 35) (end 50 55)");
    auto t = replace(config(), "\"left\"", "\"edge:dd000000-0000-4000-8000-000000000001:center\"");
    auto r = make_fab_drawings(source, t);
    clear(r);
    CHECK(has(r.svg.at("outline"), "width 50 mm"));
    CHECK(has(r.svg.at("outline"), "height 50 mm"));
    CHECK(has(r.svg.at("outline"), "Pitch  x  10 mm"));
    blocked(make_fab_drawings(replace(source, "dd000000-", "df000000-"), t, r.record), "Orphaned dimension");
}

TEST_CASE("Fabrication review rejects missing data or silent drill loss", "[fab_drawings]") {
    const auto source = board();
    const auto t = config();
    const auto first = make_fab_drawings(source, t);
    const auto missing = replace(source, "(layer \"dielectric 2\"", "(layer \"gap\"");
    blocked(make_fab_drawings(replace(missing, "(type \"core\")", "(type \"other\")"), t), "Stackup thickness unknown");
    blocked(make_fab_drawings(remove_node(source, "(via blind"), t, first.record), "Orphaned table source");
    blocked(make_fab_drawings(remove_node(source, "(segment"), t, first.record), "Missing controlled track");
    for (const auto* drill : {"(drill 0.3) (tertiary_drill (size 0.5))", "(drill 0.3 0.6)", "(drill oval 0.3)",
                              "(drill 0.3) (drill 0.5)"})
        CHECK_THROWS(make_fab_drawings(replace(source, "(drill 0.3)", drill), t));
    CHECK_THROWS(make_fab_drawings(replace(source, "\"F.Cu\" \"In1.Cu\"", "\"F.Cu\" \"In9.Cu\""), t));
    CHECK_THROWS(make_fab_drawings(replace(source, "(attr smd)", "(attr smd) (property \"DNP\" \"yes\")"), t));
    const auto overlap = replace(t, "Interface board", std::string(130, 'W'));
    blocked(make_fab_drawings(source, overlap), "collision");
    std::string many;
    for (int i = 0; i < 25; ++i) many += "\"Inspect\", ";
    auto extra = make_fab_drawings(source, replace(t, "\"Remove burrs", many + "\"Remove burrs"));
    clear(extra);
    CHECK(has(extra.svg.at("notes-2"), "26.  Remove burrs"));
    CHECK(has(extra.pdf, "/Count 10 "));
}

TEST_CASE("Drill plating and variant overrides stay tied to the saved parts", "[fab_drawings]") {
    const auto t = config();
    const auto source = board();
    const auto first = make_fab_drawings(source, t);
    const auto plated = make_fab_drawings(replace(source, "np_thru_hole", "thru_hole"), t, first.record);
    clear(plated);
    CHECK_FALSE(has(plated.svg.at("drills"), "NPTH"));
    CHECK(has(plated.svg.at("drills"), "PTH  F.Cu-B.Cu  round 0.8 mm"));
    auto fitted = replace(source, "(attr smd)", "(attr smd dnp)");
    fitted = replace(fitted, "(variant (name \"Lite\") (dnp yes))", "(variant (name \"Full\") (dnp no))");
    const auto selected = make_fab_drawings(fitted, t);
    clear(selected);
    CHECK(has(selected.svg.at("bottom"), "D1  FIT"));
    const auto base = make_fab_drawings(fitted, replace(t, "Full", ""));
    clear(base);
    CHECK(has(base.svg.at("bottom"), "D1  DNP"));
    const auto bare = make_fab_drawings(source, replace(t, "{\"CLK\": 50}", "{}"));
    clear(bare);
    CHECK(has(bare.svg.at("impedance"), "No controlled nets"));
}
