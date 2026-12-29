// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_lint.hpp"

#include "kr/cli.hpp"
#include "kr/schematic_writer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {
namespace fs = std::filesystem;
using namespace kr;

const std::string plan = R"json({
  "project":"pair",
  "blocks":[
    {"name":"input","origin":[40,40],
     "symbols":[{"ref":"R1","lib_id":"Device:R","at":[0,0]}],
     "wires":[{"from":[-10,3],"to":[0,3]},{"from":[0,-3],"to":[20,-3]},{"from":[0,3],"to":[20,3]}],
     "labels":[{"text":"TOP","at":[0,-3]},{"text":"BOT","at":[-10,3]}]},
    {"name":"load","origin":[60,40],
     "symbols":[{"ref":"R2","lib_id":"Device:R","at":[0,0]}]}
  ],
  "expected_nets":{"TOP":["R1.1","R2.1"],"BOT":["R1.2","R2.2"]}
})json";

std::string change(std::string before, const std::string& from, const std::string& to) {
    const auto pos = before.find(from);
    REQUIRE(pos != std::string::npos);
    return before.replace(pos, from.size(), to);
}

bool has(const SchematicLintReport& r, const std::string& code) {
    return std::any_of(r.findings.begin(), r.findings.end(), [&](const auto& f) { return f.code == code; });
}

int process_id() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

struct Files {
    static fs::path unique_dir() {
        static std::atomic<std::uint64_t> seq{0};
        return fs::temp_directory_path() /
               ("kr-lint-" + std::to_string(process_id()) + "-" + std::to_string(++seq) + "-" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    }
    fs::path dir = unique_dir();
    fs::path output = dir / "pair.kicad_sch";
    Files() { REQUIRE(fs::create_directory(dir)); }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string read() const {
        std::ifstream in(output, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), {}};
    }
};

std::string sheet(const std::string& items, const std::string& paper = "A4") {
    return "(kicad_sch (version 20260306)(paper " + paper + ")(uuid root)" + items + ")";
}

std::string symbol(const std::string& lib, double angle = 0, const std::string& mirror = "") {
    SchematicProjectSpec spec;
    auto& s = spec.root_sheet.symbols.emplace_back();
    s.lib_id = lib;
    s.reference = lib.starts_with("power:") ? "#PWR01" : "R1";
    s.x_mm = s.y_mm = 50.8;
    s.angle_deg = angle;
    s.mirror = mirror;
    return generate_schematic_project(spec).at(0).content;
}

TEST_CASE("Schematic lint checks transformed contacts and wire endpoints", "[schematic_lint]") {
    auto raw = symbol("Device:R");
    CHECK(lint_schematic(raw).passed());
    auto pin = lint_schematic(change(raw, "0 3.81 270", "0 3.8 270"));
    REQUIRE(pin.findings.size() == 1);
    CHECK(pin.findings[0].code == "off_grid_pin");
    CHECK(pin.findings[0].y_mm == 47);
    CHECK(pin.findings[0].related == "1");
    CHECK(raw.find(pin.findings[0].object) != std::string::npos);
    const auto wire = sheet("(wire (pts (xy 25.401 25.4)(xy 50.8 25.4))(uuid w))");
    auto report = lint_schematic(wire);
    REQUIRE(report.findings.size() == 3);
    CHECK(report.findings[0].code == "off_grid_wire");
    CHECK(report.findings[0].x_mm == 25.401);
    CHECK(report.findings[0].object == "w");
    CHECK(report.findings[1].code == "free_end");
    CHECK(report.json() == lint_schematic(wire).json());
    CHECK(has(lint_schematic(sheet("(wire (pts (xy 25.4 25.4)(xy 25.4 25.4))(uuid z))")), "zero_length_wire"));
    CHECK_THROWS(lint_schematic("(kicad_pcb)"));
    CHECK_THROWS(lint_schematic(sheet("", "Unknown")));
    CHECK(has(lint_schematic(sheet("(symbol (lib_id X)(at 50.8 50.8)(uuid bad))")), "unavailable"));
}

TEST_CASE("Schematic lint checks the wire segment and the text bounds", "[schematic_lint]") {
    const std::string wire = "(wire (pts (xy 25.4 25.4)(xy 76.2 76.2))(uuid wire1))";
    const auto r = lint_schematic(change(symbol("Device:R"), "(lib_symbols", wire + "(lib_symbols"));
    CHECK(has(r, "wire_crosses_symbol"));
    const std::string box = "(text_box \"box\" (at 48 48 0)(size 8 8)(uuid note))";
    const auto t = lint_schematic(sheet(wire + box));
    REQUIRE(has(t, "wire_crosses_text"));
    CHECK(t.json().find("wire1") != std::string::npos);
    CHECK(t.json().find("note") != std::string::npos);
    CHECK_FALSE(has(lint_schematic(sheet(wire + change(box, "48 48", "48 60"))), "wire_crosses_text"));
    CHECK(has(lint_schematic(sheet(wire + "(text \"Note\" (at 50.8 50.8 0)(effects(font(size 1.27 1.27)))(uuid n))")), "wire_crosses_text"));
    CHECK(has(lint_schematic(sheet(box, "User 55 100")), "frame_overflow"));
    CHECK(has(lint_schematic(sheet(change(box, "48 48", "198 220"), "A4 portrait")), "frame_overflow"));
    CHECK(has(lint_schematic(sheet("(rectangle (start 160 180)(end 181 181)(uuid box))")), "title_block_overlap"));
}

TEST_CASE("Schematic lint checks power direction and flags on connected nets", "[schematic_lint]") {
    for (auto lib : {"power:GND", "power:VCC"}) {
        const auto normal = lint_schematic(symbol(lib));
        CHECK(has(normal, "missing_pwr_flag"));
        CHECK_FALSE(has(normal, "inverted_power"));
        CHECK(has(lint_schematic(symbol(lib, 180)), "inverted_power"));
        CHECK(has(lint_schematic(symbol(lib, 0, "x")), "inverted_power"));
        CHECK_FALSE(has(lint_schematic(symbol(lib, 0, "y")), "inverted_power"));
    }
    CHECK(has(lint_schematic(symbol("power:PWR_FLAG")), "redundant_pwr_flag"));
    const std::string power = R"({
        "blocks":[{"name":"supply","origin":[40,40],
          "symbols":[{"ref":"#PWR01","lib_id":"power:GND","at":[0,0]},
                     {"ref":"#FLG01","lib_id":"power:PWR_FLAG","at":[20,0]}],
          "wires":[{"from":[0,0],"to":[20,0]}]}],"expected_nets":{}})";
    const auto good = preflight_schematic_plan(power);
    INFO(good.json());
    CHECK(good.passed());
    auto redundant = change(power, R"("symbols":[)", R"("symbols":[{"ref":"#FLG02","lib_id":"power:PWR_FLAG","at":[10,0]},)");
    CHECK(has(preflight_schematic_plan(redundant), "redundant_pwr_flag"));
    const auto split = change(power, "[20,0]}]", "[30,0]}]");
    const auto result = preflight_schematic_plan(split);
    CHECK(has(result, "missing_pwr_flag"));
    CHECK(has(result, "redundant_pwr_flag"));
}

TEST_CASE("Schematic lint only joins crossing nets at contacts", "[schematic_lint]") {
    const std::string raw = R"((lib_symbols (symbol "U" (symbol "U_1_1"
        (pin output line (at 0 0 0)(length 0)(hide yes)(name "Q")(number "1")))))
        (symbol (lib_id "U")(at 25.4 50.8)(uuid one)(property "Reference" "U1" (at 25.4 45 0)))
        (symbol (lib_id "U")(at 50.8 25.4)(uuid two)(property "Reference" "U2" (at 50.8 20 0)))
        (wire (pts(xy 25.4 50.8)(xy 76.2 50.8))(uuid first))
        (wire (pts(xy 50.8 25.4)(xy 50.8 76.2))(uuid second))
        (label "A"(at 76.2 50.8 0)(uuid a))(label "B"(at 50.8 76.2 0)(uuid b)))";
    const auto separate = lint_schematic(sheet(raw));
    CHECK_FALSE(has(separate, "pin_conflict"));
    CHECK_FALSE(has(separate, "free_end"));
    CHECK(has(lint_schematic(sheet(raw + "(junction (at 50.8 50.8)(uuid j))")), "pin_conflict"));
    CHECK(has(lint_schematic(sheet(change(raw, "\"B\"", "\"A\""))), "pin_conflict"));
}

TEST_CASE("Schematic lint rejects defects before it opens the target", "[schematic_lint]") {
    Files f;
    auto refuse = [&](const std::string& bad, const std::string& code) {
        auto nested = f.dir / "missing" / "sheet.kicad_sch";
        const auto result = preflight_schematic_plan(bad, nested);
        INFO(result.json());
        CHECK(has(result, code));
        CHECK_FALSE(fs::exists(nested.parent_path()));
        std::ofstream(f.output) << "keep";
        CHECK_FALSE(preflight_schematic_plan(bad, f.output).passed());
        CHECK(f.read() == "keep");
    };
    const auto custom = change(plan, R"("project":)", R"("lib_symbols":[{"lib_id":"Device:R",
        "pins":[{"number":"1","electrical_type":"output","at_x_mm":0,"at_y_mm":3.81,"length_mm":0}]}],"project":)");
    refuse(change(custom, "3.81", "3.80"), "off_grid_pin");
    refuse(custom, "pin_conflict");
    refuse(change(plan, "R2.1", "R2.9"), "net_mismatch");
    refuse(change(plan, "[60,40]", "[40,40]"), "symbol_overlap");
    refuse(change(plan, "[60,40]", "[2,40]"), "frame_overflow");
    refuse(change(plan, "[60,40]", "[200,147]"), "title_block_overlap");
    refuse(change(plan, "[20,-3]", "[19,-3]"), "free_end");
    refuse(change(plan, R"("BOT","at":[-10,3])", R"("BOT","at":[0,3])"), "text_collision");
    refuse(change(plan, R"("wires":[)", R"("wires":[{"from":[-10,0],"to":[10,0]},)"), "wire_crosses_symbol");
    refuse(change(plan, R"("wires":[)", R"("wires":[{"from":[1,1],"to":[10,1]},)"), "wire_crosses_text");
    const std::string ground = R"({"blocks":[{"name":"g","origin":[40,40],
        "symbols":[{"ref":"#PWR01","lib_id":"power:GND","angle":180,"mirror":"y","at":[0,0]}]}],"expected_nets":{}})";
    refuse(ground, "inverted_power");
    refuse(ground, "missing_pwr_flag");
    refuse(change(ground, "power:GND", "power:PWR_FLAG"), "redundant_pwr_flag");
    const auto joined = change(plan, R"("name":"input")", R"("name":"input","junctions":[{"at":[0,3]}])");
    CHECK(preflight_schematic_plan(joined).passed());
    CHECK_THROWS(preflight_schematic_plan(change(plan, "[20,-3]", "[20.2,-3]"), f.output));
    CHECK_THROWS(preflight_schematic_plan(change(plan, "[60,40]", "[60.1,40]"), f.output));
    CHECK_THROWS(preflight_schematic_plan(change(plan, "R2.1", "R1.1"), f.output));
    CHECK_THROWS(preflight_schematic_plan(change(plan, "R2", "R1"), f.output));
    CHECK_THROWS(preflight_schematic_plan(change(plan, "load", "input"), f.output));
    CHECK_THROWS(preflight_schematic_plan(change(ground, "180", "45"), f.output));
    CHECK_THROWS(preflight_schematic_plan(change(ground, "\"y\"", "\"z\""), f.output));
    CHECK_THROWS(preflight_schematic_plan(plan, f.dir / "wrong.json"));
    CHECK_THROWS(preflight_schematic_plan("{", f.output));
    CHECK(f.read() == "keep");
}

TEST_CASE("Schematic lint CLI resolves two blocks and reports unknown keys", "[schematic_lint]") {
    Files f;
    const auto input = (f.dir / "pair.json").string();
    const auto target = f.output.string();
    std::ostringstream out, err;
    const std::string check = "--preflight-schematic-plan", lint = "--lint-schematic";
    std::ofstream(input) << plan;
    REQUIRE(run_cli({check, input}, out, err) == kExitOk);
    CHECK_FALSE(fs::exists(target));
    REQUIRE(run_cli({check, input, "--sch-out", target}, out, err) == kExitOk);
    const auto bytes = f.read();
    CHECK(bytes.find("ki_keywords") != std::string::npos);
    CHECK(bytes.find("(at 76.2 50.8") != std::string::npos);
    REQUIRE(run_cli({lint, target}, out, err) == kExitOk);
    CHECK(out.str().find(R"({"pass":true,"findings":[]})") != std::string::npos);
    CHECK(preflight_schematic_plan(plan, target).passed());
    CHECK(f.read() == bytes);
    const auto nets = extract_schematic_netlist_memory("pair.kicad_sch", {{"pair.kicad_sch", bytes}});
    REQUIRE(nets.nets.size() == 2);
    for (const auto& net : nets.nets) {
        REQUIRE(net.nodes.size() == 2);
        CHECK(net.nodes[0].first == "R1");
        CHECK(net.nodes[1].first == "R2");
        CHECK(net.nodes[0].second == (net.name.ends_with("TOP") ? "1" : "2"));
        CHECK(net.nodes[0].second == net.nodes[1].second);
    }
    std::ofstream(input) << change(plan, "TOP", "WRONG");
    CHECK(run_cli({check, input, "--sch-out", target}, out, err) == kExitDrcFailed);
    for (auto key : {"blocks", "origin", "lib_id", "to\"", "text"}) {
        std::ofstream(input) << change(plan, key, "bad_key" + std::string(key));
        err.str("");
        CHECK(run_cli({check, input, "--sch-out", target}, out, err) == kExitError);
        CHECK(err.str().find("bad_key") != std::string::npos);
    }
    CHECK(run_cli({check, input, "--sch-out", input}, out, err) == kExitUsage);
    CHECK(run_cli({lint}, out, err) == kExitUsage);
    CHECK(run_cli({lint, target, "--sch-out", target}, out, err) == kExitUsage);
    CHECK(run_cli({"--help", check, input}, out, err) == kExitUsage);
    CHECK(f.read() == bytes);
}
}  // namespace
