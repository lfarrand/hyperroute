// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan items 203 and 528. The SatNOGS check uses the public board in the complex corpus.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/protection_audit.hpp"
#include "kr/routing_plan.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

using Items = std::vector<std::string>;
constexpr auto kPass = ProtectionStatus::Pass;
constexpr auto kFail = ProtectionStatus::Fail;
constexpr auto kUnassessed = ProtectionStatus::Unassessed;

std::string num(double v) {
    std::ostringstream os;
    os << v;
    return os.str();
}

std::string xy(const char* head, double x, double y) { return "(" + std::string(head) + " " + num(x) + " " + num(y) + ")"; }

std::string pad(const std::string& number, double x, double y, const std::string& net,
                const std::string& rest = "(size 0.6 0.6) (layers \"F.Cu\")", const std::string& type = "smd rect") {
    return "(pad \"" + number + "\" " + type + " " + xy("at", x, y) + " " + rest + " (net \"" + net + "\"))";
}

std::string part(const std::string& ref, double x, double y, const std::string& body, const std::string& rotation = "") {
    return "(footprint \"T\" (layer \"F.Cu\") (uuid \"" + ref + num(x) + "\") (at " + num(x) + " " + num(y) + " " + rotation +
           ") (property \"Reference\" \"" + ref + "\" (at 0 0) (layer \"F.SilkS\")) " + body + ")";
}

std::string track(double x0, double y0, double x1, double y1, const std::string& net, const std::string& layer = "F.Cu",
                  double width = 0.2) {
    return "(segment " + xy("start", x0, y0) + xy("end", x1, y1) + "(width " + num(width) + ") (layer \"" + layer +
           "\") (net \"" + net + "\"))";
}

std::string board(const Items& items) {
    std::string out =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\") (layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" signal) "
        "(2 \"B.Cu\" signal) (5 \"F.SilkS\" user))\n";
    for (const auto& item : items) out += item + "\n";
    return out + ")\n";
}

// A connector with one active contact in each plug direction. SW1 has one channel for each contact.
Items connector_board() {
    return {
        part("J1", 0, 0, pad("A6", 0, 0, "USB_A") + pad("B6", 0, 5, "USB_B")),
        part("SW1", 10, 0,
             pad("1", 0, 0, "USB_A") + pad("15", 2, 0, "USB_DP") + pad("2", 0, 5, "USB_B") + pad("14", 2, 5, "USB_DP")),
        part("U1", 20, 0, pad("24", 0, 0, "USB_DP")),
        track(0, 0, 10, 0, "USB_A"),
        track(0, 5, 10, 5, "USB_B"),
        track(12, 0, 20, 0, "USB_DP"),
        track(12, 5, 20, 5, "USB_DP"),
        track(20, 5, 20, 0, "USB_DP"),
    };
}

// JP1 joins contact B6 and the protected net.
Items bypass_jumper(const std::string& flags = "") {
    return {
        part("JP1", 8, 9, flags + pad("1", 0, 0, "USB_B") + pad("2", 2, 0, "USB_DP")),
        track(8, 5, 8, 9, "USB_B"),
        track(10, 9, 20, 9, "USB_DP"),
        track(20, 9, 20, 5, "USB_DP"),
    };
}

Items operator+(Items a, const Items& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

ProtectionCheckSpec connector_check() {
    ProtectionCheckSpec check;
    check.name = "USB";
    check.source = "schematic page 3";
    ProtectionStateSpec a{"plug_a", {"J1.A6"}, {"U1.24"}, {{"J1.A6", "U1.24"}}, {{"SW1", {{"1", "15"}}, "switch table 1"}}};
    ProtectionStateSpec b{"plug_b", {"J1.B6"}, {"U1.24"}, {{"J1.B6", "U1.24"}}, {{"SW1", {{"2", "14"}}, "switch table 1"}}};
    check.states = {a, b};
    return check;
}

ProtectionCheckReport audit(const Items& items, const ProtectionCheckSpec& check) {
    auto reports = audit_protection_checks(read_kicad_pcb(board(items)), {check});
    REQUIRE(reports.size() == 1);
    return reports.front();
}

// The result of J1.1 to U1.1 at a distance of 10 mm with only this copper between them.
ProtectionResult join(const Items& items, const std::vector<ProtectionPartSpec>& parts = {}) {
    ProtectionCheckSpec check;
    check.name = "JOIN";
    check.parts = parts;
    check.states = {{"on", {"J1.1"}, {"U1.1"}, {{"J1.1", "U1.1"}}, {}}};
    const Items ends = {part("J1", 0, 0, pad("1", 0, 0, "N")), part("U1", 10, 0, pad("1", 0, 0, "N"))};
    return audit(ends + items, check).states.at(0).connections.at(0);
}

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("kr_i203_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& text) const {
        std::ofstream os(path / name, std::ios::binary);
        os << text;
        return (path / name).string();
    }
    std::string read(const std::string& name) const {
        std::ifstream is(path / name, std::ios::binary);
        std::ostringstream os;
        os << is.rdbuf();
        return os.str();
    }
};

RoutingPlan plan_with(const ProtectionCheckSpec& check) {
    RoutingPlan plan = make_default_autoroute_plan();
    plan.protection_checks = {check};
    return plan;
}

}  // namespace

TEST_CASE("protection check: a series switch isolates each active contact", "[protection_audit]") {
    const auto report = audit(connector_board(), connector_check());
    CHECK(report.status == kPass);
    REQUIRE(report.states.size() == 2);
    for (const auto& state : report.states) {
        CHECK(state.status == kPass);
        REQUIRE(state.connections.size() == 1);
        REQUIRE(state.isolation.size() == 1);
        CHECK(state.connections[0].status == kPass);
        CHECK(state.isolation[0].status == kPass);
        CHECK_FALSE(state.isolation[0].finding);
        CHECK(state.isolation[0].path.empty());
    }
    CHECK(format_protection_path(report.states[0].connections[0].path) ==
          "J1.A6 > [USB_A] > SW1.1 > SW1.15 > [USB_DP] > U1.24");
    CHECK(report.states[0].notes.size() == 2);  // J1 and U1 have no entry in parts.
}

TEST_CASE("protection check: a shunt clamp alone fails", "[protection_audit]") {
    const Items items = {
        part("J1", 0, 0, pad("A6", 0, 0, "USB_DP")),
        part("D1", 5, 0, pad("1", 0, 0, "USB_DP") + pad("2", 0, 2, "GND")),
        part("U1", 20, 0, pad("24", 0, 0, "USB_DP")),
        track(0, 0, 20, 0, "USB_DP"),
    };
    auto check = connector_check();
    check.states.pop_back();
    check.states[0].switches.clear();
    check.parts = {{"D1", "shunt", {}, "clamp table 1"}};
    const auto state = audit(items, check).states.at(0);
    CHECK(state.status == kFail);
    CHECK(state.connections[0].status == kPass);
    REQUIRE(state.isolation[0].finding == ProtectionFindingKind::BypassPath);
    CHECK(state.shunts == std::vector<std::string>{"D1"});
    CHECK_THAT(state.isolation[0].reason, ContainsSubstring("no series switch"));
    CHECK_THAT(state.isolation[0].reason, ContainsSubstring("D1 is a shunt clamp"));
}

TEST_CASE("protection check: a bypass jumper fails only in the affected state", "[protection_audit]") {
    auto check = connector_check();
    check.parts = {{"JP1", "series", {{"1", "2"}}, "schematic page 4"}};
    const auto report = audit(connector_board() + bypass_jumper(), check);
    CHECK(report.status == kFail);
    CHECK(report.states[0].status == kPass);
    CHECK(report.states[1].status == kFail);
    const auto& r = report.states[1].isolation[0];
    CHECK(r.finding == ProtectionFindingKind::BypassPath);
    CHECK(format_protection_path(r.path) == "J1.B6 > [USB_B] > JP1.1 > JP1.2 > [USB_DP] > U1.24");
    const auto step = std::find_if(r.path.begin(), r.path.end(), [](const auto& s) { return s.pin == "JP1.2"; });
    REQUIRE(step != r.path.end());
    CHECK(step->part == "JP1");
    CHECK(step->certain);

    // Remove the jumper and repeat. An entry for a part that is not on the board gives a note.
    const auto removed = audit(connector_board(), check);
    CHECK(removed.status == kPass);
    CHECK(std::count(removed.states[1].notes.begin(), removed.states[1].notes.end(), "The board has no part JP1.") == 1);
    // A jumper that is not fitted has no path.
    CHECK(audit(connector_board() + bypass_jumper("(attr smd dnp)"), check).status == kPass);
    // A fitted jumper without an entry can be closed.
    const auto unknown = audit(connector_board() + bypass_jumper(), connector_check());
    CHECK(unknown.states[0].status == kPass);
    CHECK(unknown.states[1].status == kUnassessed);
    CHECK_THAT(unknown.states[1].isolation[0].reason, ContainsSubstring("JP1"));
    CHECK_THAT(format_protection_path(unknown.states[1].isolation[0].path), ContainsSubstring("JP1.1 ?> JP1.2"));
    // An open solder jumper is isolated.
    check.parts = {{"JP1", "isolated", {}, "open solder jumper"}};
    CHECK(audit(connector_board() + bypass_jumper(), check).status == kPass);
}

TEST_CASE("protection check: an open normal path never passes", "[protection_audit]") {
    Items items = connector_board();
    items.erase(items.begin() + 3);  // The track from J1.A6 to SW1.1.
    const auto report = audit(items, connector_check());
    const auto& a = report.states[0];
    CHECK(a.status == kFail);
    CHECK(a.connections[0].finding == ProtectionFindingKind::OpenNormalPath);
    CHECK(a.isolation[0].status == kUnassessed);
    CHECK_THAT(a.isolation[0].reason, ContainsSubstring("did not pass"));
    CHECK(report.states[1].status == kPass);

    // A switch that is not fitted also opens the normal path.
    items = connector_board();
    items[1].insert(items[1].rfind(')'), "(attr smd dnp)");
    CHECK(audit(items, connector_check()).states[0].connections[0].status == kFail);

    // Without a required connection the check has no proof of the normal path.
    auto check = connector_check();
    check.states[0].required.clear();
    const auto state = audit(connector_board(), check).states[0];
    CHECK(state.status == kUnassessed);
    CHECK_THAT(state.isolation[0].reason, ContainsSubstring("no required connection"));
    // The same is true without a pin or a state.
    check.states[0].protected_pins.clear();
    CHECK(audit(connector_board(), check).states[0].status == kUnassessed);
    check.states.clear();
    CHECK(audit(connector_board(), check).status == kUnassessed);
}

TEST_CASE("protection check: an incomplete switch map is unassessed", "[protection_audit]") {
    const auto expect = [](const Items& items, const ProtectionCheckSpec& check, const std::string& note) {
        const auto state = audit(items, check).states.at(0);
        CHECK(state.status == kUnassessed);
        CHECK(state.connections.at(0).status == kUnassessed);
        CHECK(state.isolation.at(0).status == kUnassessed);
        CHECK_THAT(state.isolation[0].reason, ContainsSubstring("SW1"));
        std::string notes;
        for (const auto& n : state.notes) notes += n;
        CHECK_THAT(notes, ContainsSubstring(note));
    };
    auto check = connector_check();
    check.states[0].switches[0].pairs.clear();
    expect(connector_board(), check, "pin map of switch SW1");
    check.states[0].switches[0].pairs = {{"1", "99"}};
    expect(connector_board(), check, "pin map of switch SW1");
    // One switch with two entries.
    check = connector_check();
    check.states[0].switches.push_back(check.states[0].switches[0]);
    expect(connector_board(), check, "more than one entry");
    check = connector_check();
    check.parts = {{"SW1", "isolated", {}, "s"}};
    expect(connector_board(), check, "more than one entry");
    // Two parts with one reference.
    expect(connector_board() + Items{part("SW1", 50, 50, pad("1", 0, 0, ""))}, connector_check(), "More than one part");
}

TEST_CASE("protection check: a switch path of a different state can be closed", "[protection_audit]") {
    // Both channels start at contact A6. State plug_a gives only one of them.
    Items items = connector_board();
    items.push_back(track(0, 0, 0, 5, "USB_A"));
    auto check = connector_check();
    CHECK(audit(items, check).states[0].isolation[0].status == kUnassessed);
    check.states[0].switches[0].pairs.push_back({"14", "2"});
    CHECK(audit(items, check).states[0].status == kPass);
    // A state can have no entry for the switch.
    check.states[0].switches.clear();
    CHECK(audit(items, check).states[0].connections[0].status == kUnassessed);
}

TEST_CASE("protection check: internal part paths", "[protection_audit]") {
    const auto two_pads = [](const std::string& a, const std::string& b, const std::string& flags = "") {
        return Items{part("R1", 4, 0, flags + pad(a, 0, 0, "N") + pad(b, 2, 0, "N")), track(0, 0, 4, 0, "N"),
                     track(6, 0, 10, 0, "N")};
    };
    using Parts = std::vector<ProtectionPartSpec>;
    CHECK(join(two_pads("1", "2")).status == kUnassessed);
    CHECK(join(two_pads("1", "2"), Parts{{"R1", "series", {{"2", "1"}}, "s"}}).status == kPass);
    CHECK(join(two_pads("1", "2"), Parts{{"R1", "shunt", {{"1", "2"}}, "s"}}).status == kPass);
    CHECK(join(two_pads("1", "2"), Parts{{"R1", "shunt", {}, "s"}}).status == kFail);
    CHECK(join(two_pads("1", "2"), Parts{{"R1", "isolated", {}, "s"}}).status == kFail);
    CHECK(join(two_pads("1", "2"), Parts{{"R1", "series", {}, "s"}}).status == kUnassessed);
    CHECK(join(two_pads("1", "2"), Parts{{"R1", "series", {{"1", "7"}}, "s"}}).status == kUnassessed);
    // KiCad jumper data.
    CHECK(join(two_pads("1", "1")).status == kUnassessed);
    CHECK(join(two_pads("1", "1"), Parts{{"R1", "isolated", {}, "s"}}).status == kUnassessed);
    CHECK(join(two_pads("1", "1", "(duplicate_pad_numbers_are_jumpers yes)")).status == kPass);
    CHECK(join(two_pads("1", "1", "(duplicate_pad_numbers_are_jumpers no)")).status == kUnassessed);
    CHECK(join(two_pads("1", "2", "(jumper_pad_groups (\"1\" \"2\" \"9\"))")).status == kPass);
    CHECK(join(two_pads("1", "2", "(attr dnp) (jumper_pad_groups (\"1\" \"2\"))")).status == kFail);
    // A part without a reference.
    auto unnamed = two_pads("1", "2");
    unnamed[0].replace(unnamed[0].find("\"R1\""), 4, "\"\"");
    CHECK_THAT(join(unnamed).reason, ContainsSubstring("a part without a reference"));
}

TEST_CASE("protection check: pin problems are unassessed", "[protection_audit]") {
    const auto reason = [](const std::string& pin, const Items& more = {}) {
        auto check = connector_check();
        check.states[0].exposed = {pin};
        check.states[0].required = {{pin, "U1.24"}};
        const auto state = audit(connector_board() + more, check).states.at(0);
        CHECK(state.status == kUnassessed);
        CHECK(state.connections.at(0).reason == state.isolation.at(0).reason);
        return state.connections[0].reason;
    };
    CHECK_THAT(reason("J1"), ContainsSubstring("not a pin reference"));
    CHECK_THAT(reason("J9.1"), ContainsSubstring("no part J9"));
    CHECK_THAT(reason("J1.Z"), ContainsSubstring("no copper pad J1.Z"));
    CHECK_THAT(reason("J1.A6", {part("J1", 60, 60, pad("A6", 0, 0, ""))}), ContainsSubstring("More than one part"));

    std::string ref, pin;
    CHECK((split_protection_pin(" J1 : A6\t", ref, pin) && ref == "J1" && pin == "A6"));
    CHECK((split_protection_pin("J-1-7", ref, pin) && ref == "J-1" && pin == "7"));
    CHECK_FALSE(split_protection_pin(".7", ref, pin));
}

TEST_CASE("protection check: copper contacts", "[protection_audit]") {
    const std::string n = "(net \"N\")";
    const std::string f = "(layer \"F.Cu\")";
    const auto status = [](const std::string& item) {
        INFO(item);
        return join({item}).status;
    };
    SECTION("tracks and vias") {
        CHECK(join({}).status == kFail);
        CHECK(status(track(0, 0, 10, 0, "N")) == kPass);
        // Net names do not join or separate copper.
        CHECK(status(track(0, 0, 10, 0, "OTHER")) == kPass);
        CHECK(status(track(0, 0, 10, 0, "N", "B.Cu")) == kFail);
        CHECK(status("(arc (start 0 0) (mid 5 5) (end 10 0) (width 0.2) " + f + n + ")") == kPass);
        const auto vias = [&](const std::string& more, double reach) {
            const auto via = [&](double x) {
                return "(via " + xy("at", x, 0) + " (size 0.8) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") " + more + n + ")";
            };
            return join({track(0, 0, 3 - reach, 0, "N"), via(3), track(3, 0, 7, 0, "N", "B.Cu"), via(7), track(7, 0, 10, 0, "N")})
                .status;
        };
        CHECK(vias("", 0.4) == kPass);
        CHECK(vias("(remove_unused_layers yes)", 0.0) == kPass);
        CHECK(vias("(remove_unused_layers yes)", 0.4) == kUnassessed);
        CHECK(vias("(padstack (mode front_inner_back) (layer \"Inner\" (size 1.2)))", 0.6) == kUnassessed);
    }
    SECTION("zones") {
        const std::string box = "(pts (xy -1 -1) (xy 11 -1) (xy 11 1) (xy -1 1))";
        const std::string fill = "(filled_polygon " + f + box + ")";
        const auto zone = [&](const std::string& net, const std::string& more, const std::string& layer) {
            return "(zone (net \"" + net + "\") " + layer + " (polygon " + box + ") " + more + ")";
        };
        CHECK(status(zone("N", fill, f)) == kPass);
        CHECK(status(zone("N", "", f)) == kUnassessed);
        CHECK_THAT(join({zone("N", "", f)}).reason, ContainsSubstring("Fill the zones on these nets: N."));
        CHECK(status(zone("OTHER", "", f)) == kFail);
        CHECK(status(zone("", "", f)) == kFail);
        CHECK(status(zone("N", "(keepout (tracks not_allowed))", f)) == kFail);
        CHECK(status(zone("N", fill, "(layers \"F&B.Cu\")")) == kPass);
        // Zones in a footprint use board coordinates.
        CHECK(status(part("X1", 40, 40, zone("N", fill, f), "90")) == kPass);
        CHECK(status(part("X1", 40, 40, zone("N", "", "(layers \"*.Cu\")"))) == kUnassessed);
        // A track in the open part of a U-shaped fill does not touch it.
        const std::string u = "(pts (xy -1 -3) (xy 11 -3) (xy 11 5) (xy 9 5) (xy 9 -1) (xy 1 -1) (xy 1 5) (xy -1 5))";
        const std::string u_zone = "(zone (net \"N\") " + f + " (polygon " + u + ") (filled_polygon " + f + u + "))";
        CHECK(status(u_zone) == kPass);
        ProtectionCheckSpec check;
        check.states = {{"on", {"J1.1"}, {"T1.1"}, {{"J1.1", "T1.1"}}, {}}};
        const Items ends = {part("J1", 0, 0, pad("1", 0, 0, "N")), part("T1", 5, 2, pad("1", 0, 0, "T")), u_zone};
        CHECK(audit(ends + Items{track(3, 2, 7, 2, "T")}, check).states[0].connections[0].status == kFail);
        CHECK(audit(ends + Items{track(3, 2, 9, 2, "T")}, check).states[0].connections[0].status == kPass);
        // The two ends are in the cutout of an unfilled pour, or one end is on the pour.
        const auto ring = [&](double x0, double x1) {
            const auto box = [](double a, double b, double c, double d) {
                return " (polygon (pts " + xy("xy", a, b) + xy("xy", c, b) + xy("xy", c, d) + xy("xy", a, d) + "))";
            };
            return "(zone (net \"N\") " + f + box(-20, -20, 30, 20) + box(x0, -10, x1, 10) + ")";
        };
        CHECK(status(ring(-5, 15)) == kFail);
        CHECK(status(part("X1", 40, 40, ring(-5, 15))) == kFail);
        CHECK(status(ring(3, 7)) == kUnassessed);
        const std::string crossing = "(pts (xy 4 -5) (xy 6 -5) (xy 6 3) (xy 4 3))";
        CHECK(audit(ends + Items{"(gr_poly " + crossing + f + ")"}, check).states[0].connections[0].status == kPass);
    }
    SECTION("graphics") {
        const std::string line = "(gr_line (start 0 0) (end 10 0) ";
        CHECK(status(line + "(stroke (width 0.2) (type solid)) " + f + ")") == kPass);
        CHECK(status(line + "(width 0.2) " + f + ")") == kPass);
        CHECK(status(line + "(stroke (width 0.2) (type dash)) " + f + ")") == kUnassessed);
        CHECK(status(line + "(stroke (width 0)) " + f + ")") == kFail);
        CHECK(status(line + "(stroke (width 0.2)) (layer \"F.SilkS\"))") == kFail);
        CHECK(status(line + "(stroke (width 0.2)) (layers \"F.Cu\" \"F.Mask\") (net \"N\"))") == kPass);
        const std::string rect = "(gr_rect (start -1 -1) (end 11 1) (stroke (width 0)) ";
        CHECK(status(rect + "(fill yes) " + f + ")") == kPass);
        CHECK(status(rect + "(fill no) " + f + ")") == kFail);
        CHECK(status(rect + "(fill hatch) " + f + ")") == kUnassessed);
        CHECK(status(rect + "(radius 0.5) (fill yes) " + f + ")") == kUnassessed);
        CHECK(status("(gr_rect (start 0 0) (end 10 4) (stroke (width 0.2)) (fill no) " + f + ")") == kPass);
        CHECK(status("(gr_circle (center 5 0) (end 11 0) (stroke (width 0)) (fill yes) " + f + ")") == kPass);
        CHECK(status("(gr_circle (center 5 0) (end 10 0) (stroke (width 0.2)) (fill no) " + f + ")") == kPass);
        CHECK(status("(gr_circle (center 5 0) (end 11 0) (stroke (width 0.2)) (fill no) " + f + ")") == kFail);
        CHECK(status("(gr_arc (start 0 0) (mid 5 5) (end 10 0) (stroke (width 0.2)) " + f + ")") == kPass);
        CHECK(status("(gr_poly (pts (xy -1 1) (xy 11 1) (xy 5 -20)) (fill yes) " + f + ")") == kPass);
        CHECK(status("(gr_poly (pts (xy -1 -1) (xy 11 -1) (xy 11 1)) (fill yes) " + f + ")") == kFail);
        CHECK(status("(gr_poly (pts (xy 0 0) (xy 10 0)) " + f + ")") == kUnassessed);
        CHECK(status("(gr_poly (pts (xy -1 0) (arc (start -1 1) (mid 5 2) (end 11 1)) (xy 11 0)) " + f + ")") == kUnassessed);
        CHECK(status("(gr_curve (pts (xy 0 0) (xy 3 3) (xy 7 3) (xy 10 0)) (stroke (width 0.2)) " + f + ")") == kUnassessed);
        CHECK_THAT(join({"(gr_curve (pts (xy 0 0) (xy 3 3) (xy 7 3) (xy 10 0)) " + f + ")"}).reason,
                   ContainsSubstring("exact shape"));
        CHECK(status("(target plus (at 5 0) (size 6) (width 0.1) " + f + ")") == kUnassessed);
        // A net tie: the copper is in a rotated footprint.
        const std::string tie = "(fp_poly (pts (xy 0 -6) (xy 0.4 -6) (xy 0.4 6) (xy 0 6)) (stroke (width 0)) (fill yes) ";
        CHECK(status(part("NT1", 5, 0, tie + f + ")", "90")) == kPass);
        CHECK(status(part("NT1", 5, 0, tie + f + ")")) == kFail);
    }
    SECTION("text") {
        const std::string font = "(effects (font (size 1 1)))";
        CHECK(status("(gr_text \"LONG COPPER\" (at 5 0 0) " + f + font + ")") == kUnassessed);
        CHECK(status("(gr_text \"LONG COPPER\" (at 5 0 90) " + f + font + ")") == kFail);
        CHECK(status("(gr_text \"A\" (at 5 0 unlocked) " + f + ")") == kFail);
        CHECK(status("(gr_text \"${A}\" (at 5 0) " + f + font + ")") == kUnassessed);
        CHECK(status(part("X1", 5, 0, "(fp_text user \"LONG COPPER\" (at 0 0) " + f + font + ")")) == kUnassessed);
        CHECK(status(part("X1", 5, 0, "(fp_text user \"LONG COPPER\" (at 0 0) " + f + " hide " + font + ")")) == kFail);
        CHECK(status(part("X1", 5, 0, "(property \"K\" \"LONG COPPER\" (at 0 0) " + f + "(hide yes) " + font + ")")) == kFail);
        CHECK(status("(dimension (type aligned) " + f + " (pts (xy 0 0) (xy 10 0)) (height 2) (gr_text \"10\" (at 5 2) " + f +
                     font + "))") == kUnassessed);
    }
    SECTION("pad shapes") {
        // One pad of X1 at the center joins the two end pads.
        const auto middle = [&](const std::string& type, const std::string& rest) {
            return status(part("X1", 5, 0, pad("1", 0, 0, "N", rest, type)));
        };
        const std::string layers = " (layers \"F.Cu\")";
        const std::string size = "(size 10 0.5)" + layers;
        CHECK(middle("smd rect", size) == kPass);
        CHECK(middle("smd oval", size) == kPass);
        CHECK(middle("smd circle", "(size 10 10)" + layers) == kPass);
        CHECK(middle("smd roundrect", size + "(roundrect_rratio 0.25)") == kPass);
        CHECK(middle("smd roundrect", size) == kUnassessed);
        CHECK(middle("smd roundrect", size + "(roundrect_rratio 0) (chamfer_ratio 0.2) (chamfer top_left)") == kPass);
        CHECK(middle("smd trapezoid", size + "(rect_delta 0.2 0)") == kPass);
        CHECK(middle("smd trapezoid", "(size 9 0.5) (rect_delta 0 0.8)" + layers) == kUnassessed);
        CHECK(middle("smd strange", size) == kUnassessed);
        CHECK(middle("smd rect", size + "(padstack (mode custom))") == kUnassessed);
        const std::string custom = "(size 0.5 0.5)" + layers + "(options (clearance outline) (anchor rect)) (primitives ";
        CHECK(middle("smd custom", custom + "(gr_line (start -5 0) (end 5 0) (width 0.2)))") == kPass);
        CHECK(middle("smd custom", custom + "(gr_curve (pts (xy -5 0) (xy 0 1) (xy 0 1) (xy 5 0)) (width 0.2)))") == kUnassessed);
        CHECK(middle("smd custom", custom + ")") == kFail);
        CHECK(middle("np_thru_hole oval", "(size 10 0.5) (drill 0.3)" + layers) == kUnassessed);
        CHECK(middle("np_thru_hole circle", "(size 10 10) (drill 10)" + layers) == kFail);

        // The plated holes of T1 and T2 join the front and back layers.
        const auto holes = [&](const std::string& rest, double reach) {
            const std::string body = pad("1", 0, 0, "N", rest + " (layers \"*.Cu\")", "thru_hole oval");
            return join({part("T1", 3, 0, body), part("T2", 7, 0, body), track(0, 0, 3 - reach, 0, "N"),
                         track(3, 0, 7, 0, "N", "B.Cu"), track(7, 0, 10, 0, "N")})
                .status;
        };
        CHECK(holes("(size 1 1.6) (drill oval 0.4 1)", 0.55) == kPass);
        CHECK(holes("(size 1 1.6) (drill oval 0.4 1) (remove_unused_layers yes)", 0.55) == kUnassessed);
        CHECK(holes("(size 1 1.6) (drill 0.4) (remove_unused_layers yes)", 0.0) == kPass);
    }
}

TEST_CASE("protection check: the input order does not change the report", "[protection_audit]") {
    auto check = connector_check();
    check.parts = {{"JP1", "series", {{"1", "2"}}, "s"}, {"R7", "series", {{"1", "2"}}, "s"}};
    check.states[0].exposed = {"J1.B6", "J1:A6"};
    check.states[0].required.push_back({"J1.B6", "U1.24"});
    check.states[0].switches[0].pairs = {{"1", "15"}, {"2", "14"}};
    auto second = check;
    second.name = "SECOND";
    Items items = connector_board() + bypass_jumper();
    const auto text = [](const Items& i, const std::vector<ProtectionCheckSpec>& specs) {
        const auto reports = audit_protection_checks(read_kicad_pcb(board(i)), specs);
        return format_protection_checks_json(reports) + render_protection_checks_html(reports);
    };
    const std::string expected = text(items, {check, second});
    CHECK_THAT(expected, ContainsSubstring("protection_bypass_path"));

    auto changed = check;
    std::reverse(changed.parts.begin(), changed.parts.end());
    std::reverse(changed.states.begin(), changed.states.end());
    for (auto& s : changed.states) {
        std::reverse(s.exposed.begin(), s.exposed.end());
        std::reverse(s.required.begin(), s.required.end());
        for (auto& sw : s.switches) {
            std::reverse(sw.pairs.begin(), sw.pairs.end());
            for (auto& p : sw.pairs) std::swap(p.first, p.second);
        }
    }
    auto changed_second = changed;
    changed_second.name = "SECOND";
    for (std::size_t i = 0; i < items.size(); ++i) {
        std::rotate(items.begin(), items.begin() + 1, items.end());
        CHECK(text(items, {changed_second, changed}) == expected);
    }
    std::reverse(items.begin(), items.end());
    CHECK(text(items, {changed, changed_second}) == expected);
}

TEST_CASE("protection check: plan schema", "[protection_audit][plan]") {
    auto check = connector_check();
    check.parts = {{"JP1", "series", {{"1", "2"}, {"3", "4"}}, "page \"4\""}, {"D1", "shunt", {}, "s"}};
    const RoutingPlan plan = plan_with(check);
    const std::string text = serialize_routing_plan_json(plan);
    const auto parsed = parse_routing_plan_json(text);
    REQUIRE(parsed.ok);
    CHECK(parsed.plan == plan);
    CHECK(serialize_routing_plan_json(parsed.plan) == text);
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);
    CHECK(serialize_routing_plan_json(make_default_autoroute_plan()).find("protection_checks") == std::string::npos);

    const auto errors = [](const std::string& value) {
        const auto r = parse_routing_plan_json(R"({"schema_version":1,"stages":[{"stage":"route"}],"protection_checks":)" +
                                               value + "}");
        CHECK_FALSE(r.ok);
        std::string out;
        for (const auto& e : r.errors) out += e.path + ": " + e.message + "\n";
        return out;
    };
    CHECK_THAT(errors("1"), ContainsSubstring("protection_checks: expected an array"));
    CHECK_THAT(errors("[1]"), ContainsSubstring("expected a protection check object"));
    const std::string unknown = errors(
        R"([{"nam":1,"parts":[{"x":1}],"states":[{"x":1,"switches":[{"x":1,"pairs":1}],"required":[1,["a"]]}]}])");
    CHECK_THAT(unknown, ContainsSubstring("unknown protection check field 'nam'"));
    CHECK_THAT(unknown, ContainsSubstring("unknown protection part field"));
    CHECK_THAT(unknown, ContainsSubstring("unknown protection state field"));
    CHECK_THAT(unknown, ContainsSubstring("unknown protection switch field"));
    CHECK_THAT(unknown, ContainsSubstring("expected an array of pairs"));
    CHECK_THAT(unknown, ContainsSubstring("expected two names"));

    const auto invalid = [&](const auto& change, const std::string& message) {
        RoutingPlan p = plan;
        change(p.protection_checks[0]);
        std::string out;
        for (const auto& e : validate_routing_plan(p)) out += e.path + ": " + e.message + "\n";
        CHECK_THAT(out, ContainsSubstring(message));
    };
    using Check = ProtectionCheckSpec;
    invalid([](Check& c) { c.name.clear(); }, "[0].name: name must not be empty");
    invalid([](Check& c) { c.source.clear(); }, "[0].source: source must not be empty");
    invalid([](Check& c) { c.states.clear(); }, "at least one state");
    invalid([](Check& c) { c.parts[1].ref = "JP1"; }, "parts[1].ref: duplicate ref 'JP1'");
    invalid([](Check& c) { c.parts[0].source.clear(); }, "parts[0].source");
    invalid([](Check& c) { c.parts[0].kind = "fuse"; }, "expected series, shunt or isolated");
    invalid([](Check& c) { c.parts[0].kind = "isolated"; }, "an isolated part has no pairs");
    invalid([](Check& c) { c.parts[0].pairs[1].second = "3"; }, "pairs[1]: expected two different pad names");
    invalid([](Check& c) { c.states[1].state = "plug_a"; }, "duplicate state 'plug_a'");
    invalid([](Check& c) { c.states[0].exposed.clear(); }, "exposed: at least one pin");
    invalid([](Check& c) { c.states[0].exposed = {"J1"}; }, "exposed[0]: invalid pin reference");
    invalid([](Check& c) { c.states[0].exposed = {"J1.A6", "J1:A6"}; }, "exposed[1]: duplicate pin");
    invalid([](Check& c) { c.states[0].exposed.push_back("U1.24"); }, "is exposed and protected");
    invalid([](Check& c) { c.states[0].switches[0].source.clear(); }, "switches[0].source");
    invalid([](Check& c) { c.states[0].switches[0].ref = "D1"; }, "'D1' is also in parts");
    invalid([](Check& c) { c.states[0].required[0].first = "J1.B6"; }, "first pin must be in exposed");
    invalid([](Check& c) { c.states[0].required[0].second = "U1"; }, "second pin must be in protected");
    RoutingPlan two = plan;
    two.protection_checks.push_back(plan.protection_checks[0]);
    REQUIRE_FALSE(validate_routing_plan(two).empty());
    CHECK_THAT(validate_routing_plan(two)[0].message, ContainsSubstring("duplicate name 'USB'"));
}

TEST_CASE("protection check: JSON and HTML reports", "[protection_audit][cli]") {
    auto check = connector_check();
    check.parts = {{"JP1", "series", {{"1", "2"}}, "page <4> & \"5\"\n"}};
    const TempDir dir;
    const std::string pcb = dir.write("b.kicad_pcb", board(connector_board() + bypass_jumper()));
    const std::string plan = dir.write("p.json", serialize_routing_plan_json(plan_with(check)));
    const auto run = [&](const std::string& tag, const std::vector<std::string>& more, int expected = kExitOk) {
        std::vector<std::string> args = {"--pcb-in", pcb, "--audit-board", "--audit-json", (dir.path / (tag + ".json")).string(),
                                         "--report-html", (dir.path / (tag + ".html")).string()};
        args.insert(args.end(), more.begin(), more.end());
        std::ostringstream out, err;
        const int code = run_cli(args, out, err);
        INFO(out.str() << err.str());
        CHECK(code == expected);
        return std::pair{dir.read(tag + ".json"), dir.read(tag + ".html")};
    };
    const auto one = run("one", {"--plan", plan, "--threads", "1"});
    const auto four = run("four", {"--plan", plan, "--threads", "4"});
    CHECK(one == four);
    const auto& [json, html] = one;
    CHECK_THAT(json, ContainsSubstring("\"state\":\"plug_b\",\"status\":\"fail\""));
    CHECK_THAT(json, ContainsSubstring("\"from\":\"J1.B6\",\"to\":\"U1.24\",\"status\":\"fail\",\"code\":\"protection_bypass_path\""));
    CHECK_THAT(json, ContainsSubstring("\"path_text\":\"J1.B6 > [USB_B] > JP1.1 > JP1.2 > [USB_DP] > U1.24\""));
    CHECK_THAT(json, ContainsSubstring("page <4> & \\\"5\\\"\\u000a"));
    CHECK_THAT(json, ContainsSubstring("protection_failures=1"));
    CHECK_THAT(html, ContainsSubstring("<h2>Protection Switch Checks</h2>"));
    CHECK_THAT(html, ContainsSubstring("State <code>plug_b</code> &mdash; fail"));
    CHECK_THAT(html, ContainsSubstring("J1.B6 &gt; [USB_B] &gt; JP1.1 &gt; JP1.2 &gt; [USB_DP] &gt; U1.24"));
    CHECK_THAT(html, ContainsSubstring("page &lt;4&gt; &amp; &quot;5&quot;"));
    // The board audit has the same section.
    BoardAuditOptions options;
    options.protection_checks = {check};
    const auto audited = audit_board(read_kicad_pcb(dir.read("b.kicad_pcb")), nullptr, options);
    CHECK_THAT(format_board_audit_json(audited), ContainsSubstring("\"protection_checks\": [{\"name\":\"USB\""));
    CHECK(count_protection_results(audited.protection_checks, kPass) == 3);

    // An open connection names its pins and has no path. An unassessed result has its own reason.
    Items open = connector_board();
    open.erase(open.begin() + 3);
    dir.write("b.kicad_pcb", board(open));
    // The open net gives exit code 2 with and without the check.
    const auto broken = run("broken", {"--plan", plan}, 2);
    CHECK_THAT(broken.first, ContainsSubstring("\"code\":\"protection_open_normal_path\""));
    CHECK_THAT(broken.first, ContainsSubstring("\"path_text\":\"\",\"path\":[]"));
    CHECK_THAT(broken.first, ContainsSubstring("protection_unassessed=1"));
    CHECK_THAT(broken.first, ContainsSubstring("\"code\":\"protection_unassessed\""));
    CHECK_THAT(broken.second, ContainsSubstring("protection_open_normal_path"));

    // Without a check the reports have no new text.
    const auto none = run("none", {}, 2);
    // Match protection-switch keys specifically (fab_profile now carries via_protection_*).
    CHECK(none.first.find("protection_checks") == std::string::npos);
    CHECK(none.first.find("protection_failures") == std::string::npos);
    CHECK(none.first.find("protection_unassessed") == std::string::npos);
    CHECK(none.first.find("protection_bypass") == std::string::npos);
    CHECK(none.first.find("protection_open_normal") == std::string::npos);
    CHECK(none.second.find("Protection Switch") == std::string::npos);
    CHECK(audit_protection_checks(read_kicad_pcb(board({})), {}).empty());
}

namespace {

// A USB-C board with a TPD6S300A, routed by HyperRoute. See the README in its folder.
std::string usb_c_file(const std::string& name) {
    std::ifstream is(fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "protection_switch" / name, std::ios::binary);
    REQUIRE(is);
    std::ostringstream os;
    os << is.rdbuf();
    return os.str();
}

// Remove the DNP attribute of one part.
std::string fit_part(std::string text, const std::string& ref) {
    const auto name = text.find("(property \"Reference\" \"" + ref + "\"");
    REQUIRE(name != std::string::npos);
    const std::string dnp = "(attr smd dnp)";
    const auto attr = text.find(dnp, name);
    REQUIRE(attr != std::string::npos);
    REQUIRE(attr < text.find("\n\t(footprint ", name));
    return text.replace(attr, dnp.size(), "(attr smd)");
}

// Remove the tracks and vias of one net.
std::string without_tracks(std::string text, const std::string& net) {
    std::size_t removed = 0;
    for (const std::string head : {"\n\t(segment\n", "\n\t(via\n"}) {
        for (auto at = text.find(head); at != std::string::npos;) {
            const auto end = text.find("\n\t)", at + 1);
            REQUIRE(end != std::string::npos);
            if (text.substr(at, end - at).find("(net \"" + net + "\")") == std::string::npos) {
                at = text.find(head, end);
                continue;
            }
            text.erase(at, end + 3 - at);
            ++removed;
            at = text.find(head, at);
        }
    }
    REQUIRE(removed > 0);
    return text;
}

}  // namespace

TEST_CASE("protection check: the SatNOGS COMMS eFuse separates the 3V3 rail", "[protection_audit][item528]") {
    const auto path = fs::path(KR_SOURCE_DIR) / "bench/corpus/complex/satnogs-comms/satnogs-comms.kicad_pcb";
    std::ifstream file(path);
    REQUIRE(file);
    std::string first;
    std::getline(file, first);
    if (first.starts_with("version https://git-lfs.github.com/spec/"))
        SKIP("Fetch the SatNOGS COMMS board with Git LFS.");

    // C502 and C517 are the capacitors on opposite sides of U501. JP502 is open.
    const auto plan = parse_routing_plan_json(R"({
        "schema_version":1,"stages":[{"stage":"route"}],
        "protection_checks":[{"name":"3V3_D","source":"SatNOGS COMMS U501 Vin_5 and Vout_6",
          "parts":[{"ref":"JP502","kind":"isolated","source":"SolderJumper_2_Open"}],
          "states":[{"state":"on","exposed":["C502.2"],"protected":["C517.1"],
            "required":[["C502.2","C517.1"]],
            "switches":[{"ref":"U501","pairs":[["5","6"]],"source":"TPS259472A"}]}]}]})");
    REQUIRE(plan.ok);
    const auto reports = audit_protection_checks(read_kicad_pcb_file(path.string()), plan.plan.protection_checks);
    REQUIRE(reports.size() == 1);
    const auto& state = reports.front().states.at(0);
    CHECK(state.status == kPass);
    const auto& connection = state.connections.at(0);
    CHECK(connection.status == kPass);
    CHECK_THAT(format_protection_path(connection.path), ContainsSubstring("U501.5 > U501.6"));
    CHECK(state.isolation.at(0).status == kPass);
    CHECK(state.isolation.at(0).path.empty());
}

TEST_CASE("protection check: a routed USB-C board with a TPD6S300A", "[protection_audit]") {
    const auto plan = parse_routing_plan_json(usb_c_file("plan.json"));
    REQUIRE(plan.ok);
    REQUIRE(validate_routing_plan(plan.plan).empty());
    const std::string good = usb_c_file("usb_c.kicad_pcb");
    const auto states = [&](const std::string& text) {
        const auto reports = audit_protection_checks(read_kicad_pcb(text), plan.plan.protection_checks);
        REQUIRE(reports.size() == 1);
        REQUIRE(reports[0].states.size() == 2);
        return reports[0].states;
    };
    // The isolation failures of a state, as "FROM TO".
    const auto failures = [](const ProtectionStateReport& state) {
        Items out;
        for (const auto& r : state.isolation)
            if (r.status == kFail) out.push_back(r.from + " " + r.to);
        return out;
    };
    SECTION("the correct assembly passes") {
        for (const auto& state : states(good)) {
            CHECK(state.status == kPass);
            CHECK(state.connections.size() == 4);
            CHECK(state.isolation.size() == 18);
        }
    }
    SECTION("a bypass of CC2 fails for one plug direction") {
        const auto s = states(fit_part(good, "R5"));
        CHECK(s[0].status == kPass);
        CHECK(s[1].status == kFail);
        CHECK(failures(s[1]) == Items{"J1.B5 U2.1", "J1.B5 U2.14"});
        for (const auto& r : s[1].isolation)
            if (r.status == kFail) CHECK_THAT(format_protection_path(r.path), ContainsSubstring("R5.1 > R5.2"));
    }
    SECTION("a bypass of D+ fails for both plug directions") {
        const auto s = states(fit_part(good, "R6"));
        CHECK(failures(s[0]) == Items{"J1.A6 J2.8"});
        CHECK(failures(s[1]) == Items{"J1.B6 J2.8"});
    }
    SECTION("an open CC1 line is an open normal path") {
        const auto s = states(without_tracks(good, "CC1"));
        CHECK(s[0].status == kFail);
        CHECK(failures(s[0]).empty());
        CHECK(s[0].connections[0].finding == ProtectionFindingKind::OpenNormalPath);
        CHECK(s[1].status == kPass);
    }
}
