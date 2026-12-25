// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/bus_guidance.hpp"
#include "kr/cli.hpp"
#include "kr/input_referee.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/placement_io.hpp"

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    TempDir() {
        static std::atomic<unsigned long long> counter{0};
        const auto stamp = static_cast<unsigned long long>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        path = fs::temp_directory_path() /
               ("kr_test_referee_" + std::to_string(stamp) + "_" + std::to_string(++counter));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream os(p, std::ios::binary);
        os << content;
        return p.string();
    }
};

std::string read_all(const std::string& p) {
    std::ifstream is(p, std::ios::binary);
    std::ostringstream ss;
    ss << is.rdbuf();
    return ss.str();
}

std::string replace_once(std::string text, const std::string& from, const std::string& to) {
    const std::size_t pos = text.find(from);
    REQUIRE(pos != std::string::npos);
    text.replace(pos, from.size(), to);
    return text;
}

// Clean 4-layer board with:
// - 40x30 mm outline and a 4x4 mm interior cutout
// - J1: locked 2-pin connector with oval drill + circular drill + drill offset + roundrect pad
// - U1: unlocked 3-pad asymmetric L-shaped SMD IC on F.Cu + paste-only non-copper stencil aperture + duplicate MP pads
// - R1, R2: unlocked 2-pad SMD resistors (identical footprints for Item 125 part swap)
// - H1: NPTH mounting hole (single drilled pad)
std::string make_reference_board(bool board_top_only = false, bool u1_top_only = false) {
    std::ostringstream os;
    os << R"((kicad_pcb
	(version 20260206)
	(generator "pcbnew")
	(generator_version "10.0")
	(general
		(thickness 1.6)
	)
	(paper "A4")
)";
    if (board_top_only) {
        os << "\t(property \"assembly_side\" \"top-only\")\n";
    }
    os << R"(	(layers
		(0 "F.Cu" signal)
		(4 "In1.Cu" power)
		(6 "In2.Cu" power)
		(2 "B.Cu" signal)
		(11 "B.Paste" user)
		(9 "F.Paste" user)
		(13 "B.SilkS" user)
		(15 "F.SilkS" user)
		(25 "Edge.Cuts" user)
		(21 "B.CrtYd" user)
		(23 "F.CrtYd" user)
	)
	(net 0 "")
	(net 1 "SIG_A")
	(net 2 "SIG_B")
	(net 3 "GND")
	(gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
	(gr_rect (start 32 22) (end 36 26) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
	(footprint "Connector:J_2Pin"
		(layer "F.Cu")
		(uuid "00000000-0000-0000-0000-000000000001")
		(at 5 10 0)
		(locked yes)
		(property "Reference" "J1")
		(property "Value" "CONN_2")
		(fp_rect (start -2 -3) (end 2 3) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" thru_hole oval (at 0 -1.27 0) (size 1.6 2.2) (drill oval 0.6 1.2) (layers "*.Cu" "*.Mask") (net 1 "SIG_A"))
		(pad "2" thru_hole roundrect (at 0 1.27 0) (size 1.8 1.8) (drill 0.8 (offset 0.15 0)) (roundrect_rratio 0.25) (layers "*.Cu" "*.Mask") (net 2 "SIG_B"))
	)
	(footprint "Package_SOT:SOT-23-3"
		(layer "F.Cu")
		(uuid "00000000-0000-0000-0000-000000000002")
		(at 15 10 0)
		(property "Reference" "U1")
		(property "Value" "IC1")
)";
    if (u1_top_only) {
        os << "\t\t(property \"top_only\" \"yes\")\n";
    }
    os << R"(		(fp_rect (start -2.5 -2.5) (end 2.5 2.5) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" smd roundrect (at -1.2 -1.0 0) (size 0.8 0.6) (roundrect_rratio 0.25) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "SIG_A"))
		(pad "2" smd rect (at -1.2 1.0 0) (size 0.8 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "SIG_B"))
		(pad "3" smd rect (at 1.4 0.3 0) (size 0.8 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "GND"))
		(pad "MP" smd rect (at 0 -1.8 0) (size 0.5 0.4) (layers "F.Cu" "F.Mask") (net 3 "GND"))
		(pad "MP" smd rect (at 0 1.8 0) (size 0.5 0.4) (layers "F.Cu" "F.Mask") (net 3 "GND"))
		(pad "" smd rect (at 0 0 0) (size 0.6 0.6) (layers "F.Paste"))
	)
	(footprint "Resistor_SMD:R_0603"
		(layer "F.Cu")
		(uuid "00000000-0000-0000-0000-000000000003")
		(at 24 8 0)
		(property "Reference" "R1")
		(property "Value" "10k")
		(fp_rect (start -1.5 -1.0) (end 1.5 1.0) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" smd rect (at -0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "SIG_A"))
		(pad "2" smd rect (at 0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "GND"))
	)
	(footprint "Resistor_SMD:R_0603"
		(layer "F.Cu")
		(uuid "00000000-0000-0000-0000-000000000004")
		(at 24 14 0)
		(property "Reference" "R2")
		(property "Value" "10k")
		(fp_rect (start -1.5 -1.0) (end 1.5 1.0) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" smd rect (at -0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "SIG_B"))
		(pad "2" smd rect (at 0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "GND"))
	)
	(footprint "MountingHole:MH_3.2mm"
		(layer "F.Cu")
		(uuid "00000000-0000-0000-0000-000000000005")
		(at 5 25 0)
		(property "Reference" "H1")
		(property "Value" "MH")
		(fp_circle (center 0 0) (end 2.2 0) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" np_thru_hole circle (at 0 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
	)
)
)";
    return os.str();
}

// Matching tiny 2-layer DSN + native .kicad_pcb pair for --autoroute / --plan CLI tests.
std::string make_small_dsn() {
    return R"((pcb small.dsn
  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "KiCad") (host_version "10.0.9"))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal))
    (layer B.Cu (type signal))
    (boundary (path pcb 0 0 0 20000 0 20000 -20000 0 -20000 0 0))
    (via "Via[0-1]_600:300_um")
    (rule (width 200) (clearance 200))
  )
  (placement
    (component "R_0603"
      (place R1 5000 -10000 front 0)
      (place R2 15000 -10000 front 0)
    )
  )
  (library
    (image "R_0603"
      (pin "Rect_800x900" 1 -800 0)
      (pin "Rect_800x900" 2 800 0)
    )
    (padstack "Rect_800x900"
      (shape (rect F.Cu -400 -450 400 450))
      (attach off)
    )
    (padstack "Via[0-1]_600:300_um"
      (shape (circle F.Cu 600))
      (shape (circle B.Cu 600))
      (attach off)
    )
  )
  (network
    (net "N1" (pins R1-1 R2-1))
    (net "N2" (pins R1-2 R2-2))
    (class kicad_default "N1" "N2"
      (circuit (use_via "Via[0-1]_600:300_um"))
      (rule (width 200) (clearance 200))
    )
  )
  (wiring)
)
)";
}

std::string make_small_pcb() {
    return R"((kicad_pcb
	(version 20260206)
	(generator "pcbnew")
	(generator_version "10.0")
	(general (thickness 1.6))
	(paper "A4")
	(layers
		(0 "F.Cu" signal)
		(2 "B.Cu" signal)
		(25 "Edge.Cuts" user)
		(21 "B.CrtYd" user)
		(23 "F.CrtYd" user)
	)
	(net 0 "")
	(net 1 "N1")
	(net 2 "N2")
	(gr_rect (start 0 0) (end 20 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
	(footprint "Resistor_SMD:R_0603"
		(layer "F.Cu")
		(uuid "10000000-0000-0000-0000-000000000001")
		(at 5 10 0)
		(locked yes)
		(property "Reference" "R1")
		(property "Value" "10k")
		(fp_rect (start -1.5 -1.0) (end 1.5 1.0) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" smd rect (at -0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Mask") (net 1 "N1"))
		(pad "2" smd rect (at 0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Mask") (net 2 "N2"))
	)
	(footprint "Resistor_SMD:R_0603"
		(layer "F.Cu")
		(uuid "10000000-0000-0000-0000-000000000002")
		(at 15 10 0)
		(property "Reference" "R2")
		(property "Value" "10k")
		(fp_rect (start -1.5 -1.0) (end 1.5 1.0) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" smd rect (at -0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Mask") (net 1 "N1"))
		(pad "2" smd rect (at 0.8 0 0) (size 0.8 0.9) (layers "F.Cu" "F.Mask") (net 2 "N2"))
	)
)
)";
}

}  // namespace

TEST_CASE("input referee: clean placed and routed board passes", "[input_referee]") {
    const std::string ref_text = make_reference_board();

    // Move and rotate unlocked U1 and R1 cleanly, plus add routed copper tracks.
    std::vector<kr::PlacementMove> moves = {
        {"U1", "", 16000.0, 18000.0, 90.0, kr::PlacementSide::Front},
        // Touching courtyard edge: R2 is at y=14 (y in [13, 15]), put R1 at y=12 (y in [11, 13]).
        {"R1", "", 24000.0, 12000.0, 180.0, kr::PlacementSide::Front},
    };
    const auto moved = kr::apply_placement_moves_to_pcb_text(ref_text, moves);
    REQUIRE(moved.ok);

    // Add a routed copper segment and drop the paste-only non-copper aperture (must be ignored).
    std::string routed = replace_once(
        moved.pcb_text,
        "\t\t(pad \"\" smd rect (at 0 0 90) (size 0.6 0.6) (layers \"F.Paste\"))\n",
        "");
    const std::size_t close_pos = routed.rfind(')');
    REQUIRE(close_pos != std::string::npos);
    routed.insert(close_pos,
                  "\t(segment (start 5 8.73) (end 15 10) (width 0.25) (layer \"F.Cu\") (net 1))\n");

    const auto rep = kr::verify_board_text_against_input_text(ref_text, routed);
    INFO(rep.to_json());
    CHECK(rep.passed);
    CHECK(rep.violations.empty());
    CHECK(rep.components_checked == 5);
    CHECK(rep.copper_pads_checked == 12);
    CHECK(rep.to_json().find("\"schema_version\": 1") != std::string::npos);
    CHECK(rep.to_json().find("\"passed\": true") != std::string::npos);
}

TEST_CASE("input referee: component set and copper layer count checks", "[input_referee]") {
    const std::string ref_text = make_reference_board();

    SECTION("changed copper layer count fails") {
        const std::string cand = replace_once(ref_text, "\t\t(6 \"In2.Cu\" power)\n", "");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeCopperLayerCount));
    }

    SECTION("missing component fails") {
        const std::size_t start = ref_text.find("\t(footprint \"MountingHole:MH_3.2mm\"");
        const std::size_t end = ref_text.find("\n)\n", start);
        REQUIRE(start != std::string::npos);
        REQUIRE(end != std::string::npos);
        std::string cand = ref_text;
        cand.erase(start, end - start);
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeComponentMissing));
    }

    SECTION("extra component fails") {
        std::string cand = ref_text;
        const std::size_t pos = cand.rfind(')');
        cand.insert(pos,
                    "\t(footprint \"Resistor_SMD:R_0603\" (layer \"F.Cu\") (at 30 5 0)\n"
                    "\t\t(property \"Reference\" \"R99\") (property \"Value\" \"1k\")\n"
                    "\t\t(fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))\n"
                    "\t\t(pad \"1\" smd rect (at 0 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 3 \"GND\"))\n"
                    "\t)\n");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeComponentExtra));
    }

    SECTION("duplicate reference fails") {
        const std::string cand = replace_once(ref_text, "(property \"Reference\" \"R2\")",
                                              "(property \"Reference\" \"R1\")");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeDuplicateReference));
        CHECK(rep.has_code(kr::kRefCodeComponentMissing));
    }
}

TEST_CASE("input referee: pad deletion, mirroring, side flip, local shift, drill and corner radius",
          "[input_referee]") {
    const std::string ref_text = make_reference_board();

    SECTION("deleted copper pad fails") {
        const std::string cand = replace_once(
            ref_text,
            "\t\t(pad \"3\" smd rect (at 1.4 0.3 0) (size 0.8 0.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 3 \"GND\"))\n",
            "");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodePadMissing));
    }

    SECTION("extra copper pad fails") {
        const std::string cand = replace_once(
            ref_text,
            "\t\t(pad \"3\" smd rect (at 1.4 0.3 0) (size 0.8 0.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 3 \"GND\"))\n",
            "\t\t(pad \"3\" smd rect (at 1.4 0.3 0) (size 0.8 0.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 3 \"GND\"))\n"
            "\t\t(pad \"4\" smd rect (at 1.4 -0.9 0) (size 0.8 0.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 3 \"GND\"))\n");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodePadExtra));
    }

    SECTION("mirrored footprint on same side (det = -1) fails") {
        // Mirror U1 across local Y axis while staying on F.Cu.
        std::string cand = ref_text;
        cand = replace_once(cand, "(pad \"1\" smd roundrect (at -1.2 -1.0 0)",
                            "(pad \"1\" smd roundrect (at -1.2 1.0 0)");
        cand = replace_once(cand, "(pad \"2\" smd rect (at -1.2 1.0 0)",
                            "(pad \"2\" smd rect (at -1.2 -1.0 0)");
        cand = replace_once(cand, "(pad \"3\" smd rect (at 1.4 0.3 0)",
                            "(pad \"3\" smd rect (at 1.4 -0.3 0)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeFootprintMirrored));
    }

    SECTION("legal side flip F.Cu -> B.Cu passes, but top-only forbids it") {
        const auto flipped = kr::apply_placement_moves_to_pcb_text(
            ref_text, {{"U1", "", 15000.0, 10000.0, 90.0, kr::PlacementSide::Back}});
        REQUIRE(flipped.ok);

        const auto ok_rep = kr::verify_board_text_against_input_text(ref_text, flipped.pcb_text);
        INFO(ok_rep.to_json());
        CHECK(ok_rep.passed);

        // Forbidden when options.top_only is set.
        kr::InputRefereeOptions top_opt;
        top_opt.top_only = true;
        const auto opt_fail = kr::verify_board_text_against_input_text(ref_text, flipped.pcb_text, top_opt);
        CHECK_FALSE(opt_fail.passed);
        CHECK(opt_fail.has_code(kr::kRefCodeAssemblySideViolation));

        // Forbidden when board property declares top-only.
        const std::string board_top_ref = make_reference_board(/*board_top_only=*/true, false);
        const auto board_prop_fail = kr::verify_board_text_against_input_text(board_top_ref, flipped.pcb_text);
        CHECK_FALSE(board_prop_fail.passed);
        CHECK(board_prop_fail.has_code(kr::kRefCodeAssemblySideViolation));

        // Forbidden when footprint property declares top-only.
        const std::string fp_top_ref = make_reference_board(false, /*u1_top_only=*/true);
        const auto fp_prop_fail = kr::verify_board_text_against_input_text(fp_top_ref, flipped.pcb_text);
        CHECK_FALSE(fp_prop_fail.passed);
        CHECK(fp_prop_fail.has_code(kr::kRefCodeAssemblySideViolation));
    }

    SECTION("20 um shifted local pad fails") {
        const std::string cand = replace_once(
            ref_text, "(pad \"3\" smd rect (at 1.4 0.3 0)", "(pad \"3\" smd rect (at 1.42 0.3 0)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodePadPoseMismatch));
    }

    SECTION("rotated oval drill fails") {
        const std::string cand = replace_once(ref_text, "(drill oval 0.6 1.2)", "(drill oval 1.2 0.6)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodePadDrill));
    }

    SECTION("rotated-pad drill offset drift fails") {
        const std::string cand = replace_once(
            ref_text,
            "(pad \"2\" thru_hole roundrect (at 0 1.27 0) (size 1.8 1.8) (drill 0.8 (offset 0.15 0))",
            "(pad \"2\" thru_hole roundrect (at 0 1.27 90) (size 1.8 1.8) (drill 0.8 (offset 0.15 0))");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodePadDrill));
    }

    SECTION("roundrect corner-radius drift fails") {
        const std::string cand = replace_once(ref_text, "(roundrect_rratio 0.25)", "(roundrect_rratio 0.10)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodePadCornerRadius));
    }

    SECTION("pad shape, size, plating, and copper layer mask drift fail") {
        const auto shape_rep = kr::verify_board_text_against_input_text(
            ref_text, replace_once(ref_text, "(pad \"2\" smd rect (at -1.2 1.0 0)", "(pad \"2\" smd oval (at -1.2 1.0 0)"));
        CHECK_FALSE(shape_rep.passed);
        CHECK(shape_rep.has_code(kr::kRefCodePadShape));

        const auto size_rep = kr::verify_board_text_against_input_text(
            ref_text, replace_once(ref_text, "(pad \"2\" smd rect (at -1.2 1.0 0) (size 0.8 0.6)",
                                   "(pad \"2\" smd rect (at -1.2 1.0 0) (size 0.9 0.6)"));
        CHECK_FALSE(size_rep.passed);
        CHECK(size_rep.has_code(kr::kRefCodePadSize));

        const auto plating_rep = kr::verify_board_text_against_input_text(
            ref_text, replace_once(ref_text, "(pad \"1\" thru_hole oval", "(pad \"1\" np_thru_hole oval"));
        CHECK_FALSE(plating_rep.passed);
        CHECK(plating_rep.has_code(kr::kRefCodePadPlating));

        const auto layer_rep = kr::verify_board_text_against_input_text(
            ref_text, replace_once(ref_text,
                                   "(pad \"2\" smd rect (at -1.2 1.0 0) (size 0.8 0.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\")",
                                   "(pad \"2\" smd rect (at -1.2 1.0 0) (size 0.8 0.6) (layers \"B.Cu\" \"B.Paste\" \"B.Mask\")"));
        CHECK_FALSE(layer_rep.passed);
        CHECK(layer_rep.has_code(kr::kRefCodePadLayers));
    }
}

TEST_CASE("input referee: courtyard deletion, shrink, and positive-area overlap", "[input_referee]") {
    const std::string ref_text = make_reference_board();

    SECTION("deleted courtyard fails") {
        const std::string cand = replace_once(
            ref_text,
            "\t\t(fp_rect (start -2.5 -2.5) (end 2.5 2.5) (stroke (width 0.05) (type solid)) (layer \"F.CrtYd\"))\n",
            "");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeCourtyardDeleted));
    }

    SECTION("shrunk courtyard fails") {
        const std::string cand = replace_once(
            ref_text,
            "(fp_rect (start -2.5 -2.5) (end 2.5 2.5) (stroke (width 0.05) (type solid)) (layer \"F.CrtYd\"))",
            "(fp_rect (start -2.0 -2.0) (end 2.0 2.0) (stroke (width 0.05) (type solid)) (layer \"F.CrtYd\"))");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeCourtyardShrunk));
    }

    SECTION("positive-area courtyard overlap fails") {
        // Move R1 onto R2 (R2 is at (24, 14) with 3x2 mm courtyard; R1 at (24, 13) overlaps by 3x1 mm).
        const auto moved = kr::apply_placement_moves_to_pcb_text(
            ref_text, {{"R1", "", 24000.0, 13000.0, 0.0, kr::PlacementSide::Front}});
        REQUIRE(moved.ok);
        const auto rep = kr::verify_board_text_against_input_text(ref_text, moved.pcb_text);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeCourtyardOverlap));
    }
}

TEST_CASE("input referee: locked component poses and outline/cutout preservation", "[input_referee]") {
    const std::string ref_text = make_reference_board();

    SECTION("locked connector moved > 10 um fails") {
        const std::string cand = replace_once(ref_text, "(at 5 10 0)\n\t\t(locked yes)",
                                              "(at 5.02 10 0)\n\t\t(locked yes)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeLockedPartMoved));
    }

    SECTION("locked connector rotated > 0.05 deg fails") {
        const std::string cand = replace_once(ref_text, "(at 5 10 0)\n\t\t(locked yes)",
                                              "(at 5 10 0.2)\n\t\t(locked yes)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeLockedPartMoved));
    }

    SECTION("locked connector within 10 um and 0.05 deg passes") {
        const std::string cand = replace_once(ref_text, "(at 5 10 0)\n\t\t(locked yes)",
                                              "(at 5.005 10 0.02)\n\t\t(locked yes)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK(rep.passed);
    }

    SECTION("altered board outline fails") {
        const std::string cand = replace_once(ref_text, "(gr_rect (start 0 0) (end 40 30)",
                                              "(gr_rect (start 0 0) (end 42 30)");
        const auto rep = kr::verify_board_text_against_input_text(ref_text, cand);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeOutlineChanged));
    }

    SECTION("altered or removed cutout fails") {
        const std::string resized = replace_once(ref_text, "(gr_rect (start 32 22) (end 36 26)",
                                                 "(gr_rect (start 32 22) (end 37 26)");
        const auto rep1 = kr::verify_board_text_against_input_text(ref_text, resized);
        CHECK_FALSE(rep1.passed);
        CHECK(rep1.has_code(kr::kRefCodeCutoutChanged));

        const std::string removed = replace_once(
            ref_text,
            "\t(gr_rect (start 32 22) (end 36 26) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n",
            "");
        const auto rep2 = kr::verify_board_text_against_input_text(ref_text, removed);
        CHECK_FALSE(rep2.passed);
        CHECK(rep2.has_code(kr::kRefCodeCutoutChanged));
    }
}

TEST_CASE("input referee: netlist partition and Item 70 / Item 125 ECO swaps", "[input_referee]") {
    const std::string ref_text = make_reference_board();

    // Swap U1 pad 1 (SIG_A) and pad 2 (SIG_B).
    kr::PinSwapPlan plan;
    plan.schema_version = 1;
    plan.swaps.push_back({"U1_IO", "U1", "1", "SIG_A", "SIG_B", "2", "SIG_B", "SIG_A", 0.0, 1, 0});
    plan.final_assignments.push_back({"U1", "1", "SIG_A", "SIG_B"});
    plan.final_assignments.push_back({"U1", "2", "SIG_B", "SIG_A"});
    const std::string swapped_u1 = kr::apply_pin_swaps_to_pcb_text(ref_text, plan);
    const std::string item70_eco_json = kr::format_pin_swap_eco_json(plan);

    SECTION("unauthorized net swap fails") {
        const auto rep = kr::verify_board_text_against_input_text(ref_text, swapped_u1);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeNetPartitionChanged));
    }

    SECTION("authorized Item 70 ECO pin swap passes") {
        kr::InputRefereeOptions opt;
        opt.eco = kr::parse_eco_swap_json(item70_eco_json);
        const auto rep = kr::verify_board_text_against_input_text(ref_text, swapped_u1, opt);
        INFO(rep.to_json());
        CHECK(rep.passed);
        CHECK(rep.eco_swaps_applied == 2);
    }

    SECTION("Item 70 swaps-only ECO JSON (without final_assignments) passes") {
        const std::string swaps_only = R"({
            "schema_version": 1,
            "swaps": [
                {"group": "U1_IO", "ref": "U1", "pad_a": "1", "old_net_a": "SIG_A", "new_net_a": "SIG_B",
                 "pad_b": "2", "old_net_b": "SIG_B", "new_net_b": "SIG_A"}
            ]
        })";
        kr::InputRefereeOptions opt;
        opt.eco = kr::parse_eco_swap_json(swaps_only);
        const auto rep = kr::verify_board_text_against_input_text(ref_text, swapped_u1, opt);
        CHECK(rep.passed);
    }

    SECTION("authorized Item 125 ECO equal-part swap passes") {
        // Swap R1.1 (SIG_A) and R2.1 (SIG_B) as an equal-part swap between R1 and R2.
        kr::PinSwapPlan part_net_plan;
        part_net_plan.final_assignments.push_back({"R1", "1", "SIG_A", "SIG_B"});
        part_net_plan.final_assignments.push_back({"R2", "1", "SIG_B", "SIG_A"});
        const std::string swapped_parts = kr::apply_pin_swaps_to_pcb_text(ref_text, part_net_plan);

        // Unauthorized fails.
        const auto unauth = kr::verify_board_text_against_input_text(ref_text, swapped_parts);
        CHECK_FALSE(unauth.passed);
        CHECK(unauth.has_code(kr::kRefCodeNetPartitionChanged));

        // Authorized via Item 125 part_swaps ECO passes.
        const std::string item125_eco = R"({
            "schema_version": 1,
            "part_swaps": [
                {"group": "RES_PAIR", "ref_a": "R1", "ref_b": "R2", "swap_nets": true}
            ]
        })";
        kr::InputRefereeOptions opt;
        opt.eco = kr::parse_eco_swap_json(item125_eco);
        const auto auth = kr::verify_board_text_against_input_text(ref_text, swapped_parts, opt);
        INFO(auth.to_json());
        CHECK(auth.passed);
        CHECK(auth.eco_swaps_applied == 1);

        // Also recognized under "swaps": [{"ref_a": "R1", "ref_b": "R2"}].
        const std::string item125_alt = R"({
            "schema_version": 1,
            "swaps": [{"group": "RES_PAIR", "ref_a": "R1", "ref_b": "R2"}]
        })";
        opt.eco = kr::parse_eco_swap_json(item125_alt);
        const auto auth2 = kr::verify_board_text_against_input_text(ref_text, swapped_parts, opt);
        CHECK(auth2.passed);
    }

    SECTION("invalid ECO files are rejected") {
        CHECK_THROWS_AS(kr::parse_eco_swap_json("not json"), std::invalid_argument);
        CHECK_THROWS_AS(kr::parse_eco_swap_json(R"({"schema_version": 2})"), std::invalid_argument);

        // Non-permuting ECO trying to merge SIG_B into SIG_A is refused.
        const std::string merge_eco = R"({
            "schema_version": 1,
            "final_assignments": [
                {"ref": "U1", "pad": "2", "old_net": "SIG_B", "new_net": "SIG_A"}
            ]
        })";
        kr::InputRefereeOptions opt;
        opt.eco = kr::parse_eco_swap_json(merge_eco);
        const auto rep = kr::verify_board_text_against_input_text(ref_text, ref_text, opt);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeEcoInvalid));

        // Incompatible part swap (U1 vs R1) is refused.
        const std::string bad_part_eco = R"({
            "schema_version": 1,
            "part_swaps": [{"ref_a": "U1", "ref_b": "R1"}]
        })";
        opt.eco = kr::parse_eco_swap_json(bad_part_eco);
        const auto rep2 = kr::verify_board_text_against_input_text(ref_text, ref_text, opt);
        CHECK_FALSE(rep2.passed);
        CHECK(rep2.has_code(kr::kRefCodeEcoInvalid));
    }
}

TEST_CASE("input referee CLI: standalone downgrade check and write-back blocking in --autoroute/--plan",
          "[input_referee][cli]") {
    TempDir tmp;
    const std::string before_path = tmp.write("before.kicad_pcb", make_reference_board());
    const std::string clean_after_path = tmp.write("after_clean.kicad_pcb", make_reference_board());
    const std::string drifted_after_path = tmp.write(
        "after_drifted.kicad_pcb",
        replace_once(make_reference_board(), "(drill oval 0.6 1.2)", "(drill oval 1.2 0.6)"));

    SECTION("standalone pre/post-conversion comparison does not modify files") {
        const std::string report_path = (tmp.path / "referee.json").string();
        std::ostringstream out, err;
        const int rc_ok = kr::run_cli(
            {"--pcb-in", clean_after_path, "--verify-against-input", before_path, "--report", report_path},
            out, err);
        CHECK(rc_ok == kr::kExitOk);
        CHECK(read_all(report_path).find("\"passed\": true") != std::string::npos);

        // Drifted board exits kExitDrcFailed with stable refusal code and leaves input files untouched.
        std::ostringstream out2, err2;
        const int rc_fail = kr::run_cli(
            {"--pcb-in", drifted_after_path, "--verify-against-input", before_path},
            out2, err2);
        CHECK(rc_fail == kr::kExitDrcFailed);
        CHECK(out2.str().find(kr::kRefCodePadDrill) != std::string::npos);
        CHECK(err2.str().find(kr::kRefCodePadDrill) != std::string::npos);
        CHECK(err2.str().find("docs/troubleshooting/changed-nets-after-import.md") != std::string::npos);
        CHECK(out2.str().find("troubleshooting") == std::string::npos);
        CHECK(read_all(before_path) == make_reference_board());
    }

    SECTION("standalone with --eco-in accepts authorized pin swap") {
        kr::PinSwapPlan plan;
        plan.final_assignments.push_back({"U1", "1", "SIG_A", "SIG_B"});
        plan.final_assignments.push_back({"U1", "2", "SIG_B", "SIG_A"});
        const std::string swapped_path =
            tmp.write("swapped.kicad_pcb", kr::apply_pin_swaps_to_pcb_text(make_reference_board(), plan));
        const std::string eco_path = tmp.write("eco.json", kr::format_pin_swap_eco_json(plan));

        std::ostringstream out1, err1;
        CHECK(kr::run_cli({"--pcb-in", swapped_path, "--verify-against-input", before_path}, out1, err1) ==
              kr::kExitDrcFailed);

        std::ostringstream out2, err2;
        CHECK(kr::run_cli({"--pcb-in", swapped_path, "--verify-against-input", before_path,
                           "--eco-in", eco_path},
                          out2, err2) == kr::kExitOk);
    }

    SECTION("automatic verification in --autoroute and --plan passes clean board and blocks bad write-back") {
        const std::string dsn_path = tmp.write("small.dsn", make_small_dsn());
        const std::string pcb_path = tmp.write("small.kicad_pcb", make_small_pcb());
        const std::string ses_path = (tmp.path / "small.ses").string();
        const std::string pcb_out_ok = (tmp.path / "small_out.kicad_pcb").string();

        // 1. Clean --autoroute automatically runs the referee and writes --pcb-out.
        std::ostringstream out1, err1;
        const int rc1 = kr::run_cli(
            {"--input", dsn_path, "--output", ses_path, "--pcb-in", pcb_path,
             "--pcb-out", pcb_out_ok, "--autoroute"},
            out1, err1);
        INFO(err1.str());
        CHECK(rc1 == kr::kExitOk);
        CHECK(fs::exists(pcb_out_ok));

        // 2. Corrupted reference mismatch blocks --pcb-out write-back in --autoroute!
        const std::string bad_ref_path = tmp.write(
            "bad_ref.kicad_pcb",
            replace_once(make_small_pcb(), "(at 5 10 0)\n\t\t(locked yes)", "(at 6 10 0)\n\t\t(locked yes)"));
        const std::string pcb_out_blocked = (tmp.path / "blocked.kicad_pcb").string();
        std::ostringstream out2, err2;
        const int rc2 = kr::run_cli(
            {"--input", dsn_path, "--output", ses_path, "--pcb-in", pcb_path,
             "--pcb-out", pcb_out_blocked, "--autoroute", "--verify-against-input", bad_ref_path},
            out2, err2);
        CHECK(rc2 == kr::kExitError);
        CHECK_FALSE(fs::exists(pcb_out_blocked));
        CHECK(err2.str().find(kr::kRefCodeLockedPartMoved) != std::string::npos);

        // 3. --plan automatically runs the referee, and --no-verify-against-input disables it.
        const std::string plan_path = (tmp.path / "plan.json").string();
        std::ostringstream out_sp, err_sp;
        REQUIRE(kr::run_cli({"--save-plan", plan_path}, out_sp, err_sp) == kr::kExitOk);

        const std::string pcb_out_plan = (tmp.path / "plan_out.kicad_pcb").string();
        std::ostringstream out3, err3;
        const int rc3 = kr::run_cli(
            {"--input", dsn_path, "--output", ses_path, "--pcb-in", pcb_path,
             "--pcb-out", pcb_out_plan, "--plan", plan_path},
            out3, err3);
        INFO(err3.str());
        CHECK(rc3 == kr::kExitOk);
        CHECK(fs::exists(pcb_out_plan));

        const std::string pcb_out_noverify = (tmp.path / "noverify_out.kicad_pcb").string();
        std::ostringstream out4, err4;
        const int rc4 = kr::run_cli(
            {"--input", dsn_path, "--output", ses_path, "--pcb-in", pcb_path,
             "--pcb-out", pcb_out_noverify, "--plan", plan_path, "--no-verify-against-input"},
            out4, err4);
        CHECK(rc4 == kr::kExitOk);
        CHECK(fs::exists(pcb_out_noverify));
    }

    SECTION("CLI usage errors and path aliasing are rejected") {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--verify-against-input", before_path,
                           "--no-verify-against-input"},
                          out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--verify-against-input", "bad.dsn"},
                          out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--verify-against-input", before_path,
                           "--report", before_path},
                          out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--verify-against-input"}, out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--eco-in"}, out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--eco-in", before_path}, out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--verify-against-input", before_path,
                           "--eco-in", (tmp.path / "missing_eco.json").string()},
                          out, err) == kr::kExitError);
        const std::string bad_eco = tmp.write("bad_eco.json", "{bad json");
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--verify-against-input", before_path,
                           "--eco-in", bad_eco},
                          out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--pcb-in", (tmp.path / "no_such.kicad_pcb").string(),
                           "--verify-against-input", before_path},
                          out, err) == kr::kExitError);
        CHECK(kr::run_cli({"--pcb-in", clean_after_path,
                           "--verify-against-input", (tmp.path / "no_such_ref.kicad_pcb").string()},
                          out, err) == kr::kExitError);
        CHECK(kr::run_cli({"--verify-against-input", before_path}, out, err) == kr::kExitUsage);
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--verify-against-input", before_path,
                           "--autoroute"},
                          out, err) == kr::kExitUsage);
        const std::string bad_pcb = tmp.write("corrupt.kicad_pcb", "(not_a_valid_sexpr");
        CHECK(kr::run_cli({"--pcb-in", bad_pcb, "--verify-against-input", before_path},
                          out, err) == kr::kExitError);
        const std::string dsn_only = tmp.write("only.dsn", make_small_dsn());
        CHECK(kr::run_cli({"--input", dsn_only, "--output", (tmp.path / "only.ses").string(),
                           "--verify-against-input", before_path},
                          out, err) == kr::kExitUsage);
    }

    SECTION("write-back blocking in --audit-board and --reuse-layout") {
        const std::string audit_out = (tmp.path / "audit_blocked.kicad_pcb").string();
        std::ostringstream out_a, err_a;
        const int rc_a = kr::run_cli(
            {"--pcb-in", drifted_after_path, "--audit-board", "--pcb-out", audit_out,
             "--verify-against-input", before_path},
            out_a, err_a);
        CHECK(rc_a == kr::kExitError);
        CHECK_FALSE(fs::exists(audit_out));

        // Missing or corrupt reference file during write-back also blocks --pcb-out.
        std::ostringstream out_m, err_m;
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--audit-board", "--pcb-out", audit_out,
                           "--verify-against-input", (tmp.path / "absent.kicad_pcb").string()},
                          out_m, err_m) == kr::kExitError);
        CHECK_FALSE(fs::exists(audit_out));
        const std::string bad_ref = tmp.write("bad_ref_wb.kicad_pcb", "(unclosed");
        CHECK(kr::run_cli({"--pcb-in", clean_after_path, "--audit-board", "--pcb-out", audit_out,
                           "--verify-against-input", bad_ref},
                          out_m, err_m) == kr::kExitError);
        CHECK_FALSE(fs::exists(audit_out));

        const std::string reuse_out = (tmp.path / "reuse_blocked.kicad_pcb").string();
        std::ostringstream out_r, err_r;
        const int rc_r = kr::run_cli(
            {"--pcb-in", drifted_after_path, "--reuse-layout", before_path,
             "--pcb-out", reuse_out, "--verify-against-input", before_path},
            out_r, err_r);
        CHECK(rc_r == kr::kExitError);
        CHECK_FALSE(fs::exists(reuse_out));
    }
}

TEST_CASE("input referee: circular cutouts, collinear mirroring, drill/chamfer drift, and file API",
          "[input_referee]") {
    TempDir tmp;

    // Board with circular cutout, collinear 2-pad footprint with asymmetric courtyard, and chamfered pad.
    const std::string base = R"((kicad_pcb
	(version 20260206)
	(generator "pcbnew")
	(generator_version "10.0")
	(general (thickness 1.6))
	(paper "A4")
	(layers
		(0 "F.Cu" signal)
		(2 "B.Cu" signal)
		(25 "Edge.Cuts" user)
		(21 "B.CrtYd" user)
		(23 "F.CrtYd" user)
	)
	(net 0 "")
	(net 1 "N1")
	(net 2 "N2")
	(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
	(gr_circle (center 24 14) (end 26 14) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
	(footprint "Test:Asym2Pin"
		(layer "F.Cu")
		(uuid "20000000-0000-0000-0000-000000000001")
		(at 10 10 0)
		(property "Reference" "D1")
		(property "Value" "DIODE")
		(fp_rect (start -2 -1) (end 2 3) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" thru_hole roundrect (at -1 0 0) (size 1.2 0.8) (drill 0.5) (roundrect_rratio 0.25) (chamfer_ratio 0.2) (layers "*.Cu" "*.Mask") (net 1 "N1"))
		(pad "2" smd rect (at 1 0 0) (size 1.0 0.6) (layers "F.Cu" "F.Mask") (net 2 "N2"))
		(pad "3" smd rect (at 0 0 0) (size 0.5 0.5) (layers "F.Cu" "F.Mask"))
	)
	(footprint "Test:Lock1"
		(layer "F.Cu")
		(uuid "20000000-0000-0000-0000-000000000002")
		(at 5 5 0)
		(locked yes)
		(property "Reference" "P1")
		(property "Value" "PIN")
		(fp_rect (start -1 -1) (end 1 1) (stroke (width 0.05) (type solid)) (layer "F.CrtYd"))
		(pad "1" smd rect (at 0 0 0) (size 0.8 0.8) (layers "F.Cu" "F.Mask") (net 1 "N1"))
	)
)
)";

    SECTION("circular cutout preserved passes via file API, resized cutout fails") {
        const std::string p_ref = tmp.write("circ_ref.kicad_pcb", base);
        const std::string p_ok = tmp.write("circ_ok.kicad_pcb", base);
        const auto ok = kr::verify_board_files_against_input(p_ref, p_ok);
        INFO(ok.to_json());
        CHECK(ok.passed);

        const std::string resized = replace_once(base, "(gr_circle (center 24 14) (end 26 14)",
                                                 "(gr_circle (center 24 14) (end 27 14)");
        const auto fail = kr::verify_board_text_against_input_text(base, resized);
        CHECK_FALSE(fail.passed);
        CHECK(fail.has_code(kr::kRefCodeCutoutChanged));
    }

    SECTION("collinear-pad footprint with mirrored asymmetric courtyard fails as mirrored") {
        const std::string mirrored = replace_once(base, "(fp_rect (start -2 -1) (end 2 3)",
                                                  "(fp_rect (start -2 -3) (end 2 1)");
        const auto rep = kr::verify_board_text_against_input_text(base, mirrored);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeFootprintMirrored));
    }

    SECTION("chamfer ratio, circular drill size, drill shape, and pad rotation checks") {
        const auto ch = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(chamfer_ratio 0.2)", "(chamfer_ratio 0.4)"));
        CHECK(ch.has_code(kr::kRefCodePadCornerRadius));

        const auto dr_sz = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(drill 0.5)", "(drill 0.7)"));
        CHECK(dr_sz.has_code(kr::kRefCodePadDrill));

        const auto dr_sh = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(drill 0.5)", "(drill oval 0.5 0.9)"));
        CHECK(dr_sh.has_code(kr::kRefCodePadDrill));

        // Legal 90 deg pad rotation with swapped width/height passes.
        const auto swapped90 = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(pad \"2\" smd rect (at 1 0 0) (size 1.0 0.6)",
                               "(pad \"2\" smd rect (at 1 0 90) (size 0.6 1.0)"));
        INFO(swapped90.to_json());
        CHECK(swapped90.passed);

        // 45 deg pad rotation fails size/orientation.
        const auto rot45 = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(pad \"2\" smd rect (at 1 0 0) (size 1.0 0.6)",
                               "(pad \"2\" smd rect (at 1 0 45) (size 1.0 0.6)"));
        CHECK(rot45.has_code(kr::kRefCodePadSize));
    }

    SECTION("origin-compensated locked pad shift and unconnected net attachment fail") {
        const auto locked_pad = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(pad \"1\" smd rect (at 0 0 0) (size 0.8 0.8)",
                               "(pad \"1\" smd rect (at 0.05 0 0) (size 0.8 0.8)"));
        CHECK(locked_pad.has_code(kr::kRefCodeLockedPartMoved));

        const auto attach_nc = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(pad \"3\" smd rect (at 0 0 0) (size 0.5 0.5) (layers \"F.Cu\" \"F.Mask\"))",
                               "(pad \"3\" smd rect (at 0 0 0) (size 0.5 0.5) (layers \"F.Cu\" \"F.Mask\") (net 1 \"N1\"))"));
        CHECK(attach_nc.has_code(kr::kRefCodeNetPartitionChanged));

        const auto drop_net = kr::verify_board_text_against_input_text(
            base, replace_once(base, "(pad \"2\" smd rect (at 1 0 0) (size 1.0 0.6) (layers \"F.Cu\" \"F.Mask\") (net 2 \"N2\"))",
                               "(pad \"2\" smd rect (at 1 0 0) (size 1.0 0.6) (layers \"F.Cu\" \"F.Mask\"))"));
        CHECK(drop_net.has_code(kr::kRefCodeNetPartitionChanged));
    }

    SECTION("ECO error diagnostics for missing part, bad old_net, duplicate pad, and swap_nets=false") {
        kr::InputRefereeOptions opt;
        opt.eco = kr::parse_eco_swap_json(R"({
            "schema_version": 1,
            "part_swaps": [{"ref_a": "D1", "ref_b": "MISSING", "swap_nets": false}],
            "final_assignments": [
                {"ref": "D1", "pad": "1", "old_net": "WRONG", "new_net": "N2"},
                {"ref": "D1", "pad": "1", "old_net": "N1", "new_net": "N2"},
                {"ref": "D1", "pad": "99", "old_net": "N1", "new_net": "N2"}
            ]
        })");
        const auto rep = kr::verify_board_text_against_input_text(base, base, opt);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeEcoInvalid));
    }
}
