// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 347: write inferred blocks and rules as an editable schema_version = 1 floorplan file.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/floorplan_check.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path = fs::temp_directory_path() /
                    ("kr_fp_export_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    TempDir() { fs::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
    std::string file(const std::string& name, const std::string& text) const {
        std::ofstream(path / name, std::ios::binary) << text;
        return at(name);
    }
};

std::string slurp(const std::string& path) {
    std::ifstream is(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(is), {}};
}

struct CliOut {
    int code;
    std::string out;
    std::string err;
};

CliOut run_cli_args(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, out.str(), err.str()};
}

// Build a synthetic 2-layer KiCad board with distinct power, analog, and digital blocks,
// optional KiCad group, optional sheet hierarchy, and configurable part order / positions.
struct SynthFpSpec {
    std::string ref;
    std::string value;
    std::string lib_id;
    std::string uuid;
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle = 0.0;
    std::string sheet;
    std::vector<std::pair<std::string, std::string>> pads;  // (pad_num, net_name)
    bool locked = false;
};

std::string build_synth_board(const std::vector<SynthFpSpec>& fps,
                              const std::vector<std::pair<std::string, std::vector<std::string>>>& groups = {},
                              bool reverse_nets = false) {
    std::set<std::string> net_set;
    for (const auto& f : fps) {
        for (const auto& [p, n] : f.pads) {
            if (!n.empty()) net_set.insert(n);
        }
    }
    std::vector<std::string> nets(net_set.begin(), net_set.end());
    if (reverse_nets) std::reverse(nets.begin(), nets.end());
    std::map<std::string, int> net_id;
    net_id[""] = 0;
    for (std::size_t i = 0; i < nets.size(); ++i) net_id[nets[i]] = static_cast<int>(i + 1);

    std::ostringstream os;
    os << "(kicad_pcb (version 20240108) (generator \"test_item347\")\n"
       << "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) "
          "(44 \"Edge.Cuts\" user) (46 \"B.CrtYd\" user) (47 \"F.CrtYd\" user))\n"
       << "  (net 0 \"\")\n";
    for (std::size_t i = 0; i < nets.size(); ++i) {
        os << "  (net " << (i + 1) << " \"" << nets[i] << "\")\n";
    }
    os << "  (gr_rect (start 0 0) (end 80 60) (layer \"Edge.Cuts\") (width 0.1))\n";

    for (const auto& f : fps) {
        os << "  (footprint \"" << f.lib_id << "\" " << (f.locked ? "(locked yes) " : "")
           << "(layer \"F.Cu\") (uuid \"" << f.uuid << "\") (at " << f.x_mm << " " << f.y_mm << " " << f.angle
           << ")\n"
           << "    (property \"Reference\" \"" << f.ref << "\" (at 0 0) (layer \"F.SilkS\"))\n"
           << "    (property \"Value\" \"" << f.value << "\" (at 0 1) (layer \"F.Fab\"))\n";
        if (!f.sheet.empty()) {
            os << "    (sheetname \"" << f.sheet << "\")\n"
               << "    (path \"/" << f.sheet << "/" << f.uuid << "\")\n";
        }
        const double half_w = std::max(1.0, 0.5 * static_cast<double>(f.pads.size()) * 0.6);
        os << "    (fp_rect (start " << -half_w << " -1.0) (end " << half_w
           << " 1.0) (layer \"F.CrtYd\") (width 0.05))\n";
        for (std::size_t pi = 0; pi < f.pads.size(); ++pi) {
            const double px = -half_w + 0.5 + static_cast<double>(pi) * 0.6;
            const auto& [pnum, nname] = f.pads[pi];
            os << "    (pad \"" << pnum << "\" smd rect (at " << px << " 0 " << f.angle
               << ") (size 0.35 0.5) (layers \"F.Cu\") (net " << net_id.at(nname) << " \"" << nname << "\"))\n";
        }
        os << "  )\n";
    }

    int gid = 0;
    for (const auto& [gname, member_uuids] : groups) {
        os << "  (group \"" << gname << "\" (uuid \"10000000-0000-0000-0000-00000000000" << gid++
           << "\") (members";
        for (const auto& u : member_uuids) os << " \"" << u << "\"";
        os << "))\n";
    }
    os << ")\n";
    return os.str();
}

// Board with a switching power stage, an analog front-end, and a digital MCU block
// (exercising inferred blocks, keep_away between power & analog, and adjacency between digital & analog).
std::vector<SynthFpSpec> make_mixed_signal_parts(double offset_x = 0.0, double offset_y = 0.0) {
    return {
        // Power stage (switching buck)
        {"U1", "TPS54302", "Package_TO_SOT_SMD:SOT-23-6", "00000000-0000-0000-0000-000000000001",
         10 + offset_x, 10 + offset_y, 0, "",
         {{"1", "VIN"}, {"2", "GND"}, {"3", "SW"}, {"4", "FB"}, {"5", "PWR_EN"}}},
        {"L1", "10uH", "Inductor_SMD:L_6060", "00000000-0000-0000-0000-000000000002",
         16 + offset_x, 10 + offset_y, 0, "",
         {{"1", "SW"}, {"2", "+3V3"}}},
        {"R1", "10k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000003",
         22 + offset_x, 10 + offset_y, 0, "",
         {{"1", "FB"}, {"2", "+3V3"}}},
        {"R2", "3.3k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000004",
         26 + offset_x, 10 + offset_y, 0, "",
         {{"1", "FB"}, {"2", "GND"}}},

        // Analog front-end
        {"U2", "OPA2376", "Package_SO:SOIC-8", "00000000-0000-0000-0000-000000000005",
         10 + offset_x, 25 + offset_y, 0, "",
         {{"1", "AIN_SIG"}, {"2", "ADC_OUT"}, {"3", "VREF"}, {"4", "GND"}, {"5", "+3V3"}}},
        {"R3", "1k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000006",
         18 + offset_x, 25 + offset_y, 0, "",
         {{"1", "AIN_SIG"}, {"2", "SENSOR_IN"}}},
        {"R4", "10k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000007",
         24 + offset_x, 25 + offset_y, 0, "",
         {{"1", "AIN_SIG"}, {"2", "VREF"}}},

        // Digital MCU cluster
        {"U3", "STM32G0", "Package_QFP:LQFP-32", "00000000-0000-0000-0000-000000000008",
         10 + offset_x, 42 + offset_y, 0, "",
         {{"1", "+3V3"}, {"2", "GND"}, {"3", "SPI_MOSI"}, {"4", "SPI_CLK"}, {"5", "ADC_OUT"}, {"6", "PWR_EN"}}},
        {"R5", "4.7k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000009",
         20 + offset_x, 42 + offset_y, 0, "",
         {{"1", "SPI_MOSI"}, {"2", "SPI_CLK"}}},
        {"R6", "10k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000010",
         26 + offset_x, 42 + offset_y, 0, "",
         {{"1", "SPI_MOSI"}, {"2", "+3V3"}}},
    };
}

}  // namespace

TEST_CASE("Floorplan JSON format_floorplan_json round-trips all fields and validates source", "[floorplan_export]") {
    CHECK(is_valid_floorplan_source("user"));
    CHECK(is_valid_floorplan_source("kicad_group"));
    CHECK(is_valid_floorplan_source("sheet"));
    CHECK(is_valid_floorplan_source("inferred"));
    CHECK_FALSE(is_valid_floorplan_source(""));
    CHECK_FALSE(is_valid_floorplan_source("auto"));

    FloorplanSpec spec;
    FloorplanBlock b1;
    b1.name = "power_stage";
    b1.domain = "power";
    b1.source = "kicad_group";
    b1.refs = {"L1", "U1"};
    b1.ref_globs = {"Q*"};
    b1.sheet_names = {"Power"};
    b1.group_names = {"BuckGroup"};
    b1.cohesion_weight = 4.123456789012345;
    b1.region_weight = 1.75;
    b1.preferred_side = PlacerSidePreference::Front;
    b1.target_box_um = FloorplanBox{1000.0, -20000.0, 25000.0, -2000.0};
    b1.hard_fence_um = FloorplanBox{500.0, -22000.0, 26000.0, -1000.0};
    b1.hard_fence_exclusive = false;
    spec.blocks.push_back(b1);

    FloorplanBlock b2;
    b2.name = "analog_afe";
    b2.domain = "analog_rf";
    b2.source = "sheet";
    b2.refs = {"R3", "U2"};
    b2.cohesion_weight = 3.2;
    b2.preferred_side = PlacerSidePreference::Back;
    spec.blocks.push_back(b2);

    spec.keep_away.push_back({"analog_afe", "power_stage", 8000.0, 8.0, true, "inferred"});
    spec.adjacency.push_back({"analog_afe", "power_stage", 1.25, 15000.0, "user"});

    FloorplanPartRule pr;
    pr.ref = "U1";
    pr.source = "user";
    pr.fixed_point_um = Vec2{12500.0, -15250.0};
    pr.board_edge = "north";
    pr.edge_margin_mm = 1.5;
    pr.attach_to_part = "U2";
    pr.attach_to_pin = "1";
    pr.max_distance_mm = 6.5;
    pr.source_page = 14;
    spec.part_rules.push_back(pr);

    spec.connectors.push_back({"J1", "left", 90, "user"});

    FloorplanChannelArray ca;
    ca.name = "ch_bank";
    ca.mode = ChannelArrayMode::Soft;
    ca.layout = ChannelArrayLayout::Grid;
    ca.columns = 2;
    ca.pitch_x_um = 4500.0;
    ca.pitch_y_um = 3500.0;
    ca.origin_um = Vec2{5000.0, -5000.0};
    ca.soft_weight = 2.5;
    ca.auto_discover = false;
    ca.anchor_ref = "J1";
    ca.min_channels = 2;
    ca.source = "user";
    ca.roles.push_back({"r", {0.0, 0.0}, 90.0, ChannelArraySide::Front});
    ca.slices.push_back({0, {"R1"}, "J1", "1"});
    ca.slices.push_back({1, {"R2"}, "J1", "2"});
    spec.channel_arrays.push_back(ca);

    spec.intent.hot_loops.push_back({"buck", {{"U1", "VIN"}, {"U1", "GND"}}, 20.0});
    spec.intent.chains.push_back({"sig", {"U1", "R3", "U2"}, 1.3});
    spec.intent.crystal_min_edge_mm.push_back({"Y1", 3.0});
    spec.intent.radio_max_edge_mm.push_back({"U2", 4.0});
    spec.intent.blocks.push_back({"blk", {"U1", "L1"}, {"U2"}});

    const std::string json1 = format_floorplan_json(spec);
    FloorplanSpec parsed;
    std::string err;
    REQUIRE(parse_floorplan_json(json1, parsed, &err));
    INFO(err);
    const std::string json2 = format_floorplan_json(parsed);
    CHECK(json1 == json2);
    REQUIRE(parsed.blocks.size() == 2);
    CHECK(parsed.blocks[0].source == "kicad_group");
    CHECK(parsed.blocks[0].cohesion_weight == b1.cohesion_weight);
    CHECK(parsed.blocks[1].source == "sheet");
    REQUIRE(parsed.keep_away.size() == 1);
    CHECK(parsed.keep_away[0].source == "inferred");
    REQUIRE(parsed.adjacency.size() == 1);
    CHECK(parsed.adjacency[0].source == "user");
    REQUIRE(parsed.part_rules.size() == 1);
    CHECK(parsed.part_rules[0].source == "user");
    REQUIRE(parsed.connectors.size() == 1);
    CHECK(parsed.connectors[0].source == "user");
    REQUIRE(parsed.channel_arrays.size() == 1);
    CHECK(parsed.channel_arrays[0].source == "user");

    // Invalid source rejected by parser and validator.
    FloorplanSpec bad;
    CHECK_FALSE(parse_floorplan_json(
        R"({"schema_version": 1, "blocks": [{"name": "a", "refs": ["U1"], "source": "bogus"}]})", bad, &err));
    CHECK_THAT(err, ContainsSubstring("source"));
    FloorplanSpec bad_val = spec;
    bad_val.keep_away[0].source = "unknown";
    CHECK_FALSE(validate_floorplan(bad_val, &err));
    CHECK_THAT(err, ContainsSubstring("source"));
}

TEST_CASE("Exported floorplan is idempotent, permutation-invariant, Item-46 safe, and preserves sources",
          "[floorplan_export]") {
    // Board with all four source kinds: user block (when passed in), kicad_group, sheet, and inferred.
    std::vector<SynthFpSpec> parts = make_mixed_signal_parts();
    // Put power parts in a KiCad group, and give analog + digital two named sheets on a second board below.
    const std::vector<std::pair<std::string, std::vector<std::string>>> groups = {
        {"PowerStage", {"00000000-0000-0000-0000-000000000001", "00000000-0000-0000-0000-000000000002"}}};

    const KiCadPcb pcb1 = read_kicad_pcb(build_synth_board(parts, groups, false));
    PlaceRouteLoopOptions opt;
    opt.enable_region_inference = true;

    const FloorplanExportResult exp1 = export_floorplan(pcb1, opt);
    INFO(exp1.error);
    REQUIRE(exp1.ok);
    REQUIRE_FALSE(exp1.json.empty());
    CHECK(exp1.json.find("__kr_reg_") == std::string::npos);

    // Every block and rule has a valid source; no movable position or box is ever written.
    bool saw_kicad_group = false;
    bool saw_inferred = false;
    for (const FloorplanBlock& b : exp1.floorplan.blocks) {
        CHECK(is_valid_floorplan_source(b.source));
        CHECK_FALSE(b.target_box_um.has_value());
        CHECK_FALSE(b.hard_fence_um.has_value());
        if (b.name == "PowerStage") {
            CHECK(b.source == "kicad_group");
            saw_kicad_group = true;
        }
        if (b.source == "inferred") saw_inferred = true;
    }
    CHECK(saw_kicad_group);
    CHECK(saw_inferred);
    CHECK_FALSE(exp1.floorplan.keep_away.empty());
    for (const FloorplanKeepAway& ka : exp1.floorplan.keep_away) {
        CHECK(ka.source == "inferred");
        CHECK_FALSE(ka.hard);
    }
    for (const FloorplanAdjacency& adj : exp1.floorplan.adjacency) {
        CHECK(adj.source == "inferred");
    }

    // Write -> read -> write gives the exact same bytes (including source preservation).
    PlaceRouteLoopOptions opt_rt = opt;
    std::string err;
    REQUIRE(parse_floorplan_json(exp1.json, opt_rt.floorplan, &err));
    const FloorplanExportResult exp2 = export_floorplan(pcb1, opt_rt);
    INFO(exp2.error);
    REQUIRE(exp2.ok);
    CHECK(exp1.json == exp2.json);

    // Reordering arrays in the input floorplan JSON changes nothing.
    PlaceRouteLoopOptions opt_perm = opt_rt;
    std::reverse(opt_perm.floorplan.blocks.begin(), opt_perm.floorplan.blocks.end());
    for (auto& b : opt_perm.floorplan.blocks) std::reverse(b.refs.begin(), b.refs.end());
    std::reverse(opt_perm.floorplan.keep_away.begin(), opt_perm.floorplan.keep_away.end());
    std::reverse(opt_perm.floorplan.adjacency.begin(), opt_perm.floorplan.adjacency.end());
    const FloorplanExportResult exp_perm = export_floorplan(pcb1, opt_perm);
    REQUIRE(exp_perm.ok);
    CHECK(exp1.json == exp_perm.json);

    // Permuting board footprint/net order AND moving all movable parts changes nothing (Item 46).
    std::vector<SynthFpSpec> moved = make_mixed_signal_parts(17.5, 9.25);
    std::reverse(moved.begin(), moved.end());
    const KiCadPcb pcb_moved = read_kicad_pcb(build_synth_board(moved, groups, true));
    const FloorplanExportResult exp_moved = export_floorplan(pcb_moved, opt);
    REQUIRE(exp_moved.ok);
    CHECK(exp1.json == exp_moved.json);

    // Named sheets receive source = "sheet", and a user block prevents inferring a second block for its parts.
    std::vector<SynthFpSpec> sheet_parts = make_mixed_signal_parts();
    for (std::size_t i = 0; i < 4; ++i) sheet_parts[i].sheet = "PowerSheet";
    for (std::size_t i = 4; i < 7; ++i) sheet_parts[i].sheet = "AnalogSheet";
    for (std::size_t i = 7; i < sheet_parts.size(); ++i) sheet_parts[i].sheet = "DigitalSheet";
    const KiCadPcb pcb_sheets = read_kicad_pcb(build_synth_board(sheet_parts));

    PlaceRouteLoopOptions opt_user = opt;
    FloorplanBlock user_blk;
    user_blk.name = "custom_mcu";
    user_blk.domain = "digital";
    user_blk.refs = {"U3", "R5"};
    opt_user.floorplan.blocks.push_back(user_blk);
    FloorplanPartRule user_rule;
    user_rule.ref = "U3";
    user_rule.board_edge = "east";
    user_rule.edge_margin_mm = 3.0;
    opt_user.floorplan.part_rules.push_back(user_rule);

    const FloorplanExportResult exp_sheets = export_floorplan(pcb_sheets, opt_user);
    REQUIRE(exp_sheets.ok);
    int u3_blocks = 0;
    bool saw_user_block = false;
    bool saw_sheet_block = false;
    for (const FloorplanBlock& b : exp_sheets.floorplan.blocks) {
        if (b.name == "custom_mcu") {
            CHECK(b.source == "user");
            saw_user_block = true;
        }
        if (b.source == "sheet") saw_sheet_block = true;
        if (std::find(b.refs.begin(), b.refs.end(), "U3") != b.refs.end()) ++u3_blocks;
    }
    CHECK(saw_user_block);
    CHECK(saw_sheet_block);
    CHECK(u3_blocks == 1);  // Never infer a second block for a part that already has one.
    REQUIRE(exp_sheets.floorplan.part_rules.size() == 1);
    CHECK(exp_sheets.floorplan.part_rules[0].source == "user");
}

TEST_CASE("Placement from exported floorplan equals placement from inferred rules, and editing one part only changes its rules",
          "[floorplan_export]") {
    const KiCadPcb pcb = read_kicad_pcb(build_synth_board(make_mixed_signal_parts()));
    PlaceRouteLoopOptions base_opt;
    base_opt.placement_mode = PlacementMode::All;
    base_opt.enable_region_inference = true;
    base_opt.write_back_pcb = true;
    base_opt.placer_options.seed = 1;

    // 1. Place directly from inferred rules.
    const PlaceOnlyResult res_inferred = run_place_only(pcb, base_opt);
    INFO(res_inferred.error);
    REQUIRE(res_inferred.ok);

    // 2. Export floorplan, read it back, and place from the file.
    const FloorplanExportResult exp = export_floorplan(pcb, base_opt);
    REQUIRE(exp.ok);
    PlaceRouteLoopOptions file_opt = base_opt;
    std::string err;
    REQUIRE(parse_floorplan_json(exp.json, file_opt.floorplan, &err));
    const PlaceOnlyResult res_from_file = run_place_only(pcb, file_opt);
    INFO(res_from_file.error);
    REQUIRE(res_from_file.ok);
    CHECK(res_inferred.placed_pcb_text == res_from_file.placed_pcb_text);

    // --check-floorplan passes on the placed board.
    const FloorplanRuleReport chk = check_floorplan_rules(read_kicad_pcb(res_from_file.placed_pcb_text),
                                                          file_opt.floorplan);
    CHECK(chk.ok());
    CHECK_FALSE(chk.hard_rule_broken());

    // Changing `source` has zero effect on placement ("The placer does not use this field").
    PlaceRouteLoopOptions src_opt = file_opt;
    for (auto& b : src_opt.floorplan.blocks) b.source = "user";
    for (auto& ka : src_opt.floorplan.keep_away) ka.source = "user";
    for (auto& adj : src_opt.floorplan.adjacency) adj.source = "user";
    const PlaceOnlyResult res_source_changed = run_place_only(pcb, src_opt);
    REQUIRE(res_source_changed.ok);
    CHECK(res_from_file.placed_pcb_text == res_source_changed.placed_pcb_text);

    // 3. Move one part (R6) to a different block: only its block membership/rules change.
    REQUIRE(file_opt.floorplan.blocks.size() >= 2);
    FloorplanSpec edited = file_opt.floorplan;
    std::size_t from_idx = edited.blocks.size();
    std::size_t to_idx = edited.blocks.size();
    for (std::size_t i = 0; i < edited.blocks.size(); ++i) {
        if (std::find(edited.blocks[i].refs.begin(), edited.blocks[i].refs.end(), "R6") !=
            edited.blocks[i].refs.end()) {
            from_idx = i;
        } else if (to_idx == edited.blocks.size()) {
            to_idx = i;
        }
    }
    REQUIRE(from_idx < edited.blocks.size());
    REQUIRE(to_idx < edited.blocks.size());
    REQUIRE(edited.blocks[from_idx].refs.size() >= 2);
    std::erase(edited.blocks[from_idx].refs, "R6");
    edited.blocks[to_idx].refs.push_back("R6");
    std::sort(edited.blocks[to_idx].refs.begin(), edited.blocks[to_idx].refs.end());

    PlaceRouteLoopOptions edit_opt = base_opt;
    edit_opt.floorplan = edited;
    const FloorplanExportResult exp_edited = export_floorplan(pcb, edit_opt);
    REQUIRE(exp_edited.ok);
    REQUIRE(exp_edited.floorplan.blocks.size() == edited.blocks.size());
    int r6_count = 0;
    for (std::size_t i = 0; i < edited.blocks.size(); ++i) {
        const auto& orig_b = file_opt.floorplan.blocks[i];
        const auto& new_b = exp_edited.floorplan.blocks[i];
        CHECK(new_b.name == orig_b.name);
        if (std::find(new_b.refs.begin(), new_b.refs.end(), "R6") != new_b.refs.end()) ++r6_count;
        if (i != from_idx && i != to_idx) {
            CHECK(new_b.refs == orig_b.refs);
        } else {
            CHECK(new_b.refs == edited.blocks[i].refs);
        }
    }
    CHECK(r6_count == 1);  // No second block inferred for the moved part.
    // All existing block-level keep_away and adjacency rules stay intact.
    CHECK(exp_edited.floorplan.keep_away.size() == file_opt.floorplan.keep_away.size());
    CHECK(exp_edited.floorplan.adjacency.size() == file_opt.floorplan.adjacency.size());

    // Write -> read -> write on the edited file is also byte-identical.
    PlaceRouteLoopOptions edit_rt = base_opt;
    REQUIRE(parse_floorplan_json(exp_edited.json, edit_rt.floorplan, &err));
    const FloorplanExportResult exp_edited2 = export_floorplan(pcb, edit_rt);
    REQUIRE(exp_edited2.ok);
    CHECK(exp_edited.json == exp_edited2.json);

    // Placement from the edited file succeeds and satisfies all hard rules.
    const PlaceOnlyResult res_edited = run_place_only(pcb, edit_opt);
    INFO(res_edited.error);
    REQUIRE(res_edited.ok);
    CHECK(check_floorplan_rules(read_kicad_pcb(res_edited.placed_pcb_text), edit_opt.floorplan).ok());
}

TEST_CASE("Kill criterion refuses unrepresentable rules and writes no file", "[floorplan_export]") {
    // Board with an active IC + decoupling capacitor between +3V3 and GND.
    std::vector<SynthFpSpec> parts = {
        {"U1", "STM32", "Package_QFP:LQFP-32", "00000000-0000-0000-0000-000000000001", 20, 20, 0, "",
         {{"1", "+3V3"}, {"2", "GND"}, {"3", "SIG_A"}, {"4", "SIG_B"}, {"5", "SIG_C"}, {"6", "SIG_D"},
          {"7", "SIG_E"}, {"8", "SIG_F"}}},
        {"C1", "100nF", "Capacitor_SMD:C_0603", "00000000-0000-0000-0000-000000000002", 30, 20, 0, "",
         {{"1", "+3V3"}, {"2", "GND"}}},
        {"R1", "10k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000003", 35, 20, 0, "",
         {{"1", "SIG_A"}, {"2", "GND"}}},
    };
    const KiCadPcb pcb = read_kicad_pcb(build_synth_board(parts));

    // 1. Active --place-decoupling on cannot be represented without loss.
    PlaceRouteLoopOptions dec_opt;
    dec_opt.enable_region_inference = true;
    dec_opt.place_decoupling = true;
    const FloorplanExportResult dec_exp = export_floorplan(pcb, dec_opt);
    CHECK_FALSE(dec_exp.ok);
    CHECK(dec_exp.json.empty());
    CHECK_FALSE(dec_exp.unrepresentable_rules.empty());
    CHECK_THAT(dec_exp.error, ContainsSubstring("decoupling_rule:C1->U1"));

    // 2. Active bypass loop reservation cannot be represented without loss.
    PlaceRouteLoopOptions byp_opt;
    byp_opt.enable_region_inference = true;
    DecouplingLoopSpec loop;
    loop.name = "vcc_bypass";
    loop.reserve_before_routing = true;
    byp_opt.decoupling_loops.push_back(loop);
    const FloorplanExportResult byp_exp = export_floorplan(pcb, byp_opt);
    CHECK_FALSE(byp_exp.ok);
    CHECK(byp_exp.json.empty());
    CHECK_THAT(byp_exp.error, ContainsSubstring("bypass_loop:vcc_bypass"));

    // 3. Shared reference placed into two distinct blocks cannot be represented without loss.
    std::vector<SynthFpSpec> dup_parts = {
        {"DUP1", "10k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000011", 10, 10, 0, "SheetA",
         {{"1", "NET_A"}, {"2", "GND"}}},
        {"U1", "MCU", "Package_SO:SOIC-8", "00000000-0000-0000-0000-000000000012", 18, 10, 0, "SheetA",
         {{"1", "NET_A"}, {"2", "GND"}}},
        {"DUP1", "10k", "Resistor_SMD:R_0603", "00000000-0000-0000-0000-000000000013", 10, 30, 0, "SheetB",
         {{"1", "NET_B"}, {"2", "GND"}}},
        {"U2", "AMP", "Package_SO:SOIC-8", "00000000-0000-0000-0000-000000000014", 18, 30, 0, "SheetB",
         {{"1", "NET_B"}, {"2", "GND"}}},
    };
    const KiCadPcb pcb_dup = read_kicad_pcb(build_synth_board(dup_parts));
    PlaceRouteLoopOptions dup_opt;
    dup_opt.enable_region_inference = true;
    const FloorplanExportResult dup_exp = export_floorplan(pcb_dup, dup_opt);
    CHECK_FALSE(dup_exp.ok);
    CHECK(dup_exp.json.empty());
    CHECK_THAT(dup_exp.error, ContainsSubstring("shared_reference:DUP1"));

    // CLI writes no file when Kill criterion triggers.
    TempDir tmp;
    const std::string board_path = tmp.file("board.kicad_pcb", build_synth_board(parts));
    const std::string out_fp = tmp.at("should_not_exist.json");
    const auto cli_res = run_cli_args(
        {"--pcb-in", board_path, "--place", "all", "--place-only",
         "--place-decoupling", "on", "--floorplan-out", out_fp});
    CHECK(cli_res.code != 0);
    CHECK_THAT(cli_res.err, ContainsSubstring("decoupling_rule:C1->U1"));
    CHECK_FALSE(fs::exists(out_fp));
}

TEST_CASE("CLI --floorplan-out round-trip, placement parity, and error handling", "[floorplan_export]") {
    TempDir tmp;
    const std::string board_path = tmp.file("mixed.kicad_pcb", build_synth_board(make_mixed_signal_parts()));
    const std::string fp1 = tmp.at("fp1.json");
    const std::string fp2 = tmp.at("fp2.json");
    const std::string svg = tmp.at("fp.svg");
    const std::string reg_rep = tmp.at("regions.json");
    const std::string placed_a = tmp.at("placed_a.kicad_pcb");
    const std::string placed_b = tmp.at("placed_b.kicad_pcb");

    // 1. Standalone export with optional SVG and region report.
    const auto r1 = run_cli_args(
        {"--pcb-in", board_path, "--floorplan-out", fp1, "--floorplan-svg", svg, "--report", reg_rep});
    INFO(r1.err);
    REQUIRE(r1.code == 0);
    REQUIRE(fs::exists(fp1));
    REQUIRE(fs::exists(svg));
    REQUIRE(fs::exists(reg_rep));

    // 2. Write -> read -> write via CLI gives identical bytes.
    const auto r2 = run_cli_args(
        {"--pcb-in", board_path, "--floorplan", fp1, "--floorplan-out", fp2});
    INFO(r2.err);
    REQUIRE(r2.code == 0);
    CHECK(slurp(fp1) == slurp(fp2));

    // 3. Placement parity: inferred vs exported floorplan file.
    const auto pa = run_cli_args(
        {"--pcb-in", board_path, "--place", "all", "--place-only", "--pcb-out", placed_a});
    INFO(pa.err);
    REQUIRE(pa.code == 0);
    const auto pb = run_cli_args(
        {"--pcb-in", board_path, "--place", "all", "--place-only", "--floorplan", fp1,
         "--pcb-out", placed_b});
    INFO(pb.err);
    REQUIRE(pb.code == 0);
    CHECK(slurp(placed_a) == slurp(placed_b));

    // 4. --check-floorplan passes on the placed board.
    const auto chk = run_cli_args({"--pcb-in", placed_b, "--check-floorplan", fp1});
    INFO(chk.err);
    CHECK(chk.code == 0);

    // 5. Usage and invalid-path errors.
    CHECK(run_cli_args({"--floorplan-out", fp1}).code == 64);
    CHECK(run_cli_args({"--pcb-in", board_path, "--floorplan-out"}).code == 64);
    CHECK(run_cli_args({"--pcb-in", board_path, "--floorplan-out", fp1, "--floorplan-out", fp2}).code ==
          64);
    CHECK(run_cli_args({"--pcb-in", board_path, "--floorplan-out", board_path}).code == 64);
    CHECK(run_cli_args({"--pcb-in", board_path, "--floorplan", fp1, "--floorplan-out", fp1}).code == 64);
    CHECK(run_cli_args({"--pcb-in", board_path, "--floorplan-out", fp1, "--place", "off"}).code == 64);
    CHECK(run_cli_args({"--pcb-in", board_path, "--place", "all", "--place-only",
                        "--place-weights", "uniform", "--floorplan-out", fp1}).code == 64);
    CHECK(run_cli_args({"--pcb-in", board_path, "--floorplan-out", fp1, "--pcb-out", placed_a}).code ==
          64);
    const std::string bad_out = (tmp.path / "no_such_subdir" / "fp.json").string();
    const auto r_bad = run_cli_args({"--pcb-in", board_path, "--floorplan-out", bad_out});
    CHECK(r_bad.code == 1);
    CHECK_FALSE(r_bad.err.empty());
}
