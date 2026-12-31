// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/variant_i2c_startup_audit.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using Op = I2cOperation;
using Function = VariantFunction;
using Condition = CircuitCondition;

I2cStartup pair_bus() {
    return {{{"U1", 0x29, 0x30, {0x30}, "A"}, {"U2", 0x29, 0x29, {}, "B"}},
            {{}, {{"A", "B"}}, {{"B"}}}};
}

TEST_CASE("A single sequence starts both targets from every enable state", "[986][i2c-startup]") {
    auto bus = pair_bus();
    const auto solution = solve_i2c_startup(bus, 100);
    REQUIRE(solution.outcome == I2cOutcome::feasible);
    CHECK(solution.stop == I2cStop::verified);
    CHECK(solution == solve_i2c_startup(bus, 100));
    CHECK(solution.sequence == std::vector<I2cStep>{{Op::enable, "A", 1}, {Op::enable, "B", 0},
                                                   {Op::write, "U1", 0x30, 0x29}, {Op::enable, "B", 1}});
    const auto replay = replay_i2c_startup(bus, {}, solution.sequence);
    REQUIRE(replay.addresses.size() == bus.resets.size());
    for (const auto& addresses : replay.addresses)
        CHECK(addresses == I2cAddresses{{"U1", 0x30}, {"U2", 0x29}});
    CHECK(solve_i2c_startup(bus, solution.expansions) == solution);
    for (auto budget : {std::size_t{0}, solution.expansions - 1}) {
        auto result = solve_i2c_startup(bus, budget);
        CHECK(result.expansions == budget);
        CHECK(result.outcome == I2cOutcome::inconclusive);
        CHECK(result.stop == I2cStop::budget_exhausted);
        CHECK(result.sequence.empty());
    }
}

TEST_CASE("A shared enable cannot isolate an address write", "[986][i2c-startup]") {
    auto bus = pair_bus();
    bus.targets[1].enable = "A";
    bus.resets = {{{"A"}}};
    const std::vector<I2cStep> write{{Op::write, "U1", 0x30, 0x29}};
    const auto rejected = replay_i2c_startup(bus, {}, write);
    CHECK(rejected.stop == I2cStop::rejected);
    CHECK(rejected.addresses.empty());
    CHECK(solve_i2c_startup(bus, 1).outcome == I2cOutcome::inconclusive);
    const auto conflict = solve_i2c_startup(bus, 50);
    CHECK(conflict.outcome == I2cOutcome::infeasible);
    CHECK(conflict.stop == I2cStop::no_sequence);
    bus.targets[1].reset = "RST";
    bus.resets.push_back({{}, {"RST"}});
    const auto fixed = solve_i2c_startup(bus, 100);
    REQUIRE(fixed.outcome == I2cOutcome::feasible);
    CHECK(fixed.addresses.size() == 2);
    CHECK(std::count_if(fixed.sequence.begin(), fixed.sequence.end(),
                        [](auto& s) { return s.operation == Op::reset; }) == 2);
}

TEST_CASE("The mux needs a known state and a unique command address", "[986][i2c-startup]") {
    auto bus = pair_bus();
    bus.targets[0].channel = 1;
    bus.targets[1].channel = 2;
    bus.targets[0].enable.clear();
    bus.targets[1].enable.clear();
    bus.mux_address = 0x70;
    bus.resets = {{}};
    CHECK(solve_i2c_startup(bus, 20).stop == I2cStop::unknown_mux);
    CHECK(replay_i2c_startup(bus, {}, {}).stop == I2cStop::unknown_mux);
    bus.resets = {{{}, {}, 1}, {{}, {}, 2}, {{}, {}, 0}};
    const std::vector<I2cStep> write{{Op::write, "U1", 0x30, 0x29}};
    CHECK(replay_i2c_startup(bus, {}, write).stop == I2cStop::rejected);
    const auto result = solve_i2c_startup(bus, 20);
    REQUIRE(result.outcome == I2cOutcome::feasible);
    CHECK(result.sequence == std::vector<I2cStep>{{Op::select, {}, 1, 0x70}, write.front()});
    CHECK(result.addresses.size() == 3);
    bus.mux_address = 0x29;
    CHECK(solve_i2c_startup(bus, 20).outcome == I2cOutcome::infeasible);
    bus.mux_address = 0x70;
    bus.targets[0].final_address = 0x29;
    CHECK(solve_i2c_startup(bus, 20).outcome == I2cOutcome::feasible);
    bus.targets[1].channel = 0;
    bus.resets.resize(1);
    CHECK(solve_i2c_startup(bus, 20).outcome == I2cOutcome::infeasible);
}

TEST_CASE("The write must have one listener in every reset case", "[986][i2c-startup]") {
    auto bus = pair_bus();
    bus.resets = {{{"A"}}, {{"A", "B"}}};
    const std::vector<I2cStep> unsafe{{Op::write, "U1", 0x30, 0x29}, {Op::enable, "B", 1}};
    CHECK(replay_i2c_startup(bus, {}, unsafe).stop == I2cStop::rejected);
    bus.resets.pop_back();
    CHECK(replay_i2c_startup(bus, {}, unsafe).stop == I2cStop::verified);
    bus.targets[0].channel = 1;
    bus.mux_address = 0x29;
    bus.resets.front().mux_channel = 1;
    CHECK(replay_i2c_startup(bus, {}, unsafe).stop == I2cStop::rejected);
    const std::vector<I2cStep> select{{Op::select, {}, 0, 0x29}};
    CHECK(replay_i2c_startup(bus, {}, select).addresses.empty());
}

TEST_CASE("A temporary writable address permits an address exchange", "[986][i2c-startup]") {
    I2cStartup bus{{{"U1", 0x29, 0x30, {0x30, 0x31}}, {"U2", 0x30, 0x29, {0x29}}}, {{}}};
    auto result = solve_i2c_startup(bus, 30);
    REQUIRE(result.outcome == I2cOutcome::feasible);
    CHECK(result.sequence == std::vector<I2cStep>{{Op::write, "U1", 0x31, 0x29},
          {Op::write, "U2", 0x29, 0x30}, {Op::write, "U1", 0x30, 0x31}});
    bus.targets[0].writable.pop_back();
    CHECK(solve_i2c_startup(bus, 30).outcome == I2cOutcome::infeasible);
}

TEST_CASE("A partial brownout clears only volatile writes", "[986][i2c-startup]") {
    auto bus = pair_bus();
    bus.resets = {{{"A", "B"}, {}, {}, {{"U1", 0x30}}}};
    const std::vector<I2cStep> loss{{Op::brownout, "U1", 0}};
    auto result = replay_i2c_startup(bus, {}, loss);
    REQUIRE(result.stop == I2cStop::rejected);
    REQUIRE(result.addresses.size() == 1);
    CHECK(result.addresses.front() == I2cAddresses{{"U1", 0x29}, {"U2", 0x29}});
    bus.resets.push_back({{"A", "B"}, {}, {}, {{"U1", 0x30}}, {"U1"}});
    result = solve_i2c_startup(bus, 100);
    REQUIRE(result.outcome == I2cOutcome::feasible);
    CHECK_FALSE(result.sequence.empty());
    CHECK(result.addresses.at(0) == result.addresses.at(1));
    bus.targets[0].volatile_address = false;
    CHECK(replay_i2c_startup(bus, {}, loss).outcome == I2cOutcome::feasible);
    CHECK(solve_i2c_startup(bus, 1).outcome == I2cOutcome::feasible);
}

TEST_CASE("Only a declared strap can set a fixed reset address", "[986][i2c-startup]") {
    auto bus = pair_bus();
    bus.targets[0].writable.clear();
    const I2cAddresses strap{{"U1", 0x30}};
    CHECK(replay_i2c_startup(bus, strap, {}).stop == I2cStop::invalid_input);
    bus.straps.push_back(strap);
    const auto result = solve_i2c_startup(bus, 100);
    REQUIRE(result.outcome == I2cOutcome::feasible);
    CHECK(result.strap == strap);
    CHECK(result.addresses.size() == 3);
    CHECK(replay_i2c_startup(bus, {}, result.sequence).stop == I2cStop::rejected);
    for (const I2cStep& bad : std::vector<I2cStep>{{Op::enable, "", 1}, {Op::reset, "X", 1},
             {Op::enable, "A", 2}, {Op::write, "U1", 0x30, 0x29}, {Op::select, {}, 1, 0x70}})
        CHECK(replay_i2c_startup(bus, {}, std::span(&bad, 1)).stop == I2cStop::rejected);
}

TEST_CASE("Reject incomplete or ambiguous bus declarations", "[986][i2c-startup]") {
    auto bus = pair_bus();
    SECTION("No target") { bus.targets.clear(); }
    SECTION("No initial state") { bus.resets.clear(); }
    SECTION("Unknown GPIO") { bus.resets[0].enabled = {"missing"}; }
    SECTION("Unknown reset") { bus.resets[0].asserted = {"missing"}; }
    SECTION("Unknown device") { bus.resets[0].brownout = {"missing"}; }
    SECTION("Invalid prior address") { bus.resets[0].prior_addresses = {{"U1", 128}}; }
    SECTION("Reserved address") { bus.targets[0].writable = {0}; }
    SECTION("Conflicting pins") { bus.targets[0].reset = "B"; }
    SECTION("Duplicate reference") { bus.targets[1].reference = "U1"; }
    SECTION("Unknown strap") { bus.straps = {{{"missing", 0x32}}}; }
    SECTION("No mux") { bus.targets[0].channel = 1; }
    SECTION("Invalid channel") { bus.mux_address = 0x70; bus.resets[0].mux_channel = 3; }
    SECTION("Target limit") {
        bus.resets = {{{"A", "B"}}};
        for (int i = 2; i < 8; ++i) bus.targets.push_back({"D" + std::to_string(i), 10 + i, 10 + i});
        CHECK(solve_i2c_startup(bus, 100).outcome == I2cOutcome::feasible);
        bus.targets.push_back({"D8", 18, 18});
    }
    const auto result = solve_i2c_startup(bus, 100);
    CHECK(result.outcome == I2cOutcome::inconclusive);
    CHECK(result.stop == I2cStop::invalid_input);
}

struct BoardFixture {
    std::vector<VariantTrace> copper{{"SDA", "via", 700}, {"R1.1", "via", 301}, {"FB", "R3.1", 509},
                                     {"CAN", "RT.1", 206}, {"J", "J1.1", 55}, {"J", "J2.1", 71}};
    std::vector<VariantLink> links{{"R1", "R1.1", "VCC"}, {"R2", "OUT", "FB"}, {"R3", "R3.1", "GND"},
                                   {"RT", "RT.1", "RET"}, {"J1", "J1.1", "VCC"}, {"J2", "J2.1", "GND"},
                                   {"Q1", "L", "H"}};
    std::vector<VariantCircuit> functions{
        {"pull", Function::pull_up, {"R1"}, {"SDA", "VCC"}},
        {"regulator", Function::regulator_feedback, {"R2", "R3"}, {"OUT", "FB", "GND"}},
        {"bus", Function::termination, {"RT"}, {"CAN", "RET"}},
        {"selection", Function::jumpers, {"J1", "J2"}},
        {"translator", Function::pass_fet, {"Q1"}, {"L", "H"}, PassFetBias{3300, 400, 1200}},
        {"amplifier", Function::opamp_feedback, {"R2", "R3"}, {"OUT", "FB", "GND"}}};

    AssemblyVariantReport assembly(const std::string& name, const std::string& omit = "") const {
        AssemblyVariantReport report;
        report.variant = name;
        for (const auto& link : links) {
            auto& part = report.parts.emplace_back();
            part.reference = link.reference;
            part.object_id = "board/" + link.reference;
            part.dnp = link.reference == omit || (link.reference == "J2" && name != "conflict");
            part.dnp_source = name + "/" + link.reference;
            part.exclude_from_bom = true;
        }
        return report;
    }
};

TEST_CASE("The matrix retains every DNP trace and links each loss to a fit decision", "[986][variant-circuit]") {
    BoardFixture f;
    const std::vector reports{f.assembly("base"), f.assembly("no_pull", "R1"), f.assembly("no_feedback", "R3"),
                              f.assembly("no_term", "RT"), f.assembly("conflict")};
    const auto rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    REQUIRE(rows.size() == reports.size());
    for (const auto& row : rows) CHECK(row.retained_copper == f.copper);
    for (const auto& cell : rows.front().cells) CHECK(cell.condition == Condition::intact);
    const std::vector<VariantStub> expected{{"R1", "R1.1", "SDA", 1001}, {"R3", "R3.1", "FB", 509},
                                            {"RT", "RT.1", "CAN", 206}};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto& row = rows.at(i + 1);
        REQUIRE(row.fitted_links.size() == 5);
        CHECK(std::none_of(row.fitted_links.begin(), row.fitted_links.end(),
                           [&](auto& link) { return link.reference == expected[i].reference; }));
        for (std::size_t j = 0; j < 3; ++j) CHECK(row.cells.at(j).changed == (i == j));
        const auto& cell = row.cells.at(i);
        CHECK(cell.condition == Condition::open);
        const auto& fit = cell.decisions.back();
        CHECK(fit.reference == expected[i].reference);
        CHECK(fit.object_id == "board/" + fit.reference);
        CHECK(fit.source == row.variant + "/" + fit.reference);
        CHECK(fit.dnp);
        CHECK_FALSE(fit.baseline_dnp);
        CHECK(fit.stubs == std::vector<VariantStub>{expected[i]});
        CHECK(std::find(row.open_stubs.begin(), row.open_stubs.end(), expected[i]) != row.open_stubs.end());
    }
    CHECK(rows[2].cells.at(5).condition == Condition::open);
    const auto& conflict = rows.back().cells.at(3);
    CHECK(conflict.condition == Condition::jumper_conflict);
    CHECK(conflict.changed);
    CHECK(conflict.decisions.at(1).baseline_dnp);
    CHECK_FALSE(conflict.decisions.at(1).dnp);
}

TEST_CASE("The matrix uses the KiCad fit source even if the BOM excludes the part", "[986][variant-circuit]") {
    const auto board = read_kicad_pcb(R"((kicad_pcb (version 20260101) (generator "test")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 1 "SDA")
        (variants (variant (name "B")))
        (footprint "Lib:R" (layer "F.Cu") (at 10 5) (uuid "a") (path "/first/r")
          (property "Reference" "R1") (property "Value" "10k")
          (attr smd exclude_from_bom) (variant (name "B") (dnp yes))
          (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SDA")))
        (segment (start 10 5) (end 12 5) (width 0.25) (layer "F.Cu") (net 1))))");
    AssemblyVariantOptions opt;
    opt.project_json = R"({"schematic":{"variants":[{"name":"B"}]}})";
    const auto base = audit_assembly_variant(board, opt);
    opt.variant = "B";
    const std::vector reports{base, audit_assembly_variant(board, opt)};
    const auto& trace = board.segments.at(0);
    const std::vector<VariantTrace> copper{{"R1.1", "SDA", static_cast<std::int64_t>(trace.end_um.x - trace.start_um.x)}};
    const std::vector<VariantLink> links{{"R1", "R1.1", "VCC"}};
    const std::vector<VariantCircuit> circuits{{"pull", Function::pull_up, {"R1"}, {"SDA", "VCC"}}};
    const auto rows = compare_variant_circuits(reports, copper, links, circuits);
    CHECK_FALSE(base.parts.at(0).in_bom);
    CHECK(rows.at(0).cells.at(0).condition == Condition::intact);
    const auto& cell = rows.at(1).cells.at(0);
    CHECK(cell.condition == Condition::open);
    CHECK(cell.decisions.at(0).source == "variant[B].dnp");
    CHECK(cell.decisions.at(0).stubs.at(0).length_um == 2000);
}

TEST_CASE("The pass FET needs a positive threshold margin", "[986][variant-circuit]") {
    BoardFixture f;
    const std::vector reports{f.assembly("base"), f.assembly("no_fet", "Q1")};
    auto& gate = f.functions[4].bias;
    gate->gate_min_mv = 1600;
    auto rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    CHECK(rows[0].cells.at(4).condition == Condition::insufficient_bias);
    CHECK(rows[1].cells.at(4).condition == Condition::open);
    gate.reset();
    rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    CHECK(rows[0].cells.at(4).condition == Condition::unknown_bias);
}

TEST_CASE("A divider needs two separate legs and three distinct nets", "[986][variant-circuit]") {
    BoardFixture f;
    const std::vector reports{f.assembly("base")};
    f.links[1].to = "GND";
    auto rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    CHECK(rows[0].cells.at(1).condition == Condition::open);
    f.links[1].to = "FB";
    f.copper.push_back({"OUT", "GND", 200});
    rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    CHECK(rows[0].cells.at(1).condition == Condition::shorted);
}

TEST_CASE("An open gate bias resistor invalidates the voltage bound", "[986][variant-circuit]") {
    BoardFixture f;
    f.functions[4].members.push_back("RG");
    f.functions[4].bias->gate_path = {"VCC", "gate"};
    f.links.push_back({"RG", "VCC", "RG.2"});
    f.copper.push_back({"RG.2", "gate", 103});
    const std::vector reports{f.assembly("base"), f.assembly("floating", "RG")};
    const auto rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    CHECK(rows[0].cells.at(4).condition == Condition::intact);
    const auto& cell = rows[1].cells.at(4);
    CHECK(cell.condition == Condition::unknown_bias);
    CHECK(cell.changed);
    CHECK(cell.decisions.at(1).stubs.at(0).length_um == 103);
}

TEST_CASE("A parallel pull-up can keep the bus biased", "[986][variant-circuit]") {
    BoardFixture f;
    f.links.push_back({"R4", "SDA", "X"});
    f.links.push_back({"R5", "X", "VCC"});
    f.functions.front().members = {"R1", "R4", "R5"};
    const std::vector reports{f.assembly("base"), f.assembly("alternate", "R1")};
    const auto rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    const auto& cell = rows.at(1).cells.at(0);
    CHECK(cell.condition == Condition::intact);
    CHECK_FALSE(cell.changed);
    CHECK(cell.decisions.at(0).stubs.at(0).length_um == 1001);
}

TEST_CASE("Stop at a branch and exclude through pads and floating tracks", "[986][variant-circuit]") {
    BoardFixture f;
    f.copper.push_back({"via", "branch", 900});
    f.copper.push_back({"J1.1", "J1.2", 81});
    f.copper.push_back({"J2.1", "J2.2", 101});
    const std::vector reports{f.assembly("test", "R1")};
    const auto rows = compare_variant_circuits(reports, f.copper, f.links, f.functions);
    CHECK(rows.at(0).open_stubs == std::vector<VariantStub>{{"R1", "R1.1", "via", 301}});
}

TEST_CASE("Incomplete circuit data cannot certify an assembly", "[986][variant-circuit]") {
    BoardFixture f;
    std::vector reports{f.assembly("base"), f.assembly("test", "R1")};
    SECTION("No part") { reports.back().parts.pop_back(); }
    SECTION("Duplicate reference") { reports.back().parts.push_back(reports.front().parts.front()); }
    SECTION("Ambiguous part ID") { reports.front().parts[1].object_id = reports.front().parts[0].object_id; }
    SECTION("Different board") { reports.back().board_sha256 = "other"; }
    SECTION("Different pad owner") { reports.back().parts.front().object_id = "other"; }
    SECTION("Missing circuit member") { f.functions.front().members.push_back("R99"); }
    SECTION("Bad length") { f.copper.front().length_um = -1; }
    SECTION("Overflow") { f.copper.front().length_um = std::numeric_limits<std::int64_t>::max(); }
    CHECK_THROWS_AS(compare_variant_circuits(reports, f.copper, f.links, f.functions), std::invalid_argument);
}

} // namespace
