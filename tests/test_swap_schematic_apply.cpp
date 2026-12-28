// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#include "kr/board_input.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/swap_schematic_apply.hpp"

namespace {
namespace fs = std::filesystem;
using namespace kr;

const std::string channels = R"({
  "schema_version":1, "groups":[{"name":"logic","ref":"U1","type":"channels",
    "shared_pins":["5","6"], "channels":[
      {"name":"A","terminals":{"left":"1","right":"2"}},
      {"name":"B","terminals":{"left":"3","right":"4"}}]}]})";
const std::string pins = R"({
  "schema_version":1, "groups":[{"name":"inputs","ref":"U1","type":"pins","pins":["1","2"]}]})";
const std::string root_uuid = deterministic_schematic_uuid("501", "root");
const std::string sheet_uuid = deterministic_schematic_uuid("501", "logic");
const std::string instance = "/" + root_uuid + "/" + sheet_uuid;
const std::array<std::string, 6> original{"A1", "A2", "B1", "B2", "VCC", "GND"};

std::string contents(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("missing test file " + file.string());
    return {std::istreambuf_iterator<char>(in), {}};
}

struct Project {
    fs::path dir;
    fs::path board;
    std::string contract;
    SwapSchematicApproval approval;
    std::array<std::string, 6> expected = original;

    explicit Project(bool gate, bool common_supply = false)
        : dir(fs::temp_directory_path() / ("kr501-" + std::to_string(
              std::chrono::steady_clock::now().time_since_epoch().count()))),
          board(dir / "logic.kicad_pcb"), contract(gate ? channels : pins) {
        if (!fs::create_directory(dir)) throw std::runtime_error("test directory exists");
        SchematicProjectSpec project;
        project.project_name = "logic";
        project.root_sheet.file_name = "logic.kicad_sch";
        project.root_sheet.uuid = root_uuid;
        SchematicSubSheet sheet;
        sheet.sheetname = "Logic";
        sheet.sheetfile = "child.kicad_sch";
        sheet.uuid = sheet_uuid;
        sheet.x_mm = sheet.y_mm = 50.8;
        project.root_sheet.sub_sheets.push_back(sheet);
        auto& child = project.child_sheets.emplace_back();
        child.file_name = sheet.sheetfile;
        auto& lib = child.lib_symbols.emplace_back();
        lib.lib_id = "Test:Dual";
        lib.default_value = "Dual";
        lib.default_footprint = "Test:Dual6";
        std::string pcb = R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6)) (paper "A4")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.SilkS" user "F.Silkscreen")
            (39 "F.Mask" user) (44 "Edge.Cuts" user) (49 "F.Fab" user))
          (setup (pad_to_mask_clearance 0))
          (gr_rect (start 10 10) (end 40 40) (stroke (width 0.05) (type solid)) (fill no)
            (layer "Edge.Cuts") (uuid "10000000-0000-4000-8000-000000000501"))
          (footprint "Test:Dual6" (layer "F.Cu") (uuid "30000000-0000-4000-8000-000000000501") (at 20 20)
            (property "Reference" "U1" (at 0 -3 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
            (property "Value" "Dual" (at 0 -5 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
            (sheetname "Logic") (sheetfile "child.kicad_sch") (attr smd)
        )";
        for (int unit = 1; unit <= 3; ++unit) {
            auto& symbol = child.symbols.emplace_back();
            symbol.reference = "U1";
            symbol.lib_id = lib.lib_id;
            symbol.value = lib.default_value;
            symbol.footprint = lib.default_footprint;
            symbol.unit = unit;
            symbol.uuid = deterministic_schematic_uuid("501", std::to_string(unit));
            symbol.x_mm = 76.2;
            symbol.y_mm = 25.4 * (unit + 1);
            if (unit == 1) pcb += "(path \"/" + sheet_uuid + "/" + symbol.uuid + "\")\n";
            for (int side = 0; side < 2; ++side) {
                const int index = 2 * (unit - 1) + side;
                auto& pin = lib.pins.emplace_back();
                pin.number = std::to_string(index + 1);
                pin.name = original[index];
                pin.unit = unit;
                pin.at_x_mm = -5.08;
                pin.at_y_mm = side ? -2.54 : 2.54;
                auto& label = child.global_labels.emplace_back();
                label.text = original[index];
                label.x_mm = symbol.x_mm + pin.at_x_mm;
                label.y_mm = symbol.y_mm - pin.at_y_mm;
                pcb += "(pad \"" + pin.number + "\" smd rect (at 0 " + std::to_string(2 * index) +
                       ") (size 1 1) (layers \"F.Cu\" \"F.Mask\") (net \"" + label.text + "\") (pinfunction \"" +
                       pin.name + "\") (pintype \"passive\") (uuid \"" +
                       deterministic_schematic_uuid("501-pad", pin.number) + "\"))\n";
                if (unit == 1 || (gate && unit == 2))
                    approval.gates[{"U1", pin.number}] = {instance, "U1", unit};
            }
        }
        if (common_supply) {
            child.symbols.pop_back();
            child.global_labels.resize(4);
            for (int index : {4, 5}) {
                auto& pin = lib.pins[index];
                pin.unit = 0;
                pin.at_x_mm = 5.08;
                for (const auto& symbol : child.symbols) {
                    auto& label = child.global_labels.emplace_back();
                    label.text = original[index];
                    label.x_mm = symbol.x_mm + pin.at_x_mm;
                    label.y_mm = symbol.y_mm - pin.at_y_mm;
                }
            }
        }
        pcb += "))\n";
        std::ofstream(board, std::ios::binary) << pcb;
        for (const auto& file : generate_schematic_project(project)) {
            std::ofstream(dir / file.relative_path, std::ios::binary) << file.content;
            approval.sheet_sha256[file.relative_path] = input_sha256(file.content);
        }
        if (gate) {
            std::swap(expected[0], expected[2]);
            std::swap(expected[1], expected[3]);
            approve(make_channel_swap_moves(parse_swap_contract_json(contract), "logic", "A", "B"));
        } else {
            std::swap(expected[0], expected[1]);
            approve({{{"U1", "1"}, {"U1", "2"}}, {{"U1", "2"}, {"U1", "1"}}});
        }
    }

    void approve(const std::vector<SwapMove>& moves) {
        const auto pcb = read_kicad_pcb(contents(board));
        const auto swap = verify_swap_permutation(pcb, parse_swap_contract_json(contract), moves);
        approval.change_json = format_swap_change_record_json(build_swap_change_record(pcb, swap));
        approval.contract_sha256 = input_sha256(contract);
    }

    ~Project() { fs::remove_all(dir); }
};

// Offline stand-in for the external tools. Use a fixed independent pin table,
// never the proposed PCB or the item's own schematic extraction.
SwapSchematicChecks checked(const std::array<std::string, 6>& nets) {
    std::string text = "(export (nets ";
    for (std::size_t i = 0; i < nets.size(); ++i)
        text += "(net (name \"" + nets[i] + "\") (node (ref U1) (pin " + std::to_string(i + 1) + ")))";
    return {text + "))", true, true, true, true};
}

TEST_CASE("Schematic swap publishes a complete child-sheet project and its exact inverse", "[swap501]") {
    bool gate = false;
    bool common_supply = false;
    SECTION("two equal units and a fixed supply unit") { gate = true; }
    SECTION("two equal units with common unit-zero pins") { gate = common_supply = true; }
    SECTION("two pins on the same unit") { gate = false; }
    Project project(gate, common_supply);
    const auto dest = project.dir / "accepted";
    const auto undo = apply_swap_to_schematic(project.board, dest, project.contract, project.approval,
        [&](const auto& board) {
            CHECK(contents(board) != contents(project.board));
            CHECK(contents(board.parent_path() / "child.kicad_sch") != contents(project.dir / "child.kicad_sch"));
            CHECK_FALSE(fs::exists(dest));
            return checked(project.expected);
        });
    CHECK(contents(dest / "logic.kicad_sch") == contents(project.dir / "logic.kicad_sch"));
    const auto netlist = extract_schematic_netlist_file((dest / "logic.kicad_sch").string());
    REQUIRE(netlist.components.size() == (common_supply ? 2 : 3));
    for (const auto& c : netlist.components)
        for (const auto& pin : c.pins)
            CHECK(pin.net_name == project.expected.at(std::stoul(pin.number) - 1));
    const auto restored = project.dir / "restored";
    const auto redo = apply_swap_to_schematic(dest / project.board.filename(), restored, project.contract,
                                              undo, [](const auto&) { return checked(original); });
    CHECK(redo.change_json == project.approval.change_json);
    for (const auto* file : {"logic.kicad_sch", "child.kicad_sch", "logic.kicad_pcb"})
        CHECK(contents(restored / file) == contents(project.dir / file));
}

TEST_CASE("Schematic swap rejects stale, ineligible and incomplete records before staging", "[swap501]") {
    Project project(true);
    auto& approval = project.approval;
    auto record = parse_swap_change_record_json(approval.change_json);
    SECTION("board revision") { std::ofstream(project.board, std::ios::app) << " "; }
    SECTION("child revision") { std::ofstream(project.dir / "child.kicad_sch", std::ios::app) << " "; }
    SECTION("root revision") { approval.sheet_sha256.at("logic.kicad_sch").clear(); }
    SECTION("contract revision") { project.contract += " "; }
    SECTION("wrong instance path") { approval.gates.begin()->second.sheet_path = "/" + root_uuid; }
    SECTION("wrong unit") { approval.gates.begin()->second.unit = 2; }
    SECTION("missing gate") { approval.gates.erase(approval.gates.begin()); }
    SECTION("partial permutation") {
        record.forward.moves = {{{"U1", "1"}, {"U1", "3"}}, {{"U1", "3"}, {"U1", "1"}}};
        approval.change_json = format_swap_change_record_json(record);
    }
    SECTION("contract omits part of each physical gate") {
        project.contract = R"({"schema_version":1,"groups":[{"name":"logic","type":"channels","ref":"U1",
          "channels":[{"name":"A","terminals":{"in":"1"}},{"name":"B","terminals":{"in":"3"}}]}]})";
        approval.gates.erase({"U1", "2"});
        approval.gates.erase({"U1", "4"});
        project.approve(make_channel_swap_moves(parse_swap_contract_json(project.contract), "logic", "A", "B"));
        REQUIRE(parse_swap_change_record_json(approval.change_json).accepted);
    }
    SECTION("unequal gate") {
        project.contract.insert(project.contract.find("\"name\":\"B\""), "\"equal\":false,");
        approval.contract_sha256 = input_sha256(project.contract);
    }
    SECTION("shared pin moves") {
        record.forward.moves = {{{"U1", "5"}, {"U1", "6"}}, {{"U1", "6"}, {"U1", "5"}}};
        approval.change_json = format_swap_change_record_json(record);
    }
    SECTION("conflicting top-level summary") {
        const auto summary = approval.change_json.rfind("\"final_assignments\"");
        const auto net = approval.change_json.find("A1", summary);
        REQUIRE(net != std::string::npos);
        approval.change_json.replace(net, 2, "ZZ");
    }
    SECTION("missing top-level summary") {
        const auto start = approval.change_json.rfind("\"final_assignments\"");
        approval.change_json.erase(start, approval.change_json.rfind("\"refusals\"") - start);
    }
    SECTION("malformed top-level summary") {
        const auto start = approval.change_json.rfind("\"final_assignments\"");
        approval.change_json.replace(approval.change_json.find("\"1\"", start), 3, "1");
    }
    SECTION("wrong result digest") {
        record.board_sha256_after = record.board_sha256_before;
        approval.change_json = format_swap_change_record_json(record);
    }
    SECTION("inverse would change the original label quoting") {
        const auto file = project.dir / "child.kicad_sch";
        auto text = contents(file);
        text.replace(text.find("\"A1\"", text.find("(global_label ")), 4, "A1");
        std::ofstream(file, std::ios::binary) << text;
        approval.sheet_sha256.at("child.kicad_sch") = input_sha256(text);
    }
    SECTION("pins in different units") {
        project.contract = R"({"schema_version":1,"groups":[{"name":"in","ref":"U1","type":"pins","pins":["1","3"]}]})";
        approval.gates.erase({"U1", "2"});
        approval.gates.erase({"U1", "4"});
        project.approve({{{"U1", "1"}, {"U1", "3"}}, {{"U1", "3"}, {"U1", "1"}}});
        REQUIRE(parse_swap_change_record_json(approval.change_json).accepted);
    }
    SECTION("tampered inverse") {
        record.inverse.moves.clear();
        approval.change_json = format_swap_change_record_json(record);
    }
    SECTION("unapproved") { approval.change_json = format_swap_change_record_json({}); }
    SECTION("missing child") { approval.sheet_sha256.erase("child.kicad_sch"); }
    SECTION("invalid sheet location") { approval.sheet_sha256["../escape.kicad_sch"] = ""; }
    bool called = false;
    REQUIRE_THROWS_AS(apply_swap_to_schematic(project.board, project.dir / "out", project.contract,
        approval, [&](const auto&) { called = true; return checked(project.expected); }), std::invalid_argument);
    CHECK_FALSE(called);
    CHECK_FALSE(fs::exists(project.dir / "out"));
    CHECK_FALSE(fs::exists(project.dir / "out.staging"));
}

TEST_CASE("A project file copy error removes all staged files", "[swap501]") {
    Project project(true);
    const auto board = contents(project.board);
    const auto child = contents(project.dir / "child.kicad_sch");
    REQUIRE(fs::create_directory(project.dir / "logic.kicad_pro"));
    REQUIRE_THROWS_AS(apply_swap_to_schematic(project.board, project.dir / "out", project.contract,
        project.approval, [&](const auto&) { return checked(project.expected); }), fs::filesystem_error);
    CHECK_FALSE(fs::exists(project.dir / "out"));
    CHECK_FALSE(fs::exists(project.dir / "out.staging"));
    CHECK(contents(project.board) == board);
    CHECK(contents(project.dir / "child.kicad_sch") == child);
}

TEST_CASE("Schematic swap discards partial writes and failed checks", "[swap501]") {
    Project project(false);
    const auto before = contents(project.board);
    const auto child = contents(project.dir / "child.kicad_sch");
    auto checks = checked(project.expected);
    bool partial = false;
    bool io_error = false;
    SECTION("truncated sheet after board write") { partial = true; }
    SECTION("I/O error during verification") { io_error = true; }
    SECTION("ERC") { checks.erc_clean = false; }
    SECTION("DRC") { checks.drc_clean = false; }
    SECTION("schematic parity") { checks.schematic_parity_clean = false; }
    SECTION("independent copper check") { checks.copper_netlist_clean = false; }
    SECTION("stale exported netlist") { checks = checked(original); }
    bool called = false;
    REQUIRE_THROWS(apply_swap_to_schematic(project.board, project.dir / "out", project.contract,
        project.approval, [&](const auto& board) {
            called = true;
            if (partial) fs::resize_file(board.parent_path() / "child.kicad_sch", 10);
            if (io_error) throw std::ios_base::failure("write failed");
            return checks;
        }));
    CHECK(called);
    CHECK(contents(project.board) == before);
    CHECK(contents(project.dir / "child.kicad_sch") == child);
    CHECK_FALSE(fs::exists(project.dir / "out"));
    CHECK_FALSE(fs::exists(project.dir / "out.staging"));
}
}  // namespace
