// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 348: use KiCad placement rule areas as block regions.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct PartDef {
    std::string ref;
    double x = 10.0;
    double y = 10.0;
    bool back = false;
    bool locked = false;
    std::string sheet;
    std::vector<std::string> classes;
    std::string net1 = "N1";
    std::string net2 = "GND";
    double half_w = 1.5;
    double half_h = 1.0;
};

struct AreaDef {
    std::string name;
    std::string uuid;
    std::string layers = R"((layers "F.Cu" "B.Cu"))";
    bool forbid_footprints = false;
    bool has_placement = true;
    bool enabled = true;
    std::string source_token;  // e.g. (sheetname "/Power/") or (component_class "Analog") or (group "G1")
    std::vector<std::pair<double, double>> pts;
};

struct GroupDef {
    std::string name;
    std::string uuid;
    std::vector<std::string> member_refs;
};

std::string build_rule_area_pcb(const std::vector<PartDef>& parts,
                                const std::vector<AreaDef>& areas,
                                const std::vector<GroupDef>& groups = {},
                                double board_w = 80.0,
                                double board_h = 60.0) {
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "  (version 20260206)\n"
       << "  (generator \"test\")\n"
       << "  (generator_version \"10.0\")\n"
       << "  (general (thickness 1.6))\n"
       << "  (layers\n"
       << "    (0 \"F.Cu\" signal)\n"
       << "    (2 \"B.Cu\" signal)\n"
       << "    (25 \"Edge.Cuts\" user)\n"
       << "    (31 \"F.CrtYd\" user \"F.Courtyard\")\n"
       << "    (29 \"B.CrtYd\" user \"B.Courtyard\")\n"
       << "    (35 \"F.Fab\" user)\n"
       << "    (33 \"B.Fab\" user)\n"
       << "  )\n"
       << "  (setup (pad_to_mask_clearance 0))\n"
       << "  (net 0 \"\")\n"
       << "  (net 1 \"N1\")\n"
       << "  (net 2 \"N2\")\n"
       << "  (net 3 \"GND\")\n"
       << "  (gr_rect (start 0 0) (end " << board_w << " " << board_h << ") "
       << "(stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\") "
       << "(uuid \"00000000-0000-4000-8000-000000000001\"))\n";

    std::map<std::string, std::string> ref_to_uuid;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto& p = parts[i];
        const std::string side = p.back ? "B" : "F";
        std::ostringstream uos;
        uos << "00000000-0000-4000-8000-000000001" << (100 + i);
        const std::string uuid = uos.str();
        ref_to_uuid[p.ref] = uuid;
        const auto net_id = [](const std::string& n) {
            if (n == "N1") return 1;
            if (n == "N2") return 2;
            if (n == "GND") return 3;
            return 0;
        };
        os << "  (footprint \"Test:SMD\" " << (p.locked ? "(locked yes) " : "")
           << "(layer \"" << side << ".Cu\") (uuid \"" << uuid << "\")\n"
           << "    (at " << p.x << " " << p.y << ")\n"
           << "    (property \"Reference\" \"" << p.ref << "\" (at 0 0 0) (layer \"" << side << ".Fab\"))\n"
           << "    (property \"Value\" \"10k\" (at 0 0 0) (layer \"" << side << ".Fab\"))\n";
        if (!p.sheet.empty()) {
            os << "    (sheetname \"" << p.sheet << "\")\n";
        }
        if (!p.classes.empty()) {
            os << "    (component_classes";
            for (const auto& cls : p.classes) os << " (class \"" << cls << "\")";
            os << ")\n";
        }
        os << "    (fp_rect (start " << -p.half_w << " " << -p.half_h << ") (end "
           << p.half_w << " " << p.half_h << ") (stroke (width 0.05) (type solid)) (fill none) "
           << "(layer \"" << side << ".CrtYd\"))\n"
           << "    (pad \"1\" smd rect (at -0.7 0) (size 0.6 0.6) (layers \"" << side << ".Cu\") "
           << "(net " << net_id(p.net1) << " \"" << p.net1 << "\"))\n"
           << "    (pad \"2\" smd rect (at 0.7 0) (size 0.6 0.6) (layers \"" << side << ".Cu\") "
           << "(net " << net_id(p.net2) << " \"" << p.net2 << "\"))\n"
           << "  )\n";
    }

    for (const auto& g : groups) {
        os << "  (group \"" << g.name << "\" (uuid \"" << g.uuid << "\") (members";
        for (const auto& r : g.member_refs) {
            if (const auto it = ref_to_uuid.find(r); it != ref_to_uuid.end()) {
                os << " \"" << it->second << "\"";
            }
        }
        os << "))\n";
    }

    for (const auto& a : areas) {
        os << "  (zone (net 0) (net_name \"\") " << a.layers
           << " (uuid \"" << a.uuid << "\") (name \"" << a.name << "\")\n"
           << "    (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25)\n"
           << "    (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) "
           << "(footprints " << (a.forbid_footprints ? "not_allowed" : "allowed") << "))\n";
        if (a.has_placement) {
            os << "    (placement (enabled " << (a.enabled ? "yes" : "no") << ") " << a.source_token << ")\n";
        }
        os << "    (fill (thermal_gap 0.5) (thermal_bridge_width 0.5))\n"
           << "    (polygon (pts";
        for (const auto& [px, py] : a.pts) os << " (xy " << px << " " << py << ")";
        os << "))\n  )\n";
    }

    os << ")\n";
    return os.str();
}

struct CliRun {
    int code = 0;
    std::string out;
    std::string err;
};

CliRun invoke_cli(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, out.str(), err.str()};
}

struct TempWorkspace {
    fs::path dir = fs::temp_directory_path() /
                   ("kr_rule_areas_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    TempWorkspace() { fs::create_directories(dir); }
    ~TempWorkspace() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string path(const std::string& name) const { return (dir / name).string(); }
    std::string write(const std::string& name, const std::string& content) const {
        std::ofstream(dir / name, std::ios::binary) << content;
        return path(name);
    }
};

}  // namespace

TEST_CASE("placement_io parses all three rule area sources, child sheets, and ignores keepout-only or disabled zones",
          "[rule_areas][placement_io]") {
    const std::vector<PartDef> parts = {
        {"R1", 15, 15, false, false, "/Power/", {}},
        {"R2", 18, 15, false, false, "/Power/Sub/Leaf/", {}},
        {"R3", 60, 15, false, false, "/Power2/", {"Analog", "Precision"}},
        {"R4", 40, 40, true, false, "/", {}},
    };
    const std::vector<AreaDef> areas = {
        {"sheet_area", "00000000-0000-4000-8000-000000002001", R"((layer "F.Cu"))", false, true, true,
         R"((sheetname "/Power/"))", {{5, 5}, {30, 5}, {30, 25}, {5, 25}}},
        {"class_area", "00000000-0000-4000-8000-000000002002", R"((layers "F.Cu" "B.Cu"))", false, true, true,
         R"((component_class "Precision"))", {{45, 5}, {75, 5}, {75, 25}, {45, 25}}},
        {"group_area", "00000000-0000-4000-8000-000000002003", R"((layer "B.Cu"))", false, true, true,
         R"((group "BackGrp"))", {{25, 30}, {55, 30}, {55, 50}, {25, 50}}},
        {"disabled_area", "00000000-0000-4000-8000-000000002004", R"((layer "F.Cu"))", false, true, false,
         R"((sheetname "/Power/"))", {{5, 30}, {20, 30}, {20, 50}, {5, 50}}},
        {"fp_keepout", "00000000-0000-4000-8000-000000002005", R"((layer "F.Cu"))", true, false, false,
         "", {{60, 35}, {75, 35}, {75, 50}, {60, 50}}},
    };
    const std::vector<GroupDef> groups = {
        {"BackGrp", "00000000-0000-4000-8000-000000003001", {"R4"}},
    };

    const PlacementBoard board = extract_placement_board_from_text(build_rule_area_pcb(parts, areas, groups));
    REQUIRE(board.keepouts.size() == 5);

    CHECK(board.keepouts[0].is_placement_rule_area);
    CHECK(board.keepouts[0].placement_source_type == PlacementRuleAreaSource::Sheet);
    CHECK(board.keepouts[0].placement_source == "/Power/");
    CHECK(board.keepouts[0].matches_placement_part(*board.find_part("R1")));
    CHECK(board.keepouts[0].matches_placement_part(*board.find_part("R2")));  // nested child sheet
    CHECK_FALSE(board.keepouts[0].matches_placement_part(*board.find_part("R3")));  // /Power2/ is not a child
    CHECK_FALSE(board.keepouts[0].matches_placement_part(*board.find_part("R4")));

    CHECK(board.keepouts[1].is_placement_rule_area);
    CHECK(board.keepouts[1].placement_source_type == PlacementRuleAreaSource::ComponentClass);
    CHECK(board.keepouts[1].placement_component_class == "Precision");
    CHECK(board.keepouts[1].matches_placement_part(*board.find_part("R3")));
    CHECK_FALSE(board.keepouts[1].matches_placement_part(*board.find_part("R1")));

    CHECK(board.keepouts[2].is_placement_rule_area);
    CHECK(board.keepouts[2].placement_source_type == PlacementRuleAreaSource::Group);
    CHECK(board.keepouts[2].placement_group == "BackGrp");
    CHECK(board.keepouts[2].matches_placement_part(*board.find_part("R4")));
    CHECK_FALSE(board.keepouts[2].matches_placement_part(*board.find_part("R1")));

    // Disabled area is not active.
    CHECK_FALSE(board.keepouts[3].is_placement_rule_area);

    // Footprint-forbid keepout is NOT a placement rule area.
    CHECK(board.keepouts[4].forbid_footprints);
    CHECK_FALSE(board.keepouts[4].is_placement_rule_area);

    // Helper checks.
    CHECK(sheet_matches_or_child("/Power", "/Power/Sub/"));
    CHECK(sheet_matches_or_child("/", "/Anything/"));
    CHECK_FALSE(sheet_matches_or_child("", "/Power/"));
    CHECK(std::string(placement_rule_area_source_name(PlacementRuleAreaSource::Sheet)) == "sheet");
    CHECK(std::string(placement_rule_area_source_name(PlacementRuleAreaSource::ComponentClass)) == "component_class");
    CHECK(std::string(placement_rule_area_source_name(PlacementRuleAreaSource::Group)) == "group");
    CHECK(parse_rule_areas_mode("off") == RuleAreasMode::Off);
    CHECK(parse_rule_areas_mode("soft") == RuleAreasMode::Soft);
    CHECK(parse_rule_areas_mode("hard") == RuleAreasMode::Hard);
    CHECK_FALSE(parse_rule_areas_mode("invalid").has_value());
}

TEST_CASE("Rule areas place parts inside non-rectangular L-shaped polygon and bottom-side area",
          "[rule_areas][placer][place_route_loop]") {
    // Concave L-shaped polygon: [10..50]x[10..50] minus notch [30..50]x[30..50]
    const std::vector<std::pair<double, double>> l_poly = {
        {10, 10}, {50, 10}, {50, 30}, {30, 30}, {30, 50}, {10, 50}
    };
    const std::vector<PartDef> parts = {
        // R1, R2 in /Power/ and /Power/Child/ -> L-shaped F.Cu area
        {"R1", 65, 15, false, false, "/Power/", {}},
        {"R2", 65, 25, false, false, "/Power/Child/", {}},
        // R3 in BackClass -> B.Cu bottom-side area (starts on F.Cu!)
        {"R3", 65, 35, false, false, "/", {"BackClass"}},
        // R4 in GroupOne -> rectangular area on F.Cu
        {"R4", 15, 55, false, false, "/", {}},
    };
    const std::vector<AreaDef> areas = {
        {"l_sheet", "00000000-0000-4000-8000-000000002101", R"((layer "F.Cu"))", false, true, true,
         R"((sheetname "/Power/"))", l_poly},
        {"back_cls", "00000000-0000-4000-8000-000000002102", R"((layer "B.Cu"))", false, true, true,
         R"((component_class "BackClass"))", {{55, 10}, {75, 10}, {75, 30}, {55, 30}}},
        {"grp_area", "00000000-0000-4000-8000-000000002103", R"((layer "F.Cu"))", false, true, true,
         R"((group "GroupOne"))", {{55, 35}, {75, 35}, {75, 55}, {55, 55}}},
    };
    const std::vector<GroupDef> groups = {
        {"GroupOne", "00000000-0000-4000-8000-000000003101", {"R4"}},
    };
    const KiCadPcb pcb = read_kicad_pcb(build_rule_area_pcb(parts, areas, groups));

    // Before placement: all 4 parts are outside their respective areas.
    const auto before = evaluate_placement_rule_areas(extract_placement_board(pcb));
    REQUIRE(before.areas.size() == 3);
    for (const auto& entry : before.areas) {
        CHECK_FALSE(entry.outside_parts.empty());
    }

    // Hard mode enforces exact polygon containment and bottom-side flip.
    PlaceRouteLoopOptions hard_opt;
    hard_opt.placement_mode = PlacementMode::All;
    hard_opt.rule_areas_mode = RuleAreasMode::Hard;
    hard_opt.enable_region_inference = false;
    const PlaceOnlyResult hard_res = run_place_only(pcb, hard_opt);
    INFO(hard_res.error);
    REQUIRE(hard_res.ok);
    REQUIRE(hard_res.placer.report.rule_areas.has_value());
    for (const auto& entry : hard_res.placer.report.rule_areas->areas) {
        INFO(entry.name);
        CHECK(entry.outside_parts.empty());
    }
    const PlacementBoard hard_placed = extract_placement_board_from_text(hard_res.placed_pcb_text);
    const PlacementPart* r3_hard = hard_placed.find_part("R3");
    REQUIRE(r3_hard != nullptr);
    CHECK(r3_hard->side == PlacementSide::Back);

    // Soft mode also pulls parts into the L-shape and flips R3 to B.Cu.
    PlaceRouteLoopOptions soft_opt = hard_opt;
    soft_opt.rule_areas_mode = RuleAreasMode::Soft;
    const PlaceOnlyResult soft_res = run_place_only(pcb, soft_opt);
    INFO(soft_res.error);
    REQUIRE(soft_res.ok);
    REQUIRE(soft_res.placer.report.rule_areas.has_value());
    for (const auto& entry : soft_res.placer.report.rule_areas->areas) {
        INFO(entry.name);
        CHECK(entry.outside_parts.empty());
    }
}

TEST_CASE("Rule areas report duplicate source, empty area, undersized area, and floorplan priority",
          "[rule_areas][placer][place_route_loop]") {
    const std::vector<PartDef> parts = {
        {"R1", 15, 15, false, false, "/Power/", {}},
        {"R2", 20, 15, false, false, "/Power/", {}},
        {"R3", 50, 15, false, false, "/Tiny/", {}, "N1", "GND", 3.0, 3.0},
        {"R4", 55, 25, false, false, "/Tiny/", {}, "N1", "GND", 3.0, 3.0},
        {"R5", 40, 45, false, false, "/FloorplanOwned/", {}},
    };
    const std::vector<AreaDef> areas = {
        {"dup_a", "00000000-0000-4000-8000-000000002201", R"((layer "F.Cu"))", false, true, true,
         R"((sheetname "/Power/"))", {{5, 5}, {30, 5}, {30, 25}, {5, 25}}},
        {"dup_b", "00000000-0000-4000-8000-000000002202", R"((layer "F.Cu"))", false, true, true,
         R"((sheetname "/Power"))", {{35, 5}, {60, 5}, {60, 25}, {35, 25}}},
        {"empty_area", "00000000-0000-4000-8000-000000002203", R"((layer "F.Cu"))", false, true, true,
         R"((component_class "Nobody"))", {{5, 30}, {25, 30}, {25, 50}, {5, 50}}},
        // 4 mm x 4 mm = 16 mm^2, while R3 + R4 each need 6 mm x 6 mm = 36 mm^2!
        {"tiny_area", "00000000-0000-4000-8000-000000002204", R"((layer "F.Cu"))", false, true, true,
         R"((sheetname "/Tiny/"))", {{45, 35}, {49, 35}, {49, 39}, {45, 39}}},
        {"overridden_area", "00000000-0000-4000-8000-000000002205", R"((layer "F.Cu"))", false, true, true,
         R"((sheetname "/FloorplanOwned/"))", {{5, 5}, {20, 5}, {20, 20}, {5, 20}}},
    };
    const KiCadPcb pcb = read_kicad_pcb(build_rule_area_pcb(parts, areas));

    // User floorplan overrides R5 to x=[60..75], y=[-55..-40] (KiCad y=[40..55]).
    FloorplanSpec user_fp;
    std::string fp_err;
    REQUIRE(parse_floorplan_json(
        R"({"schema_version": 1, "blocks": [{"name": "user_blk", "refs": ["R5"],
            "hard_fence_um": {"x0": 60000, "y0": -55000, "x1": 75000, "y1": -40000}}]})",
        user_fp, &fp_err));

    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::All;
    opt.rule_areas_mode = RuleAreasMode::Soft;
    opt.enable_region_inference = false;
    opt.floorplan = user_fp;

    const PlaceOnlyResult res = run_place_only(pcb, opt);
    INFO(res.error);
    REQUIRE(res.ok);
    REQUIRE(res.placer.report.rule_areas.has_value());
    const auto& ra = *res.placer.report.rule_areas;

    auto has_note = [&](std::string_view type) {
        return std::any_of(ra.notes.begin(), ra.notes.end(),
                           [&](const PlacementRuleAreaNote& n) { return n.type == type; });
    };
    CHECK(has_note("duplicate_source"));
    CHECK(has_note("no_matching_parts"));
    CHECK(has_note("area_too_small"));

    // Verify floorplan priority: R5 is inside user_blk ([60..75] x [40..55] KiCad Y-down).
    const PlacementBoard placed = extract_placement_board_from_text(res.placed_pcb_text);
    const PlacementPart* r5 = placed.find_part("R5");
    REQUIRE(r5 != nullptr);
    CHECK(r5->x_um >= 60000.0);
    CHECK(r5->x_um <= 75000.0);
    CHECK(r5->y_um >= 40000.0);
    CHECK(r5->y_um <= 55000.0);

    bool found_override = false;
    for (const auto& entry : ra.areas) {
        if (entry.name == "overridden_area") {
            found_override = true;
            CHECK(entry.overridden_by_floorplan);
            CHECK(entry.overridden_parts == std::vector<std::string>{"R5"});
        }
    }
    CHECK(found_override);

    // Hard mode refuses undersized/contradictory rule areas cleanly while keeping rule_areas notes.
    PlaceRouteLoopOptions hard_opt = opt;
    hard_opt.rule_areas_mode = RuleAreasMode::Hard;
    const PlaceOnlyResult hard_res = run_place_only(pcb, hard_opt);
    CHECK_FALSE(hard_res.ok);
    CHECK(hard_res.invalid_input);
    REQUIRE(hard_res.placer.report.rule_areas.has_value());
    CHECK_FALSE(hard_res.placer.report.rule_areas->notes.empty());
}

TEST_CASE("Boards without active placement rule areas are byte-identical across --rule-areas modes",
          "[rule_areas][place_route_loop]") {
    const std::vector<PartDef> parts = {
        {"R1", 15, 15, false, false, "/Power/", {"Analog"}},
        {"R2", 30, 20, false, false, "/", {}},
    };
    const std::vector<AreaDef> areas = {
        {"disabled_area", "00000000-0000-4000-8000-000000002301", R"((layer "F.Cu"))", false, true, false,
         R"((sheetname "/Power/"))", {{5, 5}, {25, 5}, {25, 25}, {5, 25}}},
        {"fp_keepout", "00000000-0000-4000-8000-000000002302", R"((layer "F.Cu"))", true, false, false,
         "", {{55, 5}, {70, 5}, {70, 25}, {55, 25}}},
    };
    const KiCadPcb pcb = read_kicad_pcb(build_rule_area_pcb(parts, areas));

    auto run_mode = [&](RuleAreasMode mode) {
        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::All;
        opt.rule_areas_mode = mode;
        return run_place_only(pcb, opt);
    };
    const PlaceOnlyResult off_res = run_mode(RuleAreasMode::Off);
    const PlaceOnlyResult soft_res = run_mode(RuleAreasMode::Soft);
    const PlaceOnlyResult hard_res = run_mode(RuleAreasMode::Hard);

    REQUIRE(off_res.ok);
    REQUIRE(soft_res.ok);
    REQUIRE(hard_res.ok);
    CHECK_FALSE(off_res.placer.report.rule_areas.has_value());
    CHECK_FALSE(soft_res.placer.report.rule_areas.has_value());
    CHECK_FALSE(hard_res.placer.report.rule_areas.has_value());
    CHECK(off_res.placed_pcb_text == soft_res.placed_pcb_text);
    CHECK(off_res.placed_pcb_text == hard_res.placed_pcb_text);
    CHECK(off_res.placer.report.to_json() == soft_res.placer.report.to_json());
    CHECK(off_res.placer.report.to_json() == hard_res.placer.report.to_json());
}

TEST_CASE("CLI --rule-areas option validation, --place-only, --check-floorplan, and closed loop",
          "[rule_areas][cli]") {
    TempWorkspace tmp;
    const std::vector<PartDef> parts = {
        {"R1", 60, 45, false, false, "/Power/", {}},
        {"R2", 65, 45, false, false, "/Power/Sub/", {}},
    };
    const std::vector<AreaDef> areas = {
        {"pwr_area", "00000000-0000-4000-8000-000000002401", R"((layer "F.Cu"))", false, true, true,
         R"((sheetname "/Power/"))", {{10, 10}, {35, 10}, {35, 35}, {10, 35}}},
    };
    const std::string pcb_path = tmp.write("board.kicad_pcb", build_rule_area_pcb(parts, areas));
    const std::string fp_path = tmp.write("fp.json", R"({"schema_version": 1})");

    // Invalid option values and standalone misuse fail cleanly.
    CHECK(invoke_cli({"--rule-areas"}).code != 0);
    CHECK(invoke_cli({"--rule-areas", "bogus", "--pcb-in", pcb_path, "--place", "all"}).code != 0);
    CHECK(invoke_cli({"--rule-areas", "soft", "--pcb-in", pcb_path}).code != 0);

    // --check-floorplan reports outside parts from active placement rule areas.
    const std::string chk_rep = tmp.path("chk.json");
    const CliRun chk = invoke_cli({"--pcb-in", pcb_path, "--check-floorplan", fp_path,
                                   "--rule-areas", "soft", "--report", chk_rep});
    CHECK(chk.code == 0);
    CHECK_THAT(chk.err, ContainsSubstring("outside parts: R1 R2"));

    // --place all --place-only --rule-areas hard moves R1 and R2 inside pwr_area.
    const std::string out_pcb = tmp.path("out.kicad_pcb");
    const std::string out_rep = tmp.path("rep.json");
    const CliRun placed = invoke_cli({"--pcb-in", pcb_path, "--pcb-out", out_pcb,
                                      "--place", "all", "--place-only",
                                      "--rule-areas", "hard", "--place-report", out_rep});
    INFO(placed.err);
    CHECK(placed.code == 0);
    std::ifstream is(out_rep, std::ios::binary);
    const std::string rep_json((std::istreambuf_iterator<char>(is)), {});
    CHECK_THAT(rep_json, ContainsSubstring("\"rule_areas\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"outside_parts\": []"));

    // Closed-loop place-route-verify populates rule_areas in JSON.
    const std::string loop_rep = tmp.path("loop.json");
    const CliRun looped = invoke_cli({"--pcb-in", pcb_path, "--place", "all", "--place-rounds", "1",
                                      "--rule-areas", "soft", "--place-report", loop_rep});
    INFO(looped.err);
    CHECK(looped.code == 0);
    std::ifstream lis(loop_rep, std::ios::binary);
    const std::string loop_json((std::istreambuf_iterator<char>(lis)), {});
    CHECK_THAT(loop_json, ContainsSubstring("\"rule_areas\""));
    CHECK_THAT(loop_json, ContainsSubstring("\"outside_parts\": []"));

    // --floorplan-svg draws polygon hard fences from active rule areas.
    const std::string svg_path = tmp.path("fp.svg");
    const CliRun preview = invoke_cli({"--pcb-in", pcb_path, "--floorplan-svg", svg_path,
                                       "--rule-areas", "hard"});
    INFO(preview.err);
    CHECK(preview.code == 0);
    std::ifstream sis(svg_path, std::ios::binary);
    const std::string svg_text((std::istreambuf_iterator<char>(sis)), {});
    CHECK_THAT(svg_text, ContainsSubstring("<polygon"));
}

TEST_CASE("Rule areas cover concave interior seeding, cutouts, exclusive polygon fences, and fallbacks",
          "[rule_areas][placer][place_route_loop][placement_io]") {
    // Deep L-shape [10..50]x[10..50] minus [22..50]x[22..50]: bbox center (30,30) lies outside polygon!
    const std::vector<Vec2> deep_l_yup = {
        {10000, -10000}, {50000, -10000}, {50000, -22000},
        {22000, -22000}, {22000, -50000}, {10000, -50000},
    };
    const std::vector<Vec2> hole_yup = {
        {13000, -13000}, {18000, -13000}, {18000, -18000}, {13000, -18000},
    };

    PlacerBoard pb;
    pb.name = "concave_test";
    pb.outline_um = {{0, 0}, {80000, 0}, {80000, -60000}, {0, -60000}};
    auto make_part = [](std::string ref, double x, double y, std::string cls = "") {
        PlacerPart p;
        p.ref = std::move(ref);
        p.pos_um = {x, y};
        p.local_courtyard_um = {-1500, -1000, 1500, 1000};
        if (!cls.empty()) p.component_classes.push_back(std::move(cls));
        PlacerPin pin;
        pin.name = "1";
        pin.net_name = "N1";
        pin.local_pos_um = {0, 0};
        pin.pad_radius_um = 300;
        p.pins.push_back(pin);
        return p;
    };
    pb.parts.push_back(make_part("U1", 60000, -30000, "DeepL"));
    pb.parts.push_back(make_part("U2", 15000, -15000, "Other"));  // sits inside exclusive fence -> must be pushed out
    pb.parts.push_back(make_part("U3", 65000, -30000, "DeepL"));

    FloorplanSpec fp;
    FloorplanBlock blk;
    blk.name = "deep_l_fence";
    blk.component_classes = {"DeepL"};
    blk.hard_fence_polygon_um = deep_l_yup;
    blk.hard_fence_cutouts_um = {hole_yup};
    blk.hard_fence_um = FloorplanBox{10000, -50000, 50000, -10000};
    blk.hard_fence_exclusive = true;
    blk.from_rule_area = true;
    blk.preferred_side = PlacerSidePreference::Front;
    blk.hard_side = true;
    fp.blocks.push_back(blk);

    PlacerOptions popt;
    popt.mode = PlacerMode::All;
    const PlacerResult pres = place_board(pb, fp, popt);
    INFO(pres.report.error);
    REQUIRE(pres.ok);
    CHECK(pres.report.legality.ok);

    // Invalid polygon in FloorplanBlock is rejected by validate_floorplan.
    FloorplanSpec bad_fp = fp;
    bad_fp.blocks[0].hard_fence_polygon_um = {{0, 0}, {1000, 0}};
    std::string verr;
    CHECK_FALSE(validate_floorplan(bad_fp, &verr));
    FloorplanSpec bad_target = fp;
    bad_target.blocks[0].hard_fence_polygon_um.clear();
    bad_target.blocks[0].target_polygon_um = {{0, 0}, {1000, 0}};
    CHECK_FALSE(validate_floorplan(bad_target, &verr));

    // Opposite hard sides on shared member fail feasibility.
    FloorplanSpec opp_fp = fp;
    FloorplanBlock blk2 = blk;
    blk2.name = "deep_l_back";
    blk2.preferred_side = PlacerSidePreference::Back;
    blk2.hard_fence_exclusive = false;
    opp_fp.blocks[0].hard_fence_exclusive = false;
    opp_fp.blocks.push_back(blk2);
    const auto opp_feas = check_floorplan_feasibility(pb, opp_fp, popt);
    CHECK_FALSE(opp_feas.ok);

    // Soft mode with deep concave polygon + cutout also runs cleanly.
    FloorplanSpec soft_fp;
    FloorplanBlock sblk;
    sblk.name = "deep_l_soft";
    sblk.component_classes = {"DeepL"};
    sblk.target_polygon_um = deep_l_yup;
    sblk.target_cutouts_um = {hole_yup};
    sblk.target_box_um = FloorplanBox{10000, -50000, 50000, -10000};
    sblk.from_rule_area = true;
    soft_fp.blocks.push_back(sblk);
    const PlacerResult sres = place_board(pb, soft_fp, popt);
    REQUIRE(sres.ok);

    // PlacementKeepout source fallback and unnamed rule area + footprint without courtyard.
    CHECK(std::string(placement_rule_area_source_name(PlacementRuleAreaSource::None)) == "none");
    PlacementKeepout empty_ko;
    PlacementPart dummy_part;
    CHECK_FALSE(empty_ko.matches_placement_part(dummy_part));
    const std::string nocy_pcb = R"((kicad_pcb (version 20260206) (generator "test")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (31 "F.CrtYd" user))
      (net 0 "")
      (gr_rect (start 0 0) (end 60 60) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
      (footprint "Test:NoCy" (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000009001")
        (at 20 20) (property "Reference" "R1" (at 0 0) (layer "F.Fab"))
        (sheetname "/S/")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu")))
      (zone (net 0) (net_name "") (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000009002")
        (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))
        (placement (enabled yes) (sheetname "/S/"))
        (polygon (pts (xy 10 10) (xy 30 10) (xy 30 30) (xy 10 30))))
      (zone (net 0) (net_name "") (layer "F.Cu") (uuid "00000000-0000-4000-8000-000000009003")
        (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))
        (placement (enabled yes) (sheetname "/S/"))
        (polygon (pts (xy 35 10) (xy 50 10) (xy 50 30) (xy 35 30))))
    ))";
    const auto rep = evaluate_placement_rule_areas(extract_placement_board_from_text(nocy_pcb));
    REQUIRE(rep.areas.size() == 2);
    CHECK(rep.areas[0].outside_parts.empty());
    CHECK(rep.areas[1].outside_parts == std::vector<std::string>{"R1"});
}
