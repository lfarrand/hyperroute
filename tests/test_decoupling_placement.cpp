// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 328: give each decoupling capacitor a supply pin and place it there.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "kr/cli.hpp"
#include "kr/decoupling_placement.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_rules.hpp"
#include "kr/teardrops.hpp"
#include "kr/thermal_placement.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr double kOffBoard = 100.0;

struct Part {
    std::string ref;
    std::string value;
    std::vector<std::string> nets;  // the first half is the left column of pads
    double x = kOffBoard, y = 5.0;
    double pitch = 1.27;
    bool dnp = false;
    std::string sheet;
    std::string pin_types;  // one letter for each pad: i = power_in, p = passive
    std::string footprint = "Test:Part";
};

Part ic(const std::string& ref, double x, double y, std::vector<std::string> nets, double pitch = 1.27) {
    Part p;
    p.ref = ref;
    p.value = "MCU";
    p.nets = std::move(nets);
    p.x = x;
    p.y = y;
    p.pitch = pitch;
    return p;
}

Part cap(const std::string& ref, const std::string& value, const std::string& supply, double x = kOffBoard) {
    Part p;
    p.ref = ref;
    p.value = value;
    p.nets = {supply, "GND"};
    p.x = x;
    return p;
}

std::string pcb_text(const std::vector<Part>& parts, double width = 60.0, double height = 40.0) {
    std::ostringstream os;
    os << "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
          " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (31 \"F.CrtYd\" user) (25 \"Edge.Cuts\" user))\n"
       << " (gr_rect (start 0 0) (end " << width << " " << height
       << ") (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n";
    std::map<std::string, int> ids;
    for (const Part& p : parts) {
        for (const auto& net : p.nets) ids.emplace(net, static_cast<int>(ids.size()) + 1);
    }
    os << " (net 0 \"\")\n";
    for (const auto& [name, id] : ids) os << " (net " << id << " \"" << name << "\")\n";
    int serial = 0;
    for (const Part& p : parts) {
        const std::size_t rows = (p.nets.size() + 1) / 2;
        const bool two_pads = p.nets.size() == 2;
        const double dx = two_pads ? 0.5 : 2.5, half_pad = two_pads ? 0.25 : 0.15;
        const double hy = two_pads ? 0.5 : 0.5 * static_cast<double>(rows) * p.pitch + 0.5;
        // Each off-board part has a row of its own, so that the parts do not overlap there.
        const double y = p.x >= kOffBoard ? 5.0 + 5.0 * serial : p.y;
        os << " (footprint \"" << p.footprint << "\" (layer \"F.Cu\") (uuid \"00000000-0000-0000-0000-"
           << 100000000000LL + ++serial << "\") (at " << p.x << " " << y << ")\n";
        if (!p.sheet.empty()) os << "  (sheetname \"" << p.sheet << "\")\n";
        if (p.dnp) os << "  (attr smd dnp)\n";
        os << "  (property \"Reference\" \"" << p.ref << "\" (at 0 0) (layer \"F.SilkS\"))\n"
           << "  (property \"Value\" \"" << p.value << "\" (at 0 0) (layer \"F.Fab\"))\n"
           << "  (fp_rect (start " << -dx - 0.5 << " " << -hy << ") (end " << dx + 0.5 << " " << hy
           << ") (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n";
        for (std::size_t i = 0; i < p.nets.size(); ++i) {
            const bool left = i < rows;
            const double row = static_cast<double>(left ? i : i - rows);
            const double py = two_pads ? 0.0 : (row - 0.5 * static_cast<double>(rows - 1)) * p.pitch;
            os << "  (pad \"" << i + 1 << "\" smd rect (at " << (left ? -dx : dx) << " " << py << ") (size "
               << 2 * half_pad << " " << 2 * half_pad << ") (layers \"F.Cu\") (net " << ids[p.nets[i]] << " \""
               << p.nets[i] << "\")";
            if (i < p.pin_types.size()) os << " (pintype \"" << (p.pin_types[i] == 'i' ? "power_in" : "passive") << "\")";
            os << ")\n";
        }
        os << " )\n";
    }
    os << ")\n";
    return os.str();
}

struct Prepared {
    PlacerBoard board;
    DecouplingFacts facts;
};

// Do the same steps as the loop with `--place missing`.
Prepared prepare(const std::vector<Part>& parts) {
    const KiCadPcb pcb = read_kicad_pcb(pcb_text(parts));
    Prepared out;
    out.board = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
    for (auto& part : out.board.parts) part.locked = is_part_on_board(out.board, part);
    out.facts = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb)).decoupling_facts;
    return out;
}

DecouplingPlan assign(const std::vector<Part>& parts, const FloorplanSpec& user = {},
                      const std::vector<DecouplingLoopSpec>& loops = {}) {
    const Prepared p = prepare(parts);
    return assign_decoupling_capacitors(p.board, p.facts, user, loops, 1000.0);
}

// The pin of each capacitor, for example {"C1": "U1:3"}.
std::map<std::string, std::string> pins(const DecouplingPlan& plan) {
    std::map<std::string, std::string> out;
    for (const auto& rule : plan.rules) out[rule.cap_ref] = rule.ic_ref + ":" + rule.pin;
    return out;
}

const DecouplingRule& rule_of(const DecouplingPlan& plan, std::string_view ref) {
    const auto it = std::find_if(plan.rules.begin(), plan.rules.end(), [&](const auto& r) { return r.cap_ref == ref; });
    REQUIRE(it != plan.rules.end());
    return *it;
}

std::string skip_reason(const std::vector<DecouplingSkip>& skipped, const std::string& ref) {
    for (const auto& skip : skipped) {
        if (skip.cap_ref == ref) return skip.reason;
    }
    return {};
}

PlaceOnlyResult place(const std::string& text, bool decoupling, int threads = 1, bool inferred = true) {
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    options.place_decoupling = decoupling;
    options.threads = threads;
    options.enable_region_inference = inferred;
    return run_place_only(read_kicad_pcb(text), options);
}

const DecouplingPlacement& row_of(const PlaceOnlyResult& res, std::string_view ref) {
    REQUIRE(res.placer.report.decoupling.has_value());
    const auto& rows = res.placer.report.decoupling->capacitors;
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& r) { return r.rule.cap_ref == ref; });
    REQUIRE(it != rows.end());
    return *it;
}

// Pads 1 and 5 are on the left side, pads 6 and 10 are on the right side.
const std::vector<std::string> kTwoSupplyPins = {"+3V3", "A", "B", "D", "GND", "+3V3", "E", "F", "G", "GND"};

}  // namespace

TEST_CASE("Region rails and decoupling names agree except for analog references", "[decoupling_placement][item376]") {
    struct Example {
        const char* name;
        bool ground, rail, decouple;
    };
    for (const Example& e : std::vector<Example>{
             {"GND", true, false, false}, {"/PSU/MGND", true, false, false}, {"RTN", true, false, false},
             {"VSSIO", true, false, false}, {"0V", true, false, false}, {"GND_DETECT", false, false, false},
             {"GND_SENSE", false, false, false},
             {"/PSU/VCORE", false, true, true}, {"vusb", false, true, true}, {"VAA", false, true, true},
             {"VBIAS", false, false, true}, {"VPWR", false, true, true}, {"VREG", false, true, true},
             {"VLED", false, true, true}, {"IOVDD", false, true, true}, {"+3.3V", false, true, true},
             {"V3P3", false, true, true}, {"VDD3V3", false, true, true}, {"/ADC/VREF", false, false, true},
             {"VREF_SEL", false, false, false}, {"VBUS_DET", false, false, false}, {"VDD_CLK", false, false, false},
             {"VREG_EN_N", false, false, false}, {"Net-(U1-VDD)", false, false, false},
             {"unconnected-(U2-GND)", false, false, false}, {"SPI_MISO", false, false, false}}) {
        CAPTURE(e.name);
        InferBoard board;
        board.nets.emplace_back().name = e.name;
        const auto role = classify_infer_net(board, 0).role;
        CHECK((role == RegionNetRole::GroundRail) == e.ground);
        CHECK((role == RegionNetRole::PowerRail) == e.rail);
        CHECK(is_canonical_ground_net(e.name) == e.ground);
        CHECK(is_canonical_supply_net(e.name) == e.decouple);
        if (e.decouple && !e.rail) CHECK(role == RegionNetRole::AnalogOrRf);
    }
}

TEST_CASE("Only IC references with enough copper pads qualify", "[decoupling_placement][item376]") {
    struct Example {
        const char* ref;
        int pads;
        bool eligible;
    };
    for (const Example& e : std::vector<Example>{{"U1", 4, true}, {"ic9", 5, true}, {"IC2", 3, false},
                                                 {"U", 8, false}, {"USB1", 12, false}, {"J1", 10, false}}) {
        CAPTURE(e.ref, e.pads);
        CHECK(is_decoupling_ic(e.ref, e.pads) == e.eligible);
    }
    CHECK(is_decoupling_ic("IC2", 3, 3));
    CHECK_FALSE(is_decoupling_ic("U1", 4, 5));
}

TEST_CASE("Decoupling counts copper pads on ICs and copper terminals on capacitors",
          "[decoupling_placement][item376][copper_terminals]") {
    const std::string paste = R"((pad "" smd rect (at 5 0) (size .5 .6) (layers "F.Paste")))";
    const std::string hole = R"((pad "" np_thru_hole circle (at 5 0) (size .5 .5) (drill .5) (layers "*.Cu")))";
    const std::string missing = R"((pad "4" smd rect (at 5 0) (size .5 .6)))";
    const std::string split = R"((pad "1" smd rect (at 2 0) (size .5 .6) (layers "F.Cu") (net 1 "VBIAS")))";
    const std::string conflict = R"((pad "1" smd rect (at 2 0) (size .5 .6) (layers "F.Cu") (net 2 "GND")))";
    const std::string third = R"((pad "3" smd rect (at 2 0) (size .5 .6) (layers "F.Cu")))";
    const std::string mask = R"((pad "5" smd rect (at 5 0) (size .5 .6) (layers "F.Mask") (net 1 "VBIAS")))";
    struct Example {
        int ic_pads;
        std::string ic_extra, cap_extra;
        bool eligible_ic, eligible_cap;
    };
    for (bool back : {false, true}) {
        for (const Example& e : std::vector<Example>{
                 {3, "", "", false, true}, {3, paste, "", false, true}, {3, hole, "", false, true},
                 {3, missing, "", true, true}, {4, "", paste, true, true}, {4, "", hole, true, true},
                 {4, "", split, true, true}, {4, "", conflict, true, false}, {4, "", third, true, false},
                 {4, mask, "", true, true}}) {
            CAPTURE(back, e.ic_pads, e.ic_extra, e.cap_extra);
            Part u = ic("U1", 10, 10, {"VBIAS", "GND", "DATA"});
            if (e.ic_pads == 4) u.nets.push_back("DATA");
            std::string text = pcb_text({u, cap("C1", "100n", "VBIAS")});
            text.insert(text.rfind("  (pad "), e.cap_extra);
            text.insert(text.find(" )\n"), e.ic_extra);
            if (back) {
                for (auto i = text.find("(footprint"); (i = text.find("\"F.", i)) != std::string::npos; ++i)
                    text[i + 1] = 'B';
            }
            const auto pcb = read_kicad_pcb(text);
            const auto inferred = build_infer_board_from_kicad_pcb(pcb);
            std::map<std::string, int> counts;
            for (const auto& net : inferred.nets) counts[net.name] = net.pad_count;
            const std::map<std::string, int> expected_counts = {
                {"VBIAS", e.cap_extra == split ? 3 : 2}, {"GND", e.cap_extra == conflict ? 3 : 2},
                {"DATA", e.ic_pads - 2}};
            CHECK(counts == expected_counts);

            const auto facts = discover_functional_regions(inferred).decoupling_facts;
            CHECK(facts.supply_pins.size() == (e.eligible_ic ? 1 : 0));
            CHECK(facts.capacitors.size() == (e.eligible_cap ? 1 : 0));
            if (!facts.supply_pins.empty()) {
                CHECK(facts.supply_pins.front().ic_ref == "U1");
                CHECK(facts.supply_pins.front().pin == "1");
            }
            auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
            for (auto& part : board.parts) part.locked = is_part_on_board(board, part);
            std::map<std::string, std::string> expected;
            if (e.eligible_ic && e.eligible_cap) expected["C1"] = "U1:1";
            const auto plan = assign_decoupling_capacitors(board, facts, {}, {}, 1000.0);
            CHECK(plan.rules.size() == expected.size());
            CHECK(pins(plan) == expected);

            DecouplingAuditOptions opt;
            opt.max_distance_mm = 0.0;
            opt.check_routed_path_distance = false;
            const auto audit = audit_decoupling_proximity(pcb, opt);
            CHECK(audit.active_ics_checked == (e.eligible_ic ? 1 : 0));
            CHECK(audit.total_ic_supply_pins_checked == (e.eligible_ic ? 1 : 0));
            CHECK(audit.capacitors.size() == (e.eligible_cap ? 1 : 0));
            std::map<std::string, std::string> found;
            for (const auto& f : audit.findings) {
                CHECK(f.ic_ref == "U1");
                CHECK(f.pin_number == "1");
                if (!f.nearest_cap_ref.empty()) found[f.nearest_cap_ref] = f.ic_ref + ":" + f.pin_number;
            }
            CHECK(found == expected);
            std::map<int, std::string> nets;
            for (const auto& net : pcb.nets) nets[net.id] = net.name;
            const std::map<int, std::string> expected_nets = {{0, ""}, {1, "VBIAS"}, {2, "GND"}, {3, "DATA"}};
            CHECK(pcb.nets.size() == expected_nets.size());
            CHECK(nets == expected_nets);
        }
    }
}

TEST_CASE("Track width alone does not make a decoupling pin", "[decoupling_placement][item376]") {
    const auto pcb = read_kicad_pcb(pcb_text({ic("U1", 10, 10, {"CUSTOM", "CUSTOM", "CUSTOM", "GND"}),
                                             cap("C1", "100n", "CUSTOM")}));
    auto board = build_infer_board_from_kicad_pcb(pcb);
    const auto net = std::find_if(board.nets.begin(), board.nets.end(), [](const auto& n) { return n.name == "CUSTOM"; });
    REQUIRE(net != board.nets.end());
    board.default_track_width_um = 200;
    net->track_width_um = 500;
    const auto report = discover_functional_regions(board);
    REQUIRE(report.find_net_weight("CUSTOM") != nullptr);
    CHECK(report.find_net_weight("CUSTOM")->role == RegionNetRole::PowerRail);
    CHECK(report.decoupling_facts.capacitors.empty());
    CHECK(report.decoupling_facts.supply_pins.empty());
    net->is_power_rail = true;
    const auto facts = discover_functional_regions(board).decoupling_facts;
    CHECK(facts.capacitors.size() == 1);
    CHECK(facts.supply_pins.size() == 3);
}

TEST_CASE("The audit and pin assignment see the same capacitors and ICs", "[decoupling_placement][item376]") {
    const std::vector<Part> parts = {
        ic("U1", 10, 10, {"VREF", "VUSB", "VAA", "GND"}),
        ic("IC2", 30, 10, {"/PSU/VCORE", "VBIAS", "VREF_SEL", "VBUS_DET"}),
        ic("J1", 50, 10, {"VREF", "VUSB", "VAA", "GND"}),
        ic("U3", 40, 10, {"VREF", "VAA", "GND"}),
        cap("C1", "100n", "VREF"), cap("C2", "100n", "VUSB"), cap("C3", "100n", "VAA"),
        cap("C4", "100n", "/PSU/VCORE"), cap("C5", "100n", "VBIAS"), cap("C6", "100n", "VREF_SEL"),
        cap("C7", "100n", "VBUS_DET")};
    const std::map<std::string, std::string> expected = {
        {"C1", "U1:1"}, {"C2", "U1:2"}, {"C3", "U1:3"}, {"C4", "IC2:1"}, {"C5", "IC2:2"}};
    CHECK(pins(assign(parts)) == expected);

    auto pcb = read_kicad_pcb(pcb_text(parts));
    // A mounting hole must not turn a three-pin part into a four-pin IC.
    pcb.footprints[3].pads.emplace_back().pad_type = "np_thru_hole";
    const auto facts = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb)).decoupling_facts;
    CHECK(facts.supply_pins.size() == expected.size());
    CHECK(facts.capacitors.size() == expected.size());

    DecouplingAuditOptions opt;
    opt.max_distance_mm = 0.0;  // report every pin and its nearest capacitor
    opt.check_routed_path_distance = false;
    const auto audit = audit_decoupling_proximity(pcb, opt);
    CHECK(audit.active_ics_checked == 2);
    CHECK(audit.capacitors.size() == expected.size());
    CHECK(audit.findings.size() == expected.size());
    std::map<std::string, std::string> found;
    for (const auto& f : audit.findings) found[f.nearest_cap_ref] = f.ic_ref + ":" + f.pin_number;
    CHECK(found == expected);
}

TEST_CASE("Each supply pin gets one capacitor", "[decoupling_placement]") {
    const auto plan = assign({ic("U1", 30, 20, kTwoSupplyPins), cap("C1", "100n", "+3V3"), cap("C2", "100n", "+3V3")});
    CHECK(plan.enabled);
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:1"}, {"C2", "U1:6"}});
    CHECK(plan.skipped.empty());
    CHECK(plan.pins_without_capacitor.empty());
    const auto& rule = rule_of(plan, "C1");
    CHECK(rule.supply_net == "+3V3");
    CHECK(rule.ground_net == "GND");
    CHECK(rule.source == "inferred");
    CHECK(rule.rank == 0);
    CHECK(rule.weight == 2.0);
    CHECK(rule.limit_um == 5000.0);
    CHECK(rule.escape_um == 0.0);  // the pitch is 1.27 mm
}

TEST_CASE("A pin without a capacitor is reported", "[decoupling_placement]") {
    const auto plan = assign({ic("U1", 30, 20, {"+3V3", "+3V3", "+3V3", "GND"}), cap("C1", "100n", "+3V3"),
                              cap("C2", "100n", "+3V3")});
    // Pin 3 is on the other side of the part. It is farther from pin 1 than pin 2.
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:1"}, {"C2", "U1:3"}});
    REQUIRE(plan.pins_without_capacitor.size() == 1);
    CHECK(plan.pins_without_capacitor[0].ic_ref == "U1");
    CHECK(plan.pins_without_capacitor[0].pin == "2");
    CHECK(plan.pins_without_capacitor[0].net == "+3V3");
}

TEST_CASE("The smallest value comes first and a second round shares the pins", "[decoupling_placement]") {
    const auto plan = assign({ic("U1", 30, 20, kTwoSupplyPins), cap("C1", "1u", "+3V3"), cap("C2", "2u2", "+3V3"),
                              cap("C3", "100n", "+3V3"), cap("C4", "10n", "+3V3"), cap("C10", "100n", "+3V3"),
                              cap("C5", "", "+3V3")});
    std::vector<std::string> order;
    for (const auto& rule : plan.rules) order.push_back(rule.cap_ref);
    // C3 comes before C10, and the unknown value is last.
    CHECK(order == std::vector<std::string>{"C4", "C3", "C10", "C1", "C2", "C5"});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C4", "U1:1"}, {"C3", "U1:6"}, {"C10", "U1:1"},
                                                           {"C1", "U1:6"}, {"C2", "U1:1"}, {"C5", "U1:6"}});
    CHECK(rule_of(plan, "C4").weight == 2.0);
    CHECK(rule_of(plan, "C10").rank == 1);
    CHECK(rule_of(plan, "C10").weight == 1.0);
    CHECK(rule_of(plan, "C2").rank == 2);
}

TEST_CASE("A bypassed reference does not count as a supply capacitor", "[decoupling_placement][item376]") {
    const auto u1 = ic("U1", 15, 20, {"VBIAS", "VDD", "VDD", "GND"});
    const auto u2 = ic("U2", 45, 20, {"VDD", "A", "B", "GND"});
    const auto plan = assign({u1, u2, cap("C1", "10n", "VBIAS"), cap("C2", "100n", "VDD"),
                              cap("C3", "100n", "VDD")});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:1"}, {"C2", "U1:2"}, {"C3", "U2:1"}});
}

TEST_CASE("Two parts on one rail each get a capacitor", "[decoupling_placement]") {
    const auto u1 = ic("U1", 15, 20, kTwoSupplyPins);
    const auto u2 = ic("U2", 45, 20, {"+3V3", "A", "B", "GND"});
    const auto plan = assign({u1, u2, cap("C1", "100n", "+3V3"), cap("C2", "100n", "+3V3")});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:1"}, {"C2", "U2:1"}});

    // The schematic sheet of the capacitor has priority.
    auto a = u1, b = u2, c1 = cap("C1", "100n", "+3V3"), c2 = cap("C2", "100n", "+3V3");
    a.sheet = c2.sheet = "/mcu/";
    b.sheet = c1.sheet = "/radio/";
    CHECK(pins(assign({a, b, c1, c2})) == std::map<std::string, std::string>{{"C1", "U2:1"}, {"C2", "U1:1"}});

    // A free pin on a different sheet comes before a second capacitor at a pin on the same sheet.
    c1.sheet = "/mcu/";
    auto c3 = cap("C3", "100n", "+3V3");
    c3.sheet = "/mcu/";
    const auto shared = assign({a, b, c1, c2, c3});
    CHECK(pins(shared) == std::map<std::string, std::string>{{"C1", "U1:1"}, {"C2", "U1:6"}, {"C3", "U2:1"}});
    CHECK(shared.pins_without_capacitor.empty());
}

TEST_CASE("A bulk capacitor does not take the place of a small one", "[decoupling_placement]") {
    const auto plan = assign({ic("U1", 30, 20, kTwoSupplyPins), cap("C1", "10u", "+3V3"), cap("C2", "100n", "+3V3"),
                              cap("C3", "100n", "+3V3")});
    CHECK(rule_of(plan, "C1").bulk);
    CHECK(rule_of(plan, "C1").rank == 0);
    CHECK(rule_of(plan, "C1").weight == 2.25);
    CHECK(rule_of(plan, "C1").limit_um == 6000.0);
    CHECK_FALSE(rule_of(plan, "C2").bulk);
    CHECK(rule_of(plan, "C2").rank == 0);
    CHECK(rule_of(plan, "C3").rank == 0);
    CHECK(rule_of(plan, "C2").pin != rule_of(plan, "C3").pin);
    CHECK(plan.rules.back().cap_ref == "C1");
}

TEST_CASE("A capacitor serves a pin on its own rail", "[decoupling_placement]") {
    const auto plan = assign({ic("U1", 30, 20, {"+3V3", "A", "+1V8", "GND"}), cap("C1", "100n", "+1V8"),
                              cap("C2", "100n", "+3V3"), cap("C3", "100n", "+5V")});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:3"}, {"C2", "U1:1"}});
    CHECK(skip_reason(plan.skipped, "C3") == "no IC has a supply pin on net +5V");
}

TEST_CASE("The pin type selects the supply pins", "[decoupling_placement]") {
    auto u1 = ic("U1", 30, 20, {"+3V3", "+3V3", "A", "GND"});
    u1.pin_types = "pipi";  // pin 1 is an input that the board ties to the rail
    const auto plan = assign({u1, cap("C1", "100n", "+3V3")});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:2"}});
    CHECK(plan.pins_without_capacitor.empty());
}

TEST_CASE("Fine pitch gives a short limit and an escape space", "[decoupling_placement]") {
    const auto plan = assign({ic("U1", 30, 20, kTwoSupplyPins, 0.5), cap("C1", "100n", "+3V3")});
    CHECK(rule_of(plan, "C1").weight == 2.5);
    CHECK(rule_of(plan, "C1").limit_um == 3000.0);
    CHECK(rule_of(plan, "C1").escape_um == 1000.0);
}

TEST_CASE("Signal, crystal and bootstrap capacitors do not get the rule", "[decoupling_placement]") {
    auto u1 = ic("U1", 30, 20, {"+3V3", "XTAL_IN", "BOOT", "SW", "ADC_IN", "GND"});
    auto boot = cap("C3", "100n", "BOOT");
    boot.nets = {"BOOT", "SW"};
    Part crystal = cap("Y1", "8MHz", "XTAL_IN", 10);
    Part series = cap("C4", "100n", "+3V3");
    series.nets = {"+3V3", "ADC_IN"};
    const auto plan = assign({u1, crystal, cap("C1", "18p", "XTAL_IN"), cap("C2", "1n", "ADC_IN"), boot, series,
                              cap("C9", "100n", "+3V3")});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C9", "U1:1"}});
    CHECK(plan.skipped.empty());
}

TEST_CASE("Unfitted parts do not take part", "[decoupling_placement]") {
    auto c1 = cap("C1", "100n", "+3V3");
    c1.dnp = true;
    auto u2 = ic("U2", 45, 20, {"+3V3", "A", "B", "GND"});
    u2.dnp = true;
    const auto plan = assign({ic("U1", 15, 20, kTwoSupplyPins), u2, c1, cap("C2", "100n", "+3V3")});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C2", "U1:1"}});
    CHECK(skip_reason(plan.skipped, "C1") == "the capacitor is not fitted");
    REQUIRE(plan.pins_without_capacitor.size() == 1);
    CHECK(plan.pins_without_capacitor[0].ic_ref == "U1");
}

TEST_CASE("A fixed capacitor serves its nearest pin", "[decoupling_placement]") {
    const auto u1 = ic("U1", 30, 20, kTwoSupplyPins);
    // Pin 6 is at x = 32.5 mm. A capacitor at x = 36 mm is in its limit.
    auto near = cap("C1", "100n", "+3V3", 36);
    near.y = 17.5;
    const auto plan = assign({u1, near, cap("C2", "100n", "+3V3")});
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:6"}, {"C2", "U1:1"}});
    CHECK(rule_of(plan, "C1").weight == 0.0);
    CHECK(rule_of(plan, "C2").rank == 0);

    // A fixed capacitor outside its limit does not serve the pin.
    auto far = near;
    far.x = 55;
    const auto wide = assign({u1, far, cap("C2", "100n", "+3V3"), cap("C3", "100n", "+3V3")});
    CHECK(pins(wide) == std::map<std::string, std::string>{{"C1", "U1:6"}, {"C2", "U1:1"}, {"C3", "U1:6"}});
    CHECK(rule_of(wide, "C3").rank == 0);

    // The function does not read a position that the placer will discard.
    auto loose = u1;
    loose.x = kOffBoard;
    const auto skipped = assign({loose, near});
    CHECK(skipped.rules.empty());
    CHECK(skip_reason(skipped.skipped, "C1") == "the capacitor is fixed and each IC on net +3V3 can move");
}

TEST_CASE("A user value replaces the inferred pin and limit", "[decoupling_placement]") {
    const std::vector<Part> parts = {ic("U1", 30, 20, {"+3V3", "A", "LOCAL_BIAS", "GND", "+3V3", "GND"}),
                                     cap("C1", "100n", "+3V3"), cap("C2", "100n", "+3V3"), cap("C3", "100n", "LOCAL_BIAS"),
                                     cap("R1", "10k", "+3V3")};
    CHECK(pins(assign(parts)) == std::map<std::string, std::string>{{"C1", "U1:1"}, {"C2", "U1:5"}});

    FloorplanSpec user;
    const auto attach = [&](const std::string& ref, const std::string& part, const std::string& pin, double limit) {
        FloorplanPartRule rule;
        rule.ref = ref;
        rule.attach_to_part = part;
        rule.attach_to_pin = pin;
        rule.max_distance_mm = limit;
        user.part_rules.push_back(rule);
    };
    attach("C1", "U1", "5", 1.5);
    attach("C3", "U1", "3", 0.0);   // the inference does not know this net
    attach("R1", "U1", "1", 1.0);   // not a capacitor
    const auto plan = assign(parts, user);
    CHECK(pins(plan) == std::map<std::string, std::string>{{"C1", "U1:5"}, {"C2", "U1:1"}, {"C3", "U1:3"}});
    CHECK(rule_of(plan, "C1").source == "part_rule");
    CHECK(rule_of(plan, "C1").limit_um == 1500.0);
    CHECK(rule_of(plan, "C3").ground_net == "GND");
    CHECK(rule_of(plan, "C3").limit_um == 5000.0);

    SECTION("the net name or only the part") {
        user.part_rules.clear();
        attach("C1", "U1", "+3V3", 0.0);
        attach("C2", "U1", "", 2.0);
        const auto named = assign(parts, user);
        CHECK(pins(named) == std::map<std::string, std::string>{{"C1", "U1:1"}, {"C2", "U1:5"}});
        CHECK(rule_of(named, "C2").limit_um == 2000.0);
    }
    SECTION("a rule that does not fit the netlist") {
        user.part_rules.clear();
        attach("C1", "U7", "1", 1.0);
        attach("C2", "U1", "2", 1.0);
        const auto bad = assign(parts, user);
        CHECK(bad.rules.empty());
        CHECK(skip_reason(bad.skipped, "C1") == "the user rule names U7:1, but this part is not on the board");
        CHECK(skip_reason(bad.skipped, "C2") == "the user rule names U1:2, but no net joins it to the capacitor");
    }
    SECTION("a bypass loop") {
        DecouplingLoopSpec loop;
        loop.ic_supply_pin = "U1:5";
        loop.cap_supply_pad = "C1:1";
        const auto from_loop = assign(parts, {}, {loop});
        CHECK(pins(from_loop) == std::map<std::string, std::string>{{"C1", "U1:5"}, {"C2", "U1:1"}});
        CHECK(rule_of(from_loop, "C1").source == "bypass_loop");
        CHECK(rule_of(from_loop, "C1").limit_um == 5000.0);
    }
}

FloorplanPartRule attach(const std::string& ref, const std::string& part, const std::string& pin, double limit_mm = 0.0) {
    FloorplanPartRule rule;
    rule.ref = ref;
    rule.attach_to_part = part;
    rule.attach_to_pin = pin;
    rule.max_distance_mm = limit_mm;
    return rule;
}

DecouplingLoopSpec bypass(const std::string& ic_pin, const std::string& cap_pad) {
    DecouplingLoopSpec loop;
    loop.ic_supply_pin = ic_pin;
    loop.cap_supply_pad = cap_pad;
    return loop;
}

TEST_CASE("A user rule selects the shared net or gives the true reason", "[decoupling_placement]") {
    // The inference does not know the nets LOCAL_BIAS and LOCAL_REF.
    const auto u1 = ic("U1", 30, 20, {"+3V3", "LOCAL_REF", "LOCAL_BIAS", "GND", "+3V3", "GND"});
    auto wide = cap("C4", "100n", "+3V3");
    wide.nets = {"+3V3", "GND", "X"};
    auto open = cap("C5", "100n", "LOCAL_BIAS");
    open.nets = {"LOCAL_BIAS", "X", "Y"};
    auto both = cap("C6", "100n", "LOCAL_BIAS");
    both.nets = {"LOCAL_BIAS", "LOCAL_REF"};
    auto closed = cap("C7", "100n", "+3V3");
    closed.nets = {"+3V3", "+3V3"};
    const std::vector<Part> parts = {u1, cap("C1", "100n", "+3V3"), cap("C3", "100n", "LOCAL_BIAS"), wide, open, both, closed};
    const auto with = [&](const FloorplanPartRule& rule) {
        FloorplanSpec user;
        user.part_rules.push_back(rule);
        return assign(parts, user);
    };
    const auto pin_of = [&](const std::string& ref, const std::string& pin) {
        const auto plan = with(attach(ref, "U1", pin));
        return rule_of(plan, ref).pin + " " + rule_of(plan, ref).ground_net;
    };
    const auto reason = [&](const std::string& ref, const std::string& pin) {
        const auto plan = with(attach(ref, "U1", pin));
        CHECK_FALSE(pins(plan).contains(ref));
        return skip_reason(plan.skipped, ref);
    };

    // Without a pin, the rule uses the only shared net that is not a ground net.
    CHECK(pin_of("C3", "") == "3 GND");
    CHECK(reason("C6", "") == "the user rule names U1, but more than one net joins it to the capacitor. "
                              "Add attach_to_pin to the rule");
    CHECK(pin_of("C6", "3") == "3 LOCAL_REF");
    // The letter case has no effect.
    CHECK(pin_of("C3", "local_bias") == "3 GND");
    CHECK(pin_of("C1", "+3v3") == "1 GND");

    for (const char* ref : {"C1", "C3"}) {
        CAPTURE(ref);
        CHECK(reason(ref, "4") == "the user rule names U1:4, but only a ground net joins it to the capacitor");
        CHECK(reason(ref, "GND") == "the user rule names U1:GND, but only a ground net joins it to the capacitor");
        CHECK(reason(ref, "2") == "the user rule names U1:2, but no net joins it to the capacitor");
    }

    // A capacitor with three nets.
    CHECK(pin_of("C4", "5") == "5 GND");
    CHECK(pin_of("C5", "3") == "3 ");
    CHECK(reason("C7", "1") == "the user rule names U1:1, but the capacitor has fewer than two nets");

    // The pad of a bypass loop must be on the net of the pin.
    CHECK(pins(assign(parts, {}, {bypass("U1:3", "C3:1")})).at("C3") == "U1:3");
    const auto wrong = assign(parts, {}, {bypass("U1:3", "C3:2")});
    CHECK(skip_reason(wrong.skipped, "C3") == "the user rule names U1:3, but pad 2 of the capacitor has a different net");
}

TEST_CASE("A user rule does not give a pin to an unfitted capacitor", "[decoupling_placement]") {
    const auto u1 = ic("U1", 30, 20, {"+3V3", "A", "VBIAS", "GND"});
    auto c1 = cap("C1", "100n", "VBIAS");
    c1.dnp = true;
    const std::vector<Part> parts = {u1, c1, cap("C5", "100n", "VBIAS")};
    const auto check = [](const DecouplingPlan& plan) {
        CHECK(pins(plan) == std::map<std::string, std::string>{{"C5", "U1:3"}});
        CHECK(rule_of(plan, "C5").rank == 0);
        CHECK(skip_reason(plan.skipped, "C1") == "the capacitor is not fitted");
    };
    FloorplanSpec user;
    user.part_rules = {attach("C1", "U1", "3"), attach("C5", "U1", "3")};
    check(assign(parts, user));
    check(assign(parts, {}, {bypass("U1:3", "C1:1"), bypass("U1:3", "C5:1")}));

    // The user can name an IC that is not fitted. Without the rule, this IC gets no capacitor.
    auto u2 = ic("U2", 45, 20, {"+3V3", "A", "B", "GND"});
    u2.dnp = true;
    user.part_rules = {attach("C2", "U2", "1")};
    const std::vector<Part> variant = {u1, u2, cap("C2", "100n", "+3V3")};
    CHECK(pins(assign(variant, user)) == std::map<std::string, std::string>{{"C2", "U2:1"}});
    CHECK(pins(assign(variant)) == std::map<std::string, std::string>{{"C2", "U1:1"}});
}

TEST_CASE("The assignment does not depend on the input order", "[decoupling_placement]") {
    std::vector<Part> parts = {ic("U1", 15, 20, kTwoSupplyPins), ic("U2", 45, 20, {"+3V3", "A", "+1V8", "GND"})};
    for (int i = 1; i <= 7; ++i) parts.push_back(cap("C" + std::to_string(i), i % 3 ? "100n" : "10u", i % 2 ? "+3V3" : "+1V8"));
    const auto first = assign(parts);
    std::reverse(parts.begin(), parts.end());
    const auto second = assign(parts);
    REQUIRE(first.rules.size() == second.rules.size());
    CHECK(first.rules.size() == 7);
    for (std::size_t i = 0; i < first.rules.size(); ++i) {
        CHECK(first.rules[i].cap_ref == second.rules[i].cap_ref);
        CHECK(first.rules[i].pin == second.rules[i].pin);
        CHECK(first.rules[i].weight == second.rules[i].weight);
    }
}

TEST_CASE("The placer puts each capacitor at its pin", "[decoupling_placement][placer]") {
    std::vector<Part> parts = {ic("U1", 20, 20, kTwoSupplyPins, 0.5), ic("U2", 45, 20, {"+3V3", "A", "B", "GND"})};
    for (int i = 1; i <= 5; ++i) parts.push_back(cap("C" + std::to_string(i), i == 5 ? "10u" : "100n", "+3V3"));
    for (int i = 1; i <= 4; ++i) parts.push_back(cap("R" + std::to_string(i), "10k", i % 2 ? "A" : "B"));
    const std::string text = pcb_text(parts);
    for (const bool inferred : {true, false}) {
        CAPTURE(inferred);
        const auto on = place(text, true, 1, inferred);
        INFO(on.error);
        REQUIRE(on.ok);
        CHECK(on.kicad_legality.legal);
        REQUIRE(on.placer.report.decoupling.has_value());
        CHECK_FALSE(on.placer.report.decoupling->released);
        CHECK(on.placer.report.decoupling->capacitors.size() == 5);
        for (const auto& row : on.placer.report.decoupling->capacitors) {
            CAPTURE(row.rule.cap_ref, row.distance_um, row.reason);
            CHECK(row.met);
            CHECK(row.reason.empty());
            CHECK(row.distance_um <= row.rule.limit_um);
            CHECK(row.ground_distance_um.has_value());
        }
        // Fixed parts do not move.
        for (const auto& part : on.placer.board.parts) {
            if (part.ref == "U1") CHECK((part.pos_um.x == 20000.0 && part.pos_um.y == -20000.0));
        }
        // A fine-pitch part keeps the space for one via.
        for (const auto& row : on.placer.report.decoupling->capacitors) {
            if (row.rule.ic_ref != "U1" || row.rule.bulk) continue;
            for (const auto& part : on.placer.board.parts) {
                if (part.ref != row.rule.cap_ref) continue;
                const Box box = placer_part_courtyard_world(part);
                const double gap = std::max({17350.0 - box.x1, box.x0 - 22650.0, box.y0 + 18850.0, -21150.0 - box.y1});
                CHECK(gap >= row.rule.escape_um - 1.0);
            }
        }

        // The result is the same for each thread count and each input order.
        CHECK(place(text, true, 4, inferred).placed_pcb_text == on.placed_pcb_text);
        auto reversed = parts;
        std::reverse(reversed.begin(), reversed.end());
        const auto other = place(pcb_text(reversed), true, 1, inferred);
        std::map<std::string, Vec2> where;
        for (const auto& part : on.placer.board.parts) where[part.ref] = part.pos_um;
        for (const auto& part : other.placer.board.parts) {
            CAPTURE(part.ref);
            CHECK((part.pos_um.x == where[part.ref].x && part.pos_um.y == where[part.ref].y));
        }

        const auto off = place(text, false, 1, inferred);
        REQUIRE(off.ok);
        CHECK_FALSE(off.placer.report.decoupling.has_value());
        CHECK_THAT(off.placer.report.to_json(), !ContainsSubstring("decoupling"));
        CHECK_THAT(on.placer.report.to_json(), ContainsSubstring("\"decoupling\": {\"released\":false,\"capacitors\":[{\"ref\":\"C1\""));
    }
}

TEST_CASE("The cost has the rotation, the ground pad and the escape space", "[decoupling_placement][placer]") {
    auto p = prepare({ic("U1", 30, 20, kTwoSupplyPins), cap("C1", "100n", "+3V3")});
    FloorplanSpec fp;
    fp.decoupling = assign_decoupling_capacitors(p.board, p.facts, {}, {}, 1000.0);
    REQUIRE(fp.decoupling.rules.size() == 1);
    auto& c1 = *std::find_if(p.board.parts.begin(), p.board.parts.end(), [](const auto& q) { return q.ref == "C1"; });
    // Pin 1 is at (27.5, -17.46) mm and the ground pin 5 is at (27.5, -22.54) mm.
    const auto cost = [&](double x, double y, double angle) {
        c1.pos_um = {x, y};
        c1.angle_deg = angle;
        return compute_decoupling_cost(p.board, fp);
    };
    // The supply pad is 1 mm from the pin. The ground pad is 1 mm farther in the same direction.
    const double beside = cost(27500.0 - 1500.0, -17460.0, 180.0);
    CHECK(beside == Approx(2.0 * (1000.0 + 0.5 * std::hypot(2000.0, 5080.0))));
    CHECK(cost(27500.0 - 1500.0, -17460.0, 0.0) > beside);  // the ground pad is nearer to the pin
    // Each micrometer above the limit of 5 mm costs three times as much.
    const double at_limit = cost(27500.0 - 5500.0, -17460.0, 180.0);
    const double past = cost(27500.0 - 6500.0, -17460.0, 180.0);
    CHECK(past - at_limit == Approx(2.0 * (3000.0 + 0.5 * (std::hypot(7000.0, 5080.0) - std::hypot(6000.0, 5080.0)))));

    fp.decoupling.rules[0].escape_um = 1000.0;
    CHECK(cost(27500.0 - 6500.0, -17460.0, 180.0) == Approx(past));  // the gap is large
    CHECK(cost(27500.0 - 1500.0, -17460.0, 180.0) > beside);
    c1.side = PlacerSide::Back;  // no conflict with the vias of the other side
    const double back = compute_decoupling_cost(p.board, fp);
    fp.decoupling.rules[0].escape_um = 0.0;
    CHECK(compute_decoupling_cost(p.board, fp) == Approx(back));
    CHECK(compute_decoupling_cost(p.board, {}) == 0.0);

    // A rule for a part that is not on the board has no effect.
    fp.decoupling.rules[0].ic_ref = "U9";
    CHECK(compute_decoupling_cost(p.board, fp) == 0.0);
    fp.decoupling.rules[0].ic_ref = "U1";
    fp.decoupling.rules[0].pin = "99";
    CHECK(compute_decoupling_cost(p.board, fp) == 0.0);
}

TEST_CASE("A movable IC and its capacitors stay together", "[decoupling_placement][placer]") {
    std::vector<Part> parts = {ic("U1", kOffBoard, 5, kTwoSupplyPins), ic("U2", 50, 30, {"A", "B", "D", "GND"})};
    for (int i = 1; i <= 3; ++i) parts.push_back(cap("C" + std::to_string(i), "100n", "+3V3"));
    const auto res = place(pcb_text(parts), true);
    INFO(res.error);
    REQUIRE(res.ok);
    for (const char* ref : {"C1", "C2", "C3"}) {
        const auto& row = row_of(res, ref);
        CAPTURE(ref, row.distance_um, row.reason);
        CHECK(row.met);
    }
}

TEST_CASE("The report gives the reason for a missed limit", "[decoupling_placement][placer]") {
    SECTION("fixed capacitor") {
        const auto res = place(pcb_text({ic("U1", 15, 20, kTwoSupplyPins), cap("C1", "100n", "+3V3", 50),
                                         cap("C2", "100n", "+3V3")}), true);
        REQUIRE(res.ok);
        CHECK_FALSE(row_of(res, "C1").met);
        CHECK(row_of(res, "C1").reason == "the capacitor is fixed");
        CHECK(row_of(res, "C2").met);
    }
    SECTION("all parts fixed") {
        const auto res = place(pcb_text({ic("U1", 15, 20, kTwoSupplyPins), cap("C1", "100n", "+3V3", 50)}), true);
        REQUIRE(res.ok);
        CHECK(row_of(res, "C1").reason == "the capacitor is fixed");
    }
    SECTION("fixed parts use all the space round the IC") {
        std::vector<Part> parts = {ic("U1", 30, 20, kTwoSupplyPins)};
        int n = 0;
        for (double x = 20.0; x <= 40.0; x += 2.25) {
            for (double y = 10.0; y <= 30.0; y += 1.25) {
                if (std::abs(x - 30.0) < 5.0 && std::abs(y - 20.0) < 4.8) continue;
                auto r = cap("R" + std::to_string(++n), "10k", "A", x);
                r.y = y;
                parts.push_back(r);
            }
        }
        parts.push_back(cap("C1", "100n", "+3V3"));
        parts.push_back(cap("C2", "100n", "+3V3"));
        FloorplanSpec user;
        const auto text = pcb_text(parts);
        PlaceRouteLoopOptions options;
        options.placement_mode = PlacementMode::Missing;
        options.place_decoupling = true;
        FloorplanPartRule tight;
        tight.ref = "C1";
        tight.attach_to_part = "U1";
        tight.attach_to_pin = "1";
        tight.max_distance_mm = 0.2;  // the courtyard of the IC is wider
        options.floorplan.part_rules.push_back(tight);
        const auto res = run_place_only(read_kicad_pcb(text), options);
        INFO(res.error);
        CHECK(res.placer.report.legality.courtyard_overlap_count == 0);
        CHECK(row_of(res, "C1").rule.limit_um == Approx(200.0));
        CHECK_FALSE(row_of(res, "C1").met);
        CHECK(row_of(res, "C1").reason == "no legal position is inside the limit");
    }
    SECTION("a small board has no space for all the parts") {
        std::vector<Part> parts = {ic("U1", 5, 5, kTwoSupplyPins)};
        for (int i = 1; i <= 14; ++i) parts.push_back(cap("C" + std::to_string(i), "100n", "+3V3"));
        const auto res = run_place_only(read_kicad_pcb(pcb_text(parts, 11.5, 10)), [] {
            PlaceRouteLoopOptions options;
            options.placement_mode = PlacementMode::Missing;
            options.place_decoupling = true;
            return options;
        }());
        CHECK_FALSE(res.ok);
        REQUIRE_FALSE(res.placer.report.unplaced_parts.empty());
        const std::string& ref = res.placer.report.unplaced_parts.front();
        CHECK(row_of(res, ref).reason == ref + " has no legal position");
        CHECK(res.placer.report.legality.courtyard_overlap_count == 0);
    }
}

TEST_CASE("A gap rule of the board applies to the capacitors", "[decoupling_placement][placement_rules][placer]") {
    const std::string text = pcb_text({ic("U1", 30, 20, kTwoSupplyPins), cap("C1", "100n", "+3V3"), cap("C2", "100n", "+3V3")});
    const auto place_with = [&](const std::string& rules, double grid_um) {
        PlaceRouteLoopOptions options;
        options.placement_mode = PlacementMode::Missing;
        options.place_decoupling = true;
        options.placer_options.placement_grid_um = grid_um;
        options.design_rules.emplace().placement_rules = parse_placement_rules(rules);
        return run_place_only(read_kicad_pcb(text), options);
    };
    // The supply pad can be 1 mm farther from the pin than the gap. The limit is 5 mm.
    for (const double gap_mm : {2.0, 4.5, 18.0}) {
        for (const double grid_um : {250.0, 25.0}) {
            CAPTURE(gap_mm, grid_um);
            const auto res = place_with("(rule far (constraint courtyard_clearance (min " + std::to_string(gap_mm) +
                                            "mm)) (condition \"A.Reference == 'U1' && B.Reference == 'C*'\"))", grid_um);
            INFO(res.error);
            REQUIRE(res.ok);
            CHECK(res.kicad_legality.legal);
            CHECK(res.placer.report.spacing.board_rule_findings.empty());
            const auto& parts = res.placer.board.parts;
            const auto box = [&](const std::string& ref) {
                return placer_part_courtyard_world(*std::find_if(parts.begin(), parts.end(), [&](const auto& p) { return p.ref == ref; }));
            };
            for (const char* ref : {"C1", "C2"}) {
                const Box a = box("U1"), b = box(ref);
                CHECK(std::max({a.x0 - b.x1, b.x0 - a.x1, a.y0 - b.y1, b.y0 - a.y1}) >= 1000.0 * gap_mm - 0.1);
                const auto& row = row_of(res, ref);
                CAPTURE(ref, row.distance_um);
                CHECK(row.distance_um <= 1000.0 * gap_mm + 1000.0 + 500.0);
                CHECK(row.met == (gap_mm < 4.0));
                CHECK(row.reason == (row.met ? "" : "a gap rule of the board keeps the capacitor outside the limit"));
            }
        }
    }
    // A rule for other parts does not change the positions.
    const auto other = place_with("(rule other (constraint courtyard_clearance (min 9mm)) (condition \"A.Reference == 'R*'\"))", 250.0);
    CHECK(other.placed_pcb_text == place_with("", 250.0).placed_pcb_text);
    // A small grid without a rule: the search must reach past the side of the IC.
    CHECK(row_of(place_with("", 10.0), "C1").met);
}

TEST_CASE("A capacitor gets its position before the other movable parts", "[decoupling_placement][placer]") {
    // U2 is smaller than U1 and larger than C1. Its best position covers pin 1 of U1.
    auto p = prepare({ic("U1", 30, 20, kTwoSupplyPins), ic("U2", kOffBoard, 5, {"A", "B", "D", "GND"}),
                      cap("C1", "100n", "+3V3")});
    FloorplanSpec user;
    user.part_rules.push_back(attach("C1", "U1", "1", 1.5));
    FloorplanSpec fp;
    fp.decoupling = assign_decoupling_capacitors(p.board, p.facts, user, {}, 0.0);
    PlacerOptions options;
    options.mode = PlacerMode::All;
    for (auto& part : p.board.parts) {
        if (part.ref == "U2") part.pos_um = {24000.0, -17460.0};
        if (part.ref == "C1") part.pos_um = {50000.0, -30000.0};
    }
    const auto before = evaluate_decoupling(p.board, fp, options, {});
    REQUIRE(before.capacitors.size() == 1);
    CHECK(before.capacitors[0].reason == "other movable parts use the space inside the limit");

    const PlacerBoard staged = p.board;
    REQUIRE(legalize_placement(p.board, fp, options, staged));
    const auto after = evaluate_decoupling(p.board, fp, options, {});
    CAPTURE(after.capacitors[0].distance_um, after.capacitors[0].reason);
    CHECK(after.capacitors[0].met);
}

TEST_CASE("The rule does not change a block of the user", "[decoupling_placement][place_route_loop]") {
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    options.place_decoupling = true;
    FloorplanBlock block;
    block.name = "mine";
    block.refs = {"C1", "R1"};
    options.floorplan.blocks.push_back(block);
    const auto res = run_place_only(read_kicad_pcb(pcb_text({ic("U1", 20, 20, kTwoSupplyPins), cap("C1", "100n", "+3V3"),
                                                             cap("R1", "10k", "A")})), options);
    REQUIRE(res.ok);
    CHECK(row_of(res, "C1").rule.ic_ref == "U1");
    const auto& blocks = res.placer.report.blocks;
    const auto mine = std::find_if(blocks.begin(), blocks.end(), [](const auto& b) { return b.name == "mine"; });
    REQUIRE(mine != blocks.end());
    CHECK(mine->member_count == 2);
}

TEST_CASE("An inferred block keeps one part", "[decoupling_placement][place_route_loop]") {
    // The sheet of the capacitors is a block. The rule moves the capacitors to the block of U1.
    std::vector<Part> parts = {ic("U1", 20, 20, kTwoSupplyPins), ic("U2", 45, 20, {"A", "B", "D", "GND"}),
                               cap("C1", "100n", "+3V3"), cap("C2", "100n", "+3V3"), cap("R1", "10k", "A"),
                               cap("R2", "10k", "B")};
    for (auto& part : parts) part.sheet = part.ref[0] == 'C' ? "caps" : "mcu";
    const auto members = [&](bool decoupling) {
        const auto res = place(pcb_text(parts), decoupling);
        REQUIRE(res.ok);
        std::map<std::string, int> out;
        for (const auto& block : res.placer.report.blocks) out[block.name] = block.member_count;
        return out;
    };
    CHECK(members(false) == std::map<std::string, int>{{"__kr_reg_caps", 2}, {"__kr_reg_mcu", 4}});
    CHECK(members(true) == std::map<std::string, int>{{"__kr_reg_caps", 1}, {"__kr_reg_mcu", 6}});
}

TEST_CASE("The two reports agree on a rule with a pin", "[decoupling_placement][place_route_loop][item346]") {
    for (const char* pin : {"1", "+3v3"}) {
        CAPTURE(pin);
        PlaceRouteLoopOptions options;
        options.placement_mode = PlacementMode::Missing;
        options.place_decoupling = true;
        options.floorplan.part_rules.push_back(attach("C1", "U1", pin, 2.0));
        const auto res = run_place_only(
            read_kicad_pcb(pcb_text({ic("U1", 20, 20, kTwoSupplyPins), cap("C1", "100n", "+3V3")})), options);
        INFO(res.error);
        CHECK(res.ok);
        CHECK(row_of(res, "C1").rule.source == "part_rule");
        CHECK(row_of(res, "C1").met);
        const auto& rules = res.placer.report.floorplan_rules.rules;
        REQUIRE(rules.size() == 1);
        CHECK(rules[0].state == FloorplanRuleState::Met);
        REQUIRE(rules[0].measured.has_value());
        CHECK(*rules[0].measured == Approx(row_of(res, "C1").distance_um / 1000.0).margin(0.001));
    }
}

TEST_CASE("The rule does not cost a part its position", "[decoupling_placement][placer]") {
    // Find the smallest board that holds all the parts without the rule. The rule must hold them too.
    std::vector<Part> parts = {ic("U1", 6, 6, kTwoSupplyPins)};
    for (int i = 1; i <= 8; ++i) parts.push_back(cap("C" + std::to_string(i), "100n", "+3V3"));
    for (int i = 1; i <= 2; ++i) parts.push_back(ic("U" + std::to_string(i + 1), kOffBoard, 5, {"A", "B", "D", "GND"}));
    int checked = 0;
    for (double width = 12.0; width <= 26.0; width += 1.0) {
        CAPTURE(width);
        const std::string text = pcb_text(parts, width, 12.0);
        const auto off = place(text, false);
        const auto on = place(text, true);
        CHECK(on.placer.report.unplaced_parts.size() <= off.placer.report.unplaced_parts.size());
        CHECK(on.placer.report.legality.courtyard_overlap_count == 0);
        if (off.ok) ++checked;
    }
    CHECK(checked > 0);

    // On this board the capacitors take the space that U3 needs. The placer then places all parts without the rule.
    parts = {ic("U1", 5, 6, kTwoSupplyPins)};
    for (int i = 1; i <= 4; ++i) parts.push_back(cap("C" + std::to_string(i), "100n", "+3V3"));
    for (const char* ref : {"U2", "U3"}) parts.push_back(ic(ref, kOffBoard, 5, {"A", "B", "D", "GND"}));
    const auto released = place(pcb_text(parts, 13, 14), true);
    CHECK(released.ok);
    CHECK(released.placer.report.unplaced_parts.empty());
    REQUIRE(released.placer.report.decoupling.has_value());
    CHECK(released.placer.report.decoupling->released);
}

TEST_CASE("The capacitors keep the space at the pins on a crowded board", "[decoupling_placement][placer]") {
    std::vector<Part> parts = {ic("U1", 7, 6, kTwoSupplyPins)};
    for (int i = 1; i <= 4; ++i) parts.push_back(cap("C" + std::to_string(i), "100n", "+3V3"));
    parts.push_back(ic("U2", kOffBoard, 5, {"A", "B", "D", "GND"}));
    const auto res = place(pcb_text(parts, 11, 12), true);
    for (const char* ref : {"C1", "C2", "C3", "C4"}) {
        const auto& row = row_of(res, ref);
        CAPTURE(ref, row.distance_um, row.reason);
        CHECK(row.met);
    }
}

TEST_CASE("The USB-C board meets each limit on the 3.3 V net", "[decoupling_placement][placer]") {
    const auto path = std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures/protection_switch/usb_c.kicad_pcb";
    std::ifstream is(path, std::ios::binary);
    REQUIRE(is.good());
    const std::string text((std::istreambuf_iterator<char>(is)), {});
    const KiCadPcb pcb = read_kicad_pcb(text);
    const PlacementBoard placement = extract_placement_board(pcb);
    PlacerBoard board = build_placer_board_from_placement(placement, pcb);
    const auto facts = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb)).decoupling_facts;
    PlacerOptions options;
    for (auto& part : board.parts) part.locked = !is_capacitor_reference(part.ref);
    withhold_movable_coordinates(board);
    FloorplanSpec fp;
    fp.decoupling = assign_decoupling_capacitors(board, facts, {}, {}, 1000.0);
    // C1 decouples VBIAS. C5 and C6 are on the signals CC1 and CC2.
    std::set<std::string> refs;
    for (const auto& rule : fp.decoupling.rules) refs.insert(rule.cap_ref);
    CHECK(refs == std::set<std::string>{"C1", "C2", "C3", "C4", "C7", "C8"});
    CHECK(rule_of(fp.decoupling, "C1").supply_net == "VBIAS");
    for (std::uint64_t seed : {1, 2, 3}) {
        options.seed = seed;
        const auto res = place_board(board, fp, options);
        REQUIRE(res.ok);
        REQUIRE(res.report.decoupling.has_value());
        for (const auto& row : res.report.decoupling->capacitors) {
            CAPTURE(seed, row.rule.cap_ref, row.distance_um, row.reason);
            if (row.rule.supply_net == "+3V3") CHECK(row.met);
            CHECK(row.met == row.reason.empty());
        }
    }
}

TEST_CASE("The inferred regions do not push a capacitor away from its IC", "[decoupling_placement][place_route_loop]") {
    KiCadPcb pcb = read_kicad_pcb_file((std::filesystem::path(KR_SOURCE_DIR) /
                                        "tests/fixtures/protection_switch/usb_c.kicad_pcb").string());
    for (auto& part : pcb.footprints) part.locked = !is_capacitor_reference(part.reference);
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.place_decoupling = true;
    const auto res = run_place_only(pcb, options);
    REQUIRE(res.ok);
    CHECK(row_of(res, "C1").rule.supply_net == "VBIAS");
    for (const char* ref : {"C2", "C3", "C4", "C8"}) {
        const auto& row = row_of(res, ref);
        CAPTURE(ref, row.distance_um, row.reason);
        CHECK(row.met);
        CHECK(row.distance_um <= row.rule.limit_um);
    }
}

TEST_CASE("The loop reports a released rule after the thermal search", "[decoupling_placement][place_route_loop]") {
    // The capacitors take the space that U3 needs, so the placer uses its result without the rule.
    std::vector<Part> parts = {ic("U1", 5, 6, kTwoSupplyPins)};
    for (int i = 1; i <= 4; ++i) parts.push_back(cap("C" + std::to_string(i), "100n", "+3V3"));
    for (const char* ref : {"U2", "U3"}) parts.push_back(ic(ref, kOffBoard, 5, {"A", "B", "D", "GND"}));
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    options.max_rounds = 1;
    options.place_decoupling = true;
    options.enable_region_inference = false;  // the inference uses the heat, and other blocks can prevent the release
    ThermalPartSpec heat;
    heat.ref = "U1";
    heat.power_w = 0.5;
    options.part_thermal_specs.push_back(heat);
    const auto res = run_place_route_verify_loop(read_kicad_pcb(pcb_text(parts, 13, 14)), options);
    REQUIRE_FALSE(res.rounds.empty());
    REQUIRE(res.rounds.front().decoupling.has_value());
    CHECK(res.rounds.front().decoupling->released);
}

TEST_CASE("The loop uses the rule and reports it for each round", "[decoupling_placement][place_route_loop]") {
    std::vector<Part> parts = {ic("U1", 20, 20, kTwoSupplyPins), ic("U2", 45, 20, {"+3V3", "A", "B", "GND"}),
                               cap("C1", "100n", "+3V3"), cap("C2", "100n", "+3V3"), cap("C3", "100n", "+3V3")};
    const KiCadPcb pcb = read_kicad_pcb(pcb_text(parts));
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    options.max_rounds = 1;
    options.place_decoupling = true;
    // Heat makes the thermal search move the parts after the placer.
    for (const char* ref : {"U1", "C1"}) {
        ThermalPartSpec heat;
        heat.ref = ref;
        heat.power_w = 0.5;
        options.part_thermal_specs.push_back(heat);
    }
    const auto on = run_place_route_verify_loop(pcb, options);
    REQUIRE_FALSE(on.rounds.empty());
    REQUIRE(on.rounds.front().decoupling.has_value());
    CHECK(on.rounds.front().decoupling->capacitors.size() == 3);
    for (const auto& row : on.rounds.front().decoupling->capacitors) {
        CAPTURE(row.rule.cap_ref, row.distance_um, row.reason);
        CHECK(row.met);
    }
    CHECK_THAT(format_place_route_loop_json(on), ContainsSubstring("\"decoupling\":{\"released\":false"));
    options.threads = 4;
    CHECK(run_place_route_verify_loop(pcb, options).final_pcb_text == on.final_pcb_text);

    options.place_decoupling = false;
    const auto off = run_place_route_verify_loop(pcb, options);
    REQUIRE_FALSE(off.rounds.empty());
    CHECK_FALSE(off.rounds.front().decoupling.has_value());
}

TEST_CASE("A crystal and both load capacitors use the oscillator pins", "[item336][placer]") {
    auto crystal = ic("A1", kOffBoard, 5, {"LEFT", "RIGHT"});
    crystal.value = "8MHz";
    crystal.footprint = "Crystal:HC49";
    auto parts = std::vector<Part>{ic("U1", 25, 20, {"LEFT", "RIGHT", "GND", "+3V3"}), crystal,
                                   cap("C1", "12pF", "LEFT"), cap("C2", "15pF", "RIGHT"),
                                   cap("C3", "100nF", "RIGHT")};
    const auto fixture = [&] {
        auto pcb = read_kicad_pcb(pcb_text(parts));
        for (auto& fp : pcb.footprints) {
            if (fp.reference != "U1") continue;
            fp.pads[0].pin_function = "XTAL";
            fp.pads[1].pin_function = "CLKIN/EXTAL";
        }
        return pcb;
    };
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    const auto board = fixture();
    const auto off = run_place_only(board, options);
    REQUIRE(off.ok);
    CHECK_FALSE(off.placer.report.decoupling);
    options.pin_classes = {"crystals"};
    const auto on = run_place_only(board, options);
    INFO(on.error);
    REQUIRE(on.ok);
    REQUIRE(on.kicad_legality.legal);
    REQUIRE(on.placer.report.decoupling);
    const auto& report = *on.placer.report.decoupling;
    REQUIRE(report.critical_parts.size() == 4);
    CHECK(report.critical_parts[0].rule.cap_ref == "A1");
    CHECK(report.critical_parts[1].rule.cap_ref == "A1");
    for (std::size_t i = 0; i < 4; ++i) {
        const auto& row = report.critical_parts[i];
        CHECK(row.rule.ic_ref == "U1");
        CHECK(row.rule.pin == (i % 2 == 0 ? "1" : "2"));
        CHECK(row.rule.limit_source == "assumption");
        CHECK(row.ground_distance_um.has_value() == (i >= 2));
        CHECK(row.met);
    }
    options.threads = 4;
    const auto repeat = run_place_only(board, options);
    CHECK(repeat.placed_pcb_text == on.placed_pcb_text);
    CHECK(repeat.placer.report.to_json() == on.placer.report.to_json());
    std::reverse(parts.begin(), parts.end());
    options.enable_region_inference = false;
    const auto reversed = run_place_only(fixture(), options);
    REQUIRE(reversed.ok);
    REQUIRE(reversed.placer.report.decoupling);
    std::reverse(parts.begin(), parts.end());
    const auto uniform = run_place_only(fixture(), options);
    REQUIRE(uniform.placer.report.decoupling);
    CHECK(reversed.placer.report.decoupling->to_json() == uniform.placer.report.decoupling->to_json());

    auto ib = build_infer_board_from_kicad_pcb(board);
    const auto extra_shape = ib.parts[0].pins[1];
    ib.parts[0].pins.push_back(extra_shape);
    DecouplingPlan duplicate;
    add_critical_pin_rules(duplicate, ib, options.pin_classes, {});
    CHECK(duplicate.rules.size() == 4);
    ib.parts[0].pins.pop_back();
    ib.parts[0].pins[1].pin_function.clear();
    DecouplingPlan none;
    add_critical_pin_rules(none, ib, options.pin_classes, {});
    CHECK(none.rules.empty());
    CHECK_THAT(skip_reason(none.skipped, "A1"), ContainsSubstring("oscillator"));
}

TEST_CASE("An incomplete placement can release the pin rules", "[item336][placer]") {
    std::vector<Part> parts = {ic("U1", 5, 5, kTwoSupplyPins)};
    for (int i = 1; i <= 14; ++i) parts.push_back(cap("C" + std::to_string(i), "100n", "+3V3"));
    const auto board = read_kicad_pcb(pcb_text(parts, 11.5, 10));
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    const auto control = run_place_only(board, options);
    REQUIRE_FALSE(control.placer.report.unplaced_parts.empty());
    options.floorplan.pin_rules.push_back({"C1", "U1", "1"});
    const auto trial = run_place_only(board, options);
    REQUIRE_FALSE(trial.ok);
    REQUIRE(trial.placer.report.decoupling);
    CHECK(trial.placer.report.decoupling->released);
    CHECK(trial.placer.report.decoupling->critical_parts.size() == 1);
    CHECK(trial.placer.report.unplaced_parts == control.placer.report.unplaced_parts);
    CHECK(trial.placed_pcb_text == control.placed_pcb_text);
}

TEST_CASE("A hard violation can release a pin rule even when all parts have positions", "[item336][placer]") {
    const auto board = read_kicad_pcb(pcb_text({ic("U1", 20, 20, kTwoSupplyPins),
                                                cap("R1", "10k", "+3V3", 40),
                                                cap("R2", "10k", "+3V3", 40),
                                                cap("C1", "100n", "+3V3")}));
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    const auto control = run_place_only(board, options);
    REQUIRE_FALSE(control.placer.report.legality.ok);
    REQUIRE(control.placer.report.unplaced_parts.empty());
    options.floorplan.pin_rules.push_back({"C1", "U1", "1", 0.1});
    const auto trial = run_place_only(board, options);
    REQUIRE_FALSE(trial.ok);
    REQUIRE(trial.placer.report.decoupling);
    CHECK(trial.placer.report.decoupling->released);
    REQUIRE(trial.placer.report.decoupling->critical_parts.size() == 1);
    CHECK_THAT(trial.placer.report.decoupling->critical_parts.front().reason, ContainsSubstring("hard constraint"));
    CHECK(trial.placed_pcb_text == control.placed_pcb_text);
}

TEST_CASE("A protection part can use a connector on the other side", "[item336][placer]") {
    auto jack = ic("J1", 20, 20, {"USB_D", "GND"});
    jack.footprint = "Connector:USB_C";
    auto text = pcb_text({jack, cap("D1", "TVS", "USB_D"), cap("D2", "LED", "USB_D")});
    const auto start = text.find("(footprint");
    const auto end = text.find("(footprint", start + 1);
    for (auto pos = start; pos < end; ++pos) {
        if (text.compare(pos, 4, "F.Cu") == 0 || text.compare(pos, 7, "F.CrtYd") == 0) text[pos] = 'B';
    }
    const auto pcb = read_kicad_pcb(text);
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    options.pin_classes = {"protection"};
    const auto res = run_place_only(pcb, options);
    INFO(res.error);
    REQUIRE(res.ok);
    REQUIRE(res.placer.report.decoupling);
    const auto& rows = res.placer.report.decoupling->critical_parts;
    REQUIRE(rows.size() == 1);
    CHECK(rows.front().rule.cap_ref == "D1");
    CHECK(rows.front().rule.ic_ref == "J1");
    CHECK(rows.front().rule.pin == "1");
    CHECK(rows.front().met);
}

TEST_CASE("Termination needs one driver and one receiver", "[item336][region_infer]") {
    for (const bool parallel : {false, true}) {
        const std::string kind = parallel ? "parallel" : "series";
        const std::string sink = parallel ? "TX" : "RX";
        auto resistor = ic("X7", kOffBoard, 5, {"TX", parallel ? "GND" : "RX"});
        resistor.value = "49R9";
        resistor.footprint = "Resistor_SMD:R_0402";
        auto ib = build_infer_board_from_kicad_pcb(read_kicad_pcb(pcb_text({
            ic("U1", 10, 10, {"TX", "GND"}), ic("U2", 30, 10, {"GND", sink}), resistor})));
        ib.parts[0].pins[0].pin_type = "output";
        ib.parts[1].pins[1].pin_type = "input";
        DecouplingPlan plan;
        add_critical_pin_rules(plan, ib, {kind}, {});
        REQUIRE(plan.rules.size() == 1);
        CHECK(plan.rules.front().ic_ref == (parallel ? "U2" : "U1"));
        CHECK(plan.rules.front().pin == (parallel ? "2" : "1"));
        CHECK(plan.rules.front().part_pin == "1");
        for (int i : {0, 1}) {
            auto uncertain = ib;
            const auto idx = static_cast<std::size_t>(i);
            uncertain.parts[idx].pins[idx].pin_type = "bidirectional";
            DecouplingPlan none;
            add_critical_pin_rules(none, uncertain, {kind}, {});
            CHECK(none.rules.empty());
            CHECK_THAT(skip_reason(none.skipped, "X7"), ContainsSubstring("driver or receiver"));
        }
        ib.parts[0].pins[0].pin_type.clear();
        ib.parts[0].pins[0].pin_function = "DOUT";
        ib.parts[1].pins[1].pin_type.clear();
        ib.parts[1].pins[1].pin_function = "DIN";
        std::reverse(ib.parts.begin(), ib.parts.end());
        for (auto& part : ib.parts) std::reverse(part.pins.begin(), part.pins.end());
        DecouplingPlan reversed;
        add_critical_pin_rules(reversed, ib, {kind}, {});
        CHECK(pins(reversed) == pins(plan));
    }
}

TEST_CASE("Both arms of a divider use FB and a fixed part stays fixed", "[item336][placer]") {
    auto top = ic("R1", 50, 20, {"VOUT", "SENSE"});
    top.value = "20k";
    auto pcb = read_kicad_pcb(pcb_text({ic("U1", 20, 20, {"SENSE", "GND", "+5V", "VOUT"}),
                                       top, cap("R2", "10k", "SENSE")}));
    pcb.footprints[0].pads[0].pin_function = "FB";
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::Missing;
    options.pin_classes = {"feedback"};
    const auto result = run_place_only(pcb, options);
    REQUIRE(result.ok);
    REQUIRE(result.placer.report.decoupling);
    const auto& rows = result.placer.report.decoupling->critical_parts;
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].rule.cap_ref == "R1");
    CHECK(rows[0].rule.part_pin == "2");
    CHECK(rows[0].rule.pin == "1");
    CHECK_FALSE(rows[0].met);
    CHECK_THAT(rows[0].reason, ContainsSubstring("fixed"));
    CHECK(rows[1].met);
    for (const auto& part : result.placer.board.parts) {
        if (part.ref == "R1") CHECK(part.pos_um.x == 50000.0);
    }
    const auto json = R"({"schema_version":1,"pin_rules":[{"ref":"R1","remove":true},)"
                      R"({"ref":"R2","target":"U1","pin":"1","limit_mm":3.25}]})";
    REQUIRE(parse_floorplan_json(json, options.floorplan));
    const auto saved = format_floorplan_json(options.floorplan);
    REQUIRE(parse_floorplan_json(saved, options.floorplan));
    CHECK(format_floorplan_json(options.floorplan) == saved);
    const auto manual = run_place_only(pcb, options);
    REQUIRE(manual.placer.report.decoupling);
    const auto& report = *manual.placer.report.decoupling;
    REQUIRE(report.critical_parts.size() == 1);
    CHECK(report.critical_parts.front().rule.limit_um == 3250.0);
    CHECK(report.critical_parts.front().rule.limit_source == "floorplan");
    CHECK_THAT(skip_reason(report.skipped, "R1"), ContainsSubstring("removes"));
    const auto& checks = manual.placer.report.floorplan_rules.rules;
    REQUIRE(checks.size() == 1);
    CHECK_FALSE(checks.front().hard);
    CHECK(checks.front().limit == 3.25);
    CHECK(checks.front().measured.has_value());
    options.floorplan.pin_rules.back().pin = "99";
    const auto missing = run_place_only(pcb, options);
    REQUIRE(missing.placer.report.floorplan_rules.rules.size() == 1);
    CHECK(missing.placer.report.floorplan_rules.rules.front().state == FloorplanRuleState::NotChecked);
    for (const auto* invalid : {"{}", "[1]", "[{}]", R"([{"ref":"X","remove":false}])",
                                R"([{"ref":"R1","target":"R1","pin":"1"}])",
                                R"([{"ref":"R1","target":"U1","pin":"1","limit_mm":0}])",
                                R"([{"ref":"R1","remove":true},{"ref":"R1","remove":true}])"}) {
        CHECK_FALSE(parse_floorplan_json(std::string(R"({"schema_version":1,"pin_rules":)") + invalid + "}",
                                         options.floorplan));
    }
}

TEST_CASE("Pin options require a placement and an explicit value", "[item336][placer]") {
    std::ostringstream out, err;
    for (const auto* flag : {"--place-crystals", "--place-protection", "--place-series",
                             "--place-parallel", "--place-feedback"}) {
        CHECK(run_cli({flag, "yes"}, out, err) == kExitUsage);
        CHECK_THAT(err.str(), ContainsSubstring(std::string(flag) + " must be on or off"));
        CHECK(run_cli({flag, "on"}, out, err) == kExitUsage);
    }
    const auto file = std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures/protection_switch/usb_c.kicad_pcb";
    const std::vector<std::string> args{"--pcb-in", file.string(), "--place", "missing", "--place-only",
                                        "--place-crystals", "on", "--place-crystals", "off",
                                        "--place-protection", "on", "--place-series", "on",
                                        "--place-parallel", "on", "--place-feedback", "on"};
    CHECK(run_cli(args, out, err) == kExitOk);
}

TEST_CASE("Manual pin rules require a unique part and a shared net", "[item336][region_infer]") {
    auto ib = build_infer_board_from_kicad_pcb(read_kicad_pcb(pcb_text({
        ic("U1", 15, 20, {"SIG", "DATA", "GND", "+5V"}), cap("D1", "TVS", "SIG")})));
    DecouplingPlan plan;
    add_critical_pin_rules(plan, ib, {}, {{"D1", "U1", "2"}, {"X", "U1", "1"}});
    CHECK(plan.rules.empty());
    CHECK_THAT(skip_reason(plan.skipped, "D1"), ContainsSubstring("common net"));
    CHECK_THAT(skip_reason(plan.skipped, "X"), ContainsSubstring("unique"));
    auto original = ib.parts.back();
    auto second = original.pins.front();
    second.pad_number = "3";
    ib.parts.back().pins.push_back(second);
    DecouplingPlan ambiguous;
    add_critical_pin_rules(ambiguous, ib, {}, {{"D1", "U1", "1"}});
    CHECK(ambiguous.rules.empty());
    CHECK_THAT(skip_reason(ambiguous.skipped, "D1"), ContainsSubstring("More than one pad"));
    ib.parts[0].footprint_lib_id = "Connector:JST";
    ib.parts.back() = original;
    ib.parts.push_back(original);
    DecouplingPlan repeated;
    add_critical_pin_rules(repeated, ib, {"protection"}, {});
    CHECK(repeated.rules.empty());
    CHECK_THAT(skip_reason(repeated.skipped, "D1"), ContainsSubstring("ambiguous"));
}

TEST_CASE("A placement area keeps the electrical evidence of an amplifier", "[item336][region_infer]") {
    auto amp = ic("IC1", 15, 20, {"OUT", "IN", "GND", "+5V"});
    amp.value = "TL072CD";
    amp.sheet = "/Stage/";
    auto text = pcb_text({amp});
    text.insert(text.rfind(')'), R"(
        (zone (net 0) (net_name "") (layer "F.Cu") (name "Stage")
          (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))
          (placement (enabled yes) (sheetname "/Stage/"))
          (polygon (pts (xy 1 1) (xy 35 1) (xy 35 35) (xy 1 35))))
    )");
    const auto preview = preview_floorplan(read_kicad_pcb(text), {});
    const auto* region = preview.regions.find_region_of_part("IC1");
    REQUIRE(region);
    CHECK(region->source == RegionSource::Floorplan);
    CHECK(region->kind == RegionKind::AnalogRf);
}
