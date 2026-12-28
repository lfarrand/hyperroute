// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

std::string pad(const std::string& number, const std::string& net, const std::string& type, double x = 0,
                const std::string& name = {}) {
    std::ostringstream o;
    o << "(pad \"" << number << "\" smd rect (at " << x << " 0) (size 0.4 0.4) (layers \"F.Cu\" \"F.Mask\")";
    if (!net.empty()) o << " (net \"" << net << "\")";
    if (!name.empty()) o << " (pinfunction \"" << name << "\")";
    if (!type.empty()) o << " (pintype \"" << type << "\")";
    o << " (uuid \"" << number << "-" << x << "\"))\n";
    return o.str();
}

std::string part(const std::string& ref, double x, const std::string& pads, const std::string& attr = "smd") {
    std::ostringstream o;
    o << "(footprint \"Lib:P\" (layer \"F.Cu\") (at " << x << " 10) (uuid \"" << ref << "\") (attr " << attr
      << ")\n(property \"Reference\" \"" << ref << "\") (property \"Value\" \"V-" << ref << "\")\n" << pads << ")\n";
    return o.str();
}

std::string board(const std::string& parts) {
    return "(kicad_pcb (version 20260206) (generator \"test\")\n(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) "
           "(25 \"Edge.Cuts\" user))\n" + parts + ")\n";
}

// An amplifier with a load. `inverting` is the net of pin 3, and `mark` follows its type.
std::string amplifier(const std::string& inverting, const std::string& mark = {}, const std::string& attr = "smd") {
    return board(part("U1", 10,
                      pad("1", "IN", "input", 0, "+") + pad("2", "GND", "power_in", 1, "V-") +
                          pad("3", inverting, "input" + mark, 2, "-") + pad("4", "OUT", "output", 3, "~") +
                          pad("5", "VCC", "power_in", 4, "V+"),
                      attr) +
                 part("R1", 20, pad("1", "OUT", "passive") + pad("2", "GND", "passive", 1)) +
                 part("R2", 30, pad("1", "IN", "passive") + pad("2", "VCC", "passive", 1)));
}

const std::string kOpenNet = "unconnected-(U1---Pad3)";

kr::OpenPinReport audit(const std::string& text) { return kr::audit_open_pins(kr::read_kicad_pcb(text)); }

// The faults of one part on a board where the net N has a pin of a second part.
std::size_t faults(const std::string& pads) {
    return audit(board(part("U1", 10, pads) + part("R1", 20, pad("1", "N", "passive")))).findings.size();
}

}  // namespace

TEST_CASE("An open amplifier input is a fault and a connected input is not", "[open-pins]") {
    const auto open = audit(amplifier(kOpenNet));
    REQUIRE(open.findings.size() == 1);
    CHECK(open.notes.empty());
    CHECK(std::string(open.status()) == "complete");
    CHECK(open.reason().empty());
    CHECK(open.pins_checked == 9);
    const auto& f = open.findings[0];
    CHECK(std::string(kr::open_pin_code_name(f.issue)) == "pin.open_input");
    CHECK(f.reference == "U1");
    CHECK(f.value == "V-U1");
    CHECK(f.pad_number == "3");
    CHECK(f.pin_function == "-");
    CHECK(f.pin_type == "input");
    CHECK(f.net_name == kOpenNet);
    CHECK(f.layer == "F.Cu");
    CHECK(f.position_um.x == 12000);
    CHECK(f.position_um.y == 10000);

    CHECK(audit(amplifier("OUT")).findings.empty());  // The correction of the real board.
    CHECK(audit(amplifier("")).findings.size() == 1);  // A pad without a net.
}

TEST_CASE("A no-connect mark and a part that is not fitted give no open pin", "[open-pins]") {
    CHECK(audit(amplifier(kOpenNet, "+no_connect")).findings.empty());
    CHECK(audit(amplifier("", "+no_connect")).findings.empty());
    CHECK(faults(pad("1", "", "no_connect")) == 0);
    const auto absent = audit(amplifier(kOpenNet, "", "smd dnp"));
    CHECK(absent.findings.empty());
    CHECK(absent.pins_checked == 4);  // The two resistors.
}

TEST_CASE("Only fitted parts in the selected assembly connect pins", "[open-pins][item529]") {
    const auto pcb = kr::read_kicad_pcb(board(
        R"((variants (variant (name "A")) (variant (name "B"))))" +
        part("U1", 10, pad("1", "A", "input") + R"((variant (name "A") (dnp no)) (variant (name "B") (dnp no)))",
             "smd dnp") +
        part("R1", 20, pad("1", "A", "passive") + R"((variant (name "A") (dnp yes)))")));
    kr::BoardAuditOptions options;
    auto& selected = options.assembly_variant.emplace();
    selected.project_json = R"({"schematic":{"variants":["A","B"]}})";
    selected.variant = "A";
    const auto a = kr::audit_board(pcb, nullptr, options).open_pins;
    REQUIRE(a.findings.size() == 1);
    CHECK(a.findings.front().reference == "U1");
    CHECK(a.pins_checked == 1);
    selected.variant = "B";
    const auto b = kr::audit_board(pcb, nullptr, options).open_pins;
    CHECK(b.findings.empty());
    CHECK(b.pins_checked == 2);
}

TEST_CASE("Each typed copper pad without a number has a separate entry", "[open-pins][item529]") {
    const auto pads = pad("", "N", "passive", 2) + pad("", "", "input", 1) + pad("", "", "", 3);
    const auto report = audit(board(part("U1", 10, pads)));
    REQUIRE(report.unnumbered.size() == 2);
    CHECK(report.unnumbered.front().pin_type == "input");
    CHECK(report.unnumbered.back().pin_type == "passive");
    CHECK(report.pins_checked == 0);
    CHECK(std::string(report.status()) == "not_run");
    CHECK(report.reason().find("2 typed pad(s) without a number") != std::string::npos);
    CHECK(audit(board(part("U1", 10, pads, "smd dnp"))).unnumbered.empty());
}

TEST_CASE("Pads with one number in one part are one pin", "[open-pins]") {
    const auto two = pad("7", "ALONE", "input", 1) + pad("7", "ALONE", "input", 0);
    const auto report = audit(board(part("U1", 10, two)));
    REQUIRE(report.findings.size() == 1);
    CHECK(report.pins_checked == 1);
    CHECK(report.findings[0].position_um.x == 10000);
    CHECK(faults(pad("7", "", "input") + pad("7", "N", "input", 1)) == 0);
    CHECK(faults(pad("7", "N", "input") + pad("7", "", "input", 1)) == 0);
    CHECK(faults(pad("7", "", "input") + pad("7", "", "input+no_connect", 1)) == 0);
    CHECK(faults(pad("7", "A", "input") + pad("8", "A", "input", 1)) == 0);  // Two pins on one net.
    // The same number in a second part with the same reference is a different pin.
    CHECK(audit(board(part("U1", 10, two) + part("U1", 20, two))).findings.empty());
}

TEST_CASE("A pad without a number connects a different part only", "[open-pins]") {
    CHECK(faults(pad("1", "A", "input") + pad("", "A", "", 1)) == 1);
    CHECK(audit(board(part("U1", 10, pad("1", "A", "input")) + part("H1", 20, pad("", "A", "")))).findings.empty());
    // A hole without copper is not a pin and connects nothing.
    CHECK(audit(board(part("U1", 10, pad("1", "A", "input")) +
                      part("H1", 20, "(pad \"1\" np_thru_hole circle (at 0 0) (size 1 1) (drill 1) "
                                     "(layers \"*.Cu\") (net \"A\"))\n")))
              .findings.size() == 1);
}

TEST_CASE("Only an open input is a fault, and an open pin that can drive is a note", "[open-pins]") {
    for (const auto* type : {"input", "power_in"}) CHECK(faults(pad("1", "", type)) == 1);
    for (const auto* type : {"output", "tri_state", "bidirectional", "open_collector", "open_emitter", "power_out"}) {
        INFO(type);
        const auto report = audit(board(part("U1", 10, pad("1", "", type))));
        CHECK(report.findings.empty());
        REQUIRE(report.notes.size() == 1);
        CHECK(std::string(kr::open_pin_code_name(report.notes[0].issue)) == "pin.open_output");
    }
    for (const auto* type : {"passive", "free", "unspecified", "no_connect"}) {
        INFO(type);
        const auto report = audit(board(part("U1", 10, pad("1", "", type))));
        CHECK(report.findings.empty());
        CHECK(report.notes.empty());
    }
}

TEST_CASE("A board without pin types does not pass the open pin check", "[open-pins]") {
    const auto none = kr::read_kicad_pcb(board(part("U1", 10, pad("1", "", "")) + part("R1", 20, pad("1", "N", ""))));
    const auto result = kr::run_unified_board_audit(none);
    CHECK(std::string(result.board_audit.open_pins.status()) == "not_run");
    CHECK(result.board_audit.open_pins.pins_without_type == 2);
    const auto& skipped = result.verdict.checks_not_run;
    CHECK(std::count(skipped.begin(), skipped.end(), "open_pins") == 1);
    CHECK(kr::format_unified_audit_json(result).find("The check did not run") != std::string::npos);
    CHECK(kr::render_unified_audit_html(result).find("This is not a pass.") != std::string::npos);

    const auto some = kr::read_kicad_pcb(board(part("U1", 10, pad("1", "", "") + pad("2", "", "input", 1))));
    const auto partial = kr::run_unified_board_audit(some);
    CHECK(std::string(partial.board_audit.open_pins.status()) == "partial");
    CHECK(partial.board_audit.open_pins.findings.size() == 1);
    CHECK(partial.board_audit.open_pins.reason().find("1 pin(s) without a pin type") != std::string::npos);
    const auto& rest = partial.verdict.checks_not_run;
    CHECK(std::count(rest.begin(), rest.end(), "open_pins") == 0);
}

TEST_CASE("The pads of a part that is not fitted count as a connection", "[open-pins]") {
    const auto input = part("U1", 10, pad("1", "A", "input"));
    CHECK(audit(board(input)).findings.size() == 1);
    CHECK(audit(board(input + part("R9", 20, pad("1", "A", "passive"), "smd dnp"))).findings.empty());
}

TEST_CASE("The types of all pads of a pin count, and the input is first", "[open-pins]") {
    const std::vector<std::string> pads = {pad("7", "", "output", 0), pad("7", "", "input", 1), pad("7", "", "passive", 2)};
    for (const auto& order : {std::vector<int>{0, 1, 2}, {1, 0, 2}, {2, 1, 0}}) {
        const auto report = audit(board(part("U1", 10, pads[order[0]] + pads[order[1]] + pads[order[2]])));
        CHECK(report.pins_checked == 1);
        CHECK(report.notes.empty());
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].pin_type == "input");
        CHECK(report.findings[0].position_um.x == 11000);  // The position of the input pad.
    }
}

TEST_CASE("The position of an open pin is that of its first pad in X order", "[open-pins]") {
    const std::vector<std::string> pads = {pad("7", "", "input", 2), pad("7", "", "input", 1), pad("7", "", "input", 3)};
    for (const auto& order : {std::vector<int>{0, 1, 2}, {1, 0, 2}, {2, 0, 1}}) {
        const auto report = audit(board(part("U1", 10, pads[order[0]] + pads[order[1]] + pads[order[2]])));
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].position_um.x == 11000);
    }
}

TEST_CASE("A pad without copper is not a pin", "[open-pins]") {
    const auto report = audit(board(part("U1", 10, "(pad \"9\" smd rect (at 0 0) (size 1 1) (layers \"F.Paste\") "
                                                   "(pintype \"input\"))\n")));
    CHECK(report.findings.empty());
    CHECK(report.pins_checked == 0);
}

TEST_CASE("Each open pin report has the inputs, the notes and the position", "[open-pins]") {
    const auto pcb = kr::read_kicad_pcb(board(part("U1", 10, pad("1", "", "input", 2.5, "A<B&C") +
                                                                 pad("2", "", "output", 3) + pad("3", "", "tri_state", 4))));
    const auto result = kr::run_unified_board_audit(pcb);
    const auto& reasons = result.verdict.reasons;
    CHECK(std::count(reasons.begin(), reasons.end(), "open_input_pins=1") == 1);  // Without the two notes.
    for (const auto& json : {kr::format_unified_audit_json(result), kr::format_board_audit_json(result.board_audit)}) {
        CHECK(json.find("\"open_pins\": {\"status\":\"complete\"") != std::string::npos);
        CHECK(json.find("\"position_mm\":[12.5,10],\"pin_uuid\":\"1-2.5\"") != std::string::npos);
    }
    const auto html = kr::render_unified_audit_html(result);
    CHECK(html.find("<code>A&lt;B&amp;C</code>") != std::string::npos);
    CHECK(html.find("A<B&C") == std::string::npos);
    CHECK(html.find("(12.500, 10.000) F.Cu") != std::string::npos);
}

TEST_CASE("The order of the parts and the pads does not change the open pin report", "[open-pins]") {
    const std::vector<std::string> pads = {pad("2", "", "input", 1), pad("1", "", "input"), pad("9", "", "output", 2)};
    const auto forward = board(part("U1", 10, pads[0] + pads[1] + pads[2]) + part("U2", 20, pads[1] + pads[2]));
    const auto reverse = board(part("U2", 20, pads[2] + pads[1]) + part("U1", 10, pads[2] + pads[1] + pads[0]));
    const auto a = kr::format_open_pins_json(audit(forward));
    CHECK(a == kr::format_open_pins_json(audit(reverse)));
    CHECK(audit(forward).findings.size() == 3);
}

TEST_CASE("Open pin reports keep the verdict and are identical at one and four threads", "[open-pins]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "kr_test_open_pins_379";
    fs::create_directories(dir);
    const auto path = (dir / "amp.kicad_pcb").string();
    const auto json = (dir / "audit.json").string();
    const auto html = (dir / "audit.html").string();
    auto read = [](const std::string& name) {
        std::ifstream in(name, std::ios::binary);
        std::ostringstream data;
        data << in.rdbuf();
        return data.str();
    };
    struct Result {
        int code;
        std::string verdict, json, html, summary;
    };
    auto run = [&](const std::string& text, const char* threads) {
        std::ofstream(path, std::ios::binary) << text;
        std::ostringstream out, err;
        const int code = kr::run_cli({"--pcb-in", path, "--threads", threads, "--audit-board", "--audit-json", json,
                                      "--report-html", html}, out, err);
        INFO(err.str());
        kr::detail::JsonValue root;
        std::string error;
        const auto text_json = read(json);
        REQUIRE(kr::detail::StrictJsonParser(text_json).parse(root, error));
        return Result{code, root.obj_val.at("verdict").obj_val.at("verdict").str_val, text_json, read(html), out.str()};
    };
    // Without a net, pin 3 adds no connection. Only the mark is different between the two boards.
    const auto open = run(amplifier("", ""), "1");
    const auto marked = run(amplifier("", "+no_connect"), "1");
    CHECK(open.code == marked.code);
    CHECK(open.verdict == marked.verdict);
    CHECK(open.json.find("\"open_input_pins=1\"") != std::string::npos);
    CHECK(marked.json.find("open_input_pins") == std::string::npos);
    CHECK(open.json.find("\"code\":\"pin.open_input\",\"reference\":\"U1\"") != std::string::npos);
    CHECK(open.html.find("<code>pin.open_input</code></td><td>U1 V-U1</td><td><code>3</code>") != std::string::npos);
    CHECK(marked.html.find("pin.open_input") == std::string::npos);
    CHECK(open.summary.find("open_inputs=1 (complete)") != std::string::npos);
    const auto four = run(amplifier("", ""), "4");
    CHECK(four.json == open.json);
    CHECK(four.html == open.html);
    // The summary gives the number of the pins that the check did not examine.
    const auto partial = run(board(part("U1", 10, pad("1", "", "") + pad("2", "", "", 1) + pad("3", "", "input", 2))), "1");
    CHECK(partial.summary.find("open_inputs=1 (partial, 2 pins without a type), ") != std::string::npos);
    const auto missing = run(board(part("U1", 10, pad("", "N", "input") + pad("2", "", "passive", 1)
                                                     + pad("3", "", "", 2))), "1");
    CHECK(missing.json.find("\"unnumbered\":[") != std::string::npos);
    CHECK(missing.html.find("pin.missing_number") != std::string::npos);
    CHECK(missing.summary.find("partial, 1 pins without a type, 1 typed pads without a number") != std::string::npos);
    fs::remove_all(dir);
}
