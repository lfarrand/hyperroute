// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 388: make the copper that a datasheet layout asks for, and keep it only if it costs nothing.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "kr/cli.hpp"
#include "kr/layout_copper.hpp"
#include "kr/layout_match.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/routing_plan.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

struct Pad3 {
    std::string number, net;
    double x, y, w = 0.6, h = 0.6;
};
struct Foot {
    std::string ref, value;
    double x, y;
    std::vector<Pad3> pads;
    double hx, hy;
};

Foot two(std::string ref, double x, double y, std::string a, std::string b) {
    return {std::move(ref), "1u", x, y, {{"1", std::move(a), -0.8, 0}, {"2", std::move(b), 0.8, 0}}, 1.3, 0.7};
}

// A linear regulator with a thermal pad. KiCad has y down, so the template has the other sign.
std::vector<Foot> parts() {
    return {{"U1", "LX330PDR", 20, 15,
             {{"1", "VIN", -1.4, -0.95}, {"2", "EN", -1.4, 0.95}, {"3", "VOUT", 1.4, -0.95}, {"4", "SNS", 1.4, 0.95},
              {"5", "GND", 0, 0, 1.6, 1.6}}, 2.0, 1.6},
            two("C1", 16.5, 13, "GND", "VIN"), two("C2", 24.0, 13, "VOUT", "GND"),
            two("R1", 24.0, 17, "SNS", "VOUT"),
            {"J1", "conn", 5, 15, {{"1", "VIN", 0, -4}, {"2", "GND", 0, 0}, {"3", "EN", 0, 4}}, 1.0, 5.0},
            {"J2", "conn", 35, 15, {{"1", "VOUT", 0, -4}, {"2", "GND", 0, 4}}, 1.0, 5.0}};
}

std::string board_text(bool ground_plane = true) {
    std::ostringstream os;
    os << "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
          " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (31 \"F.CrtYd\" user) (25 \"Edge.Cuts\" user))\n"
          " (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill no) (layer \"Edge.Cuts\"))\n"
          " (net 0 \"\")\n";
    std::map<std::string, int> ids;
    for (const Foot& f : parts()) {
        for (const Pad3& p : f.pads) ids.emplace(p.net, static_cast<int>(ids.size()) + 1);
    }
    for (const auto& [name, id] : ids) os << " (net " << id << " \"" << name << "\")\n";
    int serial = 0;
    for (const Foot& f : parts()) {
        os << " (footprint \"T:P\" (locked yes) (layer \"F.Cu\") (uuid \"00000000-0000-0000-0000-" << 100000000000LL + ++serial
           << "\") (at " << f.x << ' ' << f.y << ")\n  (property \"Reference\" \"" << f.ref
           << "\" (at 0 0) (layer \"F.SilkS\"))\n  (property \"Value\" \"" << f.value
           << "\" (at 0 0) (layer \"F.Fab\"))\n  (fp_rect (start " << -f.hx << ' ' << -f.hy << ") (end " << f.hx << ' ' << f.hy
           << ") (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\"))\n";
        for (const Pad3& p : f.pads) {
            os << "  (pad \"" << p.number << "\" smd rect (at " << p.x << ' ' << p.y << ") (size " << p.w << ' ' << p.h
               << ") (layers \"F.Cu\") (net " << ids[p.net] << " \"" << p.net << "\"))\n";
        }
        os << " )\n";
    }
    if (ground_plane) {
        os << " (zone (net " << ids["GND"] << ") (net_name \"GND\") (layer \"B.Cu\") (uuid \"00000000-0000-0000-0000-000000000001\")"
              " (hatch edge 0.5) (connect_pads (clearance 0.2)) (min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))"
              " (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29))))\n";
    }
    os << ")\n";
    return os.str();
}

LayoutCitation cite() { return {4, "", "", "Use \"wide\" traces."}; }

LayoutCopperRule rule(std::string type, std::string node) {
    LayoutCopperRule r;
    r.type = std::move(type);
    r.node = std::move(node);
    r.citations = {cite()};
    return r;
}

LayoutTemplate ldo(std::vector<LayoutCopperRule> copper) {
    LayoutTemplate t;
    t.mpn = "LX330PDR";
    t.provider = "user";
    t.title = "LX330";
    const auto pin = [&](std::string number, std::string name, std::string function, double x, double y) {
        LayoutTemplatePin p;
        p.number = std::move(number);
        p.name = std::move(name);
        p.function = std::move(function);
        p.position_mm = Vec2{x, y};
        p.citation = cite();
        t.pins.push_back(p);
    };
    pin("1", "IN", "supply_in", -1.4, 0.95);
    pin("2", "EN", "enable", -1.4, -0.95);
    pin("3", "OUT", "output", 1.4, 0.95);
    pin("4", "FB", "feedback", 1.4, -0.95);
    pin("EP", "GND", "ground", 0, 0);
    const auto part = [&](std::string id, std::string kind, std::string a, std::string b) {
        LayoutTemplatePart p;
        p.id = p.role = std::move(id);
        p.kind = std::move(kind);
        p.terminals = {{std::move(a), ""}, {std::move(b), ""}};
        p.citations = {cite()};
        t.parts.push_back(p);
    };
    part("input_capacitor", "capacitor", "IN", "GND");
    part("output_capacitor", "capacitor", "OUT", "GND");
    part("feedback_top", "resistor", "OUT", "FB");
    t.copper = std::move(copper);
    return t;
}

struct Run {
    Board board;
    PlacerBoard placed;
    RouterOptions opt;
    RouteResult control, best;
    LayoutPlan plan;
    std::vector<PlannedPlaneZone> zones;
    std::vector<Plane> pours;
    LayoutCopperReport report;
    int trials = 0, kept = 0;

    explicit Run(const LayoutTemplate& t, bool ground_plane = true, int threads = 1) {
        const KiCadPcb pcb = read_kicad_pcb(board_text(ground_plane));
        const PlacementBoard placement = extract_placement_board(pcb);
        placed = build_placer_board_from_placement(placement, pcb);
        plan = build_layout_plan(placed, layout_part_facts(pcb, placement), {t});
        board = build_router_board_from_kicad_pcb(pcb, placement, nullptr, 250, 200, 600, 300);
        pours = zone_pours(pcb, board);
        opt.verify = true;
        opt.threads = threads;
        control = best = route_board(board, opt);
    }

    std::string (*spoil)(RouteResult&) = nullptr;

    void go() {
        RouterOptions trial_opt = opt;
        trial_opt.incremental = -1;
        LayoutCopperHooks hooks;
        hooks.route = [&](const Board& b, const BypassCopper& held, RouteResult& out) {
            ++trials;
            out = route_board(detail::board_with_held(b, held), trial_opt);
            if (spoil) {
                if (auto cause = spoil(out); !cause.empty()) return cause;
            }
            return detail::adopt_held(b, held, out);
        };
        hooks.keep = [&] { ++kept; };
        report = run_layout_copper(board, opt, plan, placed, pours, best, hooks, zones);
    }

    void clean() const {
        CHECK(best.connections == best.connections_routed);
        CHECK(verify_routes(board, best, opt).empty());
    }
};

const LayoutCopperRow& only(const Run& r) {
    REQUIRE(r.report.rows.size() == 1);
    return r.report.rows[0];
}

bool same_copper(const RouteResult& a, const RouteResult& b) {
    if (a.nets.size() != b.nets.size()) return false;
    for (std::size_t n = 0; n < a.nets.size(); ++n) {
        if (a.nets[n].wires.size() != b.nets[n].wires.size() || a.nets[n].vias.size() != b.nets[n].vias.size()) return false;
        for (std::size_t i = 0; i < a.nets[n].wires.size(); ++i) {
            const auto &x = a.nets[n].wires[i].pts, &y = b.nets[n].wires[i].pts;
            if (x.size() != y.size()) return false;
            for (std::size_t k = 0; k < x.size(); ++k) {
                if (x[k].x != y[k].x || x[k].y != y[k].y) return false;
            }
        }
    }
    return true;
}

}  // namespace

TEST_CASE("item388: a path goes from the capacitor to the pin", "[layout_copper]") {
    auto path = rule("path", "IN");
    path.style = "short_wide";
    Run r(ldo({path}));
    r.go();
    const auto& row = only(r);
    INFO(row.reason);
    CHECK(row.outcome == LayoutCopperOutcome::Kept);
    CHECK(row.net == "VIN");
    CHECK(row.paths == 1);
    CHECK(row.length_mm > 0.5);
    CHECK(row.length_mm < 4.0);
    CHECK(*row.width_mm == Approx(0.25));
    CHECK(row.chosen == std::vector<std::string>{"width 0.25 mm from the net class"});
    CHECK(r.kept == 1);
    r.clean();

    path.width_mm = 0.5;
    Run wide(ldo({path}));
    wide.go();
    CHECK(only(wide).outcome == LayoutCopperOutcome::Kept);
    CHECK(only(wide).chosen.empty());
    const int vin = wide.board.net_index("VIN");
    const auto& wires = wide.best.nets[static_cast<std::size_t>(vin)].wires;
    CHECK(std::any_of(wires.begin(), wires.end(), [](const RoutedWire& w) { return w.width == Approx(500.0); }));
    wide.clean();
}

TEST_CASE("item388: a sense path joins the feedback resistor to the capacitor", "[layout_copper]") {
    // The IC has a pad on this net, so the path starts there.
    auto sense = rule("path", "OUT");
    sense.style = "kelvin";
    Run r(ldo({sense}));
    r.go();
    CHECK(only(r).outcome == LayoutCopperOutcome::Kept);
    CHECK(only(r).paths == 1);

    // Without a pad on the IC, the resistor is the sense point.
    LayoutTemplate t = ldo({sense});
    t.parts[1].terminals[0].node = t.parts[2].terminals[0].node = t.copper[0].node = "RAIL";
    Run s(t);
    s.plan.matches[0].nets["RAIL"] = "VOUT";
    for (auto& p : s.placed.parts) {
        if (p.ref == "U1") p.pins[2].net_name = "";
    }
    for (auto& p : s.board.pads) {
        if (p.ref == "U1" && p.pin == "3") p.net = -1;
    }
    auto& pads = s.board.nets[static_cast<std::size_t>(s.board.net_index("VOUT"))].pads;
    std::erase_if(pads, [&](int p) { return s.board.pads[static_cast<std::size_t>(p)].net < 0; });
    s.plan.matches[0].parts[1].ref = "C2";
    s.plan.matches[0].parts[2].ref = "R1";
    s.control = s.best = route_board(s.board, s.opt);
    s.go();
    INFO(only(s).reason);
    CHECK(only(s).outcome == LayoutCopperOutcome::Kept);
    CHECK(only(s).length_mm > 2.0);
}

TEST_CASE("item388: thermal vias need a pour below them", "[layout_copper]") {
    auto vias = rule("thermal_vias", "GND");
    vias.where = "under_pad";
    SECTION("the count and the pitch come from the board if the source has none") {
        Run r(ldo({vias}));
        r.go();
        const auto& row = only(r);
        INFO(row.reason);
        CHECK(row.outcome == LayoutCopperOutcome::Kept);
        CHECK(row.vias == 4);
        CHECK_THAT(r.report.to_json(), ContainsSubstring(R"("requested_vias":null,"omitted_vias":[])"));
        CHECK(row.chosen == std::vector<std::string>{"drill 0.3 mm from the net class", "pitch 0.8 mm from the clearance rules", "count 4"});
        const auto& all = r.best.nets[static_cast<std::size_t>(r.board.net_index("GND"))].vias;
        CHECK(std::count_if(all.begin(), all.end(), [](const RoutedVia& v) {
                  return std::abs(v.pos.x - 20000.0) <= 500.0 && std::abs(v.pos.y + 15000.0) <= 500.0;
              }) == 4);
        r.clean();
    }
    SECTION("the values of the source") {
        vias.count = 2;
        vias.pitch_mm = 1.0;
        vias.drill_mm = 0.3;
        Run r(ldo({vias}));
        r.go();
        CHECK(only(r).vias == 2);
        CHECK(only(r).chosen.empty());
        vias.drill_mm = 0.2;
        Run other(ldo({vias}));
        other.go();
        CHECK(only(other).outcome == LayoutCopperOutcome::NotPossible);
        CHECK_THAT(only(other).reason, ContainsSubstring("no via with a drill of 0.2 mm"));
    }
    SECTION("no pour") {
        Run r(ldo({vias}), false);
        r.go();
        CHECK(only(r).outcome == LayoutCopperOutcome::NotPossible);
        CHECK_THAT(only(r).reason, ContainsSubstring("no pour on a different layer"));
        CHECK(r.trials == 0);
        CHECK(same_copper(r.best, r.control));
        // A pour on the layer of the pad does not help.
        Run same(ldo({vias}));
        REQUIRE(same.pours.size() == 1);
        same.pours[0].layer = 0;
        same.go();
        CHECK(only(same).outcome == LayoutCopperOutcome::NotPossible);
    }
    SECTION("beside the capacitors") {
        vias.where = "at_parts";
        Run r(ldo({vias}));
        r.go();
        INFO(only(r).reason);
        CHECK(only(r).outcome == LayoutCopperOutcome::Kept);
        CHECK(only(r).vias == 2);
        r.clean();
    }
    SECTION("beside the thermal pad") {
        vias.where = "around";
        Run r(ldo({vias}));
        r.go();
        INFO(only(r).reason);
        CHECK(only(r).outcome == LayoutCopperOutcome::Kept);
        CHECK(only(r).vias >= 1);
        CHECK(only(r).vias <= 4);
        r.clean();
    }
    SECTION("at the positions of the source") {
        vias.where = "positions";
        vias.positions_mm = {{-0.4, 0.4}, {0.4, -0.4}};
        Run r(ldo({vias}));
        r.go();
        CHECK(only(r).outcome == LayoutCopperOutcome::Kept);
        CHECK(only(r).vias == 2);
        CHECK(only(r).reason.empty());
        CHECK_THAT(r.report.to_json(), ContainsSubstring(R"("requested_vias":2,"omitted_vias":[])"));
        r.clean();
    }
}

TEST_CASE("item388: report only retained thermal vias and explain omissions", "[layout_copper][entry194]") {
    auto v = rule("thermal_vias", "GND");
    v.where = "under_pad";
    v.pitch_mm = 0.8;
    v.drill_mm = 0.3;
    v.count = 4;
    const auto check = [](const Run& r, int requested, int actual) {
        CHECK(only(r).vias == actual);
        const auto json = r.report.to_json();
        CHECK_THAT(json, ContainsSubstring(R"("requested_vias":)" + std::to_string(requested)));
        CHECK_THAT(json, ContainsSubstring(R"("vias":)" + std::to_string(actual)));
        CHECK_THAT(layout_copper_messages(r.report),
                   ContainsSubstring(std::to_string(actual) + " of " + std::to_string(requested) + " vias"));
    };
    SECTION("complete array") {
        Run r(ldo({v}));
        r.go();
        CHECK(only(r).outcome == LayoutCopperOutcome::Kept);
        CHECK(only(r).reason.empty());
        check(r, 4, 4);
        r.clean();
    }
    SECTION("only four positions fit on the pad") {
        v.count = 9;
        Run r(ldo({v}));
        r.go();
        CHECK(only(r).outcome == LayoutCopperOutcome::Kept);
        CHECK_THAT(only(r).reason, ContainsSubstring("fit"));
        check(r, 9, 4);
        r.clean();
    }
    SECTION("no pour") {
        Run r(ldo({v}), false);
        r.go();
        CHECK(only(r).outcome == LayoutCopperOutcome::NotPossible);
        CHECK_THAT(only(r).reason, ContainsSubstring("no pour"));
        check(r, 4, 0);
        CHECK(same_copper(r.best, r.control));
    }
    SECTION("the pitch and the requested count exclude separate positions") {
        v.where = "positions";
        v.count = 2;
        v.positions_mm = {{-0.4, 0.4}, {-0.3, 0.4}, {0.4, -0.4}, {0.4, 0.4}};
        Run r(ldo({v}));
        r.go();
        check(r, 2, 2);
        CHECK_THAT(r.report.to_json(), ContainsSubstring("less than the via pitch"));
        CHECK_THAT(layout_copper_messages(r.report), ContainsSubstring("the requested count was reached"));
        r.clean();
    }
    SECTION("no explicit position has a pour") {
        v.where = "positions";
        v.count.reset();
        v.positions_mm = {{0, 0}};
        Run r(ldo({v}), false);
        r.go();
        check(r, 1, 0);
        CHECK(only(r).outcome == LayoutCopperOutcome::NotPossible);
        CHECK_THAT(r.report.to_json(), ContainsSubstring(R"("position_mm":[0,0],"reason":"no pour)"));
        CHECK_THAT(layout_copper_messages(r.report), ContainsSubstring("(0, 0) mm, no pour"));
    }
    SECTION("explicit positions in the template frame") {
        v.where = "positions";
        v.count.reset();
        v.positions_mm = {{-0.4, 0.4}, {0.4, -0.4}, {1.4, 0.95}};
        Run r(ldo({v}));
        bool rejected = false;
        SECTION("last position on the output pad") {}
        SECTION("failed trial rolls back the other two positions") {
            rejected = true;
            r.spoil = [](RouteResult&) { return std::string("test cause"); };
        }
        r.go();
        CHECK(only(r).outcome == (rejected ? LayoutCopperOutcome::Rejected : LayoutCopperOutcome::Kept));
        check(r, 3, rejected ? 0 : 2);
        CHECK_FALSE(only(r).reason.empty());
        const auto json = r.report.to_json();
        const auto message = layout_copper_messages(r.report);
        CHECK_THAT(json, ContainsSubstring(R"("position_mm":[1.4,0.95])"));
        CHECK_THAT(message, ContainsSubstring("(1.4, 0.95) mm"));
        CHECK_THAT(json, ContainsSubstring("violation"));
        CHECK_THAT(message, ContainsSubstring("violation"));
        CHECK_THAT(message, ContainsSubstring("VOUT"));
        CHECK((json.find("[-0.4,0.4]") != std::string::npos) == rejected);
        CHECK((json.find("[0.4,-0.4]") != std::string::npos) == rejected);
        if (rejected) {
            CHECK_THAT(message, ContainsSubstring("test cause"));
            CHECK(same_copper(r.best, r.control));
        }
        r.clean();
    }
}

TEST_CASE("item388: a pour and a keepout need an outline from the source", "[layout_copper]") {
    auto pour = rule("pour", "GND");
    auto keepout = rule("keepout", "");
    keepout.blocks = {"tracks", "vias"};
    Run none(ldo({pour, keepout}));
    none.go();
    CHECK(none.trials == 0);
    for (const auto& row : none.report.rows) {
        CHECK(row.outcome == LayoutCopperOutcome::NotGiven);
        CHECK_THAT(row.reason, ContainsSubstring("no outline"));
    }

    pour.polygon_mm = {{-2, -4}, {2, -4}, {2, 1}, {-2, 1}};
    Run no_layer(ldo({pour}));
    no_layer.go();
    CHECK_THAT(only(no_layer).reason, ContainsSubstring("no layer"));
    pour.layer = "inner";
    Run inner(ldo({pour}));
    inner.go();
    CHECK(only(inner).outcome == LayoutCopperOutcome::NotPossible);
    CHECK_THAT(only(inner).reason, ContainsSubstring("no inner layer"));
    pour.layer = "same";
    Run same(ldo({pour}));
    const auto planes = same.board.planes.size();
    same.go();
    INFO(only(same).reason);
    CHECK(only(same).outcome == LayoutCopperOutcome::Kept);
    CHECK(same.board.planes.size() == planes + 1);
    REQUIRE(same.zones.size() == 1);
    CHECK(same.zones[0].layer_name == "F.Cu");
    CHECK(same.zones[0].net_name == "GND");
    CHECK(same.zones[0].connect_pads_mode == "yes");
    CHECK(same.zones[0].outline_dsn[0].x == Approx(18000.0));
    CHECK(same.zones[0].outline_dsn[0].y == Approx(-19000.0));
    pour.layer = "opposite";
    Run back(ldo({pour}));
    back.go();
    CHECK(back.zones.at(0).layer_name == "B.Cu");
    auto unnamed = pour;
    unnamed.node.clear();
    Run no_net(ldo({unnamed}));
    no_net.go();
    CHECK_THAT(only(no_net).reason, ContainsSubstring("no net"));

    keepout.polygon_mm = {{-0.5, 2.5}, {0.5, 2.5}, {0.5, 4.5}, {-0.5, 4.5}};
    Run area(ldo({keepout}));
    area.go();
    INFO(only(area).reason);
    CHECK(only(area).outcome == LayoutCopperOutcome::Kept);
    CHECK(area.board.keepouts.size() >= 2);
    area.clean();
    keepout.blocks = {"parts"};
    keepout.polygon_mm = {{-5, 1}, {5, 1}, {5, 4}, {-5, 4}};
    Run crowded(ldo({keepout}));
    crowded.go();
    CHECK(only(crowded).outcome == LayoutCopperOutcome::Measured);
    CHECK(only(crowded).reason == "parts in the area: C1, C2");
}

TEST_CASE("item388: a separation is measured on the final copper", "[layout_copper]") {
    auto gap = rule("separation", "OUT");
    gap.from_node = "IN";
    Run r(ldo({gap}));
    r.go();
    CHECK(only(r).outcome == LayoutCopperOutcome::Measured);
    REQUIRE(only(r).measured_mm);
    CHECK(*only(r).measured_mm > 0.2);
    CHECK_FALSE(only(r).limit_mm);
    CHECK_THAT(only(r).reason, ContainsSubstring("the source gives no distance"));
    CHECK(r.trials == 0);
    const double d = *only(r).measured_mm;
    gap.min_mm = d + 0.1;
    Run far(ldo({gap}));
    far.go();
    CHECK_THAT(only(far).reason, ContainsSubstring("less than the source asks"));
    gap.min_mm = d - 0.1;
    Run near(ldo({gap}));
    near.go();
    CHECK(only(near).reason.empty());
    // Tracks on a different layer have no distance to these. Vias and the fixed copper of the board count.
    const auto net = [&](Run& x, const char* name) { return static_cast<std::size_t>(x.board.net_index(name)); };
    Run below(ldo({gap}));
    for (RoutedWire w : below.best.nets[net(below, "VOUT")].wires) {
        w.layer = 1;
        below.best.nets[net(below, "VIN")].wires.push_back(w);
    }
    below.go();
    CHECK(*only(below).measured_mm == Approx(d));
    const Vec2 near_out = below.best.nets[net(below, "VOUT")].wires.at(0).pts.at(0) + Vec2{0.0, 300.0};
    const int vin = below.board.net_index("VIN");
    Run fixed_wire(ldo({gap}));
    fixed_wire.board.fixed_wires.push_back({vin, 0, 100.0, {near_out, near_out + Vec2{0.0, 500.0}}, true});
    fixed_wire.go();
    CHECK(*only(fixed_wire).measured_mm < 0.2);
    fixed_wire.best.fixed_wire_removed.assign(fixed_wire.board.fixed_wires.size(), true);
    fixed_wire.go();
    CHECK(*only(fixed_wire).measured_mm == Approx(d));
    Run fixed_via(ldo({gap}));
    FixedVia via;
    via.net = vin;
    via.padstack = 0;
    via.pos = near_out;
    fixed_via.board.fixed_vias.push_back(via);
    fixed_via.go();
    CHECK(*only(fixed_via).measured_mm < 0.2);
    gap.from_node = "XX";
    Run unknown(ldo({gap}));
    unknown.go();
    CHECK(only(unknown).outcome == LayoutCopperOutcome::NotPossible);
}

TEST_CASE("item388: a trial that is worse than the control changes nothing", "[layout_copper]") {
    auto path = rule("path", "IN");
    path.style = "short";
    auto vias = rule("thermal_vias", "GND");
    vias.where = "under_pad";
    SECTION("the route fails") {
        Run r(ldo({path, vias}));
        r.spoil = [](RouteResult&) { return std::string("test cause"); };
        r.go();
        CHECK(r.trials == 3);  // the two rules together, then each rule alone
        CHECK(r.kept == 0);
        for (const auto& row : r.report.rows) {
            CHECK(row.outcome == LayoutCopperOutcome::Rejected);
            CHECK(row.reason == "test cause");
        }
        CHECK(same_copper(r.best, r.control));
        CHECK(r.zones.empty());
    }
    SECTION("a connection is lost") {
        Run r(ldo({path}));
        r.spoil = [](RouteResult& out) {
            for (auto& n : out.nets) n.wires.clear();
            return std::string();
        };
        r.go();
        CHECK(only(r).outcome == LayoutCopperOutcome::Rejected);
        CHECK_THAT(only(r).reason, ContainsSubstring("loses the connection"));
        CHECK(same_copper(r.best, r.control));
    }
    SECTION("copper that only overlaps a pad is not a connection in KiCad") {
        Run r(ldo({path}));
        // Move the end of each track at C2-1 to a point beside the pad. The width still touches the pad.
        r.spoil = [](RouteResult& out) {
            for (auto& n : out.nets) {
                for (auto& w : n.wires) {
                    for (Vec2* p : {&w.pts.front(), &w.pts.back()}) {
                        if (std::abs(p->x - 23200.0) <= 300.0 && std::abs(p->y + 13000.0) <= 300.0) *p = {23200.0, -13310.0};
                    }
                }
            }
            return std::string();
        };
        r.go();
        CHECK(only(r).outcome == LayoutCopperOutcome::Rejected);
        CHECK_THAT(only(r).reason, ContainsSubstring("KiCad does not join") && ContainsSubstring("C2-1") && ContainsSubstring("only overlaps"));
        CHECK(same_copper(r.best, r.control));
    }
    SECTION("one good rule stays if a different one fails") {
        static int calls;
        calls = 0;
        Run r(ldo({path, vias}));
        r.spoil = [](RouteResult&) { return ++calls < 3 ? std::string("first two") : std::string(); };
        r.go();
        CHECK(r.report.rows[0].outcome == LayoutCopperOutcome::Rejected);
        CHECK(r.report.rows[1].outcome == LayoutCopperOutcome::Kept);
        r.clean();
    }
    SECTION("the control stopped early") {
        Run r(ldo({path}));
        r.best.stopped_early = true;
        r.go();
        CHECK(only(r).reason == "the control stopped early");
        CHECK(r.trials == 0);
    }
}

TEST_CASE("item388: unknown nets and frames give a reason", "[layout_copper]") {
    auto path = rule("path", "ZZ");
    path.style = "short";
    auto vias = rule("thermal_vias", "GND");
    vias.where = "positions";
    vias.positions_mm = {{0, 0}};
    Run r(ldo({path, vias}));
    r.plan.matches[0].frame.reset();
    r.go();
    CHECK(r.report.rows[0].reason == "the net of ZZ is not known");
    CHECK_THAT(r.report.rows[1].reason, ContainsSubstring("do not agree with the footprint"));
    CHECK(r.trials == 0);

    auto alone = rule("path", "EN");
    alone.style = "short";
    Run e(ldo({alone}));
    e.go();
    CHECK_THAT(only(e).reason, ContainsSubstring("no two pads"));
}

TEST_CASE("item388: the copper report", "[layout_copper]") {
    LayoutCopperRow row;
    row.ic_ref = "U1";
    row.rule = 2;
    row.type = "path";
    row.node = "IN";
    row.net = "VIN";
    row.outcome = LayoutCopperOutcome::Kept;
    row.chosen = {"width 0.25 mm"};
    row.paths = 1;
    row.length_mm = 1.23456;
    row.width_mm = 0.25;
    row.citations = {cite()};
    const LayoutCopperReport report{{row}};
    CHECK(report.to_json() ==
          R"([{"ic":"U1","rule":2,"type":"path","node":"IN","net":"VIN","outcome":"kept","reason":"","chosen_by_hyperroute":["width 0.25 mm"],"paths":1,"vias":0,"length_mm":1.2346,"width_mm":0.25,"measured_mm":null,"limit_mm":null,"citations":[{"page":4,"figure":"","text":"Use \"wide\" traces."}]}])");
    CHECK(layout_copper_messages(report) == "datasheet copper U1: path IN: kept\n");
    CHECK(layout_copper_outcome_name(LayoutCopperOutcome::NotPossible) == std::string("not_possible"));
}

TEST_CASE("item388: preserve the clearance of a fiducial away from the IC", "[layout_copper]") {
    std::string text = board_text();
    text.insert(text.rfind(')'), R"((footprint "T:Fiducial" (locked yes) (layer "F.Cu") (at 8 8)
        (property "Reference" "FID1" (at 0 0) (layer "F.SilkS"))
        (pad "~" smd circle (at 0 0) (size 0.5 0.5) (layers "F.Cu" "F.Mask") (clearance 0.25))))");
    const auto pcb = read_kicad_pcb(text);
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.max_rounds = 1;
    const auto plain = run_place_route_verify_loop(pcb, options);
    REQUIRE_FALSE(plain.final_router_board.pads.empty());
    // Item 1107: native routing always preserves custom pad clearances on unnetted fiducials.
    REQUIRE(plain.final_router_board.pad_clearances.size() == 1);
    CHECK(plain.final_router_board.pad_clearances.front().floor == 250.0);
    CHECK(plain.final_router_board.pad_clearances.front().net == -1);
    options.layout_templates = {ldo({})};
    const auto placed = run_place_route_verify_loop(pcb, options);
    const auto& floors = placed.final_router_board.pad_clearances;
    REQUIRE(floors.size() == 1);
    CHECK(floors.front().floor == 250.0);
    CHECK(floors.front().net == -1);
    REQUIRE(floors.front().copper.size() == 1);
    CHECK(floors.front().copper.front().layer == 0);

    // Unlock C1 and add a template placement putting C1 inside FID1's enlarged clearance zone;
    // the layout trial then routes fewer connections than the free control and releases cleanly.
    const auto c1_pos = text.find("(at 16.5 13)");
    REQUIRE(c1_pos != std::string::npos);
    const auto c1_lock = text.rfind("(locked yes) ", c1_pos);
    REQUIRE(c1_lock != std::string::npos);
    text.erase(c1_lock, std::string("(locked yes) ").size());
    const auto at = text.find("(clearance 0.25)");
    REQUIRE(at != std::string::npos);
    text.replace(at, std::string("(clearance 0.25)").size(), "(clearance 4.5)");
    auto trapped = ldo({});
    trapped.parts[0].position_mm = Vec2{-10.0, 5.0};  // (10, 10) in KiCad Y-down: inside FID1(8, 8) 4.5 mm halo
    trapped.parts[0].angle_deg = 0.0;
    options.layout_templates = {trapped};
    const auto blocked = read_kicad_pcb(text);
    const auto fallback = run_place_route_verify_loop(blocked, options);
    options.layout_templates.reset();
    const auto control = run_place_route_verify_loop(blocked, options);
    const auto& last = fallback.rounds.back();
    REQUIRE(last.layout);
    CHECK(last.layout->released);
    CHECK_THAT(last.layout->release_reason, ContainsSubstring("the control routed"));
    CHECK_THAT(format_place_route_loop_json(fallback), ContainsSubstring("\"release_reason\""));
    CHECK_THAT(layout_placement_messages(*last.layout), ContainsSubstring("the layout trial routed"));
    CHECK_FALSE(last.layout_copper);
    CHECK(last.connections_routed == control.rounds.back().connections_routed);
    CHECK_FALSE(fallback.final_pcb_text.empty());
    CHECK(fallback.final_pcb_text == control.final_pcb_text);
}

TEST_CASE("item388: the loop writes the layout, the copper and the report", "[layout_copper]") {
    auto path = rule("path", "IN");
    path.style = "short_wide";
    auto pour = rule("pour", "GND");
    pour.layer = "same";
    pour.polygon_mm = {{-2, -4}, {2, -4}, {2, 1}, {-2, 1}};
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.max_rounds = 1;
    options.threads = 1;
    const KiCadPcb pcb = read_kicad_pcb(board_text());
    const auto plain = run_place_route_verify_loop(pcb, options);
    CHECK_FALSE(plain.rounds.at(0).layout);
    CHECK_FALSE(plain.rounds.at(0).layout_copper);
    CHECK_THAT(format_place_route_loop_json(plain), !ContainsSubstring("datasheet_"));

    options.layout_templates = {ldo({path, pour})};
    const auto one = run_place_route_verify_loop(pcb, options);
    REQUIRE(one.rounds.at(0).layout_copper);
    CHECK(one.rounds[0].layout->matches.at(0).state == LayoutMatchState::Matched);
    for (const auto& row : one.rounds[0].layout_copper->rows) {
        INFO(row.type << ": " << row.reason);
        CHECK(row.outcome == LayoutCopperOutcome::Kept);
    }
    CHECK_THAT(one.final_pcb_text, ContainsSubstring("hyperroute_layout_U1_GND"));
    // The zone of the input stays.
    CHECK_THAT(one.final_pcb_text, ContainsSubstring("00000000-0000-0000-0000-000000000001"));
    CHECK_THAT(format_place_route_loop_json(one), ContainsSubstring("\"datasheet_layout\":{") && ContainsSubstring("\"datasheet_copper\":[{"));

    // Two fixed parts overlap, so the placement has a finding. The copper is still possible.
    std::string crowded = board_text();
    const auto j1 = crowded.find("(at 5 15)");
    REQUIRE(j1 != std::string::npos);
    std::string copy = crowded;
    copy.replace(j1, 9, "(at 34 15)");
    const auto finding = run_place_route_verify_loop(read_kicad_pcb(copy), options);
    CHECK_FALSE(finding.rounds.at(0).placement_legal);
    REQUIRE(finding.rounds[0].layout_copper);
    CHECK(finding.rounds[0].layout_copper->rows.size() == 2);

    options.threads = 4;
    const auto four = run_place_route_verify_loop(pcb, options);
    CHECK(four.final_pcb_text == one.final_pcb_text);

    // The capacitor rule of item 328 does not move a capacitor of the datasheet.
    options.place_decoupling = true;
    const auto both = run_place_route_verify_loop(pcb, options);
    REQUIRE(both.rounds[0].decoupling);
    CHECK(both.rounds[0].decoupling->capacitors.empty());
    CHECK(both.rounds[0].decoupling->skipped.size() == 2);
    CHECK_THAT(both.rounds[0].decoupling->skipped.at(0).reason, ContainsSubstring("the datasheet layout of U1 has the capacitor"));
}

TEST_CASE("item388: the command line reads the templates and writes the result", "[layout_copper][cli]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "kr_item388_cli";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const auto write = [&](const std::string& name, const std::string& text) {
        std::ofstream(dir / name, std::ios::binary) << text;
        return (dir / name).string();
    };
    const auto read = [&](const std::string& name) {
        std::ifstream in(dir / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    std::string err;
    const auto run = [&](std::vector<std::string> args) {
        std::ostringstream o, e;
        const int code = run_cli(args, o, e);
        err = e.str();
        return code;
    };
    const std::string board = write("board.kicad_pcb", board_text());
    const std::string cite_json = R"({"page":4,"section":"","figure":"","text":"t"})";
    const auto pin = [&](const std::string& n, const std::string& name, const std::string& f) {
        return R"({"number":")" + n + R"(","name":")" + name + R"(","function":")" + f + R"(","citation":)" + cite_json + "}";
    };
    const std::string templates = write("t.json",
        R"({"kind":"hyperroute_layout_templates","schema_version":1,"templates":[{"mpn":"LX330PDR","package":"","device_kind":"linear_regulator",
        "provider":"user","reviewed":true,"extractor_version":1,"unknown":[],"document":{"file":"lx.pdf","title":"","revision":"","sha256":"","source_url":""},
        "pins":[)" + pin("1", "IN", "supply_in") + "," + pin("2", "EN", "enable") + "," + pin("3", "OUT", "output") + "," +
        pin("4", "FB", "feedback") + "," + pin("EP", "GND", "ground") + R"(],
        "parts":[{"id":"cin","kind":"capacitor","role":"input_capacitor","topology_basis":"user","near_pins":[],"terminals":[{"node":"IN"},{"node":"GND"}],"citations":[)" +
        cite_json + R"(]}],"copper":[{"type":"path","node":"IN","style":"short","citations":[)" + cite_json + "]}]}]}");
    const std::string report = (dir / "r.json").string(), out = (dir / "o.kicad_pcb").string();

    CHECK(run({"--pcb-in", board, "--place", "all", "--layout-templates"}) == kExitUsage);
    CHECK_THAT(err, ContainsSubstring("--layout-templates needs a JSON file path"));
    CHECK(run({"--pcb-in", board, "--layout-templates", templates}) == kExitUsage);
    CHECK_THAT(err, ContainsSubstring("--layout-templates requires --place"));
    CHECK(run({"--pcb-in", board, "--place", "all", "--place-only", "--layout-templates", (dir / "none.json").string()}) == kExitError);
    CHECK_THAT(err, ContainsSubstring("none.json"));
    CHECK(run({"--pcb-in", board, "--place", "all", "--place-only", "--layout-templates", write("bad.json", "{}")}) == kExitUsage);
    CHECK_THAT(err, ContainsSubstring("'kind' is missing"));
    // An output must not replace the template file.
    CHECK(run({"--pcb-in", board, "--place", "all", "--place-only", "--layout-templates", templates, "--place-report", templates}) != kExitOk);
    CHECK_THAT(read("t.json"), ContainsSubstring("LX330PDR"));

    CHECK(run({"--pcb-in", board, "--place", "all", "--place-only", "--layout-templates", templates, "--pcb-out", out,
               "--place-report", report}) == kExitOk);
    CHECK_THAT(err, ContainsSubstring("datasheet layout U1: matched, LX330PDR, 1 of 1 parts"));
    CHECK_THAT(read("r.json"), ContainsSubstring("\"datasheet_layout\": {"));

    (void)run({"--pcb-in", board, "--place", "all", "--place-rounds", "1", "--layout-templates", templates, "--pcb-out", out,
               "--place-report", report});
    CHECK_THAT(err, ContainsSubstring("datasheet copper U1: path IN: kept"));
    CHECK_THAT(read("r.json"), ContainsSubstring("\"datasheet_copper\":["));

    // If the placer stops during validation (for example, an invalid outline on PlacerBoard),
    // the layout report records the stop reason and formats it for stderr and JSON.
    {
        const KiCadPcb pcb = read_kicad_pcb(board_text());
        const PlacementBoard pb = extract_placement_board(pcb);
        PlacerBoard bad_pb = build_placer_board_from_placement(pb, pcb);
        FloorplanSpec fp;
        fp.layout = build_layout_plan(bad_pb, layout_part_facts(pcb, pb), {ldo({})});
        REQUIRE(fp.layout.enabled);
        bad_pb.outline_um.clear();
        PlacerOptions popt;
        popt.mode = PlacerMode::All;
        const PlacerResult pres = place_board(bad_pb, fp, popt);
        CHECK_FALSE(pres.ok);
        REQUIRE(pres.report.layout.has_value());
        CHECK_THAT(layout_placement_messages(*pres.report.layout),
                   ContainsSubstring("datasheet layout U1: matched, LX330PDR") &&
                       ContainsSubstring("datasheet layout: not used, because the placer stopped: board outline must have at least 3 finite vertices with positive area"));
        CHECK_THAT(pres.report.to_json(),
                   ContainsSubstring("\"stopped\":\"board outline must have at least 3 finite vertices with positive area\""));
    }

    // The limit of the source is possible, but not with the gap rule of the board (item 332).
    std::string free_text = board_text();
    const auto at = free_text.find("(at 16.5 13)");
    REQUIRE(at != std::string::npos);
    free_text.replace(at, 12, "(at 60 13)");
    free_text.erase(free_text.rfind("(locked yes) ", at), 13);
    const std::string free_board = write("free.kicad_pcb", free_text);
    std::string limited = read("t.json");
    limited.insert(limited.find("\"near_pins\""), "\"max_distance_mm\":2.8,");
    const std::string near = write("near.json", limited);
    const std::vector<std::string> args = {"--pcb-in", free_board, "--place", "missing", "--place-only", "--place-grid-um", "100",
                                           "--layout-templates", near, "--place-report", report};
    CHECK(run(args) == kExitOk);
    CHECK_THAT(read("r.json"), ContainsSubstring("\"limit_mm\":2.8,\"met\":true"));
    write("free.kicad_dru", "(version 1)\n(rule far (constraint courtyard_clearance (min 2mm)))\n");
    (void)run(args);  // the fixed parts are already nearer to the IC than this rule permits
    CHECK_THAT(read("r.json"), ContainsSubstring("\"met\":false"));
    CHECK_THAT(err, ContainsSubstring("C1: not as the source asks. a gap rule of the board keeps the part outside the limit"));
    fs::remove_all(dir);
}
