// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/zone_fill_check.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "dc_cases.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/diff_channel_audit.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/thermal_dc.hpp"
#include "strict_json.hpp"

namespace {

using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

struct TempDir {
    fs::path dir;
    explicit TempDir(const std::string& name) {
        dir = fs::temp_directory_path() / ("kr_zone_fill_check_" + name);
        fs::remove_all(dir);
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string write(const std::string& file, const std::string& content) const {
        const fs::path p = dir / file;
        std::ofstream f(p, std::ios::binary);
        f << content;
        return p.string();
    }
    std::string path(const std::string& file) const { return (dir / file).string(); }
};

std::string make_base_pcb(const std::string& extra_body,
                          const std::string& zone_extra = "",
                          bool include_fill = true) {
    std::ostringstream o;
    o << R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG")
  (net 3 "VCC")
  (footprint "Pad" (layer "F.Cu") (at 2 5) (property "Reference" "J1")
    (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu") (net 1 "GND"))
  )
  (footprint "Pad" (layer "F.Cu") (at 18 5) (property "Reference" "J2")
    (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu") (net 1 "GND"))
  )
  (zone (net 1) (net_name "GND") (layer "B.Cu") (uuid "11111111-2222-3333-4444-555555555555")
    (name "GND_BACK")
    (hatch edge 0.5)
    (connect_pads (clearance 0.2))
    (min_thickness 0.2)
    (fill yes (thermal_gap 0.25) (thermal_bridge_width 0.3))
    (polygon (pts (xy 0 0) (xy 20 0) (xy 20 10) (xy 0 10)))
)";
    if (include_fill) {
        o << "    (filled_polygon (layer \"B.Cu\") (pts (xy 0 0) (xy 20 0) (xy 20 10) (xy 0 10)))\n";
    }
    o << zone_extra << "  )\n" << extra_body << ")\n";
    return o.str();
}

}  // namespace

TEST_CASE("Old zone fill touching other-net track, arc, via, pad, or fill is detected", "[zone_fill_check]") {
    SECTION("track overlapping fill") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (segment (start 10 -2) (end 10 12) (width 0.5) (layer "B.Cu") (net 2))
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        REQUIRE_FALSE(rep.ok);
        REQUIRE(rep.stale_fills.size() == 1);
        CHECK(rep.stale_fills[0].zone_name == "GND_BACK");
        CHECK(rep.stale_fills[0].layer == "B.Cu");
        CHECK(rep.stale_fills[0].other_kind == "track");
        CHECK(rep.stale_fills[0].other_net == "SIG");
        CHECK_THAT(rep.refusal_message(), ContainsSubstring("GND_BACK"));
        CHECK_THAT(rep.refusal_message(), ContainsSubstring("B.Cu"));
        CHECK_THAT(rep.refusal_message(), ContainsSubstring("track on net SIG"));
        CHECK_THAT(rep.refusal_message(), ContainsSubstring("Refill all zones in KiCad"));
    }

    SECTION("track touching exact fill edge at zero gap") {
        // Fill ends at y = 10 mm; track centerline at y = 10.25 mm with width 0.5 mm -> touches y = 10.000000 mm.
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (segment (start 4 10.25) (end 16 10.25) (width 0.5) (layer "B.Cu") (net 2))
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        REQUIRE_FALSE(rep.ok);
        REQUIRE(rep.stale_fills.size() == 1);
        CHECK(rep.stale_fills[0].other_kind == "track");
    }

    SECTION("arc crossing or touching fill") {
        // Quarter-circle arc bowing down into the fill at y <= 10.
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (arc (start 5 11) (mid 10 9.5) (end 15 11) (width 0.4) (layer "B.Cu") (net 2))
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        REQUIRE_FALSE(rep.ok);
        REQUIRE(rep.stale_fills.size() == 1);
        CHECK(rep.stale_fills[0].other_kind == "arc");
        CHECK(rep.stale_fills[0].other_net == "SIG");
    }

    SECTION("arc tangent to outer boundary of fill") {
        // Circle of radius 5 centered at (10, 15.2): bottommost point is at (10, 10.2), half-width 0.2 -> touches y = 10.0.
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (arc (start 6 12.2) (mid 10 10.2) (end 14 12.2) (width 0.4) (layer "B.Cu") (net 2))
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        REQUIRE_FALSE(rep.ok);
        CHECK(rep.stale_fills.front().other_kind == "arc");
    }

    SECTION("via overlapping fill") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (via (at 10 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        REQUIRE_FALSE(rep.ok);
        REQUIRE(rep.stale_fills.size() == 1);
        CHECK(rep.stale_fills[0].other_kind == "via");
        CHECK(rep.stale_fills[0].other_net == "SIG");
    }

    SECTION("via touching fill edge") {
        // Via at y = 10.4 with diameter 0.8 -> radius 0.4 -> touches y = 10.0.
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (via (at 10 10.4) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        REQUIRE_FALSE(rep.ok);
        CHECK(rep.stale_fills.front().other_kind == "via");
    }

    SECTION("pad overlapping fill (rect, circle, oval, roundrect)") {
        for (const std::string shape : {"rect", "circle", "oval", "roundrect"}) {
            const auto pcb = kr::read_kicad_pcb(make_base_pcb(
                "  (footprint \"R\" (layer \"B.Cu\") (at 10 5) (property \"Reference\" \"U1\")\n"
                "    (pad \"2\" smd " + shape +
                " (at 0 0) (size 1 0.6) (layers \"B.Cu\") (roundrect_rratio 0.25) (net 2 \"SIG\"))\n"
                "  )\n"));
            const auto rep = kr::check_zone_fills(pcb, {"GND"});
            INFO("shape=" << shape);
            REQUIRE_FALSE(rep.ok);
            REQUIRE(rep.stale_fills.size() == 1);
            CHECK(rep.stale_fills[0].other_kind == "pad");
            CHECK_THAT(rep.stale_fills[0].other_object, ContainsSubstring("U1-2"));
        }
    }

    SECTION("other-net filled polygon overlapping fill") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(R"(
  (zone (net 3) (net_name "VCC") (layer "B.Cu") (uuid "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee")
    (name "VCC_POUR")
    (polygon (pts (xy 8 2) (xy 12 2) (xy 12 8) (xy 8 8)))
    (filled_polygon (layer "B.Cu") (pts (xy 8 2) (xy 12 2) (xy 12 8) (xy 8 8)))
  )
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        REQUIRE_FALSE(rep.ok);
        REQUIRE(rep.stale_fills.size() == 1);
        CHECK(rep.stale_fills[0].other_kind == "zone");
        CHECK(rep.stale_fills[0].other_net == "VCC");
        CHECK_THAT(rep.stale_fills[0].other_object, ContainsSubstring("VCC_POUR"));
    }
}

TEST_CASE("Same-net copper, keepout, net tie, keyhole hole, and exact clearance pass", "[zone_fill_check]") {
    SECTION("same-net track, arc, via, pad, and second fill pass") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(R"(
  (segment (start 2 5) (end 18 5) (width 0.5) (layer "B.Cu") (net 1))
  (arc (start 4 2) (mid 10 8) (end 16 2) (width 0.4) (layer "B.Cu") (net 1))
  (via (at 10 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))
  (footprint "TP" (layer "B.Cu") (at 12 6) (property "Reference" "TP1")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "B.Cu") (net 1 "GND"))
  )
  (zone (net 1) (net_name "GND") (layer "B.Cu") (uuid "22222222-2222-2222-2222-222222222222")
    (name "GND_EXTRA")
    (polygon (pts (xy 5 2) (xy 15 2) (xy 15 8) (xy 5 8)))
    (filled_polygon (layer "B.Cu") (pts (xy 5 2) (xy 15 2) (xy 15 8) (xy 5 8)))
  )
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        CHECK(rep.ok);
        CHECK(rep.stale_fills.empty());
        CHECK(rep.missing_fills.empty());
    }

    SECTION("keepout zone overlapping fill passes and has no missing-fill warning") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(R"(
  (zone (net 0) (net_name "") (layer "B.Cu") (uuid "33333333-3333-3333-3333-333333333333")
    (name "KEEPOUT_AREA")
    (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
    (polygon (pts (xy 5 2) (xy 15 2) (xy 15 8) (xy 5 8)))
  )
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        CHECK(rep.ok);
        CHECK(rep.stale_fills.empty());
        CHECK(rep.missing_fills.empty());
    }

    SECTION("other-net copper at exact clearance and at 1 nm gap passes") {
        // Zone clearance is 0.2 mm.
        // Track at y = 10.45 with width 0.5 -> edge at y = 10.20 (exact clearance 0.20 mm).
        // Via at (5, 10.60) with diameter 0.8 -> edge at y = 10.20 (exact clearance 0.20 mm).
        // Pad at (15, 10.70) with size 1x1 -> edge at y = 10.20 (exact clearance 0.20 mm).
        // Track at y = -0.250001 with width 0.5 -> edge at y = -0.000001 (1 nm away from y = 0).
        // Arc bowing toward y = 10.0 with nearest copper edge at y = 10.20 (exact clearance).
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(R"(
  (segment (start 4 10.45) (end 16 10.45) (width 0.5) (layer "B.Cu") (net 2))
  (segment (start 4 -0.250001) (end 16 -0.250001) (width 0.5) (layer "B.Cu") (net 2))
  (via (at 5 10.6) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
  (footprint "R1" (layer "B.Cu") (at 15 10.7) (property "Reference" "R1")
    (pad "1" smd rect (at 0 0) (size 1 1) (layers "B.Cu") (net 2 "SIG"))
  )
  (arc (start 6 12.4) (mid 10 10.4) (end 14 12.4) (width 0.4) (layer "B.Cu") (net 2))
  (segment (start 2 5) (end 18 5) (width 1.0) (layer "F.Cu") (net 2))
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        CHECK(rep.ok);
        CHECK(rep.stale_fills.empty());
    }

    SECTION("net-tie footprint pad touching fill passes") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(R"(
  (footprint "NetTie" (layer "B.Cu") (at 10 5) (property "Reference" "NT1")
    (net_tie_pad_groups "1,2")
    (pad "1" smd rect (at -0.5 0) (size 1 1) (layers "B.Cu") (net 1 "GND"))
    (pad "2" smd rect (at 0.5 0) (size 1 1) (layers "B.Cu") (net 2 "SIG"))
  )
)"));
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        CHECK(rep.ok);
        CHECK(rep.stale_fills.empty());
    }

    SECTION("non-plated hole and keyhole hole cutout pass") {
        // Fill is a 20x10 rectangle with a keyhole cutout [7..13] x [3..7] bridged at y=3, x=7..7 -> (7,0)-(7,3).
        const std::string pcb_text = R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 1 "GND")
  (net 2 "SIG")
  (footprint "H1" (layer "F.Cu") (at 10 5) (property "Reference" "H1")
    (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu"))
  )
  (via (at 10 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
  (segment (start 9 5) (end 11 5) (width 0.4) (layer "B.Cu") (net 2))
  (zone (net 1) (net_name "GND") (layer "B.Cu") (uuid "44444444-4444-4444-4444-444444444444")
    (name "GND_HOLE")
    (polygon (pts (xy 0 0) (xy 20 0) (xy 20 10) (xy 0 10)))
    (filled_polygon (layer "B.Cu") (pts
      (xy 0 0) (xy 7 0) (xy 7 3) (xy 7 7) (xy 13 7) (xy 13 3) (xy 7 3) (xy 7 0)
      (xy 20 0) (xy 20 10) (xy 0 10)))
  )
))";
        const auto pcb = kr::read_kicad_pcb(pcb_text);
        const auto rep = kr::check_zone_fills(pcb, {"GND"});
        CHECK(rep.ok);
        CHECK(rep.stale_fills.empty());
    }
}

TEST_CASE("Large indexed polygon with > 64 edges matches exact predicates", "[zone_fill_check]") {
    // 80-vertex circular ring polygon with a keyhole cutout in the center, exercising
    // both the Y-strip ray-cast index and the 2D edge bucket grid.
    std::ostringstream pts;
    constexpr int kN = 40;
    constexpr double kPi = 3.14159265358979323846;
    for (int i = 0; i < kN; ++i) {
        const double a = 2.0 * kPi * i / kN;
        pts << " (xy " << (20.0 + 15.0 * std::cos(a)) << " " << (20.0 + 15.0 * std::sin(a)) << ")";
    }
    // Bridge to inner hole (radius 4) and back.
    pts << " (xy 35 20)";
    for (int i = kN - 1; i >= 0; --i) {
        const double a = 2.0 * kPi * i / kN;
        pts << " (xy " << (20.0 + 4.0 * std::cos(a)) << " " << (20.0 + 4.0 * std::sin(a)) << ")";
    }
    pts << " (xy 24 20)";

    const std::string header = R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 1 "GND")
  (net 2 "SIG")
)";
    const std::string zone = "  (zone (net 1) (net_name \"GND\") (layer \"B.Cu\") (name \"RING\")\n"
                             "    (polygon (pts (xy 0 0) (xy 40 0) (xy 40 40) (xy 0 40)))\n"
                             "    (filled_polygon (layer \"B.Cu\") (pts" + pts.str() + "))\n  )\n";

    // Via inside the center hole (radius 0.5 at (20, 20), hole radius 4) -> clean.
    const auto clean_pcb = kr::read_kicad_pcb(
        header + zone + "  (via (at 20 20) (size 1.0) (drill 0.5) (layers \"F.Cu\" \"B.Cu\") (net 2))\n)");
    CHECK(kr::check_zone_fills(clean_pcb, {"GND"}).ok);

    // Via inside the copper ring at (29, 20) -> stale.
    const auto stale_pcb = kr::read_kicad_pcb(
        header + zone + "  (via (at 29 20) (size 1.0) (drill 0.5) (layers \"F.Cu\" \"B.Cu\") (net 2))\n)");
    const auto stale_rep = kr::check_zone_fills(stale_pcb, {"GND"});
    REQUIRE_FALSE(stale_rep.ok);
    CHECK(stale_rep.stale_fills.front().zone_name == "RING");

    // Track and pad touching the outer edge of the 80-vertex ring -> exercises 2D grid index.
    const auto edge_pcb = kr::read_kicad_pcb(
        header + zone +
        "  (segment (start 35.2 18) (end 35.2 22) (width 0.4) (layer \"B.Cu\") (net 2))\n"
        "  (footprint \"P\" (layer \"B.Cu\") (at 36 20) (property \"Reference\" \"P1\")\n"
        "    (pad \"1\" smd rect (at 0 0) (size 2.0 2.0) (layers \"B.Cu\") (net 2 \"SIG\")))\n)");
    const auto edge_rep = kr::check_zone_fills(edge_pcb, {"GND"});
    REQUIRE_FALSE(edge_rep.ok);
    CHECK(edge_rep.stale_fills.size() == 2);
    CHECK_THAT(edge_rep.refusal_message(), ContainsSubstring("+1 more"));
}

TEST_CASE("Arc chord band, collinear arc, removable pad lands, and unnamed zones", "[zone_fill_check]") {
    // 1. Collinear arc touching fill.
    const auto col_pcb = kr::read_kicad_pcb(make_base_pcb(
        R"(  (arc (start 4 10.2) (mid 10 10.2) (end 16 10.2) (width 0.4) (layer "B.Cu") (net 2))
)"));
    CHECK_FALSE(kr::check_zone_fills(col_pcb, {"GND"}).ok);

    // 2. Curved arc whose endpoints and midpoint are outside the fill, but whose off-midpoint curve enters the fill.
    // Fill is [0..20] x [0..10]. Semicircle centered at (20, 10) with radius 4:
    // start=(20, 14) outside, mid=(24, 10) outside — instead center at (10, 14) radius 5, sweep past bottom:
    // start=(6, 11) outside, end=(14, 11) outside, mid=(10, 19) outside (major arc? no, center (23, 5) radius 4:
    // start=(23, 1) outside, mid=(19.2, 3.8) inside — wait, put mid outside!).
    // Center (22, 10), radius 3.0: point at angle 180 deg is (19, 10) INSIDE fill [0..20]x[0..10];
    // start=(22, 13) [outside], end=(22, 7) [outside], mid=(20.1, 12.343) [outside!], while (19, 10) is inside!
    const auto curve_pcb = kr::read_kicad_pcb(make_base_pcb(
        R"(  (arc (start 22 13) (mid 19.87868 12.12132) (end 22 7) (width 0.4) (layer "B.Cu") (net 2))
)"));
    CHECK_FALSE(kr::check_zone_fills(curve_pcb, {"GND"}).ok);

    // 3. Curved arc passing within 0.1 um of the fill edge (inside sagitta band, NOT touching) -> passes.
    // Exact 3-4-5 circle centered at (22.7, 10) with radius 2.5: mid=(21.2, 12.0), leftmost point=(20.2, 10).
    // With width=0.3998 (half_w=0.1999), outer edge is at x=20.0001 (0.1 um gap) -> passes.
    const auto near_arc_pcb = kr::read_kicad_pcb(make_base_pcb(
        R"(  (arc (start 22.7 12.5) (mid 21.2 12.0) (end 22.7 7.5) (width 0.3998) (layer "B.Cu") (net 2))
)"));
    CHECK(kr::check_zone_fills(near_arc_pcb, {"GND"}).ok);

    // 4. Curved arc tangent within sagitta band (exact touch at x = 20.000000) -> refused.
    const auto tan_arc_pcb = kr::read_kicad_pcb(make_base_pcb(
        R"(  (arc (start 22.7 12.5) (mid 21.2 12.0) (end 22.7 7.5) (width 0.4) (layer "B.Cu") (net 2))
)"));
    CHECK_FALSE(kr::check_zone_fills(tan_arc_pcb, {"GND"}).ok);

    // 5. Removable inner-layer pad land (remove_unused_layers yes, keep_end_layers yes) on 4-layer board.
    const auto rem_pcb = kr::read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
  (net 1 "GND") (net 2 "SIG")
  (footprint "H" (layer "F.Cu") (at 10.6 5) (property "Reference" "P2")
    (pad "1" thru_hole circle (at 0 0) (size 2.0 2.0) (drill 0.4) (layers "*.Cu")
      (remove_unused_layers yes) (keep_end_layers yes) (net 2 "SIG")))
  (zone (net 1) (net_name "GND") (layer "In1.Cu") (uuid "77777777-7777-7777-7777-777777777777")
    (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))
    (filled_polygon (layer "In1.Cu") (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10))))
))");
    // Pad center at x=10.6, size=2.0 (would overlap x=10), but drill=0.4 (edge at x=10.4 > 10.0) -> clean!
    CHECK(kr::check_zone_fills(rem_pcb, {"GND"}).ok);

    // 6. Five unfilled unnamed zones -> exercises fallback zone_N naming and "+1 more" truncation.
    std::ostringstream multi;
    multi << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
          << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
          << "  (net 1 \"GND\")\n";
    for (int k = 0; k < 5; ++k) {
        multi << "  (zone (net 1) (net_name \"GND\") (layer \"B.Cu\") "
              << "(polygon (pts (xy " << (k * 5) << " 0) (xy " << (k * 5 + 3) << " 0) "
              << "(xy " << (k * 5 + 3) << " 3) (xy " << (k * 5) << " 3))))\n";
    }
    multi << ")\n";
    const auto mrep = kr::check_zone_fills(kr::read_kicad_pcb(multi.str()), {"GND"});
    CHECK(mrep.ok);
    CHECK(mrep.missing_fills.size() == 5);
    CHECK_THAT(mrep.missing_fill_message(), ContainsSubstring("+1 more"));
    CHECK_THAT(mrep.to_json(), ContainsSubstring("zone_1"));
}

TEST_CASE("DC cases refuse stale fills, warn on missing fills, and record JSON limitation", "[zone_fill_check][dc-cases]") {
    const std::string cases_json = R"({
      "schema_version": 1,
      "grid_pitch_um": 250,
      "cases": [{
        "name": "gnd_drop",
        "net": "GND",
        "reference": {"ref": "J1", "pin": "1"},
        "terminals": [{"ref": "J2", "pin": "1", "current_a": -1.0}]
      }]
    })";

    SECTION("clean saved fill succeeds and writes zone_fill_check JSON with limitation") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(""));
        const auto board = kr::ThermalDcBoard::from_kicad_pcb(pcb);
        const auto rep = kr::simulate_dc_cases(board, cases_json, true, nullptr, &pcb);
        CHECK(rep.warnings.empty());
        kr::detail::JsonValue parsed;
        std::string err;
        REQUIRE(kr::detail::StrictJsonParser(rep.json).parse(parsed, err));
        const auto& c = parsed.obj_val.at("cases").arr_val.at(0).obj_val;
        const auto& zfc = c.at("zone_fill_check").obj_val;
        CHECK(zfc.at("status").str_val == "ok");
        CHECK(zfc.at("zones_checked").num_val == 1);
        CHECK(zfc.at("fills_checked").num_val == 1);
        CHECK(zfc.at("stale_fills").arr_val.empty());
        CHECK(zfc.at("missing_fills").arr_val.empty());
        CHECK_THAT(zfc.at("limitation").str_val, ContainsSubstring("too small"));
    }

    SECTION("stale fill refuses case and names zone, layer, other object, and KiCad refill") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (segment (start 10 -2) (end 10 12) (width 1.0) (layer "B.Cu") (net 2))
)"));
        const auto board = kr::ThermalDcBoard::from_kicad_pcb(pcb);
        CHECK_THROWS_WITH(
            kr::simulate_dc_cases(board, cases_json, false, nullptr, &pcb),
            ContainsSubstring("GND_BACK") && ContainsSubstring("B.Cu") &&
                ContainsSubstring("track on net SIG") && ContainsSubstring("Refill all zones in KiCad"));
    }

    SECTION("unfilled zone layer warns when copper path exists on another layer") {
        // B.Cu zone has no fill, F.Cu track connects J1-1 to J2-1.
        const auto pcb = kr::read_kicad_pcb(make_base_pcb(
            R"(  (segment (start 2 5) (end 18 5) (width 1.0) (layer "F.Cu") (net 1))
)", "", /*include_fill=*/false));
        const auto board = kr::ThermalDcBoard::from_kicad_pcb(pcb);
        const auto rep = kr::simulate_dc_cases(board, cases_json, true, nullptr, &pcb);
        REQUIRE(rep.warnings.size() == 1);
        CHECK_THAT(rep.warnings[0], ContainsSubstring("GND_BACK"));
        CHECK_THAT(rep.warnings[0], ContainsSubstring("B.Cu"));
        CHECK_THAT(rep.html, ContainsSubstring("Zone fill warning"));

        kr::detail::JsonValue parsed;
        std::string err;
        REQUIRE(kr::detail::StrictJsonParser(rep.json).parse(parsed, err));
        const auto& zfc = parsed.obj_val.at("cases").arr_val.at(0).obj_val.at("zone_fill_check").obj_val;
        CHECK(zfc.at("status").str_val == "warning");
        REQUIRE(zfc.at("missing_fills").arr_val.size() == 1);
        CHECK(zfc.at("missing_fills").arr_val[0].obj_val.at("zone").str_val == "GND_BACK");
        CHECK(zfc.at("missing_fills").arr_val[0].obj_val.at("layer").str_val == "B.Cu");
    }

    SECTION("unfilled zone with no copper path includes missing zone and layer in error") {
        const auto pcb = kr::read_kicad_pcb(make_base_pcb("", "", /*include_fill=*/false));
        const auto board = kr::ThermalDcBoard::from_kicad_pcb(pcb);
        CHECK_THROWS_WITH(
            kr::simulate_dc_cases(board, cases_json, false, nullptr, &pcb),
            ContainsSubstring("no copper path") && ContainsSubstring("GND_BACK") &&
                ContainsSubstring("B.Cu"));
    }

    SECTION("CLI --dc-cases exits 4 on stale fill without overwriting prior report") {
        TempDir td("cli_stale");
        const std::string pcb_path = td.write(
            "stale.kicad_pcb",
            make_base_pcb(R"(  (segment (start 10 -2) (end 10 12) (width 1.0) (layer "B.Cu") (net 2))
)"));
        const std::string cases_path = td.write("cases.json", cases_json);
        const std::string prior_report = td.write("out.json", "PRIOR_REPORT");
        std::ostringstream out, err;
        const int rc = kr::run_cli(
            {"--pcb-in", pcb_path, "--dc-cases", cases_path, "--report", prior_report}, out, err);
        CHECK(rc == kr::kExitSimulationFailed);
        CHECK_THAT(err.str(), ContainsSubstring("GND_BACK"));
        CHECK_THAT(err.str(), ContainsSubstring("B.Cu"));
        CHECK_THAT(err.str(), ContainsSubstring("Refill all zones in KiCad"));
        std::ifstream f(prior_report);
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(content == "PRIOR_REPORT");
    }

    SECTION("CLI --dc-cases prints missing-fill warning to stderr and exits 0 when path exists") {
        TempDir td("cli_warn");
        const std::string pcb_path = td.write(
            "warn.kicad_pcb",
            make_base_pcb(R"(  (segment (start 2 5) (end 18 5) (width 1.0) (layer "F.Cu") (net 1))
)", "", /*include_fill=*/false));
        const std::string cases_path = td.write("cases.json", cases_json);
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--pcb-in", pcb_path, "--dc-cases", cases_path}, out, err);
        CHECK(rc == kr::kExitOk);
        CHECK_THAT(err.str(), ContainsSubstring("warning: --dc-cases:"));
        CHECK_THAT(err.str(), ContainsSubstring("GND_BACK"));
        CHECK_THAT(out.str(), ContainsSubstring("\"zone_fill_check\""));
    }
}

TEST_CASE("ThermalDcBoard overload catches stale fills and respects pour holes", "[zone_fill_check]") {
    kr::ThermalDcBoard b;
    b.stackup = kr::ThermalDcStackup::make_uniform(2, 35.0, 1600.0);
    kr::CopperPour p;
    p.net = "GND";
    p.layer = 1;
    p.id = "gnd_pour";
    p.outline_um = {{0, 0}, {20000, 0}, {20000, 10000}, {0, 10000}};
    p.holes_um = {{{7000, 3000}, {13000, 3000}, {13000, 7000}, {7000, 7000}}};
    b.pours.push_back(p);

    // Via inside the hole -> clean.
    b.vias.push_back({"SIG", {10000, 5000}, 400.0, 800.0, 0, 1, -1.0, "v1"});
    CHECK(kr::check_zone_fills(b, {"GND"}).ok);

    // Track crossing the solid pour -> stale.
    b.tracks.push_back({"SIG", 1, {2000, 1000}, {18000, 1000}, 500.0, "t1"});
    // Via hitting the hole edge -> stale.
    b.vias.push_back({"SIG", {7000, 5000}, 200.0, 400.0, 0, 1, -1.0, "v2"});
    // Pads (circle, capsule, polygon) hitting the solid pour -> stale.
    b.pads.push_back({"SIG", "U1", "1", 1, -1, -1, kr::Shape::circle({3000, 5000}, 400.0), {3000, 5000}, 0.0, -1.0, {}});
    b.pads.push_back({"SIG", "U1", "2", 1, -1, -1, kr::Shape::capsule({4000, 5000}, {5000, 5000}, 300.0), {4500, 5000}, 0.0, -1.0, {}});
    b.pads.push_back({"SIG", "U1", "3", 1, -1, -1, kr::Shape::rect(15000, 4000, 16000, 6000), {15500, 5000}, 0.0, -1.0, {}});
    // Other-net pour overlapping the solid pour -> stale (tested both filtered and unfiltered).
    kr::CopperPour p2;
    p2.net = "VCC";
    p2.layer = 1;
    p2.id = "vcc_pour";
    p2.outline_um = {{17000, 1000}, {19000, 1000}, {19000, 9000}, {17000, 9000}};
    b.pours.push_back(p2);

    const auto rep = kr::check_zone_fills(b, {"GND"});
    REQUIRE_FALSE(rep.ok);
    CHECK(rep.stale_fills.size() == 6);
    const auto rep_all = kr::check_zone_fills(b);
    REQUIRE_FALSE(rep_all.ok);
    CHECK(rep_all.stale_fills.size() >= 7);
}

TEST_CASE("audit_board, diff_pair_inspector, and diff_channel_audit report zone_fill_check", "[zone_fill_check]") {
    const auto stale_pcb = kr::read_kicad_pcb(make_base_pcb(
        R"(  (segment (start 10 -2) (end 10 12) (width 1.0) (layer "B.Cu") (net 2))
)"));

    // Board audit + V_min signoff refusal on stale fill.
    kr::BoardAuditOptions opt;
    kr::VminCaseSpec vc;
    vc.name = "rail";
    vc.net = "GND";
    vc.reference = {"J1", "1"};
    vc.terminals.push_back({"J2", "1", -1.0, {}, false, {}, {}, {}});
    opt.vmin_signoff_cases.push_back(vc);
    const auto audit = kr::audit_board(stale_pcb, nullptr, opt);
    REQUIRE_FALSE(audit.zone_fill_check.ok);
    REQUIRE(audit.vmin_signoff.size() == 1);
    CHECK_FALSE(audit.vmin_signoff[0].ok);
    CHECK_THAT(audit.vmin_signoff[0].error, ContainsSubstring("GND_BACK"));
    const std::string audit_json = kr::format_board_audit_json(audit);
    CHECK_THAT(audit_json, ContainsSubstring("\"zone_fill_check\""));

    // Diff pair inspector and diff channel audit populate zone_fill_check.
    kr::DiffPairIntent intent;
    intent.name = "DP";
    intent.net_p = "SIG";
    intent.net_n = "VCC";
    const auto dp = kr::inspect_diff_pair(stale_pcb, intent);
    CHECK_FALSE(dp.zone_fill_check.ok);
    CHECK_THAT(kr::format_diff_pair_report_json(dp), ContainsSubstring("\"zone_fill_check\""));

    kr::DiffChannelSpec ch;
    ch.name = "CH";
    const auto dc = kr::inspect_diff_channel(stale_pcb, ch);
    CHECK_FALSE(dc.zone_fill_check.ok);
    CHECK_THAT(kr::format_diff_channel_report_json(dc), ContainsSubstring("\"zone_fill_check\""));
}
