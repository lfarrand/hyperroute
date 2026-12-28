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
#include <map>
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
#include "strict_json.hpp"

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
  (segment (start 2 5) (end 2 4) (width 0.2) (layer "F.Cu") (net 3))
  (segment (start 2 4) (end 16 4) (width 0.2) (layer "F.Cu") (net 3))
  (segment (start 16 4) (end 16 5) (width 0.2) (layer "F.Cu") (net 3))
  (segment (start 9 4) (end 9 5) (width 0.2) (layer "F.Cu") (net 3))
  (segment (start 11 5) (end 11 6) (width 0.2) (layer "F.Cu") (net 4))
  (segment (start 11 6) (end 16 6) (width 0.2) (layer "F.Cu") (net 4))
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
    explicit TempFolder(const char* name = "kr_pin_voltage_test") : dir(std::filesystem::temp_directory_path() / name) {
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

TEST_CASE("pin voltage: both sides of a two-pad pull-up need copper", "[pin_voltage][item528]") {
    auto board = test_board();
    auto s = pull_up();
    const auto pad = [&](const std::string& pin) -> CopperPad& {
        auto it = std::find_if(board.pads.begin(), board.pads.end(),
                               [&](const auto& p) { return p.ref == "R1" && p.pin == pin; });
        REQUIRE(it != board.pads.end());
        return *it;
    };
    SECTION("a two-pad connector is not a resistor") {
        for (auto& p : board.pads)
            if (p.ref == "R1") p.ref = "J2";
        s.drive->resistor = "J2";
        CHECK_THROWS_WITH(check_pin_voltages(board, {s}), ContainsSubstring("resistor J2 does not connect"));
        return;
    }
    SECTION("a four-pad array still has pads on both nets") {
        auto extra = pad("1");
        extra.pin = "3";
        extra.net = "GND";
        board.pads.push_back(extra);
        extra.pin = "4";
        extra.net.clear();
        board.pads.push_back(extra);
    }
    SECTION("duplicate or empty pad numbers are not a pair") {
        pad("2").pin = "1";
        CHECK_THROWS_AS(check_pin_voltages(board, {s}), std::invalid_argument);
        pad("1").pin.clear();
    }
    SECTION("the resistor cannot be its own source") {
        s.drive->source = PadRef{"R1", "1"};
    }
    SECTION("a pad with no fitted part gives no pull-up") {
        pad("1").fitted = false;
        const auto results = check_pin_voltages(board, {s});
        CHECK(results.at(0).gaps == std::vector<PinVoltageGap>{PinVoltageGap::PartNotFitted});
        return;
    }
    SECTION("opening either trace breaks the pull-up even if its net name stays the same") {
        for (const std::string pin : {"1", "2"}) {
            auto& terminal = pad(pin);
            terminal.layer = 1;
            CHECK_THROWS_WITH(check_pin_voltages(board, {s}), ContainsSubstring("no copper path"));
            terminal.layer = 0;
        }
        CHECK(pin_voltages_passed(check_pin_voltages(board, {s})));
        return;
    }
    CHECK_THROWS_WITH(check_pin_voltages(board, {s}), ContainsSubstring("resistor R1 does not connect"));
}

TEST_CASE("pin voltage: a strap needs a continuous path on its own net", "[pin_voltage][item528]") {
    auto board = test_board();
    const auto s = strap(3'000'000, 3'000'000);
    const auto broken = [&] {
        CHECK_THROWS_WITH(check_pin_voltages(board, {s}), ContainsSubstring("no copper path from J1-3 to U1-3"));
    };
    std::erase_if(board.tracks, [](const auto& t) { return t.net == "VLIVE"; });
    broken();
    board.tracks.push_back({"EN", 0, {2000, 5000}, {16000, 5000}, 200, "other"});
    broken();
    board.tracks.back().net = "VLIVE";
    board.tracks.back().layer = 1;
    broken();
    for (const auto x : {2000.0, 16000.0}) {
        CopperVia via;
        via.net = "VLIVE";
        via.pos_um = {x, 5000};
        board.vias.push_back(via);
    }
    CHECK(pin_voltages_passed(check_pin_voltages(board, {s})));
    board.vias.back().bot_layer = 0;
    broken();
    CopperPour fill;
    fill.net = "VLIVE";
    fill.outline_um = {{1000, 4500}, {17000, 4500}, {17000, 5500}, {1000, 5500}};
    board.pours.push_back(fill);
    CHECK(pin_voltages_passed(check_pin_voltages(board, {s})));
    board.vias.clear();
    board.pours.back().holes_um = {{{15000, 4600}, {16500, 4600}, {16500, 5400}, {15000, 5400}}};
    broken();
}

TEST_CASE("pin voltage: apply only the published limit", "[pin_voltage][item528]") {
    auto s = strap(2'999'999, 3'000'001);
    s.maximum = {std::nullopt, "sheet A: relative limit only", true};
    const auto relative = check(s);
    CHECK(relative.verdict == PinVoltageVerdict::PossibleExcess);
    CHECK_FALSE(relative.maximum_governs);
    CHECK(relative.worst_margin_uv == -1);
    CHECK(relative.best_margin_uv == 1);
    s.maximum.source.clear();
    check_gaps(s, {PinVoltageGap::LimitSourceMissing});
    s.maximum.source = "table A";
    s.above_supply = {std::nullopt, "table B", true};
    check_gaps(s, {PinVoltageGap::LimitMissing});
    s.maximum = {3'300'000, "table A"};
    s.supply.reset();
    s.supply_bounds = {};
    const auto fixed = check(s);
    CHECK(fixed.verdict == PinVoltageVerdict::Pass);
    CHECK(fixed.maximum_governs);
    CHECK(fixed.worst_margin_uv == 0);
    CHECK(fixed.best_margin_uv == 0);
    s.maximum.uv = 3'299'999;
    CHECK(check(s).verdict == PinVoltageVerdict::DefiniteExcess);
    s.above_supply.source = " ";
    check_gaps(s, {PinVoltageGap::LimitSourceMissing});
    s.above_supply.uv = 0;
    rejects(s, "both uv and not_applicable");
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

namespace {

using Json = detail::JsonValue;

Json report_json(const std::string& text) {
    Json root;
    std::string problem;
    const bool parsed = detail::StrictJsonParser(text).parse(root, problem);
    INFO(problem);
    REQUIRE(parsed);
    return root;
}

std::string profile(const std::string& name, const std::string& when, bool powered, bool driven,
                    const std::string& protection = "") {
    const std::string supply = powered ? "3300000" : "0";
    auto check_text = json_check(supply, supply);
    if (!driven) {
        check_text.replace(check_text.find("3300000"), 7, "0");
        check_text.replace(check_text.find("3300000"), 7, "0");
        check_text.replace(check_text.find("active"), 6, "inactive");
    }
    return "{\"name\":\"" + name + "\",\"when\":{" + when + "}," + protection +
           "\"pin_voltage_states\":{\"normal\":[" + check_text + "]}}";
}

std::string order_input(bool guarded = false, const std::string& extra = "") {
    const std::string cable = guarded ? R"(,"requires":{"B":true})" : "";
    const std::string unplug = guarded ? R"(,"requires":{"C":false})" : "";
    return R"({"schema_version":1,"sources":{"A":false,"B":false,"C":false},)" + extra +
           R"("events":[{"name":"A+","connect":"A"},{"name":"B+","connect":"B"},{"name":"C+","connect":"C")" +
           cable + R"(},{"name":"A-","remove":"A")" + unplug + R"(},{"name":"B-","remove":"B")" + unplug +
           R"(},{"name":"C-","remove":"C"}],"profiles":[)" +
           profile("local", R"("A":true)", true, true) + "," +
           profile("off", R"("A":false,"B":false)", false, false) + "," +
           profile("open", R"("A":false,"B":true,"C":false)", false, false) + "," +
           profile("exposed", R"("A":false,"B":true,"C":true)", false, true) + "]}";
}

Json explore(const std::string& text) {
    return report_json(check_supply_order(read_kicad_pcb(kBoard), text, false, {}).json);
}

std::vector<std::string> sequence(const Json& state) {
    std::vector<std::string> events;
    for (const auto& value : state.obj_val.at("sequence").arr_val) events.push_back(value.str_val);
    return events;
}

}  // namespace

TEST_CASE("pin voltage: a standalone case accepts both version 1 selectors", "[pin_voltage][dc-cases][item528]") {
    const auto board = test_board();
    const auto run = [&](const std::string& entry, const std::string& extra = "") {
        return simulate_dc_cases(board, R"({"schema_version":1,"cases":[{"name":"Pins <A>",)" +
            extra + R"("pin_voltage_states":{"normal":[)" + entry + "]}}]}", true);
    };
    const auto strings = R"({"input":"U1.3","input_min_uv":3300000,"input_max_uv":3300000,
        "supply":"U1.1","supply_min_uv":3000000,"supply_max_uv":3300000,
        "reference":"U1.2","drive":{"path":"direct_strap","source":"J1.3","state":"active"},
        "maximum":{"uv":6000000,"source":"sheet <A>"},
        "above_supply":{"uv":300000,"source":"sheet \"B\""}})";
    const auto reports = run(strings);
    CHECK(reports.json == run(json_check("3000000", "3300000")).json);
    CHECK_THAT(reports.html, ContainsSubstring("Pins &lt;A&gt;"));
    const auto root = report_json(reports.json);
    const auto& result = root.obj_val.at("cases").arr_val.at(0).obj_val;
    CHECK(result.at("passed").bool_val);
    CHECK(result.at("pin_voltage_limits").obj_val.at("passed").bool_val);
    CHECK_FALSE(result.contains("peak_current"));

    const auto maximum_only = run(R"({"input":"U1.4","input_min_uv":3300000,"input_max_uv":3300000,
        "reference":"U1.2","drive":{"path":"pull_up","source":"J1.3","resistor":"R1",
        "state":"active","load":"included"},"maximum":{"uv":3300000,"source":"sheet"},
        "above_supply":{"not_applicable":true,"source":"table <5>"}})");
    CHECK_THAT(maximum_only.json, ContainsSubstring(R"("passed":true)"));
    CHECK_THAT(maximum_only.json, ContainsSubstring(R"("above_supply":{"uv":null,"not_applicable":true)"));
    CHECK_THAT(maximum_only.html, ContainsSubstring("not applicable (table &lt;5&gt;)"));
    CHECK_THAT(run(R"({"input":"U1.3","maximum":{"not_applicable":true}})").json,
               ContainsSubstring("pin_voltage.limit_source_missing"));
    CHECK_THAT(run(json_check("0", "0")).json, ContainsSubstring(R"("passed":false)"));
    CHECK_THROWS_WITH(run(R"({"input":"U1."})"), ContainsSubstring("expected REF.PIN"));
    CHECK_THROWS_WITH(run(R"({"input":"U1.3","supply_min_uv":0})"), ContainsSubstring("use REF.PIN"));
    CHECK_THROWS_WITH(run(R"({"input":{"ref":"U1","pin":"3"},"input_max_uv":1})"),
                      ContainsSubstring("use REF.PIN"));
    CHECK_THROWS_WITH(run(R"({"input":"U1.3","maximum":{"not_applicable":1}})"),
                      ContainsSubstring("invalid not_applicable"));
    CHECK_THROWS_WITH(run(strings, R"("net":"VLOCAL",)"), ContainsSubstring("missing or invalid reference"));
}

TEST_CASE("Supply order checks all 24 connections and removals", "[supply_order][item459][dc_cases]") {
    const auto report = explore(order_input());
    const auto& states = report.obj_val.at("states").arr_val;
    REQUIRE(states.size() == 8);
    CHECK(report.obj_val.at("complete").bool_val);
    CHECK_FALSE(report.obj_val.at("passed").bool_val);
    CHECK(report.obj_val.at("first_bad_state").int_val == 6);
    CHECK(report.obj_val.at("state_limit").int_val == 4096);
    // Each row gives A, B and C, then the destination after a change to A, B or C.
    const std::vector<std::string> values{"000", "100", "010", "001", "110", "101", "011", "111"};
    const std::vector<std::string> targets{"123", "045", "406", "560", "217", "371", "732", "654"};
    for (std::size_t i = 0; i < states.size(); ++i) {
        CAPTURE(i);
        const auto& row = states[i].obj_val;
        const auto& edges = row.at("transitions").obj_val;
        REQUIRE(edges.size() == 3);
        for (std::size_t j = 0; j < 3; ++j) {
            const std::string source(1, "ABC"[j]);
            const bool connected = values[i][j] == '1';
            CHECK(row.at("values").obj_val.at(source).bool_val == connected);
            CHECK(edges.at(source + (connected ? "-" : "+")).int_val == targets[i][j] - '0');
        }
        CHECK(row.at("passed").bool_val == (i != 6));
        const auto& pins = row.at("pin_voltage_limits").obj_val.at("checks").arr_val;
        REQUIRE(pins.size() == 1);
        CHECK(pins.front().obj_val.at("verdict").str_val == (i == 6 ? "definite_excess" : "pass"));
    }
    CHECK(sequence(states[6]) == std::vector<std::string>{"B+", "C+"});
}

TEST_CASE("Only B then C can give the first unsafe state before A", "[supply_order][item459]") {
    const auto report = explore(order_input(true));
    const auto& states = report.obj_val.at("states").arr_val;
    REQUIRE(states.size() == 6);
    CHECK(report.obj_val.at("first_bad_state").int_val == 4);
    CHECK(sequence(states[4]) == std::vector<std::string>{"B+", "C+"});
    CHECK_FALSE(states[4].obj_val.at("passed").bool_val);
    const std::vector<std::map<std::string, int>> edges{
        {{"A+",1},{"B+",2}}, {{"A-",0},{"B+",3}}, {{"A+",3},{"B-",0},{"C+",4}},
        {{"A-",2},{"B-",1},{"C+",5}}, {{"A+",5},{"C-",2}}, {{"C-",3}}};
    for (std::size_t i = 0; i < states.size(); ++i) {
        const auto& actual = states[i].obj_val.at("transitions").obj_val;
        REQUIRE(actual.size() == edges[i].size());
        for (const auto& [event, target] : edges[i]) CHECK(actual.at(event).int_val == target);
    }
}

TEST_CASE("The latch retains the drive after removal", "[supply_order][item459]") {
    const auto report = explore(R"({"schema_version":1,"sources":{"A":false},"latches":{"hold":false},
        "events":[{"name":"plug","connect":"A","set":{"hold":true}},
                  {"name":"remove","remove":"A","requires":{"hold":true}}],
        "profiles":[)" + profile("cold", R"("hold":false)", false, false) + "," +
        profile("on", R"("hold":true,"A":true)", true, true) + "," +
        profile("held", R"("hold":true,"A":false)", false, true) + "]}");
    const auto& states = report.obj_val.at("states").arr_val;
    REQUIRE(states.size() == 3);
    CHECK(states[0].obj_val.at("passed").bool_val);
    CHECK_FALSE(states[2].obj_val.at("passed").bool_val);
    CHECK_FALSE(states[2].obj_val.at("values").obj_val.at("A").bool_val);
    CHECK(states[2].obj_val.at("values").obj_val.at("hold").bool_val);
    CHECK(sequence(states[2]) == std::vector<std::string>{"plug","remove"});
    CHECK(report.obj_val.at("first_bad_state").int_val == 2);
}

TEST_CASE("The last latch bit can change from true to false", "[supply_order][item459]") {
    std::string input = R"({"schema_version":1,"sources":{"A":true},"latches":{)";
    for (int n = 0; n < 62; ++n) input += "\"L" + std::to_string(n) + "\":false,";
    input += R"("reset":true},"events":[{"name":"remove","remove":"A","set":{"reset":false}},
        {"name":"plug","connect":"A"}],"profiles":[)" + profile("safe", "", true, true) + "]}";
    const auto report = explore(input);
    CHECK(report.obj_val.at("passed").bool_val);
    const auto& states = report.obj_val.at("states").arr_val;
    REQUIRE(states.size() == 3);
    CHECK(states[0].obj_val.at("values").obj_val.at("reset").bool_val);
    CHECK_FALSE(states[2].obj_val.at("values").obj_val.at("reset").bool_val);
    input.insert(input.find("\"reset\""), "\"extra\":false,");
    CHECK_THROWS_WITH(explore(input), ContainsSubstring("64"));
}

TEST_CASE("Count distinct unchecked successors at the state limit", "[supply_order][item459]") {
    const auto limited = explore(order_input(false, R"("state_limit":4,)"));
    CHECK(limited.obj_val.at("checked_states").int_val == 4);
    CHECK(limited.obj_val.at("unexplored_states").int_val == 3);
    CHECK(limited.obj_val.at("truncated").bool_val);
    CHECK_FALSE(limited.obj_val.at("complete").bool_val);
    CHECK_FALSE(limited.obj_val.at("passed").bool_val);
    CHECK(limited.obj_val.at("first_bad_state").kind == Json::Kind::Null);
    const auto exact = explore(order_input(false, R"("state_limit":8,)"));
    CHECK(exact.obj_val.at("complete").bool_val);
    CHECK_FALSE(exact.obj_val.at("truncated").bool_val);
    CHECK(exact.obj_val.at("unexplored_states").int_val == 0);
}

TEST_CASE("Reject invalid supply events and incomplete or ambiguous profiles", "[supply_order][item459]") {
    const auto bad = [&](const std::string& from, const std::string& to, const std::string& reason) {
        auto input = order_input();
        input.replace(input.find(from), from.size(), to);
        CHECK_THROWS_WITH(explore(input), ContainsSubstring(reason));
    };
    bad("schema_version", "schema_versio", "unknown field");
    bad("version\":1", "version\":2", "schema_version");
    bad("\"A\":false", "\"A\":1", "Boolean");
    bad("\"B+\"", "\"A+\"", "unique");
    bad("\"connect\":\"B\"", "\"connect\":\"X\"", "Unknown source");
    bad("\"connect\":\"B\"", R"("connect":"B","requires":{"B":true})", "prevents");
    bad("\"connect\":\"B\"", R"("connect":"B","set":{"A":true})", "Invalid Boolean");
    bad("\"connect\":\"B\"", R"("connect":"B","memory":"delay")", "Boolean latches");
    bad("\"local\"", "\"off\"", "Repeated profile");
    bad("\"A\":true", "\"A\":false", "Two profiles");
    bad("\"A\":true", "\"A\":true,\"B\":true", "No profile");
    CHECK_THROWS_AS(explore(order_input(false, R"("latches":{"h":"analog"},)")), UnsupportedSupplyMemory);
    CHECK_THROWS_AS(explore(order_input(false, R"("latches":{"A":true},)")), std::invalid_argument);
    for (const std::string n : {"0", "65537", "1.5"})
        CHECK_THROWS_WITH(explore(order_input(false, "\"state_limit\":" + n + ",")), ContainsSubstring("state_limit"));
    CHECK_THROWS_AS(explore("{"), std::invalid_argument);
}

TEST_CASE("Supply order CLI reports the same paths with one and four threads", "[supply_order][cli][item459]") {
    TempFolder tmp("kr_supply_order_cli");
    const auto pcb = tmp.write("order.kicad_pcb", kBoard);
    const auto file = tmp.write("order.json", order_input(true));
    const auto run = [&](const std::string& threads) {
        std::ostringstream out, err;
        REQUIRE(run_cli({"--pcb-in", pcb, "--supply-order", file, "--threads", threads,
                         "--report-html", tmp.at(threads + ".html")}, out, err) == kExitOk);
        CHECK_THAT(err.str(), ContainsSubstring("State 4 (exposed) Initial state -> B+ -> C+"));
        return std::pair{out.str(), err.str()};
    };
    const auto one = run("1");
    CHECK(run("4") == one);
    CHECK(tmp.read("1.html") == tmp.read("4.html"));
    CHECK_THAT(tmp.read("1.html"), ContainsSubstring("B+ -&gt; C+ FAIL"));
    std::ostringstream out, err;
    CHECK(run_cli({"--supply-order"}, out, err) == kExitUsage);
    CHECK(run_cli({"--supply-order", file}, out, err) == kExitUsage);
    CHECK(run_cli({"--pcb-in", pcb, "--supply-order", file, "--dc-cases", file}, out, err) == kExitUsage);
    CHECK(run_cli({"--pcb-in", pcb, "--supply-order", file, "--report", file}, out, err) == kExitUsage);
    CHECK(tmp.read("order.json") == order_input(true));
    tmp.write("order.json", order_input(false, R"("hysteresis":true,)"));
    CHECK(run_cli({"--pcb-in", pcb, "--supply-order", file, "--report", tmp.at("error.json")}, out, err)
          == kExitSimulationFailed);
    CHECK(report_json(tmp.read("error.json")).obj_val.at("code").str_val == "supply.unsupported_memory");
    tmp.write("order.json", order_input(false, R"("state_limit":1,)"));
    CHECK(run_cli({"--pcb-in", pcb, "--supply-order", file}, out, err) == kExitOk);
    CHECK_THAT(err.str(), ContainsSubstring("The state limit stopped the search"));
}

TEST_CASE("The selected protection state can fail when all pins pass", "[supply_order][item459]") {
    TempFolder tmp("kr_supply_order_plan");
    const auto pcb = tmp.write("test.kicad_pcb", kBoard);
    const auto plan = tmp.write("plan.json", R"({"schema_version":1,"stages":[{"stage":"route"}],
        "protection_checks":[{"name":"link","source":"test","states":[
        {"state":"closed","exposed":["J1.1"],"protected":["U1.1"]},
        {"state":"open","exposed":["J1.1"],"protected":["U1.3"]}]}]})");
    const auto input = R"({"schema_version":1,"sources":{"A":true},"events":[{"name":"unplug","remove":"A"}],
        "profiles":[)" + profile("on", R"("A":true)", true, true, R"("protection_state":"closed",)") + "," +
        profile("off", R"("A":false)", false, false, R"("protection_state":"open",)") + "]}";
    const auto file = tmp.write("order.json", input);
    std::ostringstream out, err;
    auto run = [&] {
        return run_cli({"--pcb-in", pcb, "--supply-order", file, "--plan", plan, "--report", tmp.at("out.json"),
                        "--report-html", tmp.at("out.html")}, out, err);
    };
    const auto status = run();
    INFO(err.str());
    REQUIRE(status == kExitOk);
    const auto report = report_json(tmp.read("out.json"));
    const auto& states = report.obj_val.at("states").arr_val;
    REQUIRE(states.size() == 2);
    CHECK(report.obj_val.at("first_bad_state").int_val == 0);
    CHECK(sequence(states[0]).empty());
    CHECK(states[0].obj_val.at("pin_voltage_limits").obj_val.at("passed").bool_val);
    CHECK_FALSE(states[0].obj_val.at("passed").bool_val);
    CHECK_THAT(tmp.read("out.json"), ContainsSubstring("protection_bypass_path"));
    CHECK(sequence(states[1]) == std::vector<std::string>{"unplug"});
    CHECK_THROWS_WITH(explore(input), ContainsSubstring("--plan"));
    auto invalid = input;
    invalid.replace(invalid.find("closed"), 6, "missing");
    tmp.write("order.json", invalid);
    CHECK(run() == kExitSimulationFailed);
    CHECK_THAT(err.str(), ContainsSubstring("Missing protection state"));
    tmp.write("plan.json", R"({"schema_version":1,"stages":[{"stage":"route"}]})");
    CHECK(run() == kExitSimulationFailed);
    tmp.write("plan.json", "{");
    CHECK(run() == kExitSimulationFailed);
}

namespace {

std::string change_text(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    return text.replace(at, from.size(), to);
}

// U1-4 has a 10k pull-up. Variant A omits it. Variant B adds a 10k pull-down.
std::string boot_board() {
    auto board = change_text(kBoard, "(general", R"((variants (variant (name "A")) (variant (name "B"))
        (variant (name "C"))) (general)");
    board = change_text(board, R"("Reference" "R1"))", R"("Reference" "R1") (property "Value" "10k")
        (variant (name "A") (dnp yes)) (variant (name "C") (field (name "Value") (value "1k"))))");
    board = change_text(board, "(attr smd dnp)", R"((attr smd dnp) (property "Value" "10k")
        (variant (name "B") (dnp no)))");
    board = change_text(board, R"((segment (start 9 4) (end 9 5) (width 0.2) (layer "F.Cu") (net 3)))", "");
    const std::string rail = R"((net 3 "VLIVE"))";
    board.replace(board.find(rail, board.find("\"R2\"")), rail.size(), R"((net 2 "GND"))");
    board.replace(board.find(rail, board.find("\"R1\"")), rail.size(), R"((net 1 "VLOCAL"))");
    return board;
}

const std::string boot_case = R"({"input":{"ref":"U1","pin":"4"},"supply":{"ref":"U1","pin":"1"},
    "reference":{"ref":"U1","pin":"2"},"event":"reset release","sample_us":[0,10],
    "required":"high","source":"sheet <A>","vil_uv":800000,"vih_uv":2000000,
    "supply_uv":[3300000,3300000],"operating_uv":[3000000,3600000],"valid_from_us":-1,
    "leakage_na":[0,0],"internal":[],"pulls":[{"ref":"R1","ohm":[10000,10000]},
    {"ref":"R2","ohm":[10000,10000]}]})";

std::string boot_input(const std::string& entries) {
    return R"({"schema_version":1,"sources":{"power":false},"events":[{"name":"plug","connect":"power"}],
        "profiles":[)" + profile("off", R"("power":false)", false, false) +
        R"(,{"name":"on","when":{"power":true},"boot_straps":[)" + entries + "]}]}";
}

Json boot_result(const std::string& entry, const std::string& board = boot_board()) {
    const auto report = report_json(check_supply_order(read_kicad_pcb(board), boot_input(entry), false, {}).json);
    const auto& state = report.obj_val.at("states").arr_val.at(1);
    CHECK(sequence(state) == std::vector<std::string>{"plug"});
    CHECK(state.obj_val.at("pin_voltage_limits").kind == Json::Kind::Null);
    const auto& row = state.obj_val.at("boot_straps").arr_val.at(0);
    CHECK(report.obj_val.at("passed").bool_val == row.obj_val.at("passed").bool_val);
    CHECK(state.obj_val.at("passed").bool_val == row.obj_val.at("passed").bool_val);
    return row;
}

void check_level(const Json& row, const std::string& level, bool pass) {
    CHECK(row.obj_val.at("level").str_val == level);
    CHECK(row.obj_val.at("passed").bool_val == pass);
    if (!pass) {
        CHECK(row.obj_val.at("code").str_val == (level == "indeterminate" ? "boot.indeterminate" : "boot.wrong_level"));
        CHECK_FALSE(row.obj_val.at("reason").str_val.empty());
    }
}

void check_uv(const Json& row, int low, int high) {
    const auto& bounds = row.obj_val.at("input_uv").arr_val;
    REQUIRE(bounds.size() == 2);
    CHECK(bounds[0].int_val == low);
    CHECK(bounds[1].int_val == high);
}

}  // namespace

TEST_CASE("Boot strap high uses worst supply leakage and resistance", "[item460][supply_order]") {
    auto spec = change_text(boot_case, "[3300000,3300000]", "[3100000,3400000]");
    spec = change_text(spec, "[0,0]", "[-500,1000]");
    spec = change_text(spec, "[10000,10000]", "[9000,11000]");
    const auto high = boot_result(spec);
    check_level(high, "high", true);
    check_uv(high, 3'089'000, 3'405'500);
    CHECK(high.obj_val.at("event").str_val == "reset release");
    CHECK(high.obj_val.at("vih_uv").int_val == 2'000'000);
    check_level(boot_result(change_text(spec, "2000000", "3089000")), "high", true);
    check_level(boot_result(change_text(spec, "2000000", "3089001")), "indeterminate", false);
    check_level(boot_result(change_text(spec, R"("high")", R"("low")")), "high", false);
}

TEST_CASE("Boot strap and absolute limits both control the state verdict", "[item460][supply_order]") {
    const auto pcb = read_kicad_pcb(boot_board());
    for (const bool absolute_pass : {false, true}) {
        const auto supply = absolute_pass ? "3300000" : "0";
        const auto spec = absolute_pass ? change_text(boot_case, "high", "low") : boot_case;
        const auto input = change_text(boot_input(spec), R"("boot_straps")",
            R"("pin_voltage_states":{"startup":[)" + json_check(supply, supply) + R"(]},"boot_straps")");
        const auto report = report_json(check_supply_order(pcb, input, false, {}).json);
        const auto& state = report.obj_val.at("states").arr_val.at(1).obj_val;
        CHECK(state.at("pin_voltage_limits").obj_val.at("passed").bool_val == absolute_pass);
        check_level(state.at("boot_straps").arr_val.at(0), "high", !absolute_pass);
        CHECK_FALSE(state.at("passed").bool_val);
        CHECK(report.obj_val.at("first_bad_state").int_val == 1);
    }
}

TEST_CASE("Boot strap variants omit or oppose the pull", "[item460][supply_order][cli]") {
    TempFolder tmp("kr_boot_straps");
    const auto pcb = tmp.write("boot.kicad_pcb", boot_board());
    tmp.write("boot.kicad_pro", R"({"schematic":{"variants":["A","B","C"]}})");
    std::string entries = boot_case;
    for (const std::string variant : {"A", "B", "C"})
        entries += ",{\"variant\":\"" + variant + "\"," + boot_case.substr(1);
    const auto file = tmp.write("boot.json", boot_input(entries));
    std::ostringstream out, err;
    const auto rc = run_cli({"--pcb-in", pcb, "--supply-order", file, "--report-html", tmp.at("boot.html")}, out, err);
    INFO(err.str());
    REQUIRE(rc == kExitOk);
    const auto report = report_json(out.str());
    CHECK(report.obj_val.at("first_bad_state").int_val == 1);
    CHECK_FALSE(report.obj_val.at("passed").bool_val);
    const auto& rows = report.obj_val.at("states").arr_val.at(1).obj_val.at("boot_straps").arr_val;
    REQUIRE(rows.size() == 4);
    check_level(rows[0], "high", true);
    check_level(rows[1], "indeterminate", false);
    CHECK_THAT(rows[1].obj_val.at("reason").str_val, ContainsSubstring("floats"));
    CHECK(rows[1].obj_val.at("input_uv").kind == Json::Kind::Null);
    check_level(rows[2], "indeterminate", false);
    CHECK(rows[2].obj_val.at("variant").str_val == "B");
    check_uv(rows[2], 1'650'000, 1'650'000);
    check_level(rows[3], "indeterminate", false);
    CHECK_THAT(rows[3].obj_val.at("reason").str_val, ContainsSubstring("resistance"));
    CHECK_THAT(tmp.read("boot.html"), ContainsSubstring("sheet &lt;A&gt;"));
    CHECK_THAT(tmp.read("boot.html"), ContainsSubstring("boot.indeterminate"));
    CHECK_THAT(tmp.read("boot.html"), ContainsSubstring("VIH 2000000"));
    tmp.write("boot.kicad_pro", R"({"schematic":{"variants":["A"]}})");
    CHECK(run_cli({"--pcb-in", pcb, "--supply-order", file}, out, err) == kExitSimulationFailed);
}

TEST_CASE("Boot strap internal pull meets the low limit", "[item460][supply_order]") {
    const auto divided = change_text(boot_case, R"("internal":[])", R"("internal":[{"to":"reference","ohm":[3000,3200]}])");
    const auto wrong = boot_result(divided);
    check_level(wrong, "low", false);
    check_uv(wrong, 761'538, 800'000);
    check_level(boot_result(change_text(divided, "high", "low")), "low", true);
    check_level(boot_result(change_text(divided, "800000", "799999")), "indeterminate", false);
}

TEST_CASE("Boot strap needs copper at every declared terminal before and after import", "[item460][supply_order]") {
    const auto board = change_text(boot_board(), R"((at 0 5) (size 0.5 0.5) (layers "F.Cu"))",
                                    R"((at 0 5) (size 0.5 0.5) (layers "F.Cu") (net 4 "EN"))");
    const auto spec = R"({"drivers":[{"pad":{"ref":"J1","pin":"4"},"initial":{"high_z":true}}],)" +
                      boot_case.substr(1);
    // Isolate the strap check. The separate absolute voltage check requires U1-1 and U1-2.
    const auto input = R"({"schema_version":1,"sources":{"power":false},"events":[{"name":"plug","connect":"power"}],
        "profiles":[{"name":"both","when":{},"boot_straps":[)" + spec + "]}]}";
    const auto run = [&](const std::string& text) {
        return report_json(check_supply_order(read_kicad_pcb(text), input, false, {}).json);
    };
    CHECK(run(board).obj_val.at("passed").bool_val);
    for (const std::string terminal : {"U1-4", "U1-1", "U1-2", "R1-1", "R1-2", "J1-4"}) {
        const auto ref = terminal.substr(0, 2), pin = terminal.substr(3);
        const auto start = board.find("(pad \"" + pin + "\"", board.find("\"Reference\" \"" + ref + "\""));
        REQUIRE(start != std::string::npos);
        const auto pad = board.substr(start, board.find('\n', start) - start);
        for (const std::string layer : {"F.Paste", "F.Mask", "*.Cu"}) {
            CAPTURE(terminal, layer);
            auto replacement = change_text(pad, "F.Cu", layer);
            if (layer == "*.Cu") replacement = change_text(replacement, "smd rect", "np_thru_hole circle (drill 0.3)");
            for (const bool imported : {false, true}) {
                CAPTURE(imported);
                if (imported) {
                    // KiCad 10.0.9 clears the number and net of a paste or mask pad.
                    replacement = change_text(replacement, "\"" + pin + "\"", "\"\"");
                    replacement = replacement.substr(0, replacement.find(" (net ")) + ")";
                }
                auto modified = board;
                modified.replace(start, pad.size(), replacement);
                const auto report = run(modified);
                CHECK_FALSE(report.obj_val.at("passed").bool_val);
                const auto& states = report.obj_val.at("states").arr_val;
                REQUIRE(states.size() == 2);
                for (const auto& state : states) {
                    const auto& row = state.obj_val.at("boot_straps").arr_val.at(0);
                    check_level(row, "indeterminate", false);
                    CHECK(row.obj_val.at("input_uv").kind == Json::Kind::Null);
                    CHECK_THAT(row.obj_val.at("reason").str_val, ContainsSubstring(ref));
                }
            }
        }
    }
}

TEST_CASE("Boot strap groups copper pads by pin and retains real unknown paths", "[item460][supply_order]") {
    const auto extra = [](const std::string& ref, const std::string& pin, const std::string& layer,
                          const std::string& net) {
        const auto marker = "(property \"Reference\" \"" + ref + "\")";
        const auto pad = "(pad \"" + pin + "\" smd rect (at 0 0) (size 0.1 0.1) (layers \"" + layer +
                         "\") " + net + ")";
        return boot_result(boot_case, change_text(boot_board(), marker, pad + " " + marker));
    };
    const std::string input = R"((net 4 "EN"))";
    check_level(extra("R1", "", "F.Paste", ""), "high", true);
    check_level(extra("R1", "1", "F.Mask", input), "high", true);
    check_level(extra("J1", "5", "F.Paste", input), "high", true);
    check_level(extra("J1", "5", "F.Cu", input), "indeterminate", false);
    check_level(extra("R1", "2", "B.Cu", input), "high", true);
    check_level(extra("R1", "1", "B.Cu", input), "indeterminate", false);
    check_level(extra("R1", "3", "F.Cu", input), "indeterminate", false);
    check_level(extra("U1", "4", "F.Cu", R"((net 2 "GND"))"), "indeterminate", false);
}

TEST_CASE("Boot strap driver change crosses both sample boundaries", "[item460][supply_order]") {
    const auto board = change_text(boot_board(), R"((at 0 5) (size 0.5 0.5) (layers "F.Cu"))",
                                    R"((at 0 5) (size 0.5 0.5) (layers "F.Cu") (net 4 "EN"))");
    const auto run = [&](const std::string& us) {
        return boot_result(R"({"drivers":[{"pad":{"ref":"J1","pin":"4"},"initial":{"high_z":true},
            "change":{"event":"firmware","us":)" + us +
            R"(,"after":{"uv":[0,0],"ohm":[1000,1000]}}}],)" + boot_case.substr(1), board);
    };
    const auto before = run("[-2,-1]");
    check_level(before, "low", false);
    check_uv(before, 300'000, 300'000);
    for (const std::string us : {"[0,0]", "[5,5]", "[10,10]", "[-1,11]"}) {
        const auto row = run(us);
        check_level(row, "indeterminate", false);
        CHECK_THAT(row.obj_val.at("reason").str_val, ContainsSubstring("firmware"));
    }
    const auto later = run("[11,12]");
    check_level(later, "high", true);
    check_uv(later, 3'300'000, 3'300'000);
    check_level(boot_result(boot_case, board), "indeterminate", false);
}

TEST_CASE("Boot strap late rail or missing evidence cannot pass", "[item460][supply_order]") {
    for (const std::string key : {R"("required":"high",)", R"("source":"sheet <A>",)", R"("vil_uv":800000,)",
                                  R"("vih_uv":2000000,)", R"("sample_us":[0,10],)", R"("event":"reset release",)",
                                  R"("valid_from_us":-1,)", R"("internal":[],)", R"("leakage_na":[0,0],)",
                                  R"("supply_uv":[3300000,3300000],)", R"("operating_uv":[3000000,3600000],)"}) {
        CAPTURE(key);
        check_level(boot_result(change_text(boot_case, key, "")), "indeterminate", false);
    }
    for (const std::string time : {"0", "1", "11"}) {
        const auto row = boot_result(change_text(boot_case, "-1", time));
        check_level(row, "indeterminate", false);
        CHECK_THAT(row.obj_val.at("reason").str_val, ContainsSubstring("late"));
    }
    check_level(boot_result(change_text(boot_case, "[3300000,3300000]", "[0,3300000]")), "indeterminate", false);
    check_level(boot_result(change_text(boot_case, "R1", "R9")), "indeterminate", false);
    check_level(boot_result(change_text(boot_case, "R2", "R1")), "indeterminate", false);
    check_level(boot_result(change_text(boot_case, "[0,0]", "[1000000000,1000000000]")), "indeterminate", false);
    CHECK_THROWS_AS(boot_result(change_text(boot_case, "[0,10]", "[10,0]")), std::invalid_argument);
    CHECK_THROWS_AS(boot_result(change_text(boot_case, "800000", "2000000")), std::invalid_argument);
    CHECK_THROWS_AS(boot_result(change_text(boot_case, "high", "auto")), std::invalid_argument);
    CHECK_THROWS_AS(boot_result(change_text(boot_case, "[10000,10000]", "[0,10000]")), std::invalid_argument);
    CHECK_THROWS_AS(boot_result(change_text(boot_case, "[0,0]", "[0.5,1]")), std::invalid_argument);
    CHECK_THROWS_AS(boot_result(change_text(boot_case, "internal", "interal")), UnknownDcField);
}
