// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bringup_test_gen.hpp"
#include "kr/schematic_writer.hpp"
#include "fixtures.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <limits>

namespace {
using namespace kr::bringup;
const Contact tx{"U1", "1"}, sda{"U1", "3"}, scl{"U1", "4"};
const Contact gnd{"TP0", "1"}, sense{"TP1", "1"}, connector{"J1", "1"};
const Contact pull{"R1", "1"}, remote{"U2", "1"};
const double nan_value = std::numeric_limits<double>::quiet_NaN();

struct Example {
    Board board;
    Database db;
    std::vector<Firmware> fw;

    Example() {
        board.mcu = "U1";
        board.ground = gnd;
        board.fitted = {{"U1", "MCU-A"}, {"J1", "IN"}, {"TP0", "TP"}, {"TP1", "TP"},
                        {"U2", "Sensor"}, {"R1", "4k7"}, {"R2", "4k7"}};
        board.nets = {{"GND", {Kind::ground}}, {"VCC", {Kind::power}},
                      {"SDA", {Kind::i2c, 1000, 5000}}, {"SCL", {Kind::i2c, 1000, 5000}},
                      {"TX", {Kind::uart}}, {"RX", {Kind::uart}}, {"CLK", {Kind::clock}},
                      {"RESET", {Kind::reset}}, {"MISO", {Kind::spi}}, {"SWDIO", {Kind::swd}},
                      {"TCK", {Kind::jtag}}};
        board.pins = {{gnd, {"GND", Probe{1, 1, "F.Cu", 1}}},
                      {sense, {"VCC", Probe{3, 1, "F.Cu", 1}}},
                      {connector, {"VCC", Probe{2, 1, "F.Cu"}}},
                      {pull, {"SDA"}}, {{"R1", "2"}, {"VCC"}},
                      {{"R2", "1"}, {"SCL"}}, {{"R2", "2"}, {"VCC"}},
                      {remote, {"TX", {}, "", "UART2_RX"}},
                      {{"U2", "2"}, {"CLK", Probe{5, 6, "B.Cu"}}},
                      {{"U2", "3"}, {"RESET", Probe{6, 6, "B.Cu"}}}};
        board.rails = {{"VCC", sense, connector, 3.2, 3.3, 3.4, 3.5, 0.02, 0.1, 100, 0.05}};
        board.pulls = {{pull, {"R1", "2"}, 4700}, {{"R2", "1"}, {"R2", "2"}, 4700}};
        int n = 0;
        for (std::string signal : {"UART1_TX", "UART1_RX", "I2C1_SDA", "I2C1_SCL",
                                   "SPI1_MISO", "DEBUG_SWDIO", "JTAG_TCK"}) {
            auto port = "PA" + std::to_string(++n);
            board.pins[{"U1", std::to_string(n)}] = {signal.substr(signal.find('_') + 1),
                                                    Probe{double(n), 4, "F.Cu"}, port, signal, "VCC"};
            db["MCU-A"][port] = {{{signal, {7, {"DMA1_CH1", "DMA1_CH2"},
                                           n <= 2 ? "usart1" : n <= 4 ? "i2c1" : "spi1"}}}, 3.6, 0.3};
        }
        fw = {{"pins.dts", "// active pins\nuart1-tx-gpios = <&gpioa 1 GPIO_ACTIVE_HIGH>;\n"},
              {"pins.dtsi", "uart1-rx-gpios = <&gpioa 2 GPIO_ACTIVE_HIGH>;"},
              {"part.ioc", "PA3.Signal=I2C1_SDA"}, {"board.h", "#define I2C1_SCL_PIN PA4"},
              {"pinmux.c", "PINMUX(SPI1_MISO, PA5, AF7, DMA1_CH1);"},
              {"sdkconfig", "CONFIG_DEBUG_SWDIO_PIN=\"PA6\"\nCONFIG_JTAG_TCK_PIN=PA7"}};
    }

    Report report() const { return analyse(board, db, fw); }
    Guide guide() const { return generate(board, db, fw); }
};

std::vector<std::string> codes(const Report& report) {
    std::vector<std::string> result;
    for (const auto& f : report.findings) result.push_back(f.code);
    return result;
}

void blocked(const Example& e) {
    auto g = e.guide();
    CHECK_FALSE(g.refusals.empty());
    CHECK(g.steps.empty());
    CHECK(g.markdown.empty());
    CHECK(g.json.empty());
    CHECK(g.python.empty());
}

TEST_CASE("CP reads six local pin formats and resolves every power and smoke probe") {
    Example e;
    auto r = e.report();
    REQUIRE(codes(r).empty());
    REQUIRE(r.verified.size() == 7);
    REQUIRE(r.checklist.size() == 1);
    CHECK(r.checklist.front().ground.contact == gnd);
    CHECK(r.checklist.front().sense.contact == sense);
    CHECK(r.checklist.front().bounds.limit_a == 0.1);
    CHECK(r.patches.empty());
    auto g = e.guide();
    REQUIRE(g.refusals.empty());
    REQUIRE(g.steps.size() == 14);
    CHECK(g.steps[0].stage == Stage::continuity);
    CHECK(g.steps[1].stage == Stage::resistance);
    CHECK(g.steps[2].stage == Stage::ramp);
    CHECK(g.steps[3].stage == Stage::voltage);
    CHECK(g.steps[4].stage == Stage::ripple);
    CHECK(g.steps[5].stage == Stage::clock);
    CHECK(g.steps[6].stage == Stage::reset);
    CHECK(g.steps.back().stage == Stage::bus);
    for (const auto& step : g.steps) {
        const auto& pin = e.board.pins.at(step.at.contact);
        REQUIRE(pin.accessible);
        CHECK(pin.net == step.at.net);
        CHECK(pin.accessible->x_mm == step.at.probe.x_mm);
        CHECK(pin.accessible->y_mm == step.at.probe.y_mm);
        CHECK(pin.accessible->layer == step.at.probe.layer);
    }
    for (auto signal : {"UART1_TX", "SPI1_MISO", "I2C1_SDA", "DEBUG_SWDIO", "JTAG_TCK"})
        CHECK(g.json.find(signal) != std::string::npos);
    CHECK(g.json == e.guide().json);
    CHECK(g.markdown == e.guide().markdown);
    CHECK(g.markdown.find("hyperroute://pin/TP1/1") != std::string::npos);
}

TEST_CASE("CP never guesses an MCU mapping or approves unknown firmware syntax") {
    Example e;
    SECTION("missing part") { e.db.clear(); }
    SECTION("missing port") { e.db.at("MCU-A").erase("PA1"); }
    SECTION("missing function") { e.db.at("MCU-A").at("PA1").functions.clear(); }
    SECTION("blank configuration") { e.fw[0].text.clear(); }
    SECTION("missing configuration") { e.fw.clear(); }
    SECTION("unresolved macro") { e.fw[0].text += "unknown-gpios = <&gpioa PIN MASK>;"; }
    SECTION("bad controller") { e.fw[0].text = "uart1-tx-gpios = <&io 1 GPIO_ACTIVE_HIGH>;"; }
    SECTION("bad AF") { e.fw[4].text = "PINMUX(SPI1_MISO, PA5, AF16);"; }
    SECTION("unknown DMA") { e.fw[4].text = "PINMUX(SPI1_MISO, PA5, AF7, DMA2_CH4);"; }
    SECTION("missing delimiter") { e.fw[2].text = "PA3.Signal I2C1_SDA"; }
    SECTION("malformed assignment") { e.fw[2].text = "PA3.Signal==I2C1_SDA"; }
    SECTION("unknown flag") { e.fw[4].text = "PINMUX(SPI1_MISO, PA5, AF7, X);"; }
    SECTION("inactive file") { e.fw[3].file = "board.h.old"; }
    auto r = e.report();
    REQUIRE_FALSE(r.findings.empty());
    CHECK(r.findings.front().severity == Severity::unassessed);
    CHECK(r.patches.empty());
    CHECK(std::none_of(r.verified.begin(), r.verified.end(), [](const auto& a) { return a.port == "PA5"; }));
    blocked(e);
}

TEST_CASE("CP produces cited drift and exact new-file patches only for indexed targets") {
    Example e;
    e.board.pins.at(tx).active_low = true;
    e.board.pins.at(tx).bias = Pull::up;
    e.fw[0].text = "\n\nuart1-tx-gpios = <&gpiob 5 (GPIO_ACTIVE_HIGH | GPIO_PULL_DOWN)>;";
    auto r = e.report();
    REQUIRE(codes(r) == std::vector<std::string>{"pinmux.function", "firmware.pin",
                                                "firmware.polarity", "firmware.bias"});
    for (const auto& f : r.findings) {
        CHECK(f.contact == tx);
        CHECK(f.net == "TX");
        CHECK(f.source.file == "pins.dts");
        CHECK(f.source.line == 3);
        CHECK(f.severity == Severity::error);
    }
    REQUIRE(r.patches.size() == 2);
    CHECK(r.patches[0].snippet.find("STM32_PINMUX('A', 1, AF7)") != std::string::npos);
    CHECK(r.patches[0].snippet.find("GPIO_ACTIVE_LOW | GPIO_PULL_UP") != std::string::npos);
    CHECK(r.patches[1].snippet == "#pragma once\n#define UART1_TX_PIN PA1\n#define UART1_TX_AF 7\n"
                                  "#define UART1_TX_ACTIVE_LOW 1\n#define UART1_TX_BIAS PULL_UP\n");
    for (const auto& patch : r.patches) {
        CHECK(patch.diff.starts_with("--- /dev/null\n+++ b/" + patch.file + "\n@@ -0,0 +1,"));
        CHECK(patch.diff.find("PB5") == std::string::npos);
    }
#ifdef KR_CP_EXPORT
    std::ofstream("fix.patch", std::ios::binary) << r.patches[0].diff << r.patches[1].diff;
#endif
    blocked(e);
    e.db.clear();
    CHECK(e.report().patches.empty());
}

TEST_CASE("CP preserves grouped Zephyr pins and requires an indexed peripheral for patches") {
    Example e;
    e.fw.erase(e.fw.begin());
    e.fw.front().text = " pinctrl-0 = <&uart1_tx_pa1 &uart1_rx_pa2>; \r\n";
    REQUIRE(e.report().findings.empty());
    e.fw.front().text = "pinctrl-0 = <&uart1_tx_pb5 &uart1_rx_pa2>;";
    auto r = e.report();
    REQUIRE(r.patches.size() == 2);
    CHECK(r.patches[0].snippet.find("&usart1 {\n    pinctrl-0 = <&hr_uart1_rx &hr_uart1_tx>;") !=
          std::string::npos);
    e.db.at("MCU-A").at("PA1").functions.at("UART1_TX").stm32_peripheral.clear();
    CHECK(e.report().patches.empty());
    CHECK(codes(e.report()).back() == "binding.unassessed");
    for (auto line : {"pinctrl-0 = <&uart1_tx_p>;", "pinctrl-0 = <>;", "pinctrl-0 = <&uart1_tx_pa1",
                      "pinctrl-0 ! <&uart1_tx_pa1>;", "uart1-tx-gpios <&gpioa 1>;"}) {
        e.fw.front().text = line;
        CHECK(e.report().verified.empty());
    }
}

TEST_CASE("CP fails closed on incomplete flags, invalid clamp data and duplicate pull evidence") {
    Example e;
    SECTION("implicit defaults cannot satisfy required flags") {
        e.board.pins.at(sda).active_low = true;
        e.board.pins.at(sda).bias = Pull::up;
        auto r = e.report();
        REQUIRE(codes(r) == std::vector<std::string>{"firmware.polarity", "firmware.bias"});
        REQUIRE(r.patches.size() == 2);
        CHECK(r.patches.front().snippet.find("drive-open-drain;") != std::string::npos);
    }
    SECTION("invalid clamp") {
        e.db.at("MCU-A").at("PA1").clamp_above_supply_v = nan_value;
        CHECK(codes(e.report()) == std::vector<std::string>{"voltage.unassessed"});
    }
    SECTION("duplicate pull") {
        e.board.pulls.push_back(e.board.pulls.front());
        CHECK(codes(e.report()) == std::vector<std::string>{"pull.unassessed"});
    }
    blocked(e);
}

TEST_CASE("CP separates DMA, alternate function and physical pad conflicts") {
    Example e;
    SECTION("exclusive DMA") {
        e.fw[3].text += " AF7 DMA1_CH1";
        auto r = e.report();
        REQUIRE(codes(r) == std::vector<std::string>{"dma.collision"});
        CHECK(r.findings[0].detail == "DMA1_CH1 / I2C1_SCL");
        CHECK(r.verified.size() == 5);
    }
    SECTION("same pad") {
        e.fw[1].text = "uart1-rx-gpios = <&gpioa 1 GPIO_ACTIVE_HIGH>;";
        REQUIRE(codes(e.report()) == std::vector<std::string>{"pinmux.collision", "pinmux.function",
                                                              "firmware.pin"});
    }
    SECTION("bad AF") {
        e.fw[4].text = "PINMUX(SPI1_MISO, PA5, AF2);";
        REQUIRE(codes(e.report()) == std::vector<std::string>{"pinmux.function"});
        REQUIRE(e.report().patches.size() == 2);
    }
    SECTION("duplicate firmware") {
        e.fw.push_back(e.fw.back());
        CHECK(e.report().verified.size() == 5);
    }
    SECTION("ambiguous board") { e.board.pins.at(tx).port = "PA2"; }
    blocked(e);
}

TEST_CASE("CP flags swap polarity and fitted pull impedance at the actual MCU pin") {
    Example e;
    SECTION("UART TX to TX") { e.board.pins.at(remote).signal = "UART2_TX"; }
    SECTION("UART RX to RX") { e.board.pins.at(remote).net = "RX"; }
    SECTION("clock to data") { e.board.pins.at(remote) = {"SCL", {}, "", "I2C2_SDA"}; }
    SECTION("data to clock") { e.board.pins.at(remote) = {"SDA", {}, "", "I2C2_SCL"}; }
    REQUIRE(codes(e.report()) == std::vector<std::string>{"serial.swap"});
    e.board.pins.at(remote).signal.clear();
    e.board.pulls.clear();
    REQUIRE(codes(e.report()) == std::vector<std::string>{"i2c.missing_pull", "i2c.missing_pull"});
    e.board.fitted["R3"] = "1k5";
    e.board.pins[{"R3", "1"}] = {"SDA"};
    e.board.pins[{"R3", "2"}] = {"VCC"};
    e.board.pulls = {{pull, {"R1", "2"}, 1500}, {{"R3", "1"}, {"R3", "2"}, 1500}};
    auto r = e.report();
    REQUIRE(codes(r) == std::vector<std::string>{"i2c.impedance", "i2c.missing_pull"});
    CHECK(r.findings[0].severity == Severity::warning);
    CHECK(r.findings[0].contact == sda);
    CHECK(r.findings[1].contact == scl);
    e.board.nets["SDA"].min_pull_ohms = 0;
    CHECK(codes(e.report()).front() == "i2c.unassessed");
    e.board.pulls.front().ohms = nan_value;
    CHECK(codes(e.report()).front() == "pull.unassessed");
}

void second_rail(Board& b) {
    b.nets["VIN"] = {Kind::power};
    b.fitted["J2"] = "IN";
    const Contact input{"J2", "1"};
    b.pins[input] = {"VIN", Probe{7, 1, "B.Cu"}};
    b.rails.push_back({"VIN", input, input, 4.9, 5, 5.1, 5.2, 0.05, 0.2, 200, 0.08});
}

TEST_CASE("CP distinguishes supply-relative clamps, fixed limits, isolation and strap levels") {
    Example e;
    auto& b = e.board;
    second_rail(b);
    b.rails.front().switchable = true;
    b.pins.at(remote).supply = "VIN";
    b.pins.at(remote).drives_high = true;
    auto& pad = e.db.at("MCU-A").at("PA1");
    pad.strap_high = false;
    REQUIRE(codes(e.report()) == std::vector<std::string>{"voltage.overdrive", "backpower.clamp",
                                                          "boot.strap"});
    b.pins.at(tx).isolated_when_off = true;
    REQUIRE(codes(e.report()) == std::vector<std::string>{"voltage.overdrive", "boot.strap"});
    pad.max_v = 5.5;
    pad.clamp_above_supply_v.reset();
    pad.strap_high = true;
    CHECK(e.report().findings.empty());
    b.pins.at(remote).drives_low_at_boot = true;
    REQUIRE(codes(e.report()) == std::vector<std::string>{"boot.strap"});
    b.pins.at(remote).supply.clear();
    CHECK(codes(e.report()).front() == "voltage.unassessed");
    pad.max_v = 0;
    CHECK(codes(e.report()).front() == "voltage.unassessed");
    b.pins.at({"R1", "2"}).net = "VIN";
    auto r = e.report();
    CHECK(r.findings.back().code == "backpower.clamp");
    CHECK(r.findings.back().contact == sda);
    b.pins.at({"R1", "2"}).net = "GND";
    CHECK(codes(e.report()).back() == "i2c.missing_pull");
}

TEST_CASE("CP refuses a partial guide and any script for invalid or stale physical evidence") {
    Example e;
    auto& b = e.board;
    auto& rail = b.rails.front();
    SECTION("missing test point") { b.pins.erase(sense); }
    SECTION("wrong net") { rail.sense = gnd; }
    SECTION("empty input") { rail.input.reset(); }
    SECTION("missing input") { b.pins.erase(connector); }
    SECTION("unfitted") { b.fitted.erase("TP1"); }
    SECTION("non-finite") { b.pins.at(sense).accessible->x_mm = nan_value; }
    SECTION("buried") { b.pins.at(gnd).accessible->layer = "In1.Cu"; }
    SECTION("no ground") { b.pins.erase(gnd); }
    SECTION("no pin") { b.pins.at(tx).accessible.reset(); }
    SECTION("no rail") { b.rails.clear(); }
    SECTION("duplicate rail") { b.rails.push_back(rail); }
    SECTION("one invalid among two") { second_rail(b); b.rails.back().limit_a = 0; }
    SECTION("undefined rail") { b.nets["AUX"] = {Kind::power}; }
    SECTION("ghost rail") { rail.net = "NOT_PRESENT"; }
    SECTION("zero limit") { rail.initial_a = 0; }
    SECTION("reversed current") { rail.initial_a = 1; }
    SECTION("nonfinite voltage") { rail.nominal_v = nan_value; }
    SECTION("invalid trip") { rail.ovp_v = rail.max_v; }
    SECTION("invalid window") { rail.min_v = 4; }
    SECTION("invalid ripple") { rail.max_ripple_v = -1; }
    SECTION("invalid ohms") { rail.min_ground_ohms = 0; }
    SECTION("unverified bus") { b.pins.at(tx).signal.clear(); e.fw.erase(e.fw.begin()); }
    blocked(e);
}

TEST_CASE("CP script guards every enable with explicit current limit, OVP and readbacks") {
    Example e;
    second_rail(e.board);
    auto& b = e.board;
    const std::string ref = "TP'\"\\\n](/bad)";
    b.fitted[ref] = "TP";
    b.pins[{ref, "1"}] = b.pins.at(sense);
    b.rails.front().sense = {ref, "1"};
    auto guide = e.guide();
    REQUIRE(guide.refusals.empty());
    const auto& s = guide.python;
    auto on = s.find("psu.write('OUTP ON')");
    REQUIRE(on != std::string::npos);
    CHECK(s.find("OUTP ON", on + 12) == std::string::npos);
    CHECK(s.find("psu.write(f'CURR {start}')") < on);
    CHECK(s.find("psu.write(f'VOLT:PROT {ovp}')") < on);
    CHECK(s.find("readback failed") < on);
    CHECK(s.find("stack.callback(psu.write, 'OUTP OFF')") != std::string::npos);
    CHECK(s.find("--simulate") != std::string::npos);
    CHECK(s.find(ref) == std::string::npos);
    CHECK(guide.markdown.find("%27%22%5C%0A") != std::string::npos);
    CHECK(guide.json.find("\\\"") != std::string::npos);
    CHECK(s == e.guide().python);
#ifdef KR_CP_EXPORT
    std::ofstream("bench.py", std::ios::binary) << s;
    Example multi;
    second_rail(multi.board);
    multi.board.rails[1].requires_rail = "VCC";
    std::ofstream("sequence.py", std::ios::binary) << multi.guide().python;
    std::ofstream("guide.json", std::ios::binary) << guide.json;
#endif
}

Layout layout() {
    Layout l;
    l.outline = {{0, 0}, {10, 0}, {10, 10}, {0, 10}};
    l.complete = true;
    l.copper = {{"TX", "F.Cu", {4, 5}, {6, 5}, 0.2}};
    return l;
}

TEST_CASE("CP counts only physical pogo access and proposes clearance-checked connected copper") {
    Example e;
    auto l = layout();
    l.obstacles = {{{1, 3}, {3, 7}, ""}, {{5, 4}, {9, 6}, "B.Cu"}};
    l.copper.push_back({"RX", "F.Cu", {7, 4}, {7, 6}, 0.5});
    auto a = audit(e.board, l);
    REQUIRE(a.geometry_valid);
    REQUIRE(a.covered.size() == 2);
    CHECK(a.covered.at("GND").contact == gnd);
    CHECK(a.uncovered.size() == 9);
    CHECK(a.fraction() == 2.0 / 11);
    REQUIRE(a.proposals.size() == 2);
    const auto& p = a.proposals.back();
    CHECK(p.site.net == "TX");
    CHECK(p.diameter_mm == 1);
    CHECK(p.site.layer == "F.Cu");
    CHECK(p.site.centre.y_mm == 5);
    CHECK(p.margin_mm >= 0);
    CHECK(p.site.centre.x_mm >= 3.75);
    CHECK(p.site.centre.x_mm <= 6);
    auto q = a.proposals.front().site.centre;
    CHECK(std::hypot(q.x_mm - p.site.centre.x_mm, q.y_mm - 5) >= l.pitch_mm);
    l.copper.pop_back();
    l.copper[0].start = l.copper[0].end = {5, 5};
    auto single = audit(e.board, l);
    REQUIRE(single.proposals.size() == 1);
    CHECK(single.proposals[0].margin_mm == 1.25);
    l.pitch_mm = 2.54;
    CHECK(audit(e.board, l).covered.size() == 1);
    e.board.pins.at(gnd).accessible->x_mm = -2;
    CHECK_FALSE(audit(e.board, l).covered.contains("GND"));
    CHECK(audit({}, {}).fraction() == 0);
}

TEST_CASE("CP rejects edge, concavity, courtyard, copper and fixture pitch violations") {
    Example e;
    auto l = layout();
    SECTION("edge") { l.copper[0].start = l.copper[0].end = {0.99, 4}; }
    SECTION("outside cut-in") {
        l.outline = {{0, 0}, {10, 0}, {10, 10}, {7, 10}, {7, 2}, {3, 2}, {3, 10}, {0, 10}};
    }
    SECTION("courtyard") { l.obstacles = {{{3, 4}, {7, 6}, "F.Cu"}}; }
    SECTION("opposing copper") { l.copper.push_back({"VCC", "F.Cu", {3, 5.8}, {7, 5.8}, 0.2}); }
    SECTION("pitch") { l.copper[0].start = l.copper[0].end = {3, 2.26}; }
    SECTION("no inventory") { l.complete = false; }
    SECTION("bad obstacle") { l.obstacles = {{{4, 4}, {3, 5}, ""}}; }
    SECTION("bad trace") { l.copper[0].width_mm = nan_value; }
    SECTION("bad outline") { l.outline.front().x_mm = nan_value; }
    SECTION("bad probe") { e.board.pins.at(gnd).accessible->pogo_diameter_mm = nan_value; }
    CHECK(audit(e.board, l).proposals.empty());
}

TEST_CASE("822 checks all six formats and repairs the source files", "[item822]") {
    Example e;
    e.fw = {{"app/pins.dts", "// keep\n  uart1-tx-gpios = <&gpiob 1>; // TX\n"},
            {"pins.dtsi", "uart1-rx-gpios = <&gpiob 2>;"},
            {"part.ioc", "PB3.Signal=I2C1_SDA"},
            {"board.h", "#pragma once\n#define I2C1_SCL_PIN PB4\n"},
            {"pinmux.c", "PINMUX(SPI1_MISO, PB5, AF4, DMA1_CH1);"},
            {"sdkconfig", "CONFIG_DEBUG_SWDIO_PIN=\"PB6\"\nCONFIG_JTAG_TCK_PIN=PB7"}};
    auto& pads = e.db.at("MCU-A");
    for (int i = 1; i <= 7; ++i) pads["PB" + std::to_string(i)] = pads.at("PA" + std::to_string(i));
    e.board.pins.at(tx).bias = Pull::up;
    e.board.pins.at(tx).active_low = true;
    const auto result = e.report();
    REQUIRE(result.status() == Status::error);
    REQUIRE(result.updates.size() == e.fw.size());
    CHECK(result.checklist.empty());
    CHECK(result.steps.empty());
    CHECK(result.updates.at(0).diff ==
          "--- a/app/pins.dts\n+++ b/app/pins.dts\n@@ -1,2 +1,2 @@\n // keep\n"
          "-  uart1-tx-gpios = <&gpiob 1>; // TX\n"
          "+  uart1-tx-gpios = <&gpioa 1 (GPIO_ACTIVE_LOW | GPIO_PULL_UP)>; // TX\n");
    CHECK(result.updates.at(3).diff ==
          "--- a/board.h\n+++ b/board.h\n@@ -1,2 +1,2 @@\n #pragma once\n"
          "-#define I2C1_SCL_PIN PB4\n+#define I2C1_SCL_PIN PA4\n");
    CHECK(result.updates.at(4).snippet == "PINMUX(SPI1_MISO, PA5, AF7, DMA1_CH1);");
    CHECK(result.updates.at(4).diff.find("\\ No newline at end of file") != std::string::npos);
    for (std::size_t i = 0; i < e.fw.size(); ++i) {
        const auto& patch = result.updates[i];
        auto& source = e.fw[i];
        REQUIRE(patch.file == source.file);
        CHECK(std::ranges::count_if(result.findings, [&](const Finding& f) {
            return f.code == "firmware.pin" && f.source.file == source.file;
        }) == (i == 5 ? 2 : 1));
#ifdef KR_CP_EXPORT
        std::ofstream("source" + std::to_string(i), std::ios::binary) << source.text;
        std::ofstream("change" + std::to_string(i), std::ios::binary) << patch.diff;
        std::ofstream("target" + std::to_string(i), std::ios::binary) << patch.snippet;
#endif
        source.text = patch.snippet;
    }
    auto fixed = e.report();
    CHECK(fixed.status() == Status::verified);
    CHECK(fixed.findings.empty());
    CHECK(fixed.verified.size() == 7);
    CHECK(fixed.updates.empty());
    CHECK(fixed.patches.empty());
}

TEST_CASE("822 rejects malformed records and reports a missing index key", "[item822]") {
    Example e;
    for (Firmware bad : std::vector<Firmware>{
             {"board.h", "#define I2C1_SCL_PIN = PA4"},
             {"board.h", "#define I2C1_SCL_PIN PA4;"},
             {"myboard.h", "#define I2C1_SCL_PIN PA4"},
             {"//host/board.h", "#define I2C1_SCL_PIN PA4"},
             {"../board.h", "#define I2C1_SCL_PIN PA4"},
             {"board.h", std::string("#define I2C1_SCL_PIN PA4") + '\0'},
             {"pinmux.c", "PINMUX(I2C1_SCL, PA4,);"},
             {"pinmux.c", "PINMUX(I2C1_SCL PA4);"},
             {"pinmux.c", "PINMUX(I2C1_SCL, PA4 AF7);"},
             {"pinmux.c", "PINMUX(I2C1_SCL, PA4, AF07);"},
             {"pins.dts", "i2c1-scl-gpios = <&gpioa 4 ()>;"},
             {"pins.dts", "i2c1-scl-gpios = <&gpioa 4 AF7>;"},
             {"pins.dts", "i2c1-scl-gpios = <&gpioa 4 GPIO_AF7>;"},
             {"pins.dts", "i2c1-scl-gpios = <&gpioa 4 (GPIO_ACTIVE_LOW>;"},
             {"pins.dts", "i2c1-scl-gpios = <&gpioa 4 GPIO_ACTIVE_LOW |>;"},
             {"pins.dtsi", "pinctrl-0 = <&i2c1_scl_pa4;>;"},
             {"part.ioc", "PA4.Signal=I2C1_SCL=AF7"},
             {"sdkconfig", "CONFIG_I2C1_SCL_PIN=\"PA4"}}) {
        CAPTURE(bad.file, bad.text);
        e.fw[3] = bad;
        auto r = e.report();
        REQUIRE(r.status() == Status::unassessed);
        CHECK(r.findings.front().source.file == bad.file);
        CHECK(r.verified.empty());
        CHECK(r.steps.empty());
        CHECK(r.updates.empty());
    }
    e.board.pins.at(tx).port.clear();
    CHECK(e.report().findings.front().code == "pinmux.unassessed");
    e.board.pins.at(tx).port = "PA1";
    e.board.fitted["U1"] = "UNKNOWN";
    auto r = e.report();
    REQUIRE(r.status() == Status::unassessed);
    REQUIRE(codes(r) == std::vector<std::string>{"mcu.unassessed"});
    CHECK(r.findings.front().source.file == "pinmux:UNKNOWN");
    CHECK(r.verified.empty());
    CHECK(r.patches.empty());
}

TEST_CASE("822 binds a Zephyr group to the indexed controller", "[item822]") {
    Example e;
    e.fw.erase(e.fw.begin());
    auto& file = e.fw.front();
    file = {"bus.overlay", "&usart1 {\n    pinctrl-0 = <&uart1_tx_pa1 &uart1_rx_pa2>;\n"
                           "    pinctrl-names = \"default\";\n};\n"};
    CHECK(e.report().findings.empty());
    const auto correct = file.text;
    file.text.replace(file.text.find("pa1"), 3, "pb9");
    CHECK(e.report().updates.empty());
    e.db.at("MCU-A").at("PA1").functions.at("UART1_TX").zephyr_label = "uart1_tx_pa1";
    auto changed = e.report();
    REQUIRE(changed.updates.size() == 1);
    CHECK(changed.updates.front().snippet == correct);
    file.text = changed.updates.front().snippet;
    CHECK(e.report().findings.empty());
    file.text.erase(file.text.size() - 3);
    CHECK(e.report().status() == Status::unassessed);
    file.text = "&usart2 {\n    pinctrl-0 = <&uart1_tx_pa1 &uart1_rx_pa2>;\n};";
    CHECK(e.report().findings.front().code == "binding.unassessed");
}

TEST_CASE("822 checks SPI pairs, boot pulls and open-drain reset", "[item822]") {
    Example e;
    auto& b = e.board;
    b.pins.at(remote) = {"MISO", {}, "", "MOSI"};
    CHECK(codes(e.report()) == std::vector<std::string>{"serial.swap"});
    b.pins.at(remote).signal = "SPI2_MISO";
    e.db.at("MCU-A").at("PA3").strap_high = false;
    CHECK(codes(e.report()) == std::vector<std::string>{"boot.strap"});
    e.db.at("MCU-A").at("PA3").strap_high = true;
    b.pins.at(tx).net = "RESET";
    CHECK(codes(e.report()) == std::vector<std::string>{"open_drain.missing_pull"});
    b.nets.at("RESET") = {Kind::other, 0, 0, true};
    CHECK(codes(e.report()) == std::vector<std::string>{"open_drain.missing_pull"});
    b.fitted["R3"] = "10k";
    b.pins[{"R3", "1"}] = {"RESET"};
    b.pins[{"R3", "2"}] = {"VCC"};
    b.pulls.push_back({{"R3", "1"}, {"R3", "2"}, 10000});
    CHECK(e.report().findings.empty());
}

TEST_CASE("822 binds Item 792 to the fitted pins and checks the supply order", "[item822]") {
    namespace bp = kr::backpower;
    Example e;
    auto& b = e.board;
    second_rail(b);
    std::ranges::reverse(b.rails);
    b.pins.at(remote).drives_high = true;
    b.pins.at(remote).supply = "VIN";
    REQUIRE(codes(e.report()) == std::vector<std::string>{"voltage.overdrive", "backpower.clamp"});
    b.pins.at(remote).drives_high = false;
    bp::Line line;
    line.net = "SDA";
    line.pins = {{"U1.3", "Test pin curve", bp::Rating::supply_relative, .3, 1e-14, .025865}};
    line.pull = bp::Pull::always_on;
    line.vil_v = .9;
    line.pull_ohm = 4700;
    b.off_states = {{"sleep", "VCC", 3, .3, 20e6, {}, {line}}};
    auto r = e.report();
    REQUIRE(r.off_states == bp::audit(b.off_states));
    REQUIRE(r.off_states.at(0).assessed);
    CHECK(r.off_states[0].por_margin_v < 0);
    REQUIRE(codes(r) == std::vector<std::string>{"backpower.abs_max_exceeded",
                                                 "backpower.reset_hold_prevented"});
    CHECK(r.findings[0].contact == sda);
    CHECK(r.findings[1].contact == sense);
    CHECK(r.steps.empty());
    auto& state = b.off_states.front();
    state.lines.front().isolated = true;
    CHECK(e.report().findings.empty());
    state.lines.front().pins.front().datasheet.clear();
    CHECK(e.report().status() == Status::unassessed);
    state.lines.front().net = "SCL";
    CHECK(codes(e.report()) == std::vector<std::string>{"backpower.unassessed"});
    CHECK(e.report().off_states.empty());
}

TEST_CASE("822 requires all resistance checks before the first supply step", "[item822]") {
    Example e;
    second_rail(e.board);
    auto& rails = e.board.rails;
    rails[1].requires_rail = "VCC";
    auto r = e.report();
    REQUIRE(r.steps.size() == 6);
    CHECK(r.steps[0].instruction.find("100 ohms to [TP0.pin1]") != std::string::npos);
    CHECK(r.steps[1].action == PowerAction::resistance);
    CHECK(r.steps[2].action == PowerAction::supply);
    CHECK(r.steps[2].instruction.find("0.02 A") != std::string::npos);
    CHECK(r.steps[2].at.citation() == "[J1.pin1]");
    CHECK(r.steps[3].action == PowerAction::measure);
    CHECK(r.steps[3].at.citation() == "[TP1.pin1]");
    CHECK(r.steps[3].instruction.find("3.2 to 3.4 V") != std::string::npos);
    CHECK(r.steps[4].rail == 1);
    CHECK(r.steps[5].at.probe.layer == "B.Cu");
    CHECK(r.steps[5].at.probe.x_mm == 7);
    CHECK(r.checklist[1].bounds.limit_a == .2);
    rails[1].input.reset();
    CHECK(e.report().steps.size() == 5);
    rails[0].requires_rail = "VIN";
    CHECK(codes(e.report()) == std::vector<std::string>{"power.sequence"});
    CHECK(e.report().steps.empty());
}

TEST_CASE("822 checks the local schematic and DSN and cites the actual pad", "[item822]") {
    namespace fs = std::filesystem;
    auto dir = fs::temp_directory_path() / ("kr822-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};
    kr::SchematicProjectSpec spec;
    spec.project_name = "test";
    auto& sheet = spec.root_sheet;
    auto part = [&](std::string ref, std::string value, double x, std::string a, std::string z) {
        kr::SchematicSymbol symbol;
        symbol.reference = ref;
        symbol.value = value;
        symbol.x_mm = x;
        symbol.y_mm = 50.8;
        symbol.lib_id = "Device:R";
        if (ref == "U1") {
            auto lib = *kr::builtin_schematic_lib_symbol("Device:R");
            lib.lib_id = symbol.lib_id = "Test:MCU";
            lib.pins[0].name = "PA1";
            lib.pins[1].name = "PA2";
            lib.pins[0].electrical_type = "open_collector";
            sheet.lib_symbols.push_back(lib);
        }
        sheet.symbols.push_back(symbol);
        sheet.global_labels.push_back({a, "passive", x, 50.8 - 3.81, 0, 1.27, "left", {}});
        sheet.global_labels.push_back({z, "passive", x, 50.8 + 3.81, 0, 1.27, "left", {}});
    };
    part("U1", "MCU-A", 50.8, "TX", "RX");
    part("J1", "IN", 76.2, "VCC", "GND");
    part("R1", "4k7", 101.6, "TX", "VCC");
    krtest::BoardSpec pcb;
    pcb.comps = {{"SMD2", "U1", 3000, 4000}, {"THT2", "J1", 12000, 3000},
                 {"SMD2", "R1", 6000, 6000}};
    pcb.nets = {{"TX", {"U1-1", "R1-1"}}, {"RX", {"U1-2"}},
                {"VCC", {"J1-1", "R1-2"}}, {"GND", {"J1-2"}}};
    Project project{dir, sheet.file_name, "test.dsn", {}, {"board.h"}};
    auto write = [&](const std::string& name, const std::string& bytes) {
        std::ofstream out(dir / name, std::ios::binary);
        REQUIRE((out << bytes).good());
    };
    write(project.root_sheet, kr::generate_schematic_project(spec).front().content);
    write(project.pcb_dsn, krtest::make_dsn(pcb));
    write("board.h", "#define UART1_TX_PIN PA1\n#define UART1_RX_PIN PA2\n");
    Example e;
    auto& b = e.board;
    b.ground = {"J1", "2"};
    b.pins = {{tx, {"TX", {}, "PA1", "UART1_TX", "VCC"}},
              {{"U1", "2"}, {"RX", {}, "PA2", "UART1_RX", "VCC"}},
              {connector, {"VCC", Probe{0, 0, "B.Cu"}}}, {b.ground, {"GND", Probe{0, 0, "F.Cu"}}}};
    b.rails.front().sense = connector;
    auto run = [&] { return analyse_project(project, b, e.db); };
    auto r = run();
    INFO((r.findings.empty() ? "" : r.findings.front().code + " " + r.findings.front().detail));
    REQUIRE(r.findings.empty());
    REQUIRE(r.steps.size() == 3);
    const auto& at = r.steps.at(1).at;
    CHECK(at.citation() == "[J1.pin1]");
    CHECK(at.probe.pad_index == 2);
    CHECK(at.probe.x_mm == 9.46);
    CHECK(at.probe.y_mm == 3);
    CHECK(at.probe.layer == "B.Cu");
    SECTION("wrong chip") {
        b.fitted.at("U1") = "MCU-B";
        CHECK(codes(run()) == std::vector<std::string>{"schematic.part"});
    }
    SECTION("schematic name") {
        b.pins.at(tx).port = "PA7";
        CHECK(codes(run()) == std::vector<std::string>{"schematic.port"});
    }
    SECTION("schematic net") {
        b.pins.at(tx).net = "RX";
        CHECK(codes(run()) == std::vector<std::string>{"schematic.net"});
    }
    SECTION("incomplete intent") {
        b.pins.erase(tx);
        CHECK(codes(run()) == std::vector<std::string>{"schematic.missing"});
    }
    SECTION("PCB net") {
        pcb.nets.front().name = "OTHER";
        write(project.pcb_dsn, krtest::make_dsn(pcb));
        CHECK(codes(run()) == std::vector<std::string>{"pcb.net"});
    }
    SECTION("probe layer") {
        b.pins.at(connector).accessible->layer = "In1.Cu";
        CHECK(codes(run()) == std::vector<std::string>{"pcb.layer"});
    }
    SECTION("unavailable file") {
        project.child_sheets.push_back("missing.kicad_sch");
        CHECK(run().status() == Status::unassessed);
    }
    SECTION("malformed DSN") {
        write(project.pcb_dsn, "(pcb");
        CHECK(codes(run()) == std::vector<std::string>{"project.unassessed"});
    }
    SECTION("binary input") {
        write("board.h", std::string("test") + '\0');
        CHECK(codes(run()) == std::vector<std::string>{"project.unassessed"});
    }
    SECTION("invalid file names") {
        for (const auto* name : {"../board.h", "//host/board.h", "https://host/pins.dts", "absent.dts"}) {
            project.firmware = {name};
            auto missing = run();
            REQUIRE(missing.status() == Status::unassessed);
            CHECK(missing.findings.at(0).source.file == name);
            CHECK(missing.steps.empty());
        }
    }
}

TEST_CASE("822 gives the same evidence with one and four callers", "[item822]") {
    auto replay = [] {
        Example e;
        std::string text;
        for (const auto& s : e.report().steps)
            text += s.at.citation() + " " + s.at.probe.layer + " " + s.instruction + "\n";
        e.fw[0].text = "uart1-tx-gpios = <&gpiob 9>;";
        auto r = e.report();
        for (const auto& f : r.findings) text += f.code + " " + f.detail + "\n";
        for (const auto& p : r.patches) text += p.diff;
        for (const auto& p : r.updates) text += p.diff;
        return text;
    };
    const auto serial = replay();
    REQUIRE_FALSE(serial.empty());
    for (int n = 0; n < 3; ++n) {
        CHECK(replay() == serial);
        std::vector<std::future<std::string>> runs;
        for (int i = 0; i < 4; ++i) runs.push_back(std::async(std::launch::async, replay));
        for (auto& run : runs) CHECK(run.get() == serial);
    }
#ifdef KR_CP_EXPORT
    std::ofstream("item822.txt", std::ios::binary) << serial;
#endif
}

TEST_CASE("828 resolves the board view from the finished schematic and PCB", "[item828]") {
    Example e;
    auto& b = e.board;
    b.ground = {"J1", "2"};
    const Contact rx{"U1", "2"};
    b.pins = {{tx, {"TX", Probe{0, 0, "F.Cu"}, "PA1", "UART1_TX", "VCC"}},
              {rx, {"RX", Probe{0, 0, "F.Cu"}, "PA2", "UART1_RX", "VCC"}},
              {connector, {"VCC", Probe{0, 0, "B.Cu"}}}, {b.ground, {"GND", Probe{0, 0, "B.Cu"}}}};
    b.rails.front().sense = connector;
    b.fitted = {{"U1", "MCU-A"}, {"J1", "IN"}};
    b.nets = {{"VCC", {Kind::power}}, {"GND", {Kind::ground}},
              {"TX", {Kind::uart}}, {"RX", {Kind::uart}}};
    kr::SchematicProjectSpec spec;
    spec.project_name = "test";
    auto& sheet = spec.root_sheet;
    auto lib = *kr::builtin_schematic_lib_symbol("Device:R");
    lib.lib_id = "Test:MCU";
    lib.pins[0].name = "PA1";
    lib.pins[1].name = "PA2";
    sheet.lib_symbols.push_back(lib);
    for (const auto& [ref, value] : b.fitted) {
        kr::SchematicSymbol symbol;
        symbol.reference = ref;
        symbol.value = value;
        const bool mcu = ref == "U1";
        const double x = mcu ? 50.8 : 76.2;
        symbol.x_mm = x;
        symbol.y_mm = 50.8;
        symbol.lib_id = mcu ? "Test:MCU" : "Device:R";
        sheet.symbols.push_back(symbol);
        sheet.global_labels.push_back({mcu ? "TX" : "VCC", "passive", x, 50.8 - 3.81, 0, 1.27, "left", {}});
        sheet.global_labels.push_back({mcu ? "RX" : "GND", "passive", x, 50.8 + 3.81, 0, 1.27, "left", {}});
    }
    BenchProject project;
    project.root_sheet = sheet.file_name;
    project.sheets[sheet.file_name] = kr::generate_schematic_project(spec).front().content;
    project.firmware = {{"board.h", "#define UART1_TX_PIN PA1\n#define UART1_RX_PIN PA2\n"}};
    project.pcb = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 24 12) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "MCU" (layer "F.Cu") (at 4 5 90)
  (property "Reference" "U1") (property "Value" "MCU-A")
  (pad "1" smd rect (at 1 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "TX"))
  (pad "2" smd rect (at -1 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "RX")))
 (footprint "IN" (layer "B.Cu") (at 21 6)
  (property "Reference" "J1") (property "Value" "IN")
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "B.Cu" "B.Mask") (net "VCC"))
  (pad "2" smd circle (at -3 0) (size 1 1) (layers "B.Cu" "B.Mask") (net "GND")))))";
    auto run = [&] { return generate_project(project, b, e.db); };
    auto guide = run();
    INFO((guide.refusals.empty() ? "" : guide.refusals[0]));
    REQUIRE(guide.refusals.empty());
    REQUIRE(guide.steps.size() == 7);
    const auto pcb = kr::read_kicad_pcb(project.pcb);
    for (std::size_t i = 0; i < guide.steps.size(); ++i) {
        const auto& a = guide.steps[i].at;
        const auto& pin = pcb.find_footprint(a.contact.ref)->pads.at(std::stoul(a.contact.pin) - 1);
        CHECK(pin.net_name == a.net);
        CHECK(pin.on_layer(a.probe.layer));
        CHECK(a.probe.x_mm == pin.position_um.x / 1000);
        CHECK(a.probe.y_mm == pin.position_um.y / 1000);
        CHECK(a.probe.pad_index.has_value());
        auto id = "probe" + std::to_string(i);
        CHECK(guide.html.find("href='#" + id + "'") != std::string::npos);
        CHECK(guide.html.find("id='" + id + "'") != std::string::npos);
    }
    CHECK(guide.html.find(".probe:target") != std::string::npos);
    CHECK(guide.html.find("cx='21' cy='6'") != std::string::npos);
    auto replay = [&] {
        auto g = run();
        return g.html + g.markdown + g.json + g.python;
    };
    const auto serial = replay();
    for (int i = 0; i < 3; ++i) {
        CHECK(replay() == serial);
        std::vector<std::future<std::string>> jobs;
        for (int j = 0; j < 4; ++j) jobs.push_back(std::async(std::launch::async, replay));
        for (auto& job : jobs) CHECK(job.get() == serial);
    }
#ifdef KR_CP_EXPORT
    std::ofstream("guide.html", std::ios::binary) << guide.html;
    std::ofstream("native.py", std::ios::binary) << guide.python;
    std::ofstream("replay", std::ios::binary) << serial;
#endif
    SECTION("Missing pin") { project.pcb.replace(project.pcb.find("pad \"1\""), 7, "pad \"9\""); }
    SECTION("Missing connector") { project.pcb.replace(project.pcb.find("J1"), 2, "J9"); }
    SECTION("Missing test point") { b.rails.front().sense = {"TP99", "1"}; }
    SECTION("Missing rating") { b.rails.front().ovp_v = 0; }
    SECTION("Wrong voltage") { b.rails.front().nominal_v = 12; }
    SECTION("Covered pad") { project.pcb.replace(project.pcb.find("B.Mask"), 6, "B.Paste"); }
    SECTION("Wrong net") { project.pcb.replace(project.pcb.find("VCC"), 3, "GND"); }
    SECTION("Unfitted connector") { project.pcb.insert(project.pcb.find("(at 21"), "(attr dnp) "); }
    SECTION("Unknown BOM part") { b.fitted["U1"] = "MCU-B"; }
    SECTION("Missing sheet") { project.sheets.clear(); }
    SECTION("Stale pinout") { project.firmware.front().text.clear(); }
    auto failed = run();
    REQUIRE_FALSE(failed.refusals.empty());
    CHECK(failed.html.empty());
    CHECK(failed.steps.empty());
    CHECK(failed.python.empty());
}
} // namespace
