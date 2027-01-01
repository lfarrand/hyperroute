// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/hw_fw_fpga_cosynth.hpp"
#include "kr/boundary_scan_ict_proof.hpp"
#include "kr/circuit_crate.hpp"

#include "kicad_drc.hpp"
#include "kr/input_sha256.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/swap_schematic_apply.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::cosynth;
namespace fs = std::filesystem;

Power supply() {
    return {{100,
             12,
             5,
             {{"CORE", 1800, {900, 900}, {900, 900}, 1500, 1600, 1900, 2000},
              {"IO", 3300, {1650, 1650}, {1650, 1650}, 2900, 3000, 3400, 3600, {{0}}}},
             {},
             {{{0, 1}, {0, 1}, {1, 1}}}},
            ai_design::IntentContract::parse(R"({"schema_version":1,"requirements":[
              {"id":"start","metric":"min_sequence_us","object":"CORE:IO","limit":100}]})")};
}

void edit(std::string& text, const std::string& from, const std::string& to) {
    const auto pos = text.find(from);
    REQUIRE(pos != std::string::npos);
    text.replace(pos, from.size(), to);
}

std::string uuid(const std::string& key) {
    return deterministic_schematic_uuid("960", key);
}

Files fixture() {
    Files f;
    f.contract = R"({"schema_version":1,"groups":[
      {"name":"cpu","type":"pins","ref":"U1","pins":["PA0","PA1"]},
      {"name":"logic","type":"pins","ref":"U2","pins":["A1","A3"]}]})";
    f.pcb = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6)) (paper "A4")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.SilkS" user "F.Silkscreen")
        (39 "F.Mask" user) (44 "Edge.Cuts" user) (49 "F.Fab" user))
      (setup (pad_to_mask_clearance 0))
      (gr_rect (start 10 10) (end 40 40) (stroke (width 0.05) (type solid)) (fill no)
        (layer "Edge.Cuts") (uuid "10000000-0000-4000-8000-000000000960"))
)pcb";
    const std::array<std::string, 4> names{"SPI", "UART", "CLK", "BOOT"};
    for (bool fpga : {false, true}) {
        const std::string ref = fpga ? "U2" : "U1";
        const std::array<int, 4> rows = fpga ? std::array{2, 0, 1, 3} : std::array{0, 1, 2, 3};
        f.pcb += "(footprint \"Bus\" (layer \"F.Cu\") (uuid \"" + uuid("fp" + ref) + "\") (at " +
                 (fpga ? "30" : "20") +
                 " 20)\n"
                 "(property \"Reference\" \"" +
                 ref +
                 "\" (at 0 -2) (layer \"F.SilkS\") (hide yes))"
                 "(property \"Value\" \"Bus\" (at 0 -4) (layer \"F.Fab\") (hide yes))"
                 "(path \"/" +
                 uuid(ref) + "\") (attr smd)\n";
        for (int i = 0; i < 4; ++i) {
            const auto pin = fpga ? "A" + std::to_string(i + 1) : "PA" + std::to_string(i);
            f.pcb += "(pad \"" + pin + "\" smd rect (at 0 " + std::to_string(rows[i] * 2) +
                     ") (size 0.5 0.5) "
                     "(layers \"F.Cu\" \"F.Mask\") (net \"" +
                     names[i] + "\") (pinfunction \"" + names[i] + "\") (pintype \"passive\") (uuid \"" +
                     uuid(ref + pin) + "\"))\n";
        }
        f.pcb += ")\n";
    }
    f.pcb += ")\n";
    f.schematic_map =
        "U1 PA3 BOOT\nU1 PA2 CLK\nU1 PA0 SPI\nU1 PA1 UART\nU2 A4 BOOT\nU2 A3 CLK\nU2 A1 SPI\nU2 A2 UART\n";
    f.svd = R"(<device schemaVersion="1.3">
<name>Example</name><version>1</version><description>Controller</description>
<addressUnitBits>8</addressUnitBits><width>32</width>
<peripherals><peripheral><name>GPIO</name><baseAddress>1024</baseAddress><registers>
<register><name>PA0</name><addressOffset>0</addressOffset><resetValue>2</resetValue></register>
<register><name>PA1</name><addressOffset>4</addressOffset><resetValue>0</resetValue></register>
<register><name>PA2</name><addressOffset>8</addressOffset><resetValue>0</resetValue></register>
<register><name>PA3</name><addressOffset>12</addressOffset><resetValue>4</resetValue></register>
</registers></peripheral></peripherals>
<vendorExtensions><krPins mcu="U1" fpga="U2">
<bank id="A" rail="IO" mv="3300"/><bank id="B" rail="IO" mv="3300"/>
<pad ref="U1" pin="PA0" bank="A" strap="none"/>
<pad ref="U1" pin="PA1" bank="A" strap="none"/>
<pad ref="U1" pin="PA2" bank="A" strap="none"/>
<pad ref="U1" pin="PA3" bank="A" strap="high"/>
<pad ref="U2" pin="A1" bank="B" reset="1" strap="none"/>
<pad ref="U2" pin="A2" bank="B" reset="0" strap="none"/>
<pad ref="U2" pin="A3" bank="B" reset="0" strap="none"/>
<pad ref="U2" pin="A4" bank="B" reset="0" strap="none"/>
<signal ref="U1" net="SPI" mv="3300" boot="Z" run="H" sleep="Z">
<mux pin="PA0" af="5" dma="D0" timer="_" clock="_" serdes="_" cost="9"/>
<mux pin="PA1" af="6" dma="D1" timer="_" clock="_" serdes="_" cost="0"/>
<mux pin="PA1" af="6" dma="D2" timer="_" clock="_" serdes="_" cost="1"/>
<mux pin="PA1" af="6" dma="D3" timer="_" clock="_" serdes="_" cost="1"/>
</signal>
<signal ref="U1" net="UART" mv="3300" boot="Z" run="Z" sleep="Z">
<mux pin="PA1" af="7" dma="D1" timer="_" clock="_" serdes="_" cost="0"/>
<mux pin="PA0" af="8" dma="D1" timer="_" clock="_" serdes="_" cost="0"/>
</signal>
<signal ref="U1" net="CLK" mv="3300" boot="Z" run="L" sleep="Z">
<mux pin="PA2" af="1" dma="_" timer="T2" clock="_" serdes="_" cost="0"/>
</signal>
<signal ref="U1" net="BOOT" mv="3300" boot="Z" run="Z" sleep="Z">
<mux pin="PA3" af="0" dma="_" timer="_" clock="_" serdes="_" cost="0"/>
</signal>
<signal ref="U2" net="SPI" mv="3300" boot="Z" run="Z" sleep="Z">
<mux pin="A1" af="0" dma="_" timer="_" clock="_" serdes="S1" cost="8"/>
<mux pin="A3" af="0" dma="_" timer="_" clock="_" serdes="S2" cost="0"/>
</signal>
<signal ref="U2" net="CLK" mv="3300" boot="Z" run="Z" sleep="Z">
<mux pin="A3" af="0" dma="_" timer="_" clock="C1" serdes="_" cost="0"/>
<mux pin="A1" af="0" dma="_" timer="_" clock="C2" serdes="_" cost="0"/>
</signal>
<signal ref="U2" net="UART" mv="3300" boot="Z" run="H" sleep="Z">
<mux pin="A2" af="0" dma="_" timer="_" clock="_" serdes="_" cost="0"/>
</signal>
<signal ref="U2" net="BOOT" mv="3300" boot="Z" run="Z" sleep="Z">
<mux pin="A4" af="0" dma="_" timer="_" clock="_" serdes="_" cost="0"/>
</signal>
</krPins></vendorExtensions></device>
)";
    f.dtsi = R"(&pinctrl {
  BOOT: BOOT { pinmux = <STM32_PINMUX('A', 3, AF0)>; kr,resources = "_", "_", "_", "_"; };
  CLK: CLK { pinmux = <STM32_PINMUX('A', 2, AF1)>; kr,resources = "_", "T2", "_", "_"; };
  SPI: SPI { pinmux = <STM32_PINMUX('A', 0, AF5)>; kr,resources = "D0", "_", "_", "_"; };
  UART: UART { pinmux = <STM32_PINMUX('A', 1, AF7)>; kr,resources = "D1", "_", "_", "_"; };
};
)";
    f.rust = R"(pub const BOOT: (&str, u8, [&str; 4]) = ("PA3", 0, ["_", "_", "_", "_"]);
pub const CLK: (&str, u8, [&str; 4]) = ("PA2", 1, ["_", "T2", "_", "_"]);
pub const SPI: (&str, u8, [&str; 4]) = ("PA0", 5, ["D0", "_", "_", "_"]);
pub const UART: (&str, u8, [&str; 4]) = ("PA1", 7, ["D1", "_", "_", "_"]);
)";
    for (int i : {3, 2, 0, 1}) {
        const auto pin = "A" + std::to_string(i + 1);
        const auto& net = names[i];
        f.xdc += "set_property PACKAGE_PIN " + pin + " [get_ports {" + net +
                 "}]\nset_property IOSTANDARD LVCMOS33 [get_ports {" + net + "}]\n";
        f.lpf +=
            "LOCATE COMP \"" + net + "\" SITE \"" + pin + "\";\nIOBUF PORT \"" + net + "\" IO_TYPE=LVCMOS33;\n";
        f.pcf += "set_io " + net + " " + pin + "\n";
    }
    return f;
}

TEST_CASE("Bind the repaired schematic to the test chain at sleep entry", "[960][973]") {
    const auto result = synthesize(fixture(), supply());
    REQUIRE(result.transaction);
    scan::Board board;
    board.pads = pad_states(result.transaction->after(), supply(), Phase::Sleep);
    board.powered.insert("IO");
    board.permit.emplace("U1", "PA1");
    board.chain = {
        {"U1", R"bsdl(entity MCU is port(TX: out bit; A, B, C: in bit);
          attribute PIN_MAP of MCU: entity is "TX:PA1, A:PA0, B:PA2, C:PA3";
          attribute INSTRUCTION_LENGTH of MCU: entity is 2;
          attribute INSTRUCTION_OPCODE of MCU: entity is "PRELOAD(01),EXTEST(00)";
          attribute BOUNDARY_LENGTH of MCU: entity is 2;
          attribute BOUNDARY_REGISTER of MCU: entity is "0(BC_1,*,control,1),1(BC_1,TX,output3,X,0,1,Z)";
          end MCU;)bsdl"},
        {"U2", R"bsdl(entity FPGA is port(RX, A, B, C: in bit);
          attribute PIN_MAP of FPGA: entity is "RX:A3, A:A1, B:A2, C:A4";
          attribute INSTRUCTION_LENGTH of FPGA: entity is 3;
          attribute INSTRUCTION_OPCODE of FPGA: entity is "PRELOAD(100),EXTEST(001)";
          attribute BOUNDARY_LENGTH of FPGA: entity is 1;
          attribute BOUNDARY_REGISTER of FPGA: entity is "0(BC_4,RX,input,X)";
          end FPGA;)bsdl"}};
    const auto program = scan::generate(board);
    REQUIRE_FALSE(program.proof.failure);
    CHECK(program.proof.accessible == std::vector<std::string>{"SPI"});
    CHECK(program.proof.stuck_at == 2);
    CHECK(program.scans.at(0).tdi == "10001");
    CHECK(program.scans.at(2).tdi == "00100");
    CHECK(program.proof.trace.at(4).mask == "001");
}

TEST_CASE("A signed SPI crate must agree with the firmware handoff", "[crate][960]") {
    const auto f = fixture();
    const auto power = supply();
    const auto result = synthesize(f, power);
    REQUIRE(result.transaction);
    crate::Module m;
    m.name = "spi";
    m.version = "1.0.0";
    m.pads = {{"SPI", "U1", "PA1", true, 3300, 3300, 50, 50, 0, 10, 1},
              {"SPI", "U2", "A3", false, 3300, 3300, 50, 50, 0, 10, 0}};
    m.thermal = {320000, 320000, 100, 5000, 350000, 1000};
    m.fab = {1600, 1600, 2, 100, 100, 200, 5000, 5000, 2500};
    m.files["spi.dtsi"] = result.transaction->after().dtsi;
    const EcoSeed seed{9, 6, 3};
    crate::Board board{{}, {{"spi", {5000, 5000, 2500, 0, 0}}}, 300000, 300000, 0,
                       1600, 2, 100, 100, 200, &power, &f};
    auto accepted = [&] {
        crate::Catalog c{{{"spi", eco_public_key(seed)}}, {crate::pack(m, seed)}, {{"spi", "1.0.0"}}};
        return crate::prove(c, crate::resolve(c), board).passed();
    };
    CHECK_FALSE(accepted());
    board.firmware = &result.transaction->after();
    CHECK(accepted());
    // The static bus still has exactly one driver. The MCU drives PA1 in the run phase.
    m.pads[0].driver = false;
    m.pads[1].driver = true;
    CHECK_FALSE(accepted());
}

TEST_CASE("POR contention has the same witness in the proof and in native SPICE", "[960]") {
    const auto f = fixture();
    const auto power = supply();
    CHECK_THROWS_AS(pad_states(f, power, Phase::Por), std::invalid_argument);
    const auto proof = prove(f, power);
    REQUIRE(proof.verdict == Verdict::Fail);
    REQUIRE(proof.fault == Fault::Contention);
    CHECK(proof.net == "SPI");
    CHECK(proof.pins == std::vector<SwapPad>{{"U1", "PA0"}, {"U2", "A1"}});
    REQUIRE(proof.trace.size() == 1);
    CHECK(proof.trace.front().phase == Phase::Por);
    CHECK(proof.trace.front().outputs.at(proof.pins.front()) == Drive::High);
    CHECK(proof.trace.front().outputs.at(proof.pins.back()) == Drive::Low);
    const auto run = simulate(f, power);
    REQUIRE(run.proof.fault == Fault::Contention);
    REQUIRE(run.samples.size() == 28);
    CHECK(run.samples.front().shoot_through_ma.at("SPI") > 65);
    CHECK(std::abs(run.samples.at(15).volts.at("SPI") - 1.65) < 1e-8);
    CHECK(std::abs(run.peak_ma - 66) < 1e-8);
    CHECK(run.samples.at(16).shoot_through_ma.at("SPI") == 0);
    CHECK(run == simulate(f, power, {}, {100000, 4}));
}

TEST_CASE("Reject missing, ambiguous and inconsistent source records", "[960]") {
    for (auto field :
         {&Files::svd, &Files::rust, &Files::dtsi, &Files::pcf, &Files::xdc, &Files::lpf, &Files::schematic_map}) {
        auto f = fixture();
        (f.*field).clear();
        CHECK_THROWS_AS(prove(f, supply()), std::invalid_argument);
        f = fixture();
        (f.*field) += "extra";
        CHECK_THROWS_AS(synthesize(f, supply()), std::invalid_argument);
    }
    auto f = fixture();
    SECTION("Two banks have the same ID") {
        edit(f.svd, "id=\"B\"", "id=\"A\"");
    }
    SECTION("A GPIO register is absent") {
        edit(f.svd, "<name>PA2", "<name>PA7");
    }
    SECTION("An AF is invalid") {
        edit(f.svd, "af=\"5\"", "af=\"16\"");
    }
    SECTION("Two resource tuples are identical") {
        edit(f.svd, "D3", "D2");
    }
    SECTION("The bank is absent") {
        edit(f.svd, "bank=\"A\"", "bank=\"Q\"");
    }
    SECTION("The strap is unknown") {
        edit(f.svd, "strap=\"high\"", "strap=\"x\"");
    }
    SECTION("The output is unknown") {
        edit(f.svd, "run=\"H\"", "run=\"x\"");
    }
    SECTION("The XML requests an entity") {
        f.svd = "<!DOCTYPE device>" + f.svd;
    }
    SECTION("The pin differs") {
        edit(f.rust, "PA0", "PA3");
    }
    SECTION("The firmware selects the wrong DMA") {
        edit(f.rust, "D0", "D7");
        edit(f.dtsi, "D0", "D7");
    }
    SECTION("The pinmux is stale") {
        edit(f.dtsi, "AF5", "AF6");
    }
    SECTION("The standard differs") {
        edit(f.xdc, "LVCMOS33", "LVCMOS18");
    }
    SECTION("Two commands share a PCF line") {
        edit(f.pcf, "A4\n", "A4 ");
    }
    SECTION("Two commands share an XDC line") {
        edit(f.xdc, "}]\n", "}] ");
    }
    SECTION("A quoted name has a leading space") {
        edit(f.rust, "PA3", " PA3");
    }
    SECTION("A pin crosses a PCF command boundary") {
        edit(f.pcf, "BOOT A4", "BOOT\nA4");
    }
    SECTION("An XDC command has no space before the port") {
        edit(f.xdc, "A4 [", "A4[");
    }
    SECTION("The LPF pin differs") {
        edit(f.lpf, "A1", "A2");
    }
    SECTION("The PCF pin differs") {
        edit(f.pcf, "A1", "A2");
    }
    SECTION("The map is stale") {
        edit(f.schematic_map, "SPI", "UART");
    }
    SECTION("The board is stale") {
        edit(f.pcb, "(net \"SPI\")", "(net \"UART\")");
    }
    SECTION("Another device shares the bus") {
        edit(f.pcb, "(footprint \"Bus\"",
             "(footprint \"Bus\" (property \"Reference\" \"U5\") (pad \"1\" smd rect (at 0 0) (size 1 1) (layers "
             "\"F.Cu\") (net \"SPI\"))) (footprint \"Bus\"");
    }
    CHECK_THROWS_AS(prove(f, supply()), std::invalid_argument);
}

struct Project {
    fs::path path = fs::temp_directory_path() /
                    ("kr960-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Project() { REQUIRE(fs::create_directory(path)); }
    ~Project() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

std::string contents(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
}

TEST_CASE("One reversible assignment changes all views and respects resource ownership", "[960]") {
    auto original = fixture();
    auto result = synthesize(original, supply());
    REQUIRE(result.proof.verdict == Verdict::Pass);
    REQUIRE(result.transaction);
    CHECK(result.escape_cost == 1);
    const auto& tx = *result.transaction;
    const auto& next = tx.after();
    CHECK(tx.before() == original);
    CHECK(prove(next, supply()).verdict == Verdict::Pass);
    const auto states = pad_states(next, supply(), Phase::Runtime);
    const auto& spi = states.at({"U1", "PA1"});
    CHECK(spi.net == "SPI");
    CHECK(spi.rail == "IO");
    CHECK(spi.mv == 3300);
    CHECK(spi.owner == Drive::High);
    CHECK(states.at({"U1", "PA3"}).pull_up == true);
    CHECK(next.dtsi.find("STM32_PINMUX('A', 1, AF6)>; kr,resources = \"D2\"") != std::string::npos);
    CHECK(next.rust.find("(\"PA1\", 6, [\"D2\"") != std::string::npos);
    CHECK(next.schematic_map.find("U1 PA1 SPI") != std::string::npos);
    CHECK(next.schematic_map.find("U2 A3 SPI") != std::string::npos);
    CHECK(next.xdc.find("PACKAGE_PIN A3 [get_ports {SPI}]") != std::string::npos);
    CHECK(next.lpf.find("COMP \"SPI\" SITE \"A3\"") != std::string::npos);
    CHECK(next.pcf.find("set_io SPI A3") != std::string::npos);
    const auto record = parse_swap_change_record_json(next.change);
    REQUIRE(record.accepted);
    CHECK(record.forward.moves.size() == 4);
    CHECK(record.board_sha256_before == input_sha256(original.pcb));
    CHECK(record.board_sha256_after == input_sha256(next.pcb));
    CHECK(apply_swap_direction_to_pcb_text(next.pcb, record.inverse) == original.pcb);
    const auto digest = original.sha256();
    auto live = original;
    live.rust += " ";
    auto stale = live.sha256();
    CHECK_FALSE(tx.apply(live));
    CHECK(stale == live.sha256());
    live = original;
    CHECK(tx.apply(live));
    CHECK(live.sha256() == next.sha256());
    CHECK_FALSE(tx.apply(live));
    CHECK(tx.revert(live));
    CHECK(live == original);
    CHECK(live.sha256() == digest);
    CHECK_FALSE(tx.revert(live));
    auto bad = next;
    edit(bad.change, "board_sha256_before\": \"", "board_sha256_before\": \"x");
    CHECK_THROWS_AS(prove(bad, supply()), std::invalid_argument);
    live.change = next.change;
    CHECK_THROWS_AS(prove(live, supply()), std::invalid_argument);

    Project project;
    const auto dir = project.path / "accepted";
    tx.publish(dir);
    CHECK(contents(dir / "board.kicad_pcb") == next.pcb);
    CHECK(contents(dir / "contract.json") == next.contract);
    CHECK(contents(dir / "schematic.map") == next.schematic_map);
    CHECK(contents(dir / "pins.dtsi") == next.dtsi);
    CHECK(contents(dir / "pins.rs") == next.rust);
    CHECK(contents(dir / "pins.xdc") == next.xdc);
    CHECK(contents(dir / "pins.lpf") == next.lpf);
    CHECK(contents(dir / "pins.pcf") == next.pcf);
    CHECK(contents(dir / "device.svd") == next.svd);
    CHECK(contents(dir / "change.json") == next.change);
    CHECK_THROWS_AS(tx.publish(dir), std::invalid_argument);
    CHECK_FALSE(fs::exists(project.path / "accepted.staging"));
}

TEST_CASE("Three handoffs have identical sample bits with one and four workers", "[960]") {
    const auto f = fixture();
    const auto power = supply();
    const auto solution = synthesize(f, power);
    REQUIRE(solution.transaction);
    const auto& good = solution.transaction->after();
    const auto reference = simulate(good, power);
    REQUIRE(reference.proof.verdict == Verdict::Pass);
    REQUIRE(reference.samples.size() == 28);
    REQUIRE(reference.peak_ma == 0);
    CHECK(reference.samples.at(15).volts.at("BOOT") > 3.2);
    CHECK(reference.samples.at(16).digital.phase == Phase::Bootloader);
    CHECK(reference.samples.at(20).digital.phase == Phase::Runtime);
    CHECK(reference.samples.at(20).volts.at("SPI") > 3.2);
    CHECK(reference.samples.at(24).digital.phase == Phase::Sleep);
    for (int trial = 0; trial < 3; ++trial) {
        for (unsigned n : {1u, 4u}) {
            auto another = synthesize(f, power, {100000, n});
            REQUIRE(another.transaction);
            CHECK(another.transaction->after() == good);
            CHECK(another.proof == solution.proof);
            auto run = simulate(good, power, {}, {100000, n});
            REQUIRE(run == reference);
            for (std::size_t i = 0; i < run.samples.size(); ++i) {
                const auto& sample = run.samples[i];
                for (const auto& [net, v] : sample.volts) {
                    CHECK(std::bit_cast<std::uint64_t>(v) ==
                          std::bit_cast<std::uint64_t>(reference.samples.at(i).volts.at(net)));
                    CHECK(std::bit_cast<std::uint64_t>(sample.shoot_through_ma.at(net)) == 0);
                }
            }
        }
    }
    Timing fast;
    fast.ticks[0] = 1;
    CHECK(simulate(good, power, fast).proof.fault == Fault::Strap);
    fast.quantum_ns = 0;
    CHECK_THROWS_AS(simulate(good, power, fast), std::invalid_argument);
    fast.quantum_ns = 1;
    fast.ticks[0] = 0;
    CHECK_THROWS_AS(simulate(good, power, fast), std::invalid_argument);
    const auto sampled = simulate(good, power, {}, {}, [](auto time, const Frame& expected, const Voltages& input) {
        auto pins = expected.outputs;
        if (time == 1600 && input.at("BOOT") < 2.31) pins.clear();
        return pins;
    });
    CHECK(sampled == reference);
    const auto gated = simulate(good, power, {}, {}, [](auto, const Frame& expected, const Voltages& input) {
        auto pins = expected.outputs;
        if (expected.phase == Phase::Runtime && input.at("SPI") < 2.31) pins.at({"U2", "A2"}) = Drive::Released;
        return pins;
    });
    REQUIRE(gated.proof.verdict == Verdict::Pass);
    CHECK(gated.samples.at(20).digital.outputs.at({"U2", "A2"}) == Drive::Released);
    CHECK(gated.samples.at(20).volts.at("SPI") > 3.2);
    CHECK(gated.samples.at(21).digital.outputs.at({"U2", "A2"}) == Drive::High);
    const auto unexpected =
        simulate(good, power, {}, {}, [](auto, const Frame&, const Voltages&) { return Outputs{}; });
    CHECK(unexpected.proof.fault == Fault::Model);
}

TEST_CASE("Phase and bank checks fail closed", "[960]") {
    auto power = supply();
    const auto solution = synthesize(fixture(), power);
    REQUIRE(solution.transaction);
    auto f = solution.transaction->after();
    SECTION("No bank supply") {
        edit(f.svd, "rail=\"IO\"", "rail=\"MISSING\"");
        auto p = prove(f, power);
        CHECK(p.fault == Fault::Rail);
        CHECK(p.trace.front().phase == Phase::Por);
        CHECK_FALSE(synthesize(f, power).transaction);
    }
    SECTION("Wrong bank voltage") {
        edit(f.svd, "id=\"B\" rail=\"IO\" mv=\"3300\"", "id=\"B\" rail=\"CORE\" mv=\"1800\"");
        CHECK(prove(f, power).fault == Fault::Voltage);
        CHECK(synthesize(f, power).proof.fault == Fault::Infeasible);
    }
    SECTION("An unsafe power sequence blocks the plan") {
        power.tree.rails[1].enable.clear();
        CHECK(prove(f, power).fault == Fault::PowerSequence);
        CHECK_FALSE(synthesize(f, power).transaction);
    }
    SECTION("Floating strap") {
        edit(f.svd, "<resetValue>4", "<resetValue>0");
        CHECK(prove(f, power).fault == Fault::Strap);
        CHECK_FALSE(synthesize(f, power).transaction);
    }
    SECTION("Wrong strap bias") {
        edit(f.svd, "<resetValue>4", "<resetValue>8");
        CHECK(prove(f, power).fault == Fault::Strap);
        edit(f.svd, "strap=\"high\"", "strap=\"low\"");
        CHECK(simulate(f, power).proof.verdict == Verdict::Pass);
    }
    SECTION("A driver overrides the pull") {
        edit(f.svd, "<resetValue>4", "<resetValue>5");
        CHECK(prove(f, power).fault == Fault::Strap);
    }
    SECTION("A bootloader starts before the previous owner releases UART") {
        edit(f.svd, "net=\"UART\" mv=\"3300\" boot=\"Z\" run=\"H\"",
             "net=\"UART\" mv=\"3300\" boot=\"L\" run=\"H\"");
        const auto p = prove(f, power);
        REQUIRE(p.fault == Fault::Contention);
        CHECK(p.net == "UART");
        REQUIRE(p.trace.size() == 2);
        CHECK(p.trace.back().phase == Phase::Bootloader);
        CHECK(p.trace.back().outputs.at({"U1", "PA0"}) == Drive::High);
    }
    SECTION("Two equal push-pull levels still fail") {
        edit(f.svd, "net=\"SPI\" mv=\"3300\" boot=\"Z\" run=\"Z\"", "net=\"SPI\" mv=\"3300\" boot=\"Z\" run=\"H\"");
        const auto p = prove(f, power);
        CHECK(p.fault == Fault::Contention);
        CHECK(p.trace.back().phase == Phase::Runtime);
        CHECK(simulate(f, power).peak_ma == 0);
    }
    SECTION("Sleep drives against the runtime output") {
        edit(f.svd, "net=\"SPI\" mv=\"3300\" boot=\"Z\" run=\"Z\" sleep=\"Z\"",
             "net=\"SPI\" mv=\"3300\" boot=\"Z\" run=\"Z\" sleep=\"OD\"");
        const auto p = prove(f, power);
        CHECK(p.fault == Fault::Contention);
        CHECK(p.trace.back().phase == Phase::Sleep);
    }
    SECTION("Two open drains can pull low") {
        edit(f.svd, "run=\"H\"", "run=\"OD\"");
        edit(f.svd, "net=\"SPI\" mv=\"3300\" boot=\"Z\" run=\"Z\"",
             "net=\"SPI\" mv=\"3300\" boot=\"Z\" run=\"OD\"");
        CHECK(prove(f, power).verdict == Verdict::Pass);
    }
    SECTION("Conflicting clock, timer, SERDES or DMA bindings") {
        for (const auto& token : {"clock=\"C2\"", "serdes=\"S2\""}) {
            auto bad = f;
            const std::string before = "pin=\"A2\" af=\"0\" dma=\"_\" timer=\"_\" clock=\"_\" serdes=\"_\"";
            auto after = before;
            edit(after, std::string(token).substr(0, std::string(token).find('=')) + "=\"_\"", token);
            edit(bad.svd, before, after);
            CHECK(prove(bad, power).fault == Fault::Resource);
            const auto repaired = synthesize(bad, power);
            REQUIRE(repaired.transaction);
            CHECK(repaired.escape_cost > 1);
        }
        edit(f.svd, "dma=\"D2\" timer=\"_\"", "dma=\"D2\" timer=\"T2\"");
        edit(f.dtsi, "\"D2\", \"_\"", "\"D2\", \"T2\"");
        edit(f.rust, "\"D2\", \"_\"", "\"D2\", \"T2\"");
        CHECK(prove(f, power).fault == Fault::Resource);
        auto repaired = synthesize(f, power);
        REQUIRE(repaired.transaction);
        CHECK(repaired.transaction->after().rust.find("D3") != std::string::npos);
    }
}

TEST_CASE("An exhausted proof or optimization cannot publish a partial result", "[960]") {
    auto f = fixture();
    const auto power = supply();
    const auto result = synthesize(f, power);
    REQUIRE(result.transaction);
    const auto& good = result.transaction->after();
    const auto nodes = prove(good, power).nodes;
    for (auto limit : {std::uint64_t{0}, std::uint64_t{9}, nodes - 1}) {
        CHECK(prove(good, power, {limit, 4}).verdict == Verdict::Unknown);
        CHECK(simulate(good, power, {}, {limit, 4}).proof.verdict == Verdict::Unknown);
    }
    CHECK(simulate(good, power, {}, {nodes + 10, 4}).proof.verdict == Verdict::Unknown);
    const auto incomplete = synthesize(f, power, {result.proof.nodes - 1, 4});
    CHECK(incomplete.proof.verdict == Verdict::Unknown);
    CHECK_FALSE(incomplete.transaction);
    CHECK_THROWS_AS(prove(f, power, {100, 0}), std::invalid_argument);
    edit(f.contract, "\"PA0\",\"PA1\"", "\"PA0\",\"PA2\"");
    auto constrained = synthesize(f, power);
    REQUIRE(constrained.transaction);
    CHECK(constrained.escape_cost == 9);
    edit(f.contract, "\"A1\",\"A3\"", "\"A1\",\"A2\"");
    CHECK(synthesize(f, power).proof.fault == Fault::Infeasible);
}

SwapSchematicApproval schematic(const fs::path& source, const Transaction& tx) {
    SwapSchematicApproval approval;
    approval.change_json = tx.after().change;
    approval.contract_sha256 = input_sha256(tx.before().contract);
    SchematicProjectSpec spec;
    spec.project_name = "board";
    auto& sheet = spec.root_sheet;
    sheet.file_name = "board.kicad_sch";
    sheet.uuid = uuid("root");
    for (const auto& move : parse_swap_change_record_json(approval.change_json).forward.moves)
        approval.gates[move.from] = {"/" + sheet.uuid, move.from.first, 1};
    const auto pcb = read_kicad_pcb(tx.before().pcb);
    for (const auto& device : pcb.footprints) {
        auto& lib = sheet.lib_symbols.emplace_back();
        lib.lib_id = "Test:Bus" + device.reference;
        lib.default_value = "Bus";
        lib.default_footprint = "Bus";
        auto& symbol = sheet.symbols.emplace_back();
        symbol.reference = device.reference;
        symbol.lib_id = lib.lib_id;
        symbol.value = lib.default_value;
        symbol.footprint = lib.default_footprint;
        symbol.uuid = uuid(device.reference);
        symbol.x_mm = device.reference == "U1" ? 50.8 : 152.4;
        symbol.y_mm = 25.4;
        for (const auto& pad : device.pads) {
            auto& pin = lib.pins.emplace_back();
            pin.number = pad.pad_number;
            pin.name = pad.net_name;
            pin.at_x_mm = -5.08;
            pin.at_y_mm = -2.54 * static_cast<double>(lib.pins.size());
            auto& label = sheet.global_labels.emplace_back();
            label.text = pad.net_name;
            label.x_mm = symbol.x_mm + pin.at_x_mm;
            label.y_mm = symbol.y_mm - pin.at_y_mm;
        }
    }
    std::ofstream(source / "board.kicad_pcb", std::ios::binary) << tx.before().pcb;
    for (const auto& file : generate_schematic_project(spec)) {
        std::ofstream(source / file.relative_path, std::ios::binary) << file.content;
        approval.sheet_sha256[file.relative_path] = input_sha256(file.content);
    }
    return approval;
}

TEST_CASE("KiCad checks the new schematic and all four routed buses", "[960][live960]") {
    const auto cli = krtest::find_kicad_cli();
    if (cli.empty()) {
        if (krtest::require_live_kicad()) FAIL("Install KiCad 10.0.9.");
        SKIP("KiCad is unavailable.");
    }
    const auto solution = synthesize(fixture(), supply());
    REQUIRE(solution.transaction);
    const auto& tx = *solution.transaction;
    Project project;
    const auto approval = schematic(project.path, tx);
    const auto dest = project.path / "accepted";
    const auto source = project.path / "board.kicad_pcb";
    CHECK_THROWS_AS(tx.publish_project(source, dest, approval, {}), std::invalid_argument);
    CHECK_THROWS_AS(
        tx.publish_project(source, dest, approval, [](const fs::path&) { return SwapSchematicChecks{}; }),
        std::invalid_argument);
    CHECK_FALSE(fs::exists(dest));
    CHECK_FALSE(fs::exists(project.path / "accepted.staging"));
    CHECK(contents(source) == tx.before().pcb);
    CHECK_THROWS_AS(tx.publish_project(source, dest, approval,
                                       [](const fs::path& staged) {
                                           std::ofstream(staged.parent_path() / "pins.rs", std::ios::binary)
                                               << "changed";
                                           return SwapSchematicChecks{};
                                       }),
                    std::invalid_argument);
    CHECK_FALSE(fs::exists(dest));
    const auto check = [&](const fs::path& staged, bool forward) {
        const auto& files = forward ? tx.after() : tx.before();
        REQUIRE(contents(staged) == files.pcb);
        REQUIRE(contents(staged.parent_path() / "pins.rs") == files.rust);
        const auto board = read_kicad_pcb(files.pcb);
        // Add tracks to a copy. Keep the reversible board free of tracks.
        auto routed = files.pcb;
        routed.erase(routed.rfind(')'));
        int index = 0;
        auto wire = [&](const std::string& net, const std::vector<std::string>& points) {
            for (std::size_t i = 1; i < points.size(); ++i)
                routed += "(segment (start " + points[i - 1] + ") (end " + points[i] +
                          ") (width 0.25) (layer \"F.Cu\") (net \"" + net + "\") (uuid \"" +
                          uuid("track" + std::to_string(++index)) + "\"))\n";
        };
        if (forward) {
            for (const auto& pin : board.find_footprint("U1")->pads) {
                const auto y = std::to_string(std::llround(pin.position_um.y / 1000));
                wire(pin.net_name, {"20 " + y, "30 " + y});
            }
        } else {
            wire("SPI", {"20 20", "18 20", "18 18", "32 18", "32 24", "30 24"});
            wire("UART", {"20 22", "22 20", "30 20"});
            wire("CLK", {"20 24", "22 22", "30 22"});
            wire("BOOT", {"20 26", "30 26"});
        }
        const auto prefix = (project.path / (forward ? "live" : "undo")).string();
        std::ofstream(prefix + ".kicad_pcb", std::ios::binary) << routed << ")\n";
        fs::copy_file(staged.parent_path() / "board.kicad_sch", prefix + ".kicad_sch");
        auto run = [&](const std::string& command, const std::string& ext, const std::string& output) {
            const auto cmd =
                "\"" + cli + "\" " + command + " -o \"" + prefix + output + "\" \"" + prefix + ext + "\"";
            REQUIRE(krtest::run_cmd_quiet(cmd) == 0);
            return contents(prefix + output);
        };
        const auto exported = run("sch export netlist --format kicadsexpr", ".kicad_sch", ".net");
        run("sch erc --severity-error --exit-code-violations", ".kicad_sch", ".erc");
        const auto drc = run("pcb drc --all-track-errors --severity-all --schematic-parity --format json",
                             ".kicad_pcb", ".json");
        INFO(drc);
        detail::JsonValue report;
        std::string error;
        REQUIRE(detail::StrictJsonParser(drc).parse(report, error));
        REQUIRE(report.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
        for (const auto* key : {"violations", "unconnected_items", "schematic_parity"}) {
            REQUIRE(report.obj_val.at(key).kind == detail::JsonValue::Kind::Array);
            REQUIRE(report.obj_val.at(key).arr_val.empty());
        }
        const auto netlist = parse_kicad_schematic_netlist(exported);
        REQUIRE(compare_schematic_netlist_with_board(netlist, board).matched);
        return SwapSchematicChecks{exported, true, true, true, true};
    };
    const auto inverse =
        tx.publish_project(source, dest, approval, [&](const fs::path& staged) { return check(staged, true); });
    CHECK(parse_swap_change_record_json(inverse.change_json).forward.moves ==
          parse_swap_change_record_json(tx.after().change).inverse.moves);
    CHECK(contents(dest / "board.kicad_sch") != contents(project.path / "board.kicad_sch"));
    CHECK(contents(dest / "pins.rs") == tx.after().rust);
    CHECK(contents(dest / "pins.dtsi") == tx.after().dtsi);
    CHECK(contents(dest / "pins.xdc") == tx.after().xdc);
    CHECK(contents(dest / "schematic.map") == tx.after().schematic_map);
    const auto restored = project.path / "restored";
    tx.publish_project(dest / "board.kicad_pcb", restored, inverse, [&](const fs::path& staged) {
        REQUIRE(contents(staged) == tx.before().pcb);
        REQUIRE(contents(staged.parent_path() / "board.kicad_sch") == contents(project.path / "board.kicad_sch"));
        return check(staged, false);
    });
    CHECK(contents(restored / "pins.xdc") == tx.before().xdc);
    CHECK(contents(restored / "pins.rs") == tx.before().rust);
    CHECK(contents(restored / "pins.dtsi") == tx.before().dtsi);
    CHECK(contents(restored / "schematic.map") == tx.before().schematic_map);
}
} // namespace
