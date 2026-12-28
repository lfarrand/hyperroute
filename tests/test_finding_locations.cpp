// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/finding_witness.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/teardrops.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path dir;
    explicit TempDir(const std::string& tag) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = fs::temp_directory_path() / ("hr_item170_" + tag + "_" + std::to_string(stamp));
        fs::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = dir / name;
        std::ofstream f(p, std::ios::binary);
        f << content;
        return p.string();
    }
    std::string at(const std::string& name) const { return (dir / name).string(); }
};

std::string read_text_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream o;
    o << f.rdbuf();
    return o.str();
}

int run_cli_args(const std::vector<std::string>& args, std::string& out, std::string& err) {
    std::ostringstream sout;
    std::ostringstream serr;
    const int code = kr::run_cli(args, sout, serr);
    out = sout.str();
    err = serr.str();
    return code;
}

std::string make_stackup_2l() {
    return "\t(general (thickness 1.6))\n"
           "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
           "\t(setup (stackup\n"
           "\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
           "\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.53) (epsilon_r 4.5))\n"
           "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))))\n";
}

std::string make_stackup_4l() {
    return "\t(general (thickness 1.6))\n"
           "\t(layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) (2 \"B.Cu\" signal))\n"
           "\t(setup (stackup\n"
           "\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
           "\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.145) (epsilon_r 4.3))\n"
           "\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.02))\n"
           "\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.16) (epsilon_r 4.5))\n"
           "\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.02))\n"
           "\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.145) (epsilon_r 4.3))\n"
           "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))))\n";
}

}  // namespace

TEST_CASE("Item 170: off-centre board outline notch corner gives exact witness location, ID, and HTML link",
          "[finding_locations][item170]") {
    const std::string raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" +
        make_stackup_2l() +
        "\t(gr_poly (pts (xy 0 0) (xy 30 0) (xy 30 4.25) (xy 17.5 4.25) (xy 17.5 10) (xy 30 10) "
        "(xy 30 20) (xy 0 20)) (layer \"Edge.Cuts\"))\n"
        "\t(gr_circle (center 8 14) (end 8.125 14) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"SlotFP\" (layer \"F.Cu\") (at 5 14)\n"
        "\t\t(property \"Reference\" \"J1\")\n"
        "\t\t(pad \"1\" np_thru_hole oval (at 0 0) (size 1.2 0.3) (drill oval 1.2 0.3) (layers \"*.Cu\")))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);
    kr::UnifiedAuditOptions opt;
    opt.board_name = "off_centre_notch";
    opt.board_audit.min_inside_radius_um = 250.0;

    const kr::UnifiedAuditResult res = kr::run_unified_board_audit(pcb, nullptr, opt);
    REQUIRE(res.read_only);
    REQUIRE_FALSE(res.pcb_modified);

    // Find the two off-centre sharp notch corners at (17.5, 4.25) mm and (17.5, 10.0) mm.
    const std::string expected_id_top =
        kr::make_outline_corner_object_id("outline_corner", "Edge.Cuts", {17500.0, 4250.0}, 0.0);
    const std::string expected_id_bot =
        kr::make_outline_corner_object_id("outline_corner", "Edge.Cuts", {17500.0, 10000.0}, 0.0);

    const kr::FindingWitness* w_top =
        res.finding_witnesses.find_witness("fab-rules.min-inside-radius|" + expected_id_top);
    const kr::FindingWitness* w_bot =
        res.finding_witnesses.find_witness("fab-rules.min-inside-radius|" + expected_id_bot);
    REQUIRE(w_top != nullptr);
    REQUIRE(w_bot != nullptr);

    CHECK(w_top->object_id == expected_id_top);
    CHECK(w_top->layer == "Edge.Cuts");
    CHECK(w_top->layer_span == "Edge.Cuts");
    CHECK(w_top->location_um.x == Approx(17500.0));
    CHECK(w_top->location_um.y == Approx(4250.0));
    REQUIRE(w_top->measured_value.has_value());
    CHECK(*w_top->measured_value == Approx(0.0));
    REQUIRE(w_top->limit_value.has_value());
    CHECK(*w_top->limit_value == Approx(0.25));
    CHECK(w_top->units == "mm");
    CHECK(w_top->unavailable_reason.empty());
    CHECK(w_top->geometry_state == kr::WitnessGeometryState::Linked);
    CHECK(w_top->highlight_allowed);

    // Also verify the concave circular cutout arc and oval slot witnesses exist and link cleanly.
    bool saw_arc = false;
    bool saw_slot = false;
    for (const auto& w : res.finding_witnesses.witnesses) {
        if (w.object_id.find("outline_arc") != std::string::npos) {
            saw_arc = true;
            CHECK(w.highlight_allowed);
            REQUIRE(w.measured_value.has_value());
            CHECK(*w.measured_value == Approx(0.125));
        }
        if (w.object_id.find("oval_slot") != std::string::npos) {
            saw_slot = true;
            CHECK(w.highlight_allowed);
            CHECK(w.reference == "J1:1");
            REQUIRE(w.measured_value.has_value());
            CHECK(*w.measured_value == Approx(0.15));
        }
    }
    CHECK(saw_arc);
    CHECK(saw_slot);

    // Selection resolves the exact feature, layer, and rule.
    const auto sel = kr::resolve_witness_selection(res.finding_witnesses, w_top->witness_id);
    CHECK(sel.found);
    CHECK(sel.highlight_allowed);
    CHECK(sel.object_id == expected_id_top);
    CHECK(sel.layer == "Edge.Cuts");
    CHECK(sel.rule_id == "fab-rules.min-inside-radius");

    // JSON and HTML reports link to the exact same object IDs and layer geometry.
    const std::string json = kr::format_unified_audit_json(res);
    const std::string html = kr::render_unified_audit_html(res);
    CHECK_THAT(json, ContainsSubstring("\"object_id\":\"" + expected_id_top + "\""));
    CHECK_THAT(json, ContainsSubstring("\"location_um\":[17500.000,4250.000]"));
    CHECK_THAT(json, ContainsSubstring("\"units\":\"mm\""));
    CHECK_THAT(html, ContainsSubstring("data-object-id=\"" + expected_id_top + "\""));
    CHECK_THAT(html, ContainsSubstring("data-layer=\"Edge.Cuts\""));
    CHECK_THAT(html, ContainsSubstring("class=\"hr-w-marker\""));
    CHECK_THAT(html, !ContainsSubstring("<script>"));
    CHECK_THAT(html, !ContainsSubstring("http://"));
    CHECK_THAT(html, !ContainsSubstring("https://"));
}

TEST_CASE("Item 170: coincident objects on different copper layers get distinct layer-scoped IDs and highlights",
          "[finding_locations][item170]") {
    // Coincident tracks/stubs at exact same (x, y) on F.Cu vs B.Cu, AND coincident blind vias
    // at (12, 10) mm spanning F.Cu..In1.Cu vs In2.Cu..B.Cu.
    const std::string raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" +
        make_stackup_4l() +
        "\t(net 0 \"\") (net 1 \"SIG_F\") (net 2 \"SIG_B\")\n"
        "\t(gr_rect (start 0 0) (end 24 20) (layer \"Edge.Cuts\"))\n"
        "\t(segment (start 4 6) (end 9 6) (width 0.2) (layer \"F.Cu\") (net 1))\n"
        "\t(segment (start 4 6) (end 9 6) (width 0.2) (layer \"B.Cu\") (net 2))\n"
        "\t(via blind (at 12 10) (size 0.4) (drill 0.1) (layers \"F.Cu\" \"In1.Cu\") (net 1))\n"
        "\t(via blind (at 12 10) (size 0.4) (drill 0.1) (layers \"In2.Cu\" \"B.Cu\") (net 2))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);
    kr::UnifiedAuditOptions opt;
    opt.board_name = "coincident_layers";
    opt.fab_drills.min_drill_um = 50.0;
    opt.fab_drills.max_aspect_ratio = 1.5;

    const kr::UnifiedAuditResult res = kr::run_unified_board_audit(pcb, nullptr, opt);

    const std::string id_via_top =
        kr::make_via_object_id("F.Cu..In1.Cu", "SIG_F", {12000.0, 10000.0}, 100.0, 400.0);
    const std::string id_via_bot =
        kr::make_via_object_id("In2.Cu..B.Cu", "SIG_B", {12000.0, 10000.0}, 100.0, 400.0);
    CHECK(id_via_top != id_via_bot);

    const auto* w_top = res.finding_witnesses.find_witness("fab-rules.max-drill-aspect|" + id_via_top);
    const auto* w_bot = res.finding_witnesses.find_witness("fab-rules.max-drill-aspect|" + id_via_bot);
    REQUIRE(w_top != nullptr);
    REQUIRE(w_bot != nullptr);
    CHECK(w_top->layer_span == "F.Cu..In1.Cu");
    CHECK(w_bot->layer_span == "In2.Cu..B.Cu");
    CHECK(w_top->location_um.x == Approx(w_bot->location_um.x));
    CHECK(w_top->location_um.y == Approx(w_bot->location_um.y));

    // Coincident orphan stubs on F.Cu vs B.Cu must also produce distinct layer-scoped object IDs.
    const std::string id_trk_f =
        kr::make_track_object_id("F.Cu", "SIG_F", {4000.0, 6000.0}, {9000.0, 6000.0}, 200.0);
    const std::string id_trk_b =
        kr::make_track_object_id("B.Cu", "SIG_B", {4000.0, 6000.0}, {9000.0, 6000.0}, 200.0);
    CHECK(id_trk_f != id_trk_b);

    const auto* w_stub_f = res.finding_witnesses.find_witness("orphan_stub|" + id_trk_f);
    const auto* w_stub_b = res.finding_witnesses.find_witness("orphan_stub|" + id_trk_b);
    REQUIRE(w_stub_f != nullptr);
    REQUIRE(w_stub_b != nullptr);
    CHECK(w_stub_f->layer == "F.Cu");
    CHECK(w_stub_b->layer == "B.Cu");

    const auto sel_f = kr::resolve_witness_selection(res.finding_witnesses, w_stub_f->witness_id);
    const auto sel_b = kr::resolve_witness_selection(res.finding_witnesses, w_stub_b->witness_id);
    CHECK(sel_f.highlight_allowed);
    CHECK(sel_b.highlight_allowed);
    CHECK(sel_f.object_id == id_trk_f);
    CHECK(sel_b.object_id == id_trk_b);
    CHECK(sel_f.layer == "F.Cu");
    CHECK(sel_b.layer == "B.Cu");

    const std::string json = kr::format_unified_audit_json(res);
    const std::string html = kr::render_unified_audit_html(res);
    CHECK_THAT(json, ContainsSubstring(id_via_top));
    CHECK_THAT(json, ContainsSubstring(id_via_bot));
    CHECK_THAT(json, ContainsSubstring(id_trk_f));
    CHECK_THAT(json, ContainsSubstring(id_trk_b));
    CHECK_THAT(html, ContainsSubstring("data-object-id=\"" + id_trk_f + "\" data-layer=\"F.Cu\""));
    CHECK_THAT(html, ContainsSubstring("data-object-id=\"" + id_trk_b + "\" data-layer=\"B.Cu\""));
    CHECK_THAT(html, ContainsSubstring("data-layer=\"F.Cu\""));
    CHECK_THAT(html, ContainsSubstring("data-layer=\"B.Cu\""));
}

TEST_CASE("Item 170: tied equal minima retain all findings and stay invariant under object reordering",
          "[finding_locations][item170]") {
    const std::string via_a = "\t(via (at 5 5) (size 0.5) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net 1))\n";
    const std::string via_b = "\t(via (at 15 5) (size 0.5) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net 1))\n";
    const std::string cut_a = "\t(gr_rect (start 2 10) (end 5 13) (layer \"Edge.Cuts\"))\n";
    const std::string cut_b = "\t(gr_rect (start 12 10) (end 15 13) (layer \"Edge.Cuts\"))\n";

    const std::string header =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" +
        make_stackup_2l() +
        "\t(net 0 \"\") (net 1 \"N1\")\n"
        "\t(gr_rect (start 0 0) (end 20 20) (layer \"Edge.Cuts\"))\n";

    const kr::KiCadPcb pcb_ab = kr::read_kicad_pcb(header + via_a + via_b + cut_a + cut_b + ")\n");
    const kr::KiCadPcb pcb_ba = kr::read_kicad_pcb(header + via_b + via_a + cut_b + cut_a + ")\n");

    kr::UnifiedAuditOptions opt;
    opt.board_name = "tie_invariance";
    opt.fab_drills.min_drill_um = 150.0;
    opt.fab_drills.max_aspect_ratio = 7.0;
    opt.board_audit.min_inside_radius_um = 250.0;

    const kr::UnifiedAuditResult res_ab = kr::run_unified_board_audit(pcb_ab, nullptr, opt);
    const kr::UnifiedAuditResult res_ba = kr::run_unified_board_audit(pcb_ba, nullptr, opt);

    // Geometry digest, primary witness, and canonical witness ordering are 100% invariant!
    CHECK(res_ab.finding_witnesses.board_geometry_digest == res_ba.finding_witnesses.board_geometry_digest);
    CHECK(res_ab.finding_witnesses.primary_witness_id == res_ba.finding_witnesses.primary_witness_id);
    REQUIRE(res_ab.finding_witnesses.witnesses.size() == res_ba.finding_witnesses.witnesses.size());
    for (std::size_t i = 0; i < res_ab.finding_witnesses.witnesses.size(); ++i) {
        const auto& a = res_ab.finding_witnesses.witnesses[i];
        const auto& b = res_ba.finding_witnesses.witnesses[i];
        CHECK(a.witness_id == b.witness_id);
        CHECK(a.object_id == b.object_id);
        CHECK(a.tie_rank == b.tie_rank);
        CHECK(a.tie_count == b.tie_count);
        CHECK(a.is_primary_witness == b.is_primary_witness);
        CHECK(a.measured_value == b.measured_value);
    }

    // Both tied ratio=8.0 drill findings are retained in canonical order.
    std::vector<const kr::FindingWitness*> aspect_ties;
    for (const auto& w : res_ab.finding_witnesses.witnesses) {
        if (w.rule_id == "fab-rules.max-drill-aspect") aspect_ties.push_back(&w);
    }
    REQUIRE(aspect_ties.size() == 2);
    CHECK(aspect_ties[0]->tie_count == 2);
    CHECK(aspect_ties[0]->tie_rank == 0);
    CHECK(aspect_ties[1]->tie_count == 2);
    CHECK(aspect_ties[1]->tie_rank == 1);
    CHECK(aspect_ties[0]->object_id < aspect_ties[1]->object_id);

    // Full formatted witness JSON & HTML are byte-identical under reordering.
    CHECK(kr::format_finding_witness_bundle_json(res_ab.finding_witnesses) ==
          kr::format_finding_witness_bundle_json(res_ba.finding_witnesses));
    CHECK(kr::render_finding_witness_html_section(res_ab.finding_witnesses, &res_ab.verdict) ==
          kr::render_finding_witness_html_section(res_ba.finding_witnesses, &res_ba.verdict));

    // Higher severity (major min-drill violation) always wins primary witness over advisory findings.
    const std::string tiny_via = "\t(via (at 18 18) (size 0.3) (drill 0.1) (layers \"F.Cu\" \"B.Cu\") (net 1))\n";
    const kr::KiCadPcb pcb_sev_1 = kr::read_kicad_pcb(header + via_a + tiny_via + ")\n");
    const kr::KiCadPcb pcb_sev_2 = kr::read_kicad_pcb(header + tiny_via + via_a + ")\n");
    const auto r1 = kr::run_unified_board_audit(pcb_sev_1, nullptr, opt);
    const auto r2 = kr::run_unified_board_audit(pcb_sev_2, nullptr, opt);
    CHECK(r1.finding_witnesses.primary_witness_id == r2.finding_witnesses.primary_witness_id);
    const auto* prim = r1.finding_witnesses.find_witness(r1.finding_witnesses.primary_witness_id);
    REQUIRE(prim != nullptr);
    CHECK(prim->rule_id == "fab-rules.min-drill");
    CHECK(prim->severity == kr::WitnessSeverity::Major);
}

TEST_CASE("Item 170: off-board probes, missing stackup, and stale or missing geometry refuse bogus highlights",
          "[finding_locations][item170]") {
    // Board with closed outline, cutout, and NO stackup!
    const std::string raw_no_stack =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "\t(general (thickness 1.6))\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(net 0 \"\") (net 1 \"N1\")\n"
        "\t(gr_rect (start 0 0) (end 20 20) (layer \"Edge.Cuts\"))\n"
        "\t(gr_rect (start 8 8) (end 12 12) (layer \"Edge.Cuts\"))\n"
        "\t(via (at 4 4) (size 0.5) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        "\t(via (at 35 35) (size 0.5) (drill 0.1) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw_no_stack);
    kr::UnifiedAuditOptions opt;
    opt.board_name = "missing_stack_and_probes";
    opt.fab_drills.min_drill_um = 150.0;
    opt.board_audit.witness_options.probes = {
        {{50000.0, 50000.0}, "F.Cu", "outside_probe"},
        {{10000.0, 10000.0}, "F.Cu", "cutout_probe"},
        {{4000.0, 4000.0}, "F.Cu", "onboard_probe"},
        {{4000.0, 4000.0}, "In1.Cu", "empty_layer_probe"},
    };

    const kr::UnifiedAuditResult res = kr::run_unified_board_audit(pcb, nullptr, opt);
    CHECK(std::string(res.fab_drills.aspect_status()) == "not_run");
    REQUIRE(res.fab_drills.aspect_unavailable.size() == 2);

    bool saw_missing_stack = false;
    bool saw_offboard_outside = false;
    bool saw_offboard_cutout = false;
    bool saw_empty_layer = false;
    bool saw_onboard_linked = false;
    bool saw_offboard_drill_viol = false;

    for (const auto& w : res.finding_witnesses.witnesses) {
        if (w.rule_id == "fab-rules.max-drill-aspect") {
            saw_missing_stack = true;
            CHECK_FALSE(w.measured_value.has_value());
            CHECK(w.unavailable_reason == "missing_stackup_thickness");
            CHECK(w.geometry_state == kr::WitnessGeometryState::Unavailable);
            CHECK_FALSE(w.highlight_allowed);
            const auto sel = kr::resolve_witness_selection(res.finding_witnesses, w.witness_id);
            CHECK(sel.found);
            CHECK_FALSE(sel.highlight_allowed);
            CHECK(sel.object_id.empty());
            CHECK(sel.refusal_reason == "missing_stackup_thickness");
        } else if (w.rule_id == "fab-rules.min-drill" && w.location_um.x > 30000.0) {
            saw_offboard_drill_viol = true;
            CHECK(w.geometry_state == kr::WitnessGeometryState::OffBoard);
            CHECK_FALSE(w.highlight_allowed);
            CHECK(w.unavailable_reason == "feature_outside_board_outline");
        } else if (w.rule_id == "board-probe.location") {
            if (w.reference == "outside_probe") {
                saw_offboard_outside = true;
                CHECK(w.geometry_state == kr::WitnessGeometryState::OffBoard);
                CHECK(w.unavailable_reason == "probe_outside_board_outline");
                CHECK_FALSE(w.measured_value.has_value());
                CHECK_FALSE(w.highlight_allowed);
            } else if (w.reference == "cutout_probe") {
                saw_offboard_cutout = true;
                CHECK(w.geometry_state == kr::WitnessGeometryState::OffBoard);
                CHECK(w.unavailable_reason == "probe_outside_board_outline");
                CHECK_FALSE(w.highlight_allowed);
            } else if (w.reference == "empty_layer_probe") {
                saw_empty_layer = true;
                CHECK(w.geometry_state == kr::WitnessGeometryState::Missing);
                CHECK(w.unavailable_reason == "no_object_on_requested_layer");
                CHECK_FALSE(w.highlight_allowed);
            } else if (w.reference == "onboard_probe") {
                saw_onboard_linked = true;
                CHECK(w.geometry_state == kr::WitnessGeometryState::Linked);
                CHECK(w.highlight_allowed);
                REQUIRE(w.measured_value.has_value());
                CHECK(*w.measured_value == Approx(0.0));
            }
        }
    }
    CHECK(saw_missing_stack);
    CHECK(saw_offboard_outside);
    CHECK(saw_offboard_cutout);
    CHECK(saw_empty_layer);
    CHECK(saw_onboard_linked);
    CHECK(saw_offboard_drill_viol);

    const std::string html = kr::render_unified_audit_html(res);
    CHECK_THAT(html, ContainsSubstring("Highlight refused:"));
    CHECK_THAT(html, ContainsSubstring("missing_stackup_thickness"));
    CHECK_THAT(html, ContainsSubstring("probe_outside_board_outline"));

    // Stale and missing geometry re-validation guard: move one via and remove cutout!
    kr::FindingWitnessBundle stale_bundle = res.finding_witnesses;
    const std::string mutated_raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "\t(general (thickness 1.6))\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(net 0 \"\") (net 1 \"N1\")\n"
        "\t(gr_rect (start 0 0) (end 20 20) (layer \"Edge.Cuts\"))\n"
        "\t(via (at 6 6) (size 0.5) (drill 0.2) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        ")\n";
    const auto mutated_geom = kr::build_board_geometry_snapshot(kr::read_kicad_pcb(mutated_raw));
    kr::revalidate_witness_bundle_geometry(stale_bundle, mutated_geom);
    for (const auto& w : stale_bundle.witnesses) {
        CHECK_FALSE(w.highlight_allowed);
        const auto sel = kr::resolve_witness_selection(stale_bundle, w.witness_id);
        CHECK_FALSE(sel.highlight_allowed);
        CHECK(sel.object_id.empty());
        CHECK(sel.layer.empty());
    }
    // Selecting an unknown witness ID also refuses cleanly.
    const auto unknown_sel = kr::resolve_witness_selection(stale_bundle, "does-not-exist");
    CHECK_FALSE(unknown_sel.found);
    CHECK_FALSE(unknown_sel.highlight_allowed);
    CHECK(unknown_sel.refusal_reason == "unknown_witness_id");

    // Board with no Edge.Cuts outline reports missing_board_outline for inside-corner check.
    const std::string no_outline_raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" + make_stackup_2l() + ")\n";
    const auto no_outline_res = kr::run_unified_board_audit(kr::read_kicad_pcb(no_outline_raw));
    const auto* missing_outline_w = no_outline_res.finding_witnesses.find_witness(
        "fab-rules.min-inside-radius|" + kr::make_board_scope_object_id("missing_outline"));
    REQUIRE(missing_outline_w != nullptr);
    CHECK(missing_outline_w->unavailable_reason == "missing_board_outline");
    CHECK_FALSE(missing_outline_w->highlight_allowed);
}

TEST_CASE("Phase Z results use the measured copper and keep missing data explicit", "[finding_locations][item530]") {
    using Status = kr::ObligationStatus;
    const auto pcb = kr::read_kicad_pcb("(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" +
                                        make_stackup_2l() + "(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\")))");
    kr::BoardAuditReport audit;
    auto& bridge = audit.power_stage_pours.members.emplace_back();
    bridge.family_id = "buck";
    bridge.zone_name = "bridge";
    bridge.net_name = "SW";
    bridge.required_terminals = 2;
    bridge.min_neck_um = 250;
    bridge.measured_neck_um = 310;
    bridge.all_terminals_connected = bridge.passed = true;
    auto& gate = audit.si.gate_loops.emplace_back();
    gate.loop_name = "high";
    gate.drive_net = "HG";
    gate.drive_layers = gate.return_layers = {"F.Cu"};
    gate.status = kr::CheckStatus::Fail;
    gate.max_allowed_loop_area_mm2 = 5;
    gate.loop_area_mm2 = 6;
    auto& tap = audit.sense_tap_audit.sense_taps.emplace_back();
    tap.sense_pin = "U1:1";
    tap.net = "OUT";
    tap.tap_checked = true;
    tap.dist_to_allowed_um = 0;
    tap.first_junction_um = kr::Vec2{3000, 4000};
    tap.first_junction_layer = "B.Cu";
    tap.tap_radius_um = 750;
    auto& loop = audit.commutation_loops.loops.emplace_back();
    loop.name = "main";
    loop.switch_net = "SW";
    loop.geometry_ok = true;
    loop.planar_loop_area_mm2 = 9;
    const auto rows = kr::build_finding_witness_bundle(pcb, audit).obligations;
    REQUIRE(rows.size() == 5);
    CHECK(rows[0].status == Status::Verified);
    CHECK(rows[0].measured_value == 0.31);
    CHECK(rows[0].limit_value == 0.25);
    CHECK(rows[1].status == Status::Violated);
    CHECK(rows[1].units == "mm2");
    CHECK(rows[1].measured_value == 6);
    CHECK(rows[1].limit_value == 5);
    CHECK(rows[2].status == Status::Verified);
    CHECK(rows[2].measured_value == 0);
    CHECK(rows[2].limit_value == 0.75);
    CHECK(rows[2].location_um.y == 4000);
    CHECK(rows[2].layer == "B.Cu");
    CHECK(rows[3].status == Status::Unassessed);
    CHECK(rows[3].unavailable_reason == "missing_calibrated_inductance");
    CHECK(rows[3].measured_value == 9);
    CHECK(rows[3].units == "mm2");
    CHECK_FALSE(rows[3].limit_value);
    CHECK(rows[4].status == Status::Unassessed);

    bridge.required_terminals = 1;
    gate = {};
    tap.tap_checked = false;
    tap.dist_to_allowed_um.reset();
    loop.geometry_ok = false;
    loop.geometry_refusal_reason = "No return path.";
    const auto missing = kr::build_finding_witness_bundle(pcb, audit).obligations;
    REQUIRE(missing.size() == 5);
    CHECK_FALSE(missing[0].measured_value);
    CHECK(missing[0].unavailable_reason == "missing_bridge_measurement");
    CHECK(missing[1].unavailable_reason == "gate_loop_unavailable");
    CHECK(missing[2].unavailable_reason == "missing_sense_junction");
    CHECK(missing[3].message == loop.geometry_refusal_reason);
    for (const auto& ob : missing) CHECK(ob.status == Status::Unassessed);

    kr::FindingWitnessOptions opt;
    opt.electrical_intent.commutation_loops.push_back({"main", "SW", "GND", 3.0, 4.0});
    const auto explicit_rows = kr::build_finding_witness_bundle(pcb, audit, nullptr, nullptr, opt).obligations;
    REQUIRE(explicit_rows.size() == 5);
    CHECK(explicit_rows[3].status == Status::Violated);
    CHECK(explicit_rows[3].units == "nH");
}

TEST_CASE("The audit command sends the gate and sense contracts to both reports", "[finding_locations][item530]") {
    TempDir tmp("phase_z");
    const std::string text = "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" + make_stackup_2l() +
        "(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\")) (net 1 \"SW\") (net 2 \"GND\"))";
    const auto pcb = tmp.write("board.kicad_pcb", text);
    const auto plan = tmp.write("plan.json", R"({
      "schema_version":1, "kind":"hyperroute_pipeline_plan", "name":"test",
      "gate_loops":[{"name":"drive","drive_net":"SW","return_net":"GND"}],
      "sense_taps":[{"name":"sense","sense_pin":"U1:1","allowed_tap_pads":["C1:1"]}],
      "stages":[{"id":"route","stage":"route"},{"id":"verify","stage":"verify"}]
    })");
    std::string out, err;
    const auto json = tmp.at("audit.json"), html = tmp.at("report.html");
    const int rc = run_cli_args({"--pcb-in", pcb, "--plan", plan, "--audit-json", json, "--report-html", html}, out, err);
    INFO(err);
    REQUIRE(rc != kr::kExitUsage);
    for (const auto& report : {read_text_file(json), read_text_file(html)}) {
        CHECK_THAT(report, ContainsSubstring("electrical-intent.gate-return-loop|drive|"));
        CHECK_THAT(report, ContainsSubstring("electrical-intent.kelvin-sense-tap|sense|"));
    }
    CHECK_THAT(read_text_file(html), ContainsSubstring("data-obligation-status=\"violated\""));
    CHECK(read_text_file(pcb) == text);
}

TEST_CASE("Item 170: clean board has zero fab findings, explicit unassessed electrical obligations, and zero mutations",
          "[finding_locations][item170]") {
    const std::string clean_pcb_text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" +
        make_stackup_2l() +
        "\t(net 0 \"\") (net 1 \"SW\") (net 2 \"HG\") (net 3 \"GND\") (net 4 \"FB\")\n"
        "\t(gr_rect (start 0 0) (end 30 20) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 5 10)\n"
        "\t\t(property \"Reference\" \"R1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"SW\")))\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 15 10)\n"
        "\t\t(property \"Reference\" \"R2\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"SW\")))\n"
        "\t(segment (start 5 10) (end 15 10) (width 1.2) (layer \"F.Cu\") (net 1))\n"
        "\t(segment (start 5 14) (end 12 14) (width 0.3) (layer \"F.Cu\") (net 2))\n"
        "\t(segment (start 5 15) (end 12 15) (width 0.4) (layer \"B.Cu\") (net 3))\n"
        "\t(footprint \"C\" (layer \"F.Cu\") (at 20 10)\n"
        "\t\t(property \"Reference\" \"C6\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 4 \"FB\")))\n"
        "\t(segment (start 20 10) (end 24 10) (width 0.2) (layer \"F.Cu\") (net 4))\n"
        ")\n";

    // Run via CLI to prove read-only files on disk are never mutated.
    TempDir tmp("clean_board");
    const std::string pcb_path = tmp.write("clean.kicad_pcb", clean_pcb_text);
    const std::string json_path = tmp.at("audit.json");
    const std::string html_path = tmp.at("audit.html");

    std::string out;
    std::string err;
    const int code = run_cli_args({"--pcb-in", pcb_path, "--audit-json", json_path, "--report-html", html_path},
                                  out, err);
    INFO(err);
    CHECK(code == kr::kExitOk);
    CHECK(read_text_file(pcb_path) == clean_pcb_text);

    const std::string json = read_text_file(json_path);
    const std::string html = read_text_file(html_path);
    CHECK_THAT(json, ContainsSubstring("\"clean_drc_implies_electrical_signoff\": false"));
    CHECK_THAT(json, ContainsSubstring("\"electrical-intent.power-stage-bridge\""));
    CHECK_THAT(json, ContainsSubstring("\"electrical-intent.gate-return-loop\""));
    CHECK_THAT(json, ContainsSubstring("\"electrical-intent.kelvin-sense-tap\""));
    CHECK_THAT(json, ContainsSubstring("\"electrical-intent.commutation-loop\""));
    CHECK_THAT(json, ContainsSubstring("\"electrical-intent.thermal-dc-signoff\""));
    CHECK_THAT(json, ContainsSubstring("\"unassessed\":5,\"verified\":0,\"violated\":0"));
    CHECK_THAT(html, ContainsSubstring("Clean DRC does not imply thermal or inductance sign-off."));
    CHECK_THAT(html, ContainsSubstring("calibrated_partial_inductance_model"));
    CHECK_THAT(html, ContainsSubstring("operating_dc_loads"));

    // Now test explicit electrical-intent contracts: verified, violated, and unassessed paths!
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(clean_pcb_text);
    kr::UnifiedAuditOptions opt;
    opt.board_name = "electrical_intent_contracts";
    opt.board_audit.witness_options.electrical_intent.power_bridges = {
        {"sw_pass", "SW", 1.0, "F.Cu", true},
        {"sw_fail", "SW", 2.0, "F.Cu", true},
        {"sw_unassessed", "SW", 1.0, "F.Cu", false},
        {"missing_net", "VOUT_ABSENT", 1.0, "F.Cu", true},
    };
    opt.board_audit.witness_options.electrical_intent.gate_returns = {
        {"hg_pass", "HG", "GND", 10.0, 2.0},
        {"hg_fail", "HG", "GND", 5.0, 2.0},
        {"hg_missing", "HG_NONE", "GND", 10.0, 2.0},
        {"hg_incomplete", "", "GND", 0.0, 0.0},
    };
    opt.board_audit.witness_options.electrical_intent.kelvin_senses = {
        {"fb_pass", "FB", "SW", "C6", "1", 0.5},
        {"fb_missing_pad", "FB", "SW", "C99", "1", 0.5},
        {"fb_incomplete", "", "SW", "", "", 0.0},
    };
    opt.board_audit.witness_options.electrical_intent.commutation_loops = {
        {"sw_loop_pass", "SW", "GND", 12.0, 8.5},
        {"sw_loop_fail", "SW", "GND", 5.0, 8.5},
        {"sw_loop_uncal", "SW", "GND", 12.0, std::nullopt},
    };
    opt.board_audit.witness_options.electrical_intent.thermal_dc = kr::ThermalDcSignoffInput{
        true, true, 30.0, 18.0, 50.0, 22.0,
    };

    const kr::UnifiedAuditResult res = kr::run_unified_board_audit(pcb, nullptr, opt);
    int verified_cnt = 0;
    int violated_cnt = 0;
    int unassessed_cnt = 0;
    std::string verified_ob_id;
    std::string unassessed_ob_id;
    for (const auto& ob : res.finding_witnesses.obligations) {
        if (ob.status == kr::ObligationStatus::Verified) {
            ++verified_cnt;
            if (ob.highlight_allowed && verified_ob_id.empty()) verified_ob_id = ob.obligation_id;
        } else if (ob.status == kr::ObligationStatus::Violated) {
            ++violated_cnt;
        } else {
            ++unassessed_cnt;
            CHECK_FALSE(ob.missing_assumptions.empty());
            CHECK_FALSE(ob.highlight_allowed);
            if (unassessed_ob_id.empty()) unassessed_ob_id = ob.obligation_id;
        }
    }
    CHECK(verified_cnt >= 5);
    CHECK(violated_cnt >= 4);
    CHECK(unassessed_cnt >= 4);

    // Selecting a verified linked obligation highlights its exact object; unassessed refuses highlight.
    REQUIRE_FALSE(verified_ob_id.empty());
    REQUIRE_FALSE(unassessed_ob_id.empty());
    const auto sel_ok = kr::resolve_witness_selection(res.finding_witnesses, verified_ob_id);
    CHECK(sel_ok.found);
    CHECK(sel_ok.is_obligation);
    CHECK(sel_ok.highlight_allowed);
    CHECK_FALSE(sel_ok.object_id.empty());

    const auto sel_un = kr::resolve_witness_selection(res.finding_witnesses, unassessed_ob_id);
    CHECK(sel_un.found);
    CHECK(sel_un.is_obligation);
    CHECK_FALSE(sel_un.highlight_allowed);
    CHECK(sel_un.object_id.empty());

    // Thermal sign-off violation path (temperature rise or IR drop over limit).
    opt.board_audit.witness_options.electrical_intent.thermal_dc = kr::ThermalDcSignoffInput{
        true, true, 15.0, 28.0, 50.0, 20.0,
    };
    const auto res_hot = kr::run_unified_board_audit(pcb, nullptr, opt);
    bool saw_hot_viol = false;
    for (const auto& ob : res_hot.finding_witnesses.obligations) {
        if (ob.domain == kr::ElectricalIntentDomain::ThermalDcSignoff) {
            saw_hot_viol = (ob.status == kr::ObligationStatus::Violated);
        }
    }
    CHECK(saw_hot_viol);

    // Stale geometry revalidation also blocks obligation highlights.
    auto ob_bundle = res.finding_witnesses;
    kr::BoardGeometrySnapshot empty_geom;
    empty_geom.geometry_digest = "stale000000000000";
    kr::revalidate_witness_bundle_geometry(ob_bundle, empty_geom);
    const auto sel_stale_ob = kr::resolve_witness_selection(ob_bundle, verified_ob_id);
    CHECK_FALSE(sel_stale_ob.highlight_allowed);
    CHECK(sel_stale_ob.object_id.empty());
}

TEST_CASE("Item 170: dismissed or hidden HTML and UI state never changes board eligibility or verdict",
          "[finding_locations][item170]") {
    const std::string failing_pcb_text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" +
        make_stackup_2l() +
        "\t(net 0 \"\") (net 1 \"A\") (net 2 \"B\")\n"
        "\t(gr_rect (start 0 0) (end 20 20) (layer \"Edge.Cuts\"))\n"
        "\t(gr_rect (start 2 2) (end 6 6) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"R1\")\n"
        "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.0 1.0) (drill 0.1) (layers \"*.Cu\") (net 1 \"A\")))\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 16 10)\n"
        "\t\t(property \"Reference\" \"R2\")\n"
        "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.0 1.0) (drill 0.1) (layers \"*.Cu\") (net 1 \"A\")))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(failing_pcb_text);
    kr::UnifiedAuditOptions opt;
    opt.board_name = "dismissal_invariance";
    opt.strict_fab_drills = true;
    opt.fab_drills.min_drill_um = 150.0;
    opt.fab_drills.max_aspect_ratio = 8.0;

    const kr::UnifiedAuditResult res = kr::run_unified_board_audit(pcb, nullptr, opt);
    REQUIRE(res.verdict.verdict == kr::BoardVerdict::DrcFailed);
    REQUIRE(res.verdict.exit_code == kr::kExitDrcFailed);
    REQUIRE_FALSE(res.finding_witnesses.witnesses.empty());

    kr::WitnessUiState empty_ui;
    kr::WitnessUiState dismiss_all_ui;
    for (const auto& w : res.finding_witnesses.witnesses) {
        dismiss_all_ui.dismissed_witness_ids.push_back(w.witness_id);
    }
    dismiss_all_ui.hidden_categories = {"fabrication", "hygiene", "signal_integrity", "decoupling"};

    const auto elig_before = kr::evaluate_eligibility_with_ui_state(res.verdict, res.finding_witnesses, empty_ui);
    const auto elig_after = kr::evaluate_eligibility_with_ui_state(res.verdict, res.finding_witnesses, dismiss_all_ui);

    CHECK(elig_before.verdict == elig_after.verdict);
    CHECK(elig_before.verdict_name == elig_after.verdict_name);
    CHECK(elig_before.exit_code == elig_after.exit_code);
    CHECK(elig_before.eligible == elig_after.eligible);
    CHECK_FALSE(elig_after.eligible);
    CHECK(elig_before.total_findings == elig_after.total_findings);
    CHECK(elig_before.active_findings == elig_after.active_findings);
    CHECK(elig_after.active_findings == elig_after.total_findings);
    CHECK(elig_before.visually_hidden_findings == 0);
    CHECK(elig_after.visually_hidden_findings == elig_after.total_findings);
    CHECK_FALSE(elig_after.ui_state_mutated_eligibility);

    // Selecting a visually hidden witness still resolves faithfully while marking visually_hidden=true.
    const auto sel_hidden = kr::resolve_witness_selection(
        res.finding_witnesses, res.finding_witnesses.primary_witness_id, dismiss_all_ui);
    CHECK(sel_hidden.found);
    CHECK(sel_hidden.visually_hidden);
    CHECK(sel_hidden.highlight_allowed);

    const std::string html = kr::render_unified_audit_html(res);
    CHECK_THAT(html, ContainsSubstring("hr-w-hide-input"));
    CHECK_THAT(html, ContainsSubstring("data-ui-dismissal-policy=\"visual_only_eligibility_unchanged\""));
    CHECK_THAT(html, ContainsSubstring("data-eligibility-verdict=\"drc-failed\""));
    CHECK_THAT(html, ContainsSubstring("data-eligibility-exit-code=\"3\""));
}

TEST_CASE("Item 170: board audit SI, hygiene, and decoupling witnesses link cleanly into JSON and HTML",
          "[finding_locations][item170]") {
    const std::string pcb_text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n" +
        make_stackup_2l() +
        "\t(net 0 \"\") (net 1 \"+3V3\") (net 2 \"GND\") (net 3 \"CLK\")\n"
        "\t(gr_rect (start 0 0) (end 40 30) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"IC\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"+3V3\"))\n"
        "\t\t(pad \"2\" smd rect (at 2 0) (size 1 1) (layers \"F.Cu\") (net 2 \"GND\"))\n"
        "\t\t(pad \"3\" smd rect (at 4 0) (size 1 1) (layers \"F.Cu\") (net 3 \"CLK\"))\n"
        "\t\t(pad \"4\" smd rect (at 6 0) (size 1 1) (layers \"F.Cu\") (net 2 \"GND\")))\n"
        "\t(segment (start 14 10) (end 28 10) (width 0.15) (layer \"F.Cu\") (net 3))\n"
        "\t(via (at 28 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 3))\n"
        "\t(segment (start 28 10) (end 34 10) (width 0.15) (layer \"B.Cu\") (net 3))\n"
        "\t(via (at 20 20) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
    kr::UnifiedAuditOptions opt;
    opt.board_name = "full_categories";
    kr::SiNetTarget target;
    target.pattern = "CLK";
    target.target_ohm = 50.0;
    target.tolerance_ohm = 2.0;
    opt.board_audit.si.targets.push_back(target);
    opt.board_audit.si.audit_all_signal_nets_for_ref_and_return = true;

    const kr::UnifiedAuditResult res = kr::run_unified_board_audit(pcb, nullptr, opt);
    bool saw_si = false;
    bool saw_hygiene = false;
    bool saw_decoupling = false;
    for (const auto& w : res.finding_witnesses.witnesses) {
        if (w.category == "signal_integrity") saw_si = true;
        if (w.category == "hygiene") saw_hygiene = true;
        if (w.category == "decoupling") saw_decoupling = true;
    }
    CHECK(saw_si);
    CHECK(saw_hygiene);
    CHECK(saw_decoupling);

    const std::string board_json = kr::format_board_audit_json(res.board_audit);
    CHECK_THAT(board_json, ContainsSubstring("\"finding_witnesses\":"));
    CHECK_THAT(board_json, ContainsSubstring("\"si.impedance-deviation\""));
    CHECK_THAT(board_json, ContainsSubstring("\"dangling_via\""));
    CHECK_THAT(kr::format_unified_audit_json(res), ContainsSubstring("\"decoupling-review.net-uncoupled\""));
}

TEST_CASE("Item 170: canonical IDs, escaping, arc outlines, partial spans, and obligation edge cases",
          "[finding_locations][item170]") {
    // Exercise enum string helpers and canonical ID symmetries.
    CHECK(std::string(kr::witness_severity_str(kr::WitnessSeverity::Error)) == "error");
    CHECK(std::string(kr::witness_severity_str(kr::WitnessSeverity::Major)) == "major");
    CHECK(std::string(kr::witness_severity_str(kr::WitnessSeverity::Warning)) == "warning");
    CHECK(std::string(kr::witness_severity_str(kr::WitnessSeverity::Advisory)) == "advisory");
    CHECK(std::string(kr::witness_severity_str(kr::WitnessSeverity::Info)) == "info");

    CHECK(std::string(kr::witness_geometry_state_str(kr::WitnessGeometryState::Linked)) == "linked");
    CHECK(std::string(kr::witness_geometry_state_str(kr::WitnessGeometryState::Stale)) == "stale");
    CHECK(std::string(kr::witness_geometry_state_str(kr::WitnessGeometryState::Missing)) == "missing");
    CHECK(std::string(kr::witness_geometry_state_str(kr::WitnessGeometryState::OffBoard)) == "off_board");
    CHECK(std::string(kr::witness_geometry_state_str(kr::WitnessGeometryState::Unavailable)) == "unavailable");

    CHECK(std::string(kr::obligation_status_str(kr::ObligationStatus::Verified)) == "verified");
    CHECK(std::string(kr::obligation_status_str(kr::ObligationStatus::Violated)) == "violated");
    CHECK(std::string(kr::obligation_status_str(kr::ObligationStatus::Unassessed)) == "unassessed");

    CHECK(std::string(kr::electrical_intent_domain_str(kr::ElectricalIntentDomain::PowerStageBridge)) ==
          "power_stage_bridge");
    CHECK(std::string(kr::electrical_intent_domain_str(kr::ElectricalIntentDomain::GateReturnLoop)) ==
          "gate_return_loop");
    CHECK(std::string(kr::electrical_intent_domain_str(kr::ElectricalIntentDomain::KelvinSenseTap)) ==
          "kelvin_sense_tap");
    CHECK(std::string(kr::electrical_intent_domain_str(kr::ElectricalIntentDomain::CommutationLoop)) ==
          "commutation_loop");
    CHECK(std::string(kr::electrical_intent_domain_str(kr::ElectricalIntentDomain::ThermalDcSignoff)) ==
          "thermal_dc_signoff");
    CHECK(std::string(kr::electrical_intent_rule_id(kr::ElectricalIntentDomain::PowerStageBridge)) ==
          "electrical-intent.power-stage-bridge");
    CHECK(std::string(kr::electrical_intent_rule_id(kr::ElectricalIntentDomain::GateReturnLoop)) ==
          "electrical-intent.gate-return-loop");
    CHECK(std::string(kr::electrical_intent_rule_id(kr::ElectricalIntentDomain::KelvinSenseTap)) ==
          "electrical-intent.kelvin-sense-tap");
    CHECK(std::string(kr::electrical_intent_rule_id(kr::ElectricalIntentDomain::CommutationLoop)) ==
          "electrical-intent.commutation-loop");
    CHECK(std::string(kr::electrical_intent_rule_id(kr::ElectricalIntentDomain::ThermalDcSignoff)) ==
          "electrical-intent.thermal-dc-signoff");

    // Quantization handles -0.0, NaN, and Inf deterministically.
    CHECK(kr::quantize_um_to_nm(-0.0) == 0);
    CHECK(kr::quantize_um_to_nm(std::numeric_limits<double>::quiet_NaN()) == 0);
    CHECK(kr::quantize_um_to_nm(std::numeric_limits<double>::infinity()) == 0);

    // Track and feature IDs are endpoint-order invariant and layer-scoped.
    CHECK(kr::make_track_object_id("F.Cu", "NET1", {1000.0, 2000.0}, {5000.0, 6000.0}, 200.0) ==
          kr::make_track_object_id("F.Cu", "NET1", {5000.0, 6000.0}, {1000.0, 2000.0}, 200.0));
    CHECK(kr::make_feature_object_id("stub", "F.Cu", "N", "R1:1", {1000.0, 2000.0}, kr::Vec2{5000.0, 6000.0}) ==
          kr::make_feature_object_id("stub", "F.Cu", "N", "R1:1", {5000.0, 6000.0}, kr::Vec2{1000.0, 2000.0}));
    CHECK(kr::canonical_layer_span({}, {"F.Cu", "B.Cu"}) == "unknown");
    CHECK(kr::canonical_layer_span({"B.Cu", "F.Cu"}, {"F.Cu", "In1.Cu", "B.Cu"}) == "F.Cu..B.Cu");

    // Partial via span with missing dielectric thickness, zero-drill via, routed copper arc,
    // concave Edge.Cuts arc, Kelvin tap violation, and IR-drop violation.
    const std::string edge_pcb_text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "\t(general (thickness 1.6))\n"
        "\t(layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(setup (stackup\n"
        "\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t(layer \"dielectric 1\" (type \"prepreg\"))\n"
        "\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.02))\n"
        "\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.16) (epsilon_r 4.5))\n"
        "\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.02))\n"
        "\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.145) (epsilon_r 4.3))\n"
        "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))))\n"
        "\t(net 0 \"\") (net 1 \"FB\") (net 2 \"SW\")\n"
        "\t(gr_line (start 0 0) (end 20 0) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 20 0) (end 20 20) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 20 20) (end 0 20) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 0 20) (end 0 0) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 4 6) (end 8 6) (layer \"Edge.Cuts\"))\n"
        "\t(gr_arc (start 8 6) (mid 8.2 6.2) (end 8 6.4) (layer \"Edge.Cuts\"))\n"
        "\t(gr_line (start 8 6.4) (end 4 6.4) (layer \"Edge.Cuts\"))\n"
        "\t(gr_arc (start 4 6.4) (mid 3.8 6.2) (end 4 6) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"C\" (layer \"F.Cu\") (at 15 15)\n"
        "\t\t(property \"Reference\" \"C1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"FB\")))\n"
        "\t(footprint \"H\" (layer \"F.Cu\") (at 15 5)\n"
        "\t\t(property \"Reference\" \"H1\")\n"
        "\t\t(pad \"1\" np_thru_hole circle (at 0 0) (size 7.5 7.5) (drill 7.0) (layers \"*.Cu\")))\n"
        "\t(segment (start 2 15) (end 6 15) (width 0.2) (layer \"F.Cu\") (net 1))\n"
        "\t(arc (start 2 12) (mid 4 11) (end 6 12) (width 0.4) (layer \"F.Cu\") (net 2))\n"
        "\t(via blind (at 10 10) (size 0.4) (drill 0.1) (layers \"F.Cu\" \"In1.Cu\") (net 2))\n"
        "\t(via (at 12 10) (size 0.4) (drill 0.0) (layers \"F.Cu\" \"B.Cu\") (net 2))\n"
        ")\n";

    const kr::KiCadPcb pcb = kr::read_kicad_pcb(edge_pcb_text);
    kr::UnifiedAuditOptions opt;
    opt.board_name = "edge_cases";
    opt.board_audit.min_inside_radius_um = 250.0;
    opt.board_audit.witness_options.electrical_intent.kelvin_senses = {
        {"fb_far\b\f\n\r\t\"<bad>&'\\\x01", "FB", "SW", "C1", "1", 1.0},
    };
    opt.board_audit.witness_options.electrical_intent.thermal_dc = kr::ThermalDcSignoffInput{
        true, true, 40.0, 20.0, 10.0, 25.0,
    };

    const auto res = kr::run_unified_board_audit(pcb, nullptr, opt);
    bool saw_span_unavail = false;
    bool saw_zero_drill_unavail = false;
    for (const auto& u : res.fab_drills.aspect_unavailable) {
        if (u.reason == "missing_via_span_thickness") saw_span_unavail = true;
        if (u.reason == "non_positive_drill_diameter") saw_zero_drill_unavail = true;
    }
    CHECK(saw_span_unavail);
    CHECK(saw_zero_drill_unavail);

    bool saw_kelvin_viol = false;
    bool saw_ir_viol = false;
    for (const auto& ob : res.finding_witnesses.obligations) {
        if (ob.domain == kr::ElectricalIntentDomain::KelvinSenseTap &&
            ob.status == kr::ObligationStatus::Violated) {
            saw_kelvin_viol = true;
        }
        if (ob.domain == kr::ElectricalIntentDomain::ThermalDcSignoff &&
            ob.status == kr::ObligationStatus::Violated) {
            saw_ir_viol = true;
        }
    }
    CHECK(saw_kelvin_viol);
    CHECK(saw_ir_viol);

    const std::string json = kr::format_unified_audit_json(res);
    const std::string html = kr::render_unified_audit_html(res);
    CHECK_THAT(json, ContainsSubstring("\\u0001"));
    CHECK_THAT(json, ContainsSubstring("missing_via_span_thickness"));
    CHECK_THAT(html, !ContainsSubstring("<script>"));
    CHECK_THAT(html, ContainsSubstring("&lt;bad&gt;&amp;&#39;"));
}
