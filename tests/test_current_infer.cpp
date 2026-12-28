// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
// Include every public header in include/kr/*.hpp to verify zero ODR / symbol collisions.
#include "kr/board.hpp"
#include "kr/cli.hpp"
#include "kr/current_infer.hpp"
#include "kr/current_sizing.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/via_spans.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

InferCircuitPin make_pin(const std::string& ref, const std::string& pad,
                         const std::string& net, Vec2 pos = {0.0, 0.0},
                         InferPinRole role = InferPinRole::Unknown,
                         const std::string& pin_name = "") {
    InferCircuitPin p;
    p.part_ref = ref;
    p.pad_number = pad;
    p.net_name = net;
    p.position_um = pos;
    p.role = role;
    p.pin_name = pin_name;
    return p;
}

// ---------------------------------------------------------------------------
// Reference-design Fixture 1:
//   USB-C 5V (J1 3A) -> Fuse F1 (2A) -> AMS1117-3.3 LDO (U1 1A, Iq=5mA) ->
//   +3V3 -> TP_3V3 -> MCU U2 (250mA max / 80mA typ) + R_LED (220R) + D1 (LED Vf=2.0V)
//           + R_PU1 (10k) + R_PU2 (10k) + C1 (100nF)
// ---------------------------------------------------------------------------
InferCircuitBoard make_fixture1_usb_ldo(double fuse_rating_a = 2.0, double mcu_max_a = 0.25) {
    InferCircuitBoard b;
    b.name = "fixture1_usb_c_ldo";

    InferCircuitPart j1;
    j1.ref = "J1";
    j1.value = "USB_C_Receptacle";
    j1.kind = InferPartKind::Connector;
    j1.ratings.pin_i_max_a = 3.0;
    j1.pins = {
        make_pin("J1", "1", "VBUS", {0.0, 0.0}, InferPinRole::PowerOut, "VBUS"),
        make_pin("J1", "2", "GND", {0.0, 2000.0}, InferPinRole::Ground, "GND"),
    };
    b.parts.push_back(j1);

    InferCircuitPart f1;
    f1.ref = "F1";
    f1.value = "2A";
    f1.kind = InferPartKind::Fuse;
    f1.ratings.i_rating_a = fuse_rating_a;
    f1.ratings.resistance_ohm = 0.030;
    f1.pins = {
        make_pin("F1", "1", "VBUS", {5000.0, 0.0}),
        make_pin("F1", "2", "V5_FUSED", {7000.0, 0.0}),
    };
    b.parts.push_back(f1);

    InferCircuitPart u1;
    u1.ref = "U1";
    u1.value = "AMS1117-3.3";
    u1.kind = InferPartKind::LinearRegulator;
    u1.ratings.i_limit_a = 1.0;
    u1.ratings.i_quiescent_a = 0.005;
    u1.ratings.dropout_v = 1.1;
    u1.pins = {
        make_pin("U1", "1", "GND", {12000.0, 2000.0}, InferPinRole::Ground, "GND"),
        make_pin("U1", "2", "+3V3", {14000.0, 0.0}, InferPinRole::PowerOut, "VOUT"),
        make_pin("U1", "3", "V5_FUSED", {12000.0, 0.0}, InferPinRole::PowerIn, "VIN"),
    };
    b.parts.push_back(u1);

    InferCircuitPart tp;
    tp.ref = "TP1";
    tp.value = "TP_3V3_TRUNK";
    tp.kind = InferPartKind::TestPoint;
    tp.pins = {
        make_pin("TP1", "1", "+3V3", {18000.0, 0.0}),
    };
    b.parts.push_back(tp);

    InferCircuitPart u2;
    u2.ref = "U2";
    u2.value = "STM32G0";
    u2.kind = InferPartKind::Ic;
    u2.ratings.i_supply_max_a = mcu_max_a;
    u2.ratings.i_supply_typical_a = 0.08;
    u2.pins = {
        make_pin("U2", "1", "+3V3", {25000.0, 0.0}, InferPinRole::PowerIn, "VDD"),
        make_pin("U2", "2", "GND", {25000.0, 2000.0}, InferPinRole::Ground, "VSS"),
        make_pin("U2", "3", "I2C_SDA", {25000.0, 4000.0}, InferPinRole::Signal, "SDA"),
        make_pin("U2", "4", "I2C_SCL", {25000.0, 6000.0}, InferPinRole::Signal, "SCL"),
    };
    b.parts.push_back(u2);

    InferCircuitPart r_led;
    r_led.ref = "R1";
    r_led.value = "220R";
    r_led.kind = InferPartKind::Resistor;
    r_led.pins = {
        make_pin("R1", "1", "+3V3", {22000.0, 5000.0}),
        make_pin("R1", "2", "LED_A", {24000.0, 5000.0}),
    };
    b.parts.push_back(r_led);

    InferCircuitPart d1;
    d1.ref = "D1";
    d1.value = "LED_GREEN";
    d1.kind = InferPartKind::Led;
    d1.ratings.v_f_v = 2.0;
    d1.ratings.i_max_a = 0.020;
    d1.pins = {
        make_pin("D1", "1", "LED_A", {26000.0, 5000.0}, InferPinRole::Anode, "A"),
        make_pin("D1", "2", "GND", {28000.0, 5000.0}, InferPinRole::Cathode, "K"),
    };
    b.parts.push_back(d1);

    InferCircuitPart r_pu1;
    r_pu1.ref = "R2";
    r_pu1.value = "10k";
    r_pu1.kind = InferPartKind::Resistor;
    r_pu1.pins = {
        make_pin("R2", "1", "+3V3", {22000.0, -4000.0}),
        make_pin("R2", "2", "I2C_SDA", {24000.0, -4000.0}),
    };
    b.parts.push_back(r_pu1);

    InferCircuitPart r_pu2;
    r_pu2.ref = "R3";
    r_pu2.value = "10k";
    r_pu2.kind = InferPartKind::Resistor;
    r_pu2.pins = {
        make_pin("R3", "1", "+3V3", {22000.0, -7000.0}),
        make_pin("R3", "2", "I2C_SCL", {24000.0, -7000.0}),
    };
    b.parts.push_back(r_pu2);

    InferCircuitPart c1;
    c1.ref = "C1";
    c1.value = "100nF";
    c1.kind = InferPartKind::Capacitor;
    c1.pins = {
        make_pin("C1", "1", "+3V3", {18000.0, 3000.0}),
        make_pin("C1", "2", "GND", {18000.0, 5000.0}),
    };
    b.parts.push_back(c1);

    // Explicit star-from-trunk tree on +3V3 so trunk vs each tap is directly testable.
    InferCircuitNet n3v3;
    n3v3.name = "+3V3";
    n3v3.explicit_tree = {
        {"+3V3", "U1", "2", "TP1", "1"},
        {"+3V3", "TP1", "1", "U2", "1"},
        {"+3V3", "TP1", "1", "R1", "1"},
        {"+3V3", "TP1", "1", "R2", "1"},
        {"+3V3", "TP1", "1", "R3", "1"},
        {"+3V3", "TP1", "1", "C1", "1"},
    };
    b.nets.push_back(n3v3);

    InferCircuitNet ngnd;
    ngnd.name = "GND";
    ngnd.explicit_tree = {
        {"GND", "J1", "2", "U1", "1"},
        {"GND", "U1", "1", "C1", "2"},
        {"GND", "C1", "2", "U2", "2"},
        {"GND", "C1", "2", "D1", "2"},
    };
    b.nets.push_back(ngnd);

    return b;
}

// ---------------------------------------------------------------------------
// Reference-design Fixture 2:
//   12V (J1 5A) -> TPS54302-class sync buck (Vref=0.596V, R1=100k, R2=22.1k -> 3.29274V,
//   eta=0.90, i_limit=3.0A) -> SW -> L1 (4.7uH, Isat=3.5A, DCR=40mOhm) ->
//   VOUT_BUCK -> TP_BUS -> U2 (2.0A) + U3 (0.5A) + U4 (0.5A) + R1 (FB top)
// ---------------------------------------------------------------------------
InferCircuitBoard make_fixture2_sync_buck() {
    InferCircuitBoard b;
    b.name = "fixture2_tps54302_buck";

    InferCircuitPart j1;
    j1.ref = "J1";
    j1.value = "PWR_12V";
    j1.kind = InferPartKind::Connector;
    j1.ratings.pin_i_max_a = 5.0;
    j1.pins = {
        make_pin("J1", "1", "+12V", {0.0, 0.0}, InferPinRole::PowerOut, "VIN"),
        make_pin("J1", "2", "GND", {0.0, 2000.0}, InferPinRole::Ground, "GND"),
    };
    b.parts.push_back(j1);

    InferCircuitPart u1;
    u1.ref = "U1";
    u1.value = "TPS54302";
    u1.kind = InferPartKind::SwitchingRegulator;
    u1.ratings.is_switching = true;
    u1.ratings.v_ref_v = 0.596;
    u1.ratings.i_limit_a = 3.0;
    u1.ratings.efficiency = 0.90;
    u1.pins = {
        make_pin("U1", "1", "GND", {10000.0, 2000.0}, InferPinRole::Ground, "GND"),
        make_pin("U1", "2", "SW", {12000.0, 0.0}, InferPinRole::SwitchNode, "SW"),
        make_pin("U1", "3", "+12V", {10000.0, 0.0}, InferPinRole::PowerIn, "VIN"),
        make_pin("U1", "4", "FB", {12000.0, 2000.0}, InferPinRole::Feedback, "FB"),
    };
    b.parts.push_back(u1);

    InferCircuitPart l1;
    l1.ref = "L1";
    l1.value = "4.7uH";
    l1.kind = InferPartKind::Inductor;
    l1.ratings.i_sat_a = 3.5;
    l1.ratings.dcr_ohm = 0.040;
    l1.pins = {
        make_pin("L1", "1", "SW", {15000.0, 0.0}),
        make_pin("L1", "2", "VOUT_BUCK", {18000.0, 0.0}),
    };
    b.parts.push_back(l1);

    InferCircuitPart r1;
    r1.ref = "R1";
    r1.value = "100k";
    r1.kind = InferPartKind::Resistor;
    r1.pins = {
        make_pin("R1", "1", "VOUT_BUCK", {18000.0, 3000.0}),
        make_pin("R1", "2", "FB", {15000.0, 3000.0}),
    };
    b.parts.push_back(r1);

    InferCircuitPart r2;
    r2.ref = "R2";
    r2.value = "22.1k";
    r2.kind = InferPartKind::Resistor;
    r2.pins = {
        make_pin("R2", "1", "FB", {15000.0, 5000.0}),
        make_pin("R2", "2", "GND", {15000.0, 7000.0}),
    };
    b.parts.push_back(r2);

    InferCircuitPart tp;
    tp.ref = "TP1";
    tp.value = "TP_BUCK_BUS";
    tp.kind = InferPartKind::TestPoint;
    tp.pins = {
        make_pin("TP1", "1", "VOUT_BUCK", {22000.0, 0.0}),
    };
    b.parts.push_back(tp);

    InferCircuitPart tp_gnd;
    tp_gnd.ref = "TP2";
    tp_gnd.value = "TP_GND_BUS";
    tp_gnd.kind = InferPartKind::TestPoint;
    tp_gnd.pins = {
        make_pin("TP2", "1", "GND", {22000.0, 2000.0}),
    };
    b.parts.push_back(tp_gnd);

    InferCircuitPart u2;
    u2.ref = "U2";
    u2.value = "FPGA_CORE";
    u2.kind = InferPartKind::Ic;
    u2.ratings.i_supply_max_a = 2.0;
    u2.ratings.i_supply_typical_a = 1.2;
    u2.pins = {
        make_pin("U2", "1", "VOUT_BUCK", {30000.0, 0.0}, InferPinRole::PowerIn, "VDD"),
        make_pin("U2", "2", "GND", {30000.0, 2000.0}, InferPinRole::Ground, "GND"),
    };
    b.parts.push_back(u2);

    InferCircuitPart u3;
    u3.ref = "U3";
    u3.value = "PHY_IC";
    u3.kind = InferPartKind::Ic;
    u3.ratings.i_supply_max_a = 0.5;
    u3.ratings.i_supply_typical_a = 0.3;
    u3.pins = {
        make_pin("U3", "1", "VOUT_BUCK", {30000.0, 6000.0}, InferPinRole::PowerIn, "VDD"),
        make_pin("U3", "2", "GND", {30000.0, 8000.0}, InferPinRole::Ground, "GND"),
    };
    b.parts.push_back(u3);

    InferCircuitPart u4;
    u4.ref = "U4";
    u4.value = "FLASH_IC";
    u4.kind = InferPartKind::Ic;
    u4.ratings.i_supply_max_a = 0.5;
    u4.ratings.i_supply_typical_a = 0.2;
    u4.pins = {
        make_pin("U4", "1", "VOUT_BUCK", {30000.0, -6000.0}, InferPinRole::PowerIn, "VDD"),
        make_pin("U4", "2", "GND", {30000.0, -4000.0}, InferPinRole::Ground, "GND"),
    };
    b.parts.push_back(u4);

    InferCircuitNet nout;
    nout.name = "VOUT_BUCK";
    nout.explicit_tree = {
        {"VOUT_BUCK", "L1", "2", "TP1", "1"},
        {"VOUT_BUCK", "TP1", "1", "U2", "1"},
        {"VOUT_BUCK", "TP1", "1", "U3", "1"},
        {"VOUT_BUCK", "TP1", "1", "U4", "1"},
        {"VOUT_BUCK", "TP1", "1", "R1", "1"},
    };
    b.nets.push_back(nout);

    InferCircuitNet ngnd;
    ngnd.name = "GND";
    ngnd.explicit_tree = {
        {"GND", "J1", "2", "U1", "1"},
        {"GND", "U1", "1", "TP2", "1"},
        {"GND", "TP2", "1", "U2", "2"},
        {"GND", "TP2", "1", "U3", "2"},
        {"GND", "TP2", "1", "U4", "2"},
        {"GND", "TP2", "1", "R2", "2"},
    };
    b.nets.push_back(ngnd);

    return b;
}

// ---------------------------------------------------------------------------
// Reference-design Fixture 3:
//   24V (J1 5A) -> R1 shunt (50 mOhm, V_sense = 100 mV -> 2.0 A limiter) ->
//   SHUNT_OUT -> Q1 MOSFET (Rds_on = 25 mOhm, Imax = 10 A) -> LOAD_SW ->
//   R2 heater (8 ohm -> 3.0 A uncapped, capped to 2.0 A by shunt!) -> GND
// ---------------------------------------------------------------------------
InferCircuitBoard make_fixture3_current_sense_heater() {
    InferCircuitBoard b;
    b.name = "fixture3_shunt_mosfet_heater";

    InferCircuitPart j1;
    j1.ref = "J1";
    j1.value = "PWR_24V";
    j1.kind = InferPartKind::Connector;
    j1.ratings.pin_i_max_a = 5.0;
    j1.pins = {
        make_pin("J1", "1", "+24V", {0.0, 0.0}, InferPinRole::PowerOut, "24V"),
        make_pin("J1", "2", "GND", {0.0, 2000.0}, InferPinRole::Ground, "GND"),
    };
    b.parts.push_back(j1);

    InferCircuitPart r_shunt;
    r_shunt.ref = "R1";
    r_shunt.value = "0.05R";
    r_shunt.kind = InferPartKind::Resistor;
    r_shunt.ratings.v_sense_threshold_v = 0.100;  // 100 mV / 50 mOhm = 2.0 A
    r_shunt.pins = {
        make_pin("R1", "1", "+24V", {5000.0, 0.0}),
        make_pin("R1", "2", "SHUNT_OUT", {8000.0, 0.0}),
    };
    b.parts.push_back(r_shunt);

    InferCircuitPart q1;
    q1.ref = "Q1";
    q1.value = "SI2302";
    q1.kind = InferPartKind::Mosfet;
    q1.ratings.rds_on_ohm = 0.025;
    q1.ratings.i_max_a = 10.0;
    q1.pins = {
        make_pin("Q1", "1", "CTRL_GATE", {12000.0, 3000.0}, InferPinRole::Gate, "G"),
        make_pin("Q1", "2", "SHUNT_OUT", {12000.0, 0.0}, InferPinRole::Drain, "D"),
        make_pin("Q1", "3", "LOAD_SW", {15000.0, 0.0}, InferPinRole::Source, "S"),
    };
    b.parts.push_back(q1);

    InferCircuitPart r_heater;
    r_heater.ref = "R2";
    r_heater.value = "8R";
    r_heater.kind = InferPartKind::Resistor;
    r_heater.pins = {
        make_pin("R2", "1", "LOAD_SW", {20000.0, 0.0}),
        make_pin("R2", "2", "GND", {20000.0, 2000.0}),
    };
    b.parts.push_back(r_heater);

    return b;
}

// ---------------------------------------------------------------------------
// Reference-design Fixture 4:
//   Missing-data / pure-signal board (no ratings, no power rails, rejected signal names)
// ---------------------------------------------------------------------------
InferCircuitBoard make_fixture4_missing_data() {
    InferCircuitBoard b;
    b.name = "fixture4_missing_data_signal_only";

    InferCircuitPart u1;
    u1.ref = "U1";
    u1.value = "GENERIC_MCU";
    u1.pins = {
        make_pin("U1", "1", "5V_EN", {0.0, 0.0}),
        make_pin("U1", "2", "3V3_PG", {0.0, 1000.0}),
        make_pin("U1", "3", "VBUS_SENSE", {0.0, 2000.0}),
        make_pin("U1", "4", "12V_FAULT", {0.0, 3000.0}),
    };
    b.parts.push_back(u1);

    InferCircuitPart r1;
    r1.ref = "R1";
    r1.value = "10k";
    r1.pins = {
        make_pin("R1", "1", "5V_EN", {5000.0, 0.0}),
        make_pin("R1", "2", "3V3_PG", {7000.0, 0.0}),
    };
    b.parts.push_back(r1);

    InferCircuitPart j1;
    j1.ref = "J1";
    j1.value = "Conn_01x04";
    j1.pins = {
        make_pin("J1", "1", "5V_EN", {12000.0, 0.0}),
        make_pin("J1", "2", "3V3_PG", {12000.0, 1000.0}),
        make_pin("J1", "3", "VBUS_SENSE", {12000.0, 2000.0}),
        make_pin("J1", "4", "12V_FAULT", {12000.0, 3000.0}),
    };
    b.parts.push_back(j1);

    return b;
}

}  // namespace

// ---------------------------------------------------------------------------
// Test 1: Passive value parsers, fixed regulator parser, and enum names
// ---------------------------------------------------------------------------

TEST_CASE("current_infer: passive and fixed-regulator value parsers", "[current_infer]") {
    REQUIRE(parse_resistance_ohm("10k").value() == Approx(10000.0));
    REQUIRE(parse_resistance_ohm("2.2k").value() == Approx(2200.0));
    REQUIRE(parse_resistance_ohm("22.1k").value() == Approx(22100.0));
    REQUIRE(parse_resistance_ohm("4k7").value() == Approx(4700.0));
    REQUIRE(parse_resistance_ohm("4R7").value() == Approx(4.7));
    REQUIRE(parse_resistance_ohm("0R05").value() == Approx(0.05));
    REQUIRE(parse_resistance_ohm("0.05R").value() == Approx(0.05));
    REQUIRE(parse_resistance_ohm("100mR").value() == Approx(0.1));
    REQUIRE(parse_resistance_ohm("40mOhm").value() == Approx(0.04));
    REQUIRE(parse_resistance_ohm("50 mOhm").value() == Approx(0.05));
    REQUIRE(parse_resistance_ohm("100\xCE\xA9").value() == Approx(100.0));
    REQUIRE(parse_resistance_ohm("100\xE2\x84\xA6").value() == Approx(100.0));
    REQUIRE(parse_resistance_ohm("10MOhm").value() == Approx(10e6));
    REQUIRE(parse_resistance_ohm("2M2").value() == Approx(2.2e6));
    REQUIRE(parse_resistance_ohm("1M").value() == Approx(1e6));
    REQUIRE(parse_resistance_ohm("500uR").value() == Approx(5e-4));
    REQUIRE(parse_resistance_ohm("1G").value() == Approx(1e9));
    REQUIRE(parse_resistance_ohm("470").value() == Approx(470.0));
    REQUIRE(parse_resistance_ohm("10k 1% 0603").value() == Approx(10000.0));

    CHECK_FALSE(parse_resistance_ohm("").has_value());
    CHECK_FALSE(parse_resistance_ohm("10uF").has_value());
    CHECK_FALSE(parse_resistance_ohm("4.7uH").has_value());
    CHECK_FALSE(parse_resistance_ohm("3.3V").has_value());
    CHECK_FALSE(parse_resistance_ohm("STM32F4").has_value());
    CHECK_FALSE(parse_resistance_ohm("0R").has_value());

    REQUIRE(parse_inductance_h("4.7uH").value() == Approx(4.7e-6));
    REQUIRE(parse_inductance_h("4.7\xC2\xB5" "H").value() == Approx(4.7e-6));
    REQUIRE(parse_inductance_h("10\xCE\xBC" "H").value() == Approx(10e-6));
    REQUIRE(parse_inductance_h("220nH").value() == Approx(220e-9));
    REQUIRE(parse_inductance_h("1.5mH").value() == Approx(1.5e-3));
    REQUIRE(parse_inductance_h("100pH").value() == Approx(100e-12));
    REQUIRE(parse_inductance_h("1H").value() == Approx(1.0));
    CHECK_FALSE(parse_inductance_h("10k").has_value());
    CHECK_FALSE(parse_inductance_h("100nF").has_value());
    CHECK_FALSE(parse_inductance_h("").has_value());

    REQUIRE(parse_capacitance_f("100nF").value() == Approx(100e-9));
    REQUIRE(parse_capacitance_f("10uF").value() == Approx(10e-6));
    REQUIRE(parse_capacitance_f("4.7\xC2\xB5" "F").value() == Approx(4.7e-6));
    REQUIRE(parse_capacitance_f("22pF").value() == Approx(22e-12));
    REQUIRE(parse_capacitance_f("1mF").value() == Approx(1e-3));
    REQUIRE(parse_capacitance_f("1F").value() == Approx(1.0));
    CHECK_FALSE(parse_capacitance_f("4.7uH").has_value());
    CHECK_FALSE(parse_capacitance_f("10k").has_value());
    CHECK_FALSE(parse_capacitance_f("").has_value());

    REQUIRE(parse_fixed_regulator_voltage_v("AMS1117-3.3").value() == Approx(3.3));
    REQUIRE(parse_fixed_regulator_voltage_v("TPS7A05-1.8").value() == Approx(1.8));
    REQUIRE(parse_fixed_regulator_voltage_v("MIC5219-3.3YM5").value() == Approx(3.3));
    REQUIRE(parse_fixed_regulator_voltage_v("LM1117-3V3").value() == Approx(3.3));
    REQUIRE(parse_fixed_regulator_voltage_v("LD1117S33").value() == Approx(3.3));
    REQUIRE(parse_fixed_regulator_voltage_v("LM7805").value() == Approx(5.0));
    REQUIRE(parse_fixed_regulator_voltage_v("LM7812").value() == Approx(12.0));
    REQUIRE(parse_fixed_regulator_voltage_v("LM7905").value() == Approx(-5.0));
    REQUIRE(parse_fixed_regulator_voltage_v("L7833").value() == Approx(3.3));
    CHECK_FALSE(parse_fixed_regulator_voltage_v("AMS1117-ADJ").has_value());
    CHECK_FALSE(parse_fixed_regulator_voltage_v("TPS54302").has_value());
    CHECK_FALSE(parse_fixed_regulator_voltage_v("").has_value());

    // Enum name helpers.
    CHECK(std::string(infer_part_kind_name(InferPartKind::LinearRegulator)) == "linear_regulator");
    CHECK(std::string(infer_part_kind_name(InferPartKind::SwitchingRegulator)) == "switching_regulator");
    CHECK(std::string(infer_part_kind_name(InferPartKind::FerriteBead)) == "ferrite_bead");
    CHECK(std::string(infer_part_kind_name(InferPartKind::Mosfet)) == "mosfet");
    CHECK(std::string(infer_part_kind_name(InferPartKind::Bjt)) == "bjt");
    CHECK(std::string(infer_part_kind_name(InferPartKind::Diode)) == "diode");
    CHECK(std::string(infer_part_kind_name(InferPartKind::Unknown)) == "unknown");
    CHECK(std::string(infer_pin_role_name(InferPinRole::SwitchNode)) == "switch_node");
    CHECK(std::string(infer_pin_role_name(InferPinRole::Feedback)) == "feedback");
    CHECK(std::string(infer_pin_role_name(InferPinRole::SensePos)) == "sense_pos");
    CHECK(std::string(infer_pin_role_name(InferPinRole::SenseNeg)) == "sense_neg");
    CHECK(std::string(infer_voltage_source_name(InferVoltageSource::FeedbackDivider)) == "feedback_divider");
    CHECK(std::string(infer_voltage_source_name(InferVoltageSource::RegulatorFixed)) == "regulator_fixed");
    CHECK(std::string(infer_voltage_source_name(InferVoltageSource::UserSupplied)) == "user_supplied");
    CHECK(std::string(infer_pad_current_role_name(InferPadCurrentRole::SeriesPassThrough)) == "series_pass_through");
    CHECK(std::string(infer_pad_current_role_name(InferPadCurrentRole::GroundReturn)) == "ground_return");
    CHECK(std::string(infer_confidence_kind_name(InferConfidenceKind::UpperBound)) == "upper_bound");
    CHECK(std::string(infer_confidence_kind_name(InferConfidenceKind::UserOverride)) == "user_override");
}

// ---------------------------------------------------------------------------
// Test 2: Rail-name voltage convention parser (positive + strict signal rejection)
// ---------------------------------------------------------------------------

TEST_CASE("current_infer: rail name parser accepts rails and rejects signal nets", "[current_infer]") {
    const std::vector<std::pair<std::string, double>> valid_rails = {
        {"+3V3", 3.3},
        {"3V3", 3.3},
        {"3.3V", 3.3},
        {"+5V", 5.0},
        {"5V0", 5.0},
        {"VBUS", 5.0},
        {"+12V", 12.0},
        {"+24V", 24.0},
        {"+1V8", 1.8},
        {"+1V2", 1.2},
        {"VDD_3V3", 3.3},
        {"V3P3", 3.3},
        {"3P3V", 3.3},
        {"-12V", -12.0},
        {"/Power/+3V3", 3.3},
        {"GND", 0.0},
        {"AGND", 0.0},
        {"DGND", 0.0},
        {"VSS", 0.0},
    };
    for (const auto& [name, expected] : valid_rails) {
        auto est = parse_rail_name_voltage(name);
        INFO("net=" << name << " deriv=" << est.derivation);
        REQUIRE(est.source == InferVoltageSource::RailNameConvention);
        REQUIRE(est.voltage_v.has_value());
        CHECK(*est.voltage_v == Approx(expected).margin(1e-9));
        CHECK(est.is_ground == (expected == 0.0));
    }

    const std::vector<std::string> rejected_signals = {
        "5V_EN",
        "3V3_PG",
        "VBUS_SENSE",
        "12V_FAULT",
        "3V3_PGOOD",
        "5V_FB",
        "12V_MON",
        "3V3_CLK",
        "5V_ALERT",
        "Net-(R1-Pad1)",
        "unconnected-(U1-Pad4)",
        "NC",
        "SPI_MOSI",
        "",
    };
    for (const auto& name : rejected_signals) {
        auto est = parse_rail_name_voltage(name);
        INFO("signal net=" << name << " deriv=" << est.derivation);
        CHECK(est.source == InferVoltageSource::Unknown);
        CHECK_FALSE(est.voltage_v.has_value());
    }
}

// ---------------------------------------------------------------------------
// Test 3: Fixture 1 — USB-C 5V -> Fuse (2A) -> AMS1117-3.3 LDO -> MCU + LED + pull-ups
// ---------------------------------------------------------------------------

TEST_CASE("current_infer: Fixture 1 USB-C 5V fuse LDO MCU LED pull-ups", "[current_infer]") {
    InferCircuitBoard board = make_fixture1_usb_ldo();
    CurrentInferReport rep = infer_circuit_currents(board);

    REQUIRE(rep.ok);
    REQUIRE(rep.has_inferred_data);

    // Voltages: VBUS = 5V, V5_FUSED = 5V (propagated through F1), +3V3 = 3.3V (RegulatorFixed), GND = 0V.
    const auto* v_vbus = rep.find_voltage("VBUS");
    const auto* v_fused = rep.find_voltage("V5_FUSED");
    const auto* v_3v3 = rep.find_voltage("+3V3");
    const auto* v_gnd = rep.find_voltage("GND");
    REQUIRE(v_vbus != nullptr);
    REQUIRE(v_fused != nullptr);
    REQUIRE(v_3v3 != nullptr);
    REQUIRE(v_gnd != nullptr);

    CHECK(v_vbus->source == InferVoltageSource::RailNameConvention);
    CHECK(v_vbus->voltage_v.value() == Approx(5.0));
    CHECK(v_fused->voltage_v.value() == Approx(5.0));
    CHECK_THAT(v_fused->derivation, ContainsSubstring("F1"));
    CHECK(v_3v3->source == InferVoltageSource::RegulatorFixed);
    CHECK(v_3v3->voltage_v.value() == Approx(3.3));
    CHECK(v_gnd->is_ground);

    // Expected branch currents on +3V3:
    const double i_mcu = 0.25;
    const double i_led = (3.3 - 2.0) / 220.0;
    const double i_pu = 3.3 / 10000.0;
    const double i_3v3_total = i_mcu + i_led + 2.0 * i_pu;
    const double i_ldo_in = i_3v3_total + 0.005;  // + Iq = 5 mA

    const auto* br_trunk = rep.find_branch("+3V3", "U1", "2", "TP1", "1");
    const auto* br_mcu = rep.find_branch("+3V3", "TP1", "1", "U2", "1");
    const auto* br_led = rep.find_branch("+3V3", "TP1", "1", "R1", "1");
    const auto* br_pu1 = rep.find_branch("+3V3", "TP1", "1", "R2", "1");
    const auto* br_cap = rep.find_branch("+3V3", "TP1", "1", "C1", "1");
    const auto* br_led_mid = rep.find_branch("LED_A", "R1", "2", "D1", "1");
    const auto* br_v5 = rep.find_branch("V5_FUSED", "F1", "2", "U1", "3");
    const auto* br_vbus = rep.find_branch("VBUS", "J1", "1", "F1", "1");

    REQUIRE(br_trunk != nullptr);
    REQUIRE(br_mcu != nullptr);
    REQUIRE(br_led != nullptr);
    REQUIRE(br_pu1 != nullptr);
    REQUIRE(br_cap != nullptr);
    REQUIRE(br_led_mid != nullptr);
    REQUIRE(br_v5 != nullptr);
    REQUIRE(br_vbus != nullptr);

    CHECK(br_trunk->from_explicit_tree);
    CHECK(br_trunk->max_a.value() == Approx(i_3v3_total).margin(1e-6));
    CHECK(br_mcu->max_a.value() == Approx(i_mcu).margin(1e-6));
    CHECK(br_led->max_a.value() == Approx(i_led).margin(1e-6));
    CHECK(br_pu1->max_a.value() == Approx(i_pu).margin(1e-6));
    CHECK(br_cap->max_a.value() == Approx(0.0).margin(1e-9));
    CHECK(br_led_mid->max_a.value() == Approx(i_led).margin(1e-6));
    CHECK(br_v5->max_a.value() == Approx(i_ldo_in).margin(1e-6));
    CHECK(br_vbus->max_a.value() == Approx(i_ldo_in).margin(1e-6));
    REQUIRE(br_trunk->governing_limiter.has_value());
    CHECK(br_trunk->governing_limiter->part_ref == "U1");
    CHECK(br_trunk->governing_limiter->limit_a == Approx(1.0));

    // LDO thermal dissipation: (5.0 - 3.3) * I_out + 5.0 * Iq.
    const auto* p_u1 = rep.find_part_power("U1");
    const auto* p_u2 = rep.find_part_power("U2");
    const auto* p_r1 = rep.find_part_power("R1");
    const auto* p_d1 = rep.find_part_power("D1");
    const auto* p_f1 = rep.find_part_power("F1");
    REQUIRE(p_u1 != nullptr);
    REQUIRE(p_u2 != nullptr);
    REQUIRE(p_r1 != nullptr);
    REQUIRE(p_d1 != nullptr);
    REQUIRE(p_f1 != nullptr);

    const double expected_p_ldo = (5.0 - 3.3) * i_3v3_total + 5.0 * 0.005;
    CHECK(p_u1->power_max_w.value() == Approx(expected_p_ldo).margin(1e-6));
    CHECK(p_u2->power_max_w.value() == Approx(3.3 * i_mcu).margin(1e-6));
    CHECK(p_u2->power_typical_w.value() == Approx(3.3 * 0.08).margin(1e-6));
    CHECK(p_r1->power_max_w.value() == Approx(i_led * i_led * 220.0).margin(1e-6));
    CHECK(p_d1->power_max_w.value() == Approx(2.0 * i_led).margin(1e-6));
    CHECK(p_f1->power_max_w.value() == Approx(i_ldo_in * i_ldo_in * 0.030).margin(1e-6));

    // Independent ground-truth audit must pass with 0 underestimates!
    std::vector<BranchCurrentGroundTruth> gt_b = {
        {"+3V3", "U1", "2", "TP1", "1", i_3v3_total, "LDO output trunk"},
        {"+3V3", "TP1", "1", "U2", "1", i_mcu, "MCU tap"},
        {"+3V3", "TP1", "1", "R1", "1", i_led, "LED tap"},
        {"+3V3", "TP1", "1", "R2", "1", i_pu, "I2C pull-up"},
        {"V5_FUSED", "F1", "2", "U1", "3", i_ldo_in, "LDO input"},
        {"VBUS", "J1", "1", "F1", "1", i_ldo_in, "USB VBUS input"},
    };
    std::vector<PartPowerGroundTruth> gt_p = {
        {"U1", expected_p_ldo, "AMS1117-3.3 pass loss"},
        {"U2", 3.3 * i_mcu, "MCU power"},
        {"R1", i_led * i_led * 220.0, "LED resistor"},
        {"D1", 2.0 * i_led, "LED forward loss"},
    };
    CurrentInferAuditReport audit = audit_current_inference(rep, gt_b, gt_p);
    CHECK(audit.passed);
    CHECK(audit.underestimate_count == 0);
    CHECK(audit.missing_count == 0);
    CHECK(audit.min_branch_ratio.value() == Approx(1.0).margin(1e-5));
    CHECK(audit.max_branch_ratio.value() == Approx(1.0).margin(1e-5));

    // Upstream fuse cap test: a 0.5A fuse caps a 0.8A MCU through a 1.0A LDO!
    InferCircuitBoard capped_board = make_fixture1_usb_ldo(0.50, 0.80);
    CurrentInferReport capped_rep = infer_circuit_currents(capped_board);
    const auto* capped_trunk = capped_rep.find_branch("+3V3", "U1", "2", "TP1", "1");
    const auto* capped_vbus = capped_rep.find_branch("VBUS", "J1", "1", "F1", "1");
    REQUIRE(capped_trunk != nullptr);
    REQUIRE(capped_vbus != nullptr);
    CHECK(capped_trunk->max_a.value() == Approx(0.495).margin(1e-6));  // 0.50A fuse - 0.005A Iq
    CHECK(capped_vbus->max_a.value() == Approx(0.500).margin(1e-6));
    REQUIRE(capped_trunk->governing_limiter.has_value());
    CHECK(capped_trunk->governing_limiter->part_ref == "F1");
}

// ---------------------------------------------------------------------------
// Test 4: Fixture 2 — 12V -> TPS54302 Sync Buck (feedback divider + multi-tap + input conservation)
// ---------------------------------------------------------------------------

TEST_CASE("current_infer: Fixture 2 12V TPS54302 buck divider conservation and multi-tap tree", "[current_infer]") {
    InferCircuitBoard board = make_fixture2_sync_buck();
    CurrentInferReport rep = infer_circuit_currents(board);

    REQUIRE(rep.ok);
    REQUIRE(rep.has_inferred_data);

    // Feedback divider voltage: 0.596 * (1 + 100k / 22.1k) = 3.29274208... V
    const double expected_vout = 0.596 * (1.0 + 100000.0 / 22100.0);
    const auto* v_out = rep.find_voltage("VOUT_BUCK");
    REQUIRE(v_out != nullptr);
    CHECK(v_out->source == InferVoltageSource::FeedbackDivider);
    CHECK(v_out->voltage_v.value() == Approx(expected_vout).margin(1e-5));
    CHECK(v_out->uncertainty_v > 0.05);  // +/- 2% resistor tolerance propagation
    CHECK_THAT(v_out->derivation, ContainsSubstring("U1"));
    CHECK_THAT(v_out->derivation, ContainsSubstring("R1"));
    CHECK_THAT(v_out->derivation, ContainsSubstring("R2"));
    REQUIRE(v_out->source_parts.size() == 3);

    // Multi-tap differentiation on VOUT_BUCK: 3.0 A trunk, 2.0 A heavy, 0.5 A each light tap!
    const auto* br_trunk = rep.find_branch("VOUT_BUCK", "L1", "2", "TP1", "1");
    const auto* br_heavy = rep.find_branch("VOUT_BUCK", "TP1", "1", "U2", "1");
    const auto* br_tap1 = rep.find_branch("VOUT_BUCK", "TP1", "1", "U3", "1");
    const auto* br_tap2 = rep.find_branch("VOUT_BUCK", "TP1", "1", "U4", "1");
    const auto* br_sw = rep.find_branch("SW", "U1", "2", "L1", "1");
    const auto* br_12v = rep.find_branch("+12V", "J1", "1", "U1", "3");

    REQUIRE(br_trunk != nullptr);
    REQUIRE(br_heavy != nullptr);
    REQUIRE(br_tap1 != nullptr);
    REQUIRE(br_tap2 != nullptr);
    REQUIRE(br_sw != nullptr);
    REQUIRE(br_12v != nullptr);

    CHECK(br_trunk->max_a.value() == Approx(3.0).margin(1e-6));
    CHECK(br_heavy->max_a.value() == Approx(2.0).margin(1e-6));
    CHECK(br_tap1->max_a.value() == Approx(0.5).margin(1e-6));
    CHECK(br_tap2->max_a.value() == Approx(0.5).margin(1e-6));
    CHECK(br_sw->max_a.value() == Approx(3.0).margin(1e-6));

    // Upstream 12V input current conservation: I_in = P_out / (eta * 12V).
    const double expected_pout = expected_vout * 3.0;
    const double expected_iin = expected_pout / (0.90 * 12.0);
    CHECK(br_12v->max_a.value() == Approx(expected_iin).margin(1e-5));

    // Symmetric GND return paths (including buck low-side synchronous return KCL!).
    const auto* gnd_12v_ret = rep.find_branch("GND", "J1", "2", "U1", "1");
    const auto* gnd_buck_trunk = rep.find_branch("GND", "U1", "1", "TP2", "1");
    const auto* gnd_heavy = rep.find_branch("GND", "TP2", "1", "U2", "2");
    const auto* gnd_tap1 = rep.find_branch("GND", "TP2", "1", "U3", "2");
    const auto* gnd_tap2 = rep.find_branch("GND", "TP2", "1", "U4", "2");
    REQUIRE(gnd_12v_ret != nullptr);
    REQUIRE(gnd_buck_trunk != nullptr);
    REQUIRE(gnd_heavy != nullptr);
    REQUIRE(gnd_tap1 != nullptr);
    REQUIRE(gnd_tap2 != nullptr);

    CHECK(gnd_12v_ret->is_ground_return);
    CHECK(gnd_12v_ret->max_a.value() == Approx(expected_iin).margin(1e-5));
    CHECK(gnd_buck_trunk->max_a.value() == Approx(3.0).margin(1e-5));
    CHECK(gnd_heavy->max_a.value() == Approx(2.0).margin(1e-5));
    CHECK(gnd_tap1->max_a.value() == Approx(0.5).margin(1e-5));
    CHECK(gnd_tap2->max_a.value() == Approx(0.5).margin(1e-5));

    // Inductor DCR heat & buck switcher loss.
    const auto* p_l1 = rep.find_part_power("L1");
    const auto* p_u1 = rep.find_part_power("U1");
    REQUIRE(p_l1 != nullptr);
    REQUIRE(p_u1 != nullptr);

    const double expected_p_l1 = 3.0 * 3.0 * 0.040;
    const double expected_p_u1 = expected_pout * (1.0 / 0.90 - 1.0);
    CHECK(p_l1->power_max_w.value() == Approx(expected_p_l1).margin(1e-6));
    CHECK(p_u1->power_max_w.value() == Approx(expected_p_u1).margin(1e-5));
    CHECK(p_u1->missing_switching_loss_term);  // f_sw not provided -> disclosed!

    // Independent ground-truth audit.
    std::vector<BranchCurrentGroundTruth> gt_b = {
        {"VOUT_BUCK", "L1", "2", "TP1", "1", 3.0, "buck trunk"},
        {"VOUT_BUCK", "TP1", "1", "U2", "1", 2.0, "FPGA tap"},
        {"VOUT_BUCK", "TP1", "1", "U3", "1", 0.5, "PHY tap"},
        {"VOUT_BUCK", "TP1", "1", "U4", "1", 0.5, "Flash tap"},
        {"SW", "U1", "2", "L1", "1", 3.0, "SW node"},
        {"+12V", "J1", "1", "U1", "3", expected_iin, "12V input"},
        {"GND", "U1", "1", "TP2", "1", 3.0, "GND buck trunk"},
        {"GND", "J1", "2", "U1", "1", expected_iin, "GND 12V return"},
    };
    std::vector<PartPowerGroundTruth> gt_p = {
        {"L1", expected_p_l1, "inductor DCR loss"},
        {"U1", expected_p_u1, "buck switcher loss"},
    };
    CurrentInferAuditReport audit = audit_current_inference(rep, gt_b, gt_p, 1e-4);
    CHECK(audit.passed);
    CHECK(audit.underestimate_count == 0);

    // Export to Item 17 NetCurrentSpec bridge.
    auto specs = rep.to_net_current_specs(15.0, 30.0);
    REQUIRE(!specs.empty());
    bool found_trunk_spec = false;
    for (const auto& s : specs) {
        if (s.net == "VOUT_BUCK" && s.from_pin == "L1-2" && s.to_pin == "TP1-1") {
            found_trunk_spec = true;
            CHECK(s.current_a == Approx(3.0).margin(1e-6));
            CHECK(s.temp_rise_c == Approx(15.0));
            CHECK(s.ambient_temp_c == Approx(30.0));
        }
    }
    CHECK(found_trunk_spec);
}

// ---------------------------------------------------------------------------
// Test 5: Fixture 3 — Current-sense limited 24V shunt + MOSFET + heater branch
// ---------------------------------------------------------------------------

TEST_CASE("current_infer: Fixture 3 current-sense shunt limiter caps MOSFET and heater", "[current_infer]") {
    InferCircuitBoard board = make_fixture3_current_sense_heater();
    CurrentInferReport rep = infer_circuit_currents(board);

    REQUIRE(rep.ok);
    REQUIRE(rep.has_inferred_data);

    // Voltage propagation across shunt & MOSFET: +24V -> SHUNT_OUT -> LOAD_SW.
    REQUIRE(rep.find_voltage("+24V")->voltage_v.value() == Approx(24.0));
    REQUIRE(rep.find_voltage("SHUNT_OUT")->voltage_v.value() == Approx(24.0));
    REQUIRE(rep.find_voltage("LOAD_SW")->voltage_v.value() == Approx(24.0));

    // Heater wants 24V / 8R = 3.0 A, but R1 shunt threshold 100mV / 50mR = 2.0 A caps everything!
    const auto* br_24v = rep.find_branch("+24V", "J1", "1", "R1", "1");
    const auto* br_shunt = rep.find_branch("SHUNT_OUT", "R1", "2", "Q1", "2");
    const auto* br_load = rep.find_branch("LOAD_SW", "Q1", "3", "R2", "1");
    const auto* br_gnd = rep.find_branch("GND", "J1", "2", "R2", "2");
    REQUIRE(br_24v != nullptr);
    REQUIRE(br_shunt != nullptr);
    REQUIRE(br_load != nullptr);
    REQUIRE(br_gnd != nullptr);

    CHECK(br_24v->max_a.value() == Approx(2.0).margin(1e-6));
    CHECK(br_shunt->max_a.value() == Approx(2.0).margin(1e-6));
    CHECK(br_load->max_a.value() == Approx(2.0).margin(1e-6));
    CHECK(br_gnd->max_a.value() == Approx(2.0).margin(1e-6));
    REQUIRE(br_load->governing_limiter.has_value());
    CHECK(br_load->governing_limiter->part_ref == "R1");
    CHECK(br_load->governing_limiter->kind == "current_sense");
    CHECK(br_load->governing_limiter->limit_a == Approx(2.0));

    // Shunt + MOSFET + heater I^2*R dissipation.
    const auto* p_r1 = rep.find_part_power("R1");
    const auto* p_q1 = rep.find_part_power("Q1");
    const auto* p_r2 = rep.find_part_power("R2");
    REQUIRE(p_r1 != nullptr);
    REQUIRE(p_q1 != nullptr);
    REQUIRE(p_r2 != nullptr);

    CHECK(p_r1->power_max_w.value() == Approx(2.0 * 2.0 * 0.050).margin(1e-6));
    CHECK(p_q1->power_max_w.value() == Approx(2.0 * 2.0 * 0.025).margin(1e-6));
    CHECK(p_r2->power_max_w.value() == Approx(2.0 * 2.0 * 8.0).margin(1e-6));

    std::vector<BranchCurrentGroundTruth> gt_b = {
        {"+24V", "J1", "1", "R1", "1", 2.0, "24V input"},
        {"SHUNT_OUT", "R1", "2", "Q1", "2", 2.0, "shunt output"},
        {"LOAD_SW", "Q1", "3", "R2", "1", 2.0, "MOSFET output"},
        {"GND", "J1", "2", "R2", "2", 2.0, "ground return"},
    };
    std::vector<PartPowerGroundTruth> gt_p = {
        {"R1", 0.20, "shunt loss"},
        {"Q1", 0.10, "MOSFET Rds_on loss"},
        {"R2", 32.0, "heater dissipation"},
    };
    CurrentInferAuditReport audit = audit_current_inference(rep, gt_b, gt_p);
    CHECK(audit.passed);
    CHECK(audit.underestimate_count == 0);
}

// ---------------------------------------------------------------------------
// Test 6: Fixture 4 — Missing-data / pure-signal board, overrides, KiCadPcb adapter,
//         audit underestimate detection, and deterministic JSON identity
// ---------------------------------------------------------------------------

TEST_CASE("current_infer: Fixture 4 missing data stays Unknown and leaves routes unchanged", "[current_infer]") {
    InferCircuitBoard board = make_fixture4_missing_data();
    CurrentInferReport rep = infer_circuit_currents(board);

    REQUIRE(rep.ok);
    CHECK_FALSE(rep.has_inferred_data);
    CHECK(rep.known_voltage_count == 0);
    CHECK(rep.unknown_voltage_count == 4);
    CHECK(rep.known_branch_count == 0);
    CHECK(rep.unknown_branch_count > 0);
    CHECK(rep.known_power_count == 0);
    CHECK(rep.unknown_power_count == 3);
    CHECK(rep.unknown_count == rep.unknown_voltage_count + rep.unknown_branch_count + rep.unknown_power_count);
    CHECK(rep.to_net_current_specs().empty());

    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "U1", 3000, 5000}, {"TP1", "R1", 10000, 5000}, {"TP1", "J1", 17000, 5000}};
    spec.nets = {{"5V_EN", {"U1-1", "R1-1", "J1-1"}}};
    const auto route_input = read_dsn(krtest::make_dsn(spec));
    auto session = [&](const RouterOptions& options) {
        const auto routed = route_board(route_input, options);
        CHECK(verify_routes(route_input, routed, options).empty());
        CHECK(krtest::copper_connected(route_input, routed, 0));
        std::ostringstream out;
        write_ses(out, route_input, routed, "baseline", "baseline.dsn");
        return out.str();
    };
    RouterOptions options;
    options.net_currents = rep.to_net_current_specs();
    CHECK(session(options) == session({}));

    for (const auto& br : rep.branches) {
        CHECK(br.confidence == InferConfidenceKind::Unknown);
        CHECK_FALSE(br.max_a.has_value());
    }
    for (const auto& pp : rep.part_powers) {
        CHECK(pp.confidence == InferConfidenceKind::Unknown);
        CHECK_FALSE(pp.power_max_w.has_value());
    }

    // Explicit user overrides must override cleanly and record UserOverride provenance.
    CurrentInferOptions ov_opt;
    ov_opt.voltage_overrides.push_back({"5V_EN", 5.0, 0.05, "manual rail"});
    ov_opt.current_overrides.push_back({"5V_EN", "", "", "", "", 1.25, 0.5, "manual bench measurement"});
    ov_opt.power_overrides.push_back({"U1", 0.75, 0.25, "measured thermal budget"});

    CurrentInferReport ov_rep = infer_circuit_currents(board, ov_opt);
    CHECK(ov_rep.has_inferred_data);
    REQUIRE(ov_rep.find_voltage("5V_EN")->source == InferVoltageSource::UserSupplied);
    REQUIRE(ov_rep.find_voltage("5V_EN")->voltage_v.value() == Approx(5.0));
    auto en_branches = ov_rep.branches_on_net("5V_EN");
    REQUIRE(!en_branches.empty());
    for (const auto* br : en_branches) {
        CHECK(br->confidence == InferConfidenceKind::UserOverride);
        CHECK(br->max_a.value() == Approx(1.25));
        CHECK(br->typical_a.value() == Approx(0.5));
        CHECK_THAT(br->derivation, ContainsSubstring("user override"));
    }
    const auto* u1_p = ov_rep.find_part_power("U1");
    REQUIRE(u1_p != nullptr);
    CHECK(u1_p->confidence == InferConfidenceKind::UserOverride);
    CHECK(u1_p->power_max_w.value() == Approx(0.75));
    CHECK(u1_p->power_typical_w.value() == Approx(0.25));

    // Deterministic cross-run JSON serialization identity (including reversed input order).
    InferCircuitBoard rev = make_fixture2_sync_buck();
    std::reverse(rev.parts.begin(), rev.parts.end());
    std::reverse(rev.nets.begin(), rev.nets.end());
    std::string j1 = infer_circuit_currents(make_fixture2_sync_buck()).to_json();
    std::string j2 = infer_circuit_currents(rev).to_json();
    CHECK(j1 == j2);
    CHECK_THAT(j1, ContainsSubstring("\"feedback_divider\""));
    CHECK_THAT(j1, ContainsSubstring("\"upper_bound\""));
}

TEST_CASE("current_infer: underestimate audit detects underestimates and missing entries", "[current_infer]") {
    InferCircuitBoard board = make_fixture3_current_sense_heater();
    CurrentInferReport rep = infer_circuit_currents(board);

    // Deliberately provide higher ground truth to prove underestimate detection & cause reporting.
    std::vector<BranchCurrentGroundTruth> gt_b = {
        {"LOAD_SW", "Q1", "3", "R2", "1", 2.5, "overstated expected current"},
        {"NONEXISTENT_NET", "X1", "1", "X2", "1", 1.0, "missing branch"},
    };
    std::vector<PartPowerGroundTruth> gt_p = {
        {"Q1", 0.50, "higher expected MOSFET heat"},
        {"MISSING_U9", 1.0, "missing part"},
    };
    CurrentInferAuditReport audit = audit_current_inference(rep, gt_b, gt_p);
    CHECK_FALSE(audit.passed);
    CHECK(audit.branch_underestimate_count == 1);
    CHECK(audit.branch_missing_count == 1);
    CHECK(audit.power_underestimate_count == 1);
    CHECK(audit.power_missing_count == 1);
    CHECK(audit.underestimate_count == 2);
    CHECK(audit.missing_count == 2);
    REQUIRE(audit.underestimates.size() == 4);
    CHECK_THAT(audit.underestimates[0], ContainsSubstring("UNDERESTIMATE"));
    CHECK_THAT(audit.underestimates[1], ContainsSubstring("MISSING"));
    std::string aj = audit.to_json();
    CHECK_THAT(aj, ContainsSubstring("\"passed\":false"));
    CHECK_THAT(aj, ContainsSubstring("\"underestimate_count\":2"));
}

TEST_CASE("current_infer: independent loads on a shared feed before and after overrides", "[current_infer]") {
    InferCircuitBoard board;
    board.name = "synthetic star";
    auto add = [&](const std::string& ref, InferPartKind kind, InferPinRole role) -> InferCircuitPart& {
        auto& part = board.parts.emplace_back();
        part.ref = ref;
        part.kind = kind;
        part.pins = {make_pin(ref, "1", "+5V", {}, role)};
        return part;
    };
    add("J1", InferPartKind::Connector, InferPinRole::PowerOut).ratings.pin_i_max_a = 2.0;
    add("TP1", InferPartKind::TestPoint, InferPinRole::Passive);
    add("U1", InferPartKind::Ic, InferPinRole::PowerIn).ratings.i_supply_max_a = 0.5;
    add("U2", InferPartKind::Ic, InferPinRole::PowerIn).ratings.i_supply_max_a = 0.25;
    add("C1", InferPartKind::Capacitor, InferPinRole::Passive);
    CurrentInferOptions opt;
    opt.explicit_tree_edges = {{"+5V", "J1", "1", "TP1", "1"}, {"+5V", "TP1", "1", "U1", "1"},
                               {"+5V", "TP1", "1", "U2", "1"}, {"+5V", "TP1", "1", "C1", "1"}};
    opt.default_temp_rise_c = 15;
    opt.default_ambient_temp_c = 35;
    // Synthetic test loads. The first tap uses the reverse direction.
    std::vector<BranchCurrentGroundTruth> refs = {
        {"+5V", "J1", "1", "TP1", "1", 0.8125, "feed"},
        {"+5V", "U1", "1", "TP1", "1", 0.625, "load \"A\""},
        {"+5V", "TP1", "1", "U2", "1", 0.1875, "load B"},
        {"+5V", "TP1", "1", "C1", "1", 0.0, "DC capacitor"},
    };
    const std::string conditions = "5 V DC, 35 C";
    const auto initial = compare_branch_currents(board, opt, refs, conditions);
    CHECK_FALSE(initial.ready_for_sizing);
    CHECK(initial.current_specs.empty());
    CHECK(initial.before.to_json() == initial.after.to_json());
    CHECK(initial.before.branch_underestimate_count == 2);
    REQUIRE(initial.before.branch_entries.size() == 4);
    const auto& feed = initial.before.branch_entries.front();
    CHECK(feed.inferred_current_a == 0.75);
    REQUIRE(feed.governing_limiter);
    CHECK(feed.governing_limiter->part_ref == "J1");
    CHECK_THAT(feed.derivation, ContainsSubstring("subtree sink sum"));
    CHECK(initial.before.branch_entries[1].is_underestimate);
    CHECK_FALSE(initial.before.branch_entries.back().overestimate_ratio);

    for (const auto kind : {InferPartKind::Ic, InferPartKind::Connector}) {
        auto incomplete = board;
        auto& tap = incomplete.parts[3];
        REQUIRE(tap.ref == "U2");
        tap.kind = kind;
        tap.ratings = {};
        const auto missing = compare_branch_currents(incomplete, opt, refs, conditions);
        CHECK(missing.after.branch_missing_count == 2);
        CHECK(missing.after.branch_entries[0].is_missing);
        CHECK(missing.after.branch_entries[2].is_missing);
        CHECK_THAT(missing.after.branch_entries[0].derivation, ContainsSubstring("U2-1"));
        CHECK(missing.after.branch_entries[1].inferred_current_a == 0.5);
        CHECK(missing.after.branch_entries[3].inferred_current_a == 0.0);
        CHECK(missing.current_specs.empty());
    }

    opt.current_overrides = {{"+5V", "TP1", "1", "U1", "1", 0.75, {}, "tap budget"}};
    const auto partial = compare_branch_currents(board, opt, refs, conditions);
    CHECK(partial.after.branch_underestimate_count == 1);
    CHECK(partial.current_specs.empty());
    opt.current_overrides.push_back({"+5V", "J1", "1", "TP1", "1", 1.0, {}, "feed budget"});
    const auto corrected = compare_branch_currents(board, opt, refs, conditions);
    REQUIRE(corrected.ready_for_sizing);
    CHECK(corrected.before.to_json() == initial.before.to_json());
    CHECK(corrected.after.min_branch_ratio.value() == Approx(1.2));
    CHECK(corrected.after.median_branch_ratio.value() == Approx(1.0 / 0.8125));
    CHECK(corrected.after.max_branch_ratio.value() == Approx(4.0 / 3.0));
    const auto json = corrected.to_json();
    CHECK_THAT(json, ContainsSubstring("\"operating_conditions\":\"5 V DC, 35 C\""));
    CHECK_THAT(json, ContainsSubstring("\"source_note\":\"load \\\"A\\\"\""));
    CHECK_THAT(json, ContainsSubstring("\"governing_limiter\":{\"part_ref\":\"J1\""));
    CHECK_THAT(json, ContainsSubstring("\"overestimate_ratio\":null"));
    CHECK_THAT(json, ContainsSubstring("feed budget"));
    CHECK(json == compare_branch_currents(board, opt, refs, conditions).to_json());

    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "J1", 3000, 5000}, {"TP1", "TP1", 8000, 5000},
                  {"TP1", "U1", 15000, 2000}, {"TP1", "U2", 15000, 8000}, {"TP1", "C1", 15000, 5000}};
    spec.nets = {{"+5V", {"J1-1", "TP1-1", "U1-1", "U2-1", "C1-1"}}};
    RouterOptions sizing;
    sizing.net_currents = corrected.current_specs;
    REQUIRE(sizing.net_currents.size() == 3);
    const auto demands = reconcile_net_current_demands(read_dsn(krtest::make_dsn(spec)), 0, sizing);
    CHECK(demands.unresolved_reasons.empty());
    auto has_demand = [&](const std::string& from, const std::string& to, double amps) {
        return std::any_of(demands.demands.begin(), demands.demands.end(), [&](const auto& d) {
            return d.from_pin == from && d.to_pin == to && d.current_a == amps &&
                   d.temp_rise_c == 15 && d.ambient_temp_c == 35;
        });
    };
    CHECK(has_demand("J1-1", "TP1-1", 1.0));
    CHECK(has_demand("TP1-1", "U1-1", 0.75));
    CHECK(has_demand("TP1-1", "U2-1", 0.25));

    CHECK_FALSE(compare_branch_currents(board, opt, refs, " ").ready_for_sizing);
    refs[0].source_note.clear();
    CHECK_FALSE(compare_branch_currents(board, opt, refs, conditions).ready_for_sizing);
    refs[0].source_note = "feed";
    refs.pop_back();
    const auto subset = compare_branch_currents(board, opt, refs, conditions);
    CHECK(subset.after.unreferenced_branch_count == 1);
    CHECK(subset.current_specs.empty());
    refs.push_back({"+5V", "TP1", "1", "U1", "1", 0.625, "duplicate"});
    CHECK_FALSE(compare_branch_currents(board, opt, refs, conditions).after.passed);
}

TEST_CASE("current_infer: zero, invalid and unknown branch currents stay distinct", "[current_infer]") {
    auto report = infer_circuit_currents(make_fixture4_missing_data());
    auto& branch = report.branches.front();
    BranchCurrentGroundTruth ref{branch.net_name, branch.from_ref, branch.from_pin, branch.to_ref, branch.to_pin,
                                 0.0, "idle"};
    const auto unknown = audit_current_inference(report, {ref});
    CHECK(unknown.branch_missing_count == 1);
    CHECK(unknown.unknown_branch_count == report.unknown_branch_count);
    CHECK_FALSE(unknown.passed);
    branch.confidence = InferConfidenceKind::UserOverride;
    branch.max_a = 0.25;
    const auto idle = audit_current_inference(report, {ref});
    CHECK(idle.passed);
    CHECK_FALSE(idle.min_branch_ratio);
    CHECK_FALSE(idle.branch_entries.front().overestimate_ratio);
    branch.max_a = 0.0;
    ref.expected_current_a = 1e-8;
    CHECK(audit_current_inference(report, {ref}).branch_underestimate_count == 1);
    for (double invalid : {-1.0, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        ref.expected_current_a = invalid;
        CHECK_FALSE(audit_current_inference(report, {ref}).passed);
        ref.expected_current_a = 0.0;
        branch.max_a = invalid;
        CHECK_FALSE(audit_current_inference(report, {ref}).passed);
        CHECK(report.to_net_current_specs().empty());
        branch.max_a = 0.0;
    }
}

TEST_CASE("current_infer: KiCadPcb adapter, Prim MST, LED-first, diode, ferrite bead, and IC p_max", "[current_infer]") {
    // 1. Live KiCadPcb S-expression parse -> build_infer_circuit_from_kicad_pcb().
    const std::string kicad_text = R"KICAD(
(kicad_pcb (version 20240108) (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
  )
  (net 0 "")
  (net 1 "+5V")
  (net 2 "GND")
  (net 3 "V5_OUT")
  (net 4 "LED_K")
  (footprint "Connector:Conn_01x02" (layer "F.Cu") (at 0 0)
    (property "Reference" "J1")
    (property "Value" "PWR_IN")
    (pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 1 "+5V") (pinfunction "VIN") (pintype "power_out"))
    (pad "2" thru_hole circle (at 0 2.54) (size 1.6 1.6) (drill 0.8) (layers "*.Cu") (net 2 "GND") (pinfunction "GND") (pintype "power_in"))
  )
  (footprint "Fuse:Fuse_0805" (layer "F.Cu") (at 5 0)
    (property "Reference" "F1")
    (property "Value" "1.5A")
    (pad "1" smd rect (at -1 0) (size 1 1) (layers "F.Cu") (net 1 "+5V"))
    (pad "2" smd rect (at 1 0) (size 1 1) (layers "F.Cu") (net 3 "V5_OUT"))
  )
  (footprint "LED_SMD:LED_0603" (layer "F.Cu") (at 10 0)
    (property "Reference" "D1")
    (property "Value" "LED_RED")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 3 "V5_OUT") (pinfunction "A"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 4 "LED_K") (pinfunction "K"))
  )
  (footprint "Resistor_SMD:R_0603" (layer "F.Cu") (at 15 0)
    (property "Reference" "R1")
    (property "Value" "150R")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 4 "LED_K"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "GND"))
  )
  (footprint "Capacitor_SMD:C_0603" (layer "F.Cu") (at 12 4)
    (property "Reference" "C1")
    (property "Value" "100nF")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 3 "V5_OUT"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "GND"))
  )
)
)KICAD";

    KiCadPcb pcb = read_kicad_pcb(kicad_text);
    InferCircuitBoard board = build_infer_circuit_from_kicad_pcb(pcb);
    REQUIRE(board.find_part("J1") != nullptr);
    REQUIRE(board.find_part("F1") != nullptr);
    REQUIRE(board.find_part("D1") != nullptr);
    REQUIRE(board.find_part("R1") != nullptr);
    REQUIRE(board.find_part("C1") != nullptr);
    REQUIRE(board.find_net("+5V") != nullptr);
    REQUIRE(board.find_pin("R1", "1") != nullptr);
    CHECK(board.find_part("F1")->ratings.i_rating_a.value() == Approx(1.5));
    CHECK(board.find_part("R1")->ratings.resistance_ohm.value() == Approx(150.0));
    CHECK(board.find_part("C1")->ratings.capacitance_f.value() == Approx(100e-9));

    // Supply LED forward voltage override and verify LED-first chain (+5V -> F1 -> D1 -> R1 -> GND).
    for (auto& p : board.parts) {
        if (p.ref == "D1") p.ratings.v_f_v = 2.0;
    }
    CurrentInferReport rep = infer_circuit_currents(board);
    REQUIRE(rep.has_inferred_data);
    const double expected_led_i = (5.0 - 2.0) / 150.0;  // 0.020 A
    const auto* br_mid = rep.find_branch("LED_K", "D1", "2", "R1", "1");
    REQUIRE(br_mid != nullptr);
    CHECK_FALSE(br_mid->from_explicit_tree);  // Prim MST used!
    CHECK(br_mid->max_a.value() == Approx(expected_led_i).margin(1e-6));
    CHECK(rep.find_part_power("D1")->power_max_w.value() == Approx(2.0 * expected_led_i).margin(1e-6));
    CHECK(rep.find_part_power("R1")->power_max_w.value() == Approx(expected_led_i * expected_led_i * 150.0).margin(1e-6));

    // 2. Series diode + ferrite bead + IC with p_max_w + load connector + LED overcurrent warning.
    InferCircuitBoard b2;
    b2.name = "diode_fb_ic_pmax";
    b2.parts = {
        {"J1", "IN_5V", "", InferPartKind::Connector,
         []() { InferPartRatings r; r.pin_i_max_a = 3.0; return r; }(),
         {make_pin("J1", "1", "+5V", {0.0, 0.0}, InferPinRole::PowerOut),
          make_pin("J1", "2", "GND", {0.0, 2000.0}, InferPinRole::Ground)}, {}},
        {"D1", "SS34", "", InferPartKind::Diode,
         []() { InferPartRatings r; r.v_f_v = 0.4; r.i_max_a = 3.0; return r; }(),
         {make_pin("D1", "1", "+5V", {3000.0, 0.0}, InferPinRole::Anode, "A"),
          make_pin("D1", "2", "V_DIODE", {5000.0, 0.0}, InferPinRole::Cathode, "K")}, {}},
        {"FB1", "600R@100MHz", "", InferPartKind::FerriteBead,
         []() { InferPartRatings r; r.i_rating_a = 2.0; r.dcr_ohm = 0.10; return r; }(),
         {make_pin("FB1", "1", "V_DIODE", {7000.0, 0.0}),
          make_pin("FB1", "2", "V_FILT", {9000.0, 0.0})}, {}},
        {"U1", "DSP_IC", "", InferPartKind::Ic,
         []() { InferPartRatings r; r.p_max_w = 2.3; r.p_typical_w = 1.15; return r; }(),
         {make_pin("U1", "1", "V_FILT", {12000.0, 0.0}, InferPinRole::PowerIn, "VDD"),
          make_pin("U1", "2", "GND", {12000.0, 2000.0}, InferPinRole::Ground, "GND")}, {}},
        {"J2", "EXT_LOAD", "", InferPartKind::Connector,
         []() { InferPartRatings r; r.pin_i_max_a = 0.5; return r; }(),
         {make_pin("J2", "1", "V_FILT", {16000.0, 0.0}, InferPinRole::PowerIn),
          make_pin("J2", "2", "GND", {16000.0, 2000.0}, InferPinRole::Ground)}, {}},
        {"R_WARN", "50R", "", InferPartKind::Resistor, {},
         {make_pin("R_WARN", "1", "V_FILT", {14000.0, 4000.0}),
          make_pin("R_WARN", "2", "LED_W", {16000.0, 4000.0})}, {}},
        {"D_WARN", "LED_OVER", "", InferPartKind::Led,
         []() { InferPartRatings r; r.v_f_v = 2.0; r.i_max_a = 0.02; return r; }(),
         {make_pin("D_WARN", "1", "LED_W", {18000.0, 4000.0}, InferPinRole::Anode),
          make_pin("D_WARN", "2", "GND", {20000.0, 4000.0}, InferPinRole::Cathode)}, {}},
    };
    CurrentInferReport rep2 = infer_circuit_currents(b2);
    REQUIRE(rep2.find_voltage("V_DIODE")->voltage_v.value() == Approx(4.6).margin(1e-6));
    REQUIRE(rep2.find_voltage("V_FILT")->voltage_v.value() == Approx(4.6).margin(1e-6));
    // U1 draws 2.3 W / 4.6 V = 0.5 A, J2 draws 0.5 A, LED draws (4.6 - 2.0) / 50 = 0.052 A -> total 1.052 A.
    const double tot2 = 0.5 + 0.5 + (4.6 - 2.0) / 50.0;
    CHECK(rep2.find_part_power("D1")->power_max_w.value() == Approx(0.4 * tot2).margin(1e-5));
    CHECK(rep2.find_part_power("FB1")->power_max_w.value() == Approx(tot2 * tot2 * 0.10).margin(1e-5));
    CHECK(rep2.find_part_power("U1")->power_max_w.value() == Approx(2.3).margin(1e-6));
    CHECK(!rep2.warnings.empty());  // LED 52mA > 20mA i_max warning!
}

TEST_CASE("current_infer: auto-classification, edge overrides, default eta, and JSON escaping", "[current_infer]") {
    // Exercise every enum string helper completely.
    for (auto k : {InferPartKind::Unknown, InferPartKind::Resistor, InferPartKind::Capacitor,
                   InferPartKind::Inductor, InferPartKind::FerriteBead, InferPartKind::Fuse,
                   InferPartKind::Diode, InferPartKind::Led, InferPartKind::Mosfet,
                   InferPartKind::Bjt, InferPartKind::LinearRegulator, InferPartKind::SwitchingRegulator,
                   InferPartKind::Connector, InferPartKind::Ic, InferPartKind::TestPoint}) {
        CHECK(std::string(infer_part_kind_name(k)).size() > 0);
    }
    for (auto r : {InferPinRole::Unknown, InferPinRole::PowerIn, InferPinRole::PowerOut,
                   InferPinRole::Ground, InferPinRole::Feedback, InferPinRole::SwitchNode,
                   InferPinRole::Gate, InferPinRole::Drain, InferPinRole::Source,
                   InferPinRole::Anode, InferPinRole::Cathode, InferPinRole::Passive,
                   InferPinRole::SensePos, InferPinRole::SenseNeg, InferPinRole::Signal}) {
        CHECK(std::string(infer_pin_role_name(r)).size() > 0);
    }
    for (auto s : {InferVoltageSource::Unknown, InferVoltageSource::UserSupplied,
                   InferVoltageSource::FeedbackDivider, InferVoltageSource::RegulatorFixed,
                   InferVoltageSource::RailNameConvention}) {
        CHECK(std::string(infer_voltage_source_name(s)).size() > 0);
    }
    for (auto pr : {InferPadCurrentRole::Unknown, InferPadCurrentRole::Source, InferPadCurrentRole::Sink,
                    InferPadCurrentRole::SeriesPassThrough, InferPadCurrentRole::GroundReturn,
                    InferPadCurrentRole::SignalPassive}) {
        CHECK(std::string(infer_pad_current_role_name(pr)).size() > 0);
    }
    for (auto c : {InferConfidenceKind::Unknown, InferConfidenceKind::UpperBound,
                   InferConfidenceKind::Estimate, InferConfidenceKind::UserOverride}) {
        CHECK(std::string(infer_confidence_kind_name(c)).size() > 0);
    }

    // Auto-classification from refdes + pin_name + pin_type (kind=Unknown, role=Unknown).
    InferCircuitBoard b;
    b.name = "board \"quote\"\tline\nbreak\r\x01" "end\\";

    // Standalone buck without efficiency rating (uses default_switching_efficiency = 0.85, flagged)
    // and with pin names auto-classified (VIN, SW, FB, GND) + inductor without DCR (power Unknown).
    InferCircuitPart u_sw;
    u_sw.ref = "U1";
    u_sw.value = "MY_BUCK";
    u_sw.ratings.v_ref_v = 0.6;
    u_sw.ratings.i_limit_a = 2.0;
    u_sw.pins = {
        make_pin("U1", "1", "GND", {0.0, 2000.0}, InferPinRole::Unknown, "GND"),
        make_pin("U1", "2", "SW", {2000.0, 0.0}, InferPinRole::Unknown, "SW"),
        make_pin("U1", "3", "+12V", {0.0, 0.0}, InferPinRole::Unknown, "VIN"),
        make_pin("U1", "4", "FB", {2000.0, 2000.0}, InferPinRole::Unknown, "FB"),
    };
    b.parts.push_back(u_sw);

    InferCircuitPart l_no_dcr;
    l_no_dcr.ref = "L1";
    l_no_dcr.value = "10uH";
    l_no_dcr.pins = {
        make_pin("L1", "1", "SW", {4000.0, 0.0}),
        make_pin("L1", "2", "V3", {6000.0, 0.0}),
    };
    b.parts.push_back(l_no_dcr);

    InferCircuitPart rt;
    rt.ref = "R1";
    rt.value = "45k";
    rt.pins = {make_pin("R1", "1", "V3", {6000.0, 3000.0}), make_pin("R1", "2", "FB", {4000.0, 3000.0})};
    b.parts.push_back(rt);

    InferCircuitPart rb;
    rb.ref = "R2";
    rb.value = "10k";
    rb.pins = {make_pin("R2", "1", "FB", {4000.0, 5000.0}), make_pin("R2", "2", "GND", {4000.0, 7000.0})};
    b.parts.push_back(rb);

    // Fuse with mA rating and no resistance; MOSFET auto-classified via G/D/S pin names without Rds_on;
    // BJT, Diode, Unknown Z1, and IC with explicit pin_type and parallel power pins.
    InferCircuitPart f_ma;
    f_ma.ref = "F1";
    f_ma.value = "500mA slow";
    f_ma.pins = {make_pin("F1", "1", "V3", {8000.0, 0.0}), make_pin("F1", "2", "V3_F", {10000.0, 0.0})};
    b.parts.push_back(f_ma);

    InferCircuitPart f_ua;
    f_ua.ref = "F2";
    f_ua.value = "250uA";
    f_ua.pins = {make_pin("F2", "1", "SIG_X", {0.0, 9000.0}), make_pin("F2", "2", "SIG_Y", {2000.0, 9000.0})};
    b.parts.push_back(f_ua);

    InferCircuitPart q_mos;
    q_mos.ref = "Q1";
    q_mos.value = "BSS138";
    q_mos.ratings.i_max_a = 1.0;
    q_mos.pins = {
        make_pin("Q1", "1", "GATE_CTL", {11000.0, 2000.0}, InferPinRole::Unknown, "G"),
        make_pin("Q1", "2", "V3_F", {11000.0, 0.0}, InferPinRole::Unknown, "D"),
        make_pin("Q1", "3", "V3_SW", {13000.0, 0.0}, InferPinRole::Unknown, "S"),
    };
    b.parts.push_back(q_mos);

    InferCircuitPart q_bjt;
    q_bjt.ref = "Q2";
    q_bjt.value = "2N3904";
    q_bjt.pins = {make_pin("Q2", "1", "SIG_X", {0.0, 11000.0}, InferPinRole::Unknown, "B")};
    b.parts.push_back(q_bjt);

    InferCircuitPart d_plain;
    d_plain.ref = "D1";
    d_plain.value = "1N4148";
    d_plain.pins = {
        make_pin("D1", "1", "SIG_X", {1000.0, 12000.0}, InferPinRole::Unknown, "A"),
        make_pin("D1", "2", "SIG_Y", {3000.0, 12000.0}, InferPinRole::Unknown, "K"),
    };
    b.parts.push_back(d_plain);

    InferCircuitPart z_unk;
    z_unk.ref = "Z1";
    z_unk.value = "FIDUCIAL";
    z_unk.pins = {make_pin("Z1", "1", "SIG_X", {5000.0, 12000.0})};
    b.parts.push_back(z_unk);

    // Parallel-pin IC with explicit pin_type and explicit_i_max_a on one pin.
    InferCircuitPart u_ic;
    u_ic.ref = "U2";
    u_ic.value = "SENSOR_IC";
    u_ic.ratings.i_supply_max_a = 0.4;
    u_ic.ratings.i_supply_typical_a = 0.2;
    auto p_v1 = make_pin("U2", "1", "V3_SW", {16000.0, 0.0}, InferPinRole::Unknown, "VDD");
    auto p_v2 = make_pin("U2", "2", "V3_SW", {16000.0, 1000.0}, InferPinRole::Unknown, "AVDD");
    auto p_out = make_pin("U2", "3", "SIG_X", {16000.0, 2000.0}, InferPinRole::Unknown, "DOUT");
    p_out.pin_type = "output";
    auto p_po = make_pin("U2", "4", "SIG_Y", {16000.0, 3000.0}, InferPinRole::Unknown, "VOUT");
    p_po.pin_type = "power_out";
    auto p_gnd = make_pin("U2", "5", "GND", {16000.0, 4000.0}, InferPinRole::Unknown, "GND");
    u_ic.pins = {p_v1, p_v2, p_out, p_po, p_gnd};
    b.parts.push_back(u_ic);

    // Linear regulator auto-classified from value "AMS1117-3.3" with unknown pin roles.
    InferCircuitPart u_ldo;
    u_ldo.ref = "U3";
    u_ldo.value = "AMS1117-3.3";
    u_ldo.pins = {
        make_pin("U3", "1", "GND", {20000.0, 2000.0}, InferPinRole::Unknown, "GND"),
        make_pin("U3", "2", "V3_LDO", {22000.0, 0.0}, InferPinRole::Unknown, "VOUT"),
        make_pin("U3", "3", "+12V", {20000.0, 0.0}, InferPinRole::Unknown, "VIN"),
    };
    b.parts.push_back(u_ldo);

    // Explicit board-wide tree edges + edge-specific current override.
    CurrentInferOptions opt;
    opt.explicit_tree_edges = {
        {"V3_SW", "Q1", "3", "U2", "1"},
        {"V3_SW", "U2", "1", "U2", "2"},
    };
    opt.current_overrides.push_back({"V3_SW", "U2", "1", "U2", "2", 0.35, 0.15, "edge override"});

    CurrentInferReport rep = infer_circuit_currents(b, opt);
    REQUIRE(rep.ok);
    REQUIRE(rep.has_inferred_data);
    // V3 = 0.6 * (1 + 45k/10k) = 3.3 V; propagated through F1 and Q1.
    REQUIRE(rep.find_voltage("V3")->voltage_v.value() == Approx(3.3).margin(1e-5));
    REQUIRE(rep.find_voltage("V3_F")->voltage_v.value() == Approx(3.3).margin(1e-5));
    REQUIRE(rep.find_voltage("V3_SW")->voltage_v.value() == Approx(3.3).margin(1e-5));
    REQUIRE(rep.find_voltage("V3_LDO")->voltage_v.value() == Approx(3.3).margin(1e-5));

    // Default efficiency fallback was flagged in U1's power assumptions!
    const auto* p_u1 = rep.find_part_power("U1");
    REQUIRE(p_u1 != nullptr);
    REQUIRE(p_u1->power_max_w.has_value());
    CHECK(p_u1->missing_switching_loss_term);
    // L1 has no DCR, F1 has no resistance, Q1 has no Rds_on -> all explicitly Unknown!
    CHECK(rep.find_part_power("L1")->confidence == InferConfidenceKind::Unknown);
    CHECK(rep.find_part_power("F1")->confidence == InferConfidenceKind::Unknown);
    CHECK(rep.find_part_power("Q1")->confidence == InferConfidenceKind::Unknown);

    // Edge-specific current override applied ONLY to (U2-1 -> U2-2) and not (Q1-3 -> U2-1).
    const auto* br_ov = rep.find_branch("V3_SW", "U2", "1", "U2", "2");
    const auto* br_tr = rep.find_branch("V3_SW", "Q1", "3", "U2", "1");
    REQUIRE(br_ov != nullptr);
    REQUIRE(br_tr != nullptr);
    CHECK(br_ov->from_explicit_tree);
    CHECK(br_ov->confidence == InferConfidenceKind::UserOverride);
    CHECK(br_ov->max_a.value() == Approx(0.35));
    CHECK(br_tr->confidence == InferConfidenceKind::UpperBound);
    CHECK(br_tr->max_a.value() == Approx(0.4).margin(1e-5));

    // Verify JSON escaping handles quotes, backslashes, tabs, newlines, CR, and control chars.
    std::string js = rep.to_json();
    CHECK_THAT(js, ContainsSubstring("\\\"quote\\\"\\tline\\nbreak\\r\\u0001end\\\\"));
}
