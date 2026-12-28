// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include "kr/sync_sch_pcb_workflow.hpp"

#include <algorithm>
#include <fstream>
#include <random>
#include <stdexcept>

namespace {
using namespace kr;
namespace fs = std::filesystem;
using enum SyncCommand;

const std::string untouched = R"((segment (start 10 10)  (end 11 10) (width 0.20) (layer "F.Cu") (net "/KEEP")))";
const std::string trace = R"((segment (start 10 11) (end 11 11) (width 0.25) (layer "F.Cu") (net "/OLD")))";
const std::string empty_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (setup)
))";

std::string get(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    REQUIRE(input.good());
    return {std::istreambuf_iterator<char>(input), {}};
}

void put(const fs::path& file, const std::string& text) {
    std::ofstream output(file, std::ios::binary);
    output << text;
    output.close();
    REQUIRE(output.good());
}

void change(const fs::path& file, const std::string& old_text, const std::string& new_text) {
    auto text = get(file);
    REQUIRE(text.find(old_text) != std::string::npos);
    for (auto pos = text.find(old_text); pos != std::string::npos; pos = text.find(old_text, pos + new_text.size())) {
        text.replace(pos, old_text.size(), new_text);
    }
    put(file, text);
}

void resistor(SchematicSheetSpec& sheet, const std::string& ref, double x) {
    auto& part = sheet.symbols.emplace_back();
    part.lib_id = "Device:R";
    part.reference = ref;
    part.value = "10k";
    part.footprint = "Resistor_SMD:R_0805_2012Metric";
    part.x_mm = x;
    part.y_mm = 50.8;
    sheet.labels.push_back({"OLD", x, 46.99, 0, 1.27, "left bottom", {}});
    sheet.labels.push_back({"KEEP", x, 54.61, 0, 1.27, "left bottom", {}});
}

struct Project {
    fs::path dir = fs::temp_directory_path() / ("item422-" + std::to_string(std::random_device{}()));
    fs::path sch, pcb, child;
    SchematicProjectSpec project;
    std::vector<std::string> calls;
    std::string erc = R"({"source":"demo.kicad_sch","kicad_version":"10.0.9","sheets":[{"violations":[]}]})";
    std::string drc = R"({"source":"demo.kicad_pcb","kicad_version":"10.0.9","violations":[],"unconnected_items":[],"schematic_parity":[]})";
    std::string nets = R"({"tool":"klayout","boards":[{"board":"demo","opens":[],"shorts":[],"no_copper":[],"kicad":{"differences":[]}}]})";

    explicit Project(bool hierarchy = false) {
        REQUIRE(fs::create_directory(dir));
        dir = fs::canonical(dir);
        sch = dir / "demo.kicad_sch";
        pcb = dir / "demo.kicad_pcb";
        child = dir / "load.kicad_sch";
        project.project_name = "demo";
        project.root_sheet.file_name = sch.filename().string();
        resistor(project.root_sheet, "R1", 50.8);
        if (hierarchy) {
            auto& sheet = project.root_sheet.sub_sheets.emplace_back();
            sheet.sheetfile = child.filename().string();
            sheet.sheetname = "Load";
            sheet.x_mm = 80;
            sheet.y_mm = 40;
            auto& sub = project.child_sheets.emplace_back();
            sub.file_name = sheet.sheetfile;
            resistor(sub, "R2", 60.96);
        }
        generate();
        const auto initial = extract_schematic_netlist_file(sch.string());
        auto text = sync_schematic_to_pcb(initial, read_kicad_pcb(empty_board)).updated_pcb_text;
        text.insert(text.rfind(')'), untouched + "\n" + trace + "\n");
        put(pcb, text);
    }

    void generate() const { write_schematic_project_files(dir.string(), generate_schematic_project(project)); }
    ~Project() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    SyncChecks checks() {
        SyncChecks tools;
        tools.netlist_check = "netlist_check.py";
        tools.run = [this](const auto& program, const auto& args, const fs::path& copy) {
            REQUIRE(copy != dir);
            REQUIRE(fs::exists(copy / sch.filename()));
            REQUIRE(get(copy / pcb.filename()).find(untouched) != std::string::npos);
            if (program == "python3") {
                CHECK(args.at(1) == pcb.filename().string());
                calls.emplace_back("netlist");
                put(copy / args.back(), nets);
            } else {
                REQUIRE(program == "kicad-cli");
                calls.push_back(args.at(1));
                if (args.front() == "pcb") {
                    CHECK(std::find(args.begin(), args.end(), "--schematic-parity") != args.end());
                }
                put(copy / args.at(args.size() - 2), args.front() == "sch" ? erc : drc);
            }
        };
        return tools;
    }
};
}  // namespace

TEST_CASE("Desktop sync previews both directions and undoes exact bytes", "[item422]") {
    for (auto command : {SchematicToPcb, PcbToSchematic}) {
        Project p;
        const bool forward = command == SchematicToPcb;
        change(forward ? p.sch : p.pcb, "OLD", "NEW");
        const auto sch = get(p.sch), pcb = get(p.pcb);
        SyncSchPcbWorkflow sync(command, p.sch);
        CHECK(get(p.sch) == sch);
        CHECK(get(p.pcb) == pcb);
        CHECK_FALSE(sync.can_undo());
        CHECK_THROWS(sync.undo());
        const auto& report = sync.preview();
        REQUIRE(report.renamed_nets.size() == 1);
        CHECK(report.renamed_nets.front().old_name == "/OLD");
        CHECK(report.renamed_nets.front().new_name == "/NEW");
        REQUIRE(report.modified_footprints.size() == 1);
        REQUIRE(report.modified_footprints.front().pad_changes.size() == 1);
        const auto& pad = report.modified_footprints.front().pad_changes.front();
        CHECK(pad.old_net == "/OLD");
        CHECK(pad.new_net == "/NEW");
        const auto& links = sync.links();
        const auto it = std::find_if(links.begin(), links.end(), [&](const auto& l) { return l.pin == pad.pad; });
        REQUIRE(it != links.end());
        CHECK(it->sheet_file == "demo.kicad_sch");
        CHECK(it->symbol_path == "/" + it->symbol_uuid);
        CHECK(it->symbol_reference == "R1");
        CHECK(it->pcb_reference == "R1");
        CHECK(it->pad == pad.pad);
        CHECK(it->schematic_net == (forward ? "/NEW" : "/OLD"));
        CHECK(it->pcb_net == (forward ? "/OLD" : "/NEW"));
        sync.apply(p.checks());
        CHECK(p.calls == std::vector<std::string>{"erc", "drc", "netlist"});
        CHECK(sync.can_undo());
        CHECK_THROWS(sync.apply(p.checks()));
        CHECK(get(p.pcb).find(untouched) != std::string::npos);
        CHECK(get(p.pcb).find("/OLD") == std::string::npos);
        CHECK(get(p.sch).find("\"NEW\"") != std::string::npos);
        CHECK(get(forward ? p.sch : p.pcb) == (forward ? sch : pcb));
        sync.undo();
        CHECK(get(p.sch) == sch);
        CHECK(get(p.pcb) == pcb);
        CHECK_FALSE(sync.can_undo());
    }
}

TEST_CASE("Desktop sync adds a part with pad links and preserves copper", "[item422]") {
    Project p;
    const auto before = get(p.pcb);
    resistor(p.project.root_sheet, "R2", 63.5);
    p.generate();
    SyncSchPcbWorkflow sync(SchematicToPcb, p.sch);
    REQUIRE(sync.preview().added_footprints.size() == 1);
    CHECK(sync.preview().added_footprints.front().reference == "R2");
    CHECK(std::count_if(sync.links().begin(), sync.links().end(), [](const auto& link) {
        return link.pcb_reference == "R2" && !link.pad.empty() && link.pcb_net == link.schematic_net;
    }) == 2);
    sync.apply(p.checks());
    const auto result = read_kicad_pcb(get(p.pcb));
    REQUIRE(result.find_footprint("R2"));
    CHECK(result.find_footprint("R2")->pads.size() == 2);
    CHECK(result.raw_text.find(trace) != std::string::npos);
    sync.undo();
    CHECK(get(p.pcb) == before);
}

TEST_CASE("Desktop sync rejects ambiguous and incomplete mappings", "[item422]") {
    Project p;
    SECTION("duplicate footprint") {
        auto text = get(p.pcb);
        const auto board = read_kicad_pcb(text);
        const auto& fp = board.footprints.at(0);
        text.insert(text.rfind(')'), text.substr(fp.byte_start, fp.byte_end - fp.byte_start));
        put(p.pcb, text);
    }
    SECTION("duplicate pad") { change(p.pcb, "(pad \"2\"", "(pad \"1\""); }
    SECTION("missing pin") { change(p.pcb, "(pad \"2\"", "(pad \"3\""); }
    SECTION("reverse cannot synthesize a symbol") {
        p.project.root_sheet.symbols.clear();
        p.generate();
    }
    const auto sch = get(p.sch), pcb = get(p.pcb);
    CHECK_THROWS(SyncSchPcbWorkflow(PcbToSchematic, p.sch));
    CHECK(get(p.sch) == sch);
    CHECK(get(p.pcb) == pcb);
}

TEST_CASE("Desktop sync refuses stale inputs, including changes made during checks", "[item422]") {
    Project p;
    change(p.sch, "OLD", "NEW");
    SyncSchPcbWorkflow sync(SchematicToPcb, p.sch);
    auto tools = p.checks();
    SECTION("schematic") { put(p.sch, get(p.sch) + " "); }
    SECTION("board") { put(p.pcb, get(p.pcb) + " "); }
    SECTION("new project settings") { put(p.dir / "demo.kicad_pro", "{}"); }
    SECTION("edit during checks") {
        tools.run = [&, run = tools.run](const auto& program, const auto& args, const auto& copy) {
            run(program, args, copy);
            if (program == "python3") put(p.sch, get(p.sch) + " ");
        };
    }
    const auto pcb = get(p.pcb);
    CHECK_THROWS(sync.apply(tools));
    CHECK_FALSE(sync.can_undo());
    CHECK(get(p.pcb) == pcb);
    if (!p.calls.empty()) CHECK(get(p.sch).back() == ' ');
}

TEST_CASE("Desktop sync requires complete clean independent reports", "[item422]") {
    Project p;
    change(p.sch, "OLD", "NEW");
    const auto sch = get(p.sch), pcb = get(p.pcb);
    SyncSchPcbWorkflow sync(SchematicToPcb, p.sch);
    auto tools = p.checks();
    SECTION("ERC error") { p.erc.replace(p.erc.find("[]"), 2, "[{}]"); }
    SECTION("wrong source") { p.erc.replace(p.erc.find("demo"), 4, "diff"); }
    SECTION("parity violation") { p.drc.replace(p.drc.rfind("[]"), 2, "[{}]"); }
    SECTION("DRC error") { p.drc.replace(p.drc.find("[]"), 2, R"([{"severity":"error"}])"); }
    SECTION("open") { p.nets.replace(p.nets.find("[]"), 2, "[{}]"); }
    SECTION("explained difference") { p.nets.replace(p.nets.rfind("[]"), 2, "[{}]"); }
    SECTION("parser error") { p.nets = "broken"; }
    SECTION("no report") { tools.run = [](const auto&, const auto&, const auto&) {}; }
    SECTION("no executable") {
        tools.run = {};
        tools.kicad_cli = "kr-missing-item422-cli";
    }
    SECTION("a checker edits the candidate") {
        tools.run = [&, run = tools.run](const auto& program, const auto& args, const auto& copy) {
            run(program, args, copy);
            if (program == "python3") put(copy / p.pcb.filename(), "");
        };
    }
    CHECK_THROWS(sync.apply(tools));
    CHECK_FALSE(sync.can_undo());
    CHECK(get(p.sch) == sch);
    CHECK(get(p.pcb) == pcb);
}

TEST_CASE("Desktop sync rolls back a partial write and undoes the entire hierarchy", "[item422]") {
    Project p(true);
    change(p.pcb, "10k", "22k");
    const auto sch = get(p.sch), child = get(p.child), pcb = get(p.pcb);
    SyncSchPcbWorkflow sync(PcbToSchematic, p.sch);
    REQUIRE(sync.preview().updated_sheets.size() == 2);
    const auto fail = [&](const fs::path& file) {
        CHECK(file == p.sch);
        CHECK(get(file).find("22k") != std::string::npos);
        CHECK(get(p.child) == child);
        throw std::runtime_error("Partial write");
    };
    CHECK_THROWS_WITH(sync.apply(p.checks(), fail), "Partial write");
    CHECK_FALSE(sync.can_undo());
    CHECK(get(p.sch) == sch);
    CHECK(get(p.child) == child);
    CHECK(get(p.pcb) == pcb);
    sync.apply(p.checks());
    CHECK(get(p.sch) != sch);
    CHECK(get(p.child) != child);
    CHECK(get(p.pcb) == pcb);
    put(p.pcb, pcb + " ");
    CHECK_THROWS(sync.undo());
    CHECK(sync.can_undo());
    put(p.pcb, pcb);
    sync.undo();
    CHECK(get(p.sch) == sch);
    CHECK(get(p.child) == child);
    CHECK(get(p.pcb) == pcb);
}
