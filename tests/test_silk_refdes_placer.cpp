// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/silk_refdes_placer.hpp"
#include "kr/zone_refill_preview.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;

KiCadPcb board(const std::string& body, std::string end = "30 20", std::string setup = {}) {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "test")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (5 "F.SilkS" user "F.Silkscreen")
 (7 "B.SilkS" user "B.Silkscreen") (9 "F.Mask" user) (11 "B.Mask" user)
 (25 "Edge.Cuts" user) (29 "B.CrtYd" user) (31 "F.CrtYd" user)
 (33 "B.Fab" user) (35 "F.Fab" user))
 )" + setup + " (gr_rect (start 0 0) (end " + end + R"() (stroke (width 0.05) (type default))
 (fill no) (layer "Edge.Cuts"))
 )" + body + ")");
}

std::string part(const std::string& ref, const std::string& pos, const std::string& at = "0 0 0",
                 const std::string& extra = {}, const std::string& side = "F", const std::string& flags = {}) {
    return "(footprint \"R_0402\" (layer \"" + side + ".Cu\") (at " + pos +
           ") (property \"Reference\" \"" + ref + "\" (at " + at + ") (layer \"" + side + ".SilkS\") " + flags +
           " (effects (font (size 1 1) (thickness 0.15))" + (side == "B" ? " (justify mirror)" : "") +
           ")) (fp_rect (start -0.85 -0.5) (end 0.85 0.5) (stroke (width 0.05) (type default))"
           " (fill no) (layer \"" + side + ".CrtYd\")) " + extra + ")\n";
}

std::string pads() {
    return R"((pad "1" smd rect (at -0.5 0) (size 0.5 0.55) (layers "F.Cu" "F.Mask"))
              (pad "2" smd roundrect (at 0.5 0) (size 0.5 0.55) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.2)))";
}

KiCadPcb dense() {
    std::ostringstream os;
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 6; ++x)
            os << part("R" + std::to_string(10 + y * 6 + x),
                       std::to_string(3 + 1.9 * x) + " " + std::to_string(6 + 1.25 * y), "0 0 0", pads());
    os << R"((footprint "QFN16" (layer "F.Cu") (at 20 9)
        (property "Reference" "U1" (at 0 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
        (fp_rect (start -2.5 -2.5) (end 2.5 2.5) (stroke (width 0.05) (type default)) (fill no) (layer "F.CrtYd"))
        (pad "17" smd rect (at 0 0) (size 2.5 2.5) (layers "F.Cu" "F.Mask")))";
    for (int i = 0; i < 4; ++i) {
        for (int sign : {-1, 1}) {
            os << "(pad \"" << 1 + i + (sign == 1 ? 4 : 0) << "\" smd rect (at " << sign * 2 << ' '
               << i * 0.6 - 0.9 << ") (size 0.7 0.3) (layers \"F.Cu\" \"F.Mask\"))"
               << "(pad \"" << 9 + i + (sign == 1 ? 4 : 0) << "\" smd rect (at " << i * 0.6 - 0.9
               << ' ' << sign * 2 << ") (size 0.3 0.7) (layers \"F.Cu\" \"F.Mask\"))";
        }
    }
    os << ')' << part("Z1", "25 5.7", "-5 0 0", pads());
    return board(os.str());
}

const SilkRefdesPlacement& find(const std::vector<SilkRefdesPlacement>& rows, const std::string& ref) {
    auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r.ref == ref; });
    REQUIRE(it != rows.end());
    return *it;
}

Shape box(Box b) { return Shape::rect(b.x0, b.y0, b.x1, b.y1); }

TEST_CASE("Reserve a late manual reference before any automatic candidate", "[silk_refdes]") {
    auto first = part("A1", "10 10", "0 0 180", pads());
    auto last = part("Z1", "20 10", "-10 -1.3 0", pads());
    auto pcb = board(first + last + part("B1", "10 10", "0 0", "", "B"));
    SilkRefdesOptions o;
    o.manual_overrides.insert("Z1");
    auto rows = SilkRefdesPlacer::apply(pcb, o);
    REQUIRE(rows.size() == 3);
    CHECK(rows.front().ref == "Z1");
    CHECK(rows.front().manual_override);
    CHECK(rows.front().manual_violations.empty());
    CHECK(pcb.raw_text.find(last) != std::string::npos);
    CHECK(find(rows, "A1").anchor_um.y > 10000);
    CHECK(find(rows, "A1").angle_deg == 0);
    CHECK(find(rows, "B1").anchor_um.y < 10000);
    CHECK(pcb.raw_text.find("(justify mirror)") != std::string::npos);
    auto reversed = board(last + first);
    CHECK(find(SilkRefdesPlacer::apply(reversed, o), "A1").anchor_um.y == find(rows, "A1").anchor_um.y);
    const auto saved = pcb.raw_text;
    CHECK(SilkRefdesPlacer::apply(pcb, o).size() == 3);
    CHECK(pcb.raw_text == saved);
}

TEST_CASE("Invalid locked overrides are reported and still reserved", "[silk_refdes]") {
    const auto locked = part("Z1", "10 10", "0 0 90", pads(), "F", "(locked yes)");
    auto pcb = board(locked + R"((footprint "test" (locked yes) (layer "F.Cu") (at 10 10)
        (fp_text reference "Y1" (at 0 0) (layer "F.SilkS")
            (effects (font (size 0.5 0.2) (thickness 0.1)) (justify left top)))
        (pad "" np_thru_hole circle (at 0 0) (size 1 1) (drill 1) (layers "*.Cu" "*.Mask"))))" +
        part("H1", "15 10", "0 0", "", "F", "(hide yes)"));
    auto before = pcb.raw_text;
    auto rows = SilkRefdesPlacer::apply(pcb);
    REQUIRE(rows.size() == 2);
    CHECK(pcb.raw_text == before);
    for (const auto& row : rows) {
        CHECK(row.manual_override);
        auto has = [&](const auto& reason) {
            return std::count(row.manual_violations.begin(), row.manual_violations.end(), reason) == 1;
        };
        CHECK(has("mask opening"));
        CHECK(has("hole"));
        if (row.ref == "Y1") {
            CHECK(has("stroke"));
            CHECK(has("height"));
            CHECK(has("glyph spacing"));
        } else {
            CHECK(has("reference overlap"));
        }
    }
}

TEST_CASE("A clipped pin blocks a nearby label even where the underlying mask is clear", "[silk_refdes]") {
    const auto pin = part("Z 1", "20 10", "-8.9 -1.3 0",
        R"((pad "1" smd roundrect (at -8.3 -1.3) (size 0.25 0.25) (layers "F.Cu" "F.Mask")
            (roundrect_rratio 0.25) (solder_mask_margin 0.05)))");
    auto pcb = board(part("A1", "10 10") + pin);
    auto control = pcb;
    CHECK(find(SilkRefdesPlacer::apply(control), "A1").anchor_um.y < 10000);
    SilkRefdesOptions o;
    o.manual_overrides.insert("Z 1");
    const auto rows = SilkRefdesPlacer::apply(pcb, o);
    REQUIRE(rows.front().manual_violations == std::vector<std::string>{"mask opening"});
    CHECK(find(rows, "A1").anchor_um.y > 10000);
    CHECK(pcb.serialize().find(pin) != std::string::npos);
}

TEST_CASE("The dense assembly keeps only clear silk labels and demotes the interior", "[silk_refdes]") {
    auto pcb = dense();
    SilkRefdesOptions o;
    o.manual_overrides.insert("Z1");
    auto rows = SilkRefdesPlacer::apply(pcb, o);
    REQUIRE(rows.size() == 32);
    REQUIRE(rows.front().manual_violations.empty());
    CHECK(find(rows, "U1").anchor_um.y > 9000);
    CHECK(find(rows, "R24").layer == "F.Fab");
    CHECK(find(rows, "R24").anchor_um.x == Approx(6800));
    CHECK(find(rows, "R24").anchor_um.y == Approx(8500));
    std::vector<Shape> silk;
    for (const auto& row : rows) {
        CAPTURE(row.ref);
        CHECK(row.height_mm >= o.min_height_mm);
        CHECK(row.stroke_mm >= o.min_stroke_mm);
        CHECK((row.angle_deg == 0 || row.angle_deg == 90));
        const auto& fp = *pcb.find_footprint(row.ref);
        const auto* field = pcb.root.items.at(fp.top_level_index).find("property");
        REQUIRE(field);
        CHECK(field->find("layer")->atom_at(1) == row.layer);
        if (row.layer == "F.Fab") {
            CHECK_FALSE(row.demoted_to_fab_reason.empty());
            continue;
        }
        CHECK(row.demoted_to_fab_reason.empty());
        const auto ink = box(row.bounds_um);
        for (const auto& other : silk) REQUIRE(dist_shape_shape(other, ink) >= 150);
        for (const auto& owner : pcb.footprints)
            for (const auto& pad : owner.pads) REQUIRE(dist_shape_shape(pad.copper_shape_world(), ink) >= 150);
        silk.push_back(ink);
    }
    CHECK(silk.size() > 5);
    CHECK(silk.size() < rows.size());
    const auto saved = pcb.serialize();
    auto second = dense();
    CHECK(SilkRefdesPlacer::apply(second, o).size() == rows.size());
    CHECK(second.serialize() == saved);
}

TEST_CASE("Compact lettering widens the printed advance and retains a positive ink gap", "[silk_refdes]") {
    // Only the 0.8 mm row fits between the north courtyard edge and pullback.
    auto pcb = board(part("TT", "1.5 1.95"), "3 2.8");
    SilkRefdesOptions o;
    o.allow_vertical = false;
    const auto row = SilkRefdesPlacer::apply(pcb, o).front();
    CHECK(row.layer == "F.SilkS");
    CHECK(row.height_mm == Approx(0.8));
    CHECK(row.width_mm > row.height_mm);
    // T advances 16 units and spans 12 in the 21-unit stroke font.
    CHECK(4 * row.width_mm / 21 - row.stroke_mm >= o.min_ink_gap_mm);
    CHECK(row.bounds_um.y0 >= 250);
    CHECK(row.bounds_um.y1 - row.bounds_um.y0 == Approx(950));
    CHECK(pcb.serialize().find("(size 0.800000 1.050000)") != std::string::npos);
    auto wide = board(part("WW", "10 10") + part("II", "20 10"));
    o.preferred_height_mm = o.min_height_mm;
    const auto rows = SilkRefdesPlacer::apply(wide, o);
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].width_mm == Approx(0.9));
    CHECK(rows[0].bounds_um.x1 - rows[0].bounds_um.x0 < rows[1].bounds_um.x1 - rows[1].bounds_um.x0);
}

TEST_CASE("Rotation, edge pullback and back fabrication fallback survive readback", "[silk_refdes]") {
    auto pcb = board(part("R123", "1.65 5 90", "0 0 180", "", "B"), "3.3 10");
    const auto row = SilkRefdesPlacer::apply(pcb).front();
    CHECK(row.layer == "B.SilkS");
    CHECK(row.angle_deg == 90);
    const auto& fp = pcb.footprints.front();
    const auto* at = pcb.root.items.at(fp.top_level_index).find("property")->find("at");
    CHECK(at->number_at(3) == 90);
    CHECK(at->number_at(1) == Approx((5000 - row.anchor_um.y) / 1000));
    CHECK(at->number_at(2) == Approx((row.anchor_um.x - 1650) / 1000));
    SilkRefdesOptions o;
    o.allow_vertical = false;
    auto tight = board(part("R123", "1.65 5 90", "0 0 180", "", "B"), "3.3 10");
    const auto fallback = SilkRefdesPlacer::apply(tight, o).front();
    CHECK(fallback.layer == "B.Fab");
    CHECK(fallback.anchor_um.x == Approx(1650));
    CHECK(fallback.anchor_um.y == Approx(5000));
    CHECK_FALSE(fallback.demoted_to_fab_reason.empty());
    CHECK(tight.raw_text.find("(layer \"B.Fab\")") != std::string::npos);
    CHECK(SilkRefdesPlacer::apply(tight).empty());
}

TEST_CASE("Mask expansion, holes, cutouts, fixed text and artwork obstruct the correct face", "[silk_refdes]") {
    auto ref = part("A1", "10 10");
    auto blocked = [&](const std::string& body) {
        auto pcb = board(ref + body);
        const auto row = SilkRefdesPlacer::apply(pcb).front();
        return row.anchor_um.y > 10000;
    };
    CHECK(blocked(R"((gr_circle (center 10 8.7) (end 10.1 8.7) (layer "Edge.Cuts")) )"));
    CHECK(blocked(R"((gr_rect (start 9 8.55) (end 11 8.9) (fill yes) (layer "F.Mask")))"));
    CHECK(blocked(R"((gr_poly (pts (xy 9 8) (xy 11 8) (xy 10 9)) (fill solid) (layer "F.SilkS")))"));
    CHECK(blocked(R"((gr_arc (start 9 9) (mid 10 8.5) (end 11 9) (layer "F.SilkS")))"));
    CHECK(blocked(R"((gr_line (start 9 9) (end 11 9) (layer "F.SilkS")))"));
    CHECK(blocked(R"((gr_circle (center 10 8.7) (end 10.2 8.7) (fill no) (layer "F.SilkS")))"));
    CHECK(blocked(R"((gr_text "TOP" (at 10 8.7) (layer "F.SilkS") (effects (font (size 1 1)))))"));
    CHECK(blocked(R"((via (at 10 8.7) (size 0.8) (drill 0.3) (layers "F.Cu" "B.Cu")
                       (tenting (front no) (back yes))))"));
    CHECK(blocked(R"((footprint "H" (layer "B.Cu") (at 10 8.7)
        (pad "" np_thru_hole oval (at 0 0 45) (size 1 0.5) (drill oval 1 0.5) (layers "*.Cu"))))"));
    const std::string pad = R"((footprint "P" (layer "B.Cu") (at 10 7.8)
        (pad "1" smd circle (at 0 0) (size 0.3 0.3) (layers "B.Cu" "F.Mask") )";
    CHECK_FALSE(blocked(pad + "))"));
    CHECK(blocked(pad + "(solder_mask_margin 0.2)))"));
    CHECK_FALSE(blocked(R"((gr_rect (start 9 8) (end 11 9) (fill yes) (layer "B.Mask")))"));
    auto pcb = board(ref + pad + "))", "30 20", "(setup (pad_to_mask_clearance 0.2))");
    CHECK(SilkRefdesPlacer::apply(pcb).front().anchor_um.y > 10000);
}

TEST_CASE("A round opening clears the ink corner even when their bounding boxes intersect", "[silk_refdes]") {
    const auto ref = part("A1", "10 10");
    auto control = board(ref);
    const auto first = SilkRefdesPlacer::apply(control).front();
    std::ostringstream pad;
    pad << "(footprint \"P\" (layer \"F.Cu\") (at " << first.bounds_um.x0 / 1000 - 0.42
        << ' ' << first.bounds_um.y0 / 1000 - 0.42 << ") (pad \"1\" smd circle (at 0 0)"
        << " (size 1 1) (layers \"F.Cu\" \"F.Mask\")))";
    auto pcb = board(ref + pad.str());
    SilkRefdesOptions o;
    o.mask_clearance_mm = 0.08;
    CHECK(SilkRefdesPlacer::apply(pcb, o).front().anchor_um.y == first.anchor_um.y);
    o.mask_clearance_mm = 0.10;
    CHECK(SilkRefdesPlacer::apply(pcb, o).front().anchor_um.y > 10000);
}

TEST_CASE("Corners are tried after the four cardinal anchors", "[silk_refdes]") {
    auto pcb = board(part("R1", "10 10") + R"(
        (gr_line (start 10 8) (end 10 12) (layer "F.SilkS"))
        (gr_line (start 7 10) (end 13 10) (layer "F.SilkS")))");
    const auto row = SilkRefdesPlacer::apply(pcb).front();
    CHECK(row.layer == "F.SilkS");
    CHECK(row.bounds_um.x0 > 10850);
    CHECK(row.bounds_um.y1 < 9500);
}

TEST_CASE("Invalid limits and incomplete geometry leave the source intact", "[silk_refdes]") {
    auto pcb = board(part("R1", "10 10"));
    const auto saved = pcb.raw_text;
    SilkRefdesOptions o;
    o.min_height_mm = 1.2;
    CHECK_THROWS_AS(SilkRefdesPlacer::apply(pcb, o), std::invalid_argument);
    o.min_height_mm = -1;
    CHECK_THROWS_AS(SilkRefdesPlacer::apply(pcb, o), std::invalid_argument);
    CHECK(pcb.raw_text == saved);
    auto without_edge = read_kicad_pcb("(kicad_pcb (version 20260206))");
    CHECK_THROWS_AS(SilkRefdesPlacer::apply(without_edge), std::invalid_argument);
    auto malformed = board(part("A1", "10 10") +
        R"((footprint "R" (layer "F.Cu") (at 15 15) (property "Reference" "Z1" (at 0 0) (layer "F.SilkS"))))");
    const auto original = malformed.raw_text;
    CHECK_THROWS_AS(SilkRefdesPlacer::apply(malformed), std::invalid_argument);
    CHECK(malformed.raw_text == original);
    auto unsupported = board(part("R1", "10 10") +
        R"((gr_text "A" (at 10 10) (layer "F.SilkS") (effects (font (face "Other") (size 1 1)))))");
    CHECK_THROWS_AS(SilkRefdesPlacer::apply(unsupported), std::invalid_argument);
}

TEST_CASE("Real KiCad 10.0.9 finds both silk failures before placement and neither after", "[silk_refdes][silk_live]") {
    const char* live = std::getenv("KR_REQUIRE_LIVE");
    if (!std::getenv("KR_TEST_SILK_REFDES") && !(live && std::string_view(live) == "1"))
        SKIP("Set KR_TEST_SILK_REFDES to run the KiCad check.");
    auto pcb = dense();
    const auto runner = kicad_zone_runner();
    const auto before = check_saved_board({pcb.serialize(), {}, {}}, runner);
    for (auto kind : {"silk_over_copper", "silk_overlap"}) {
        CAPTURE(kind);
        REQUIRE(std::any_of(before.violations.begin(), before.violations.end(), [&](const auto& v) {
            return v.find(kind) != std::string::npos;
        }));
    }
    SilkRefdesOptions o;
    o.manual_overrides.insert("Z1");
    REQUIRE(SilkRefdesPlacer::apply(pcb, o).size() == 32);
    const auto after = check_saved_board({pcb.serialize(), {}, {}}, runner);
    for (const auto& violation : after.violations) {
        INFO(violation);
        CHECK(violation.find("silk") == std::string::npos);
    }
    CHECK(after.violations.empty());
    CHECK(after.opens.empty());
}
}  // namespace
