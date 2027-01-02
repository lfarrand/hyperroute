// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/silkscreen_place.hpp"

#include "kr/cli.hpp"
#include "kr/semantic_silkscreen.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
using namespace kr;
using Catch::Approx;

std::string make_board_text(const std::string& body, const std::string& size_xy = "45 35",
                            const std::string& setup = {}) {
    return R"((kicad_pcb (version 20260206) (generator "test")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (5 "F.SilkS" user "F.Silkscreen")
    (7 "B.SilkS" user "B.Silkscreen")
    (9 "F.Mask" user)
    (11 "B.Mask" user)
    (25 "Edge.Cuts" user)
    (29 "B.CrtYd" user)
    (31 "F.CrtYd" user)
    (33 "B.Fab" user)
    (35 "F.Fab" user)
  )
  (net 0 "")
  (net 1 "VCC")
  (net 2 "GND")
  (net 3 "SIG")
  )" + setup + R"(
  (gr_rect (start 0 0) (end )" + size_xy + R"()
    (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)" + body + "\n)\n";
}

std::string smd_0603(const std::string& ref, const std::string& pos_rot,
                     const std::string& ref_at = "0 0 0", const std::string& side = "F",
                     const std::string& font = "(size 1 1) (thickness 0.15)",
                     const std::string& extra_ref_flags = {},
                     bool legacy_fp_text = false) {
    const std::string cu = side + ".Cu";
    const std::string mask = side + ".Mask";
    const std::string silk = side + ".SilkS";
    const std::string crtyd = side + ".CrtYd";
    const std::string fab = side + ".Fab";
    const std::string justify = (side == "B") ? " (justify mirror)" : "";
    std::ostringstream os;
    os << "  (footprint \"R_0603\" (layer \"" << cu << "\") (at " << pos_rot << ")\n";
    if (legacy_fp_text) {
        os << "    (fp_text reference \"" << ref << "\" (at " << ref_at << ") (layer \"" << silk << "\") "
           << extra_ref_flags << " (effects (font " << font << ")" << justify << "))\n";
    } else {
        os << "    (property \"Reference\" \"" << ref << "\" (at " << ref_at << ") (layer \"" << silk << "\") "
           << extra_ref_flags << " (effects (font " << font << ")" << justify << "))\n";
    }
    os << "    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (stroke (width 0.05) (type default)) (fill no) (layer \""
       << fab << "\"))\n"
       << "    (fp_rect (start -1.45 -0.75) (end 1.45 0.75) (stroke (width 0.05) (type default)) (fill no) (layer \""
       << crtyd << "\"))\n"
       << "    (pad \"1\" smd roundrect (at -0.8 0) (size 0.8 0.9) (layers \"" << cu << "\" \"" << mask
       << "\") (roundrect_rratio 0.25) (net 1 \"VCC\"))\n"
       << "    (pad \"2\" smd roundrect (at 0.8 0) (size 0.8 0.9) (layers \"" << cu << "\" \"" << mask
       << "\") (roundrect_rratio 0.25) (net 2 \"GND\"))\n"
       << "  )\n";
    return os.str();
}

std::string make_dense_smd_board() {
    std::ostringstream os;
    // 4x5 dense SMD resistor/capacitor array with clipped RefDes centered over pads/bodies.
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 5; ++col) {
            const int idx = row * 5 + col + 1;
            const double x = 6.0 + col * 4.2;
            const double y = 6.0 + row * 3.4;
            os << smd_0603("R" + std::to_string(idx),
                           std::to_string(x) + " " + std::to_string(y),
                           "0 0 180");
        }
    }
    // Add QFN16 with exposed pad, pin-1 silkscreen dot, and copper tracks/vias.
    os << R"(
  (footprint "QFN-16" (layer "F.Cu") (at 33 14)
    (property "Reference" "U1" (at 0 0 180) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (fp_rect (start -2.0 -2.0) (end 2.0 2.0) (stroke (width 0.1) (type default)) (fill no) (layer "F.Fab"))
    (fp_rect (start -2.75 -2.75) (end 2.75 2.75) (stroke (width 0.05) (type default)) (fill no) (layer "F.CrtYd"))
    (fp_circle (center -2.6 -2.6) (end -2.4 -2.6) (stroke (width 0.15) (type default)) (fill solid) (layer "F.SilkS"))
    (pad "EP" smd rect (at 0 0) (size 2.0 2.0) (layers "F.Cu" "F.Mask") (net 2 "GND"))
)";
    for (int i = 0; i < 4; ++i) {
        const double off = -0.9 + i * 0.6;
        os << "    (pad \"" << (1 + i) << "\" smd rect (at -2.0 " << off
           << ") (size 0.7 0.3) (layers \"F.Cu\" \"F.Mask\") (net 3 \"SIG\"))\n";
        os << "    (pad \"" << (5 + i) << "\" smd rect (at " << off
           << " 2.0) (size 0.3 0.7) (layers \"F.Cu\" \"F.Mask\") (net 3 \"SIG\"))\n";
        os << "    (pad \"" << (9 + i) << "\" smd rect (at 2.0 " << -off
           << ") (size 0.7 0.3) (layers \"F.Cu\" \"F.Mask\") (net 3 \"SIG\"))\n";
        os << "    (pad \"" << (13 + i) << "\" smd rect (at " << -off
           << " -2.0) (size 0.3 0.7) (layers \"F.Cu\" \"F.Mask\") (net 3 \"SIG\"))\n";
    }
    os << R"(  )
  (segment (start 6.8 6) (end 10.2 6) (width 0.25) (layer "F.Cu") (net 1))
  (arc (start 10.2 6) (mid 11.0 6.5) (end 11.0 7.5) (width 0.25) (layer "F.Cu") (net 1))
  (via (at 28 14) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
  (zone (net 2) (net_name "GND") (layer "B.Cu")
    (polygon (pts (xy 1 1) (xy 44 1) (xy 44 34) (xy 1 34)))
  )
)";
    return make_board_text(os.str());
}

}  // namespace

TEST_CASE("Dense SMD array achieves >=95% readable names with zero copper/polarity mutations",
          "[silkscreen_place]") {
    const std::string raw = make_dense_smd_board();
    const KiCadPcb orig = read_kicad_pcb(raw, UnknownBoardToken::Preserve);

    const auto res = optimize_silkscreen_placement(orig);
    REQUIRE(res.ok);
    CHECK(res.report.zero_copper_mutations);
    CHECK(res.report.gate_passed);
    CHECK(res.report.before.total_count == 21);
    CHECK(res.report.before.readable_count == 0);
    CHECK(res.report.before.clipped_count > 0);
    CHECK(res.report.after.total_count == 21);
    CHECK(res.report.after.readable_pct >= 95.0);
    CHECK(res.report.after.clipped_count == 0);
    CHECK(res.report.after.overlap_count == 0);
    CHECK(res.report.after.outside_board_count == 0);
    CHECK(res.report.moved_count == 21);
    CHECK(res.report.pin1_markers_protected >= 1);

    std::string reason;
    CHECK(verify_zero_copper_and_polarity_mutations(orig, res.pcb, &reason));
    INFO(reason);

    // JSON and text summaries contain all required metrics.
    const std::string json = res.report.to_json();
    CHECK(json.find("\"readable_count\":") != std::string::npos);
    CHECK(json.find("\"total_count\":21") != std::string::npos);
    CHECK(json.find("\"readable_pct\":") != std::string::npos);
    CHECK(json.find("\"clipped_count\":0") != std::string::npos);
    CHECK(json.find("\"overlap_count\":0") != std::string::npos);
    CHECK(json.find("\"outside_board_count\":0") != std::string::npos);
    CHECK(json.find("\"max_centroid_distance_mm\":") != std::string::npos);
    CHECK(json.find("\"moved_count\":") != std::string::npos);
    CHECK(json.find("\"shrunk_count\":") != std::string::npos);
    CHECK(json.find("\"before\":{") != std::string::npos);
    CHECK(json.find("\"after\":{") != std::string::npos);
    CHECK(res.report.to_text_summary().find("gate=PASS") != std::string::npos);
}

TEST_CASE("Mixed THT/SMD with mounting holes and untented vias stays clear", "[silkscreen_place]") {
    std::ostringstream os;
    os << smd_0603("R1", "10 10", "0 0 0")
       << smd_0603("C1", "16 10", "0 0 0")
       << R"(
  (footprint "PinHeader_1x04" (layer "F.Cu") (at 24 12)
    (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (fp_rect (start -1.27 -1.27) (end 1.27 8.89) (stroke (width 0.1) (type default)) (fill no) (layer "F.Fab"))
    (pad "1" thru_hole rect (at 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 1 "VCC"))
    (pad "2" thru_hole oval (at 0 2.54) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 2 "GND"))
    (pad "3" thru_hole oval (at 0 5.08) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 3 "SIG"))
    (pad "4" thru_hole oval (at 0 7.62) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 2 "GND"))
  )
  (footprint "MountingHole_3.2mm" (layer "F.Cu") (at 10 6.5)
    (property "Reference" "H1" (at 0 0 0) (layer "F.SilkS") (hide yes) (effects (font (size 1 1) (thickness 0.15))))
    (pad "" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
  )
  (via (at 10 12.2) (size 0.9) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
)";
    const auto res = optimize_silkscreen_placement(make_board_text(os.str()));
    REQUIRE(res.ok);
    CHECK(res.report.gate_passed);
    CHECK(res.report.hidden_skipped_count == 1);
    CHECK(res.report.after.total_count == 3);
    CHECK(res.report.after.readable_count == 3);
    CHECK(res.report.after.clipped_count == 0);
    CHECK(res.report.after.overlap_count == 0);
    CHECK(res.report.after.outside_board_count == 0);
    CHECK(res.report.zero_copper_mutations);
}

TEST_CASE("Rotated footprints (0, 45, 90, 180, 270 deg) place upright and survive readback",
          "[silkscreen_place]") {
    std::ostringstream os;
    const std::vector<int> angles = {0, 45, 90, 180, 270};
    for (std::size_t i = 0; i < angles.size(); ++i) {
        const double x = 7.0 + static_cast<double>(i) * 7.5;
        os << smd_0603("R" + std::to_string(i + 1),
                       std::to_string(x) + " 14 " + std::to_string(angles[i]),
                       "0 0 " + std::to_string((angles[i] + 180) % 360));
    }
    const auto res = optimize_silkscreen_placement(make_board_text(os.str()));
    REQUIRE(res.ok);
    CHECK(res.report.gate_passed);
    CHECK(res.report.after.readable_count == 5);
    CHECK(res.report.after.non_upright_count == 0);
    for (const auto& entry : res.report.entries) {
        CAPTURE(entry.ref, entry.after_angle_deg);
        CHECK((entry.after_angle_deg == Approx(0.0) || entry.after_angle_deg == Approx(90.0)));
        CHECK(entry.readable_after);
    }
    // Re-evaluating the serialized output independently must match 100%.
    const auto check = evaluate_silkscreen_legibility(res.pcb);
    CHECK(check.readable_count == 5);
    CHECK(check.clipped_count == 0);
    CHECK(check.overlap_count == 0);
    CHECK(check.non_upright_count == 0);
}

TEST_CASE("Back-side B.SilkS mirrored text avoids B.Mask and ignores front-only obstacles",
          "[silkscreen_place]") {
    std::ostringstream os;
    // Back-side SMD resistor at (15, 15), rotated 45 deg, missing mirror & upside down.
    os << R"(
  (footprint "R_0603" (layer "B.Cu") (at 15 15 45)
    (property "Reference" "R99" (at 0 0 225) (layer "B.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (stroke (width 0.05) (type default)) (fill no) (layer "B.Fab"))
    (fp_rect (start -1.45 -0.75) (end 1.45 0.75) (stroke (width 0.05) (type default)) (fill no) (layer "B.CrtYd"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "B.Cu" "B.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "B.Cu" "B.Mask") (net 2 "GND"))
  )
  (gr_rect (start 12 11.5) (end 18 13.5) (fill yes) (layer "B.Mask"))
  (gr_rect (start 12 16.5) (end 18 18.5) (fill yes) (layer "F.Mask"))
)";
    const auto res = optimize_silkscreen_placement(make_board_text(os.str()));
    REQUIRE(res.ok);
    CHECK(res.report.gate_passed);
    REQUIRE(res.report.entries.size() == 1);
    CHECK(res.report.entries[0].layer == "B.SilkS");
    CHECK(res.report.entries[0].readable_after);
    // Must enforce (justify mirror) on B.SilkS.
    CHECK(res.pcb_text.find("(justify mirror)") != std::string::npos);
    // B.Mask blocks north, while F.Mask south must NOT block B.SilkS.
    CHECK(res.report.entries[0].after_anchor_um.y > 15000.0);
}

TEST_CASE("Fab-tier minimum font and stroke floor is enforced and controlled shrink works",
          "[silkscreen_place]") {
    // Compact board where 1.2 mm text (ink height ~1.35 mm) cannot fit in the 1.15 mm
    // vertical strip between top edge clearance (y=0.25) and pad mask clearance (y=1.40),
    // forcing controlled shrink strictly >= 0.8 mm / 0.15 mm.
    // A second undersized 0.4 mm / 0.08 mm RefDes must be upgraded to the fab-tier floor.
    std::ostringstream os;
    os << smd_0603("R1", "2.6 2.0", "0 0 0", "F", "(size 1.2 1.2) (thickness 0.15)")
       << smd_0603("R2", "6.2 2.0", "0 0 0", "F", "(size 0.4 0.4) (thickness 0.08)");

    SilkscreenPlaceOptions opts;
    opts.preferred_height_mm = 1.0;
    opts.min_height_mm = 0.8;
    opts.min_width_mm = 0.8;
    opts.min_stroke_mm = 0.15;
    opts.allow_vertical = false;

    const auto res = optimize_silkscreen_placement(make_board_text(os.str(), "8.8 3.1"), opts);
    REQUIRE(res.ok);
    CHECK(res.report.gate_passed);
    CHECK(res.report.after.undersized_count == 0);
    CHECK(res.report.shrunk_count >= 1);
    for (const auto& e : res.report.entries) {
        CHECK(e.after_height_mm >= opts.min_height_mm - 1e-6);
        CHECK(e.after_width_mm >= opts.min_width_mm - 1e-6);
        CHECK(e.after_stroke_mm >= opts.min_stroke_mm - 1e-6);
        CHECK(e.readable_after);
    }

    // Invalid option limits are rejected cleanly.
    SilkscreenPlaceOptions bad = opts;
    bad.min_height_mm = 1.5;
    const auto bad_res = optimize_silkscreen_placement(make_board_text(os.str()), bad);
    CHECK_FALSE(bad_res.ok);
    CHECK_FALSE(bad_res.errors.empty());
}

TEST_CASE("Pin-1 polarity markings and semantic silkscreen audit (197) are preserved verbatim",
          "[silkscreen_place]") {
    const std::string body = R"(
  (footprint "Package_SO:SOIC-8" (layer "F.Cu") (at 15 15)
    (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (fp_rect (start -2.0 -2.5) (end 2.0 2.5) (stroke (width 0.1) (type default)) (fill no) (layer "F.Fab"))
    (fp_rect (start -3.5 -3.0) (end 3.5 3.0) (stroke (width 0.05) (type default)) (fill no) (layer "F.CrtYd"))
    (fp_circle (center -3.8 -2.5) (end -3.55 -2.5) (stroke (width 0.15) (type default)) (fill solid) (layer "F.SilkS"))
    (pad "1" smd rect (at -2.7 -1.905) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 1 "VCC") (pinfunction "VCC"))
    (pad "2" smd rect (at -2.7 -0.635) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 3 "SIG"))
    (pad "3" smd rect (at -2.7 0.635) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 3 "SIG"))
    (pad "4" smd rect (at -2.7 1.905) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 2 "GND") (pinfunction "GND"))
    (pad "5" smd rect (at 2.7 1.905) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 3 "SIG"))
    (pad "6" smd rect (at 2.7 0.635) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 3 "SIG"))
    (pad "7" smd rect (at 2.7 -0.635) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 3 "SIG"))
    (pad "8" smd rect (at 2.7 -1.905) (size 1.5 0.6) (layers "F.Cu" "F.Mask") (net 1 "VCC"))
  )
  (footprint "Connector:PinHeader_1x02" (layer "F.Cu") (at 30 15)
    (property "Reference" "J1" (at 0 0 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (fp_rect (start -1.3 -1.3) (end 1.3 3.84) (stroke (width 0.1) (type default)) (fill no) (layer "F.Fab"))
    (pad "1" thru_hole rect (at 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 1 "VCC"))
    (pad "2" thru_hole oval (at 0 2.54) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 2 "GND"))
  )
  (gr_text "+" (at 27.5 15) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
  (gr_text "GND" (at 26.8 17.54) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
)";
    const KiCadPcb orig = read_kicad_pcb(make_board_text(body), UnknownBoardToken::Preserve);
    const auto sem_before = audit_semantic_silkscreen(orig);
    REQUIRE(sem_before.passed());

    const auto res = optimize_silkscreen_placement(orig);
    REQUIRE(res.ok);
    CHECK(res.report.gate_passed);
    CHECK(res.report.zero_copper_mutations);
    CHECK(res.report.after.readable_count == 2);
    CHECK(res.report.after.overlap_count == 0);

    // Pin-1 circle and connector polarity text stay verbatim & semantic audit remains clean.
    CHECK(res.pcb_text.find("(fp_circle (center -3.8 -2.5)") != std::string::npos);
    CHECK(res.pcb_text.find("(gr_text \"+\" (at 27.5 15)") != std::string::npos);
    CHECK(res.pcb_text.find("(gr_text \"GND\" (at 26.8 17.54)") != std::string::npos);
    const auto sem_after = audit_semantic_silkscreen(res.pcb);
    CHECK(sem_after.passed());
}

TEST_CASE("Determinism: 1t == 4t produces byte-identical PCB and JSON report", "[silkscreen_place]") {
    const std::string raw = make_dense_smd_board();
    SilkscreenPlaceOptions opt1;
    opt1.threads = 1;
    SilkscreenPlaceOptions opt4;
    opt4.threads = 4;

    const auto r1 = optimize_silkscreen_placement(raw, opt1);
    const auto r4 = optimize_silkscreen_placement(raw, opt4);
    REQUIRE(r1.ok);
    REQUIRE(r4.ok);
    CHECK(r1.pcb_text == r4.pcb_text);
    CHECK(r1.report.to_json() == r4.report.to_json());
    CHECK(r1.report.to_text_summary() == r4.report.to_text_summary());
}

TEST_CASE("Locked RefDes stay verbatim, legacy fp_text works, and copper mutation guard catches tampering",
          "[silkscreen_place]") {
    std::ostringstream os;
    os << smd_0603("R1", "10 10", "0 -2.0 0", "F", "(size 1 1) (thickness 0.15)", "(locked yes)")
       << smd_0603("R2", "10 10", "0 0 0", "F", "(size 1 1) (thickness 0.15)", "", true);
    const KiCadPcb orig = read_kicad_pcb(make_board_text(os.str()), UnknownBoardToken::Preserve);
    const auto res = optimize_silkscreen_placement(orig);
    REQUIRE(res.ok);
    CHECK(res.report.locked_count == 1);
    CHECK(res.report.zero_copper_mutations);
    // Locked R1 stayed at its exact original offset while legacy fp_text R2 moved cleanly away.
    CHECK(res.pcb_text.find("(property \"Reference\" \"R1\" (at 0 -2.0 0)") != std::string::npos);
    CHECK(res.report.after.overlap_count == 0);

    // Tamper with a copper segment on a copy and verify the mutation guard rejects it.
    const std::string dense_raw = make_dense_smd_board();
    const KiCadPcb dense_before = read_kicad_pcb(dense_raw, UnknownBoardToken::Preserve);
    std::string tampered_raw = dense_raw;
    const auto pos = tampered_raw.find("(width 0.25)");
    REQUIRE(pos != std::string::npos);
    tampered_raw.replace(pos, 12, "(width 0.30)");
    const KiCadPcb dense_tampered = read_kicad_pcb(tampered_raw, UnknownBoardToken::Preserve);
    std::string reason;
    CHECK_FALSE(verify_zero_copper_and_polarity_mutations(dense_before, dense_tampered, &reason));
    CHECK(reason.find("segment") != std::string::npos);
}

TEST_CASE("CLI --place-silkscreen writes optimized board and JSON report deterministically",
          "[silkscreen_place][cli]") {
    const auto tmp = std::filesystem::temp_directory_path() / "kr_test_silkscreen_place_cli";
    std::filesystem::create_directories(tmp);
    const auto in_path = tmp / "input.kicad_pcb";
    const auto out1_path = tmp / "out1.kicad_pcb";
    const auto out4_path = tmp / "out4.kicad_pcb";
    const auto rep1_path = tmp / "rep1.json";
    const auto rep4_path = tmp / "rep4.json";

    {
        std::ofstream f(in_path, std::ios::binary);
        f << make_dense_smd_board();
    }

    auto read_all = [](const std::filesystem::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    };

    std::ostringstream out1, err1, out4, err4;
    const int rc1 = run_cli(
        {"--pcb-in", in_path.string(), "--place-silkscreen",
         "--pcb-out", out1_path.string(), "--report", rep1_path.string(), "--threads", "1"},
        out1, err1);
    const int rc4 = run_cli(
        {"--pcb-in", in_path.string(), "--place-silkscreen",
         "--pcb-out", out4_path.string(), "--report", rep4_path.string(), "--threads", "4"},
        out4, err4);

    CHECK(rc1 == kExitOk);
    CHECK(rc4 == kExitOk);
    CHECK(err1.str().empty());
    CHECK(err4.str().empty());
    CHECK(read_all(out1_path) == read_all(out4_path));
    CHECK(read_all(rep1_path) == read_all(rep4_path));
    CHECK(out1.str().find("gate=PASS") != std::string::npos);

    // Missing --pcb-in fails with kExitUsage.
    std::ostringstream out_bad, err_bad;
    CHECK(run_cli({"--place-silkscreen"}, out_bad, err_bad) == kExitUsage);

    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
}
