// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 358: each part of the program that measures from drill to drill uses the larger distance for
// two different nets, and the smaller distance for one net.
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/conflict_sat.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/escape_lanes.hpp"
#include "kr/gpu_bga_escape.hpp"
#include "kr/gpu_mis.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "kr/power_planes.hpp"
#include "obstacles.hpp"
#include "pour_cost.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr double kVia = 600, kDrill = 300, kPadHole = 400;  // two diameters and the radius of a pad hole

// The gap is correct for one net and too small for two nets. In the second set the gap is larger than all
// other distances, so a search area that is too small finds nothing.
struct Holes {
    double same, other, gap;
};
const std::vector<Holes> kHoles = {{600, 800, 700}, {200, 1600, 1500}};
// This set also shows a search area that is too small in an index with large cells.
const std::vector<Holes> kLargeHoles = {kHoles[0], kHoles[1], {200, 4600, 4500}};

Board empty_board(int layers) {
    Board b;
    b.default_width = 200;
    b.default_clearance = 200;
    for (int l = 0; l < layers; ++l) b.layers.push_back({krtest::layer_name(l, layers), true});
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, 12000}, {0, 12000}}};
    ViaPadstack via;
    via.name = "Via[0-" + std::to_string(layers - 1) + "]_600:300_um";
    via.diameter = kVia;
    via.drill = kDrill;
    via.bot = layers - 1;
    b.vias.push_back(via);
    for (const char* name : {"A", "B"}) {
        Net net;
        net.name = name;
        net.width = net.min_width = 200;
        net.clearance = 200;
        net.via = 0;
        b.nets.push_back(net);
    }
    return b;
}

// The via of the board becomes a blind via between the first two layers.
void make_blind(ViaPadstack& via) {
    via.name = "Via[0-1]_600:300_um";
    via.kind = ViaKind::Blind;
    via.layer_from = via.top = 0;
    via.layer_to = via.bot = 1;
}

RouterOptions options(const Holes& h, double margin = 0) {
    RouterOptions o;
    o.clearance_margin_um = margin;
    o.routed_margin_um = 0;
    o.hole_clearance_um = 150;
    o.hole_to_hole_um = h.same;
    o.hole_to_hole_other_net_um = h.other;
    o.grid_um = 100;
    o.threads = 1;
    return o;
}

void add_pad(Board& b, int net, const std::string& ref, int layer, Vec2 at) {
    Pad p;
    p.ref = ref;
    p.pin = "1";
    p.net = net;
    p.pos = at;
    p.copper.push_back({layer, Shape::circle(at, 200)});
    b.nets[static_cast<std::size_t>(net)].pads.push_back(static_cast<int>(b.pads.size()));
    b.pads.push_back(p);
}

// A pad hole without copper. The gap goes from the wall of a via hole at `via` in the direction (0, -1).
void add_pad_hole(Board& b, int net, Vec2 via, double gap) {
    PadClearance hole;
    hole.uuid = "hole";
    hole.net = net;
    hole.holes.push_back(Shape::circle({via.x, via.y - gap - kDrill / 2 - kPadHole}, kPadHole));
    b.pad_clearances.push_back(hole);
}

// Vias are permitted only with their center near `x` and from `y0` to `y1`. The search uses exact positions for
// blind vias, and adds a part of the grid step for vias through the board.
void add_via_window(Board& b, double x, double y0, double y1, bool blind) {
    const double reach = blind ? 560 : 631;
    for (const Shape& s : {Shape::rect(0, 0, x - reach, 12000), Shape::rect(x + reach, 0, 20000, 12000),
                           Shape::rect(x - reach, 0, x + reach, y0 - reach), Shape::rect(x - reach, y1 + reach, x + reach, 12000)})
        b.keepouts.push_back({Keepout::Kind::Via, -1, s});
}

double least_distance(const Board& b, const RouteResult& r, bool same_net) {
    double least = 1e9;
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        for (std::size_t j = i; j < b.nets.size(); ++j) {
            if ((i == j) != same_net) continue;
            const auto &vi = r.nets[i].vias, &vj = r.nets[j].vias;
            for (std::size_t p = 0; p < vi.size(); ++p)
                for (std::size_t q = i == j ? p + 1 : 0; q < vj.size(); ++q) least = std::min(least, norm(vi[p].pos - vj[q].pos));
        }
    return least;
}

}  // namespace

TEST_CASE("Only non-plated slots use the board edge clearance", "[item594][verify][router]") {
    for (const bool blind : {false, true}) {
        for (const std::string type : {"np_thru_hole", "thru_hole"}) {
            for (const std::string drill : {"oval 0.88 0.53", "0.53"}) {
                CAPTURE(blind, type, drill);
                const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206)
                    (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
                    (footprint "J" (layer "F.Cu") (at 10 -6)
                      (pad "" )" + type + " oval (at 0 0) (size 0.88 0.53) (drill " + drill +
                    R"() (layers "*.Cu") (clearance 0.2) (uuid "slot")))))");
                Board b = empty_board(4);
                if (blind) make_blind(b.vias[0]);
                auto opt = options({200, 0, 0}, 10);
                opt.allow_partial_vias = blind;
                opt.edge_clearance_um = 400;
                opt.hole_clearance_um = 200;
                detail::apply_native_pad_clearances(b, pcb, opt.hole_clearance_um);
                REQUIRE(b.pad_clearances.size() == 1);
                const bool slot = type == "np_thru_hole" && drill.starts_with("oval");
                auto clear = [&](double gap) {
                    RouteResult r;
                    r.nets.resize(2);
                    const double y = 6000 + 265 + 100 + gap;
                    r.nets[0].wires.push_back({3, 200, {{8000, y}, {12000, y}}});
                    return verify_routes(b, r, opt).empty();
                };
                CHECK(clear(310.8) == !slot);
                CHECK(clear(409) == !slot);
                CHECK(clear(410));
                if (!slot) continue;
                opt.hole_clearance_um = 500;
                CHECK_FALSE(clear(509));
                CHECK(clear(510));
                opt.hole_clearance_um = 200;
                add_pad(b, 0, "A1", 0, {3000, 6700});
                add_pad(b, 0, "A2", blind ? 1 : 3, {17000, 6700});
                const auto routed = route_board(b, opt);
                CHECK(routed.nets_dropped_by_verifier == 0);
                CHECK(krtest::copper_connected(b, routed, 0));
                CHECK(verify_routes(b, routed, opt).empty());
            }
        }
    }
}

TEST_CASE("Native slot clearance survives a zero hole rule and a DSN merge", "[item594][verify]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206)
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (net 1 "A") (net 2 "B")
        (footprint "J" (layer "F.Cu") (at 10 -6)
          (pad "" np_thru_hole oval (at 0 0 90) (size 0.88 0.53) (drill oval 0.88 0.53)
            (layers "*.Cu") (uuid "slot")))))");
    const auto engine = DruRuleEngine::compile(pcb, {}, {});
    REQUIRE(engine.ok());
    for (double floor : {0., 200., 600.}) {
        CAPTURE(floor);
        Board b = empty_board(2);
        if (floor > 0) b.pad_clearances.push_back({"slot", -1, floor, {}, {}});
        detail::apply_native_pad_clearances(b, pcb, 0);
        REQUIRE(b.pad_clearances.size() == 1);
        auto opt = options({200, 0, 0});
        opt.edge_clearance_um = 400;
        opt.hole_clearance_um = 0;
        RouteResult r;
        r.nets.resize(2);
        // Measure from the end of the rotated slot, including the via's copper radius.
        const double limit = 6000 + 440 + std::max(400., floor);
        const double y = limit + kVia / 2;
        r.nets[0].vias.push_back({0, {10000, y - 1}});
        CHECK_FALSE(verify_routes(b, r, opt).empty());
        r.nets[0].vias[0].pos.y = y;
        CHECK(verify_routes(b, r, opt).empty());
        // A window for an outer edge pad must not relax the slot wall.
        add_pad(b, 0, "A1", 0, {200, 6000});
        const auto windows = detail::edge_pad_outline_windows(b, opt.edge_clearance_um);
        REQUIRE_FALSE(windows.empty());
        opt.dru_engine = &engine;
        const detail::StaticChecker checker(b, opt);
        const auto track = [](double at) { return Shape::capsule({9000, at}, {11000, at}, 100); };
        CHECK_FALSE(checker.clear_with_edge_windows(0, 0, false, track(limit + 99), 0, windows));
        CHECK(checker.clear_with_edge_windows(0, 0, false, track(limit + 100), 0, windows));
    }
}

TEST_CASE("Default and bottom-only via bounds protect copper and holes on every layer", "[item576][verify]") {
    for (bool set_bottom : {true, false}) {
        CAPTURE(set_bottom);
        Board b = empty_board(4);
        if (!set_bottom) b.vias[0] = {"Default", kVia, kDrill};
        REQUIRE(b.vias[0].top == 0);
        b.fixed_vias.push_back({0, 0, {8000, 6000}});
        const RouterOptions opt = options(kHoles[0]);
        int copper = 0, holes = 0;
        for (const auto& item : detail::build_static_items(b, opt)) {
            if (item.is_fixed_via) ++copper;
            if (item.drill > 0) ++holes;
            if (item.is_fixed_via || item.drill > 0) CHECK(item.layer == -1);
        }
        CHECK(copper == 1);
        CHECK(holes == 1);
        RouteResult r;
        r.nets.resize(2);
        r.nets[1].wires.push_back({3, 200, {{6000, 6000}, {10000, 6000}}});
        CHECK_FALSE(verify_routes(b, r, opt).empty());
        r.nets[1].wires.clear();
        CHECK(verify_routes(b, r, opt).empty());
    }
}

TEST_CASE("The verifier permits a smaller hole distance only for one net", "[item358][verify]") {
    enum Kind { Through, ThroughWithRules, BlindVias };
    for (const auto& h : kHoles)
        for (const Kind kind : {Through, ThroughWithRules, BlindVias})
            for (const bool same : {true, false}) {
                INFO("other " << h.other << ", kind " << kind << ", same net " << same);
                Board b = empty_board(kind == BlindVias ? 4 : 2);
                if (kind == BlindVias) make_blind(b.vias[0]);
                RouterOptions opt = options(h);
                const auto engine = DruRuleEngine::compile(
                    read_kicad_pcb("(kicad_pcb (version 20241229) (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal)))"), {}, {});
                if (kind == ThroughWithRules) opt.dru_engine = &engine;
                const int net = same ? 0 : 1;
                const Vec2 at{8000, 6000}, near{8000, 6000 - h.gap - kDrill}, far{8000, 6000 - h.other - kDrill - 1};
                auto check = [&](const Board& board, const RouteResult& r, const char* text) {
                    const auto found = verify_routes(board, r, opt);
                    CHECK(found.empty() == (text == nullptr));
                    if (text)
                        for (const auto& v : found) CHECK_THAT(v.what, ContainsSubstring(text));
                };
                RouteResult r;
                r.nets.resize(2);
                r.nets[0].vias = {{0, at}};
                for (const Vec2& other : {near, far}) {  // a new via and a new via, then a new via and a fixed via
                    const char* text = same || other.y == far.y ? nullptr : "via holes too close";
                    RouteResult two = r;
                    two.nets[static_cast<std::size_t>(net)].vias.push_back({0, other});
                    check(b, two, text);
                    Board fixed = b;
                    fixed.fixed_vias.push_back({net, 0, other});
                    check(fixed, r, text);
                }
                for (const double gap : {h.gap, h.other + 1}) {
                    Board hole = b;
                    add_pad_hole(hole, net, at, gap);
                    check(hole, r, same || gap > h.other ? nullptr : "via hole too close to pad hole");
                }
            }
}

TEST_CASE("A hole rule applies at either via in the area and leaves other sites free", "[item391][router]") {
    const bool blind = GENERATE(false, true);
    Board base = empty_board(blind ? 4 : 2);
    if (blind) make_blind(base.vias[0]);
    const std::string inner = blind ? R"((4 "In1.Cu" signal) (6 "In2.Cu" signal))" : "";
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229) (layers (0 "F.Cu" signal) )" +
                                     inner + R"((2 "B.Cu" signal)) (net 1 "A") (net 2 "B")))");
    KiCadDesignRules rules;
    rules.board_rules.allow_blind_buried_vias = blind;
    DruEngineConfig config;
    config.raw_dru_text = R"dru((version 1)
        (rule "local" (condition "A.intersectsArea('Z')") (constraint hole_to_hole (min 0.8mm))))dru";
    // The only via site is at y = 8000. The second hole is at y = 7000. KiCad uses the opposite Y axis.
    const Vec2 site{10000, 8000}, peer{10000, 7000};
    for (const double edge : {6500., 6700., 6701., 7000., 7500., 8500.}) {
        RuleAreaSpec area;
        area.name = "Z";
        area.outline_um = {{9000, -edge}, {11000, -edge}, {11000, -1000}, {9000, -1000}};
        config.extra_rule_areas = {area};
        const auto engine = DruRuleEngine::compile(pcb, rules, config);
        REQUIRE(engine.ok());
        REQUIRE(engine.warnings().empty());
        RouterOptions opt = options({250, 0, 0});
        opt.dru_engine = &engine;
        opt.edge_clearance_um = 100;
        opt.allow_partial_vias = blind;
        const bool allowed = edge <= 6700;
        for (const int other : {0, 1}) {
            CAPTURE(edge, other);
            Board b = base;
            add_pad(b, 0, "A1", 0, {3000, site.y});
            add_pad(b, 0, "A2", 1, {17000, site.y});
            RouteResult pair;
            pair.nets.resize(2);
            pair.nets[0].vias.push_back({0, site});
            pair.nets[other].vias.push_back({0, peer});
            const auto found = verify_routes(b, pair, opt);
            CHECK(found.empty() == allowed);
            for (const auto& violation : found) CHECK_THAT(violation.what, ContainsSubstring("via holes too close"));
            pair.nets[other].vias.pop_back();
            add_via_window(b, site.x, site.y, site.y, blind);
            b.fixed_vias.push_back({other, 0, peer});
            CHECK(verify_routes(b, pair, opt).empty() == allowed);
            const detail::StaticChecker checker(b, opt);
            CHECK(checker.clear_with_edge_windows(0, -1, true, Shape::circle(site, kVia / 2), kDrill, {{}}) == allowed);
            const auto r = route_board(b, opt);
            CHECK(r.nets_dropped_by_verifier == 0);
            CHECK(r.connections_routed == (allowed ? 1 : 0));
            CHECK(krtest::copper_connected(b, r, 0) == allowed);
            CHECK(verify_routes(b, r, opt).empty());
        }
        // Two new vias can move within the window. Test only edges that keep the same scope as they move.
        if (edge > 6500 && edge < 7500) continue;
        Board two = base;
        add_pad(two, 0, "A1", 0, {3000, site.y});
        add_pad(two, 0, "A2", 1, {17000, site.y});
        add_pad(two, 1, "B1", 0, {3000, peer.y});
        add_pad(two, 1, "B2", 1, {17000, peer.y});
        add_via_window(two, site.x, peer.y, site.y, blind);
        const auto r = route_board(two, opt);
        CAPTURE(edge);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.connections_routed == (allowed ? 2 : 1));
        CHECK(verify_routes(two, r, opt).empty());
        for (int net : {0, 1}) CHECK(krtest::copper_connected(two, r, net) == (r.nets[net].connections_routed == 1));
    }
}

TEST_CASE("Hole policy and verification agree for front and back areas", "[item391][verify]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229)
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
        (net 1 "A") (net 2 "B")))");
    auto b = empty_board(4);
    b.boundaries = {{{0, 0}, {20000, 0}, {20000, -12000}, {0, -12000}}};
    const Vec2 a{10000, -6000}, p{11000, -6000};
    for (double x : {9500., 9700., 9701., 10000., 11500.}) {
        RuleAreaSpec z;
        z.name = "Z";
        z.layers = {"F.Cu"};
        z.outline_um = {{1000, 1000}, {x, 1000}, {x, 11000}, {1000, 11000}};
        auto w = z;
        w.name = "W";
        w.layers = {"B.Cu"};
        struct Case { std::string condition; bool matches; };
        for (const auto& c : {Case{"A.intersectsArea('Z')", x > 9700},
                              Case{"!A.intersectsArea('Z')", x <= 10700},
                              Case{"!A.intersectsArea('Z') && !B.intersectsArea('Z')", x <= 9700},
                              Case{"A.intersectsArea('Z') && B.intersectsArea('W')", x > 10700}}) {
            DruEngineConfig config;
            config.extra_rule_areas = {z, w};
            config.raw_dru_text = "(version 1)(rule \"h\" (condition \"" + c.condition +
                                  "\") (constraint hole_to_hole (min 0.8mm)))";
            const auto engine = DruRuleEngine::compile(pcb, {}, config);
            REQUIRE(engine.ok());
            REQUIRE(engine.warnings().empty());
            auto opt = options({250, 0, 0});
            opt.dru_engine = &engine;
            const auto policy = detail::PolicyContext::build(b, opt);
            for (int other : {0, 1}) {
                CAPTURE(c.condition, x, other);
                const detail::HoleSpacingScope scope{{a, 300}, {p, 300}};
                CHECK(scope.minimum(policy, other == 0, 250, 0) == (c.matches ? 800 : 250));
                RouteResult pair;
                pair.nets.resize(2);
                pair.nets[0].vias.push_back({0, a});
                pair.nets[other].vias.push_back({0, p});
                CHECK(verify_routes(b, pair, opt).size() == (c.matches ? 1u : 0u));
            }
        }
    }
}

TEST_CASE("A negative hole condition tests the whole layer span before negation", "[item391][router]") {
    const bool blind = GENERATE(false, true);
    KiCadDesignRules rules;
    rules.board_rules.allow_blind_buried_vias = blind;
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229)
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
        (net 1 "A") (net 2 "B")))");
    for (const bool both : {false, true}) {
        DruEngineConfig config;
        const std::string condition = both ? "!A.intersectsArea('Z') && !B.intersectsArea('Z')" : "!A.intersectsArea('Z')";
        config.raw_dru_text = "(version 1)(rule \"outside\" (condition \"" + condition +
                              "\") (constraint hole_to_hole (min 0.8mm)))";
        for (const double edge : {6500., 7500., 8500.}) {
            RuleAreaSpec area;
            area.name = "Z";
            area.layers = {"F.Cu"};
            area.outline_um = {{9000, -edge}, {11000, -edge}, {11000, -1000}, {9000, -1000}};
            config.extra_rule_areas = {area};
            const auto engine = DruRuleEngine::compile(pcb, rules, config);
            REQUIRE(engine.ok());
            REQUIRE(engine.warnings().empty());
            auto opt = options({250, 0, 0});
            opt.dru_engine = &engine;
            opt.allow_partial_vias = blind;
            const bool allowed = edge > (both ? 7000 : 8000);
            for (int other : {0, 1}) {
                CAPTURE(both, edge, other);
                auto b = empty_board(4);
                if (blind) make_blind(b.vias[0]);
                add_pad(b, 0, "A1", 0, {3000, 8000});
                add_pad(b, 0, "A2", blind ? 1 : 3, {17000, 8000});
                RouteResult pair;
                pair.nets.resize(2);
                pair.nets[0].vias.push_back({0, {10000, 8000}});
                pair.nets[other].vias.push_back({0, {10000, 7000}});
                CHECK(verify_routes(b, pair, opt).empty() == allowed);
                add_via_window(b, 10000, 8000, 8000, blind);
                b.fixed_vias.push_back({other, 0, {10000, 7000}});
                const auto r = route_board(b, opt);
                CHECK(r.nets_dropped_by_verifier == 0);
                CHECK(krtest::copper_connected(b, r, 0) == allowed);
                CHECK(verify_routes(b, r, opt).empty());
            }
        }
    }
}

TEST_CASE("A drilled pad uses its copper outline for the area and its drill for the gap", "[item391][router]") {
    for (const std::string land : {"rect (size 1 0.6) (drill 0.3)", "oval (size 1 0.6) (drill 0.3)",
                                  "roundrect (size 1 0.6) (drill 0.3) (roundrect_rratio 0.25)",
                                  "circle (size 0.8 0.8) (drill 0.3 (offset -0.1 0))"}) {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229)
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (net 1 "A") (net 2 "B")
            (footprint "R" (layer "F.Cu") (at 10 -8) (pad "1" thru_hole )" + land +
            R"( (layers "*.Cu" "*.Mask") (net 1 "A")))))");
        for (const double edge : {0., 9500., 9501.}) {
            DruEngineConfig config;
            const std::string condition = edge == 0 ? "" : "(condition \"A.intersectsArea('Z')\")";
            config.raw_dru_text = "(version 1)(rule \"Z\" " + condition + " (constraint hole_to_hole (min 0.8mm)))";
            RuleAreaSpec area;
            area.name = "Z";
            area.outline_um = {{1000, -9000}, {edge, -9000}, {edge, -7000}, {1000, -7000}};
            if (edge > 0) config.extra_rule_areas = {area};
            const auto engine = DruRuleEngine::compile(pcb, {}, config);
            REQUIRE(engine.ok());
            REQUIRE(engine.warnings().empty());
            auto opt = options({250, 0, 0});
            opt.dru_engine = &engine;
            const bool allowed = edge == 9500;
            for (int net : {0, 1}) {
                CAPTURE(land, edge, net);
                auto b = empty_board(2);
                detail::apply_native_pad_clearances(b, pcb, opt.hole_clearance_um);
                add_pad(b, net, "A1", 0, {3000, 8000});
                add_pad(b, net, "A2", 1, {17000, 8000});
                add_via_window(b, 11000, 8000, 8000, false);
                RouteResult pair;
                pair.nets.resize(2);
                pair.nets[net].vias.push_back({0, {11000, 8000}});
                const auto found = verify_routes(b, pair, opt);
                CHECK(found.empty() == allowed);
                for (const auto& v : found) CHECK_THAT(v.what, ContainsSubstring("hole-to-hole"));
                const auto r = route_board(b, opt);
                CHECK(r.nets_dropped_by_verifier == 0);
                CHECK(krtest::copper_connected(b, r, net) == allowed);
                CHECK(verify_routes(b, r, opt).empty());
            }
        }
    }
}

TEST_CASE("A DSN pad keeps its land unless the native file supplies the land", "[item391][verify]") {
    auto b = empty_board(2);
    PadClearance pc;
    pc.uuid = "P1";
    pc.net = 0;
    pc.holes.push_back(Shape::circle({10000, 8000}, 150));
    pc.copper.push_back({-1, Shape::rect(9500, 7700, 10500, 8300)});
    b.pad_clearances.push_back(pc);
    DruEngineConfig config;
    config.raw_dru_text = R"dru((version 1)(rule "Z" (condition "A.intersectsArea('Z')")
        (constraint hole_to_hole (min 0.8mm))))dru";
    RuleAreaSpec area;
    area.name = "Z";
    area.outline_um = {{1000, -9000}, {9501, -9000}, {9501, -7000}, {1000, -7000}};
    config.extra_rule_areas = {area};
    for (bool native : {false, true}) {
        const std::string land = native ? R"((footprint "R" (layer "F.Cu") (at 10 -8)
            (pad "1" thru_hole circle (size 0.6 0.6) (drill 0.3) (layers "*.Cu") (net 1 "A"))))" : "";
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229)
            (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (net 1 "A") (net 2 "B") )" + land + ")");
        const auto engine = DruRuleEngine::compile(pcb, {}, config);
        REQUIRE(engine.ok());
        auto opt = options({250, 0, 0});
        opt.dru_engine = &engine;
        const auto policy = detail::PolicyContext::build(b, opt);
        REQUIRE(policy.area_pad_holes.size() == 1);
        for (int net : {0, 1}) {
            RouteResult pair;
            pair.nets.resize(2);
            pair.nets[net].vias.push_back({0, {11000, 8000}});
            CHECK(verify_routes(b, pair, opt).empty() == native);
        }
    }
}

TEST_CASE("The check with an outline window uses the hole distance of the two nets", "[item358][verify]") {
    for (const auto& h : kHoles)
        for (const bool same : {true, false})
            for (const bool pad_hole : {true, false}) {
                INFO("other " << h.other << ", same net " << same << ", pad hole " << pad_hole);
                Board b = empty_board(2);
                const Vec2 at{8000, 6000};
                if (pad_hole) add_pad_hole(b, same ? 0 : 1, at, h.gap);
                else b.fixed_vias.push_back({same ? 0 : 1, 0, {at.x, at.y - h.gap - kDrill}});
                const RouterOptions opt = options(h);
                const detail::StaticChecker checker(b, opt);
                CHECK(checker.clear_with_edge_windows(0, -1, true, Shape::circle(at, kVia / 2), kDrill, {{}}) == same);
            }
}

TEST_CASE("The session reader keeps a via only at the hole distance of its nets", "[item358][ses_reader]") {
    for (const auto& h : kHoles)
        for (const bool same : {true, false}) {
            INFO("other " << h.other << ", same net " << same);
            const std::string net = same ? "A" : "B";
            const RouterOptions opt = options(h);
            const Vec2 at{8000, 6000};
            for (const bool far : {true, false}) {
                Board b = empty_board(2);
                SesData ses;
                ses.vias = {{"A", b.vias[0].name, at}, {net, b.vias[0].name, {at.x, at.y - (far ? h.other + 1 : h.gap) - kDrill}}};
                CHECK(apply_initial_session(b, ses, opt).vias_loaded == (same || far ? 2 : 1));
            }
            Board hole = empty_board(2);
            add_pad_hole(hole, same ? 0 : 1, at, h.gap);
            SesData ses;
            ses.vias = {{"A", hole.vias[0].name, at}};
            CHECK(apply_initial_session(hole, ses, opt).vias_loaded == (same ? 1 : 0));
        }
}

TEST_CASE("Conflict checks of route candidates use the hole distance of the two nets", "[item358][conflict_sat][gpu_mis]") {
    for (const auto& h : kHoles) {
        INFO("other " << h.other);
        const Board b = empty_board(2);
        const RouterOptions opt = options(h);
        for (const bool far : {true, false}) {
            CandidateRoute one, two;
            one.vias = {{0, {8000, 6000}}};
            two.vias = {{0, {8000, 6000 - (far ? h.other + 1 : h.gap) - kDrill}}};
            CHECK(candidates_conflict(b, opt, 0, one, 1, two) == !far);
            CHECK(find_candidate_conflict_sites(b, opt, 0, one, 1, two).empty() == far);
            for (const bool same : {true, false}) {
                NetRoute first, second;
                first.vias = one.vias;
                second.vias = two.vias;
                const auto graph = build_conflict_graph_from_candidates(b, {{{0, 0}, first, {}}, {{same ? 0 : 1, 1}, second, {}}}, opt, false);
                CHECK(graph.edges.empty() == (same || far));
            }
        }
    }
}

TEST_CASE("Two microvias of one net on adjacent layers use the smaller hole distance", "[item358][via_spans]") {
    Board b = empty_board(4);
    for (int from : {0, 1}) {
        ViaPadstack micro = b.vias[0];
        micro.name = "Micro" + std::to_string(from) + "_600:300_um";
        micro.kind = ViaKind::Micro;
        micro.layer_from = micro.top = from;
        micro.layer_to = micro.bot = from + 1;
        b.vias.push_back(micro);
    }
    const Vec2 at{8000, 6000};
    const RouterOptions opt = options(kHoles[0]);
    for (const double gap : {700.0, 500.0}) {
        INFO("gap " << gap);
        const RoutedVia first{1, at}, second{2, {at.x, at.y - gap - kDrill}};
        RouteResult r;
        r.nets.resize(2);
        r.nets[0].vias = {first, second};
        CHECK(verify_routes(b, r, opt).empty() == (gap == 700));
        NetRoute first_route, second_route;
        first_route.vias = {first};
        second_route.vias = {second};
        const auto graph = build_conflict_graph_from_candidates(
            b, {{{0, 0}, first_route, {}}, {{0, 1}, second_route, {}}}, opt, false);
        CHECK(graph.edges.empty() == (gap == 700));
        Board fixed = b;
        fixed.fixed_vias.push_back({0, second.padstack, second.pos});
        r.nets[0].vias = {first};
        CHECK(verify_routes(fixed, r, opt).empty() == (gap == 700));
        // The search finds the only permitted place near the fixed via.
        add_pad(fixed, 0, "A1", 0, {3000, at.y});
        add_pad(fixed, 0, "A2", 1, {17000, at.y});
        add_via_window(fixed, at.x, at.y, at.y, true);
        fixed.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
        RouterOptions search = opt;
        search.allow_partial_vias = true;
        search.edge_clearance_um = 100;
        const RouteResult routed = route_board(fixed, search);
        CHECK(routed.connections_routed == (gap == 700 ? 1 : 0));
        CHECK(verify_routes(fixed, routed, search).empty());
        CHECK(krtest::copper_connected(fixed, routed, 0) == (gap == 700));
    }
}

TEST_CASE("The search keeps the hole distance of the two nets and finds the route of one net", "[item358][router]") {
    for (const auto& h : kHoles)
        for (const bool blind : {false, true}) {
            INFO("other " << h.other << ", blind " << blind);
            Board base = empty_board(blind ? 4 : 2);
            if (blind) {
                base.vias.push_back(base.vias[0]);
                make_blind(base.vias[1]);
                base.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(0, 0, 20000, 12000)});
            }
            const double y = 8000, distance = h.gap + kDrill;
            const int via = blind ? 1 : 0;
            RouterOptions opt = options(h, 10);
            opt.edge_clearance_um = 100;  // it must not be the largest distance around a via
            opt.allow_partial_vias = blind;
            opt.self_check = true;
            add_pad(base, 0, "A1", 0, {3000, y});
            add_pad(base, 0, "A2", 1, {17000, y});
            auto run = [&](const Board& b, const RouterOptions& o) {
                const RouteResult r = route_board(b, o);
                CHECK(r.nets_dropped_by_verifier == 0);
                CHECK(r.work.self_check.failures() == 0);
                CHECK(verify_routes(b, r, o).empty());
                for (int i = 0; i < 2; ++i)
                    if (b.nets[i].pads.size() == 2) CHECK(krtest::copper_connected(b, r, i) == (r.nets[i].connections_routed == 1));
                return r;
            };
            for (const bool same : {true, false})
                for (const bool pad_hole : {false, true}) {
                    INFO("same net " << same << ", pad hole " << pad_hole);
                    Board b = base;
                    add_via_window(b, 10000, y, y, blind);
                    if (pad_hole) add_pad_hole(b, same ? 0 : 1, {10000, y}, h.gap);
                    else b.fixed_vias.push_back({same ? 0 : 1, via, {10000, y - distance}});
                    CHECK(run(b, opt).connections_routed == (same ? 1 : 0));
                }

            // The two nets have only the two places at this distance.
            Board b = base;
            add_pad(b, 1, "B1", 0, {3000, y - distance});
            add_pad(b, 1, "B2", 1, {17000, y - distance});
            add_via_window(b, 10000, y - distance, y, blind);
            for (const int threads : {1, 4, 16}) {
                RouterOptions o = opt;
                o.threads = threads;
                CHECK(run(b, o).connections_routed == 1);
                o.hole_to_hole_other_net_um = 0;
                CHECK(run(b, o).connections_routed == 2);
            }
        }
}

namespace {

// One BGA with 64 nets and a pitch of 1 mm. The vias have drills of 150 um, so the gap of two adjacent vias is 850 um.
SyntheticCarrierBoard bga_board() {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = cfg.bga_grid_y = 1;
    cfg.bga_rows = cfg.bga_cols = 8;
    cfg.copper_layers = 4;
    cfg.include_reference_planes = false;
    cfg.add_perimeter_breakout_pads = true;
    return make_synthetic_multibga_carrier(cfg);
}

RouteResult via_result(const Board& b, const EscapeLanePlan& plan) {
    RouteResult r;
    r.nets.resize(b.nets.size());
    for (const auto& lane : plan.lanes)
        if (lane.has_via) r.nets[static_cast<std::size_t>(lane.net)].vias.push_back({lane.via_padstack, lane.via_pos});
    return r;
}

}  // namespace

TEST_CASE("Escape lanes and BGA escapes keep the hole distance of two nets", "[item358][escape_lanes][gpu_bga_escape]") {
    const auto carrier = bga_board();
    REQUIRE(carrier.board.vias.at(0).drill == 150);
    // The last distance is larger than the box of a lane, so a search area that is too small shows.
    for (const double other : {0.0, 900.0, 1700.0, 2600.0}) {
        INFO("other " << other);
        const RouterOptions opt = options({250, other, 0});
        const double least = 150 + std::max(other, 250.0);
        const auto lanes = via_result(carrier.board, plan_directional_escape_lanes(carrier.board, opt));
        const double lane_distance = least_distance(carrier.board, lanes, false);
        CHECK(lane_distance >= least - 1e-3);
        CHECK(lane_distance < least + 900);
        RouteResult route;
        const auto result = solve_bga_escapes_cpu_authoritative(carrier.board, carrier.bgas, opt, {}, route);
        CHECK(result.ok);
        CHECK(result.verify_violations == 0);
        const double escape_distance = least_distance(carrier.board, route, false);
        CHECK(escape_distance >= least - 1e-3);
        CHECK(escape_distance < least + 900);

        // The same pads with one net for each two adjacent balls.
        auto pairs = carrier;
        const auto partner = [](int net) { return net / 2 * 2; };
        for (auto& pad : pairs.board.pads) pad.net = pad.net < 0 ? -1 : partner(pad.net);
        for (auto& net : pairs.board.nets) net.pads.clear();
        for (std::size_t i = 0; i < pairs.board.pads.size(); ++i)
            if (const int net = pairs.board.pads[i].net; net >= 0) pairs.board.nets[static_cast<std::size_t>(net)].pads.push_back(static_cast<int>(i));
        for (auto& ball : pairs.bgas[0].balls) ball.net_index = partner(ball.net_index);
        const auto two = via_result(pairs.board, plan_directional_escape_lanes(pairs.board, opt));
        CHECK(least_distance(pairs.board, two, false) >= least - 1e-3);
        if (other < 2000) CHECK(least_distance(pairs.board, two, true) < 150 + 900);
        RouteResult two_route;
        CHECK(solve_bga_escapes_cpu_authoritative(pairs.board, pairs.bgas, opt, {}, two_route).verify_violations == 0);
        CHECK(least_distance(pairs.board, two_route, false) >= least - 1e-3);
        CHECK(least_distance(pairs.board, two_route, true) < 150 + 900);
    }
}

TEST_CASE("An escape lane keeps the hole distance also on a layer without its copper", "[item358][escape_lanes]") {
    // The backdrill removes the copper of the lane vias from the last two layers. The fixed via is only on these layers.
    Board b = bga_board().board;
    b.via_span_rules.backdrill_allowed = true;
    for (auto& via : b.vias) {
        via.layer_from = 0;
        via.layer_to = 3;
        via.backdrill_from = 2;
        via.backdrill_to = 3;
    }
    const RouterOptions opt = options({250, 600, 0});
    const auto before = plan_directional_escape_lanes(b, opt);
    const auto lane = std::find_if(before.lanes.begin(), before.lanes.end(), [](const auto& l) { return l.has_via; });
    REQUIRE(lane != before.lanes.end());
    ViaPadstack blind = b.vias[0];
    blind.kind = ViaKind::Blind;
    blind.layer_from = blind.top = 2;
    blind.backdrill_from = blind.backdrill_to = -1;
    b.vias.push_back(blind);
    for (const bool same : {true, false}) {
        INFO("same net " << same);
        Board fixed = b;
        const Vec2 at = lane->via_pos + Vec2{0, 150 + 425};  // the gap is 425 um
        const int net = same ? lane->net : (lane->net + 1) % static_cast<int>(b.nets.size());
        fixed.fixed_vias.push_back({net, 1, at});
        const auto r = via_result(fixed, plan_directional_escape_lanes(fixed, opt));
        double nearest = 1e9;
        for (std::size_t i = 0; i < r.nets.size(); ++i)
            for (const auto& via : r.nets[i].vias)
                if (static_cast<int>(i) != net) nearest = std::min(nearest, norm(via.pos - at));
        CHECK(nearest >= 750 - 1e-3);
        const auto& own = r.nets[static_cast<std::size_t>(lane->net)].vias;
        const bool kept = std::any_of(own.begin(), own.end(), [&](const RoutedVia& v) { return norm(v.pos - lane->via_pos) < 1; });
        CHECK(kept == same);

        // A pad hole goes through all layers.
        Board hole = b;
        PadClearance pad;
        pad.uuid = "hole";
        pad.net = net;
        pad.holes.push_back(Shape::circle(lane->via_pos + Vec2{0, 75 + 425 + 200}, 200));
        hole.pad_clearances.push_back(pad);
        const auto near = via_result(hole, plan_directional_escape_lanes(hole, opt)).nets[static_cast<std::size_t>(lane->net)].vias;
        CHECK(std::any_of(near.begin(), near.end(), [&](const RoutedVia& v) { return norm(v.pos - lane->via_pos) < 1; }) == same);
    }
}

TEST_CASE("The escape planner of a fine-pitch part keeps the hole distance of two nets", "[item358][router]") {
    krtest::BoardSpec s;
    s.w = s.h = 24000;
    s.layers = 4;
    s.width = 200;
    s.clearance = 150;
    s.extra_library = "    (image QFP32";
    for (int i = 0; i < 32; ++i) {
        const double along = (i % 8 - 3.5) * 500, out = i / 8 % 2 ? 3500 : -3500;
        const bool row = i < 16;
        s.extra_library += std::string(" (pin ") + (row ? "VPad " : "HPad ") + std::to_string(i + 1) + " " + std::to_string(row ? along : out) +
                           " " + std::to_string(row ? out : along) + ")";
        s.nets.push_back({"N" + std::to_string(i), {"U1-" + std::to_string(i + 1)}});
    }
    s.extra_library += ")\n    (padstack VPad (shape (rect F.Cu -150 -500 150 500)) (attach off))\n"
                       "    (padstack HPad (shape (rect F.Cu -500 -150 500 150)) (attach off))\n";
    s.comps = {{"QFP32", "U1", 12000, 12000}};
    for (int i = 0; i < 8; ++i) {
        const std::string name = "P" + std::to_string(i);
        s.comps.push_back({"SMD1", name, 4000.0 + i * 2200, 2000, "back"});
        s.nets[static_cast<std::size_t>(i)].pins.push_back(name + "-1");
    }
    const Board b = read_dsn(krtest::make_dsn(s));
    for (const double other : {0.0, 900.0}) {
        INFO("other " << other);
        RouterOptions opt = options({250, other, 0}, 10);
        opt.escape_planner = true;
        opt.self_check = true;
        const RouteResult r = route_board(b, opt);
        CHECK(r.connections_routed == 8);
        for (int i = 0; i < 8; ++i) CHECK(krtest::copper_connected(b, r, i));
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(r.work.self_check.failures() == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(least_distance(b, r, false) >= kDrill + std::max(other, 250.0));
    }
}

TEST_CASE("Stitching vias keep the hole distance to the vias of other nets", "[item358][power_planes]") {
    krtest::BoardSpec s;
    s.w = 36000;
    s.h = 24000;
    s.layers = 4;
    s.comps = {{"TP1", "G1", 5000, 5000}, {"TP1", "G2", 31000, 5000}, {"SMD1", "S1", 10000, 12000}, {"SMD1", "S2", 26000, 12000, "back"}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}, {"SIG", {"S1-1", "S2-1"}}};
    const Board b = read_dsn(krtest::make_dsn(s));
    for (const double other : {0.0, 800.0, 1600.0}) {
        INFO("other " << other);
        RouterOptions opt = options({250, other, 0}, 10);
        opt.grid_um = 0;
        opt.plane_specs = {"GND:In1.Cu", "GND:In2.Cu"};
        opt.stitch_spacing_mm = 1.3;
        const RouteResult r = route_board(b, opt);
        CHECK(r.nets_dropped_by_verifier == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(r.connections_routed == r.connections);
        CHECK(r.power_planes.stitching_vias_placed >= 4);
        const double distance = least_distance(b, r, false);
        CHECK(distance >= kDrill + std::max(other, 250.0));
        CHECK(distance < kDrill + std::max(other, 250.0) + 1000);
        CHECK(least_distance(b, r, true) < 1400);  // the vias of GND keep their pitch
    }
}

TEST_CASE("The pair router keeps the hole distance to a via of a different net", "[item358][diff_pair_router]") {
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = rules.board_rules.min_track_width_um = rules.board_rules.min_hole_clearance_um = 150;
    rules.board_rules.min_via_diameter_um = 500;
    rules.board_rules.min_via_drill_um = rules.board_rules.min_hole_to_hole_um = 250;
    rules.board_rules.min_via_annular_width_um = 100;
    rules.board_rules.min_copper_edge_clearance_um = 300;
    DiffPairIntent intent;
    intent.name = "DP";
    intent.net_p = "DP_P";
    intent.net_n = "DP_N";
    intent.preferred_width_um = intent.preferred_gap_um = 200;
    auto board = [](const std::string& extra) {
        return read_kicad_pcb("(kicad_pcb (version 20260206) (generator \"pcbnew\") (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
                           "(net 0 \"\") (net 1 \"DP_P\") (net 2 \"DP_N\") (net 3 \"X\")\n"
                           "(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
                           "(footprint \"T:P\" (layer \"F.Cu\") (at 4 10) (property \"Reference\" \"U1\")\n"
                           "(pad \"1\" smd rect (at 0 -0.4) (size 0.3 0.3) (layers \"F.Cu\") (net 1 \"DP_P\"))\n"
                           "(pad \"2\" smd rect (at 0 0.4) (size 0.3 0.3) (layers \"F.Cu\") (net 2 \"DP_N\")))\n"
                           "(footprint \"T:P\" (layer \"B.Cu\") (at 26 10) (property \"Reference\" \"U2\")\n"
                           "(pad \"1\" smd rect (at 0 -0.4) (size 0.3 0.3) (layers \"B.Cu\") (net 1 \"DP_P\"))\n"
                           "(pad \"2\" smd rect (at 0 0.4) (size 0.3 0.3) (layers \"B.Cu\") (net 2 \"DP_N\")))\n" + extra + ")\n");
    };
    auto route = [&](const std::string& extra, double other, DiffPairStrategy strategy = DiffPairStrategy::Joint) {
        DiffPairRouteOptions opt;
        opt.strategy = strategy;
        opt.hole_to_hole_other_net_um = other;
        const auto r = route_diff_pair(board(extra), intent, rules, opt);
        REQUIRE(r.routed);
        std::vector<Vec2> vias;
        for (const auto& v : r.vias_p) vias.push_back(v.position_um);
        for (const auto& v : r.vias_n) vias.push_back(v.position_um);
        REQUIRE_FALSE(vias.empty());
        return vias;
    };
    // In this mode, the second net of the pair sees the via of the first net as the via of a different net.
    for (const double other : {250.0, 700.0}) {
        const auto vias = route("", other, DiffPairStrategy::LeadAndFollow);
        REQUIRE(vias.size() == 2);
        CHECK(norm(vias[0] - vias[1]) >= 250 + other - 1e-3);
        CHECK((norm(vias[0] - vias[1]) < 950) == (other == 250));
    }
    // Two pairs side by side: the second pair sees the vias of the first pair.
    for (const double other : {250.0, 700.0}) {
        const std::string second =
            "(net 4 \"EQ_P\") (net 5 \"EQ_N\")\n"
            "(footprint \"T:P\" (layer \"F.Cu\") (at 4 11.7) (property \"Reference\" \"U3\")\n"
            "(pad \"1\" smd rect (at 0 -0.4) (size 0.3 0.3) (layers \"F.Cu\") (net 4 \"EQ_P\"))\n"
            "(pad \"2\" smd rect (at 0 0.4) (size 0.3 0.3) (layers \"F.Cu\") (net 5 \"EQ_N\")))\n"
            "(footprint \"T:P\" (layer \"B.Cu\") (at 26 11.7) (property \"Reference\" \"U4\")\n"
            "(pad \"1\" smd rect (at 0 -0.4) (size 0.3 0.3) (layers \"B.Cu\") (net 4 \"EQ_P\"))\n"
            "(pad \"2\" smd rect (at 0 0.4) (size 0.3 0.3) (layers \"B.Cu\") (net 5 \"EQ_N\")))\n";
        DiffPairIntent next = intent;
        next.name = "EQ";
        next.net_p = "EQ_P";
        next.net_n = "EQ_N";
        DiffPairRouteOptions opt;
        opt.hole_to_hole_other_net_um = other;
        const auto r = route_diff_pairs(board(second), {intent, next}, rules, opt);
        REQUIRE(r.all_routed);
        std::vector<Vec2> vias[2];
        for (int i : {0, 1})
            for (const auto* list : {&r.pairs[static_cast<std::size_t>(i)].vias_p, &r.pairs[static_cast<std::size_t>(i)].vias_n})
                for (const auto& v : *list) vias[i].push_back(v.position_um);
        double nearest = 1e9;
        for (const Vec2& a : vias[0])
            for (const Vec2& b : vias[1]) nearest = std::min(nearest, norm(a - b));
        CHECK(nearest >= 250 + other - 1e-3);
        CHECK((nearest < 950) == (other == 250));
    }
    // Put a via of a different net or a plated hole at a gap of 500 um from the first via of the pair.
    const Vec2 first = route("", 0).front();
    const Vec2 at{first.x, first.y + (first.y < 10000 ? -750 : 750)};
    const std::string place = "(at " + std::to_string(at.x / 1000) + " " + std::to_string(at.y / 1000) + ")";
    for (const std::string& extra :
         {"(via " + place + " (size 0.5) (drill 0.25) (layers \"F.Cu\" \"B.Cu\") (net 3))",
          "(footprint \"T:H\" (layer \"F.Cu\") " + place + " (property \"Reference\" \"H1\") (pad \"1\" thru_hole circle (at 0 0) (size 0.5 0.5) "
          "(drill 0.25) (layers \"*.Cu\") (net 3 \"X\")))"}) {
        INFO(extra);
        for (const double other : {0.0, 700.0}) {
            double nearest = 1e9;
            for (const Vec2& via : route(extra, other)) nearest = std::min(nearest, norm(via - at));
            CHECK(nearest >= 250 + std::max(other, 250.0) - 1);
            CHECK((nearest < 751) == (other == 0));
        }
    }
}

TEST_CASE("The search gives up a net if the hole distance leaves no place for its via", "[item358][router]") {
    // The 4000 um window fits at most three vias at 1900 um pitch. All four fit at the smaller pitch.
    for (const bool blind : {false, true}) {
        Board b = empty_board(4);
        if (blind) make_blind(b.vias[0]);
        for (int i = 0; i < 4; ++i) {
            if (i > 1) {
                b.nets.push_back(b.nets[0]);
                b.nets.back().name = "N" + std::to_string(i);
                b.nets.back().pads.clear();
            }
            add_pad(b, i, "S" + std::to_string(i), 0, {3000, 4500.0 + i * 1000});
            add_pad(b, i, "T" + std::to_string(i), 1, {17000, 4500.0 + i * 1000});
        }
        add_via_window(b, 10000, 4000, 8000, blind);
        for (const double other : {0.0, 1600.0})
            for (const int threads : {1, 4, 16}) {
                INFO("blind " << blind << ", other " << other << ", threads " << threads);
                RouterOptions opt = options({200, other, 0}, 10);
                opt.edge_clearance_um = 100;
                opt.allow_partial_vias = blind;
                opt.self_check = true;
                opt.threads = threads;
                const RouteResult r = route_board(b, opt);
                for (int i = 0; i < 4; ++i) CHECK(krtest::copper_connected(b, r, i) == (r.nets[i].connections_routed == 1));
                CHECK(r.connections_routed >= (other == 0 ? 4 : 2));
                CHECK(r.connections_routed <= (other == 0 ? 4 : 3));
                CHECK(r.nets_dropped_by_verifier == 0);
                CHECK(r.work.self_check.failures() == 0);
                CHECK(verify_routes(b, r, opt).empty());
                CHECK(least_distance(b, r, false) >= kDrill + std::max(other, 200.0));
            }
    }
}

TEST_CASE("A via through the board and a blind via of a different net keep the hole distance", "[item358][router]") {
    for (const auto& h : kHoles) {
        INFO("other " << h.other);
        const double y = 8000, distance = h.gap + kDrill;
        Board b = empty_board(4);
        b.vias.push_back(b.vias[0]);
        make_blind(b.vias[1]);
        // Net A needs the last layer. Net B can only use its place with a blind via.
        add_pad(b, 0, "A1", 0, {3000, y});
        add_pad(b, 0, "A2", 3, {17000, y});
        add_pad(b, 1, "B1", 0, {3000, y - distance});
        add_pad(b, 1, "B2", 1, {17000, y - distance});
        add_via_window(b, 10000, y - distance, y, false);
        b.keepouts.push_back({Keepout::Kind::All, 3, Shape::rect(9000, 0, 11000, y - distance / 2)});
        RouterOptions opt = options(h, 10);
        opt.edge_clearance_um = 100;
        opt.allow_partial_vias = true;
        opt.self_check = true;
        for (const double other : {h.other, 0.0})
            for (const int threads : {1, 4, 16}) {
                opt.hole_to_hole_other_net_um = other;
                opt.threads = threads;
                const RouteResult r = route_board(b, opt);
                CHECK(r.nets_dropped_by_verifier == 0);
                CHECK(r.work.self_check.failures() == 0);
                CHECK(verify_routes(b, r, opt).empty());
                CHECK(least_distance(b, r, false) >= kDrill + std::max(other, h.same));
                for (int i = 0; i < 2; ++i) CHECK(krtest::copper_connected(b, r, i) == (r.nets[i].connections_routed == 1));
                if (other == 0) CHECK(r.connections_routed == 2);
            }
    }
}

TEST_CASE("A via between fine-pitch pads and an edge of copper keeps the hole distance", "[item358][fine_pitch_access]") {
    // A channel of 1080 um on the first layer. Only the row y = 8100 has a permitted place for a via.
    krtest::BoardSpec s;
    s.w = 28000;
    s.h = 18000;
    s.layers = 4;
    s.width = s.clearance = 200;
    s.extra_library = "    (image TSOP8";
    for (int i = 0; i < 8; ++i) s.extra_library += " (pin TPad " + std::to_string(i + 1) + " " + std::to_string(i * 600) + " 0)";
    s.extra_library += ")\n    (padstack TPad (shape (rect F.Cu -225 -250 225 250)) (attach off))\n"
                       "    (image Back (pin BPad 1 0 0))\n    (padstack BPad (shape (circle B.Cu 500)) (attach off))\n";
    for (const char* box : {"400 9080 27600 9080 27600 17600 400 17600", "10600 8520 27600 8520 27600 9080 10600 9080",
                            "400 400 27600 400 27600 7580 400 7580", "400 7580 5400 7580 5400 9080 400 9080",
                            "24500 7580 27600 7580 27600 9080 24500 9080"})
        s.extra_structure += std::string("    (keepout \"\" (polygon F.Cu 0 ") + box + "))\n";
    s.comps = {{"TSOP8", "U1", 6000, 8770}, {"Back", "P1", 10000, 3000}};
    s.nets = {{"SIG", {"U1-3", "P1-1"}}};
    for (int i = 1; i <= 8; ++i)
        if (i != 3) s.nets.push_back({"F" + std::to_string(i), {"U1-" + std::to_string(i)}});
    const Board base = read_dsn(krtest::make_dsn(s));
    for (const auto& h : kLargeHoles) {
        RouterOptions opt = options(h, 10);
        opt.edge_clearance_um = 300;
        opt.self_check = true;
        const RouteResult first = route_board(base, opt);
        REQUIRE(first.connections_routed == 1);
        REQUIRE_FALSE(first.nets[0].vias.empty());
        const Vec2 at = first.nets[0].vias[0].pos;
        for (const bool same : {true, false})
            for (const bool pad_hole : {true, false}) {
                INFO("other " << h.other << ", same net " << same << ", pad hole " << pad_hole);
                Board b = base;
                const double side = h.gap > 2000 ? 1 : -1;  // the board is larger on this side
                const Vec2 hole = at + Vec2{0, side * (h.gap + kDrill / 2 + kPadHole)};
                if (pad_hole) add_pad_hole(b, same ? 0 : 1, {hole.x, hole.y + h.gap + kDrill / 2 + kPadHole}, h.gap);
                else b.fixed_vias.push_back({same ? 0 : 1, 0, at + Vec2{0, side * (h.gap + kDrill)}});
                const RouteResult r = route_board(b, opt);
                CHECK(r.nets_dropped_by_verifier == 0);
                CHECK(r.work.self_check.failures() == 0);
                CHECK(verify_routes(b, r, opt).empty());
                const auto& vias = r.nets[0].vias;
                CHECK(std::any_of(vias.begin(), vias.end(), [&](const RoutedVia& v) { return norm(v.pos - at) < 1; }) == same);
            }
    }
}

TEST_CASE("Pad recovery puts a via at the hole distance of the two nets", "[item358][c10]") {
    Board b = empty_board(2);
    add_pad(b, 0, "A1", 0, {3000, 6000});
    add_pad(b, 0, "A2", 0, {11000, 6000});
    RouteResult open;
    open.grid_um = 100;
    open.nets.resize(2);
    open.nets[0].connections = 1;
    open.nets[0].issues = {"open"};
    open.nets[1].wires.push_back({0, 200, {{7000, 200}, {7000, 11800}}});  // the path must use the other layer
    for (const auto& h : kLargeHoles) {
        RouterOptions opt = options(h);
        opt.edge_clearance_um = 50;
        opt.c10_pad_recovery = true;
        auto recover = [&](RouteResult r) {
            REQUIRE(detail::recover_narrow_gaps(b, r, detail::with_margin(opt)) == 1);
            CHECK(verify_routes(b, r, opt).empty());
            return r;
        };
        const Vec2 at = recover(open).nets[0].vias.at(0).pos;
        for (const bool same : {true, false}) {
            INFO("other " << h.other << ", same net " << same);
            RouteResult r = open;
            r.nets[same ? 0 : 1].vias.push_back({0, {at.x, at.y + h.gap + kDrill}});
            const auto vias = recover(r).nets[0].vias;
            CHECK(std::any_of(vias.begin(), vias.end(), [&](const RoutedVia& v) { return norm(v.pos - at) < 1; }) == same);
        }
    }
}

TEST_CASE("A via that joins two parts of a pour keeps the hole distance of the two nets", "[item358][power_planes]") {
    // A wall divides the pour on the first layer. One via to the pour on the other layer joins the parts.
    krtest::BoardSpec s;
    s.w = 32000;
    s.h = 18000;
    s.comps = {{"SMD1", "G1", 6000, 9000}, {"SMD1", "G2", 26000, 9000}};
    s.nets = {{"GND", {"G1-1", "G2-1"}}, {"X", {}}};
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.nets.size() == 2);
    b.keepouts.push_back({Keepout::Kind::All, 0, Shape::capsule({16000, 0}, {16000, 18000}, 400)});
    for (const auto& h : kLargeHoles) {
        RouterOptions opt = options(h, 10);
        opt.plane_specs = {"GND:F.Cu", "GND:B.Cu"};
        const RouteResult planned = route_board(b, opt);
        REQUIRE(planned.power_planes.bridge_vias_placed >= 1);
        // Do the last step again. One via of GND already joins the left part to the other layer, so that only one
        // more via is necessary. The result has the new vias.
        const RoutedVia left{0, {3000, 16500}};
        auto join = [&](const RoutedVia& own, const std::vector<RoutedVia>& others) {
            RouteResult r = planned;
            r.nets[0].wires.clear();
            r.nets[0].vias = {own};
            r.nets[1].vias = others;
            REQUIRE(verify_routes(b, r, opt).empty());
            PowerPlanePlanReport report = planned.power_planes;
            report.bridge_wires_placed = 0;
            verify_and_stitch_power_planes(b, detail::with_margin(opt), opt, r, report, {});
            CHECK(verify_routes(b, r, opt).empty());
            CHECK(report.bridge_wires_placed == 0);  // a track is not necessary, also if many places are not permitted
            REQUIRE(r.nets[0].vias.size() == 2);
            return r.nets[0].vias[1].pos;
        };
        const Vec2 at = join(left, {});
        CHECK(at.x > 16000);
        for (const Vec2 to : {Vec2{0, 1}, Vec2{1, 0}}) {
            INFO("other " << h.other << ", direction " << to.x << ' ' << to.y);
            const Vec2 other = at + to * (h.gap + kDrill);
            CHECK(norm(join(left, {{0, other}}) - other) >= kDrill + h.other);
        }
        // A via of the same net near the other side of the wall does not move the via.
        if (h.gap > 2000) CHECK(norm(join({0, at - Vec2{2500, 0}}, {}) - at) < 1);
    }
}
