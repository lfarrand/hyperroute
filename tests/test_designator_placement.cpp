// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/designator_placement.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

std::string make_part(const std::string& ref,
                      const std::string& uuid,
                      double x_mm,
                      double y_mm,
                      double angle_deg = 0.0,
                      const std::string& side = "F",
                      const std::string& ref_at = "0 0 0",
                      const std::string& ref_extra = "",
                      double ref_size_mm = 1.0,
                      double ref_thick_mm = 0.15,
                      double half_w_mm = 1.5,
                      double half_h_mm = 1.0,
                      bool fp_locked = false,
                      const std::string& extra_children = "") {
    const std::string silk = (side == "B") ? "B.SilkS" : "F.SilkS";
    const std::string crtyd = (side == "B") ? "B.CrtYd" : "F.CrtYd";
    const std::string fab = (side == "B") ? "B.Fab" : "F.Fab";
    const std::string cu = (side == "B") ? "B.Cu" : "F.Cu";
    const std::string mask = (side == "B") ? "B.Mask" : "F.Mask";
    const std::string mirror = (side == "B") ? " (justify mirror)" : "";
    const std::string lock_str = fp_locked ? " (locked yes)" : "";

    std::ostringstream os;
    os << "  (footprint \"Pkg:R\"" << lock_str << " (layer \"" << cu << "\") (uuid \"" << uuid << "\")\n"
       << "    (at " << x_mm << " " << y_mm << " " << angle_deg << ")\n"
       << "    (property \"Reference\" \"" << ref << "\" (at " << ref_at << ") (layer \"" << silk << "\")"
       << ref_extra << "\n"
       << "      (effects (font (size " << ref_size_mm << " " << ref_size_mm << ") (thickness " << ref_thick_mm << "))"
       << mirror << "))\n"
       << "    (property \"Value\" \"10k\" (at 0 2 0) (layer \"" << fab << "\") (hide yes)\n"
       << "      (effects (font (size 1 1) (thickness 0.15))" << mirror << "))\n"
       << "    (fp_rect (start " << -half_w_mm << " " << -half_h_mm << ") (end " << half_w_mm << " " << half_h_mm
       << ") (stroke (width 0.05)) (fill none) (layer \"" << crtyd << "\"))\n"
       << "    (fp_rect (start " << -(half_w_mm - 0.25) << " " << -(half_h_mm - 0.25) << ") (end "
       << (half_w_mm - 0.25) << " " << (half_h_mm - 0.25)
       << ") (stroke (width 0.1)) (fill none) (layer \"" << fab << "\"))\n"
       << "    (pad \"1\" smd rect (at -0.8 0 " << angle_deg << ") (size 0.7 0.7) (layers \"" << cu << "\" \"" << mask
       << "\") (net 1 \"SIG\"))\n"
       << "    (pad \"2\" smd rect (at 0.8 0 " << angle_deg << ") (size 0.7 0.7) (layers \"" << cu << "\" \"" << mask
       << "\") (net 2 \"GND\"))\n"
       << extra_children
       << "  )\n";
    return os.str();
}

std::string make_board(double w_mm, double h_mm, const std::string& body,
                       const std::string& title = "", const std::string& rev = "") {
    std::ostringstream os;
    os << "(kicad_pcb (version 20260206) (generator \"test\") (generator_version \"10.0\")\n"
       << "  (general (thickness 1.6))\n"
       << "  (paper \"A4\")\n";
    if (!title.empty() || !rev.empty()) {
        os << "  (title_block";
        if (!title.empty()) os << " (title \"" << title << "\")";
        if (!rev.empty()) os << " (rev \"" << rev << "\")";
        os << ")\n";
    }
    os << "  (layers\n"
       << "    (0 \"F.Cu\" signal)\n"
       << "    (2 \"B.Cu\" signal)\n"
       << "    (5 \"F.SilkS\" user \"F.Silkscreen\")\n"
       << "    (7 \"B.SilkS\" user \"B.Silkscreen\")\n"
       << "    (9 \"F.Mask\" user)\n"
       << "    (11 \"B.Mask\" user)\n"
       << "    (25 \"Edge.Cuts\" user)\n"
       << "    (29 \"B.CrtYd\" user)\n"
       << "    (31 \"F.CrtYd\" user)\n"
       << "    (33 \"B.Fab\" user)\n"
       << "    (35 \"F.Fab\" user)\n"
       << "  )\n"
       << "  (setup (pad_to_mask_clearance 0.05))\n"
       << "  (net 0 \"\")\n"
       << "  (net 1 \"SIG\")\n"
       << "  (net 2 \"GND\")\n"
       << "  (gr_rect (start 0 0) (end " << w_mm << " " << h_mm
       << ") (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
       << body
       << ")\n";
    return os.str();
}

double extract_ref_angle_deg(const kr::KiCadPcb& pcb, const std::string& ref) {
    for (const auto& fp : pcb.footprints) {
        if (fp.reference != ref) continue;
        const auto& fp_node = pcb.root.items[fp.top_level_index];
        for (const auto* prop : fp_node.find_all("property")) {
            if (prop->size() >= 3 && prop->atom_at(1) == "Reference") {
                const auto* at = prop->find("at");
                if (at && at->size() >= 4 && !at->items[3].is_list) return at->number_at(3);
                return 0.0;
            }
        }
    }
    return -999.0;
}

kr::Vec2 extract_ref_world_pos_um(const kr::KiCadPcb& pcb, const std::string& ref) {
    constexpr double kPi = 3.14159265358979323846;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference != ref) continue;
        const auto& fp_node = pcb.root.items[fp.top_level_index];
        for (const auto* prop : fp_node.find_all("property")) {
            if (prop->size() >= 3 && prop->atom_at(1) == "Reference") {
                const auto* at = prop->find("at");
                if (!at || at->size() < 3) return {0.0, 0.0};
                const double lx = at->number_at(1) * 1000.0;
                const double ly = at->number_at(2) * 1000.0;
                const double rad = fp.rotation_deg * (kPi / 180.0);
                const double c = std::cos(rad);
                const double s = std::sin(rad);
                return {fp.position_um.x + lx * c + ly * s,
                        fp.position_um.y - lx * s + ly * c};
            }
        }
    }
    return {0.0, 0.0};
}

}  // namespace

TEST_CASE("designator_placement: free part moves designator outside body, pads, holes, mask and edge",
          "[designator_placement][item337]") {
    // R1 sits at (20, 15) with its designator initially at (0, 0) (inside its own body)
    // and upside-down (180 deg). Obstacles block the top (pad/mask) and right (hole + text).
    std::string body = make_part("R1", "00000000-0000-4000-8000-000000000001", 20.0, 15.0, 0.0, "F", "0 0 180");
    // Mask opening just above R1.
    body += "  (gr_rect (start 17 11.5) (end 23 13.8) (stroke (width 0.1)) (fill solid) (layer \"F.Mask\"))\n";
    // Mounting hole to the right of R1.
    body += "  (footprint \"MH\" (layer \"F.Cu\") (uuid \"00000000-0000-4000-8000-000000000099\") (at 24 15 0)\n"
            "    (property \"Reference\" \"H1\" (at 0 -3 0) (layer \"F.SilkS\") (hide yes)\n"
            "      (effects (font (size 1 1) (thickness 0.15))))\n"
            "    (pad \"\" np_thru_hole circle (at 0 0) (size 2.5 2.5) (drill 2.5) (layers \"*.Cu\" \"*.Mask\")))\n";
    // Existing text to the left of R1.
    body += "  (gr_text \"KEEP\" (at 15 15 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n";

    const std::string pcb_text = make_board(40.0, 30.0, body);
    std::vector<kr::PlacementMove> moved = {{"R1", "00000000-0000-4000-8000-000000000001", 20000.0, 15000.0, 0.0,
                                             kr::PlacementSide::Front}};

    const kr::DesignatorPlacementResult res = kr::place_reference_designators(pcb_text, moved);
    REQUIRE(res.ok);
    CHECK(res.report.total_moved_parts == 1);
    CHECK(res.report.placed_count == 1);
    CHECK(res.report.unplaced_count == 0);
    CHECK(res.report.hidden_under_body_before == 1);
    CHECK(res.report.hidden_under_body_after == 0);

    const kr::KiCadPcb after = kr::read_kicad_pcb(res.pcb_text);
    const double ang = extract_ref_angle_deg(after, "R1");
    CHECK((ang == Approx(0.0) || ang == Approx(90.0)));
    // Must not shrink text size.
    CHECK_THAT(res.pcb_text, ContainsSubstring("(size 1 1) (thickness 0.15)"));
    // Bottom side of R1 (y > 16 mm) is free, whereas top (y < 14 mm) has F.Mask obstacle.
    const kr::Vec2 pos = extract_ref_world_pos_um(after, "R1");
    CHECK(pos.y > 16000.0);

    // Board hygiene audit reports zero silkscreen hazards (clear of pads, bodies, line width, reading directions).
    const kr::HygieneAuditReport hy = kr::audit_board_hygiene(after);
    CHECK(hy.counts.silkscreen_hazards == 0);
}

TEST_CASE("designator_placement: dense group without space leaves designators, keeps text size and reports group",
          "[designator_placement][item337]") {
    // Tight 2x2 grid of parts filling almost the entire 8x6 mm board so no free candidate fits.
    std::string body;
    body += make_part("R1", "00000000-0000-4000-8000-000000000011", 2.0, 1.5, 0.0, "F", "0 0 0", "", 1.2, 0.15, 1.8, 1.3);
    body += make_part("R2", "00000000-0000-4000-8000-000000000012", 6.0, 1.5, 0.0, "F", "0 0 0", "", 1.2, 0.15, 1.8, 1.3);
    body += make_part("R3", "00000000-0000-4000-8000-000000000013", 2.0, 4.5, 0.0, "F", "0 0 0", "", 1.2, 0.15, 1.8, 1.3);
    body += make_part("R4", "00000000-0000-4000-8000-000000000014", 6.0, 4.5, 0.0, "F", "0 0 0", "", 1.2, 0.15, 1.8, 1.3);
    const std::string pcb_text = make_board(8.0, 6.0, body);

    std::vector<kr::PlacementMove> moved = {
        {"R1", "00000000-0000-4000-8000-000000000011", 2000.0, 1500.0, 0.0, kr::PlacementSide::Front},
        {"R2", "00000000-0000-4000-8000-000000000012", 6000.0, 1500.0, 0.0, kr::PlacementSide::Front},
        {"R3", "00000000-0000-4000-8000-000000000013", 2000.0, 4500.0, 0.0, kr::PlacementSide::Front},
        {"R4", "00000000-0000-4000-8000-000000000014", 6000.0, 4500.0, 0.0, kr::PlacementSide::Front},
    };

    const kr::DesignatorPlacementResult res = kr::place_reference_designators(pcb_text, moved);
    REQUIRE(res.ok);
    CHECK(res.report.unplaced_count == 4);
    CHECK(res.report.unplaced.size() == 4);
    REQUIRE(res.report.dense_groups.size() == 1);
    CHECK(res.report.dense_groups[0].layer == "F.SilkS");
    CHECK(res.report.dense_groups[0].refs == std::vector<std::string>{"R1", "R2", "R3", "R4"});
    CHECK_FALSE(res.report.dense_groups[0].suggestion.empty());
    // Designators left in place verbatim; text size unchanged.
    CHECK(res.pcb_text == pcb_text);
    CHECK_THAT(res.report.to_json(), ContainsSubstring("\"dense_groups\""));
    CHECK_THAT(res.report.to_json(), ContainsSubstring("\"unplaced_count\":4"));
}

TEST_CASE("designator_placement: bottom side, locked, hidden, and 45-degree parts",
          "[designator_placement][item337]") {
    std::string body;
    // Bottom-side part with upside-down designator under its body; mirror must stay preserved.
    body += make_part("B1", "00000000-0000-4000-8000-000000000021", 10.0, 15.0, 0.0, "B", "0 0 180");
    // Locked Reference designator on a movable part: must NOT move even though under body.
    body += make_part("L1", "00000000-0000-4000-8000-000000000022", 22.0, 15.0, 0.0, "F", "0 0 180", " (locked yes)");
    // Hidden Reference designator on a movable part: must NOT move.
    body += make_part("H1", "00000000-0000-4000-8000-000000000023", 34.0, 15.0, 0.0, "F", "0 0 180", " (hide yes)");
    // Part rotated at 45 degrees with designator at 45 degrees inside its body.
    body += make_part("D45", "00000000-0000-4000-8000-000000000024", 46.0, 15.0, 45.0, "F", "0 0 45");

    const std::string pcb_text = make_board(60.0, 30.0, body);
    std::vector<kr::PlacementMove> moved = {
        {"B1", "00000000-0000-4000-8000-000000000021", 10000.0, 15000.0, 0.0, kr::PlacementSide::Back},
        {"L1", "00000000-0000-4000-8000-000000000022", 22000.0, 15000.0, 0.0, kr::PlacementSide::Front},
        {"H1", "00000000-0000-4000-8000-000000000023", 34000.0, 15000.0, 0.0, kr::PlacementSide::Front},
        {"D45", "00000000-0000-4000-8000-000000000024", 46000.0, 15000.0, 45.0, kr::PlacementSide::Front},
    };

    const kr::DesignatorPlacementResult res = kr::place_reference_designators(pcb_text, moved);
    REQUIRE(res.ok);
    CHECK(res.report.placed_count == 2);
    CHECK(res.report.locked_count == 1);
    CHECK(res.report.hidden_count == 1);
    CHECK(res.report.unplaced_count == 0);

    const kr::KiCadPcb after = kr::read_kicad_pcb(res.pcb_text);

    // Bottom side: moved outside body, readable angle (0 or 270), still mirrored on B.SilkS.
    const double b1_ang = extract_ref_angle_deg(after, "B1");
    CHECK((b1_ang == Approx(0.0) || b1_ang == Approx(270.0)));
    const kr::Vec2 b1_pos = extract_ref_world_pos_um(after, "B1");
    CHECK(std::hypot(b1_pos.x - 10000.0, b1_pos.y - 15000.0) > 1200.0);
    CHECK_THAT(res.pcb_text, ContainsSubstring("(justify mirror)"));

    // Locked designator stayed at (0, 0) / 180 deg.
    const kr::Vec2 l1_pos = extract_ref_world_pos_um(after, "L1");
    CHECK(l1_pos.x == Approx(22000.0));
    CHECK(l1_pos.y == Approx(15000.0));
    CHECK(extract_ref_angle_deg(after, "L1") == Approx(180.0));

    // Hidden designator stayed at (0, 0) / 180 deg.
    const kr::Vec2 h1_pos = extract_ref_world_pos_um(after, "H1");
    CHECK(h1_pos.x == Approx(34000.0));
    CHECK(h1_pos.y == Approx(15000.0));
    CHECK(extract_ref_angle_deg(after, "H1") == Approx(180.0));

    // 45-degree part: designator placed outside rotated body and uses 0 or 90 deg (NOT 45 deg).
    const double d45_ang = extract_ref_angle_deg(after, "D45");
    CHECK((d45_ang == Approx(0.0) || d45_ang == Approx(90.0)));
    const kr::Vec2 d45_pos = extract_ref_world_pos_um(after, "D45");
    CHECK(std::hypot(d45_pos.x - 46000.0, d45_pos.y - 15000.0) > 1500.0);

    // Verify deterministic identical bytes on repeated run.
    const kr::DesignatorPlacementResult res2 = kr::place_reference_designators(pcb_text, moved);
    REQUIRE(res2.ok);
    CHECK(res2.pcb_text == res.pcb_text);
    CHECK(res2.report.to_json() == res.report.to_json());
}

TEST_CASE("designator_placement: run without --place changes no text; --place-designators on|off works",
          "[designator_placement][cli][item337]") {
    std::string body;
    body += make_part("R1", "00000000-0000-4000-8000-000000000031", 15.0, 15.0, 0.0, "F", "0 0 180");
    body += make_part("R2", "00000000-0000-4000-8000-000000000032", 25.0, 15.0, 0.0, "F", "0 0 180");
    const std::string pcb_text = make_board(40.0, 30.0, body, "TestBoard", "1.0");

    // 1. PlacementMode::Off changes no text.
    kr::PlaceRouteLoopOptions off_opt;
    off_opt.placement_mode = kr::PlacementMode::Off;
    const kr::PlaceOnlyResult off_res = kr::run_place_only(kr::read_kicad_pcb(pcb_text), off_opt);
    REQUIRE(off_res.ok);
    CHECK(off_res.placed_pcb_text == pcb_text);
    CHECK_FALSE(off_res.placer.report.designators.has_value());

    // 2. CLI: --place-designators without --place is rejected.
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--place-designators", "on"}, out, err);
        CHECK(rc == 64);
        CHECK_THAT(err.str(), ContainsSubstring("--place-designators"));
    }

    // 3. CLI: --place all --place-only places designators by default, and --place-designators off skips them.
    const fs::path tmp = fs::temp_directory_path() / "kr_item337_cli_test";
    fs::create_directories(tmp);
    const fs::path in_pcb = tmp / "in.kicad_pcb";
    const fs::path out_on = tmp / "out_on.kicad_pcb";
    const fs::path out_off = tmp / "out_off.kicad_pcb";
    const fs::path rep_on = tmp / "rep_on.json";
    const fs::path rep_off = tmp / "rep_off.json";
    {
        std::ofstream f(in_pcb, std::ios::binary);
        f << pcb_text;
    }

    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--pcb-in", in_pcb.string(), "--place", "all",
                                    "--place-only", "--pcb-out", out_on.string(),
                                    "--place-report", rep_on.string()},
                                   out, err);
        REQUIRE(rc == 0);
        std::ifstream rf(rep_on);
        const std::string rtxt((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
        CHECK_THAT(rtxt, ContainsSubstring("\"designators\":"));
        CHECK_THAT(rtxt, ContainsSubstring("\"hidden_under_body_after\":0"));
    }
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--pcb-in", in_pcb.string(), "--place", "all",
                                    "--place-only", "--place-designators", "off",
                                    "--pcb-out", out_off.string(), "--place-report", rep_off.string()},
                                   out, err);
        REQUIRE(rc == 0);
        std::ifstream rf(rep_off);
        const std::string rtxt((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
        CHECK_THAT(rtxt, !ContainsSubstring("\"designators\":"));
    }
    fs::remove_all(tmp);
}

TEST_CASE("board_audit: silkscreen line width, two reading directions, and board name/revision line",
          "[board_audit][designator_placement][item337]") {
    // 1. Line width check: text thickness < 0.15 mm and graphic width < 0.12 mm fail; >= limits pass.
    {
        std::string body =
            "  (gr_text \"THIN\" (at 10 10 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.1))))\n"
            "  (gr_line (start 5 20) (end 15 20) (stroke (width 0.08)) (layer \"F.SilkS\"))\n";
        const auto rep = kr::audit_board_hygiene(kr::read_kicad_pcb(make_board(40.0, 30.0, body)));
        CHECK(rep.counts.silkscreen_hazards == 2);
        bool saw_text_w = false, saw_gfx_w = false;
        for (const auto& f : rep.findings) {
            if (f.reason.find("gr_text:THIN line width") != std::string::npos) saw_text_w = true;
            if (f.reason.find("board:gr_line line width") != std::string::npos) saw_gfx_w = true;
        }
        CHECK(saw_text_w);
        CHECK(saw_gfx_w);
    }
    {
        std::string body =
            "  (gr_text \"OK\" (at 10 10 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n"
            "  (gr_line (start 5 20) (end 15 20) (stroke (width 0.12)) (layer \"F.SilkS\"))\n";
        const auto rep = kr::audit_board_hygiene(kr::read_kicad_pcb(make_board(40.0, 30.0, body)));
        CHECK(rep.counts.silkscreen_hazards == 0);
    }

    // 2. Two reading directions: 0 & 90 pass; 0, 90 & 180 fail; opposite 0 & 180 fail.
    {
        std::string body =
            "  (gr_text \"A\" (at 10 10 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n"
            "  (gr_text \"B\" (at 20 10 90) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n";
        const auto rep = kr::audit_board_hygiene(kr::read_kicad_pcb(make_board(40.0, 30.0, body)));
        CHECK(rep.counts.silkscreen_hazards == 0);
    }
    {
        std::string body =
            "  (gr_text \"A\" (at 10 10 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n"
            "  (gr_text \"B\" (at 20 10 90) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n"
            "  (gr_text \"C\" (at 30 10 180) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n";
        const auto rep = kr::audit_board_hygiene(kr::read_kicad_pcb(make_board(40.0, 30.0, body)));
        REQUIRE(rep.counts.silkscreen_hazards == 1);
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("3 reading directions"));
    }
    {
        std::string body =
            "  (gr_text \"A\" (at 10 10 0) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n"
            "  (gr_text \"B\" (at 20 10 180) (layer \"F.SilkS\") (effects (font (size 1 1) (thickness 0.15))))\n";
        const auto rep = kr::audit_board_hygiene(kr::read_kicad_pcb(make_board(40.0, 30.0, body)));
        REQUIRE(rep.counts.silkscreen_hazards == 1);
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("opposite reading directions"));
    }

    // 3. Board name and revision readability line in JSON and HTML.
    {
        // Unreadable: title_block has name & rev, no gr_text on silkscreen.
        const auto u = kr::run_unified_board_audit(kr::read_kicad_pcb(make_board(40.0, 30.0, "", "SensorBoard", "Rev B")));
        CHECK_FALSE(u.board_audit.hygiene.board_id.title_readable);
        CHECK_FALSE(u.board_audit.hygiene.board_id.revision_readable);
        CHECK_THAT(u.board_audit.hygiene.board_id.summary, ContainsSubstring("SensorBoard"));
        CHECK_THAT(u.board_audit.hygiene.board_id.summary, ContainsSubstring("Rev B"));
        CHECK_THAT(kr::format_unified_audit_json(u), ContainsSubstring("\"board_id\":"));
        CHECK_THAT(kr::render_unified_audit_html(u), ContainsSubstring("Board identification:"));
    }
    {
        // Readable: board name and revision appear on F.SilkS in readable size and thickness outside any body.
        std::string body =
            "  (gr_text \"SensorBoard Rev B\" (at 20 25 0) (layer \"F.SilkS\") "
            "(effects (font (size 1.2 1.2) (thickness 0.18))))\n";
        const auto u = kr::run_unified_board_audit(kr::read_kicad_pcb(make_board(40.0, 30.0, body, "SensorBoard", "Rev B")));
        CHECK(u.board_audit.hygiene.board_id.title_readable);
        CHECK(u.board_audit.hygiene.board_id.revision_readable);
        CHECK(u.board_audit.hygiene.board_id.summary.empty());
        CHECK_THAT(kr::render_unified_audit_html(u), !ContainsSubstring("Board identification:"));
    }
}

TEST_CASE("designator_placement: F.SilkS respects unmoved 270-degree text to stay within two reading directions",
          "[designator_placement][item337]") {
    // Narrow board (9.5 mm wide) with mask blocks above and below R1001 so horizontal 0-deg text (~5.2 mm wide)
    // cannot fit anywhere around R1001, forcing vertical placement in the 2.2 mm corridor to its right.
    // Unmoved F.SilkS text at 270 deg must cause R1001 to choose 270 deg (not 90 deg), yielding 0 hazards.
    std::string body;
    body += make_part("R1001", "00000000-0000-4000-8000-000000000041", 4.5, 15.0, 0.0, "F", "0 0 180",
                      "", 1.0, 0.15, 1.5, 1.0);
    // Block space above and below R1001 up to x=6.2 mm, and block left side (x <= 3.0 mm).
    body += "  (gr_rect (start 0.5 0.5) (end 6.0 13.8) (stroke (width 0.15)) (fill solid) (layer \"F.Mask\"))\n";
    body += "  (gr_rect (start 0.5 16.2) (end 6.0 29.5) (stroke (width 0.15)) (fill solid) (layer \"F.Mask\"))\n";
    body += "  (gr_rect (start 0.5 13.8) (end 2.9 16.2) (stroke (width 0.15)) (fill solid) (layer \"F.Mask\"))\n";
    // Unmoved board text on F.SilkS at 270 deg, well clear of R1001's vertical corridor at x ~ 7.0 mm, y ~ 15.0 mm.
    body += "  (gr_text \"TOP\" (at 7.5 4.0 270) (layer \"F.SilkS\") "
            "(effects (font (size 1 1) (thickness 0.15))))\n";

    const std::string pcb_text = make_board(9.5, 30.0, body);
    std::vector<kr::PlacementMove> moved = {
        {"R1001", "00000000-0000-4000-8000-000000000041", 4500.0, 15000.0, 0.0, kr::PlacementSide::Front},
    };

    const kr::DesignatorPlacementResult res = kr::place_reference_designators(pcb_text, moved);
    REQUIRE(res.ok);
    REQUIRE(res.report.placed_count == 1);
    CHECK(res.report.unplaced_count == 0);

    const kr::KiCadPcb after = kr::read_kicad_pcb(res.pcb_text);
    CHECK(extract_ref_angle_deg(after, "R1001") == Approx(270.0));

    const kr::HygieneAuditReport hy = kr::audit_board_hygiene(after);
    CHECK(hy.counts.silkscreen_hazards == 0);
}

TEST_CASE("board_audit: solid filled silkscreen polygons with thin border stroke pass; unfilled thin strokes fail",
          "[board_audit][designator_placement][item337]") {
    // 1. Standard KiCad solid pin-1 triangle with 0.05 mm border stroke must not trigger silkscreen_hazards.
    {
        const std::string pin1_tri =
            "    (fp_poly (pts (xy -2.2 -1.2) (xy -1.7 -1.2) (xy -1.95 -0.7)) "
            "(stroke (width 0.05)) (fill solid) (layer \"F.SilkS\"))\n";
        std::string body = make_part("U1", "00000000-0000-4000-8000-000000000051", 15.0, 15.0, 0.0, "F",
                                     "0 -2.5 0", "", 1.0, 0.15, 1.5, 1.0, false, pin1_tri);
        const auto rep = kr::audit_board_hygiene(kr::read_kicad_pcb(make_board(40.0, 30.0, body)));
        CHECK(rep.counts.silkscreen_hazards == 0);
    }

    // 2. Unfilled polygon with 0.08 mm stroke must still report a silkscreen line-width hazard.
    {
        const std::string thin_outline =
            "    (fp_poly (pts (xy -2.2 -1.2) (xy -1.7 -1.2) (xy -1.95 -0.7)) "
            "(stroke (width 0.08)) (fill none) (layer \"F.SilkS\"))\n";
        std::string body = make_part("U2", "00000000-0000-4000-8000-000000000052", 15.0, 15.0, 0.0, "F",
                                     "0 -2.5 0", "", 1.0, 0.15, 1.5, 1.0, false, thin_outline);
        const auto rep = kr::audit_board_hygiene(kr::read_kicad_pcb(make_board(40.0, 30.0, body)));
        REQUIRE(rep.counts.silkscreen_hazards == 1);
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("U2:fp_poly line width"));
    }
}
