// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/semantic_silkscreen.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

std::string wrap_pcb(const std::string& body) {
    std::ostringstream o;
    o << "(kicad_pcb\n"
      << "\t(version 20260206)\n"
      << "\t(generator \"pcbnew\")\n"
      << "\t(generator_version \"10.0\")\n"
      << "\t(general (thickness 1.6))\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(31 \"B.Cu\" signal)\n"
      << "\t\t(36 \"B.SilkS\" user \"B.Silkscreen\")\n"
      << "\t\t(37 \"F.SilkS\" user \"F.Silkscreen\")\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t\t(48 \"B.Fab\" user)\n"
      << "\t\t(49 \"F.Fab\" user)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"GND\")\n"
      << "\t(net 2 \"VIN\")\n"
      << "\t(net 3 \"+5V\")\n"
      << "\t(net 4 \"+3V3\")\n"
      << "\t(net 5 \"-12V\")\n"
      << "\t(net 6 \"PGND\")\n"
      << "\t(net 7 \"SIG1\")\n"
      << "\t(net 8 \"SIG2\")\n"
      << "\t(net 9 \"VBUS\")\n"
      << "\t(net 10 \"+12V\")\n"
      << "\t(net 11 \"5V_RAIL\")\n"
      << "\t(net 12 \"GND_PWR\")\n"
      << "\t(net 13 \"VEE_NEG\")\n"
      << "\t(gr_rect (start 0 0) (end 60 40) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
      << body
      << ")\n";
    return o.str();
}

std::string make_qfn_footprint(const std::string& ref,
                               const std::string& layer,
                               double x,
                               double y,
                               double rot,
                               const std::string& extra_graphics,
                               bool include_fab = true,
                               const std::string& attr_line = "(attr smd)",
                               const std::string& val = "IC_QFN") {
    const std::string fab_layer = (layer == "B.Cu") ? "B.Fab" : "F.Fab";
    std::ostringstream o;
    o << "\t(footprint \"Package_DFN_QFN:QFN-16_4x4mm\"\n"
      << "\t\t(layer \"" << layer << "\")\n"
      << "\t\t(uuid \"aaaa0000-0000-4000-8000-000000000001\")\n"
      << "\t\t(at " << x << " " << y << " " << rot << ")\n"
      << "\t\t" << attr_line << "\n"
      << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -3.5) (layer \""
      << (layer == "B.Cu" ? "B.SilkS" : "F.SilkS") << "\") (effects (font (size 1 1) (thickness 0.15))))\n"
      << "\t\t(property \"Value\" \"" << val << "\" (at 0 3.5) (layer \"" << fab_layer
      << "\") (effects (font (size 1 1) (thickness 0.15))))\n";
    if (include_fab) {
        o << "\t\t(fp_rect (start -2.0 -2.0) (end 2.0 2.0) (stroke (width 0.1) (type solid)) (fill none) (layer \""
          << fab_layer << "\"))\n";
    }
    o << extra_graphics
      << "\t\t(pad \"1\" smd rect (at -2.1 -1.0 " << rot << ") (size 0.8 0.4) (layers \"" << layer
      << "\") (net 2 \"VIN\") (uuid \"bbbb0000-0000-4000-8000-000000000001\"))\n"
      << "\t\t(pad \"2\" smd rect (at -2.1 1.0 " << rot << ") (size 0.8 0.4) (layers \"" << layer
      << "\") (net 7 \"SIG1\") (uuid \"bbbb0000-0000-4000-8000-000000000002\"))\n"
      << "\t\t(pad \"3\" smd rect (at 2.1 1.0 " << rot << ") (size 0.8 0.4) (layers \"" << layer
      << "\") (net 8 \"SIG2\") (uuid \"bbbb0000-0000-4000-8000-000000000003\"))\n"
      << "\t\t(pad \"4\" smd rect (at 2.1 -1.0 " << rot << ") (size 0.8 0.4) (layers \"" << layer
      << "\") (net 1 \"GND\") (uuid \"bbbb0000-0000-4000-8000-000000000004\"))\n"
      << "\t\t(pad \"EP\" smd rect (at 0 0 " << rot << ") (size 1.8 1.8) (layers \"" << layer
      << "\") (net 1 \"GND\") (uuid \"bbbb0000-0000-4000-8000-000000000005\"))\n"
      << "\t)\n";
    return o.str();
}

std::string make_connector_2pin(const std::string& ref,
                                const std::string& layer,
                                double x,
                                double y,
                                double rot,
                                int net1_id,
                                const std::string& net1_name,
                                int net2_id,
                                const std::string& net2_name,
                                const std::string& extra_graphics = {},
                                bool thru_hole = false) {
    std::ostringstream o;
    const std::string pad_type = thru_hole ? "thru_hole" : "smd";
    const std::string pad_layers = thru_hole ? "\"*.Cu\"" : ("\"" + layer + "\"");
    const std::string drill_str = thru_hole ? " (drill 0.9)" : "";
    o << "\t(footprint \"Connector_PinHeader_2.54mm:PinHeader_1x02\"\n"
      << "\t\t(layer \"" << layer << "\")\n"
      << "\t\t(uuid \"cccc0000-0000-4000-8000-000000000001\")\n"
      << "\t\t(at " << x << " " << y << " " << rot << ")\n"
      << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -3.5) (layer \""
      << (layer == "B.Cu" ? "B.SilkS" : "F.SilkS") << "\") (effects (font (size 1 1) (thickness 0.15))))\n"
      << "\t\t(property \"Value\" \"PWR_IN\" (at 0 3.5) (layer \""
      << (layer == "B.Cu" ? "B.Fab" : "F.Fab") << "\") (effects (font (size 1 1) (thickness 0.15))))\n"
      << extra_graphics
      << "\t\t(pad \"1\" " << pad_type << " rect (at 0 0 " << rot << ") (size 1.4 1.4)" << drill_str
      << " (layers " << pad_layers << ") (net " << net1_id << " \"" << net1_name
      << "\") (uuid \"dddd0000-0000-4000-8000-000000000001\"))\n"
      << "\t\t(pad \"2\" " << pad_type << " rect (at 2.54 0 " << rot << ") (size 1.4 1.4)" << drill_str
      << " (layers " << pad_layers << ") (net " << net2_id << " \"" << net2_name
      << "\") (uuid \"dddd0000-0000-4000-8000-000000000002\"))\n"
      << "\t)\n";
    return o.str();
}

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        path = fs::temp_directory_path() /
               ("kr_semsilk_" + tag + "_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream f(p, std::ios::binary);
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        f.close();
        REQUIRE(f.good());
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

std::string read_text(const std::string& p) {
    std::ifstream f(fs::path(p), std::ios::binary);
    REQUIRE(f.is_open());
    std::string text((std::istreambuf_iterator<char>(f)), {});
    f.close();
    return text;
}

}  // namespace

TEST_CASE("semantic_silkscreen: front-side power connector polarity aligned, swapped, and ambiguous",
          "[semantic_silkscreen]") {
    SECTION("aligned + near VIN and GND near GND with port rating banners passes") {
        std::ostringstream body;
        body << make_connector_2pin("J1", "F.Cu", 10.0, 15.0, 0.0, 2, "VIN", 1, "GND");
        body << "\t(gr_text \"+\" (at 10.0 13.0) (layer \"F.SilkS\") "
                "(uuid \"eeee0000-0000-4000-8000-000000000001\") "
                "(effects (font (size 1 1) (thickness 0.15))))\n";
        body << "\t(gr_text \"GND\" (at 12.54 13.0) (layer \"F.SilkS\") "
                "(uuid \"eeee0000-0000-4000-8000-000000000002\") "
                "(effects (font (size 1 1) (thickness 0.15))))\n";
        // Multi-word port rating banners centered over the connector must not trigger false ambiguity.
        body << "\t(gr_text \"18-30 V IN\" (at 11.27 11.0) (layer \"F.SilkS\") "
                "(effects (font (size 1 1) (thickness 0.15))))\n";
        body << "\t(gr_text \"5 V / 5 A OUT\" (at 11.27 18.0) (layer \"F.SilkS\") "
                "(effects (font (size 1 1) (thickness 0.15))))\n";

        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(body.str()));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK(rep.passed());
        CHECK(rep.connectors_checked == 1);
        CHECK(rep.polarity_labels_checked == 2);
        CHECK(rep.counts.total() == 0);
    }

    SECTION("Connector labels need consistent evidence") {
        auto pcb = read_kicad_pcb(wrap_pcb(make_connector_2pin(
            "J1", "F.Cu", 10, 15, 0, 7, "SIG1", 1, "GND",
            R"((fp_text user "+" (at 0 -2) (layer "F.SilkS")))")));
        auto rep = audit_semantic_silkscreen(pcb);
        REQUIRE(rep.polarity_decisions.size() == 1);
        CHECK(rep.polarity_decisions.front().polarity == "unassessed");
        auto& pad = pcb.footprints.front().pads.front();
        pad.pin_function = "VIN";
        CHECK(audit_semantic_silkscreen(pcb).passed());
        pad.net_name = "GND";
        rep = audit_semantic_silkscreen(pcb);
        REQUIRE(rep.polarity_decisions.size() == 1);
        CHECK(rep.polarity_decisions.front().polarity == "unassessed");
        CHECK_THAT(rep.polarity_decisions.front().reason, ContainsSubstring("conflict"));
    }

    SECTION("swapped + and GND on DRC-clean front-side connector fails PolarityLabelMismatch") {
        std::ostringstream body;
        body << make_connector_2pin("J1", "F.Cu", 10.0, 15.0, 0.0, 2, "VIN", 1, "GND");
        body << "\t(gr_text \"+\" (at 12.54 13.0) (layer \"F.SilkS\") "
                "(uuid \"eeee0000-0000-4000-8000-000000000001\") "
                "(effects (font (size 1 1) (thickness 0.15))))\n";
        body << "\t(gr_text \"GND\" (at 10.0 13.0) (layer \"F.SilkS\") "
                "(uuid \"eeee0000-0000-4000-8000-000000000002\") "
                "(effects (font (size 1 1) (thickness 0.15))))\n";

        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(body.str()));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK_FALSE(rep.passed());
        CHECK(rep.counts.polarity_label_mismatches == 2);
        REQUIRE(rep.findings.size() == 2);
        CHECK(rep.findings[0].kind == SemanticSilkscreenKind::PolarityLabelMismatch);
        CHECK(rep.findings[0].component_ref == "J1");
        CHECK(rep.findings[0].component_uuid == "cccc0000-0000-4000-8000-000000000001");
        CHECK(rep.findings[0].layer == "F.SilkS");
        CHECK(rep.findings[0].distance_to_target_um.has_value());
        CHECK(rep.findings[0].distance_to_nearest_other_um.has_value());
        CHECK(rep.findings[0].pin_position_um.has_value());
    }

    SECTION("equidistant ambiguous + label with |d2 - d1| = 0.2 mm <= 0.5 mm fails") {
        // Pads at (10.0, 15.0) [VIN] and (12.54, 15.0) [GND].
        // Place '+' at (11.10, 13.0): d1 = sqrt(1.10^2 + 2.0^2) = 2.2825 mm,
        // d2 = sqrt(1.44^2 + 2.0^2) = 2.4645 mm -> d2 - d1 = 0.182 mm <= 0.5 mm.
        std::ostringstream body;
        body << make_connector_2pin("TB1", "F.Cu", 10.0, 15.0, 0.0, 2, "VIN", 1, "GND");
        body << "\t(gr_text \"+\" (at 11.10 13.0) (layer \"F.SilkS\") "
                "(effects (font (size 1 1) (thickness 0.15))))\n";

        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(body.str()));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK_FALSE(rep.passed());
        REQUIRE(rep.counts.polarity_label_mismatches == 1);
        CHECK(rep.findings[0].component_ref == "TB1");
        CHECK(rep.findings[0].glyph_text == "+");
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("ambiguous"));
        REQUIRE(rep.findings[0].distance_to_target_um.has_value());
        REQUIRE(rep.findings[0].distance_to_nearest_other_um.has_value());
        const double diff_mm =
            (*rep.findings[0].distance_to_nearest_other_um - *rep.findings[0].distance_to_target_um) / 1000.0;
        CHECK(diff_mm < 0.25);
    }

    SECTION("voltage/rail tokens, negative rails, and multi-pin same-net connectors") {
        std::ostringstream body;
        // 4-pin power connector: pins 1,2 = +5V, pins 3,4 = PGND
        body << "\t(footprint \"Connector:TerminalBlock_4P\"\n"
             << "\t\t(layer \"F.Cu\")\n"
             << "\t\t(at 10 10)\n"
             << "\t\t(property \"Reference\" \"PWR1\" (at 0 -4) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
             << "\t\t(pad \"1\" thru_hole rect (at 0 0) (size 1.4 1.4) (drill 0.9) (layers \"*.Cu\") (net 3 \"+5V\"))\n"
             << "\t\t(pad \"2\" thru_hole rect (at 2.54 0) (size 1.4 1.4) (drill 0.9) (layers \"*.Cu\") (net 3 \"+5V\"))\n"
             << "\t\t(pad \"3\" thru_hole rect (at 5.08 0) (size 1.4 1.4) (drill 0.9) (layers \"*.Cu\") (net 6 \"PGND\"))\n"
             << "\t\t(pad \"4\" thru_hole rect (at 7.62 0) (size 1.4 1.4) (drill 0.9) (layers \"*.Cu\") (net 6 \"PGND\"))\n"
             << "\t)\n";
        // Centered between pins 1 & 2 (both +5V): must NOT be flagged as ambiguous.
        body << "\t(gr_text \"+5V\" (at 11.27 8.0) (layer \"F.SilkS\") (effects (font (size 1 1))))\n";
        // '-' on PGND is valid on single-supply connector.
        body << "\t(gr_text \"-\" (at 16.35 8.0) (layer \"F.SilkS\") (effects (font (size 1 1))))\n";
        // Second connector with bipolar +12V / -12V rails and wrong labels.
        body << make_connector_2pin("CN2", "F.Cu", 35.0, 20.0, 0.0, 10, "+12V", 5, "-12V");
        body << "\t(gr_text \"-12V\" (at 35.0 18.0) (layer \"F.SilkS\") (effects (font (size 1 1))))\n";
        body << "\t(gr_text \"GND\" (at 37.54 18.0) (layer \"F.SilkS\") (effects (font (size 1 1))))\n";

        // Mechanical shield pad "0" on GND next to VBUS pin 1 must not trigger false VBUS mismatch.
        body << "\t(footprint \"Connector_USB:USB_Micro-B\"\n"
             << "\t\t(layer \"F.Cu\") (at 10 30)\n"
             << "\t\t(property \"Reference\" \"J3\" (at 0 -4) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
             << "\t\t(pad \"0\" smd rect (at -2.0 0) (size 1.6 1.6) (layers \"F.Cu\") (net 1 \"GND\"))\n"
             << "\t\t(pad \"1\" smd rect (at 0.0 0) (size 0.6 1.2) (layers \"F.Cu\") (net 9 \"VBUS\"))\n"
             << "\t\t(pad \"2\" smd rect (at 2.6 0) (size 0.6 1.2) (layers \"F.Cu\") (net 1 \"GND\"))\n"
             << "\t\t(fp_text user \"VBUS\" (at -0.8 -1.5) (layer \"F.SilkS\") (effects (font (size 0.8 0.8))))\n"
             << "\t)\n";
        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(body.str()));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK(rep.connectors_checked == 3);
        CHECK(rep.polarity_labels_checked == 5);
        CHECK(rep.counts.polarity_label_mismatches == 2);
        for (const auto& f : rep.findings) {
            CHECK(f.component_ref == "CN2");
        }
    }
}

TEST_CASE("semantic_silkscreen: back-side mirrored and rotated connectors",
          "[semantic_silkscreen]") {
    SECTION("back-side B.Cu connector with mirrored B.SilkS labels passes; swapped fails") {
        // B.Cu connector with valid B.SilkS (justify mirror) labels.
        std::ostringstream ok_body;
        ok_body << make_connector_2pin("J2", "B.Cu", 20.0, 20.0, 0.0, 2, "VIN", 1, "GND");
        ok_body << "\t(gr_text \"+\" (at 20.0 18.0) (layer \"B.SilkS\") "
                   "(effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n";
        ok_body << "\t(gr_text \"GND\" (at 22.54 18.0) (layer \"B.SilkS\") "
                   "(effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n";
        const SemanticSilkscreenReport ok_rep = audit_semantic_silkscreen(read_kicad_pcb(wrap_pcb(ok_body.str())));
        CHECK(ok_rep.passed());
        CHECK(ok_rep.polarity_labels_checked == 2);

        // Swapped back-side B.SilkS labels fail.
        std::ostringstream bad_body;
        bad_body << make_connector_2pin("J2", "B.Cu", 20.0, 20.0, 0.0, 2, "VIN", 1, "GND");
        bad_body << "\t(gr_text \"+\" (at 22.54 18.0) (layer \"B.SilkS\") "
                    "(effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n";
        bad_body << "\t(gr_text \"GND\" (at 20.0 18.0) (layer \"B.SilkS\") "
                    "(effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n";
        const SemanticSilkscreenReport bad_rep = audit_semantic_silkscreen(read_kicad_pcb(wrap_pcb(bad_body.str())));
        CHECK_FALSE(bad_rep.passed());
        CHECK(bad_rep.counts.polarity_label_mismatches == 2);
        CHECK(bad_rep.findings[0].layer == "B.SilkS");
    }

    SECTION("B.SilkS horizontal justify mirror shifts text centroid onto correct pad") {
        // Pads at x=20.0 (VIN) and x=22.54 (GND), y=20.0.
        // Anchor at (21.40, 18.0) with width ~2.0 mm (2 chars "V+" at size 1.2):
        // With (justify left mirror), text extends LEFT [-total_w, 0] -> centroid ~20.30 (near VIN!).
        // Without mirror (justify left), text extends RIGHT [0, +total_w] -> centroid ~22.50 (near GND!).
        std::ostringstream mirrored_body;
        mirrored_body << make_connector_2pin("P1", "B.Cu", 20.0, 20.0, 0.0, 2, "VIN", 1, "GND");
        mirrored_body << "\t(gr_text \"V+\" (at 21.40 18.0) (layer \"B.SilkS\") "
                         "(effects (font (size 1.2 1.2) (thickness 0.15)) (justify left mirror)))\n";
        CHECK(audit_semantic_silkscreen(read_kicad_pcb(wrap_pcb(mirrored_body.str()))).passed());

        std::ostringstream unmirrored_body;
        unmirrored_body << make_connector_2pin("P1", "B.Cu", 20.0, 20.0, 0.0, 2, "VIN", 1, "GND");
        unmirrored_body << "\t(gr_text \"V+\" (at 21.40 18.0) (layer \"B.SilkS\") "
                           "(effects (font (size 1.2 1.2) (thickness 0.15)) (justify left)))\n";
        const SemanticSilkscreenReport unm_rep =
            audit_semantic_silkscreen(read_kicad_pcb(wrap_pcb(unmirrored_body.str())));
        CHECK_FALSE(unm_rep.passed());
        CHECK(unm_rep.counts.polarity_label_mismatches == 1);
    }

    SECTION("rotated connectors (90, 180, 270 deg) on B.Cu and F.Cu") {
        for (double rot : {90.0, 180.0, 270.0}) {
            const std::string fp_labels_ok =
                "\t\t(fp_text user \"+\" (at 0 -2.0 " + std::to_string(static_cast<int>(rot)) +
                ") (layer \"B.SilkS\") (effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n"
                "\t\t(fp_text user \"GND\" (at 2.54 -2.0 " + std::to_string(static_cast<int>(rot)) +
                ") (layer \"B.SilkS\") (effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n";
            const std::string pcb_ok = wrap_pcb(
                make_connector_2pin("CON1", "B.Cu", 25.0, 20.0, rot, 9, "VBUS", 1, "GND", fp_labels_ok));
            const SemanticSilkscreenReport rep_ok = audit_semantic_silkscreen(read_kicad_pcb(pcb_ok));
            INFO("rotation = " << rot);
            CHECK(rep_ok.passed());
            CHECK(rep_ok.polarity_labels_checked == 2);

            const std::string fp_labels_swapped =
                "\t\t(fp_text user \"GND\" (at 0 -2.0 " + std::to_string(static_cast<int>(rot)) +
                ") (layer \"B.SilkS\") (effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n"
                "\t\t(fp_text user \"+\" (at 2.54 -2.0 " + std::to_string(static_cast<int>(rot)) +
                ") (layer \"B.SilkS\") (effects (font (size 1 1) (thickness 0.15)) (justify mirror)))\n";
            const std::string pcb_bad = wrap_pcb(
                make_connector_2pin("CON1", "B.Cu", 25.0, 20.0, rot, 9, "VBUS", 1, "GND", fp_labels_swapped));
            const SemanticSilkscreenReport rep_bad = audit_semantic_silkscreen(read_kicad_pcb(pcb_bad));
            CHECK_FALSE(rep_bad.passed());
            CHECK(rep_bad.counts.polarity_label_mismatches == 2);
        }
    }
}

TEST_CASE("semantic_silkscreen: QFN/IC pin-1 marker visibility, placement, and missing checks",
          "[semantic_silkscreen]") {
    SECTION("QFN with pin-1 dot hidden under opaque F.Fab body fails HiddenPin1Marker") {
        // F.Fab body is [-2, +2] x [-2, +2]; dot at (-1.2, -1.0) lies inside body.
        const std::string dot_under_body =
            "\t\t(fp_circle (center -1.2 -1.0) (end -1.0 -1.0) (stroke (width 0.15) (type solid)) "
            "(fill solid) (layer \"F.SilkS\") (uuid \"f1000000-0000-4000-8000-000000000001\"))\n";
        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U1", "F.Cu", 20.0, 20.0, 0.0, dot_under_body)));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK_FALSE(rep.passed());
        REQUIRE(rep.counts.hidden_pin1_markers == 1);
        CHECK(rep.findings[0].kind == SemanticSilkscreenKind::HiddenPin1Marker);
        CHECK(rep.findings[0].component_ref == "U1");
        CHECK(rep.findings[0].pin_number == "1");
        CHECK(rep.findings[0].glyph_kind == "fp_circle");
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("F.Fab"));
    }

    SECTION("QFN with pin-1 dot overlapping exposed solder pad fails HiddenPin1Marker") {
        // Pad 1 is at (-2.1, -1.0) with size (0.8, 0.4) -> x in [-2.5, -1.7], y in [-1.2, -0.8].
        // Dot at (-2.3, -1.0) is outside F.Fab [-2, 2] but overlaps pad 1.
        const std::string dot_on_pad =
            "\t\t(fp_circle (center -2.3 -1.0) (end -2.1 -1.0) (stroke (width 0.15) (type solid)) "
            "(fill solid) (layer \"F.SilkS\"))\n";
        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U1", "F.Cu", 20.0, 20.0, 0.0, dot_on_pad)));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK_FALSE(rep.passed());
        REQUIRE(rep.counts.hidden_pin1_markers == 1);
        CHECK(rep.findings[0].kind == SemanticSilkscreenKind::HiddenPin1Marker);
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("solder pad"));
    }

    SECTION("QFN with a pin-1 arc that overlaps a solder pad fails HiddenPin1Marker") {
        // The arc reaches the pad corner at (-2.5, -1.2). Its two chords stay 0.29 mm away.
        const std::string arc_on_pad =
            "\t\t(fp_arc (start -2.01 -2.21) (mid -3.51 -0.71) (end -5.01 -2.21) "
            "(stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n";
        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U1", "F.Cu", 20.0, 20.0, 0.0, arc_on_pad)));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        REQUIRE(rep.counts.hidden_pin1_markers == 1);
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("solder pad"));
    }

    SECTION("QFN with external pin-1 dot closer to pin 4 than pin 1 fails MisplacedPin1Marker") {
        // Pin 4 is at (+2.1, -1.0). External dot at (+3.0, -1.6) is visible but closer to pin 4.
        const std::string dot_near_p4 =
            "\t\t(fp_circle (center 3.0 -1.6) (end 3.2 -1.6) (stroke (width 0.15) (type solid)) "
            "(fill solid) (layer \"F.SilkS\"))\n";
        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U1", "F.Cu", 20.0, 20.0, 0.0, dot_near_p4)));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK_FALSE(rep.passed());
        REQUIRE(rep.counts.misplaced_pin1_markers == 1);
        CHECK(rep.findings[0].kind == SemanticSilkscreenKind::MisplacedPin1Marker);
        CHECK(rep.findings[0].pin_number == "1");
        CHECK_THAT(rep.findings[0].reason, ContainsSubstring("pin 4"));
    }

    SECTION("QFN with only symmetric silkscreen outline and no marker fails MissingPin1Marker") {
        const std::string sym_box =
            "\t\t(fp_line (start -2.6 -2.6) (end 2.6 -2.6) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n"
            "\t\t(fp_line (start -2.6 2.6) (end 2.6 2.6) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n"
            "\t\t(fp_line (start -2.6 -2.6) (end -2.6 2.6) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n"
            "\t\t(fp_line (start 2.6 -2.6) (end 2.6 2.6) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n";
        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U1", "F.Cu", 20.0, 20.0, 0.0, sym_box)));
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK_FALSE(rep.passed());
        REQUIRE(rep.counts.missing_pin1_markers == 1);
        CHECK(rep.findings[0].kind == SemanticSilkscreenKind::MissingPin1Marker);
        CHECK(rep.findings[0].glyph_kind == "none");
    }

    SECTION("QFN with external board-level gr_circle dot outside body near pad 1 passes") {
        std::ostringstream body;
        body << make_qfn_footprint("U1", "F.Cu", 20.0, 20.0, 0.0, "");
        // Pad 1 world is (17.9, 19.0); body is [18, 22] x [18, 22]. External gr_circle at (17.0, 17.5).
        body << "\t(gr_circle (center 17.0 17.5) (end 17.2 17.5) (stroke (width 0.15) (type solid)) "
                "(fill solid) (layer \"F.SilkS\"))\n";
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(read_kicad_pcb(wrap_pcb(body.str())));
        CHECK(rep.passed());
        CHECK(rep.polarized_components_checked == 1);
    }

    SECTION("QFN with external fp_line tick, fp_arc notch, fp_poly triangle, or fp_text 1 passes") {
        const std::vector<std::string> valid_markers = {
            "\t\t(fp_line (start -3.0 -2.2) (end -2.2 -2.2) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n",
            "\t\t(fp_arc (start -3.0 -1.8) (mid -2.7 -2.1) (end -2.4 -1.8) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n",
            "\t\t(fp_poly (pts (xy -3.2 -1.8) (xy -2.7 -2.1) (xy -2.7 -1.5)) (stroke (width 0.1) (type solid)) (fill solid) (layer \"F.SilkS\"))\n",
            "\t\t(fp_text user \"1\" (at -3.2 -1.8) (layer \"F.SilkS\") (effects (font (size 0.8 0.8) (thickness 0.12))))\n",
            "\t\t(fp_text user \"o\" (at -3.2 -1.8) (layer \"F.SilkS\") (effects (font (size 0.8 0.8) (thickness 0.12))))\n",
        };
        for (const auto& m : valid_markers) {
            const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(
                make_qfn_footprint("U1", "F.Cu", 20.0, 20.0, 90.0, m)));
            CHECK(audit_semantic_silkscreen(pcb).passed());
        }
    }

    SECTION("back-side rotated MOSFET on B.Cu with B.SilkS pin-1 dot passes; hidden under B.Fab fails") {
        const std::string ext_dot =
            "\t\t(fp_circle (center -3.0 -1.8) (end -2.8 -1.8) (stroke (width 0.15) (type solid)) "
            "(fill solid) (layer \"B.SilkS\"))\n";
        const KiCadPcb pcb_ok = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("Q1", "B.Cu", 30.0, 20.0, 180.0, ext_dot, true, "(attr smd)", "NMOS")));
        CHECK(audit_semantic_silkscreen(pcb_ok).passed());

        const std::string hid_dot =
            "\t\t(fp_circle (center -1.0 -1.0) (end -0.8 -1.0) (stroke (width 0.15) (type solid)) "
            "(fill solid) (layer \"B.SilkS\"))\n";
        const KiCadPcb pcb_bad = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("Q1", "B.Cu", 30.0, 20.0, 180.0, hid_dot, true, "(attr smd)", "NMOS")));
        const SemanticSilkscreenReport rep_bad = audit_semantic_silkscreen(pcb_bad);
        CHECK_FALSE(rep_bad.passed());
        REQUIRE(rep_bad.counts.hidden_pin1_markers == 1);
        CHECK(rep_bad.findings[0].layer == "B.SilkS");
    }

    SECTION("QFN without F.Fab uses pad-envelope fallback for hidden vs external pin-1 dot") {
        const std::string inner_dot =
            "\t\t(fp_circle (center -1.0 -0.5) (end -0.8 -0.5) (stroke (width 0.15) (type solid)) "
            "(fill solid) (layer \"F.SilkS\"))\n";
        const KiCadPcb pcb_in = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U2", "F.Cu", 20.0, 20.0, 0.0, inner_dot, false)));
        CHECK(audit_semantic_silkscreen(pcb_in).counts.hidden_pin1_markers == 1);

        const std::string outer_dot =
            "\t\t(fp_circle (center -3.2 -1.5) (end -3.0 -1.5) (stroke (width 0.15) (type solid)) "
            "(fill solid) (layer \"F.SilkS\"))\n";
        const KiCadPcb pcb_out = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U2", "F.Cu", 20.0, 20.0, 0.0, outer_dot, false)));
        CHECK(audit_semantic_silkscreen(pcb_out).passed());
    }
}

TEST_CASE("semantic_silkscreen: diodes, LEDs, polarized capacitors, DNP, and non-polarized passives",
          "[semantic_silkscreen]") {
    auto make_diode = [](const std::string& extra_silk,
                         const std::string& first_fn = "K", const std::string& second_fn = "A",
                         const std::string& first_pad = "1", const std::string& second_pad = "2") {
        std::ostringstream o;
        o << "\t(footprint \"LED_SMD:LED_0805\"\n"
          << "\t\t(layer \"F.Cu\")\n"
          << "\t\t(at 20 20)\n"
          << "\t\t(property \"Reference\" \"D1\" (at 0 -2.5) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
          << "\t\t(property \"Value\" \"LED_GREEN\" (at 0 2.5) (layer \"F.Fab\") (effects (font (size 1 1))))\n"
          << "\t\t(fp_line (start -1.0 -0.6) (end 1.0 -0.6) (stroke (width 0.1) (type solid)) (layer \"F.Fab\"))\n"
          << "\t\t(fp_line (start 1.0 -0.6) (end 1.0 0.6) (stroke (width 0.1) (type solid)) (layer \"F.Fab\"))\n"
          << "\t\t(fp_line (start 1.0 0.6) (end -1.0 0.6) (stroke (width 0.1) (type solid)) (layer \"F.Fab\"))\n"
          << "\t\t(fp_line (start -1.0 0.6) (end -1.0 -0.6) (stroke (width 0.1) (type solid)) (layer \"F.Fab\"))\n"
          << extra_silk
          << "\t\t(pad \"" << first_pad << "\" smd rect (at -1.1 0) (size 0.8 1.0) (layers \"F.Cu\") ";
        if (!first_fn.empty()) o << "(pinfunction \"" << first_fn << "\") ";
        o << "(net 1 \"GND\"))\n"
          << "\t\t(pad \"" << second_pad << "\" smd rect (at 1.1 0) (size 0.8 1.0) (layers \"F.Cu\") ";
        if (!second_fn.empty()) o << "(pinfunction \"" << second_fn << "\") ";
        o << "(net 7 \"SIG1\"))\n\t)\n";
        return wrap_pcb(o.str());
    };

    const std::string k_left = R"((fp_text user "K" (at -2.5 0) (layer "F.SilkS")))";
    const std::string k_right = R"((fp_text user "K" (at 2.5 0) (layer "F.SilkS")))";
    const std::string dot = R"((fp_circle (center -2.1 -1) (end -2.3 -1) (layer "F.SilkS")))";
    SECTION("LED cathode on pad 1 and anode on pad 2") {
        const auto rep = audit_semantic_silkscreen(read_kicad_pcb(make_diode(k_left)));
        REQUIRE(rep.passed());
        REQUIRE(rep.polarity_decisions.size() == 2);
        const auto& k = rep.polarity_decisions[0];
        CHECK(k.pad_name == "1");
        CHECK(k.pin_function == "K");
        CHECK(k.polarity == "cathode");
        CHECK(rep.polarity_decisions[1].polarity == "anode");
    }

    SECTION("LED cathode on pad 2 leaves the pin-1 dot on the anode") {
        const auto board = make_diode(k_right + dot, "Anode", "Cathode");
        const auto rep = audit_semantic_silkscreen(read_kicad_pcb(board));
        REQUIRE(rep.passed());
        REQUIRE(rep.polarity_decisions.size() == 2);
        const auto& k = rep.polarity_decisions[1];
        CHECK(k.pad_name == "2");
        CHECK(k.pin_function == "Cathode");
        CHECK(k.polarity == "cathode");
        CHECK(rep.polarity_decisions[0].polarity == "anode");

        const auto bad = audit_semantic_silkscreen(read_kicad_pcb(make_diode(k_left + dot, "A", "K")));
        REQUIRE(bad.findings.size() == 1);
        CHECK(bad.findings.front().pin_number == "2");
        CHECK(bad.findings.front().pin_function == "K");
        CHECK(bad.findings.front().glyph_text == "K");
    }

    SECTION("LED pad K conflicts with schematic function A") {
        const auto board = make_diode(k_left, "A", "K", "K", "A");
        const auto result = run_unified_board_audit(read_kicad_pcb(board), nullptr, {});
        const auto& rep = result.board_audit.semantic_silkscreen;
        REQUIRE(rep.polarity_decisions.size() == 2);
        CHECK(rep.findings.empty());
        const auto& d = rep.polarity_decisions.front();
        CHECK(d.pad_name == "K");
        CHECK(d.pin_function == "A");
        CHECK(d.polarity == "unassessed");
        CHECK_THAT(d.reason, ContainsSubstring("conflict"));
        CHECK_FALSE(rep.passed());
        const auto json = format_unified_audit_json(result);
        CHECK_THAT(json, ContainsSubstring(R"("pad_name":"K")"));
        CHECK_THAT(json, ContainsSubstring(R"("pin_function":"A")"));
        CHECK_THAT(json, ContainsSubstring(R"("polarity":"unassessed")"));
        CHECK_THAT(render_unified_audit_html(result), ContainsSubstring(d.reason));
        CHECK_THAT(format_board_audit_json(result.board_audit), ContainsSubstring(d.reason));
    }

    SECTION("Numbers and ground cannot establish LED polarity") {
        const auto pcb = read_kicad_pcb(make_diode(k_left + dot, "", ""));
        const auto rep = audit_semantic_silkscreen(pcb);
        REQUIRE(rep.polarity_decisions.size() == 2);
        CHECK_FALSE(rep.passed());
        CHECK(rep.findings.empty());
        for (const auto& d : rep.polarity_decisions) {
            CHECK(d.polarity == "unassessed");
            CHECK_THAT(d.reason, ContainsSubstring("No polarity"));
        }
    }

    SECTION("A pad name can identify the cathode without a schematic function") {
        const auto pcb = read_kicad_pcb(make_diode(k_left, "", "", "Cathode", "Anode"));
        const auto rep = audit_semantic_silkscreen(pcb);
        REQUIRE(rep.passed());
        REQUIRE(rep.polarity_decisions.size() == 2);
        CHECK(rep.polarity_decisions.front().polarity == "cathode");
        CHECK(rep.polarity_decisions.back().polarity == "anode");
    }

    SECTION("Two cathode functions cannot select a unique terminal") {
        const auto pcb = read_kicad_pcb(make_diode(k_left, "K", "Cathode"));
        const auto rep = audit_semantic_silkscreen(pcb);
        REQUIRE(rep.polarity_decisions.size() == 2);
        CHECK(rep.polarity_decisions.front().polarity == "unassessed");
        CHECK(rep.polarity_decisions.back().polarity == "unassessed");
        CHECK(rep.findings.empty());
    }

    SECTION("LED cathode bar near cathode pad passes; reversed cathode bar near anode pad fails") {
        const std::string good_bar =
            "\t\t(fp_line (start -1.8 -0.8) (end -1.8 0.8) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n";
        CHECK(audit_semantic_silkscreen(read_kicad_pcb(make_diode(good_bar))).passed());

        const std::string bad_bar =
            "\t\t(fp_line (start 1.8 -0.8) (end 1.8 0.8) (stroke (width 0.15) (type solid)) (layer \"F.SilkS\"))\n";
        const SemanticSilkscreenReport rep_bad = audit_semantic_silkscreen(read_kicad_pcb(make_diode(bad_bar)));
        CHECK_FALSE(rep_bad.passed());
        REQUIRE(rep_bad.counts.misplaced_pin1_markers == 1);
        CHECK(rep_bad.findings[0].component_ref == "D1");
        CHECK(rep_bad.findings[0].pin_number == "1");

        // When pinfunction swaps K to pad 2, the bar on +1.8 (pad 2 side) passes!
        CHECK(audit_semantic_silkscreen(read_kicad_pcb(make_diode(bad_bar, "A", "K"))).passed());
    }

    SECTION("LED with + glyph near anode passes and + near cathode fails") {
        const std::string plus_anode =
            "\t\t(fp_text user \"+\" (at 2.4 0) (layer \"F.SilkS\") (effects (font (size 0.8 0.8))))\n";
        CHECK(audit_semantic_silkscreen(read_kicad_pcb(make_diode(plus_anode))).passed());

        const std::string plus_cathode =
            "\t\t(fp_text user \"+\" (at -2.4 0) (layer \"F.SilkS\") (effects (font (size 0.8 0.8))))\n";
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(read_kicad_pcb(make_diode(plus_cathode)));
        CHECK_FALSE(rep.passed());
        CHECK(rep.counts.misplaced_pin1_markers == 1);
    }

    SECTION("polarized electrolytic capacitor with large body circle + external + glyph passes; missing fails") {
        auto make_pol_cap = [](const std::string& extra) {
            std::ostringstream o;
            o << "\t(footprint \"Capacitor_SMD:CP_Elec_6.3x5.4\"\n"
              << "\t\t(layer \"F.Cu\")\n"
              << "\t\t(at 20 20)\n"
              << "\t\t(property \"Reference\" \"C1\" (at 0 -4.5) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
              << "\t\t(property \"Value\" \"100uF\" (at 0 4.5) (layer \"F.Fab\") (effects (font (size 1 1))))\n"
              << "\t\t(fp_circle (center 0 0) (end 3.0 0) (stroke (width 0.1) (type solid)) (fill none) (layer \"F.Fab\"))\n"
              << "\t\t(fp_circle (center 0 0) (end 3.2 0) (stroke (width 0.15) (type solid)) (fill none) (layer \"F.SilkS\"))\n"
              << extra
              << "\t\t(pad \"1\" smd rect (at -2.2 0) (size 1.6 1.0) (layers \"F.Cu\") (pinfunction \"+\") (net 2 \"VIN\"))\n"
              << "\t\t(pad \"2\" smd rect (at 2.2 0) (size 1.6 1.0) (layers \"F.Cu\") (pinfunction \"-\") (net 1 \"GND\"))\n"
              << "\t)\n";
            return wrap_pcb(o.str());
        };

        const std::string plus_ok =
            "\t\t(fp_text user \"+\" (at -4.0 0) (layer \"F.SilkS\") (effects (font (size 1 1))))\n";
        auto pcb = read_kicad_pcb(make_pol_cap(plus_ok));
        CHECK(audit_semantic_silkscreen(pcb).passed());
        for (auto& pad : pcb.footprints.front().pads) pad.pin_function.clear();
        const auto unknown = audit_semantic_silkscreen(pcb);
        CHECK_FALSE(unknown.passed());
        REQUIRE(unknown.polarity_decisions.size() == 2);
        CHECK(unknown.polarity_decisions[0].polarity == "unassessed");
        CHECK(audit_semantic_silkscreen(read_kicad_pcb(make_pol_cap(""))).counts.missing_pin1_markers == 1);
    }

    SECTION("BOM exclusion does not mean DNP") {
        const auto pcb = read_kicad_pcb(wrap_pcb(
            make_qfn_footprint("U1", "F.Cu", 15, 15, 0, "", true, "(attr smd exclude_from_bom)")));
        REQUIRE(pcb.footprints.front().exclude_from_bom);
        CHECK(audit_semantic_silkscreen(pcb).counts.missing_pin1_markers == 1);
    }

    SECTION("DNP/unfitted parts and non-polarized 2-pin resistors/MLCCs are not flagged") {
        std::ostringstream body;
        // DNP via (attr smd dnp)
        body << make_qfn_footprint("U1", "F.Cu", 15.0, 15.0, 0.0, "", true, "(attr smd dnp)", "IC_OPT");
        // DNP via Value "DNP"
        body << make_qfn_footprint("U2", "F.Cu", 30.0, 15.0, 0.0, "", true, "(attr smd)", "DNP");
        // DNP via property "dnp" "yes"
        body << make_qfn_footprint("U3", "F.Cu", 45.0, 15.0, 0.0,
                                   "\t\t(property \"dnp\" \"yes\" (at 0 0) (layer \"F.Fab\") (hide yes))\n");
        // Non-polarized 2-pin resistor R1 and MLCC C2 without any polarity mark
        body << "\t(footprint \"Resistor_SMD:R_0603_1608Metric\"\n"
             << "\t\t(layer \"F.Cu\") (at 15 30)\n"
             << "\t\t(property \"Reference\" \"R1\" (at 0 -1.5) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
             << "\t\t(property \"Value\" \"10k\" (at 0 1.5) (layer \"F.Fab\") (effects (font (size 1 1))))\n"
             << "\t\t(pad \"1\" smd rect (at -0.8 0) (size 0.8 0.9) (layers \"F.Cu\") (net 7 \"SIG1\"))\n"
             << "\t\t(pad \"2\" smd rect (at 0.8 0) (size 0.8 0.9) (layers \"F.Cu\") (net 1 \"GND\"))\n"
             << "\t)\n";
        body << "\t(footprint \"Capacitor_SMD:C_0603_1608Metric\"\n"
             << "\t\t(layer \"F.Cu\") (at 30 30)\n"
             << "\t\t(property \"Reference\" \"C2\" (at 0 -1.5) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
             << "\t\t(property \"Value\" \"100nF\" (at 0 1.5) (layer \"F.Fab\") (effects (font (size 1 1))))\n"
             << "\t\t(pad \"1\" smd rect (at -0.8 0) (size 0.8 0.9) (layers \"F.Cu\") (net 2 \"VIN\"))\n"
             << "\t\t(pad \"2\" smd rect (at 0.8 0) (size 0.8 0.9) (layers \"F.Cu\") (net 1 \"GND\"))\n"
             << "\t)\n";
        // Bidirectional TVS diode must not be flagged
        body << "\t(footprint \"Diode_SMD:D_SMA_Bidir\"\n"
             << "\t\t(layer \"F.Cu\") (at 45 30)\n"
             << "\t\t(property \"Reference\" \"D2\" (at 0 -2) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
             << "\t\t(property \"Value\" \"SMBJ5.0CA_BIDIR\" (at 0 2) (layer \"F.Fab\") (effects (font (size 1 1))))\n"
             << "\t\t(pad \"1\" smd rect (at -2.0 0) (size 1.5 1.7) (layers \"F.Cu\") (net 2 \"VIN\"))\n"
             << "\t\t(pad \"2\" smd rect (at 2.0 0) (size 1.5 1.7) (layers \"F.Cu\") (net 1 \"GND\"))\n"
             << "\t)\n";

        const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(body.str()));
        CHECK(pcb.find_footprint("U1")->dnp);
        CHECK(pcb.find_footprint("U3")->dnp);
        const SemanticSilkscreenReport rep = audit_semantic_silkscreen(pcb);
        CHECK(rep.passed());
        CHECK(rep.polarized_components_checked == 0);
        CHECK(rep.counts.total() == 0);
    }
}

TEST_CASE("semantic_silkscreen: JSON, HTML, board_audit, and CLI --audit-json / --report-html",
          "[semantic_silkscreen]") {
    std::ostringstream body;
    // Hidden pin-1 dot on U1 + swapped polarity on J1.
    const std::string dot_under =
        "\t\t(fp_circle (center -1.0 -1.0) (end -0.8 -1.0) (stroke (width 0.15) (type solid)) "
        "(fill solid) (layer \"F.SilkS\") (uuid \"f1000000-0000-4000-8000-000000000099\"))\n";
    body << make_qfn_footprint("U1", "F.Cu", 15.0, 20.0, 0.0, dot_under);
    body << make_connector_2pin("J1", "F.Cu", 35.0, 20.0, 0.0, 2, "VIN", 1, "GND");
    body << "\t(gr_text \"+\" (at 37.54 18.0) (layer \"F.SilkS\") "
            "(uuid \"eeee0000-0000-4000-8000-000000000099\") "
            "(effects (font (size 1 1) (thickness 0.15))))\n";

    const std::string pcb_text = wrap_pcb(body.str());
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // 1. Direct board_audit + JSON.
    const BoardAuditReport ba = audit_board(pcb);
    CHECK(ba.semantic_silkscreen.counts.hidden_pin1_markers == 1);
    CHECK(ba.semantic_silkscreen.counts.polarity_label_mismatches == 1);
    const std::string ba_json = format_board_audit_json(ba);
    CHECK_THAT(ba_json, ContainsSubstring("\"semantic_silkscreen\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"HiddenPin1Marker\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"PolarityLabelMismatch\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"distance_to_target_mm\""));
    CHECK_THAT(ba_json, ContainsSubstring("\"component_uuid\":\"aaaa0000-0000-4000-8000-000000000001\""));

    // 2. Unified audit strict escalation.
    UnifiedAuditOptions uopt;
    uopt.board_name = "silk_demo";
    uopt.strict_semantic_silkscreen = true;
    const UnifiedAuditResult ures = run_unified_board_audit(pcb, nullptr, uopt);
    CHECK(ures.verdict.verdict == BoardVerdict::DrcFailed);
    CHECK(ures.verdict.exit_code == kExitDrcFailed);

    // 3. CLI --audit-json and --report-html.
    TempDir td("cli");
    const std::string pcb_path = td.write("silk.kicad_pcb", pcb_text);
    const std::string json_path = td.at("audit.json");
    const std::string html_path = td.at("audit.html");
    std::ostringstream out, err;
    const int rc = run_cli({"--pcb-in", pcb_path, "--threads", "1", "--audit-json", json_path,
                            "--report-html", html_path}, out, err);
    CHECK(rc == kExitPartial);  // unrouted nets in synthetic fixture

    const std::string jtxt = read_text(json_path);
    const std::string htxt = read_text(html_path);
    CHECK_THAT(jtxt, ContainsSubstring("\"semantic_silkscreen\""));
    CHECK_THAT(jtxt, ContainsSubstring("\"HiddenPin1Marker\""));
    CHECK_THAT(jtxt, ContainsSubstring("\"PolarityLabelMismatch\""));
    CHECK_THAT(jtxt, ContainsSubstring("\"glyph_uuid\":\"f1000000-0000-4000-8000-000000000099\""));
    CHECK_THAT(jtxt, ContainsSubstring("\"glyph_uuid\":\"eeee0000-0000-4000-8000-000000000099\""));
    CHECK_THAT(jtxt, ContainsSubstring("\"semantic_silkscreen_findings=2\""));
    CHECK_THAT(htxt, ContainsSubstring("Semantic Silkscreen Audit"));
    CHECK_THAT(htxt, ContainsSubstring("HiddenPin1Marker"));
    CHECK_THAT(htxt, ContainsSubstring("PolarityLabelMismatch"));
    CHECK_THAT(htxt, ContainsSubstring("U1:1"));
    CHECK_THAT(htxt, ContainsSubstring("J1:2"));
    CHECK_THAT(htxt, ContainsSubstring("Schematic pin function"));
    REQUIRE(run_cli({"--pcb-in", pcb_path, "--threads", "4", "--audit-json", json_path,
                     "--report-html", html_path}, out, err) == rc);
    CHECK(read_text(json_path) == jtxt);
    CHECK(read_text(html_path) == htxt);
    CHECK_THAT(jtxt, ContainsSubstring(R"("polarity":"ground")"));
    CHECK_THAT(jtxt, ContainsSubstring(R"("pin_function":"")"));
}

TEST_CASE("semantic_silkscreen: fp_rect bars, 45-deg pose, text justifications, and rail suffixes",
          "[semantic_silkscreen]") {
    SemanticSilkscreenOptions opts;
    opts.polarity_tie_margin_um = 500.0;
    SemanticSilkscreenAudit audit(opts);
    CHECK(audit.options().polarity_tie_margin_um == 500.0);

    std::ostringstream body;
    // 45-deg rotated QFN with filled fp_rect pin-1 mark + symmetric fp_rect outline on second QFN
    const std::string rect_mark =
        "\t\t(fp_rect (start -3.3 -2.0) (end -2.7 -1.4) (stroke (width 0.1) (type solid)) "
        "(fill solid) (layer \"F.SilkS\"))\n";
    body << make_qfn_footprint("U1", "F.Cu", 15.0, 15.0, 45.0, rect_mark);

    const std::string sym_rect_and_poly =
        "\t\t(fp_rect (start -2.5 -2.5) (end 2.5 2.5) (stroke (width 0.15) (type solid)) "
        "(fill none) (layer \"F.SilkS\"))\n"
        "\t\t(fp_poly (pts (xy -3.2 -1.8) (xy -2.7 -2.1) (xy -2.7 -1.5)) "
        "(stroke (width 0.1) (type solid)) (fill none) (layer \"F.SilkS\"))\n";
    body << make_qfn_footprint("U2", "F.Cu", 35.0, 15.0, 0.0, sym_rect_and_poly);

    // Polarized cap identified by '+'/'-' pad numbers with '-' glyph near '-' pad
    body << "\t(footprint \"Custom:CapPol\"\n"
         << "\t\t(layer \"F.Cu\") (at 50 15)\n"
         << "\t\t(property \"Reference\" \"C3\" (at 0 -3) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
         << "\t\t(property \"Value\" \"47uF\" (at 0 3) (layer \"F.Fab\") (effects (font (size 1 1))))\n"
         << "\t\t(fp_rect (start -1.5 -1.0) (end 1.5 1.0) (layer \"F.Fab\"))\n"
         << "\t\t(fp_text user \"-\" (at 3.6 0) (layer \"F.SilkS\") (effects (font (size 0.8 0.8)) (justify right top)))\n"
         << "\t\t(pad \"+\" smd rect (at -1.8 0) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"VIN\"))\n"
         << "\t\t(pad \"-\" smd rect (at 1.8 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"GND\"))\n"
         << "\t)\n";

    // Connector with suffixed rails ("5V_RAIL", "GND_PWR", "VEE_NEG") and two-word polarity labels
    body << "\t(footprint \"Connector:TB3\"\n"
         << "\t\t(layer \"F.Cu\") (at 15 32)\n"
         << "\t\t(property \"Reference\" \"J4\" (at 0 -5) (layer \"F.SilkS\") (effects (font (size 1 1))))\n"
         << "\t\t(pad \"1\" thru_hole rect (at 0 0) (size 1.2 1.2) (drill 0.7) (layers \"*.Cu\") (net 11 \"5V_RAIL\"))\n"
         << "\t\t(pad \"2\" thru_hole rect (at 3.0 0) (size 1.2 1.2) (drill 0.7) (layers \"*.Cu\") (net 12 \"GND_PWR\"))\n"
         << "\t\t(pad \"3\" thru_hole rect (at 6.0 0) (size 1.2 1.2) (drill 0.7) (layers \"*.Cu\") (net 13 \"VEE_NEG\"))\n"
         << "\t)\n"
         << "\t(gr_text \"+3.3V IN\" (at 15.0 29.5) (layer \"F.SilkS\") (effects (font (size 0.8 0.8)) (justify bottom)))\n"
         << "\t(gr_text \"GND IN\" (at 18.0 29.5) (layer \"F.SilkS\") (effects (font (size 0.8 0.8))))\n"
         << "\t(gr_text \"VEE\" (at 21.0 29.5) (layer \"F.SilkS\") (effects (font (size 0.8 0.8))))\n"
         << "\t(gr_text \"5V NOTE\" (at 18.0 35.0) (layer \"F.SilkS\") (effects (font (size 0.8 0.8))))\n"
         << "\t(gr_text \"1.2.3V\" (at 18.0 36.5) (layer \"F.SilkS\") (effects (font (size 0.8 0.8))))\n";

    const KiCadPcb pcb = read_kicad_pcb(wrap_pcb(body.str()));
    const SemanticSilkscreenReport rep = audit.run(pcb);
    CHECK(rep.passed());
    CHECK(rep.polarized_components_checked == 3);
    CHECK(rep.connectors_checked == 1);
    CHECK(rep.polarity_labels_checked == 3);
}
