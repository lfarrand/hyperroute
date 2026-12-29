// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rule_formula.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>
#include <string>

namespace {

using kr::evaluate_rule_formulas;
using kr::RuleFormulaValue;

void refuses(const std::string& table, const std::string& reason,
             const std::map<std::string, std::string>& floors = {}) {
    const auto result = evaluate_rule_formulas(table, floors);
    INFO(result.error);
    CHECK_FALSE(result.ok());
    CHECK(result.trace.empty());
    CHECK(result.error.find(reason) != std::string::npos);
}

TEST_CASE("Edits update both offsets with identical traces in either order", "[rule_formula][golden]") {
    const std::string a = "path.REF.delay ps = 100 ps\n";
    const std::string b = "class.bus.delay ps = path.REF.delay + 10 ps\n";
    const std::string c = "region.edge.delay ps = class.bus.delay + 10 ps\n";
    const auto original = evaluate_rule_formulas(a + b + c);
    REQUIRE(original.ok());
    REQUIRE(original.trace.size() == 3);
    CHECK(original.trace[1].effective.text() == "110");
    CHECK(original.trace[2].effective.text() == "120");
    CHECK(evaluate_rule_formulas(c + b + a).trace == original.trace);

    const std::string changed = "path.REF.delay ps = 120 ps\n";
    const std::vector<kr::RuleFormulaStep> expected{
        {"path.REF.delay", "120 ps", "ps", {120, 1}, {}, {120, 1}},
        {"class.bus.delay", "path.REF.delay + 10 ps", "ps", {130, 1}, {}, {130, 1}},
        {"region.edge.delay", "class.bus.delay + 10 ps", "ps", {140, 1}, {}, {140, 1}},
    };
    for (int i = 0; i < 10; ++i) {
        CHECK(evaluate_rule_formulas(changed + b + c).trace == expected);
        CHECK(evaluate_rule_formulas(c + b + changed).trace == expected);
    }
    refuses(b + c, "unknown reference path.REF.delay");
    CHECK(evaluate_rule_formulas(a + b + c).trace == original.trace);
}

TEST_CASE("Native floors protect both the result and each downstream reference", "[rule_formula][golden]") {
    const std::string table =
        "region.gap mm = class.gap + 2 mil\r\n"
        "class.gap um = 0.1 mm\r\n\t\r\n"
        "path.gap um = max(class.gap, region.gap)\t";
    const auto result = evaluate_rule_formulas(table, {{"class.gap", "0.2 mm"}, {"region.gap", "250 um"}});
    REQUIRE(result.ok());
    REQUIRE(result.trace.size() == 3);
    const auto& first = result.trace[0];
    CHECK(first.calculated.text() == "100");
    REQUIRE(first.native_floor);
    CHECK(first.native_floor->text() == "200");
    CHECK(first.effective == first.native_floor);
    const auto& second = result.trace[1];
    REQUIRE(second.native_floor);
    CHECK(second.native_floor->text() == "0.25");
    CHECK(second.effective.text() == "0.2508");
    CHECK(second.calculated == second.effective);
    CHECK(result.trace[2].effective.text() == "250.8");
    CHECK_FALSE(result.trace[2].native_floor);
    CHECK(evaluate_rule_formulas(table, {{"class.gap", "8 mil"}}).trace.at(2).effective.text() == "254");

    refuses(table, "incompatible units", {{"path.gap", "1 ns"}});
    refuses(table, "incompatible units", {{"path.gap", "200"}});
    refuses(table, "unknown floor target", {{"path.typo", "1 mm"}});
    refuses(table, "unexpected text", {{"path.gap", "1 mm - 1 mm"}});
    refuses(table, "path.gap: expected a number", {{"path.gap", "-1 mm"}});
    refuses(table, "floor too long", {{"path.gap", std::string(4097, '1')}});
}

TEST_CASE("Design expressions retain exact dimensions and decimal values", "[rule_formula][golden]") {
    struct Example {
        std::string unit;
        std::string expression;
        std::string expected;
    };
    const Example cases[] = {
        {"mm", "1in + 10mil - 254 um", "25.4"},
        {"mil", "2.54 cm + 25400 nm", "1001"},
        {"ps", "1 ns - 1 fs + .01us", "10999.999"},
        {"ms", "1 s / 4", "250"},
        {"MHz", "1 GHz + 500 kHz + 500000 Hz", "1001"},
        {"ps", "1 / 2.5 GHz", "400"},
        {"GHz", "1 / (250 ps + 750 ps)", "1"},
        {"ratio", "20 MHz * 50 ns", "1"},
        {"ratio", "1 mm / 3 mm", "1/3"},
        {"ratio", "-2 / 3", "-2/3"},
        {"ratio", "8 / 4 / 2", "1"},
        {"ratio", "1 - 2 - 3", "-4"},
        {"mV", "1.2 V + 1 mV * 2", "1202"},
        {"V", "(100 mA + 0.2 A) * 10 Ohm", "3"},
        {"Ohm", "5 V / 10 mA", "500"},
        {"A", "5 V / 1 kOhm", "0.005"},
        {"mA", "1 A / -2 + 20 mA", "-480"},
        {"mOhm", "1 MOhm / 1e+6", "1000"},
        {"W", "3.3 V * 100 mA + 20 mW", "0.35"},
        {"oz", "min(2 oz, 1 oz * 1.5)", "1.5"},
        {"um", "max(1 mil, 0.0254 mm)", "25.4"},
        {"mm", "clamp(1 mil, .1mm, 200um)", "0.1"},
        {"mm", "clamp(1 mm, 0 mm, 200 um)", "0.2"},
        {"mm", "clamp(150 um, .1 mm, .2 mm)", "0.15"},
        {"mm", "0.3mm - (0.1mm + 0.2mm)", "0"},
        {"ratio", "-.125 + +1E-2", "-0.115"},
        {"ratio", "1e-18", "0.000000000000000001"},
        {"ratio", "1e18 / 1e18", "1"},
    };
    for (const auto& ex : cases) {
        CAPTURE(ex.expression);
        const auto result = evaluate_rule_formulas("path.test " + ex.unit + " = " + ex.expression);
        INFO(result.error);
        REQUIRE(result.ok());
        REQUIRE(result.trace.size() == 1);
        CHECK(result.trace.front().effective.text() == ex.expected);
    }
    CHECK_THROWS_AS((RuleFormulaValue{1, 0}.text()), std::invalid_argument);
    CHECK_THROWS_AS((RuleFormulaValue{std::numeric_limits<std::int64_t>::min(), 1}.text()), std::invalid_argument);
}

TEST_CASE("A bad row blocks all limits including earlier valid rows", "[rule_formula]") {
    const std::string first = "class.valid mm = 1 mm\n";
    const std::string row = first + "path.DQ0 ps = ";
    refuses(row + "path.missing * 0", "path.DQ0: unknown reference path.missing");
    refuses(row + "region.a + 1 mm\nregion.a ps = 1 ns", "path.DQ0: incompatible units");
    refuses(row + "region.a\nregion.a ps = 1 mm", "region.a: incompatible units");
    refuses(row + "path.DQ0", "cyclic reference");
    refuses(row + "region.delay\nregion.delay ns = class.ref\nclass.ref ps = path.DQ0", "cyclic reference");
    refuses(row + "1 ps\npath.DQ0 ns = 0.001 ns", "ambiguous override");
    refuses(row + "class.valid + 1 ps", "incompatible units");
    refuses(row + "1", "incompatible units");
    refuses(row + "1 ns * 1 ps", "incompatible units");
    refuses(row + "max(1 ns, 0 mm)", "incompatible units");
    refuses(row + "clamp(1 ns, 0 ps, 1 V)", "incompatible units");
    refuses(row + "clamp(1 ns, 3 ns, 1 ns)", "reversed clamp bounds");
    refuses(row + "1 ps / (1 in - 25.4 mm)", "division by zero");
    refuses(row + "1e18 ps * 10000", "numeric overflow");
    refuses(row + "1 ns / 1e-18 * 2", "numeric overflow");
    refuses(row + "1e18 ns + 1 ns", "numeric overflow");
    refuses(row + "1e-18 ps", "numeric overflow");
    refuses(row + "1e309 ps", "exponent out of range");
    refuses(row + "1e-999 ps", "exponent out of range");
    refuses(row + "1e+ ps", "invalid exponent");
    refuses(row + "NaN", "unknown reference");
    refuses(row + "-Inf", "unknown reference");
    refuses(row + "1 bananas", "unknown unit");
    refuses("path.x unknown = 1 ps", "unknown unit");
    refuses("path.x = 10 mm", "unknown unit");
    refuses(first + "region.weight oz = 35 um", "incompatible units");
}

TEST_CASE("The table accepts only complete declarative expressions", "[rule_formula]") {
    const std::string row = "region.a ps = ";
    for (const auto* bad : {"", "()", "(1 ps", "1 ps +", "1 ps)", "1 ps 2 ps", "1 ps ;", "min(1ps)",
                            "max(,1ps)", "clamp(1ps,2ps)", "exec(1ps)", "2**3", ". ps", "1.2.3ps", "1/0"}) {
        CAPTURE(bad);
        refuses(row + bad, "");
    }
    refuses(row + std::string("10 ps\0junk", 10), "unexpected text");
    refuses(" \t\n", "empty formula table");
    refuses("bus ps = 0 ps", "invalid scoped name");
    CHECK(evaluate_rule_formulas("class.good ps = 1 ps\nbad ps = 0 ps").error == "invalid scoped name bad");
    refuses("class. ps = 0 ps", "invalid scoped name");
    refuses("class..a ps = 0 ps", "invalid scoped name");
    refuses("path.a ps 1 ps", "expected =");
    refuses(row + std::string(4096, ' '), "row too long");
    refuses(std::string(1024 * 1024 + 1, ' '), "table too large");
}

TEST_CASE("Nesting and reference chains have a shared stack bound", "[rule_formula]") {
    const std::string row = "region.a ps = ";
    refuses(row + std::string(100, '(') + "1 ps" + std::string(100, ')'), "too deep");
    refuses(row + std::string(100, '-') + "1 ps", "too deep");
    std::string chain;
    for (int i = 0; i < 100; ++i)
        chain += "path." + std::to_string(i) + " ps = path." + std::to_string(i + 1) + "\n";
    refuses(chain + "path.100 ps = 1 ps", "too deep");
}

}  // namespace
