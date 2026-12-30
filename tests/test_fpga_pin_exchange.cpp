// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/fpga_pin_exchange.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace {
using F = kr::FpgaPinExchange;
using Format = F::Format;
using Manifest = F::Manifest;

struct Fixture {
    F::Device device;
    F::Signals signals;
    F::Map locations;

    Fixture() {
        device.revision = "sample-r1";
        device.banks = {{"IO", {1800, {"LVCMOS18"}}},
                        {"AUX", {3300, {"LVCMOS33"}}},
                        {"LV", {2500, {"LVDS_25", "LVCMOS25"}}},
                        {"DDR", {1500, {"DIFF_SSTL15", "HSTL"}}},
                        {"LOW", {1200, {"POD12"}}}};
    }

    void add(const std::string& name, const std::string& ball, int x, int destination,
             const std::string& bank = "IO", const std::string& standard = "LVCMOS18") {
        auto& p = device.pins[ball];
        p.pad = {x, 0};
        p.bank = bank;
        auto& s = signals[name];
        s.original = ball;
        s.swap_group = "permitted";
        s.standard = standard;
        s.destination = {destination, 100};
        locations[name] = ball;
    }

    void pair(const std::string& prefix, int x, int destination) {
        for (const auto* suffix : {"P", "N"}) {
            const bool pos = suffix[0] == 'P';
            const auto ball = prefix + suffix;
            const auto other = prefix + (pos ? "N" : "P");
            add(ball, ball, x + !pos, destination + !pos, "LV", "LVDS_25");
            device.pins[ball].mate = other;
            device.pins[ball].capabilities.insert(pos ? "DIFF_PAIR_P" : "DIFF_PAIR_N");
            signals[ball].mate = other;
            signals[ball].positive = pos;
        }
    }

    F exchange() const { return F(device, signals, "sample-r1"); }

    F::Snapshot state(Format format) const {
        F::Snapshot result{format, "# pads\r\n" + F::emit(format, {locations, {}, {}}), locations, {}};
        for (const auto& [port, ball] : locations) result.pcb[ball] = port;
        return result;
    }
};

Fixture fixture() {
    Fixture f;
    f.add("bus[0]", "A1", 0, 10);
    f.add("bus[1]", "A20", 10, 0);
    f.add("clock", "B1", 20, 20);
    f.device.pins["B1"].capabilities.insert("MRCC");
    f.signals["clock"].clock = true;
    f.add("aux", "C1", 30, 30, "AUX", "LVCMOS33");
    f.add("low", "D1", 40, 40, "LOW", "POD12");
    f.add("dq0", "E1", 50, 60, "DDR", "HSTL");
    f.add("dq1", "E2", 60, 50, "DDR", "HSTL");
    f.add("strobe", "E3", 70, 70, "DDR", "HSTL");
    f.signals["strobe"].dqs = true;
    f.device.pins["E3"].capabilities.insert("DQS");
    for (const auto* port : {"dq0", "dq1", "strobe"}) {
        auto& s = f.signals[port];
        s.byte_lane = f.device.pins[s.original].byte_lane = port == std::string("dq1") ? "L1" : "L0";
    }
    f.pair("F", 80, 90);
    f.pair("G", 90, 80);
    return f;
}

F::Map swapped(F::Map locations, const std::string& a, const std::string& b) {
    std::swap(locations.at(a), locations.at(b));
    return locations;
}

bool reports(const F::Issues& issues, const std::string& pin, const std::string& bank, const std::string& reason) {
    return std::any_of(issues.begin(), issues.end(), [&](const auto& e) {
        return e.pin == pin && e.bank == bank && e.reason.find(reason) != std::string::npos;
    });
}
}  // namespace

TEST_CASE("FPGA constraint locations retain byte layout and electrical settings", "[fpga]") {
    const std::string xdc =
        "# title\r\nset_property IOSTANDARD LVCMOS18 [get_ports {d[0]}]\r\n"
        "  set_property PACKAGE_PIN {A1}   [get_ports {d[0]}] ; # A1\r\n"
        "set_property DIFF_TERM FALSE [get_ports {d[0]}]\r\n"
        "set_property DRIVE 8 [get_ports {d[0]}]\r\nset_property PACKAGE_PIN B22 [get_ports clk]";
    const std::string qsf =
        "set_location_assignment PIN_A1 -to d[0]\n"
        "set_instance_assignment -name IO_STANDARD \"1.8 V\" -to {d[0]}\n"
        "set_instance_assignment -name SLEW_RATE 1 -to clk\nset_location_assignment PIN_B22 -to clk\n";
    const std::string pcf = "\nset_io d[0] A1 # B22\nset_io\tclk\tB22\n";
    F::Constraints expected{{{"d[0]", "A1"}, {"clk", "B22"}}, {{"d[0]", "LVCMOS18"}}, {{"d[0]", false}}};
    for (const auto& [format, text] : {std::pair{Format::XDC, xdc}, {Format::QSF, qsf}, {Format::PCF, pcf}}) {
        if (format != Format::XDC) expected.diff_term.clear();
        if (format == Format::PCF) expected.standards.clear();
        CHECK(F::parse(format, text) == expected);
        CHECK(F::parse(format, F::emit(format, expected)) == expected);
        CHECK(F::rewrite(format, text, expected.locations) == text);
        const auto target = swapped(expected.locations, "d[0]", "clk");
        const auto edited = F::rewrite(format, text, target);
        CHECK(F::parse(format, edited).locations == target);
        CHECK(F::rewrite(format, edited, expected.locations) == text);
    }
    CHECK_THROWS_AS(F::emit(Format::PCF, F::parse(Format::QSF, qsf)), std::invalid_argument);
    CHECK_THROWS_AS(F::emit(Format::QSF, F::parse(Format::XDC, xdc)), std::invalid_argument);
    CHECK_THROWS_AS(F::rewrite(Format::XDC, xdc, {}), std::invalid_argument);
    CHECK_THROWS_AS(F::rewrite(Format::PCF, pcf, {{"clk", "A1"}, {"d[0]", "bad;token"}}), std::invalid_argument);
}

TEST_CASE("FPGA ambiguous or malformed assignments fail closed", "[fpga]") {
    for (const auto* text :
         {"set_property PACKAGE_PIN A [get_ports {*}]", "set_property -dict {PACKAGE_PIN A} [get_ports d]",
          "set_property DIFF_TERM MAYBE [get_ports clk]", "set_property PACKAGE_PIN A [get_ports {bad]",
          "set_property PACKAGE_PIN A [get_ports {d}x]", "set_property PACKAGE_PIN A",
          "set_property PACKAGE_PIN A [get_ports c]\nset_property PACKAGE_PIN B [get_ports c]", "set_io clk A",
          "set_property PACKAGE_PIN A [get_ports c]; set_property PACKAGE_PIN B [get_ports b]"}) {
        CAPTURE(text);
        CHECK_THROWS_AS(F::parse(Format::XDC, text), std::invalid_argument);
    }
    CHECK_THROWS_AS(F::parse(Format::QSF, "set_location_assignment A -to a"), std::invalid_argument);
    CHECK_THROWS_AS(F::parse(Format::PCF, "set_io signal"), std::invalid_argument);
}

TEST_CASE("FPGA normalized CSV and JSON describe one validated package", "[fpga]") {
    auto f = fixture();
    f.device.pins["A1"].capabilities = {"LOCKED", "MGT_TX"};
    f.device.pins["A1"].quad = "Q0";
    f.device.pins["E1"].pad.x = -31;
    for (auto format : {Manifest::CSV, Manifest::JSON}) {
        const auto bytes = F::write_manifest(format, f.device);
        CHECK(F::read_manifest(format, bytes) == f.device);
        CHECK(F::write_manifest(format, F::read_manifest(format, bytes)) == bytes);
        CHECK_THROWS_AS(F::read_manifest(format, bytes + "!"), std::invalid_argument);
    }
    auto csv = F::write_manifest(Manifest::CSV, f.device);
    auto row = csv.find("A20,IO,1800");
    REQUIRE(row != std::string::npos);
    csv.replace(row + 7, 4, "3300");
    CHECK_THROWS_AS(F::read_manifest(Manifest::CSV, csv), std::invalid_argument);
    for (const auto* text : {"[]", "{}", "[{}]", "[1,]"})
        CHECK_THROWS_AS(F::read_manifest(Manifest::JSON, text), std::invalid_argument);
    SECTION("bank conflict identifies the physical pin") {
        f.device.banks["IO"].standards.insert("LVCMOS33");
        try {
            f.exchange();
            FAIL("accepted incompatible bank");
        } catch (const std::invalid_argument& e) {
            CHECK(std::string(e.what()).find("pin A1 bank IO") != std::string::npos);
        }
    }
    SECTION("unknown role") {
        f.device.pins["E1"].capabilities.insert("UNKNOWN");
        CHECK_THROWS_AS(f.exchange(), std::invalid_argument);
    }
    SECTION("nonreciprocal hardware pair") {
        f.device.pins["FP"].mate = "GN";
        CHECK_THROWS_AS(f.exchange(), std::invalid_argument);
    }
    SECTION("logical pair needs both legs") {
        f.signals["FN"].mate.clear();
        CHECK_THROWS_AS(f.exchange(), std::invalid_argument);
    }
}

TEST_CASE("FPGA pin swaps obey voltage, standard, clock, DQS and dedicated roles", "[fpga]") {
    auto f = fixture();
    const auto engine = f.exchange();
    CHECK(engine.validate(f.locations).empty());
    auto errors = [&](const std::string& a, const std::string& b) {
        return engine.validate(swapped(f.locations, a, b));
    };
    CHECK(reports(errors("bus[0]", "aux"), "C1", "AUX", "VCCO"));
    CHECK(reports(errors("bus[0]", "clock"), "A1", "IO", "clock"));
    CHECK(reports(errors("dq0", "dq1"), "E2", "DDR", "byte lane"));
    CHECK(reports(errors("dq0", "strobe"), "E1", "DDR", "DQS pin"));
    CHECK(reports(errors("FP", "GP"), "GP", "LV", "split"));
    CHECK(reports(errors("FP", "FN"), "FN", "LV", "polarity"));
    CHECK_THROWS_AS(engine.optimize(swapped(f.locations, "dq0", "dq1")), std::invalid_argument);
    CHECK_THROWS_AS(engine.propose(f.state(Format::XDC), swapped(f.locations, "clock", "bus[0]")),
                    std::invalid_argument);
    for (const auto* flag : {"CONFIG", "POWER", "VREF", "LOCKED", "MGT_TX", "MGT_RX"}) {
        CAPTURE(flag);
        auto locked = f;
        locked.device.pins["A1"].capabilities = {flag};
        locked.device.pins["A1"].quad = "Q0";
        auto solver = locked.exchange();
        CHECK(reports(solver.validate(swapped(f.locations, "bus[0]", "bus[1]")), "A1", "IO", "immutable"));
        CHECK(solver.optimize(f.locations).at("bus[0]") == "A1");
    }
    for (const auto* flag : {"CLOCK_CAPABLE", "MRCC", "SRCC"}) {
        f.device.pins["A1"].capabilities = {flag};
        CHECK(f.exchange().validate(swapped(f.locations, "clock", "bus[0]")).empty());
    }
    f.device.pins["B1"].capabilities.insert("LOCKED");
    CHECK(reports(f.exchange().validate(swapped(f.locations, "clock", "bus[0]")), "B1", "IO", "immutable"));
    f.signals["bus[0]"].standard = "LVCMOS33";
    CHECK_THROWS_AS(f.exchange(), std::invalid_argument);
}

TEST_CASE("FPGA differential matching keeps pairs intact and requires both inversion grants", "[fpga]") {
    auto f = fixture();
    const auto normal = f.exchange().optimize(f.locations);
    CHECK(normal.at("FP") == "GP");
    CHECK(normal.at("FN") == "GN");
    CHECK(normal.at("dq0") == "E1");
    const auto reversed = swapped(normal, "FP", "FN");
    f.signals["FP"].allow_inversion = true;
    CHECK_FALSE(f.exchange().validate(reversed).empty());
    f.signals["FN"].allow_inversion = true;
    std::swap(f.signals["FP"].destination, f.signals["FN"].destination);
    const auto solver = f.exchange();
    CHECK(solver.validate(reversed).empty());
    CHECK(solver.optimize(f.locations) == reversed);
    auto state = f.state(Format::XDC);
    state.constraints += "set_property DIFF_TERM TRUE [get_ports FP]\n";
    const auto patch = solver.propose(state, reversed);
    const auto after = solver.apply(state, patch);
    CHECK(solver.audit(after).empty());
    CHECK(solver.apply(after, patch, true) == state);
}

TEST_CASE("FPGA dense BGA matching removes crossings across four independent banks", "[fpga]") {
    Fixture f;
    f.device.banks.erase("LV");
    int row = 0;
    for (const auto& [bank, rules] : f.device.banks) {
        const auto standard = bank == "DDR" ? "HSTL" : *rules.standards.begin();
        for (int i = 0; i < 16; ++i) {
            const auto ball = bank + std::to_string(i);
            const auto name = bank + "[" + std::to_string(i) + "]";
            f.add(name, ball, i * 100, (15 - i) * 100, bank, standard);
            f.device.pins[ball].pad.y = row * 200;
            f.signals[name].destination.y += row * 200;
        }
        ++row;
    }
    auto engine = f.exchange();
    const auto before = engine.score(f.locations);
    const auto optimum = engine.optimize(f.locations);
    const auto after = engine.score(optimum);
    CHECK(before.crossings == 480);
    CHECK(after.crossings == 0);
    CHECK(after.manhattan_um == 6400);
    CHECK(after.manhattan_um < before.manhattan_um);
    CHECK(engine.optimize(optimum) == optimum);
    CHECK(engine.optimize(f.locations) == optimum);
}

TEST_CASE("FPGA crossing count breaks a Manhattan tie", "[fpga]") {
    Fixture f;
    f.device.banks = {{"IO", {1800, {"LVCMOS18"}}}};
    f.add("a", "A1", 0, 25);
    f.add("b", "A2", 5, 10);
    f.device.pins["A1"].pad.y = 5;
    f.signals["a"].destination.y = 10;
    f.signals["b"].destination.y = 25;
    const auto engine = f.exchange();
    const auto target = swapped(f.locations, "a", "b");
    CHECK(engine.score(target).manhattan_um == engine.score(f.locations).manhattan_um);
    CHECK(engine.score(target).crossings < engine.score(f.locations).crossings);
    CHECK(engine.optimize(f.locations) == target);
    // Independently calculated for the canonical two-pad policy and both PCF snapshots.
    const auto patch = engine.propose(f.state(Format::PCF), target);
    CHECK(patch.before_sha256 == "87b71262c8bd78ef7f56a6338167b7f0967237a84aac87f103b03f08a5dff837");
    CHECK(patch.after_sha256 == "15b4e791ca09b4f5b2b9e231661a32fefbe6e2fa01223587c08814ba1bdd8621");
}

TEST_CASE("FPGA rejects a local pair exchange that creates more crossings", "[fpga]") {
    Fixture f;
    f.device.banks = {{"LV", {2500, {"LVDS_25"}}}};
    f.pair("A", 0, 0);
    f.pair("B", 20, 20);
    // One crossed leg on the inside. Exchanging both pairs crosses the outer legs too.
    std::swap(f.signals["AN"].destination, f.signals["BP"].destination);
    const auto engine = f.exchange();
    const auto target = swapped(swapped(f.locations, "AP", "BP"), "AN", "BN");
    CHECK(engine.score(f.locations).crossings == 1);
    CHECK(engine.score(target).crossings > 1);
    CHECK(engine.optimize(f.locations) == f.locations);
}

TEST_CASE("FPGA ECO is deterministic, bound to all views and reversible after reimport", "[fpga]") {
    const auto f = fixture();
    const auto engine = f.exchange();
    const auto target = swapped(f.locations, "bus[0]", "bus[1]");
    for (const auto format : {Format::PCF, Format::XDC, Format::QSF}) {
        auto state = f.state(format);
        const auto patch = engine.propose(state, target);
        CHECK(patch == engine.propose(state, target));
        REQUIRE(patch.edits.size() == 2);
        CHECK(patch.before_sha256.size() == 64);
        CHECK(patch.before_sha256 != patch.after_sha256);
        const auto after = engine.apply(state, patch);
        CHECK(after.schematic == target);
        CHECK(after.pcb.at("A1") == "bus[1]");
        CHECK(after.pcb.at("A20") == "bus[0]");
        CHECK(F::parse(format, after.constraints).locations == target);
        CHECK(engine.audit(after).empty());
        CHECK(engine.apply(after, patch, true) == state);
        CHECK_THROWS_AS(engine.apply(after, patch), std::invalid_argument);
        auto corrupt = patch;
        corrupt.after_sha256.clear();
        CHECK_THROWS_AS(engine.apply(state, corrupt), std::invalid_argument);
        corrupt = patch;
        corrupt.edits.front().from = "B1";
        CHECK_THROWS_AS(engine.apply(state, corrupt), std::invalid_argument);
        corrupt = patch;
        corrupt.edits.pop_back();
        CHECK_THROWS_AS(engine.apply(state, corrupt), std::invalid_argument);
        state.constraints += "# newer revision\n";
        CHECK_THROWS_AS(engine.apply(state, patch), std::invalid_argument);
    }
}

TEST_CASE("FPGA three-way review identifies drift, omissions and electrical conflicts", "[fpga]") {
    auto f = fixture();
    const auto engine = f.exchange();
    auto state = f.state(Format::XDC);
    state.schematic = swapped(f.locations, "bus[0]", "bus[1]");
    state.pcb.erase("B1");
    state.pcb["B9"] = "dq0";
    state.schematic["extra"] = "A1";
    state.schematic["low"] = "D99";
    state.constraints += "set_property IOSTANDARD LVCMOS33 [get_ports {bus[0]}]\n"
                         "set_property DIFF_TERM TRUE [get_ports clock]\n";
    auto issues = engine.audit(state);
    CHECK(reports(issues, "A20", "IO", "drift"));
    CHECK(reports(issues, "B1", "IO", "missing port"));
    CHECK(reports(issues, "A1", "IO", "IOSTANDARD"));
    CHECK(reports(issues, "B1", "IO", "DIFF_TERM"));
    CHECK(reports(issues, "A1", "IO", "unknown port"));
    CHECK(reports(issues, "D99", "?", "missing pad"));
    CHECK(reports(issues, "E1", "DDR", "duplicate port"));
    CHECK_THROWS_AS(engine.propose(state, f.locations), std::invalid_argument);
    state = f.state(Format::QSF);
    std::swap(state.pcb["C1"], state.pcb["A1"]);
    CHECK(reports(engine.audit(state), "C1", "AUX", "VCCO"));
    state = f.state(Format::PCF);
    state.schematic["clock"] = "A1";
    CHECK(reports(engine.audit(state), "A1", "IO", "duplicate pad"));
}

TEST_CASE("FPGA device revision and swap permissions are explicit and bound to the patch", "[fpga]") {
    auto f = fixture();
    const auto state = f.state(Format::PCF);
    const auto target = swapped(f.locations, "bus[0]", "bus[1]");
    const auto patch = f.exchange().propose(state, target);
    SECTION("missing, unknown and mixed revisions") {
        CHECK_THROWS_AS(F(f.device, f.signals, "sample-r2"), std::invalid_argument);
        auto csv = F::write_manifest(Manifest::CSV, f.device);
        csv.replace(csv.rfind("sample-r1"), 9, "sample-r2");
        CHECK_THROWS_AS(F::read_manifest(Manifest::CSV, csv), std::invalid_argument);
        f.device.revision.clear();
        CHECK_THROWS_AS(F(f.device, f.signals, ""), std::invalid_argument);
    }
    SECTION("omitted and different groups do not grant permission") {
        for (auto group : {"", "other"}) {
            f.signals["bus[0]"].swap_group = group;
            auto e = f.exchange();
            CHECK(reports(e.validate(target), "A20", "IO", "permitted"));
            CHECK(e.optimize(f.locations).at("bus[0]") == "A1");
        }
    }
    SECTION("a different allowed group still invalidates the review") {
        f.signals["bus[0]"].swap_group = f.signals["bus[1]"].swap_group = "smaller";
        auto e = f.exchange();
        CHECK(e.validate(target).empty());
        CHECK_THROWS_AS(e.apply(state, patch), std::invalid_argument);
    }
    SECTION("missing bank rules and ambiguous original pads") {
        f.signals["bus[1]"].original = "A1";
        CHECK_THROWS_AS(f.exchange(), std::invalid_argument);
        f.device.banks["IO"].standards.clear();
        CHECK_THROWS_AS(F::write_manifest(Manifest::JSON, f.device), std::invalid_argument);
    }
}

TEST_CASE("FPGA proposal imports agree across constraint, schematic and board sources", "[fpga]") {
    const auto f = fixture();
    const auto engine = f.exchange();
    const auto state = f.state(Format::QSF);
    const auto target = swapped(f.locations, "bus[0]", "bus[1]");
    const auto patch = engine.propose(state, target);
    const auto changed = engine.apply(state, patch);
    CHECK(engine.propose_from_pcb(state, changed.pcb) == patch);
    auto duplicate = changed.pcb;
    duplicate["Z0"] = "clock";
    CHECK_THROWS_AS(engine.propose_from_pcb(state, duplicate), std::invalid_argument);
    auto text = F::emit(Format::XDC, {target, {{"clock", "LVCMOS18"}}, {}});
    CHECK(engine.propose_from_constraints(state, Format::XDC, text) == patch);
    CHECK_THROWS_AS(engine.propose_from_constraints(
                        state, Format::XDC, text + "set_property IOSTANDARD LVCMOS33 [get_ports {bus[0]}]\n"),
                    std::invalid_argument);
    CHECK_THROWS_AS(
        engine.propose_from_constraints(state, Format::XDC, text + "set_property DIFF_TERM TRUE [get_ports FP]\n"),
        std::invalid_argument);
    CHECK_THROWS_AS(F::parse(Format::XDC, "if {1} {set_property PACKAGE_PIN A1 [get_ports aux]}"),
                    std::invalid_argument);
    CHECK_THROWS_AS(F::parse(Format::XDC, "set_property PACKAGE_PIN $ball [get_ports port]"),
                    std::invalid_argument);
    text += "create_clock -period 10 [get_ports clock]\n";
    CHECK(engine.propose_from_constraints(state, Format::XDC, text) == patch);
}

TEST_CASE("FPGA rejects same-voltage banks without the required standard and cross-bank DQ lanes", "[fpga]") {
    auto f = fixture();
    f.device.banks["DDR2"] = {1500, {"HSTL"}};
    f.add("other", "H1", 120, 120, "DDR2", "HSTL");
    f.device.pins["H1"].byte_lane = "L0";
    f.signals["other"].byte_lane = "L0";
    auto target = swapped(f.locations, "dq0", "other");
    CHECK(reports(f.exchange().validate(target), "H1", "DDR2", "byte lane"));
    f.device.banks["LV2"] = {2500, {"LVCMOS25"}};
    f.add("other25", "H2", 130, 130, "LV2", "LVCMOS25");
    target = swapped(f.locations, "FP", "other25");
    CHECK(reports(f.exchange().validate(target), "H2", "LV2", "IOSTANDARD"));
    f.device.pins["H2"].bank = "LV";
    f.device.banks.erase("LV2");
    CHECK(reports(f.exchange().validate(target), "H2", "LV", "differential pad"));
}

TEST_CASE("FPGA DDR data may move within one lane while the differential strobe stays paired", "[fpga]") {
    auto f = fixture();
    f.device.pins["E2"].byte_lane = f.signals["dq1"].byte_lane = "L0";
    for (const auto* name : {"FP", "FN"}) {
        auto& s = f.signals[name];
        auto& p = f.device.pins[s.original];
        s.standard = "DIFF_SSTL15";
        p.bank = "DDR";
        s.byte_lane = p.byte_lane = "L0";
        s.dqs = true;
        p.capabilities.insert("DQS");
    }
    const auto engine = f.exchange();
    const auto target = swapped(swapped(f.locations, "dq0", "dq1"), "bus[0]", "bus[1]");
    CHECK(engine.validate(target).empty());
    CHECK(engine.optimize(f.locations) == target);
    CHECK(reports(engine.validate(swapped(target, "FN", "dq1")), "E1", "DDR", "DQS pin"));
}
