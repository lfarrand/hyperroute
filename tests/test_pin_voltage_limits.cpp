// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Input pin voltage limits in each power state (Plan Item 204).
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "dc_cases.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/pin_voltage_limits.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/vmin_signoff.hpp"

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;
using namespace kr;

namespace {

// U1 is the device: pin 1 is the local supply, pin 2 is ground, pin 3 is strapped to the live
// rail at J1-3 and pin 4 has pull-up R1 to the same rail. R2 is a pull-up that is not fitted.
const std::string kBoard = R"((kicad_pcb (version 20241229) (generator "hyperroute_test")
  (general (thickness 1.6))
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "VLOCAL") (net 2 "GND") (net 3 "VLIVE") (net 4 "EN")
  (gr_rect (start 0 0) (end 20 10) (layer "Edge.Cuts"))
  (footprint "Test:Conn" (layer "F.Cu") (at 2 3)
    (property "Reference" "J1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "VLOCAL"))
    (pad "2" smd rect (at 0 4) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND"))
    (pad "3" smd rect (at 0 2) (size 0.5 0.5) (layers "F.Cu") (net 3 "VLIVE"))
    (pad "4" smd rect (at 0 5) (size 0.5 0.5) (layers "F.Cu"))
  )
  (footprint "Test:Hub" (layer "F.Cu") (at 16 3)
    (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "VLOCAL"))
    (pad "2" smd rect (at 0 4) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND"))
    (pad "3" smd rect (at 0 2) (size 0.5 0.5) (layers "F.Cu") (net 3 "VLIVE"))
    (pad "4" smd rect (at 0 3) (size 0.5 0.5) (layers "F.Cu") (net 4 "EN"))
  )
  (footprint "Test:Res" (layer "F.Cu") (at 10 5)
    (property "Reference" "R1")
    (pad "1" smd rect (at -1 0) (size 0.4 0.4) (layers "F.Cu") (net 3 "VLIVE"))
    (pad "2" smd rect (at 1 0) (size 0.4 0.4) (layers "F.Cu") (net 4 "EN"))
  )
  (footprint "Test:Res" (layer "F.Cu") (at 10 8)
    (property "Reference" "R2")
    (attr smd dnp)
    (pad "1" smd rect (at -1 0) (size 0.4 0.4) (layers "F.Cu") (net 3 "VLIVE"))
    (pad "2" smd rect (at 1 0) (size 0.4 0.4) (layers "F.Cu") (net 4 "EN"))
  )
  (segment (start 2 3) (end 16 3) (width 0.5) (layer "F.Cu") (net 1))
)
)";

ThermalDcBoard test_board() { return ThermalDcBoard::from_kicad_pcb(read_kicad_pcb(kBoard)); }

// The plan's example: 3.3 V at the input, limits of 6 V and the supply plus 0.3 V.
PinVoltageCheckSpec strap(std::int64_t supply_min, std::int64_t supply_max) {
    PinVoltageCheckSpec s;
    s.state = PowerState::Startup;
    s.input = {"U1", "3"};
    s.input_bounds = {3'300'000, 3'300'000};
    s.supply = PadRef{"U1", "1"};
    s.supply_bounds = {supply_min, supply_max};
    s.reference = PadRef{"U1", "2"};
    s.drive = PinDriveSpec{DrivePath::DirectStrap, PadRef{"J1", "3"}, "", DriveState::Active, false};
    s.maximum = {6'000'000, "sheet A, table 5"};
    s.above_supply = {300'000, "sheet A, table 6"};
    return s;
}

PinVoltageCheckSpec pull_up() {
    auto s = strap(3'000'000, 3'000'000);
    s.input = {"U1", "4"};
    s.drive = PinDriveSpec{DrivePath::PullUp, PadRef{"J1", "3"}, "R1", DriveState::Active, true};
    return s;
}

PinVoltageCheckResult check(const PinVoltageCheckSpec& spec) {
    const auto results = check_pin_voltages(test_board(), {spec});
    REQUIRE(results.size() == 1);
    return results.front();
}

void check_gaps(const PinVoltageCheckSpec& spec, const std::vector<PinVoltageGap>& expected) {
    const auto r = check(spec);
    CHECK(r.verdict == PinVoltageVerdict::Unassessed);
    CHECK(r.gaps == expected);
    CHECK_FALSE(pin_voltages_passed({r}));
    const auto text = pin_voltage_message(r);
    const auto json = format_pin_voltage_json({r});
    for (const auto gap : expected) {
        CHECK_THAT(text, ContainsSubstring(pin_voltage_gap_reason_name(gap)));
        CHECK_THAT(json, ContainsSubstring(pin_voltage_gap_reason_name(gap)));
    }
}

void rejects(const PinVoltageCheckSpec& spec, const std::string& text) {
    CHECK_THROWS_MATCHES(check_pin_voltages(test_board(), {spec}), std::invalid_argument,
                         MessageMatches(ContainsSubstring(text)));
}

// One DC case on VLOCAL with the given `pin_voltage_states` value.
std::string dc_input(const std::string& states) {
    return R"({"schema_version":1,"grid_pitch_um":500,"cases":[{"name":"Local","net":"VLOCAL",
        "reference":{"ref":"J1","pin":"1"},"terminals":[{"ref":"U1","pin":"1","current_a":-0.1}])" +
           (states.empty() ? "" : ",\"pin_voltage_states\":" + states) + "}]}";
}

std::string json_check(const std::string& supply_min, const std::string& supply_max) {
    return R"({"input":{"ref":"U1","pin":"3","min_uv":3300000,"max_uv":3300000},
        "supply":{"ref":"U1","pin":"1","min_uv":)" + supply_min + ",\"max_uv\":" + supply_max + R"(},
        "reference":{"ref":"U1","pin":"2"},
        "drive":{"path":"direct_strap","source":{"ref":"J1","pin":"3"},"state":"active"},
        "maximum":{"uv":6000000,"source":"sheet <A>"},
        "above_supply":{"uv":300000,"source":"sheet \"B\""}})";
}

struct TempFolder {
    std::filesystem::path dir;
    TempFolder() : dir(std::filesystem::temp_directory_path() / "kr_pin_voltage_test") {
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
    ~TempFolder() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::string at(const std::string& name) const { return (dir / name).string(); }
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream file(dir / name, std::ios::binary);
        file << text;
        file.close();
        return at(name);
    }
    std::string read(const std::string& name) const {
        std::ifstream file(dir / name, std::ios::binary);
        std::ostringstream text;
        text << file.rdbuf();
        file.close();
        return text.str();
    }
};

}  // namespace

TEST_CASE("pin voltage: the lower limit decides at 1 uV", "[pin_voltage][item204]") {
    const auto pass = check(strap(3'000'000, 3'000'000));
    CHECK(pass.verdict == PinVoltageVerdict::Pass);
    CHECK(pass.worst_margin_uv == 0);
    CHECK(pass.limit_at_min_supply_uv == 3'300'000);
    CHECK_FALSE(pass.maximum_governs);
    CHECK(pin_voltages_passed({pass}));
    CHECK_THAT(pin_voltage_message(pass), ContainsSubstring("The margin is 0.000000 V."));

    const auto definite = check(strap(2'999'999, 2'999'999));
    CHECK(definite.verdict == PinVoltageVerdict::DefiniteExcess);
    CHECK(definite.worst_margin_uv == -1);
    CHECK(definite.best_margin_uv == -1);
    CHECK_THAT(pin_voltage_message(definite), ContainsSubstring("The best margin is -0.000001 V."));

    const auto possible = check(strap(2'900'000, 3'100'000));
    CHECK(possible.verdict == PinVoltageVerdict::PossibleExcess);
    CHECK(possible.limit_at_min_supply_uv == 3'200'000);
    CHECK(possible.limit_at_max_supply_uv == 3'400'000);
    CHECK(possible.worst_margin_uv == -100'000);
    CHECK(possible.best_margin_uv == 100'000);

    // The lowest input is at the limit for the highest supply. Thus the excess is not definite.
    CHECK(check(strap(2'999'999, 3'000'000)).verdict == PinVoltageVerdict::PossibleExcess);

    auto fixed = strap(6'000'000, 6'000'000);
    fixed.input_bounds = {6'100'000, 6'100'000};
    const auto over = check(fixed);
    CHECK(over.verdict == PinVoltageVerdict::DefiniteExcess);
    CHECK(over.maximum_governs);
    CHECK(over.worst_margin_uv == -100'000);

    // An input range can also cross the limit at a fixed supply.
    fixed.input_bounds = {6'000'000, 6'100'000};
    CHECK(check(fixed).verdict == PinVoltageVerdict::PossibleExcess);

    // Both limits are equal at 5.7 V. The report names the fixed maximum.
    fixed.supply_bounds = {5'700'000, 5'700'000};
    CHECK(check(fixed).maximum_governs);

    auto extreme = strap(kMaxPinMicrovolts, kMaxPinMicrovolts);
    extreme.above_supply.uv = kMaxPinMicrovolts;
    extreme.maximum.uv = kMaxPinMicrovolts;
    extreme.input_bounds = {-kMaxPinMicrovolts, -kMaxPinMicrovolts};
    CHECK(check(extreme).worst_margin_uv == 2 * kMaxPinMicrovolts);
}

TEST_CASE("pin voltage: missing data is never a pass", "[pin_voltage][item204]") {
    using Gap = PinVoltageGap;
    auto s = strap(3'000'000, 3'000'000);
    s.drive->state = DriveState::Unknown;
    check_gaps(s, {Gap::DriveStateUnknown});
    CHECK_THAT(pin_voltage_message(check(s)),
               ContainsSubstring("not assessed (pin_voltage.drive_state_unknown)."));

    s = pull_up();
    CHECK(check(s).verdict == PinVoltageVerdict::Pass);
    s.drive->load_included = false;
    check_gaps(s, {Gap::PullUpLoadUnknown});

    s = strap(3'000'000, 3'000'000);
    s.reference.reset();
    check_gaps(s, {Gap::ReferenceMissing});
    s = strap(3'000'000, 3'000'000);
    s.supply.reset();
    check_gaps(s, {Gap::SupplyPinMissing});

    // An inactive rail is not at zero. It needs bounds.
    s = strap(3'000'000, 3'000'000);
    s.drive->state = DriveState::Inactive;
    CHECK(check(s).verdict == PinVoltageVerdict::Pass);
    s.input_bounds = {};
    check_gaps(s, {Gap::InputBoundsMissing});
    s = strap(3'000'000, 3'000'000);
    s.input_bounds.max_uv.reset();
    check_gaps(s, {Gap::InputBoundsMissing});
    s = strap(3'000'000, 3'000'000);
    s.supply_bounds.min_uv.reset();
    check_gaps(s, {Gap::SupplyBoundsMissing});

    s = strap(3'000'000, 3'000'000);
    s.above_supply.uv.reset();
    check_gaps(s, {Gap::LimitMissing});
    s = strap(3'000'000, 3'000'000);
    s.maximum.source.clear();
    check_gaps(s, {Gap::LimitSourceMissing});
    s = strap(3'000'000, 3'000'000);
    s.above_supply.source.clear();
    check_gaps(s, {Gap::LimitSourceMissing});

    // An incomplete path still binds the pads that it names.
    s = strap(3'000'000, 3'000'000);
    s.drive->source.reset();
    check_gaps(s, {Gap::DrivePathIncomplete});
    s = strap(3'000'000, 3'000'000);
    s.drive->path.reset();
    check_gaps(s, {Gap::DrivePathIncomplete});
    s = pull_up();
    s.drive->resistor.clear();
    check_gaps(s, {Gap::DrivePathIncomplete});

    s = pull_up();
    s.drive->resistor = "R2";
    check_gaps(s, {Gap::PartNotFitted});

    PinVoltageCheckSpec bare;
    bare.input = {"U1", "3"};
    check_gaps(bare, {Gap::DrivePathIncomplete, Gap::DriveStateUnknown, Gap::InputBoundsMissing,
                      Gap::SupplyPinMissing, Gap::ReferenceMissing, Gap::LimitMissing});
}

TEST_CASE("pin voltage: input that contradicts the board is an error", "[pin_voltage][item204]") {
    const auto good = strap(3'000'000, 3'000'000);
    auto s = good;
    s.input = {"U1", "9"};
    rejects(s, "missing or unconnected pad U1-9");
    s = good;
    s.input = {"J1", "4"};
    rejects(s, "missing or unconnected pad J1-4");
    s = good;
    s.supply = s.input;
    rejects(s, "supply pin is the input pin U1-3");
    s = good;
    s.reference = PadRef{"J1", "1"};
    rejects(s, "share net VLOCAL");
    s = good;
    s.drive->source = PadRef{"J1", "1"};
    rejects(s, "no direct strap from J1-1 on VLOCAL");
    s = good;
    s.drive->source = s.input;
    rejects(s, "strap source is the input pin");
    s = good;
    s.drive->resistor = "R1";
    rejects(s, "apply only to a pull-up");
    s = good;
    s.drive->load_included = true;
    rejects(s, "apply only to a pull-up");

    for (const std::string resistor : {"J1", "U1", "R9"}) {
        s = pull_up();
        s.drive->resistor = resistor;
        rejects(s, "resistor " + resistor + " does not connect VLIVE to U1-4");
    }
    s = pull_up();
    s.drive->source = PadRef{"R1", "2"};
    rejects(s, "does not connect EN to U1-4");

    s = good;
    s.input_bounds = {2, 1};
    rejects(s, "input voltage of U1-3 minimum exceeds its maximum");
    s = good;
    s.supply_bounds.max_uv = kMaxPinMicrovolts + 1;
    rejects(s, "supply voltage for U1-3 maximum is out of range");
    s = good;
    s.maximum.uv = -kMaxPinMicrovolts - 1;
    rejects(s, "maximum of U1-3 is out of range");
    s = good;
    s.above_supply.uv = -1;
    rejects(s, "negative offset");

    CHECK_THROWS_MATCHES(check_pin_voltages(test_board(), {good, good}), std::invalid_argument,
                         MessageMatches(ContainsSubstring("repeated check of U1-3 in startup")));

    // One pad number on two nets does not identify a pin.
    auto board = test_board();
    auto twin = *std::find_if(board.pads.begin(), board.pads.end(),
                              [](const CopperPad& p) { return p.ref == "U1" && p.pin == "3"; });
    board.pads.push_back(twin);
    CHECK(check_pin_voltages(board, {good}).front().verdict == PinVoltageVerdict::Pass);
    board.pads.back().net = "EN";
    CHECK_THROWS_MATCHES(check_pin_voltages(board, {good}), std::invalid_argument,
                         MessageMatches(ContainsSubstring("ambiguous pad U1-3")));
}

TEST_CASE("pin voltage: the order of the checks does not change the reports", "[pin_voltage][item204]") {
    auto a = strap(2'000'000, 2'500'000);
    auto b = a;
    b.state = PowerState::Shutdown;
    b.drive->state = DriveState::Unknown;
    auto c = pull_up();
    c.state = PowerState::Normal;
    const auto board = test_board();
    const auto one = check_pin_voltages(board, {a, b, c});
    const auto two = check_pin_voltages(board, {c, b, a});
    CHECK(format_pin_voltage_json(one) == format_pin_voltage_json(two));
    CHECK(render_pin_voltage_html(one) == render_pin_voltage_html(two));

    // Each state keeps its own verdict.
    REQUIRE(one.size() == 3);
    CHECK(one[0].verdict == PinVoltageVerdict::DefiniteExcess);
    CHECK(one[1].verdict == PinVoltageVerdict::Pass);
    CHECK(one[2].verdict == PinVoltageVerdict::Unassessed);

    const auto json = format_pin_voltage_json(one);
    CHECK_THAT(json, ContainsSubstring("\"path\":\"pull_up\""));
    CHECK_THAT(json, ContainsSubstring("\"resistor\":\"R1\""));
    CHECK_THAT(json, ContainsSubstring("\"load\":\"included\""));
    const auto html = render_pin_voltage_html(one);
    CHECK_THAT(html, ContainsSubstring("through R1, load included"));
    CHECK_THAT(html, ContainsSubstring("<td>shutdown</td>"));
    CHECK_THAT(html, ContainsSubstring("n/a</td><td>n/a</td><td>unassessed</td>"));

    PinVoltageCheckSpec bare;
    bare.input = {"U1", "3"};
    auto control = strap(3'000'000, 3'000'000);
    control.maximum.source = "tab\there & \"quoted\"";
    auto partial = pull_up();
    partial.drive->path.reset();
    partial.drive->source.reset();
    partial.drive->load_included = false;
    auto unloaded = pull_up();
    unloaded.state = PowerState::Shutdown;
    unloaded.drive->load_included = false;
    const auto mixed = check_pin_voltages(board, {bare, control, partial, unloaded});
    const auto text = format_pin_voltage_json(mixed);
    CHECK_THAT(text, ContainsSubstring("tab\\u0009here & \\\"quoted\\\""));
    CHECK_THAT(text, ContainsSubstring("\"drive\":null"));
    CHECK_THAT(text, ContainsSubstring("\"drive\":{\"path\":null,\"source\":null"));
    CHECK_THAT(text, ContainsSubstring("\"load\":\"unknown\""));
    const auto page = render_pin_voltage_html(mixed);
    CHECK_THAT(page, ContainsSubstring("&amp; &quot;quoted&quot;"));
    CHECK_THAT(page, ContainsSubstring("unknown to unknown"));
    CHECK_THAT(page, ContainsSubstring("unknown (no source)"));
    CHECK_THAT(page, ContainsSubstring("load unknown"));
}

TEST_CASE("pin voltage: DC cases report each state at one and four threads",
          "[pin_voltage][dc-cases][cli][item204]") {
    TempFolder tmp;
    const auto pcb = tmp.write("board.kicad_pcb", kBoard);
    const auto start = "\"startup\":[" + json_check("0", "2999999") + "]";
    const auto normal = "\"normal\":[" + json_check("3000000", "3300000") + "]";
    const auto stop = "\"shutdown\":[" + json_check("2900000", "3100000") + "]";
    const auto forward = tmp.write("a.json", dc_input("{" + start + "," + normal + "," + stop + "}"));
    const auto reverse = tmp.write("b.json", dc_input("{" + stop + "," + normal + "," + start + "}"));
    const auto run = [&](const std::string& cases, const std::string& threads, const std::string& name) {
        std::ostringstream out, err;
        const int code = run_cli({"--pcb-in", pcb, "--dc-cases", cases, "--threads", threads, "--report",
                                  tmp.at(name + ".out"), "--report-html", tmp.at(name + ".html")},
                                 out, err);
        CAPTURE(err.str());
        REQUIRE(code == kExitOk);
        return tmp.read(name + ".out") + tmp.read(name + ".html");
    };
    const auto one = run(forward, "1", "one");
    CHECK(one == run(forward, "4", "four"));
    CHECK(one == run(reverse, "4", "reverse"));

    const auto json = tmp.read("one.out");
    CHECK_THAT(json, ContainsSubstring("\"pin_voltage_limits\":{\"assumptions\":\"The voltage bounds"));
    CHECK_THAT(json, ContainsSubstring(
        R"("state":"startup","input":{"ref":"U1","pin":"3","net":"VLIVE"},"input_min_uv":3300000)"));
    CHECK_THAT(json, ContainsSubstring(R"("supply":{"ref":"U1","pin":"1","net":"VLOCAL"})"));
    CHECK_THAT(json, ContainsSubstring(R"("reference":{"ref":"U1","pin":"2","net":"GND"})"));
    CHECK_THAT(json, ContainsSubstring(
        R"("governing_limit":"above_supply","limit_source":"sheet \"B\"","worst_margin_uv":-3000000)"));
    CHECK_THAT(json, ContainsSubstring("\"code\":\"pin_voltage.definite_excess\",\"severity\":\"error\""));
    CHECK_THAT(json, ContainsSubstring("\"code\":\"pin_voltage.possible_excess\",\"severity\":\"warning\""));
    CHECK_THAT(json, ContainsSubstring("\"verdict\":\"pass\""));
    CHECK_THAT(json, ContainsSubstring("\"ok\":true,\"passed\":false"));
    const auto html = tmp.read("one.html");
    CHECK_THAT(html, ContainsSubstring("Input pin voltage limits &mdash; FAIL"));
    CHECK_THAT(html, ContainsSubstring(kPinVoltageAssumptions));
    CHECK_THAT(html, ContainsSubstring("6.000000 (sheet &lt;A&gt;)"));
    CHECK_THAT(html, ContainsSubstring("0.300000 to 3.299999"));

    // Without the new field, the report has no new content.
    const auto plain = tmp.write("plain.json", dc_input(""));
    CHECK(run(plain, "1", "plain").find("oltage limits") == std::string::npos);
    CHECK(tmp.read("plain.out").find("pin_voltage") == std::string::npos);
}

TEST_CASE("pin voltage: the unified audit shows the checks of a case", "[pin_voltage][item204]") {
    const auto pcb = read_kicad_pcb(kBoard);
    VminCaseSpec vc;
    vc.name = "Local";
    vc.net = "VLOCAL";
    vc.reference = {"J1", "1"};
    vc.grid_pitch_um = 500.0;
    vc.coupled_thermal = false;
    vc.terminals.push_back({"U1", "1", -0.1, std::nullopt, false, std::nullopt, std::nullopt, std::nullopt});
    const auto board = ThermalDcBoard::from_kicad_pcb(pcb);
    CHECK(evaluate_vmin_signoff_case(board, vc).passed);
    vc.pin_voltage_checks = {strap(3'000'000, 3'000'000)};
    const auto pass = evaluate_vmin_signoff_case(board, vc);
    CHECK(pass.passed);
    CHECK(pass.findings.empty());

    vc.pin_voltage_checks.front().drive.reset();
    const auto unknown = evaluate_vmin_signoff_case(board, vc);
    CHECK(unknown.ok);
    CHECK_FALSE(unknown.passed);
    REQUIRE(unknown.findings.size() == 1);
    CHECK(unknown.findings.front().code == "pin_voltage.unassessed");
    CHECK(unknown.findings.front().element == "U1-3");

    UnifiedAuditOptions options;
    options.board_audit.vmin_signoff_cases.push_back(vc);
    const auto audit = run_unified_board_audit(pcb, nullptr, options);
    CHECK_THAT(format_unified_audit_json(audit), ContainsSubstring("\"pin_voltage_limits\":"));
    CHECK_THAT(render_unified_audit_html(audit), ContainsSubstring("Input pin voltage limits"));

    vc.pin_voltage_checks.front().input.pin = "9";
    const auto bad = evaluate_vmin_signoff_case(board, vc);
    CHECK_FALSE(bad.ok);
    CHECK_THAT(bad.error, ContainsSubstring("U1-9"));
}

TEST_CASE("pin voltage: the case reader rejects malformed states", "[pin_voltage][dc-cases][item204]") {
    const auto board = test_board();
    const auto rejects_states = [&](const std::string& states, const std::string& text) {
        CAPTURE(states);
        CHECK_THROWS_WITH(simulate_dc_cases(board, dc_input(states), false), ContainsSubstring(text));
    };
    const auto one = [](const std::string& fields) {
        return R"({"normal":[{"input":{"ref":"U1","pin":"4"})" + fields + "}]}";
    };
    rejects_states("{}", "no states");
    rejects_states("[]", "pin_voltage_states");
    rejects_states(R"({"normal":[]})", "no pin voltage checks in normal");
    rejects_states(R"({"startpu":[]})", "Did you mean 'startup'?");
    rejects_states(R"({"normal":[{}]})", "input");
    rejects_states(one(R"(,"limit":1)"), "unknown field limit");
    rejects_states(one(R"(,"maximum":{"uv":1.5})"), "whole number of microvolts");
    rejects_states(one(R"(,"maximum":{"uv":1e13})"), "whole number of microvolts");
    rejects_states(one(R"(,"maximum":{"uv":"6"})"), "invalid uv");
    rejects_states(one(R"(,"drive":{"path":"wire"})"), "invalid path wire");
    rejects_states(one(R"(,"drive":{"state":"off"})"), "invalid state off");
    rejects_states(one(R"(,"drive":{"load":"none"})"), "invalid load none");
    rejects_states(one(R"(,"supply":{"ref":"U1","pin":"9"})"), "U1-9");

    // Valid but empty data gives a report. A pull-up without a load is not assessed.
    const auto rep = simulate_dc_cases(board, dc_input(one(
        R"(,"drive":{"path":"pull_up","source":{"ref":"J1","pin":"3"},"resistor":"R1",
            "state":"inactive","load":"unknown"})")), true);
    CHECK_THAT(rep.json, ContainsSubstring("\"verdict\":\"unassessed\""));
    CHECK_THAT(rep.json, ContainsSubstring("\"pin_voltage.pull_up_load_unknown\""));
    CHECK_THAT(rep.json, ContainsSubstring("\"state\":\"inactive\""));
    CHECK_THAT(rep.html, ContainsSubstring("pin_voltage.unassessed"));
}
