// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/kicad_pcb.hpp"
#include "kr/multi_layout_project.hpp"

#include <algorithm>
#include <fstream>
#include <random>

namespace {
namespace fs = std::filesystem;
using namespace kr;

std::string read_bytes(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

void write_bytes(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary);
    out << text;
    out.close();
    REQUIRE(out.good());
}

struct Circuit {
    fs::path dir = fs::temp_directory_path() / ("item482-" + std::to_string(std::random_device{}()));
    fs::path sheet = dir / "circuit.kicad_sch", thin = dir / "small.kicad_pcb", thick = dir / "dense.kicad_pcb";
    std::vector<fs::path> stages;
    std::string differences = "[]";
    std::function<void()> during_check;

    Circuit() {
        REQUIRE(fs::create_directory(dir));
        SchematicProjectSpec spec;
        spec.project_name = "circuit";
        spec.root_sheet.file_name = "circuit.kicad_sch";
        auto& part = spec.root_sheet.symbols.emplace_back();
        part.lib_id = "Device:R";
        part.reference = "R1";
        part.value = "10k";
        part.footprint = "Resistor_SMD:R_0805_2012Metric";
        part.x_mm = part.y_mm = 50.8;
        spec.root_sheet.labels.push_back({"OLD", 50.8, 46.99, 0, 1.27, "left bottom", {}});
        spec.root_sheet.labels.push_back({"RETURN", 50.8, 54.61, 0, 1.27, "left bottom", {}});
        write_schematic_project_files(dir.string(), generate_schematic_project(spec));
        // A basename lookup would select the wrong inputs.
        write_bytes(dir / "small.kicad_sch", "wrong sheet");
        write_bytes(dir / "circuit.kicad_pcb", "wrong board");
    }
    ~Circuit() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void rename_net() const {
        auto bytes = read_bytes(sheet);
        bytes.replace(bytes.find("\"OLD\""), 5, "\"NEW\"");
        write_bytes(sheet, bytes);
    }
    SyncChecks tools(std::string rules = {}) {
        SyncChecks checks;
        checks.netlist_check = "netlist_check.py";
        checks.run = [this, rules, original = read_bytes(sheet)](const auto& program, const auto& args,
                                                                const fs::path& stage) {
            REQUIRE(stage != dir);
            stages.push_back(stage);
            CHECK(read_bytes(stage / "circuit.kicad_sch") == original);
            CHECK(read_bytes(stage / "circuit.kicad_pcb").starts_with("(kicad_pcb"));
            if (!rules.empty()) {
                CHECK(read_bytes(stage / "circuit.kicad_dru") == rules);
                CHECK(read_bytes(stage / "circuit.kicad_pro") == R"({"name":")" + rules + R"("})");
            }
            if (program == "python3") {
                CHECK(args.at(1) == "circuit.kicad_pcb");
                write_bytes(stage / args.back(), R"({"tool":"klayout","boards":[{"board":"circuit",
                    "opens":[],"shorts":[],"no_copper":[],"kicad":{"differences":[]}}]})");
                return;
            }
            REQUIRE(program == "kicad-cli");
            const auto report = stage / args.at(args.size() - 2);
            if (args.front() == "sch") {
                CHECK(args.back() == "circuit.kicad_sch");
                write_bytes(report, R"({"source":"circuit.kicad_sch","kicad_version":"10.0.9","sheets":[{"violations":[]}]})");
            } else {
                CHECK(args.back() == "circuit.kicad_pcb");
                CHECK(std::find(args.begin(), args.end(), "--schematic-parity") != args.end());
                write_bytes(report, R"({"source":"circuit.kicad_pcb","kicad_version":"10.0.9",
                    "violations":[],"unconnected_items":[],"schematic_parity":)" + differences + "}");
                if (during_check) during_check();
            }
        };
        return checks;
    }
};

void add_trace(MultiLayoutProject& project, LayoutId id, const std::string& width) {
    auto files = project.layout(id).current();
    files.board.insert(files.board.rfind(')'), "(segment (start 10 10) (end 11 10) (width " + width +
                       ") (layer \"F.Cu\") (net \"/OLD\"))\n");
    project.edit(id, files);
    project.save(id);
}
}  // namespace

TEST_CASE("One net rename invalidates both layouts and sync changes only the selected board", "[item482]") {
    Circuit c;
    MultiLayoutProject project(c.sheet);
    const auto a = project.create_empty("Prototype", c.thin, 2, R"({"name":"A"})", "A");
    const auto b = project.create_empty("Production", c.thick, 6, R"({"name":"B"})", "B");
    const auto& two = project.layout(a);
    const auto& six = project.layout(b);
    CHECK(two.root_sheet == six.root_sheet);
    CHECK(two.root_sheet == fs::canonical(c.sheet));
    CHECK(two.outputs != six.outputs);
    CHECK(read_kicad_pcb(two.current().board).layers.size() == 2);
    CHECK(read_kicad_pcb(six.current().board).layers.size() == 6);
    CHECK(read_kicad_pcb(two.current().board).footprints.empty());
    CHECK(project.active() == a);
    project.select(b);
    const auto original = read_bytes(c.sheet);
    const auto small = read_bytes(c.thin);
    project.rename(b, "Six layers");
    CHECK(six.name == "Six layers");
    CHECK(project.active() == b);
    CHECK(read_bytes(c.sheet) == original);
    CHECK(read_bytes(c.thin) == small);
    write_bytes(two.outputs / "report", "first");
    write_bytes(six.outputs / "report", "second");

    project.synchronize(a, c.tools("A"));
    project.synchronize(b, c.tools("B"));
    add_trace(project, a, "0.20");
    add_trace(project, b, "0.35");
    project.synchronize(a, c.tools("A"));
    project.synchronize(b, c.tools("B"));
    project.check_parity(a, c.tools("A"));
    c.differences = R"([{"type":"different_footprint"}])";
    project.check_parity(b, c.tools("B"));
    REQUIRE(two.last_check.has_value());
    REQUIRE(six.last_check.has_value());
    REQUIRE(two.last_check->passed);
    REQUIRE_FALSE(six.last_check->passed);
    const auto report = six.last_check->report;
    CHECK_FALSE(two.needs_sync);
    CHECK_FALSE(six.needs_sync);
    CHECK_FALSE(two.needs_check);
    CHECK_FALSE(six.needs_check);
    const auto before_a = two.current(), before_b = six.current();
    c.rename_net();
    const auto changed = read_bytes(c.sheet);
    REQUIRE(project.refresh());
    CHECK_FALSE(project.refresh());
    for (const auto* row : {&two, &six}) {
        CHECK(row->needs_sync);
        CHECK(row->needs_check);
        CHECK(row->can_undo());
    }
    CHECK(two.current() == before_a);
    CHECK(six.current() == before_b);
    CHECK(two.last_check->passed);
    CHECK(six.last_check->report == report);
    CHECK_THROWS(project.synchronize(a, c.tools("A")));
    CHECK(two.current() == before_a);
    c.differences = "[]";
    auto sync = project.synchronize(a, c.tools("A"));
    REQUIRE(sync.renamed_nets.size() == 1);
    CHECK(sync.renamed_nets.front().new_name == "/NEW");
    CHECK(two.current().board.find("(width 0.20)") != std::string::npos);
    CHECK(two.current().board.find("/OLD") == std::string::npos);
    CHECK(two.dirty());
    CHECK_FALSE(two.needs_sync);
    CHECK(two.needs_check);
    CHECK(six.needs_sync);
    CHECK(six.current() == before_b);
    CHECK(six.last_check->report == report);
    CHECK(read_bytes(c.thin) == before_a.board);
    project.check_parity(a, c.tools("A"));
    CHECK_FALSE(two.needs_check);
    project.undo(a);
    CHECK(two.current() == before_a);
    CHECK(two.needs_sync);
    CHECK_FALSE(two.dirty());
    project.synchronize(b, c.tools("B"));
    CHECK(six.current().board.find("(width 0.35)") != std::string::npos);
    CHECK(six.current().board.find("/OLD") == std::string::npos);
    CHECK(read_bytes(c.thick) == before_b.board);
    project.save(b);
    CHECK(read_bytes(c.thick) == six.current().board);
    CHECK(read_bytes(c.thin) == before_a.board);
    CHECK(read_bytes(c.dir / "small.kicad_dru") == "A");
    CHECK(read_bytes(c.dir / "dense.kicad_dru") == "B");
    CHECK(read_bytes(c.dir / "small.kicad_sch") == "wrong sheet");
    CHECK(read_bytes(c.dir / "circuit.kicad_pcb") == "wrong board");
    CHECK(read_bytes(two.outputs / "report") == "first");
    CHECK(read_bytes(six.outputs / "report") == "second");
    CHECK(read_bytes(c.sheet) == changed);
    REQUIRE_FALSE(c.stages.empty());
    for (const auto& path : c.stages) CHECK_FALSE(fs::exists(path));
}

TEST_CASE("Copies start with their own history and removal preserves every file", "[item482]") {
    Circuit c;
    MultiLayoutProject project(c.sheet);
    const auto id = project.create_empty("A", c.thin, 2, "{}", "(version 1)");
    const auto root = read_bytes(c.sheet);
    const auto first = project.layout(id).current();
    auto edit = first;
    edit.rules = "(version 1)\n";
    project.edit(id, edit);
    const auto copy = project.copy(id, "B", c.thick);
    CHECK(project.layout(copy).current() == edit);
    CHECK_FALSE(project.layout(copy).can_undo());
    CHECK_THROWS(project.undo(copy));
    project.undo(id);
    CHECK(project.layout(id).current() == first);
    CHECK(project.layout(copy).current() == edit);
    CHECK(read_bytes(c.dir / "dense.kicad_dru") == *edit.rules);
    project.select(copy);
    project.remove(copy);
    CHECK(project.active() == id);
    CHECK(project.layouts().size() == 1);
    CHECK(read_bytes(c.thin) == first.board);
    CHECK(read_bytes(c.thick) == edit.board);
    CHECK(read_bytes(c.sheet) == root);
    const auto rebound = project.bind("Again", c.thick);
    CHECK(project.layout(rebound).current() == edit);
    project.remove(rebound);
    project.remove(id);
    CHECK_FALSE(project.active());
    CHECK(project.layouts().empty());
}

TEST_CASE("Layout operations fail closed on collisions and stale files", "[item482]") {
    Circuit c;
    MultiLayoutProject project(c.sheet);
    CHECK_THROWS(project.create_empty("", c.thin));
    CHECK_THROWS(project.create_empty("A", c.thin, 3));
    CHECK_THROWS(project.create_empty("A", c.sheet));
    const auto a = project.create_empty("A", c.thin);
    const auto board = read_bytes(c.thin);
    CHECK_THROWS(project.bind("Another", c.thin));
    CHECK_THROWS(project.copy(a, "B", c.thin));
    CHECK_THROWS(project.copy(a, "B", project.layout(a).outputs / "other.kicad_pcb"));
    CHECK_THROWS(project.create_empty("A", c.thick));
    CHECK_THROWS(project.create_empty("B", c.dir / "circuit.kicad_pcb"));
    CHECK(read_bytes(c.dir / "circuit.kicad_pcb") == "wrong board");
    write_bytes(c.dir / "dense.kicad_dru", "existing rules");
    CHECK_THROWS(project.copy(a, "B", c.thick));
    CHECK_FALSE(fs::exists(c.thick));
    CHECK(read_bytes(c.dir / "dense.kicad_dru") == "existing rules");
    CHECK_THROWS(project.select(999));
    CHECK(project.active() == a);
    CHECK_THROWS(project.remove(999));
    write_bytes(c.thin, board + "\n");
    CHECK_THROWS(project.save(a));
    CHECK(read_bytes(c.thin) == board + "\n");
}

TEST_CASE("Reject stale and invalid parity reports without losing the previous result", "[item482]") {
    Circuit c;
    MultiLayoutProject project(c.sheet);
    const auto id = project.create_empty("A", c.thin);
    project.check_parity(id, c.tools());
    const auto& layout = project.layout(id);
    const auto report = layout.last_check.value().report;
    c.differences = "null";
    CHECK_THROWS(project.check_parity(id, c.tools()));
    c.differences = "[]";
    CHECK(layout.needs_check);
    c.during_check = [&] {
        write_bytes(c.stages.back() / "circuit.kicad_pcb", layout.current().board + "\n");
    };
    CHECK_THROWS(project.check_parity(id, c.tools()));
    CHECK(read_bytes(c.thin) == layout.current().board);
    c.during_check = [&] { c.rename_net(); };
    CHECK_THROWS(project.check_parity(id, c.tools()));
    CHECK(layout.needs_check);
    CHECK(layout.last_check->report == report);
    CHECK_FALSE(layout.can_undo());
    write_bytes(c.sheet, "bad schematic");
    CHECK_THROWS(project.refresh());
    CHECK(layout.needs_sync);
}

TEST_CASE("A sheet change during verification cancels the pending board update", "[item482]") {
    Circuit c;
    MultiLayoutProject project(c.sheet);
    const auto a = project.create_empty("A", c.thin);
    const auto b = project.create_empty("B", c.thick, 6);
    project.synchronize(b, c.tools());
    project.check_parity(b, c.tools());
    const auto before = project.layout(a).current();
    c.during_check = [&] { c.rename_net(); };
    CHECK_THROWS(project.synchronize(a, c.tools()));
    CHECK(project.layout(a).current() == before);
    CHECK_FALSE(project.layout(a).can_undo());
    CHECK(project.layout(b).needs_sync);
    CHECK(project.layout(b).needs_check);
    CHECK(project.layout(b).last_check.value().passed);
}
