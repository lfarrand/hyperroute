// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bringup_test_gen.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#ifdef KR_CP_EXPORT
#include <fstream>
#endif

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
} // namespace
