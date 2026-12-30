// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/ai_schematic_copilot.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
using namespace kr;
using Kind = SchematicPatchProposal::Operation::Kind;

struct Sheet {
    SchematicProjectSpec project;
    SchematicIntent intent;

    Sheet() {
        project.project_name = "schematic";
        intent.root = project.root_sheet.file_name;
        // Test symbols are unrotated, with two contacts three grid steps
        // from the centre. Read the actual symbol positions on every trial.
        intent.contacts = [](std::string_view text) {
            SchematicIntent::Contacts result;
            const auto sheet = parse_sexpr(text);
            for (const auto* symbol : sheet.find_all("symbol")) {
                const auto* at = symbol->find("at");
                const auto ref = symbol->find("property")->atom_at(2);
                const double x = at->number_at(1), y = at->number_at(2);
                const double dx = ref.starts_with('D') ? 3.81 : 0;
                const double dy = ref.starts_with('D') ? 0 : 3.81;
                result[{ref, "1"}] = {x - dx, y - dy};
                result[{ref, "2"}] = {x + dx, y + dy};
            }
            return result;
        };
    }

    void part(std::string ref, std::string value, std::string a, std::string b, double x = 50.8,
              double y = 50.8, std::string first = {}, std::string second = {}) {
        auto& sheet = project.root_sheet;
        const auto code = ref[0];
        const bool passive = code == 'R' || code == 'C' || code == 'D';
        SchematicSymbol symbol;
        symbol.lib_id = "Device:" + ref.substr(0, 1);
        if (!passive) {
            auto lib = *builtin_schematic_lib_symbol("Device:R");
            lib.lib_id = symbol.lib_id = "Test:" + ref;
            lib.pins[0].name = first;
            lib.pins[1].name = second;
            sheet.lib_symbols.push_back(lib);
        }
        symbol.reference = ref;
        symbol.value = value;
        symbol.x_mm = x;
        symbol.y_mm = y;
        sheet.symbols.push_back(symbol);
        auto label = [&](const std::string& net, double offset) {
            double px = x + (code == 'D' ? offset : 0), py = y + (code == 'D' ? 0 : offset);
            if (net.starts_with('/')) sheet.labels.push_back({net.substr(1), px, py, 0, 1.27, "left bottom", {}});
            else if (!net.empty()) sheet.global_labels.push_back({net, "passive", px, py, 0, 1.27, "left", {}});
        };
        label(a, -3.81);
        label(b, 3.81);
    }

    SchematicEditor editor() const {
        const auto files = generate_schematic_project(project);
        return {intent.root, {{intent.root, files.front().content}}};
    }

    SchematicAdvice check() const { return audit_schematic(editor(), intent); }
};

bool has(const SchematicAdvice& advice, const std::string& code) {
    return std::any_of(advice.findings.begin(), advice.findings.end(), [&](const auto& f) { return f.code == code; });
}

SchematicPatchProposal fix(const SchematicAdvice& advice, const std::string& code) {
    INFO(advice.to_json());
    for (const auto& f : advice.findings) {
        if (f.code == code) {
            REQUIRE(f.patch);
            return *f.patch;
        }
    }
    FAIL("Expected " << code);
    return {};
}

TEST_CASE("Missing live or trial contact evidence fails closed", "[item772]") {
    Sheet s;
    s.part("U1", "Bus", "SDA", "3V3");
    s.intent.buses["SDA"] = {"3V3"};
    const auto contacts = s.intent.contacts;
    s.intent.contacts = [contacts](std::string_view text) {
        auto points = contacts(text);
        points.erase({"R1", "1"});
        return points;
    };
    const auto advice = s.check();
    REQUIRE(advice.findings.size() == 1);
    CHECK_FALSE(advice.findings.front().patch);
    s.intent.contacts = {};
    CHECK_THROWS_AS(s.check(), std::invalid_argument);
}

TEST_CASE("Open drain limits use rise time and sink current, with one atomic undo", "[item772]") {
    Sheet s;
    s.part("U1", "Bus", "/SDA", "SCL");
    s.part("R1", "1k", "3V3", "GND", 80);
    s.intent.buses["/SDA"] = {"3V3", 3.3, 100, I2cSpeed::standard};
    s.intent.buses["SCL"] = {"3V3", 3.3, 100, I2cSpeed::fast};
    auto e = s.editor();
    const auto original = e.files();
    const auto report = audit_schematic(e, s.intent);
    REQUIRE(report.findings.size() == 2);
    auto patch = fix(report, "pull_up");
    CHECK(patch.sheet_sha256.size() == 64);
    CHECK(patch.before.size() == 2);
    CHECK(patch.after.size() == 1);
    REQUIRE(patch.operations.size() == 5);
    CHECK(patch.operations.front().kind == Kind::add_symbol);
    CHECK(patch.operations.front().ref == "R2");
    CHECK(patch.operations.front().value == "11000");
    REQUIRE(report.findings.back().patch);
    CHECK(report.findings.back().patch->operations.front().value == "3300");
    for (const auto& op : patch.operations) {
        for (double mm : {op.x_mm, op.y_mm, op.end_x_mm, op.end_y_mm})
            CHECK(std::abs(mm / 1.27 - std::round(mm / 1.27)) < 1e-8);
    }
    auto bad = patch;
    bad.operations[2].value = "GND";
    CHECK_FALSE(apply_schematic_patch(e, s.intent, bad));
    CHECK(e.files() == original);
    REQUIRE(apply_schematic_patch(e, s.intent, patch));
    CHECK(audit_schematic(e, s.intent).findings.size() == 1);
    REQUIRE(e.undo());
    CHECK(e.files() == original);
    CHECK_FALSE(e.undo());
    CHECK_FALSE(apply_schematic_patch(e, s.intent, patch));
}

TEST_CASE("Impossible or unknown pull-up limits give advice only", "[item772]") {
    Sheet s;
    s.part("U1", "Bus", "DATA", "3V3");
    s.intent.pins[{"U1", "1"}].open_drain = true;
    REQUIRE(has(s.check(), "pull_up"));
    auto& bus = s.intent.buses["DATA"];
    bus = {"3V3", 3.3, 100, I2cSpeed::fast_plus};
    CHECK(fix(s.check(), "pull_up").operations.front().value == "1300");
    bus.capacitance_pf = 400;
    CHECK_FALSE(s.check().findings.front().patch);
    bus.capacitance_pf = 0;
    CHECK_FALSE(s.check().findings.front().patch);
    bus = {"5V", 3.3};
    CHECK_FALSE(s.check().findings.front().patch);
    bus = {"VIN"};
    CHECK_FALSE(s.check().findings.front().patch);
    bus = {"3V3"};
    s.intent.pins[{"U1", "1"}].max_input_v = 1.8;
    CHECK(has(s.check(), "domain"));
    s.intent.pins[{"U1", "1"}].max_input_v = 3.3;
    s.part("R1", "10k", "3V3", "DATA", 70);
    REQUIRE(has(s.check(), "pull_up"));
    CHECK_FALSE(s.check().findings.front().patch);
    s.part("R2", "4.7k", "5V", "DATA", 90);
    CHECK(s.check().findings.front().reason.find("R2") != std::string::npos);
}

TEST_CASE("Bypass ceramics must be local, populated and distinct per pin", "[item772]") {
    Sheet s;
    s.part("U1", "IC", "3V3", "3V3", 50.8, 50.8, "VDD", "VCC");
    s.part("C1", "100nF X7R", "3V3", "GND", 90);
    s.part("C2", "100nF film", "3V3", "GND", 45);
    s.part("C3", "100nF X7R", "GND", "3V3", 42);
    s.project.root_sheet.symbols.back().dnp = true;
    REQUIRE(s.check().findings.size() == 2);
    s.part("C4", "100 nF ceramic", "GND", "3V3", 47);
    auto advice = s.check();
    REQUIRE(advice.findings.size() == 1);
    CHECK(fix(advice, "decoupling").after.empty());
    s.intent.decoupling_radius_mm = 2;
    CHECK_FALSE(s.check().findings.front().patch);
}

TEST_CASE("Divider audit checks the actual legs and verifies the preferred pair", "[item772]") {
    Sheet s;
    s.part("U1", "buck", "FB", "3V3");
    s.part("R1", "10k", "3V3", "FB", 75);
    auto& fb = s.intent.feedback[{"U1", "1"}];
    fb = {"3V3", 0.8};
    REQUIRE(has(s.check(), "feedback"));
    CHECK_FALSE(s.check().findings.front().patch);
    s.part("R2", "10k", "FB", "GND", 95);
    auto patch = fix(s.check(), "feedback");
    CHECK(patch.operations.front().kind == Kind::update_value);
    CHECK(patch.operations.front().value == "30900");
    CHECK(patch.after.empty());
    fb.series = FeedbackIntent::Series::e24;
    patch = fix(s.check(), "feedback");
    REQUIRE(patch.operations.size() == 2);
    auto e = s.editor();
    REQUIRE(apply_schematic_patch(e, s.intent, patch));
    CHECK(audit_schematic(e, s.intent).findings.empty());
    CHECK(e.undo());
    CHECK(e.files() == s.editor().files());
    fb.reference_v = 1.683;
    CHECK(s.check().findings.empty());
    fb.reference_v = 1.684;
    CHECK(has(s.check(), "feedback"));
    fb.reference_v = 1e-9;
    CHECK_FALSE(s.check().findings.front().patch);
}

TEST_CASE("Named rails support LDO feedback at 5V and 1V8", "[item772]") {
    for (const std::string rail : {"5V", "1V8"}) {
        Sheet s;
        s.part("U1", "LDO", "FB", rail);
        s.part("R1", "10k", rail, "FB", 75);
        s.part("R2", "10k", "FB", "GND", 95);
        s.intent.feedback[{"U1", "1"}] = {rail, 0.8};
        CHECK(fix(s.check(), "feedback").after.empty());
    }
}

TEST_CASE("Connector clamps require the intended polarity and host part selection", "[item772]") {
    Sheet s;
    s.part("J1", "USB", "D+", "VBUS");
    s.part("D1", "TVS", "GND", "D+", 75);
    s.part("D2", "ESD", "VBUS", "GND", 95);
    REQUIRE(s.check().findings.size() == 1);
    CHECK_FALSE(s.check().findings.front().patch);
    s.intent.pins[{"J1", "1"}].tvs_value = "ApprovedClamp";
    CHECK(fix(s.check(), "esd").after.empty());
}

TEST_CASE("Drive paths distinguish a series element from a shared shunt", "[item772]") {
    Sheet s;
    s.part("Q1", "FET", "GATE", "GND", 50, 50, "G");
    s.part("D1", "LED", "GND", "ANODE", 80);
    s.part("U1", "drive", "OUT", "OUT2", 110);
    REQUIRE(has(s.check(), "gate_series"));
    REQUIRE(has(s.check(), "led_series"));
    s.part("R1", "1k", "OUT", "ANODE", 130);
    s.part("R2", "22", "GATE", "OUT2", 150);
    CHECK(s.check().findings.empty());
    s.part("U2", "receiver", "GATE", "", 170);
    CHECK(has(s.check(), "gate_series"));
}

TEST_CASE("A gate pull-down is not a series path and a named rail can exceed a pin limit", "[item772]") {
    Sheet s;
    s.part("Q1", "FET", "GATE", "GND", 50, 50, "Gate");
    s.part("R1", "100k", "GND", "GATE", 80);
    s.part("U1", "IC", "5V", "GND", 110);
    s.intent.pins[{"U1", "1"}].max_input_v = 3.3;
    CHECK(has(s.check(), "gate_series"));
    CHECK(has(s.check(), "domain"));
}

TEST_CASE("Grounded queries check every tuple and tolerate only rated inputs", "[item772]") {
    Sheet s;
    s.part("U1", "drive", "DATA", "GND");
    s.part("U2", "input", "DATA", "GND", 90);
    s.intent.pins[{"U1", "1"}].driver_v = 5;
    auto& limit = s.intent.pins[{"U2", "1"}].max_input_v;
    limit = 5;
    CHECK(s.check().findings.empty());
    limit = 3.3;
    auto e = s.editor();
    auto failed = audit_schematic(e, s.intent, "?", [](auto, auto) -> std::vector<CopilotCitation> {
        throw std::runtime_error("offline");
    });
    CHECK(failed.answer.empty());
    CHECK(has(failed, "domain"));
    auto select = [](auto q, const auto& rows) {
        CHECK(q == "Why?");
        CHECK(rows.size() == 4);
        return std::vector<CopilotCitation>{{"U2", "1", "DATA"}};
    };
    const auto result = audit_schematic(e, s.intent, "Why?", select);
    CHECK(has(result, "domain"));
    CHECK(result.answer.find("5 V") != std::string::npos);
    const auto repeated = audit_schematic(e, s.intent, "Why?", [](auto, const auto&) {
        return std::vector<CopilotCitation>(4, {"U2", "1", "DATA"});
    });
    CHECK(repeated.citations == result.citations);
    CHECK(repeated.answer == result.answer);
    CHECK(result.to_json() == audit_schematic(e, s.intent, "Why?", select).to_json());
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(result.to_json()).parse(parsed, error));
    CHECK(parsed.obj_val.at("schema_version").int_val == 1);
    for (const auto& bad : std::vector<CopilotCitation>{{"U3","1","DATA"}, {"U1","9","DATA"},
                                                        {"U1","1","GND"}, {"U1","1","NO"}}) {
        auto reject = audit_schematic(e, s.intent, "?", [&](auto, auto rows) {
            rows.push_back(bad);
            return rows;
        });
        CHECK(reject.answer.empty());
        CHECK(reject.citations.empty());
    }
}
}  // namespace
