// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 388: read layout templates, find their circuits on a board, and place the parts.
// The parts and the datasheets of these tests do not exist.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/layout_match.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/thermal_placement.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

LayoutCitation cite() { return {7, "Layout guidelines", "", "Put the capacitor close to the IC."}; }

LayoutTemplatePin tpin(std::string number, std::string name, std::string function, std::optional<Vec2> at = {}) {
    LayoutTemplatePin p;
    p.number = std::move(number);
    p.name = std::move(name);
    p.function = std::move(function);
    p.position_mm = at;
    p.citation = cite();
    return p;
}

LayoutTemplatePart tpart(std::string id, std::string kind, std::string a, std::string b,
                         std::optional<Vec2> at = {}, std::optional<double> angle = {}) {
    LayoutTemplatePart p;
    p.id = std::move(id);
    p.role = p.id;
    p.kind = std::move(kind);
    p.topology_basis = "user";
    p.terminals = {{std::move(a), ""}, {std::move(b), ""}};
    p.position_mm = at;
    p.angle_deg = angle;
    p.citations = {cite()};
    return p;
}

// A switching converter in a package with two rows of three pins. The pins are 0.95 mm apart.
//   GND 1   6 BST
//   SW  2   5 EN
//   VIN 3   4 FB
LayoutTemplate buck(bool positions) {
    LayoutTemplate t;
    t.mpn = "ZX100DSGR";
    t.package = "DSG";
    t.device_kind = "switching_regulator";
    t.provider = "local_pdf";
    t.file = "zx100.pdf";
    const auto at = [&](double x, double y) { return positions ? std::optional<Vec2>({x, y}) : std::nullopt; };
    t.pins = {tpin("1", "GND", "ground", at(-1.3, 0.95)), tpin("2", "SW", "switch", at(-1.3, 0)),
              tpin("3", "VIN", "supply_in", at(-1.3, -0.95)), tpin("4", "FB", "feedback", at(1.3, -0.95)),
              tpin("5", "EN", "enable", at(1.3, 0)), tpin("6", "BST", "boot", at(1.3, 0.95))};
    const auto angle = [&](double a) { return positions ? std::optional<double>(a) : std::nullopt; };
    t.parts = {tpart("input_capacitor", "capacitor", "VIN", "GND", at(-4.0, -1.5), angle(90)),
               tpart("inductor", "inductor", "SW", "VOUT", at(-8.0, 0.0), angle(180)),
               tpart("output_capacitor", "capacitor", "VOUT", "GND", at(-8.0, 5.0), angle(0)),
               tpart("boot_capacitor", "capacitor", "BST", "SW", at(0.0, 3.5), angle(180)),
               tpart("feedback_top", "resistor", "VOUT", "FB", at(4.0, -1.0), angle(-90)),
               tpart("feedback_bottom", "resistor", "FB", "GND", at(4.0, -4.5), angle(270))};
    return t;
}

PlacerPin pad(std::string name, std::string net, double x_mm, double y_mm) {
    PlacerPin p;
    p.name = std::move(name);
    p.net_name = std::move(net);
    p.local_pos_um = {x_mm * 1000.0, y_mm * 1000.0};
    p.pad_radius_um = 250.0;
    return p;
}

PlacerPart two_pads(std::string ref, std::string net1, std::string net2, double half = 0.8) {
    PlacerPart p;
    p.ref = std::move(ref);
    p.pins = {pad("1", std::move(net1), -half, 0), pad("2", std::move(net2), half, 0)};
    p.local_courtyard_um = {-(half + 0.4) * 1000.0, -600.0, (half + 0.4) * 1000.0, 600.0};
    p.pos_um = {-20000.0, -20000.0};
    return p;
}

PlacerPart buck_ic(const std::string& ref = "U1", const std::string& n = "") {
    PlacerPart p;
    p.ref = ref;
    p.pins = {pad("1", "GND", -1.3, 0.95), pad("2", "SW" + n, -1.3, 0), pad("3", "VIN" + n, -1.3, -0.95),
              pad("4", "FB" + n, 1.3, -0.95), pad("5", "VIN" + n, 1.3, 0), pad("6", "BST" + n, 1.3, 0.95)};
    p.local_courtyard_um = {-1900.0, -1700.0, 1900.0, 1700.0};
    p.pos_um = {25000.0, 20000.0};
    p.locked = true;
    return p;
}

struct Circuit {
    PlacerBoard board;
    std::vector<LayoutPartFacts> facts;
};

void add(Circuit& c, PlacerPart part, std::string mpn = "", bool fitted = true) {
    c.facts.push_back({part.ref, std::move(mpn), "", fitted, {}});
    c.board.parts.push_back(std::move(part));
}

void outline(Circuit& c, double w = 50000.0, double h = 40000.0) { c.board.outline_um = {{0, 0}, {w, 0}, {w, h}, {0, h}}; }

// The references do not say what a part does: C1 is not the input capacitor.
Circuit buck_board() {
    Circuit c;
    outline(c);
    add(c, buck_ic(), "ZX100DSG");
    add(c, two_pads("C1", "GND", "+3V3"));
    add(c, two_pads("C2", "SW", "BST"));
    add(c, two_pads("C3", "VIN", "GND"));
    add(c, two_pads("L1", "SW", "+3V3", 2.0));
    add(c, two_pads("R1", "FB", "GND"));
    add(c, two_pads("R2", "+3V3", "FB"));
    return c;
}

PlacerPart& part(PlacerBoard& b, std::string_view ref) {
    return *std::find_if(b.parts.begin(), b.parts.end(), [&](const PlacerPart& p) { return p.ref == ref; });
}

std::string ref_of(const LayoutIcMatch& m, const std::string& id) {
    for (const auto& p : m.parts) {
        if (p.id == id) return p.ref;
    }
    return "?";
}

const LayoutPartResult& result(const LayoutPlacementReport& r, std::string_view ref) {
    return *std::find_if(r.parts.begin(), r.parts.end(), [&](const auto& p) { return p.target.part_ref == ref; });
}

PlacerResult place(const Circuit& c, const std::vector<LayoutTemplate>& templates, PlacerOptions options = {}) {
    FloorplanSpec plan;
    plan.layout = build_layout_plan(c.board, c.facts, templates);
    return place_board(c.board, plan, options);
}

// The position of a point of the IC frame on the board, from the definition and not from the code.
Vec2 on_board(const PlacerPart& ic, Vec2 mm) {
    const double a = ic.angle_deg * std::numbers::pi / 180.0;
    const double x = (ic.side == PlacerSide::Back ? -mm.x : mm.x) * 1000.0, y = mm.y * 1000.0;
    return {ic.pos_um.x + x * std::cos(a) - y * std::sin(a), ic.pos_um.y + x * std::sin(a) + y * std::cos(a)};
}

const std::string kFile = R"({"kind":"hyperroute_layout_templates","schema_version":1,"templates":[{
"mpn":"ZX7","package":"SOT","device_kind":"linear_regulator","provider":"user","reviewed":true,"extractor_version":1,
"unknown":["copper[0].width_mm"],"document":{"file":"zx7.pdf","title":"ZX7 \"LDO\"","revision":"B","sha256":"00","source_url":""},
"figure":{"page":9,"section":"","figure":"Figure 9-1","text":""},
"pins":[{"number":"1","name":"IN","function":"supply_in","position_mm":[-1,1],"figure_xy":[10,20],"citation":{"page":3,"section":"","figure":"","text":"IN"}},
{"number":"2","name":"GND","function":"ground","position_mm":[-1,-1],"figure_xy":null,"citation":{"page":3,"section":"","figure":"","text":"GND"}},
{"number":"3","name":"OUT","function":"output","position_mm":[1,0],"citation":{"page":3,"section":"","figure":"","text":"OUT"}}],
"parts":[{"id":"cin","kind":"capacitor","role":"input_capacitor","topology_basis":"cited_text","terminals":[{"node":"IN","pad":"1"},{"node":"GND","pad":null}],
"near_pins":["1"],"position_mm":[-3,0],"angle_deg":-90,"max_distance_mm":2.5,"figure_xy":null,"side":"opposite",
"citations":[{"page":8,"section":"Layout","figure":"","text":"close"}]}],
"copper":[{"type":"path","node":"IN","style":"short_wide","width_mm":null,"citations":[{"page":8,"section":"","figure":"","text":"w"}]},
{"type":"separation","node":"OUT","from_node":"IN","min_mm":0.5,"citations":[{"page":8,"section":"","figure":"","text":"s"}]},
{"type":"thermal_vias","node":"GND","where":"positions","drill_mm":0.3,"pitch_mm":1,"count":2,"positions_mm":[[0,0],[1,0]],"citations":[{"page":8,"section":"","figure":"","text":"v"}]},
{"type":"pour","node":"GND","layer":"same","polygon_mm":[[0,0],[1,0],[1,1]],"citations":[{"page":8,"section":"","figure":"","text":"p"}]},
{"type":"keepout","polygon_mm":null,"blocks":["tracks","vias"],"citations":[{"page":8,"section":"","figure":"","text":"k"}]}]}]})";

std::string with(std::string from, const std::string& to) {
    std::string s = kFile;
    const auto i = s.find(from);
    REQUIRE(i != std::string::npos);
    return s.replace(i, from.size(), to);
}

std::string parse_error(const std::string& text) {
    std::vector<LayoutTemplate> out(3);
    std::string error;
    CHECK_FALSE(parse_layout_templates_json(text, out, &error));
    CHECK(out.size() == 3);  // no partial result
    CHECK_FALSE(parse_layout_templates_json(text, out));
    return error;
}

}  // namespace

TEST_CASE("item388: a template file gives each value of the source", "[datasheet_layout]") {
    std::vector<LayoutTemplate> all;
    std::string error;
    REQUIRE(parse_layout_templates_json(kFile, all, &error));
    REQUIRE(all.size() == 1);
    const LayoutTemplate& t = all[0];
    CHECK(t.mpn == "ZX7");
    CHECK(t.reviewed);
    CHECK(t.revision == "B");
    CHECK(t.unknown == std::vector<std::string>{"copper[0].width_mm"});
    REQUIRE(t.figure);
    CHECK(t.figure->figure == "Figure 9-1");
    REQUIRE(t.pins.size() == 3);
    CHECK(t.pins[0].position_mm->x == -1.0);
    CHECK(t.pins[0].figure_xy->y == 20.0);
    CHECK_FALSE(t.pins[1].figure_xy);
    CHECK(t.pins[2].function == "output");
    const LayoutTemplatePart& cin = t.parts.at(0);
    CHECK(cin.terminals[0].pad == "1");
    CHECK(cin.terminals[1].pad.empty());
    CHECK(cin.near_pins == std::vector<std::string>{"1"});
    CHECK(*cin.angle_deg == -90.0);
    CHECK(*cin.max_distance_mm == 2.5);
    CHECK(cin.opposite_side);
    CHECK(cin.citations[0].page == 8);
    REQUIRE(t.copper.size() == 5);
    CHECK_FALSE(t.copper[0].width_mm);
    CHECK(t.copper[1].from_node == "IN");
    CHECK(*t.copper[1].min_mm == 0.5);
    CHECK(*t.copper[2].count == 2);
    CHECK(t.copper[2].positions_mm.size() == 2);
    CHECK(t.copper[3].polygon_mm.size() == 3);
    CHECK(t.copper[4].polygon_mm.empty());
    CHECK(t.copper[4].blocks == std::vector<std::string>{"tracks", "vias"});

    REQUIRE(parse_layout_templates_json(R"({"kind":"hyperroute_layout_templates","schema_version":1,"templates":[]})", all));
    CHECK(all.empty());
}

TEST_CASE("item388: a damaged template file gives a clear error", "[datasheet_layout]") {
    const std::vector<std::tuple<std::string, std::string, std::string>> rows = {
        {"\"kind\":\"hyperroute_layout_templates\"", "\"kind\":\"other\"", "'kind' must be"},
        {"\"schema_version\":1", "\"schema_version\":2", "'schema_version' must be 1"},
        {"\"reviewed\":true", "\"reviewed\":1", "'reviewed' is missing or has the wrong type"},
        {"\"reviewed\":true", "\"reviewed\":true,\"extra\":1", "unknown key 'extra'"},
        {"\"mpn\":\"ZX7\"", "\"mpn\":\"\"", "'mpn' is empty or too long"},
        {"\"mpn\":\"ZX7\"", "\"mpn\":\"Z\\u0007\"", "'mpn' has a control character"},
        {"\"provider\":\"user\"", "\"provider\":\"web\"", "'provider' has an unknown value 'web'"},
        {"\"file\":\"zx7.pdf\",\"title\":\"ZX7 \\\"LDO\\\"\"", "\"file\":\"\",\"title\":\"\"", "must name its source"},
        {"\"number\":\"2\"", "\"number\":\"1\"", "pin 1 occurs two times"},
        {"[-1,1]", "[-1]", "'position_mm' must be [x, y]"},
        {"[-1,1]", "[-501,1]", "'position_mm' is out of range"},
        {"\"page\":3", "\"page\":0", "not a number in its range"},
        {"\"page\":3", "\"page\":2.5", "'page' must be 1 or more"},
        {"\"text\":\"IN\"", "\"text\":\"\"", "a citation needs text or a figure"},
        {"\"near_pins\":[\"1\"]", "\"near_pins\":[\"8\"]", "unknown pin 8"},
        {"\"near_pins\":[\"1\"]", "\"near_pins\":[1]", "'near_pins' must hold text"},
        {"\"max_distance_mm\":2.5", "\"max_distance_mm\":0", "'max_distance_mm' is not a number in its range"},
        {"\"position_mm\":[-3,0]", "\"position_mm\":null", "'angle_deg' needs 'position_mm'"},
        {"{\"node\":\"IN\",\"pad\":\"1\"},", "", "'terminals' has the wrong number of entries"},
        {"\"node\":\"OUT\"", "\"node\":\"VOUT\"", "unknown node 'VOUT'"},
        {"\"where\":\"positions\"", "\"where\":\"around\"", "'positions_mm' is necessary only"},
        {"[[0,0],[1,0],[1,1]]", "[[0,0],[1,0]]", "'polygon_mm' must be a list of 3 to 400 points"},
        {"[\"tracks\",\"vias\"]", "[\"zones\"]", "'blocks' has an unknown value 'zones'"},
        {"\"position_mm\":[-1,-1],", "", ""},
    };
    for (const auto& [from, to, message] : rows) {
        INFO(from << " -> " << to);
        if (message.empty()) {
            std::vector<LayoutTemplate> out;
            CHECK(parse_layout_templates_json(with(from, to), out));  // two pins with a position are sufficient
        } else {
            CHECK_THAT(parse_error(with(from, to)), ContainsSubstring(message));
        }
    }
    std::string one = with("\"position_mm\":[-1,-1],", "");
    one.replace(one.find("\"position_mm\":[1,0],"), 20, "");
    CHECK_THAT(parse_error(one), ContainsSubstring("'position_mm' needs the positions of two pins"));
    CHECK_FALSE(parse_error("{").empty());
    CHECK_THAT(parse_error("[]"), ContainsSubstring("must be an object"));

    const auto from = kFile.find("[{") + 1;
    const std::string row = kFile.substr(from, kFile.size() - from - 2);
    CHECK_THAT(parse_error(kFile.substr(0, from) + row + "," + row + "]}"), ContainsSubstring("ZX7 occurs two times"));
}

TEST_CASE("item388: the part number must agree up to the end of a number", "[datasheet_layout]") {
    CHECK(layout_part_number_matches("ZX100DSGR", "ZX100DSGR"));
    CHECK(layout_part_number_matches("ZX100DSGR", "zx100 dsg"));
    CHECK(layout_part_number_matches("ZX100DSGR", "ZX100"));
    CHECK_FALSE(layout_part_number_matches("ZX1000DSGR", "ZX100"));
    CHECK_FALSE(layout_part_number_matches("ZX100DSGR", "ZX100DSGRX"));
    CHECK_FALSE(layout_part_number_matches("ZX10DSGR", "ZX10"));  // too short to name one part
    CHECK_FALSE(layout_part_number_matches("REGULATOR5", "REGULATOR"));
    CHECK_FALSE(layout_part_number_matches("ZX100DSGR", ""));
    CHECK(layout_part_number_matches("ZX10", "ZX10"));
}

TEST_CASE("item388: the frame fit finds the one turn that agrees with the pads", "[datasheet_layout]") {
    const std::vector<Vec2> pins = {{-1300, 950}, {-1300, 0}, {-1300, -950}, {1300, -950}, {1300, 950}};
    const auto pairs = [&](double scale, int turn) {
        std::vector<std::pair<Vec2, Vec2>> out;
        for (Vec2 p : pins) {
            const Vec2 from = p * scale;
            for (int k = 0; k < turn / 90; ++k) p = {-p.y, p.x};
            out.emplace_back(from + Vec2{40, 70}, p);
        }
        return out;
    };
    for (const int turn : {0, 90, 180, 270}) {
        const auto exact = fit_layout_frame(pairs(1.0, turn), true);
        REQUIRE(exact);
        CHECK(exact->turn_deg == turn);
        CHECK(exact->error_um < 1e-6);
        const auto figure = fit_layout_frame(pairs(0.05, turn), false);
        REQUIRE(figure);
        CHECK(figure->turn_deg == turn);
        CHECK(figure->scale == Approx(20.0));
        const auto [from, to] = pairs(0.05, turn)[1];
        CHECK(norm(figure->apply(from) - to) < 1e-6);
    }
    CHECK_FALSE(fit_layout_frame(pairs(0.05, 0), true));  // the wrong size
    CHECK_FALSE(fit_layout_frame(pairs(0.5, 0), true));   // one turn is the best, but the pads are not there
    // Four pins on a square agree with each turn only if their numbers do.
    CHECK_FALSE(fit_layout_frame({{{0, 0}, {0, 0}}}, true));
    CHECK_FALSE(fit_layout_frame({{{0, 0}, {0, 0}}, {{1000, 0}, {1000, 0}}}, false));
    CHECK_FALSE(fit_layout_frame({{{0, 0}, {5, 5}}, {{0, 0}, {5, 5}}}, true));  // no spread
    // On a fine pitch, both 0 and 90 degrees can fit within the tolerance.
    CHECK_FALSE(fit_layout_frame({{{-200, 0}, {-140, -140}}, {{200, 0}, {140, 140}}}, true));
    // A mirrored footprint is not a turn.
    std::vector<std::pair<Vec2, Vec2>> mirrored;
    for (const Vec2 p : pins) mirrored.emplace_back(p, Vec2{-p.x, p.y});
    CHECK_FALSE(fit_layout_frame(mirrored, true));
}

TEST_CASE("item388: the nets select the parts, not the references", "[datasheet_layout]") {
    const Circuit c = buck_board();
    const LayoutPlan plan = build_layout_plan(c.board, c.facts, {buck(true)});
    REQUIRE(plan.matches.size() == 1);
    const LayoutIcMatch& m = plan.matches[0];
    CHECK(m.state == LayoutMatchState::Matched);
    CHECK(ref_of(m, "input_capacitor") == "C3");
    CHECK(ref_of(m, "output_capacitor") == "C1");
    CHECK(ref_of(m, "boot_capacitor") == "C2");
    CHECK(ref_of(m, "inductor") == "L1");
    CHECK(ref_of(m, "feedback_top") == "R2");
    CHECK(ref_of(m, "feedback_bottom") == "R1");
    CHECK(m.nets.at("VOUT") == "+3V3");  // only the inductor gives this net
    CHECK(plan.targets.size() == 6);
    CHECK(std::all_of(plan.targets.begin(), plan.targets.end(), [](const LayoutTarget& t) { return t.exact && t.angle_deg; }));
}

TEST_CASE("item388: the match does not depend on the order of the parts", "[datasheet_layout]") {
    Circuit c = buck_board();
    LayoutTemplate t = buck(true);
    const auto match = [&] { return build_layout_plan(c.board, c.facts, {t}).matches.at(0); };
    SECTION("the inductor gives the output before the output capacitor is selected") {
        std::swap(t.parts[1], t.parts[2]);
        add(c, two_pads("C0", "+12V", "GND"));
        CHECK(ref_of(match(), "output_capacitor") == "C1");
        CHECK(ref_of(match(), "inductor") == "L1");
    }
    SECTION("conflicting feedback resistors leave the output unresolved") {
        std::erase_if(c.board.parts, [](const PlacerPart& p) { return p.ref == "L1"; });
        add(c, two_pads("R3", "UNRELATED", "FB"));
        CHECK_FALSE(match().nets.contains("VOUT"));
        CHECK(ref_of(match(), "feedback_top").empty());
        CHECK(ref_of(match(), "output_capacitor").empty());
    }
    SECTION("C3 comes before C10") {
        add(c, two_pads("C10", "VIN", "GND"));
        CHECK(ref_of(match(), "input_capacitor") == "C3");
        CHECK(match().parts[0].alternatives == 1);
    }
    SECTION("a part with three nets is not a capacitor of the example") {
        PlacerPart array = two_pads("C0", "VIN", "GND");
        array.pins.push_back(pad("3", "+12V", 0, 0.5));
        add(c, array);
        CHECK(ref_of(match(), "input_capacitor") == "C3");
    }
    SECTION("one part has one function") {
        t.parts.push_back(tpart("second_input_capacitor", "capacitor", "VIN", "GND"));
        CHECK(ref_of(match(), "input_capacitor") == "C3");
        CHECK(ref_of(match(), "second_input_capacitor").empty());
        add(c, two_pads("C4", "GND", "VIN"));
        CHECK(ref_of(match(), "second_input_capacitor") == "C4");
    }
    SECTION("a capacitor between two grounds is not the output capacitor") {
        std::erase_if(c.board.parts, [](const PlacerPart& p) { return p.ref == "L1" || p.ref == "R2"; });
        add(c, two_pads("C0", "GND", "AGND"));
        CHECK(ref_of(match(), "output_capacitor").empty());
        CHECK_FALSE(match().nets.contains("VOUT"));
    }
}

TEST_CASE("item388: a wrong or unclear IC gets no layout", "[datasheet_layout]") {
    const auto match = [](const Circuit& c, std::vector<LayoutTemplate> t) { return build_layout_plan(c.board, c.facts, t); };
    Circuit c = buck_board();

    SECTION("no template for the part number") {
        c.facts[0].mpn = "OTHER123";
        const auto plan = match(c, {buck(true)});
        CHECK(plan.enabled);
        CHECK(plan.matches.empty());
        CHECK(plan.targets.empty());
    }
    SECTION("the value is the part number if there is no other") {
        c.facts[0].mpn.clear();
        c.facts[0].value = "ZX100";
        CHECK(match(c, {buck(true)}).matches.size() == 1);
    }
    SECTION("an IC that is not fitted") {
        c.facts[0].fitted = false;
        CHECK(match(c, {buck(true)}).matches.empty());
    }
    SECTION("a missing pad") {
        part(c.board, "U1").pins.erase(part(c.board, "U1").pins.begin() + 3);
        const auto plan = match(c, {buck(true)});
        REQUIRE(plan.matches.size() == 1);
        CHECK(plan.matches[0].state == LayoutMatchState::PinMismatch);
        CHECK_THAT(plan.matches[0].reason, ContainsSubstring("no pad 4 (FB)"));
        CHECK(plan.targets.empty());
    }
    SECTION("more pads than one thermal pad") {
        PlacerPart& u = part(c.board, "U1");
        u.pins.push_back(pad("7", "GND", 0, 0));
        CHECK(match(c, {buck(true)}).matches[0].state == LayoutMatchState::Matched);
        u.pins.push_back(pad("8", "GND", 0, 1));
        CHECK(match(c, {buck(true)}).matches[0].state == LayoutMatchState::PinMismatch);
    }
    SECTION("the supply pin is on ground") {
        part(c.board, "U1").pins[2].net_name = "GND";
        CHECK_THAT(match(c, {buck(true)}).matches[0].reason, ContainsSubstring("pad 3 (VIN) is on the ground net GND"));
    }
    SECTION("the names of the schematic symbol") {
        c.facts[0].pin_functions = {{"1", "GND"}, {"2", "SW"}, {"3", "VIN_1"}, {"4", "OUT"}, {"5", "~{EN}"}, {"6", "BST"}};
        CHECK(match(c, {buck(true)}).matches[0].state == LayoutMatchState::Matched);  // one difference
        c.facts[0].pin_functions = {{"1", "VIN"}, {"2", "GND"}, {"3", "OUT"}, {"4", "FB"}, {"5", "MODE"}, {"6", "BST"}};
        const auto plan = match(c, {buck(true)});
        CHECK(plan.matches[0].state == LayoutMatchState::PinMismatch);
        CHECK_THAT(plan.matches[0].reason, ContainsSubstring("pad 1 is VIN, but the datasheet has GND"));
    }
    SECTION("two packages with the same pins") {
        LayoutTemplate other = buck(true);
        other.mpn = "ZX100DSGT";
        const auto plan = match(c, {buck(true), other});
        REQUIRE(plan.matches.size() == 1);
        CHECK(plan.matches[0].state == LayoutMatchState::Ambiguous);
        CHECK_THAT(plan.matches[0].reason, ContainsSubstring("ZX100DSGR/DSG") && ContainsSubstring("ZX100DSGT/DSG"));
        CHECK_FALSE(plan.matches[0].source);
        CHECK(plan.targets.empty());
        LayoutTemplate base = buck(true);
        base.mpn = "ZX100DSG";  // the number on the board, but it is also the start of the other number
        CHECK(match(c, {buck(true), base}).matches[0].source->mpn == "ZX100DSG");
        c.facts[0].mpn = "ZX100DSGT";  // the complete number selects one
        CHECK(match(c, {buck(true), other}).matches[0].source->mpn == "ZX100DSGT");
    }
    SECTION("two parts with the same reference") {
        c.board.parts.push_back(buck_ic());
        CHECK(match(c, {buck(true)}).matches.empty());
    }
}

TEST_CASE("item388: ground alone cannot identify the output rail", "[datasheet_layout][entry194]") {
    for (const bool reverse : {false, true}) {
        for (const bool inductor : {false, true}) {
            for (const bool feedback : {false, true}) {
                CAPTURE(reverse, inductor, feedback);
                Circuit c = buck_board();
                std::erase_if(c.board.parts, [&](const PlacerPart& p) {
                    return (!inductor && p.ref == "L1") || (!feedback && p.ref == "R2");
                });
                const std::string other = reverse ? "C9" : "C0";
                add(c, two_pads(other, "UNRELATED", "GND"));
                LayoutTemplate t = buck(true);
                LayoutCopperRule path;
                path.type = "path";
                path.node = "VOUT";
                path.style = "short";
                t.copper.push_back(path);
                const auto plan = build_layout_plan(c.board, c.facts, {t});
                const auto& m = plan.matches.at(0);
                const bool resolved = inductor || feedback;
                CHECK(ref_of(m, "feedback_top") == (feedback ? "R2" : ""));
                CHECK(ref_of(m, "output_capacitor") == (resolved ? "C1" : ""));
                for (const auto& target : plan.targets) CHECK(target.part_ref != other);
                REQUIRE(m.source->copper.size() == 1);
                for (const auto& rule : m.source->copper) {
                    CHECK(m.nets.contains(rule.node) == resolved);
                    if (m.nets.contains(rule.node)) CHECK(m.nets.at(rule.node) == "+3V3");
                }
            }
        }
    }
}

TEST_CASE("item388: thermal via counts are whole numbers in range", "[datasheet_layout][entry194]") {
    for (const int n : {1, 400}) {
        std::vector<LayoutTemplate> templates;
        REQUIRE(parse_layout_templates_json(with(R"("count":2)", R"("count":)" + std::to_string(n)), templates));
        const auto& rules = templates.at(0).copper;
        const auto via = std::find_if(rules.begin(), rules.end(), [](const auto& r) { return r.type == "thermal_vias"; });
        REQUIRE(via != rules.end());
        CHECK(via->count == n);
    }
    for (const std::string n : {"0", "-1", "401", "1.5", "true", R"("2")"}) {
        CAPTURE(n);
        CHECK_THAT(parse_error(with(R"("count":2)", R"("count":)" + n)), ContainsSubstring("count"));
    }
}

TEST_CASE("item388: a partial circuit keeps the parts that it has", "[datasheet_layout]") {
    Circuit c = buck_board();
    SECTION("no inductor") {
        std::erase_if(c.board.parts, [](const PlacerPart& p) { return p.ref == "L1"; });
        const auto plan = build_layout_plan(c.board, c.facts, {buck(true)});
        const LayoutIcMatch& m = plan.matches.at(0);
        CHECK(m.state == LayoutMatchState::Partial);
        CHECK(ref_of(m, "input_capacitor") == "C3");
        CHECK(ref_of(m, "inductor").empty());
        CHECK_THAT(m.parts[1].reason, ContainsSubstring("no fitted inductor joins SW (SW) and VOUT"));
        CHECK_THAT(m.reason, ContainsSubstring("of 6 parts"));
    }
    SECTION("a part that is not fitted") {
        c.facts[3].fitted = false;  // C3
        const auto plan = build_layout_plan(c.board, c.facts, {buck(true)});
        CHECK(ref_of(plan.matches.at(0), "input_capacitor").empty());
        CHECK(plan.targets.size() == 5);
    }
    SECTION("a net with one name has two pads on different nets") {
        LayoutTemplate t = buck(true);
        t.pins[4].name = "VIN";
        t.pins[4].function = "supply_in";
        part(c.board, "U1").pins[4].net_name = "VCC";
        add(c, two_pads("C0", "+12V", "GND"));  // not on a net of these pads
        const auto plan = build_layout_plan(c.board, c.facts, {t});
        // Only a net of these pads can be VIN. C1 joins +3V3 to ground, so it is not the capacitor.
        CHECK(plan.matches[0].nets.at("VIN") == "VIN");
        CHECK(ref_of(plan.matches[0], "input_capacitor") == "C3");
        CHECK_THAT(plan.matches[0].notes.at(0), ContainsSubstring("the pads of VIN are on more than one net"));
    }
    SECTION("no net of the part is known") {
        LayoutTemplate t = buck(true);
        t.parts.push_back(tpart("extra", "diode", "A", "B"));
        const auto plan = build_layout_plan(c.board, c.facts, {t});
        CHECK_THAT(plan.matches[0].parts[6].reason, ContainsSubstring("no net of the board is known"));
    }
}

TEST_CASE("item388: two of the same IC use different parts", "[datasheet_layout]") {
    Circuit c = buck_board();
    PlacerPart second = buck_ic("U10", "B");
    second.sheet_name = "b";
    add(c, second, "ZX100DSGR");
    PlacerPart shared = two_pads("C10", "VINB", "GND"), near = two_pads("C11", "VINB", "GND");
    near.sheet_name = "b";
    add(c, shared);
    add(c, near);
    const auto plan = build_layout_plan(c.board, c.facts, {buck(true)});
    REQUIRE(plan.matches.size() == 2);
    CHECK(plan.matches[0].ic_ref == "U1");
    CHECK(ref_of(plan.matches[0], "input_capacitor") == "C3");
    CHECK(ref_of(plan.matches[1], "input_capacitor") == "C11");  // the same sheet
    CHECK(plan.matches[1].parts[0].alternatives == 1);

    // Without a sheet, the nearest fixed part is the one of this IC.
    part(c.board, "C11").sheet_name = part(c.board, "U10").sheet_name = "";
    CHECK(ref_of(build_layout_plan(c.board, c.facts, {buck(true)}).matches[1], "input_capacitor") == "C10");
    part(c.board, "C10").locked = part(c.board, "C11").locked = true;
    part(c.board, "C11").pos_um = {26000.0, 23000.0};
    CHECK(ref_of(build_layout_plan(c.board, c.facts, {buck(true)}).matches[1], "input_capacitor") == "C11");
}

TEST_CASE("item388: the parts take the positions of the source for each pose of the IC", "[datasheet_layout]") {
    const LayoutTemplate t = buck(true);
    for (const PlacerSide side : {PlacerSide::Front, PlacerSide::Back}) {
        for (const double angle : {0.0, 90.0, 180.0, 270.0}) {
            INFO("side " << static_cast<int>(side) << " angle " << angle);
            Circuit c = buck_board();
            part(c.board, "U1").angle_deg = angle;
            part(c.board, "U1").side = side;
            PlacerOptions options;
            options.allow_side_flip = true;
            const PlacerResult r = place(c, {t}, options);
            CHECK(r.ok);
            REQUIRE(r.report.layout);
            CHECK_FALSE(r.report.layout->released);
            PlacerBoard b = r.board;
            const PlacerPart& u = part(b, "U1");
            for (const auto& row : t.parts) {
                const PlacerPart& p = part(b, ref_of(r.report.layout->matches[0], row.id));
                CHECK(p.side == side);
                const Vec2 a = placer_part_pin_world(p, p.pins[0]), z = placer_part_pin_world(p, p.pins[1]);
                CHECK(norm((a + z) * 0.5 - on_board(u, *row.position_mm)) < 0.01);
                // The first terminal is at the correct end.
                const std::string& net = r.report.layout->matches[0].nets.at(row.terminals[0].node);
                const double rad = *row.angle_deg * std::numbers::pi / 180.0, half = 1e-3 * 0.5 * norm(z - a);
                const Vec2 first = *row.position_mm - Vec2{std::cos(rad), std::sin(rad)} * half;
                CHECK(norm((p.pins[0].net_name == net ? a : z) - on_board(u, first)) < 0.01);
                CHECK(result(*r.report.layout, p.ref).met);
                CHECK(result(*r.report.layout, p.ref).deviation_um < 0.01);
            }
        }
    }
}

TEST_CASE("item388: a footprint can have a different zero angle than the example", "[datasheet_layout]") {
    const Circuit c = buck_board();
    LayoutTemplate turned = buck(true);
    for (auto& p : turned.pins) p.position_mm = Vec2{-p.position_mm->y, p.position_mm->x};
    for (auto& p : turned.parts) {
        p.position_mm = Vec2{-p.position_mm->y, p.position_mm->x};
        *p.angle_deg += 90.0;
    }
    PlacerResult a = place(c, {buck(true)}), b = place(c, {turned});
    CHECK(b.report.layout->matches[0].frame->turn_deg == 270);
    for (const auto& p : a.board.parts) {
        INFO(p.ref);
        CHECK(norm(part(b.board, p.ref).pos_um - p.pos_um) < 0.01);
        CHECK(std::cos((part(b.board, p.ref).angle_deg - p.angle_deg) * std::numbers::pi / 180.0) == Approx(1.0));
    }

    // If the pads are not where the source has them, the positions are not used.
    LayoutTemplate wrong = buck(true);
    for (auto& p : wrong.pins) p.position_mm = *p.position_mm * 2.0;
    const auto r = place(c, {wrong});
    CHECK_FALSE(result(*r.report.layout, "C3").target.exact);
    CHECK_THAT(r.report.layout->matches[0].notes.at(0), ContainsSubstring("do not agree with the pin positions"));
}

TEST_CASE("item388: an exact legal position needs no second search", "[datasheet_layout]") {
    Circuit c;
    outline(c);
    add(c, buck_ic(), "ZX100DSG");
    add(c, two_pads("C3", "VIN", "GND"));
    FloorplanSpec plan;
    plan.layout = build_layout_plan(c.board, c.facts, {buck(true)});
    REQUIRE(plan.layout.targets.size() == 1);
    auto board = c.board;
    PlacementPairCounts counts;
    REQUIRE(legalize_placement(board, plan, {}, c.board, nullptr, nullptr, nullptr, &counts));
    CHECK(norm(part(board, "C3").pos_um - Vec2{21000, 18500}) < 0.01);
    // There is only one possible pair to check at the specified pose.
    CHECK(counts.legalizer <= 1);
}

TEST_CASE("item388: without an angle in the source the pads select it", "[datasheet_layout]") {
    LayoutTemplate t = buck(true);
    for (auto& p : t.parts) p.angle_deg.reset();
    PlacerResult r = place(buck_board(), {t});
    const auto& row = result(*r.report.layout, "C3");
    CHECK(row.met);
    CHECK_FALSE(row.turn_error_deg);
    // VIN is below GND on the IC, so the VIN pad of the capacitor is below its GND pad.
    const PlacerPart& p = part(r.board, "C3");
    CHECK(placer_part_pin_world(p, p.pins[0]).y < placer_part_pin_world(p, p.pins[1]).y);
}

TEST_CASE("item388: thermal placement does not move the parts of a layout", "[datasheet_layout]") {
    Circuit c = buck_board();
    part(c.board, "U1").locked = false;
    part(c.board, "U1").pos_um = {-10000.0, 5000.0};
    add(c, two_pads("R20", "+3V3", "LED"));
    add(c, two_pads("R21", "+3V3", "LED2"));
    FloorplanSpec plan;
    plan.layout = build_layout_plan(c.board, c.facts, {buck(true)});
    std::vector<ThermalPartSpec> specs(2);
    specs[0].ref = "U1";
    specs[1].ref = "R20";
    specs[0].power_w = specs[1].power_w = 0.5;
    const auto r = place_board_with_thermals(c.board, specs, plan);
    REQUIRE(r.report.placer_report.layout);
    CHECK_FALSE(r.report.used_zero_power_fast_path);
    CHECK(r.report.placer_report.layout->parts.size() == 6);
    for (const auto& row : r.report.placer_report.layout->parts) {
        INFO(row.target.part_ref);
        CHECK(row.met);
        CHECK(row.deviation_um < 0.01);
    }
}

TEST_CASE("item388: the parts turn with an IC that has no quarter turn", "[datasheet_layout]") {
    Circuit c = buck_board();
    part(c.board, "U1").angle_deg = 45.0;
    PlacerResult r = place(c, {buck(true)});
    CHECK(r.ok);
    CHECK(result(*r.report.layout, "L1").met);
    CHECK(std::fmod(part(r.board, "L1").angle_deg, 90.0) == Approx(45.0));
    // The placer uses upright boxes, so a turned part near the IC needs more space than in the example.
    const auto& near = result(*r.report.layout, "C3");
    CHECK_FALSE(near.met);
    CHECK_THAT(near.constraints.at(0), ContainsSubstring("U1"));
}

TEST_CASE("item388: a part on the opposite side of the IC", "[datasheet_layout]") {
    LayoutTemplate t = buck(true);
    t.parts[0].opposite_side = true;
    t.parts[0].position_mm = Vec2{0.0, 0.0};
    PlacerOptions options;
    options.allow_side_flip = true;
    Circuit c = buck_board();
    PlacerResult r = place(c, {t}, options);
    CHECK(r.ok);
    CHECK(part(r.board, "C3").side == PlacerSide::Back);
    CHECK(result(*r.report.layout, "C3").met);
    CHECK(norm(part(r.board, "C3").pos_um - part(r.board, "U1").pos_um) < 0.01);

    options.allow_side_flip = false;
    r = place(c, {t}, options);
    CHECK(r.ok);
    const auto& row = result(*r.report.layout, "C3");
    CHECK_FALSE(row.side_met);
    CHECK_FALSE(row.met);
    CHECK_THAT(row.constraints.at(0), ContainsSubstring("C3 cannot change its side"));
}

TEST_CASE("item388: a fixed part, the board edge and a keepout prevent a position", "[datasheet_layout]") {
    Circuit c = buck_board();
    const LayoutTemplate t = buck(true);
    SECTION("fixed part of the circuit") {
        PlacerPart& cin = part(c.board, "C3");
        cin.pos_um = {5000.0, 5000.0};
        cin.locked = true;
        const auto r = place(c, {t});
        CHECK(r.ok);
        CHECK(norm(part(const_cast<PlacerBoard&>(r.board), "C3").pos_um - Vec2{5000.0, 5000.0}) == 0.0);
        const auto& row = result(*r.report.layout, "C3");
        CHECK(row.fixed);
        CHECK_FALSE(row.met);
        CHECK(row.deviation_um > 10000.0);
        CHECK(row.constraints == std::vector<std::string>{"C3 is fixed"});
    }
    SECTION("a different fixed part") {
        PlacerPart block = two_pads("J1", "X", "Y");
        block.pos_um = {21000.0, 18500.0};
        block.locked = true;
        add(c, block);
        const auto r = place(c, {t});
        CHECK(r.ok);
        const auto& row = result(*r.report.layout, "C3");
        CHECK_FALSE(row.met);
        CHECK(row.deviation_um < 4000.0);  // near the position of the source
        REQUIRE_FALSE(row.constraints.empty());
        CHECK_THAT(row.constraints[0], ContainsSubstring("J1"));
        CHECK(result(*r.report.layout, "L1").met);
    }
    SECTION("the board edge") {
        part(c.board, "U1").pos_um = {9000.0, 20000.0};
        const auto r = place(c, {t});
        CHECK(r.ok);
        const auto& row = result(*r.report.layout, "L1");
        CHECK_FALSE(row.met);
        REQUIRE_FALSE(row.constraints.empty());
        CHECK_THAT(row.constraints[0], ContainsSubstring("outline"));
    }
    SECTION("a keepout") {
        c.board.keepouts.push_back(PlacerKeepout::from_box("antenna", {28000.0, 18000.0, 30000.0, 20000.0}));
        const auto r = place(c, {t});
        CHECK(r.ok);
        const auto& row = result(*r.report.layout, "R2");
        CHECK_FALSE(row.met);
        CHECK_THAT(row.constraints.at(0), ContainsSubstring("antenna"));
    }
    SECTION("only the findings of the part itself") {
        c.board.keepouts.push_back(PlacerKeepout::from_box("antenna", {28000.0, 18000.0, 30000.0, 20000.0}));
        for (const char* ref : {"J8", "J9"}) {
            PlacerPart fixed = two_pads(ref, "X", "Y");
            fixed.pos_um = {6000.0, 34000.0};
            fixed.locked = true;
            add(c, fixed);
        }
        const auto r = place(c, {t});
        const auto& row = result(*r.report.layout, "R2");
        REQUIRE_FALSE(row.constraints.empty());
        for (const auto& why : row.constraints) CHECK_THAT(why, !ContainsSubstring("J8"));
    }
    SECTION("a part that cannot turn") {
        part(c.board, "C3").allowed_rotations_deg = {0};
        const auto r = place(c, {t});
        const auto& row = result(*r.report.layout, "C3");
        CHECK_FALSE(row.met);
        CHECK(*row.turn_error_deg == Approx(90.0));
        CHECK_THAT(row.constraints.at(0), ContainsSubstring("cannot have the angle"));
    }
}

TEST_CASE("item388: an IC that can move goes to a pose with space for its parts", "[datasheet_layout]") {
    Circuit c = buck_board();
    outline(c, 26000.0, 22000.0);
    PlacerPart& u = part(c.board, "U1");
    u.locked = false;
    u.pos_um = {-10000.0, 5000.0};
    const auto r = place(c, {buck(true)});
    CHECK(r.ok);
    for (const auto& row : r.report.layout->parts) {
        INFO(row.target.part_ref);
        CHECK(row.met);
    }
}

TEST_CASE("item388: an IC moves away from a fixed part that takes the space of its parts", "[datasheet_layout]") {
    Circuit c = buck_board();
    outline(c, 43000.0, 19000.0);
    PlacerPart& u = part(c.board, "U1");
    u.locked = false;
    u.pos_um = {21500.0, 9500.0};
    const LayoutTemplate t = buck(true);
    // The nearest legal position of the IC has space for only five of its six parts.
    for (const Vec2 at : {Vec2{11000.0, 13000.0}, Vec2{14000.0, 11000.0}}) {
        PlacerPart block = two_pads(at.x < 12000.0 ? "J1" : "J2", "X", "Y");
        block.pos_um = at;
        block.locked = true;
        add(c, block);
    }
    const auto r = place(c, {t});
    CHECK(r.ok);
    PlacerOptions fast;
    fast.fast_legalize = true;
    CHECK(place(c, {t}, fast).report.to_json() == r.report.to_json());
    CHECK_FALSE(r.report.layout->released);
    for (const auto& row : r.report.layout->parts) {
        INFO(row.target.part_ref << " " << (row.constraints.empty() ? "" : row.constraints[0]));
        CHECK(row.met);
    }
}

TEST_CASE("item388: the source can name the pin for a part", "[datasheet_layout]") {
    // Pins 3 and 5 are both on VIN.
    std::vector<double> x;
    for (const std::string pin : {"3", "5"}) {
        LayoutTemplate t = buck(false);
        t.parts.resize(1);
        t.parts[0].near_pins = {pin};
        const auto r = place(buck_board(), {t});
        const auto& pull = result(*r.report.layout, "C3").target.pulls.at(0);
        CHECK(pull.anchor_pads == std::vector<int>{pin == "3" ? 2 : 4});
        x.push_back(part(const_cast<PlacerBoard&>(r.board), "C3").pos_um.x);
    }
    CHECK(x[0] < x[1]);  // pin 5 is at the right
}

TEST_CASE("item388: without dimensions the parts go to the pins", "[datasheet_layout]") {
    Circuit c = buck_board();
    LayoutTemplate t = buck(false);
    const auto r = place(c, {t});
    CHECK(r.ok);
    const auto& in = result(*r.report.layout, "C3");
    CHECK_FALSE(in.target.exact);
    CHECK_FALSE(in.measurable);
    REQUIRE(in.pulls.size() == 2);
    CHECK(in.pulls[0].net == "VIN");
    CHECK(in.pulls[0].distance_um + in.pulls[1].distance_um < 4500.0);
    CHECK_THAT(r.report.layout->to_json(), ContainsSubstring("\"basis\":\"relative\"") &&
                                               ContainsSubstring("\"deviation_mm\":null") && ContainsSubstring("\"met\":null"));
    // The output capacitor has no pad on the IC for VOUT. It goes to the inductor.
    CHECK(result(*r.report.layout, "C1").pulls[0].anchor_ref == "L1");

    SECTION("a figure gives the side of the IC") {
        // Pins 3 and 5 are on VIN, one on each side. The figure selects one side.
        for (const double side : {-1.0, 1.0}) {
            LayoutTemplate f = buck(false);
            const Vec2 at[] = {{-10, 8}, {-10, 0}, {-10, -8}, {10, -8}, {10, 0}, {10, 8}};
            for (std::size_t i = 0; i < 6; ++i) f.pins[i].figure_xy = at[i];
            f.parts = {tpart("en", "resistor", "VIN", "PULL")};
            f.parts[0].figure_xy = Vec2{side * 30.0, 0.0};
            Circuit d;
            outline(d);
            add(d, buck_ic(), "ZX100DSG");
            add(d, two_pads("R9", "VIN", "PULL"));
            auto got = place(d, {f});
            CHECK((part(got.board, "R9").pos_um.x - 25000.0) * side > 0.0);
            CHECK(*result(*got.report.layout, "R9").direction_error_deg < 60.0);
        }
    }
    SECTION("the limit of the source") {
        t.parts[0].max_distance_mm = 3.0;
        CHECK(result(*place(c, {t}).report.layout, "C3").met);
        t.parts[0].max_distance_mm = 0.3;
        const auto tight = place(c, {t});
        const auto& row = result(*tight.report.layout, "C3");
        CHECK(row.measurable);
        CHECK_FALSE(row.met);
        CHECK(row.constraints == std::vector<std::string>{"no legal position is inside the limit"});
    }
}

TEST_CASE("item388: other circuits", "[datasheet_layout]") {
    Circuit c;
    outline(c);
    PlacerPart u;
    u.ref = "U1";
    u.local_courtyard_um = {-1900.0, -1700.0, 1900.0, 1700.0};
    u.pos_um = {25000.0, 20000.0};
    u.locked = true;
    LayoutTemplate t;
    t.package = "SOT";
    SECTION("linear regulator with a thermal pad") {
        t.mpn = "LX330PDR";
        t.pins = {tpin("1", "IN", "supply_in"), tpin("2", "GND", "ground"), tpin("3", "OUT", "output"),
                  tpin("EP", "GND", "ground")};
        t.parts = {tpart("cin", "capacitor", "IN", "GND"), tpart("cout", "capacitor", "OUT", "GND")};
        u.pins = {pad("1", "+5V", -1.3, 0.95), pad("2", "GND", -1.3, -0.95), pad("3", "+3V3", 1.3, 0), pad("9", "GND", 0, 0)};
        add(c, u, "LX330");
        add(c, two_pads("C1", "+3V3", "GND"));
        add(c, two_pads("C2", "GND", "+5V"));
        const auto r = place(c, {t});
        CHECK(r.ok);
        CHECK(ref_of(r.report.layout->matches[0], "cin") == "C2");
        CHECK(ref_of(r.report.layout->matches[0], "cout") == "C1");
        for (const auto& row : r.report.layout->parts) CHECK(row.pulls[0].distance_um < 3000.0);
    }
    SECTION("amplifier with a crystal") {
        t.mpn = "OSC55A";
        t.pins = {tpin("1", "XI", "crystal_in"), tpin("2", "XO", "crystal_out"), tpin("3", "VSS", "ground")};
        t.parts = {tpart("crystal", "crystal", "XI", "XO"), tpart("load_in", "capacitor", "XI", "VSS"),
                   tpart("load_out", "capacitor", "XO", "VSS")};
        u.pins = {pad("1", "OSC_A", -1.3, 0.95), pad("2", "OSC_B", -1.3, -0.95), pad("3", "GND", 1.3, 0)};
        add(c, u, "OSC55A");
        PlacerPart y = two_pads("Y1", "OSC_B", "OSC_A", 1.5);
        y.pins.push_back(pad("3", "GND", 0, 0.5));  // the case
        add(c, y);
        add(c, two_pads("C8", "OSC_B", "GND"));
        add(c, two_pads("C9", "OSC_A", "GND"));
        const auto r = place(c, {t});
        CHECK(r.ok);
        const auto& m = r.report.layout->matches[0];
        CHECK(m.state == LayoutMatchState::Matched);
        CHECK(ref_of(m, "crystal") == "Y1");
        CHECK(ref_of(m, "load_in") == "C9");
        CHECK(ref_of(m, "load_out") == "C8");
        CHECK(result(*r.report.layout, "Y1").pulls.size() == 2);
    }
}

TEST_CASE("item388: a layout that costs a part its position is released", "[datasheet_layout]") {
    Circuit c;
    outline(c, 11000.0, 5000.0);
    PlacerPart u = buck_ic();
    u.pos_um = {2500.0, 2500.0};
    add(c, u, "ZX100DSG");
    add(c, two_pads("C3", "VIN", "GND"));
    PlacerPart big = two_pads("L9", "A", "B", 1.6);
    big.local_courtyard_um = {-2000.0, -2100.0, 2000.0, 2100.0};
    add(c, big);
    LayoutTemplate t = buck(true);
    t.parts.resize(1);
    t.parts[0].position_mm = Vec2{5.0, 0.0};
    const auto r = place(c, {t});
    REQUIRE(r.report.layout);
    if (r.report.unplaced_parts.empty()) {
        CHECK(r.report.layout->released);
        CHECK_FALSE(result(*r.report.layout, "C3").met);
        CHECK_THAT(layout_placement_messages(*r.report.layout), ContainsSubstring("released"));
    } else {
        CHECK_FALSE(r.report.layout->released);
    }
    CHECK(r.report.unplaced_parts.empty());
}

TEST_CASE("item388: without a template the placement does not change", "[datasheet_layout]") {
    Circuit c = buck_board();
    part(c.board, "U1").locked = false;
    part(c.board, "U1").pos_um = {-10000.0, 5000.0};
    const auto plain = place_board(c.board);
    const auto none = place(c, {});
    CHECK_FALSE(plain.report.layout);
    REQUIRE(none.report.layout);
    CHECK(none.report.layout->matches.empty());
    CHECK_THAT(layout_placement_messages(*none.report.layout), ContainsSubstring("no IC of the board has a template"));
    for (std::size_t i = 0; i < plain.board.parts.size(); ++i) {
        CHECK(plain.board.parts[i].pos_um.x == none.board.parts[i].pos_um.x);
        CHECK(plain.board.parts[i].pos_um.y == none.board.parts[i].pos_um.y);
        CHECK(plain.board.parts[i].angle_deg == none.board.parts[i].angle_deg);
    }
    CHECK_THAT(plain.report.to_json(), !ContainsSubstring("datasheet_layout"));
}

TEST_CASE("item388: the report names the source, the parts and the reasons", "[datasheet_layout]") {
    Circuit c = buck_board();
    std::erase_if(c.board.parts, [](const PlacerPart& p) { return p.ref == "C2"; });
    part(c.board, "C3").locked = true;
    part(c.board, "C3").pos_um = {5000.0, 5000.0};
    LayoutTemplate t = buck(true);
    t.title = "A \"quoted\"\ttitle";
    const auto r = place(c, {t});
    const std::string json = r.report.to_json();
    CHECK_THAT(json, ContainsSubstring("\"datasheet_layout\": {\"released\":false,\"stopped\":\"\",\"ics\":[{\"ref\":\"U1\",\"state\":\"partial\""));
    CHECK_THAT(json, ContainsSubstring("A \\\"quoted\\\"\\u0009title"));
    CHECK_THAT(json, ContainsSubstring("\"page\":7,\"section\":\"Layout guidelines\""));
    CHECK_THAT(json, ContainsSubstring("\"constraints\":[\"C3 is fixed\"]"));
    CHECK_THAT(json, ContainsSubstring("\"basis\":\"position\""));
    const std::string text = layout_placement_messages(*r.report.layout);
    CHECK_THAT(text, ContainsSubstring("datasheet layout U1: partial, ZX100DSGR, 5 of 6 parts"));
    CHECK_THAT(text, ContainsSubstring("boot_capacitor (boot_capacitor): no fitted capacitor joins BST (BST) and SW (SW)"));
    CHECK_THAT(text, ContainsSubstring("C3: ") && ContainsSubstring("mm from the position of the source. C3 is fixed"));
    CHECK_THAT(text, !ContainsSubstring("L1:"));

    c.facts[0].mpn = "ZX100DSGR";
    part(c.board, "U1").pins.pop_back();
    CHECK_THAT(layout_placement_messages(*place(c, {t}).report.layout),
               ContainsSubstring("U1: pin_mismatch. ZX100DSGR: the footprint has no pad 6 (BST)"));
}
