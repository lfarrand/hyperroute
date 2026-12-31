// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/audit_report.hpp"
#include "kr/backdrill.hpp"
#include "kr/cli.hpp"
#include "kr/cross_format.hpp"
#include "kr/field_mesh.hpp"
#include "kr/kicad_pcb_stream.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <fstream>
#include <random>
#include <sstream>

using namespace kr;
using Catch::Approx;
namespace {
std::string board(std::string body) {
    auto text = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/backdrill.kicad_pcb").raw_text;
    text.resize(text.find("(footprint"));
    text.replace(text.find("0.2", text.find("dielectric 4")), 3, "0.3");
    text.replace(text.find("1.12"), 4, "1.22");
    for (std::size_t at = 0; (at = text.find("(layer \"dielectric", at)) != std::string::npos;) {
        at = text.find("(thickness", at);
        text.insert(at, "(epsilon_r 4) (loss_tangent 0.02) (material \"FR4\") ");
    }
    return text + body + ")";
}

const CutLimits job{5, 8, 10, 20};
const ViaCuts both{1, 4, 0.7, 0.8};
const std::string primary = R"((backdrill (size 0.7) (layers "F.Cu" "In1.Cu")))";
const std::string secondary = R"((tertiary_drill (size 0.8) (layers "B.Cu" "In4.Cu")))";

KiCadPcb barrel(const std::string& cuts = "", const std::string& extra = "") {
    return read_kicad_pcb(board(R"((via (at 5 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu")
        (uuid "original") (net "A") )" + cuts + R"()
        (segment (start 4 5) (end 6 5) (layer "In2.Cu") (width 0.2) (net "A"))
        (segment (start 4 5) (end 6 5) (layer "In3.Cu") (width 0.2) (net "A")))" + extra));
}

std::string coupon() {
    return R"((footprint "R_0603" (layer "F.Cu") (at 2 4)
        (property "Reference" "R1") (property "Value" "47R")
        (pad "1" smd rect (at 0 0) (size 1 0.5) (layers "F.Cu") (net "Dα"))
        (pad "2" smd oval (at 2 0) (size 1 0.5) (layers "F.Cu") (net "OUT")))
        (footprint "Header" (layer "F.Cu") (at 2 8) (property "Reference" "J1")
        (pad "1" thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu") (net "Dα")))
        (segment (start 2 4) (end 2 8) (width 0.2) (layer "F.Cu") (net "Dα"))
        (segment (start 4 4) (end 5 4) (width 0.2) (layer "F.Cu") (net "OUT")))";
}

KiCadPcb routed(const std::string& extra = "") {
    return read_kicad_pcb(board(coupon() + R"(
        (via blind (at 5 4) (size 0.6) (drill 0.3) (layers "F.Cu" "In2.Cu") (net "OUT"))
        (arc (start 5 4) (mid 6 5) (end 7 4) (width 0.2) (layer "In2.Cu") (net "OUT"))
        (zone (net "GND") (layer "In3.Cu")
          (polygon (pts (xy 10 10) (xy 20 10) (xy 20 20) (xy 10 20)))
          (polygon (pts (xy 12 12) (xy 12 14) (xy 14 14) (xy 14 12)))
          (filled_polygon (layer "In3.Cu") (pts (xy 10 10) (xy 12 12) (xy 12 14)
            (xy 14 14) (xy 14 12) (xy 12 12) (xy 10 10) (xy 20 10) (xy 20 20) (xy 10 20))))
        )" + extra));
}

void refused(const KiCadPcb& pcb, const std::string& reason) {
    const auto result = export_hyp(pcb);
    REQUIRE_FALSE(result.ok());
    REQUIRE_FALSE(result.losses.empty());
    const auto& loss = result.losses.back();
    INFO(loss.object_id << " " << loss.reason);
    CHECK(loss.disposition == HypDisposition::Refused);
    CHECK_FALSE(loss.object_id.empty());
    CHECK((loss.reason + loss.object_id).find(reason) != std::string::npos);
    CHECK(result.counts.nets == 0);
}
}  // namespace

TEST_CASE("Both native drill slots survive edits, readback and independent process limits", "[item742]") {
    const auto checked = check_native_backdrills(barrel(primary + secondary), job);
    const auto& b = checked.barrels.at(0);
    CHECK(b.cuts == both);
    CHECK(b.conductive == LayerSpan{2, 3});
    CHECK(checked.pcb.vias[0].span_layers == std::vector<std::string>{"In2.Cu", "In3.Cu"});
    REQUIRE(b.top);
    REQUIRE(b.bottom);
    CHECK(b.top_residual_stub_mm == Approx(0.22));
    CHECK(b.bottom_residual_stub_mm == Approx(0.32));
    CHECK(b.top->min_um == 215);
    CHECK(b.top->max_um == 225);
    CHECK(b.bottom->min_um == 312);
    CHECK(b.bottom->max_um == 328);
    CHECK(b.top->contact_layer == "In2.Cu");
    CHECK(b.bottom->contact_layer == "In3.Cu");
    REQUIRE(b.top->quarter_wave_ghz);
    REQUIRE(b.bottom->quarter_wave_ghz);
    CHECK(*b.top->quarter_wave_ghz == Approx(299792.458 / (8 * 220)));
    CHECK(*b.bottom->quarter_wave_ghz == Approx(299792.458 / (8 * 320)));
    REQUIRE(checked.plan.files.size() == 2);
    CHECK(checked.plan.files.at("backdrill-top-1.drl").find("T01C0.700000") != std::string::npos);
    CHECK(checked.plan.files.at("backdrill-bottom-2.drl").find("T01C0.800000") != std::string::npos);
    CHECK(checked.plan.groups[0].depth_um == 230);
    CHECK(checked.plan.groups[1].depth_um == 230);
    CHECK(checked.plan.schedule.find(",328.000000") != std::string::npos);
    auto returned = checked.plan.files;
    std::swap(returned.begin()->second, returned.rbegin()->second);
    CHECK_THROWS(verify_backdrills(checked.plan, returned));

    for (const auto& cuts : {ViaCuts{}, ViaCuts{1, -1, 0.7, 0}, ViaCuts{-1, 4, 0, 0.8}, both}) {
        auto first = edit_native_backdrill(barrel(), 0, {5000, 5000}, 600, 300, cuts, job);
        auto moved = edit_native_backdrill(first.pcb, 0, {5150, 5000}, 650, 350, cuts, job);
        auto again = check_native_backdrills(read_kicad_pcb(moved.pcb.raw_text), job);
        CHECK(again.barrels.at(0).cuts == cuts);
        CHECK(again.pcb.vias[0].uuid == "original");
        CHECK(again.pcb.vias[0].size_um == 650);
        CHECK(again.pcb.vias[0].drill_um == 350);
        CHECK(again.pcb.vias[0].position_um.x == 5150);
        CHECK(again.plan.files == moved.plan.files);
        for (const auto& file : again.plan.files) CHECK(file.second.find("X5.150000Y-5.000000") != std::string::npos);
    }
    auto shorter = edit_native_backdrill(checked.pcb, 0, {5000, 5000}, 600, 300, {0, 4, 0.7, 0.8}, job);
    CHECK(shorter.barrels[0].conductive == LayerSpan{1, 3});
    CHECK(shorter.barrels[0].top_residual_stub_mm == Approx(0.44));
    CHECK_THROWS(edit_native_backdrill(checked.pcb, 0, {}, 600, 300, {}, job));
}

TEST_CASE("Both readers and the board writer keep the same copper and drill slots", "[item742]") {
    const std::string bottom = R"((backdrill (size 0.8) (layers "In4.Cu" "B.Cu")))";
    const std::string top = R"((tertiary_drill (size 0.7) (layers "In1.Cu" "F.Cu")))";
    for (const auto& operations : {std::string{}, primary, bottom, primary + secondary, bottom + top}) {
        CAPTURE(operations);
        const auto pcb = barrel(operations);
        const auto& via = pcb.vias.at(0);
        const auto copper = pcb.copper_layer_names();
        const bool front = operations.find("In1.Cu") != std::string::npos;
        const bool back = operations.find("In4.Cu") != std::string::npos;
        const std::vector<std::string> expected(copper.begin() + (front ? 2 : 0), copper.end() - (back ? 2 : 0));
        REQUIRE(via.span_layers == expected);
        CHECK(via.start_layer == "F.Cu");
        CHECK(via.end_layer == "B.Cu");
        CHECK(pcb.write_with_edits({}) == pcb.raw_text);
        KiCadEditSet edits;
        edits.remove_top_level_indices.push_back(via.top_level_index);
        edits.add_vias.push_back(via);
        edits.add_vias.back().position_um.x = 5150;
        const auto text = pcb.write_with_edits(edits);
        const auto saved = read_kicad_pcb(text);
        REQUIRE(saved.vias.size() == 1);
        const auto& moved = saved.vias.front();
        CHECK(moved.span_layers == expected);
        CHECK(moved.position_um.x == 5150);
        CHECK(moved.uuid == via.uuid);
        CHECK(read_via_cuts(saved, 0) == read_via_cuts(pcb, 0));
        CHECK(moved.tertiary_drill_start_layer == via.tertiary_drill_start_layer);
        CHECK(moved.tertiary_drill_end_layer == via.tertiary_drill_end_layer);
        CHECK(moved.tertiary_drill_size_um == via.tertiary_drill_size_um);
        int seen = 0;
        visit_kicad_pcb(text, [&](const KiCadDisplayRecord& record) {
            if (record.kind != "via") return;
            ++seen;
            const auto& display = std::get<KiCadVia>(record.geometry);
            CHECK(display.span_layers == expected);
            CHECK(display.tertiary_drill_start_layer == via.tertiary_drill_start_layer);
            CHECK(display.tertiary_drill_end_layer == via.tertiary_drill_end_layer);
            CHECK(display.tertiary_drill_size_um == via.tertiary_drill_size_um);
        });
        CHECK(seen == 1);
        const auto result = check_native_backdrills(saved, job);
        CHECK(result.plan.files.size() == static_cast<unsigned>(front) + static_cast<unsigned>(back));
        if (front && back) {
            CHECK(result.barrels.at(0).cuts == both);
            REQUIRE(result.barrels.at(0).top);
            REQUIRE(result.barrels.at(0).bottom);
            CHECK(result.barrels.at(0).top->max_um == 225);
            CHECK(result.barrels.at(0).bottom->max_um == 328);
            auto returned = result.plan.files;
            for (auto& [name, file] : returned) {
                CAPTURE(name);
                REQUIRE(file.find("X5.150000Y-5.000000") != std::string::npos);
                file.replace(file.find("X5.150000"), 9, "X5.150001");
                CHECK_THROWS(verify_backdrills(result.plan, returned));
                file = result.plan.files.at(name);
            }
        }
    }
}

TEST_CASE("The native contact graph uses the two inner layers before a drill audit", "[item742]") {
    const std::string pads = R"(
        (footprint "Pins" (layer "F.Cu") (at 5 5) (property "Reference" "J1")
          (pad "1" smd circle (at -1 0) (size 0.3 0.3) (layers "In2.Cu") (net "A"))
          (pad "2" smd circle (at 1 0) (size 0.3 0.3) (layers "In3.Cu") (net "A"))))";
    const auto pcb = barrel(primary + secondary, pads);
    DiffPairIntent intent;
    intent.net_p = "A";
    intent.net_n = "B";
    const auto leg = inspect_routed_diff_pair(pcb, intent).leg_p;
    FieldMeshRequest request;
    request.feed = "J1.1";
    request.returns = {"GND"};
    const auto mesh = make_field_mesh(pcb.raw_text, request);
    CHECK_FALSE(mesh.pass);
    CHECK(mesh.refusal.starts_with("Unsupported via"));
    REQUIRE(leg.complete);
    REQUIRE(leg.vias.size() == 1);
    CHECK(leg.vias[0].span_layers == std::vector<std::string>{"In2.Cu", "In3.Cu"});
    REQUIRE(leg.vias[0].barrel_length_um);
    CHECK(*leg.vias[0].barrel_length_um == Approx(220));
    auto text = pcb.raw_text;
    for (auto pos = text.find("In3.Cu", text.find("(segment")); pos != std::string::npos;
         pos = text.find("In3.Cu", pos + 6)) text.replace(pos, 6, "In4.Cu");
    const auto broken = read_kicad_pcb(text);
    CHECK_FALSE(inspect_routed_diff_pair(broken, intent).leg_p.complete);
    CHECK(find_broken_connectivity_pair(extract_connectivity_partition(pcb), extract_connectivity_partition(broken)));
    CHECK_THROWS(check_native_backdrills(broken, job));
}

TEST_CASE("Via edits check clearance on the surviving copper", "[item742]") {
    auto pcb = barrel(primary + secondary, R"((segment (start 4.7000002 4) (end 4.7000002 6)
        (layer "In3.Cu") (width 0.1) (net "Z")))");
    KiCadEditSet edits;
    edits.remove_top_level_indices = {pcb.vias[0].top_level_index};
    edits.add_vias = pcb.vias;
    edits.enforce_min_clearance_um = 100;
    auto& via = edits.add_vias.front();
    via.position_um.x = 5150.0004;
    via.span_layers.clear();
    CHECK_THROWS_WITH(pcb.write_with_edits(edits), Catch::Matchers::ContainsSubstring("clearance_broken"));
    pcb.segments.back().layer = "In4.Cu";
    via.span_layers = pcb.copper_layer_names();
    CHECK(check_kicad_edit_clearance_preservation(pcb, edits, 100).ok);
    via.tertiary_drill_size_um = 800.0001;
    CHECK_THROWS(pcb.write_with_edits(edits));
}

TEST_CASE("The second cut must agree with the native record", "[item742]") {
    auto pcb = barrel(primary + secondary);
    auto& via = pcb.vias.at(0);
    SECTION("Tool") { via.tertiary_drill_size_um += 10; }
    SECTION("Stop") { via.tertiary_drill_end_layer = "In3.Cu"; }
    SECTION("Face") { via.tertiary_drill_start_layer = "F.Cu"; }
    SECTION("Missing record") {
        via.top_level_index = pcb.root.size();
    }
    SECTION("Lost slot") {
        via.tertiary_drill_start_layer.clear();
        via.tertiary_drill_end_layer.clear();
        via.tertiary_drill_size_um = 0;
        KiCadEditSet edits;
        edits.remove_top_level_indices = {via.top_level_index};
        edits.add_vias = {via};
        edits.add_vias.front().position_um.x += 150;
        CHECK_THROWS(pcb.write_with_edits(edits));
    }
    CHECK_THROWS(read_via_cuts(pcb, 0));
    CHECK_FALSE(audit_via_stubs(pcb).unknown.empty());
    CHECK_THROWS(check_native_backdrills(pcb, job));
}

TEST_CASE("Cuts reject conflicting faces, unsafe tolerances and severed copper", "[item742]") {
    CHECK_THROWS(surviving_via_span({0, 5}, 6, {3, 2, 0.7, 0.8}));
    CHECK_THROWS(surviving_via_span({1, 5}, 6, both));
    CHECK_THROWS(surviving_via_span({0, 5}, 6, {-1, 4, 0.1, 0.8}));
    for (const auto& bad : {primary + primary, secondary + secondary, secondary,
        primary + "(tertiary_drill (size 0.8))",
        primary + "(tertiary_drill (layers B.Cu In4.Cu))",
        primary + "(tertiary_drill (size 0) (layers B.Cu In4.Cu))",
        primary + "(tertiary_drill (size 0.8) (layers B.Cu In4.Cu) (depth 0.4))",
        primary + "(tertiary_drill (size 0.8) (layers B.Cu In2.Cu))",
        primary + R"((tertiary_drill (size 0.5)
        (layers "F.Cu" "In2.Cu")))", primary + R"((tertiary_drill (size 0.6) (layers "B.Cu" "X")))"}) {
        CAPTURE(bad);
        CHECK_THROWS(barrel(bad));
        const auto text = board("(via (layers F.Cu B.Cu) " + bad + ")");
        int seen = 0;
        CHECK_THROWS(visit_kicad_pcb(text, [&](auto) { ++seen; }));
        CHECK(seen == 0);
    }
    auto pcb = barrel(primary + secondary);
    CHECK_THROWS(check_native_backdrills(pcb, {-1, 0}));
    CHECK_THROWS(check_native_backdrills(pcb, {210, 0}));
    CHECK_THROWS(check_native_backdrills(pcb, {0, 310}));
    CHECK_THROWS(check_native_backdrills(pcb, {0, 0, 201}));
    pcb.stackup = {};
    CHECK_THROWS(check_native_backdrills(pcb, job));
    for (const auto& extra : {
        R"((segment (start 5 5) (end 6 5) (layer "In4.Cu") (width 0.1) (net "A")))",
        R"((footprint "P" (layer "F.Cu") (at 5 5) (pad "1" smd rect (at 0 0) (size 0.2 0.2)
           (layers "In1.Cu") (net "A"))))",
        R"((zone (net "A") (layer "In1.Cu") (filled_polygon (layer "In1.Cu")
           (pts (xy 4 4) (xy 6 4) (xy 6 6) (xy 4 6)))))",
        R"((segment (start 4 5.47) (end 6 5.47) (layer "B.Cu") (width 0.1) (net "Z")))"})
        CHECK_THROWS(check_native_backdrills(barrel(primary + secondary, extra), job));
    auto clear = barrel(primary + secondary, R"((segment (start 4 5.481) (end 6 5.481)
         (layer "B.Cu") (width 0.1) (net "Z")))");
    CHECK_NOTHROW(check_native_backdrills(clear, job));
}

TEST_CASE("Checked detailed exchange preserves coupon, partial barrel, plane void and arc", "[item747]") {
    const auto pcb = routed();
    const auto report = export_hyp(pcb);
    for (const auto& loss : report.losses) UNSCOPED_INFO(loss.object_id << " " << loss.reason);
    REQUIRE(report.ok());
    CHECK(report.losses.empty());
    const auto& c = report.counts;
    CHECK(c.copper_layers == 6);
    CHECK(c.dielectrics == 5);
    CHECK(c.devices == 2);
    CHECK(c.pins == 3);
    CHECK(c.vias == 1);
    CHECK(c.padstacks == 4);
    CHECK(c.lands == 11);
    CHECK(c.segments == 2);
    CHECK(c.arcs == 1);
    CHECK(c.outline_segments == 4);
    CHECK(c.polygons == 1);
    CHECK(c.voids == 1);
    CHECK(c.nets == 3);
    const auto& text = report.text;
    CHECK(text == export_hyp(routed()).text);
    CHECK(verify_hyp_export(pcb, text));
    CHECK(text.find('\r') == std::string::npos);
    CHECK(text.find(R"({NET="Dα")") != std::string::npos);
    CHECK(text.find(R"(VAL="47R")") != std::string::npos);
    CHECK(text.find(R"(L1="F.Cu" L2="In2.Cu" P="PS4")") != std::string::npos);
    CHECK(text.find(R"(XC=0.6 YC=-0.4 R=0.1 W=0.02)") != std::string::npos);
    for (const auto& token : {"METRIC", "POLYVOID", "In2.Cu\" P=", "{END}"}) {
        auto corrupt = text;
        const auto at = corrupt.find(token);
        REQUIRE(at != std::string::npos);
        corrupt.erase(at, 1);
        CHECK_FALSE(verify_hyp_export(pcb, corrupt));
    }
    CHECK_FALSE(verify_hyp_export(pcb, "}"));
    CHECK_FALSE(verify_hyp_export(pcb, "("));
    const auto path = std::filesystem::temp_directory_path() / ("cf-" + std::to_string(std::random_device{}()) + ".hyp");
    CHECK(write_hyp_checked(pcb, path).text == text);
    CHECK_FALSE(write_hyp_checked({}, path).ok());
    std::ifstream file(path, std::ios::binary);
    std::ostringstream bytes;
    bytes << file.rdbuf();
    CHECK(bytes.str() == text);
    file.close();
    std::filesystem::remove(path);
}

TEST_CASE("Electrical ambiguity fails closed and missing material data is disclosed", "[item747]") {
    auto pcb = routed();
    SECTION("dielectric details") {
        auto& ply = pcb.stackup.dielectrics.at(0);
        ply.epsilon_r.reset();
        ply.loss_tangent.reset();
        ply.material.clear();
        pcb.stackup.solder_masks.push_back({});
        pcb.stackup.solder_masks.back().name = "B.Mask";
        pcb.nets.push_back({999, "unused"});
        pcb.footprints[0].dnp = true;
        pcb.vias[0].protection_raw = "(tenting yes)";
        auto result = export_hyp(pcb);
        REQUIRE(result.ok());
        REQUIRE(result.losses.size() == 7);
        CHECK(result.losses[0].object_id == "dielectric/1");
        CHECK(result.losses[0].reason.find("Er") != std::string::npos);
        CHECK(result.losses[1].reason.find("tan_delta") != std::string::npos);
    }
    SECTION("unknown stack") { pcb.stackup = {}; refused(pcb, "stackup"); }
    SECTION("corrupt via stop") { pcb.vias[0].end_layer = "B.Cu"; refused(pcb, "stop"); }
    SECTION("unsupported machining") { refused(barrel(primary + secondary), "backdrill"); }
    SECTION("missing plane") { pcb.zones[0].filled_polygons.clear(); refused(pcb, "fill"); }
    SECTION("damaged plane void") {
        pcb.zones[0].cutouts_um[0][0] = {15500, 15500};
        refused(pcb, "cutout");
    }
    SECTION("nonfinite") { pcb.vias[0].position_um.x = NAN; refused(pcb, "coordinate"); }
    SECTION("wrong net") { pcb.segments[0].net_id = 999; refused(pcb, "net"); }
    SECTION("open") { pcb.segments[0].end_um.y = 6000; refused(pcb, "unrouted"); }
    SECTION("short") { pcb.segments[1].start_um.x = 2000; refused(pcb, "short"); }
    SECTION("arc short") {
        refused(routed(R"((segment (start 5 5) (end 8 5) (width 0.1) (layer "In2.Cu") (net "GND")))"), "short");
    }
    SECTION("other arc short") {
        refused(routed(R"((arc (start 6 4) (mid 7 5) (end 8 4) (width 0.1) (layer "In2.Cu") (net "GND")))"), "short");
    }
    SECTION("unsupported pad") { pcb.footprints[0].pads[0].pad_shape = "custom"; refused(pcb, "pad shape"); }
    SECTION("duplicate device") { pcb.footprints[0].reference = "J1"; refused(pcb, "device"); }
    SECTION("invalid name") { pcb.footprints[0].value = "line\n"; refused(pcb, "control"); }
    SECTION("degenerate arc") { pcb.arcs[0].mid_um.y = 4000; refused(pcb, "arc"); }
    SECTION("copper drawing") { refused(routed(R"((gr_line (layer "F.Cu") (start 1 2) (end 3 4)))"), "drawing"); }
}

TEST_CASE("Face comes from layer pair even when the bottom is the primary operation", "[item742]") {
    const auto reversed = barrel(R"((backdrill (size 0.8) (layers "In4.Cu" "B.Cu"))
                                  (tertiary_drill (size 0.7) (layers "In1.Cu" "F.Cu")))");
    auto moved = edit_native_backdrill(reversed, 0, {5050, 5000}, 600, 300, both, job);
    CHECK(moved.barrels[0].cuts == both);
    CHECK(moved.pcb.vias[0].backdrill_start_layer == "B.Cu");
    CHECK(moved.pcb.vias[0].backdrill_size_um == 800);
    const ViaCuts changed{1, 5, 0.701025, 0.85};
    const auto edited = edit_native_backdrill(moved.pcb, 0, {5050, 5000}, 600, 300, changed, job);
    const auto saved = read_kicad_pcb(edited.pcb.raw_text);
    CHECK(saved.vias[0].span_layers == std::vector<std::string>{"In2.Cu", "In3.Cu", "In4.Cu"});
    CHECK(saved.vias[0].backdrill_size_um == 850);
    CHECK(saved.vias[0].tertiary_drill_size_um == Approx(701.025));
    CHECK(read_via_cuts(saved, 0) == changed);
    CHECK(edited.plan.groups.at(0).diameter_nm == 701025);
    CHECK(edited.plan.groups.at(1).diameter_nm == 850000);
    CHECK(edited.barrels.at(0).bottom_residual_stub_mm == Approx(0.54));
    auto stale = reversed;
    stale.vias[0].backdrill_size_um = 900;
    CHECK_THROWS(read_via_cuts(stale, 0));
    CHECK_THROWS(read_via_cuts(barrel("(post_machining)"), 0));
    const auto pair = barrel(primary + secondary, R"((via (at 5.7 5) (size 0.6) (drill 0.3)
        (layers "F.Cu" "B.Cu") (net "A") )" + primary + secondary + ")");
    CHECK_THROWS_WITH(check_native_backdrills(pair, job), "backdrill.must_not_cut_risk: overlapping tools");
}

namespace {
// Independent line reader for the two known fixtures. Retain parent sections
// so a correct count on the wrong net, padstack or void owner still fails.
struct Readback {
    std::map<std::string, std::vector<std::string>> records;
    explicit Readback(const std::string& text) {
        std::vector<std::string> parents;
        std::istringstream input(text);
        std::string line;
        while (std::getline(input, line)) {
            REQUIRE_FALSE(line.empty());
            if (line == "}") {
                REQUIRE_FALSE(parents.empty());
                parents.pop_back();
            } else if (line.front() == '{') {
                if (line.back() == '}') {
                    REQUIRE(parents.empty());
                    records["header"].push_back(line);
                } else {
                    if (!parents.empty()) records[parents.back()].push_back(line);
                    parents.push_back(line.substr(1));
                }
            } else {
                REQUIRE_FALSE(parents.empty());
                REQUIRE(line.front() == '(');
                REQUIRE(line.back() == ')');
                records[parents.back()].push_back(line.substr(1, line.size() - 2));
            }
        }
        REQUIRE(parents.empty());
        REQUIRE(records["header"] == std::vector<std::string>{"{BOARD_FILE}", "{VERSION=2.10}",
                "{DATA_MODE=DETAILED}", "{UNITS=METRIC LENGTH}", "{END}"});
    }
};
}  // namespace

TEST_CASE("Independent coupon and multilayer readback keeps dimensions and pin associations", "[item747]") {
    for (bool multi : {false, true}) {
        const auto report = export_hyp(multi ? routed() : read_kicad_pcb(board(coupon())));
        REQUIRE(report.ok());
        Readback actual(report.text);
        const auto& stack = actual.records.at("STACKUP");
        REQUIRE(stack.size() == 11);
        CHECK(stack[0].starts_with(R"(SIGNAL T=0.002 L="F.Cu")"));
        CHECK(stack[7].starts_with("DIELECTRIC T=0.03 "));
        CHECK(stack[7].ends_with(R"(ER=4 LT=0.02 M="FR4")"));
        CHECK(stack[10].starts_with(R"(SIGNAL T=0.002 L="B.Cu")"));
        const auto& pins = actual.records.at(R"(NET="Dα")");
        REQUIRE(pins.size() == 3);
        CHECK(pins[0] == R"(PIN X=0.2 Y=-0.4 R="R1.1" P="PS1")");
        CHECK(pins[1] == R"(PIN X=0.2 Y=-0.8 R="J1.1" P="PS3")");
        CHECK(pins[2] == R"(SEG X1=0.2 Y1=-0.4 X2=0.2 Y2=-0.8 W=0.02 L="F.Cu")");
        const auto& out = actual.records.at(R"(NET="OUT")");
        REQUIRE(out.size() == (multi ? 4 : 2));
        CHECK(out.front().find("R1.2") != std::string::npos);
        if (!multi) continue;
        CHECK(out[2] == R"(ARC X1=0.7 Y1=-0.4 X2=0.5 Y2=-0.4 XC=0.6 YC=-0.4 R=0.1 W=0.02 L="In2.Cu")");
        CHECK(out[3] == R"(VIA X=0.5 Y=-0.4 L1="F.Cu" L2="In2.Cu" P="PS4")");
        const auto& lands = actual.records.at(R"(PADSTACK="PS4",0.03)");
        REQUIRE(lands.size() == 3);
        CHECK(lands.back() == R"("In2.Cu",0,0.06,0.06,0,M)");
        const auto& plane = actual.records.at(R"(NET="GND")");
        REQUIRE(plane.size() == 2);
        CHECK(plane[0].starts_with(R"({POLYGON L="In3.Cu" T=POUR W=0 ID=1 )"));
        CHECK(plane[1] == "{POLYVOID ID=1 X=1.2 Y=-1.2");
        const auto& hole = actual.records.at(plane[1].substr(1));
        REQUIRE(hole.size() == 4);
        CHECK(hole[1] == "LINE X=1.4 Y=-1.4");
        CHECK(hole[3] == "LINE X=1.2 Y=-1.2");
    }
}

TEST_CASE("Curves, cutouts, manufacturing metadata and unsupported operations are explicit", "[item747]") {
    auto pcb = routed(R"((gr_circle (center 25 25) (end 26 25) (layer "Edge.Cuts"))
        (gr_curve (pts (xy 22 22) (xy 23 21) (xy 24 21) (xy 25 22)) (layer "Edge.Cuts"))
        (gr_line (start 22 22) (end 25 22) (layer "Edge.Cuts")))");
    pcb.stackup.copper_finish = "OSP";
    pcb.stackup.dielectrics.front().type.clear();
    pcb.footprints[0].pads[1].package_delay_ps = 12;
    pcb.zones[0].is_keepout = true;
    pcb.footprints[0].value = "A\"B";
    const auto result = export_hyp(pcb);
    for (const auto& loss : result.losses) UNSCOPED_INFO(loss.object_id << " " << loss.reason);
    REQUIRE(result.ok());
    CHECK(result.counts.outline_arcs == 2);
    CHECK(result.counts.outline_segments > 5);
    CHECK(result.counts.polygons == 0);
    CHECK(result.text.find("A\"\"B") != std::string::npos);
    CHECK(std::any_of(result.losses.begin(), result.losses.end(), [](const auto& loss) {
        return loss.disposition == HypDisposition::Approximated;
    }));
    for (const auto& reason : {"routing keepout", "net without copper"})
        CHECK(std::any_of(result.losses.begin(), result.losses.end(), [&](const auto& loss) {
            return loss.reason == reason;
        }));
    auto pad = coupon();
    pad.insert(pad.find("(at 0 0)"), "(front_post_machining) ");
    refused(read_kicad_pcb(board(pad)), "machining");
}


TEST_CASE("Moving a barrel cannot open an existing pin pair", "[item742]") {
    const auto connected = barrel("", R"(
        (footprint "Pins" (layer "F.Cu") (at 5 5) (property "Reference" "J1")
          (pad "1" smd circle (at -2 0) (size 0.8 0.8) (layers "F.Cu") (net "A"))
          (pad "2" smd circle (at 2 0) (size 0.8 0.8) (layers "B.Cu") (net "A")))
        (segment (start 3 5) (end 5 5) (layer "F.Cu") (width 0.2) (net "A"))
        (segment (start 5 5) (end 7 5) (layer "B.Cu") (width 0.2) (net "A")))");
    CHECK_THROWS_WITH(edit_native_backdrill(connected, 0, {5000, 8000}, 600, 300, {}, job),
                      "backdrill.must_not_cut_risk: edit disconnects pins");
}

TEST_CASE("The HYP command checks a routed six-layer board before it replaces a file", "[item747]") {
    const std::string input = KR_SOURCE_DIR "/tests/fixtures/backdrill.kicad_pcb";
    const auto dir = std::filesystem::temp_directory_path() / ("hyp-" + std::to_string(std::random_device{}()));
    REQUIRE(std::filesystem::create_directory(dir));
    const auto target = (dir / "routed.hyp").string();
    const auto source = (dir / "board.kicad_pcb").string();
    std::ostringstream out, err;
    CHECK(run_cli({"--export-hyp"}, out, err) == kExitUsage);
    CHECK(run_cli({"--export-hyp", input, "--pcb-in", input}, out, err) == kExitUsage);
    CHECK(run_cli({"--pcb-in", input, "--export-hyp", target, "--autoroute"}, out, err) == kExitUsage);
    REQUIRE(run_cli({"--pcb-in", input, "--export-hyp", target}, out, err) == kExitOk);
    CHECK(err.str().find("omitted dielectric/1") != std::string::npos);
    auto bytes = [&] {
        std::ifstream file(target, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    const auto first = bytes();
    Readback actual(first);
    CHECK(actual.records.at("STACKUP").size() == 11);
    CHECK(actual.records.at(R"(NET="A")").size() == 4);
    CHECK(actual.records.at(R"(NET="B")").at(1) ==
          R"(ARC X1=1 Y1=-1.2 X2=0.5 Y2=-1.2 XC=0.75 YC=-1.2 R=0.25 W=0.02 L="In4.Cu")");
    CHECK(actual.records.at(R"(NET="GND")").at(2).starts_with(R"({POLYGON L="In3.Cu")"));
    CHECK(run_cli({"--export-hyp", target, "--pcb-in", input}, out, err) == kExitOk);
    CHECK(bytes() == first);
    const auto native = (dir / "routed.hr").string();
    REQUIRE(run_cli({"--pcb-in", input, "--save-hr", native}, out, err) == kExitOk);
    REQUIRE(run_cli({"--pcb-in", native, "--export-hyp", target}, out, err) == kExitOk);
    CHECK(bytes() == first);
    std::ofstream(source) << barrel(primary).raw_text;
    CHECK(run_cli({"--pcb-in", source, "--export-hyp", target}, out, err) == kExitError);
    CHECK(err.str().find("refused via/1") != std::string::npos);
    CHECK(bytes() == first);
    CHECK(run_cli({"--pcb-in", input, "--export-hyp", (dir / "missing" / "a.hyp").string()}, out, err) == kExitError);
    std::filesystem::remove_all(dir);
}

TEST_CASE("An incomplete native record cannot put copper at the origin", "[item747]") {
    refused(routed(R"((segment (end 1 1) (layer "F.Cu") (width 0.2) (net "OUT")))"), "trace");
    refused(routed(R"((via (at 0) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") (net "OUT")))"), "via");
    refused(routed(R"((segment (start 1 1) (end 2 1) (layer "F.Cu") (width 0.2)
                      (net "OUT") (net "GND")))"), "net");
}

TEST_CASE("The HYP reader rejects plausible changes to electrical records", "[item747]") {
    const auto pcb = routed();
    const auto report = export_hyp(pcb);
    REQUIRE(report.ok());
    const auto changed = [&](std::string_view token, std::string_view replacement) {
        auto text = report.text;
        const auto pos = text.find(token);
        REQUIRE(pos != std::string::npos);
        text.replace(pos, token.size(), replacement);
        CAPTURE(token, replacement);
        CHECK_FALSE(verify_hyp_export(pcb, text));
    };
    changed("METRIC LENGTH", "ENGLISH LENGTH");
    changed("T=0.002", "T=0.003");
    changed("T=0.03 ", "T=0.04 ");
    changed("R=\"R1.1\"", "R=\"R1.2\"");
    changed("R=\"J1.1\"", "R=\"J1.9\"");
    changed("Y2=-0.8", "Y2=-0.7");
    changed("R=0.1 W=", "R=0.2 W=");
    changed("W=0.02", "W=0.01");
    changed("W=0.02 L=\"F.Cu\"", "W=0.02 L=\"X.Cu\"");
    changed("P=\"PS4\"", "P=\"PS5\"");
    changed("L2=\"In2.Cu\"", "L2=\"In1.Cu\"");
    changed("POLYVOID ID=1", "POLYVOID ID=2");
    changed("LINE X=1.4 Y=-1.4", "LINE X=1.4 Y=-1.3");
    changed("LINE X=1.2 Y=-1.2", "LINE X=1.1 Y=-1.2");
    changed("{END}", "{END}\n{NET=\"GND\"}");
}

TEST_CASE("The loss report identifies rounded arc and material values", "[item747]") {
    auto pcb = routed();
    pcb.arcs[0].mid_um.y = 4600;
    pcb.stackup.dielectrics[2].loss_tangent = 0.0123456789;
    const auto result = export_hyp(pcb);
    REQUIRE(result.ok());
    REQUIRE(result.losses.size() == 2);
    CHECK(result.losses[0].object_id == "dielectric/3");
    CHECK(result.losses[1].object_id == "arc/1");
    for (const auto& loss : result.losses) CHECK(loss.disposition == HypDisposition::Approximated);
    CHECK(verify_hyp_export(pcb, result.text));
}
