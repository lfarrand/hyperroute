// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <limits>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/sexpr.hpp"
#include "kr/router.hpp"
#include "obstacles.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {
const Pad* find_pad(const Board& b, const std::string& ref, const std::string& pin) {
    for (const auto& p : b.pads)
        if (p.ref == ref && p.pin == pin) return &p;
    return nullptr;
}
bool has_warning(const Board& b, const std::string& text) {
    return std::any_of(b.warnings.begin(), b.warnings.end(), [&](const std::string& w) { return w.find(text) != std::string::npos; });
}
}  // namespace

TEST_CASE("DSN: structure, rules, vias and nets", "[dsn]") {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-1", "R2-1"}}, {"B", {"R1-2", "R2-2"}}};
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.layers.size() == 2);
    CHECK(b.layers[0].name == "F.Cu");
    CHECK(b.layer_index("B.Cu") == 1);
    CHECK(b.layer_index("nope") == -1);
    CHECK(b.default_width == 250);
    CHECK(b.default_clearance == 200);  // typed smd_smd clearance ignored
    REQUIRE(b.boundaries.size() == 1);
    CHECK(b.boundaries[0].size() == 4);  // closing point dropped
    CHECK(b.inside_outline({100, 100}));
    CHECK_FALSE(b.inside_outline({-1, 100}));
    CHECK(b.dist_to_outline({100, 5000}) == Approx(100));
    CHECK(b.outline_bbox().x1 == 20000);
    CHECK(b.units_per_um() == 10);
    REQUIRE(b.nets.size() == 2);
    CHECK(b.net_index("B") == 1);
    CHECK(b.net_index("Z") == -1);
    CHECK(b.nets[0].pads.size() == 2);
    CHECK(b.nets[0].width == 250);
    REQUIRE(b.nets[0].via >= 0);
    const ViaPadstack& v = b.vias[b.nets[0].via];
    CHECK(v.diameter == 600);
    CHECK(v.drill == 300);
    CHECK(v.top == 0);
    CHECK(v.bot == 1);
    const Pad* p = find_pad(b, "R1", "1");
    REQUIRE(p);
    CHECK(p->pos.x == 2460);
    CHECK(p->net == 0);
    CHECK(p->on_layer(0));
    CHECK(p->on_layer(1));
}

TEST_CASE("DSN: placement transforms and back-side layer flip", "[dsn]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD2", "U1", 10000, 5000, "front", 90}, {"SMD2", "U2", 10000, 2000, "back", 90}};
    s.nets = {{"N", {"U1-1", "U2-1"}}};
    Board b = read_dsn(krtest::make_dsn(s));
    const Pad* f = find_pad(b, "U1", "1");
    const Pad* k = find_pad(b, "U2", "1");
    REQUIRE(f);
    REQUIRE(k);
    // front: (-1000,0) rotated 90 CCW -> (0,-1000)
    CHECK(f->pos.x == Approx(10000));
    CHECK(f->pos.y == Approx(4000));
    CHECK(f->on_layer(0));
    CHECK_FALSE(f->on_layer(1));
    // back: mirror x first -> (1000,0), then rotate 90 -> (0,1000)
    CHECK(k->pos.x == Approx(10000));
    CHECK(k->pos.y == Approx(3000));
    CHECK(k->on_layer(1));
    CHECK_FALSE(k->on_layer(0));
    // rotated rect 800x1000 becomes 1000 wide in x
    Box bb = f->copper[0].shape.bbox();
    CHECK(bb.x1 - bb.x0 == Approx(1000));
}

TEST_CASE("DSN: pin rotation, shapes, duplicate pins and dashed references", "[dsn]") {
    krtest::BoardSpec s;
    s.extra_library =
        "    (image ODD (pin Oval[A]Pad (rotate 90) 1 0 0) (pin Poly[T]Pad MP 0 3000) (pin Poly[T]Pad MP@1 0 -3000)"
        " (pin Weird[T]Pad 3 3000 0) (pin Missing[T]Pad 4 6000 0)"
        " (keepout \"\" (circle F.Cu 1000 0 6000)) (via_keepout \"\" (rect signal 0 0 10 10)) (wire_keepout \"\" (path B.Cu 100 0 0 10 0)))\n"
        "    (padstack Oval[A]Pad (shape (path signal 600 -500 0 500 0)) (attach off))\n"
        "    (padstack Poly[T]Pad (shape (polygon F.Cu 0 -300 -300 300 -300 300 300 -300 300 -300 -300)) (attach off))\n"
        "    (padstack Weird[T]Pad (shape (qarc F.Cu 100 0 0 1 1 2 2)) (shape (circle F.Cu 500 100 0)) (attach off))\n"
        "    (padstack Thick[T]Pad (shape (polygon F.Cu 50 0 0 10 0 10 10)) (shape (polygon F.Cu 0 0 0 1 1)) (attach off))\n";
    s.comps = {{"ODD", "U-1", 10000, 5000}};
    s.nets = {{"M", {"U-1-MP", "U-1-1"}}, {"X", {"U-1-3", "NOPE-1"}}};
    Board b = read_dsn(krtest::make_dsn(s));
    const Pad* oval = find_pad(b, "U-1", "1");
    REQUIRE(oval);
    REQUIRE(oval->copper.size() == 1);
    CHECK(oval->copper[0].layer == -1);  // "signal" means all layers
    CHECK(oval->copper[0].shape.kind == Shape::Kind::Capsule);
    CHECK(oval->copper[0].shape.a.x == Approx(10000));  // rotated 90: vertical oval
    CHECK(oval->copper[0].shape.a.y == Approx(4500));
    // both duplicate MP pads join net M
    CHECK(b.nets[0].pads.size() == 3);
    CHECK(find_pad(b, "U-1", "MP@1")->net == 0);
    CHECK(has_warning(b, "pin NOPE-1 not found"));
    REQUIRE(b.pins_not_found.size() == 1);
    CHECK(b.pins_not_found[0].net == 1);
    CHECK(b.connections_not_attempted == 1);
    CHECK(has_warning(b, "unsupported shape 'qarc'"));
    CHECK(has_warning(b, "padstack 'Missing[T]Pad'"));
    // offset circle shape keeps its offset
    const Pad* w = find_pad(b, "U-1", "3");
    REQUIRE(w);
    CHECK(w->copper[0].shape.a.x == Approx(13100));
    // image keepouts are placed with the component
    int all = 0, via = 0, wire = 0;
    for (const auto& k : b.keepouts) {
        if (k.kind == Keepout::Kind::All) ++all;
        if (k.kind == Keepout::Kind::Via) ++via;
        if (k.kind == Keepout::Kind::Wire) ++wire;
    }
    CHECK(all == 1);
    CHECK(via == 1);
    CHECK(wire == 1);
}

TEST_CASE("DSN: classes, use_via, partial-span vias and wiring", "[dsn]") {
    krtest::BoardSpec s;
    s.layers = 4;
    s.extra_library =
        "    (padstack \"Via[0-1]_400:200_um\" (shape (circle F.Cu 400)) (shape (circle In1.Cu 400)) (attach off))\n"
        "    (padstack \"Via[0-3]_800:400_um\" (shape (circle signal 800)) (attach off))\n"
        "    (padstack SquareVia (shape (rect F.Cu 0 0 1 1)) (attach off))\n";
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"PWR", {"R1-1", "R2-1"}}, {"SIG", {"R1-2", "R2-2"}}, {"OTHER", {}}};
    s.classes =
        "    (class power PWR UNKNOWN (circuit (use_via \"Via[0-3]_800:400_um\")) (rule (width 600) (clearance 300)))\n"
        "    (class micro SIG (circuit (use_via \"Via[0-1]_400:200_um\")) (rule (width 200)))\n"
        "    (class bad OTHER (circuit (use_via SquareVia)))\n";
    s.wiring =
        "    (wire (path F.Cu 250 1000 1000 2000 1000) (net PWR) (type protect))\n"
        "    (wire (path Bogus 250 1000 1000 2000 1000) (net PWR))\n"
        "    (via \"Via[0-3]_600:300_um\" 3000 3000 (net SIG))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    const Net& pwr = b.nets[b.net_index("PWR")];
    const Net& sig = b.nets[b.net_index("SIG")];
    CHECK(pwr.width == 600);
    CHECK(pwr.clearance == 300);
    CHECK(pwr.class_name == "power");
    CHECK(b.vias[pwr.via].name == "Via[0-3]_800:400_um");
    CHECK(sig.width == 200);
    CHECK(sig.clearance == 200);
    CHECK(b.vias[sig.via].name == "Via[0-3]_600:300_um");  // partial span rejected
    CHECK(has_warning(b, "is not a through via"));
    CHECK(has_warning(b, "not a set of circles"));
    REQUIRE(b.fixed_wires.size() == 1);
    CHECK(b.fixed_wires[0].pts.size() == 2);
    CHECK(has_warning(b, "existing wire on unknown layer"));
    REQUIRE(b.fixed_vias.size() == 1);
    CHECK(b.fixed_vias[0].net == b.net_index("SIG"));
}

TEST_CASE("DSN: units, resolution and outline forms", "[dsn]") {
    const char* mm = R"((pcb t (resolution mil 10) (unit mm)
      (structure (layer TOP (type power)) (boundary (rect pcb 0 0 10 5)) (rule (width 0.2) (clearance 0.15)))
      (placement (component X (place Q1)))
      (library (image X (pin P 1 0 0)) (padstack P (shape (circle TOP 1))))
      (network (net N (pins Q1-1)))))";
    Board b = read_dsn(mm);
    CHECK(b.layers[0].power);
    CHECK(b.default_width == Approx(200));
    CHECK(b.boundaries[0].size() == 4);
    CHECK(b.outline_bbox().x1 == Approx(10000));
    CHECK(b.units_per_um() == Approx(10 / 25.4));
    CHECK(has_warning(b, "not placed"));
    CHECK(has_warning(b, "no usable through via") == false);  // single-pin net: no warning

    Board nb = read_dsn("(pcb t (structure (layer A)))");
    CHECK(has_warning(nb, "no board boundary"));
    CHECK(nb.units_per_um() == 10);  // default um 10
}

TEST_CASE("DSN: structural errors are reported", "[dsn]") {
    CHECK_THROWS_WITH(read_dsn("(session x)"), ContainsSubstring("not a Specctra design"));
    CHECK_THROWS_WITH(read_dsn("(pcb x)"), ContainsSubstring("missing (structure"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (structure))"), ContainsSubstring("no copper layers"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (unit furlong) (structure (layer a)))"), ContainsSubstring("unknown unit"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (resolution parsec 1) (structure (layer a)))"), ContainsSubstring("unknown resolution unit"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (resolution um 0) (structure (layer a)))"), ContainsSubstring("resolution must be positive"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (structure (layer a)) (library (image I (pin P 1 0))))"), ContainsSubstring("malformed (pin"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (structure (layer a)) (library (image I (pin P 1 a b))))"), ContainsSubstring("non-numeric position"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (structure (layer a)) (library (image I)) (placement (component I (place R1 x 0))))"),
                      ContainsSubstring("non-numeric position"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (structure (layer a)) (library (image I)) (placement (component I (place R1 0 0 front r))))"),
                      ContainsSubstring("non-numeric rotation"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (structure (layer a)) (library (image I)) (placement (component I (place))))"),
                      ContainsSubstring("without a reference"));
}

TEST_CASE("DSN: a width, clearance or diameter beyond KiCad's 32-bit range is rejected", "[dsn]") {
    // fuzz/regressions/huge-class-width.dsn: a class width of 4e46 um reached the router, which
    // cast its stamp radius in cells to int (undefined; the fuzz job's sanitizer stopped on it).
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
    s.nets = {{"N", {"A-1", "B-1"}}};
    REQUIRE_NOTHROW(read_dsn(krtest::make_dsn(s)));

    // Exact KiCad 32-bit nanometre limit: 2,147,483,647 nm (2147483.647 um) and 0 pass;
    // one nanometre above (2,147,483,648 nm) and negative lengths (including -1 nm) fail.
    s.classes = "    (class wide N (rule (width 2147483.647) (clearance 2147483.647)))\n";
    {
        const Board at_max = read_dsn(krtest::make_dsn(s));
        REQUIRE(at_max.nets.size() == 1);
        CHECK(at_max.nets[0].width == kMaxLengthUm);
        CHECK(at_max.nets[0].clearance == kMaxLengthUm);
    }
    s.classes = "    (class zero N (rule (width 0) (clearance 0)))\n";
    {
        const Board at_zero = read_dsn(krtest::make_dsn(s));
        REQUIRE(at_zero.nets.size() == 1);
        CHECK(at_zero.nets[0].width == 0.0);
        CHECK(at_zero.nets[0].clearance == 0.0);
    }
    for (const char* rule : {"(width 4e46)", "(width 2147483.648)", "(width 2147484)", "(width -0.001)", "(width -1)",
                             "(width -2147483.647)", "(width -2147483.648)", "(clearance 2147483.648)", "(clearance -0.001)",
                             "(clearance -1)", "(clearance 4e46)"}) {
        CAPTURE(rule);
        s.classes = std::string("    (class wide N (rule ") + rule + "))\n";
        CHECK_THROWS_WITH(read_dsn(krtest::make_dsn(s)), ContainsSubstring("out of range"));
    }
    s.classes.clear();

    // Unit conversion: exact 2,147,483,647 nm passes and 2,147,483,648 nm (one nm more) fails
    // after converting from each Specctra unit into micrometres.
    struct UnitBounds {
        const char* unit;
        const char* max_ok;
        const char* over_1nm;
        const char* neg_small;
    };
    const UnitBounds unit_cases[] = {
        {"um", "2147483.647", "2147483.648", "-0.001"},
        {"mm", "2147.483647", "2147.483648", "-0.000001"},
        {"cm", "214.7483647", "214.7483648", "-0.0000001"},
        {"mil", "84546.60027559055", "84546.60031496064", "-0.00004"},
        {"inch", "84.54660027559055", "84.54660031496063", "-0.00000004"},
    };
    auto unit_dsn = [](const char* unit, const std::string& width, const std::string& clearance,
                       const std::string& circle_d, const std::string& poly_ap, const std::string& path_w,
                       const std::string& wire_w) {
        return std::string("(pcb lim (resolution ") + unit + " 10) (unit " + unit +
               ")\n  (structure (layer F.Cu (type signal)) (boundary (rect pcb 0 0 20 10))"
               " (rule (width " + width + ") (clearance " + clearance + ")))\n"
               "  (library"
               " (padstack P (shape (circle F.Cu " + circle_d + "))"
               " (shape (polygon F.Cu " + poly_ap + " 0 0 1 0 1 1))"
               " (shape (path F.Cu " + path_w + " 0 0 1 0)))"
               " (image I (pin P 1 0 0)))\n"
               "  (placement (component I (place R1 2 2 front 0)))\n"
               "  (network (net N (pins R1-1)))\n"
               "  (wiring (wire (path F.Cu " + wire_w + " 1 1 2 1) (net N) (type protect)))\n)\n";
    };
    for (const auto& u : unit_cases) {
        CAPTURE(u.unit);
        const Board ok = read_dsn(unit_dsn(u.unit, u.max_ok, u.max_ok, u.max_ok, u.max_ok, u.max_ok, u.max_ok));
        CHECK(ok.default_width == kMaxLengthUm);
        CHECK(ok.default_clearance == kMaxLengthUm);
        REQUIRE(ok.fixed_wires.size() == 1);
        CHECK(ok.fixed_wires[0].width == kMaxLengthUm);
        for (const char* bad : {u.over_1nm, u.neg_small}) {
            CAPTURE(bad);
            CHECK_THROWS_WITH(read_dsn(unit_dsn(u.unit, bad, "0", "0", "0", "0", "0")), ContainsSubstring("out of range"));
            CHECK_THROWS_WITH(read_dsn(unit_dsn(u.unit, "0", bad, "0", "0", "0", "0")), ContainsSubstring("out of range"));
            CHECK_THROWS_WITH(read_dsn(unit_dsn(u.unit, "0", "0", bad, "0", "0", "0")), ContainsSubstring("out of range"));
            CHECK_THROWS_WITH(read_dsn(unit_dsn(u.unit, "0", "0", "0", bad, "0", "0")), ContainsSubstring("out of range"));
            CHECK_THROWS_WITH(read_dsn(unit_dsn(u.unit, "0", "0", "0", "0", bad, "0")), ContainsSubstring("out of range"));
            CHECK_THROWS_WITH(read_dsn(unit_dsn(u.unit, "0", "0", "0", "0", "0", bad)), ContainsSubstring("out of range"));
        }
    }

    // Encoded via drills: exact 2,147,483,647 nm passes across units; one nm more, negative,
    // malformed or non-finite values fail and name the offending padstack.
    for (const char* drill : {":2147483.648_um", ": 2147483.648_um", ":2147.483648_mm", ":214.7483648_cm",
                              ":84546.60031496064_mil", ":84.54660031496063_inch", ":3000_mm", ":-0.001_um",
                              ": -0.001_um", ":-0.000001_mm", ":-1_um", ": -1_um", ":1e309_um", ":1e308_mm",
                              ":12x_um", ":1e_um", ":._um", ":NaN_um", ":INF_um", ":inf_um", ":infinity_um",
                              ":-Infinity_um", ":nan_um", ":0x10_um"}) {
        CAPTURE(drill);
        auto dsn = krtest::make_dsn(s);
        for (std::size_t pos; (pos = dsn.find(":300_um")) != std::string::npos;)
            dsn.replace(pos, 7, drill);
        const std::string expected_ps = std::string("Via[0-1]_600") + drill;
        CHECK_THROWS_WITH(read_dsn(dsn),
                          ContainsSubstring("via drill length is out of range") &&
                              ContainsSubstring("padstack '" + expected_ps + "'"));
    }
    for (const auto& [drill, expected] :
         {std::pair{":info_um", 0.0}, {":nanometer_um", 0.0}, {": 300_um", 300.0}, {":0_um", 0.0},
          {":2147483.647_um", kMaxLengthUm}, {": 2147483.647_um", kMaxLengthUm},
          {":2147.483647_mm", kMaxLengthUm}, {":214.7483647_cm", kMaxLengthUm},
          {":84546.60027559055_mil", kMaxLengthUm}, {":84.54660027559055_inch", kMaxLengthUm}}) {
        CAPTURE(drill);
        auto dsn = krtest::make_dsn(s);
        for (std::size_t pos; (pos = dsn.find(":300_um")) != std::string::npos;)
            dsn.replace(pos, 7, drill);
        const Board named = read_dsn(dsn);
        REQUIRE_FALSE(named.vias.empty());
        CHECK(named.vias.front().drill == expected);
    }

    // Rule floors obey the same [0, 2147483.647 um] bounds.
    auto board = read_dsn(krtest::make_dsn(s));
    CHECK_NOTHROW(apply_rule_floors(board, {{RuleFloor::Target::Net, "N", kMaxLengthUm, kMaxLengthUm}}));
    CHECK(board.nets[0].width == kMaxLengthUm);
    CHECK(board.nets[0].clearance == kMaxLengthUm);
    CHECK_NOTHROW(apply_rule_floors(board, {{RuleFloor::Target::Net, "N", 0, 0}}));
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double bad : {2147483.648, 3000000.0, -0.001, -1.0, inf, -inf, nan}) {
        CAPTURE(bad);
        CHECK_THROWS_WITH(apply_rule_floors(board, {{RuleFloor::Target::Net, "N", bad, 0}}),
                          ContainsSubstring("rule floor length is out of range"));
        CHECK_THROWS_WITH(apply_rule_floors(board, {{RuleFloor::Target::Net, "N", 0, bad}}),
                          ContainsSubstring("rule floor length is out of range"));
    }
    s.width = 1e300;
    CHECK_THROWS_WITH(read_dsn(krtest::make_dsn(s)), ContainsSubstring("out of range"));
    s.width = 250;
    s.extra_library = "    (padstack Huge (shape (circle F.Cu 1e30)))\n";
    CHECK_THROWS_WITH(read_dsn(krtest::make_dsn(s)), ContainsSubstring("out of range"));
    s.extra_library.clear();
    s.wiring = "    (wire (path F.Cu 1e30 2000 2000 3000 2000) (net N) (type protect))\n";
    CHECK_THROWS_WITH(read_dsn(krtest::make_dsn(s)), ContainsSubstring("out of range"));
}

TEST_CASE("DSN: out-of-range via drill error names the offending padstack", "[dsn]") {
    auto line_of = [](const std::string& text, const std::string& needle) -> int {
        const std::size_t pos = text.find(needle);
        REQUIRE(pos != std::string::npos);
        return 1 + static_cast<int>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(pos), '\n'));
    };

    const std::string good_via = "Via[0-1]_600:300_um";
    const std::string bad_over = "Via[0-1]_800:2147483.648_um";
    const std::string bad_neg = "Via[0-1]_800:-0.001_um";
    const std::string bad_ws = "Via[0-1]_800: -1_um";

    SECTION("valid default via plus out-of-range class use_via names only the class padstack") {
        krtest::BoardSpec s;
        s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
        s.nets = {{"N", {"A-1", "B-1"}}};
        s.extra_library = "    (padstack \"" + bad_over + "\" (shape (circle F.Cu 800)) (shape (circle B.Cu 800)) (attach off))\n";
        s.classes = "    (class hv N (circuit (use_via \"" + bad_over + "\")))\n";
        const std::string dsn = krtest::make_dsn(s);
        const int expected_line = line_of(dsn, "(padstack \"" + bad_over + "\"");
        try {
            (void)read_dsn(dsn);
            FAIL("expected ParseError for out-of-range class via drill");
        } catch (const ParseError& e) {
            const std::string msg = e.what();
            CHECK(e.line() == expected_line);
            CHECK(msg.find("via drill length is out of range") != std::string::npos);
            CHECK(msg.find("padstack '" + bad_over + "'") != std::string::npos);
            CHECK(msg.find(good_via) == std::string::npos);
        }
    }

    SECTION("out-of-range default via plus valid class use_via names only the default padstack") {
        krtest::BoardSpec s;
        s.with_via = false;
        s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
        s.nets = {{"N", {"A-1", "B-1"}}};
        s.extra_structure = "    (via \"" + bad_neg + "\")\n";
        s.extra_library = "    (padstack \"" + bad_neg + "\" (shape (circle F.Cu 800)) (shape (circle B.Cu 800)) (attach off))\n";
        s.classes = "    (class ok N (circuit (use_via \"" + good_via + "\")))\n";
        const std::string dsn = krtest::make_dsn(s);
        const int expected_line = line_of(dsn, "(padstack \"" + bad_neg + "\"");
        try {
            (void)read_dsn(dsn);
            FAIL("expected ParseError for out-of-range default via drill");
        } catch (const ParseError& e) {
            const std::string msg = e.what();
            CHECK(e.line() == expected_line);
            CHECK(msg.find("via drill length is out of range") != std::string::npos);
            CHECK(msg.find("padstack '" + bad_neg + "'") != std::string::npos);
            CHECK(msg.find(good_via) == std::string::npos);
        }
    }

    SECTION("two via padstacks in structure (via ...) report the offending one in either order") {
        for (bool bad_first : {false, true}) {
            CAPTURE(bad_first);
            krtest::BoardSpec s;
            s.with_via = false;
            s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
            s.nets = {{"N", {"A-1", "B-1"}}};
            s.extra_structure = bad_first ? ("    (via \"" + bad_over + "\" \"" + good_via + "\")\n")
                                          : ("    (via \"" + good_via + "\" \"" + bad_over + "\")\n");
            s.extra_library = "    (padstack \"" + bad_over + "\" (shape (circle F.Cu 800)) (shape (circle B.Cu 800)) (attach off))\n";
            const std::string dsn = krtest::make_dsn(s);
            const int expected_line = line_of(dsn, "(padstack \"" + bad_over + "\"");
            try {
                (void)read_dsn(dsn);
                FAIL("expected ParseError for out-of-range structure via drill");
            } catch (const ParseError& e) {
                const std::string msg = e.what();
                CHECK(e.line() == expected_line);
                CHECK(msg.find("via drill length is out of range") != std::string::npos);
                CHECK(msg.find("padstack '" + bad_over + "'") != std::string::npos);
                CHECK(msg.find(good_via) == std::string::npos);
            }
        }
    }

    SECTION("valid default via plus out-of-range wiring via with leading space names only the wiring padstack") {
        krtest::BoardSpec s;
        s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
        s.nets = {{"N", {"A-1", "B-1"}}};
        s.extra_library = "    (padstack \"" + bad_ws + "\" (shape (circle F.Cu 800)) (shape (circle B.Cu 800)) (attach off))\n";
        s.wiring = "    (via \"" + bad_ws + "\" 8000 5000 (net N))\n";
        const std::string dsn = krtest::make_dsn(s);
        const int expected_line = line_of(dsn, "(padstack \"" + bad_ws + "\"");
        try {
            (void)read_dsn(dsn);
            FAIL("expected ParseError for out-of-range wiring via drill");
        } catch (const ParseError& e) {
            const std::string msg = e.what();
            CHECK(e.line() == expected_line);
            CHECK(msg.find("via drill length is out of range") != std::string::npos);
            CHECK(msg.find("padstack '" + bad_ws + "'") != std::string::npos);
            CHECK(msg.find(good_via) == std::string::npos);
        }
    }

    SECTION("valid whitespace-prefixed and symbolic via padstacks coexist cleanly") {
        krtest::BoardSpec s;
        s.with_via = false;
        s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}};
        s.nets = {{"N0", {"A-1", "B-1"}}, {"N1", {}}, {"N2", {}}, {"N3", {}},
                  {"N4", {}}, {"N5", {}}, {"N6", {}}, {"N7", {}}};
        const std::pair<std::string, double> vias[] = {
            {"Via[0-1]_600:300_um", 300.0},
            {"Via[0-1]_700: 350_um", 350.0},
            {"Via[0-1]_720:\t400_um", 400.0},
            {"Via[0-1]_740: +250_um", 250.0},
            {"Via[0-1]_800:info_um", 0.0},
            {"Via[0-1]_820:nanometer_um", 0.0},
            {"Via[0-1]_840: std_um", 0.0},
            {"Via[0-1]_860:custom_um", 0.0},
        };
        s.extra_structure = "    (via \"" + vias[0].first + "\" \"" + vias[1].first + "\" MissingUnused SquareUnused)\n";
        s.extra_library = "    (padstack SquareUnused (shape (rect F.Cu 0 0 100 100)) (attach off))\n";
        for (std::size_t i = 1; i < std::size(vias); ++i) {
            s.extra_library += "    (padstack \"" + vias[i].first +
                               "\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n";
            s.classes += "    (class c" + std::to_string(i) + " N" + std::to_string(i) +
                         " (circuit (use_via \"" + vias[i].first + "\")))\n";
        }
        const Board b = read_dsn(krtest::make_dsn(s));
        CHECK(b.warnings.empty());
        for (std::size_t i = 0; i < std::size(vias); ++i) {
            const int ni = b.net_index("N" + std::to_string(i));
            REQUIRE(ni >= 0);
            const int vi = b.nets[static_cast<std::size_t>(ni)].via;
            REQUIRE(vi >= 0);
            CHECK(b.vias[static_cast<std::size_t>(vi)].name == vias[i].first);
            CHECK(b.vias[static_cast<std::size_t>(vi)].drill == vias[i].second);
        }
    }
}

namespace {
// A board with the awkward references KiCad 10.0.8 was seen to export (plan item 37): the
// images hold pins "A-1", "B 2" and "-2", and the parts are TA-101, "R 7", -X, Q"1 and P1.
krtest::BoardSpec quoted_parts() {
    krtest::BoardSpec s;
    s.w = 40000;
    s.extra_library =
        "    (image ODD2 (pin Round[A]Pad_1600_um \"A-1\" -2540 0) (pin Round[A]Pad_1600_um \"B 2\" 2540 0))\n"
        "    (image NEG2 (pin Round[A]Pad_1600_um 1 -2540 0) (pin Round[A]Pad_1600_um -2 2540 0))\n";
    s.comps = {{"THT2", "\"TA-101\"", 5000, 5000}, {"THT2", "\"R 7\"", 15000, 5000},  {"NEG2", "-X", 25000, 5000},
               {"THT2", "Q\"1", 35000, 5000},      {"ODD2", "P1", 5000, 2000},        {"ODD2", "\"R-7\"", 15000, 2000},
               {"THT2", "BDM_PORT101", 25000, 2000}};
    return s;
}
int net_of(const Board& b, const std::string& ref, const std::string& pin) {
    const Pad* p = find_pad(b, ref, pin);
    return p ? p->net : -2;
}
}  // namespace

TEST_CASE("DSN: a pin reference with a quoted component, a quoted pin, or both", "[dsn][pinref]") {
    krtest::BoardSpec s = quoted_parts();
    // Each line is a (pins ...) list as KiCad wrote it for such a board.
    s.nets = {{"Net-(P3-P1)", {"\"TA-101\"-1", "P1-\"A-1\"", "BDM_PORT101-1"}},
              {"GND", {"\"TA-101\"-2", "-X--2", "P1-\"B 2\"", "Q\"1-1"}},
              {"Net-(P2-P1)", {"\"R 7\"-\"1\"", "-X-1", "\"R-7\"-\"A-1\""}},
              {"Net-(P1-PM)", {"\"R 7\"-2", "Q\"1-2", "\"R-7\"-\"B 2\""}}};
    Board b = read_dsn(krtest::make_dsn(s));
    CHECK(b.warnings.empty());
    CHECK(b.pins_not_found.empty());
    CHECK(b.connections_not_attempted == 0);
    CHECK(net_of(b, "TA-101", "1") == 0);
    CHECK(net_of(b, "P1", "A-1") == 0);
    CHECK(net_of(b, "BDM_PORT101", "1") == 0);
    CHECK(net_of(b, "TA-101", "2") == 1);
    CHECK(net_of(b, "-X", "-2") == 1);
    CHECK(net_of(b, "P1", "B 2") == 1);
    CHECK(net_of(b, "Q\"1", "1") == 1);
    CHECK(net_of(b, "R 7", "1") == 2);
    CHECK(net_of(b, "-X", "1") == 2);
    CHECK(net_of(b, "R-7", "A-1") == 2);
    CHECK(net_of(b, "R 7", "2") == 3);
    CHECK(net_of(b, "Q\"1", "2") == 3);
    CHECK(net_of(b, "R-7", "B 2") == 3);
    CHECK(b.nets[0].pads.size() == 3);
    CHECK(b.nets[1].pads.size() == 4);
    CHECK(b.nets[2].pads.size() == 3);
    CHECK(b.nets[3].pads.size() == 3);
    CHECK(net_of(b, "BDM_PORT101", "2") == -1);  // the one pad no net names
}

TEST_CASE("DSN: quotes after a hyphen in a placement ID are literal", "[dsn][pinref]") {
    krtest::BoardSpec s;
    s.comps = {{"TP1", "-\"A\"", 5000, 5000}, {"TP1", "R-\"B\"", 15000, 5000}};
    s.nets = {{"N", {"-\"A\"-1", "R-\"B\"-\"1\""}}};
    Board b = read_dsn(krtest::make_dsn(s));
    CHECK(b.pins_not_found.empty());
    CHECK(net_of(b, "-\"A\"", "1") == 0);
    CHECK(net_of(b, "R-\"B\"", "1") == 0);
}

TEST_CASE("DSN: coldfire's net with the quoted part TA-101 keeps both pads", "[dsn][pinref]") {
    // The line of KiCad's kit-dev-coldfire-xilinx_5213 demo that lost a connection: the reader
    // took `"TA-101"-1` for the two pins `TA-101` and `-1` and found neither.
    Board b = read_dsn(
        "(pcb x (parser (string_quote \")) (structure (layer F.Cu))"
        " (library (image I (pin P 26 0 0)) (image T (pin P 1 0 0)) (padstack P (shape (circle F.Cu 10))))"
        " (placement (component I (place BDM_PORT101 0 0 front 0)) (component T (place \"TA-101\" 83439 -138557 front -90 (PN CONN_1))))"
        " (network (net \"Net-(BDM_PORT101-P22-Pad26)\"\n      (pins BDM_PORT101-26 \"TA-101\"-1)\n    )))");
    REQUIRE(b.nets.size() == 1);
    CHECK(b.nets[0].pads.size() == 2);
    CHECK(net_of(b, "BDM_PORT101", "26") == 0);
    CHECK(net_of(b, "TA-101", "1") == 0);
    CHECK_FALSE(has_warning(b, "not found"));
    CHECK(b.pins_not_found.empty());
    CHECK(b.connections_not_attempted == 0);
}

TEST_CASE("DSN: a quoted id fixes the split; a bare or wholly quoted reference tries each hyphen", "[dsn][pinref]") {
    krtest::BoardSpec s;
    s.extra_library = "    (image AB (pin Round[A]Pad_1600_um B-1 0 0) (pin Round[A]Pad_1600_um 1@1 3000 0)"
                      " (pin Round[A]Pad_1600_um 1@2 6000 0))\n";
    // Two parts whose "REF-PIN" spell the same text: A with pin B-1, and A-B with pin 1.
    s.comps = {{"AB", "A", 3000, 5000}, {"TP1", "\"A-B\"", 12000, 5000}, {"AB", "\"C-D\"", 3000, 8000}};
    SECTION("quoted component") {
        s.nets = {{"N", {"\"A-B\"-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        CHECK(net_of(b, "A-B", "1") == 0);
        CHECK(net_of(b, "A", "B-1") == -1);
    }
    SECTION("quoted pin") {
        s.nets = {{"N", {"A-\"B-1\""}}};
        Board b = read_dsn(krtest::make_dsn(s));
        CHECK(net_of(b, "A", "B-1") == 0);
        CHECK(net_of(b, "A-B", "1") == -1);
    }
    SECTION("bare: the first hyphen that names a pad") {
        s.nets = {{"N", {"A-B-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        CHECK(net_of(b, "A", "B-1") == 0);
        CHECK(net_of(b, "A-B", "1") == -1);
    }
    SECTION("the whole reference quoted") {
        s.nets = {{"N", {"\"A-B-1\""}}, {"M", {"\"C-D-B-1\""}}};
        Board b = read_dsn(krtest::make_dsn(s));
        CHECK(net_of(b, "A", "B-1") == 0);
        CHECK(net_of(b, "C-D", "B-1") == 1);
        CHECK(b.pins_not_found.empty());
    }
    SECTION("a quoted component's duplicate pads all join the net") {
        s.nets = {{"N", {"\"C-D\"-1", "A-\"1\""}}};
        Board b = read_dsn(krtest::make_dsn(s));
        CHECK(net_of(b, "C-D", "1@1") == 0);
        CHECK(net_of(b, "C-D", "1@2") == 0);
        CHECK(net_of(b, "A", "1@1") == 0);
        CHECK(b.nets[0].pads.size() == 4);
    }
    SECTION("a quoted id is taken whole: no other hyphen is tried") {
        // "A"-B-1 names part A, pin B-1; "A-B"-"1" is there; "A"-"B" and A-B-"2" are not.
        s.nets = {{"N", {"\"A\"-B-1", "\"A-B\"-\"1\""}}, {"M", {"\"A\"-\"B\"", "A-B-\"2\"", "\"C\"-D-B-1"}}};
        Board b = read_dsn(krtest::make_dsn(s));
        CHECK(b.nets[0].pads.size() == 2);
        CHECK(b.nets[1].pads.empty());
        REQUIRE(b.pins_not_found.size() == 3);
        CHECK(b.pins_not_found[0].pin == "A-B");
        CHECK(b.pins_not_found[1].pin == "A-B-2");
        CHECK(b.pins_not_found[2].pin == "C-D-B-1");
    }
}

TEST_CASE("DSN: a bare pin alias resolves even when every image pin has an explicit net", "[dsn][pinref][pin_alias]") {
    krtest::BoardSpec s;
    s.extra_library = "    (image COPIES (pin Rect[T]Pad_800x1000_um EP@1 0 0)"
                      " (pin Rect[T]Pad_800x1000_um EP@2 2000 0))\n";
    s.comps = {{"COPIES", "J1", 4000, 5000}, {"COPIES", "J2", 12000, 5000}};
    // J1's copies belong to one net. J2's are split across nets. Neither image has a literal EP.
    s.nets = {{"Shield", {"J1-EP", "J1-EP@1", "J1-EP@2", "J2-EP@1"}},
              {"Return", {"J2-EP@2", "J2-EP"}}};
    const Board b = read_dsn(krtest::make_dsn(s));
    CHECK(b.pins_not_found.empty());
    CHECK(b.connections_not_attempted == 0);
    CHECK(b.warnings.empty());
    REQUIRE(b.nets.size() == 2);
    CHECK(b.nets[0].pads == std::vector<int>{0, 1, 2});
    CHECK(b.nets[1].pads == std::vector<int>{3});
    CHECK(net_of(b, "J1", "EP@1") == 0);
    CHECK(net_of(b, "J1", "EP@2") == 0);
    CHECK(net_of(b, "J2", "EP@1") == 0);
    CHECK(net_of(b, "J2", "EP@2") == 1);
}

TEST_CASE("DSN: a pin that is not found is counted, with the connections it costs", "[dsn][pinref]") {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"full", {"R1-1", "R2-1"}},             // nothing missing
              {"one short", {"R1-2", "R2-2", "X-1"}},  // 3 pins, 2 found: 1 of its 2 connections
              {"alone", {"NOPE-1"}},                   // 1 pin: no connection to lose
              {"none", {"A-1", "\"B-2\"-3", "C"}},     // 3 pins, none found: both connections
              {"empty", {}}};
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.pins_not_found.size() == 5);
    CHECK(b.connections_not_attempted == 3);
    CHECK(b.pins_not_found[0].net == 1);
    CHECK(b.pins_not_found[0].pin == "X-1");
    CHECK(b.pins_not_found[1].net == 2);
    CHECK(b.pins_not_found[1].pin == "NOPE-1");
    CHECK(b.pins_not_found[2].net == 3);
    CHECK(b.pins_not_found[3].pin == "B-2-3");
    CHECK(b.pins_not_found[4].pin == "C");  // no hyphen at all
    CHECK(b.nets[1].pads.size() == 2);
    CHECK(b.nets[3].pads.empty());
    // each is still a warning, in the reader's words
    CHECK(has_warning(b, "net one short: pin X-1 not found"));
    CHECK(has_warning(b, "net none: pin B-2-3 not found"));
    CHECK(b.warnings.size() == 5);

    // Two pins of one net missing beside one found: two connections. A part that is listed
    // and not placed loses its pins the same way.
    Board c = read_dsn(
        "(pcb x (structure (layer a)) (library (image I (pin P 1 0 0)) (padstack P (shape (circle a 10))))"
        " (placement (component I (place R1 0 0) (place R2)))"
        " (network (net N (pins R1-1 R2-1 R3-1))))");
    CHECK(has_warning(c, "component R2 is not placed"));
    CHECK(c.pins_not_found.size() == 2);
    CHECK(c.connections_not_attempted == 2);
    // A board with no network section has none.
    Board e = read_dsn("(pcb x (structure (layer a)))");
    CHECK(e.pins_not_found.empty());
    CHECK(e.connections_not_attempted == 0);
}

TEST_CASE("DSN: odd but recoverable content", "[dsn]") {
    Board b = read_dsn(
        "(pcb x (structure (layer a) (via Nope) (keepout \"\" (polygon nolayer 0 0 0 1 0 1 1)))"
        " (placement (component Missing (place R1 0 0)))"
        " (network (net N (pins R1-1)) (net M (pins Q-1 Q-2))))");
    CHECK(has_warning(b, "component image 'Missing'"));
    CHECK(has_warning(b, "keepout on unknown layer"));
    CHECK(has_warning(b, "via padstack 'Nope' not found"));
    Board c = read_dsn(
        "(pcb x (structure (layer a)) (library (image I (pin P 1 0 0)) (padstack P (shape (circle a 10))))"
        " (placement (component I (place R1 0 0)))"
        " (network (net N (pins R1-1)) (net M (pins R1-1))))");
    CHECK(has_warning(c, "listed in more than one net"));
}

TEST_CASE("via drill parsing and file reading", "[dsn]") {
    CHECK(via_drill_from_name("Via[0-1]_600:300_um") == 300);
    CHECK(via_drill_from_name("Via[0-3]_25:12_mil") == Approx(12 * 25.4));
    CHECK(via_drill_from_name("Via[0-1]_600_um") == 0);
    CHECK(via_drill_from_name("Via[0-1]_600:abc_um") == 0);
    CHECK(via_drill_from_name("Via:300_parsec") == 0);
    CHECK(via_drill_from_name("plain") == 0);
    CHECK(unit_to_um("cm") == 10000);
    CHECK(unit_to_um("inch") == 25400);
    CHECK(unit_to_um("x") == 0);
    CHECK_THROWS(read_file("/definitely/not/here.dsn"));
    std::string path = "kr_test_read_file.tmp";
    { std::ofstream(path) << "hello"; }
    CHECK(read_file(path) == "hello");
    std::remove(path.c_str());
}

TEST_CASE("DSN: copper pours are read as planes with windows", "[dsn]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 5000, 5000}};
    s.nets = {{"GND", {"U1-1"}}};
    s.extra_structure =
        "    (plane GND (polygon B.Cu 0  100 100  19900 100  19900 9900  100 9900  100 100)"
        " (window (polygon B.Cu 0  8000 4000  9000 4000  9000 5000  8000 5000)))\n"
        "    (plane NOPE (polygon B.Cu 0  0 0  1 0  1 1))\n"
        "    (plane GND (polygon Mystery.Cu 0  0 0  1 0  1 1))\n"
        "    (plane GND (circle B.Cu 1000))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.planes.size() == 1);
    const Plane& p = b.planes[0];
    CHECK(p.net == b.net_index("GND"));
    CHECK(p.layer == b.layer_index("B.Cu"));
    CHECK(p.outline.size() == 4);  // closing point dropped
    REQUIRE(p.windows.size() == 1);
    CHECK(p.windows[0].size() == 4);
    auto warned = [&](const std::string& text) {
        for (const auto& w : b.warnings)
            if (w.find(text) != std::string::npos) return true;
        return false;
    };
    CHECK(warned("unknown net 'NOPE'"));
    CHECK(warned("unknown layer 'Mystery.Cu'"));
    CHECK(warned("no polygon outline"));
}

TEST_CASE("rule floors: glob matching", "[dsn][floors]") {
    CHECK(glob_match("HV", "HV"));
    CHECK_FALSE(glob_match("HV", "HV2"));
    CHECK(glob_match("HV*", "HV"));
    CHECK(glob_match("HV*", "HV_BUS"));
    CHECK(glob_match("*BUS", "HV_BUS"));
    CHECK(glob_match("H?_*", "HV_BUS"));
    CHECK_FALSE(glob_match("H?_*", "H_BUS"));
    CHECK(glob_match("*", ""));
    CHECK_FALSE(glob_match("?", ""));
    CHECK(glob_match("a*b*c", "a__b__b__c"));
    CHECK_FALSE(glob_match("a*b*c", "a__b__b__d"));
    CHECK(glob_match("/HV+", "/HV+"));  // KiCad hierarchical net names are literal
    CHECK(glob_match("power", "POWER"));  // case is ignored, as in KiCad's rule conditions
    CHECK(glob_match("Po*R", "pOwEr"));
    CHECK_FALSE(glob_match("power", "POWER", /*case_sensitive=*/true));
    CHECK(glob_match("a*", "a*"));
    CHECK(glob_match("*", "*"));
    CHECK_FALSE(glob_match("a", "*"));  // a literal can't match a star in the text
}

TEST_CASE("rule floors: composite class names match any part", "[dsn][floors]") {
    CHECK(class_matches("POWER", "POWER,power"));
    CHECK(class_matches("power", "POWER,power"));
    CHECK(class_matches("POWER,power", "POWER,power"));
    CHECK(class_matches("P*", "HV,Power"));
    CHECK_FALSE(class_matches("POW", "POWER,power"));
    // KiCad's DSN export calls the Default class kicad_default; rules still say Default.
    CHECK(class_matches("Default", "kicad_default"));
    CHECK(class_matches("default", "KICAD_DEFAULT"));
    CHECK(class_matches("Def*", "kicad_default"));
    CHECK(class_matches("Default", "HV,kicad_default"));
    CHECK(class_matches("kicad_default", "kicad_default"));
    CHECK_FALSE(class_matches("Default", "kicad_defaults"));
    CHECK_FALSE(class_matches("Power", "kicad_default"));
    CHECK(class_matches("POWER", "power"));  // KiCad's DRC: NetClass == 'POWER' holds for class "power"
    CHECK_FALSE(class_matches("HV", "kicad_default"));
    CHECK_FALSE(class_matches("", "A,,B"));  // empty parts never match an empty pattern
    CHECK(class_matches("B", "A,,B"));
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"GND", {"R1-1", "R2-1"}}};
    s.classes = "    (class POWER,power GND (rule (width 600) (clearance 200)))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.nets[b.net_index("GND")].class_name == "POWER,power");
    CHECK(apply_rule_floors(b, {{RuleFloor::Target::Class, "POWER", 800, 0}}).empty());
    CHECK(b.nets[b.net_index("GND")].width == 800);
}

TEST_CASE("rule floors: raise matched nets, never lower, report unused floors", "[dsn][floors]") {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}, {"THT2", "R3", 10000, 2000}};
    s.nets = {{"HV_A", {"R1-1", "R2-1"}}, {"HV_B", {"R1-2", "R2-2"}}, {"SIG", {"R3-1", "R3-2"}}};
    s.classes = "    (class HV HV_A HV_B (rule (width 400) (clearance 300)))\n"
                "    (class kicad_default SIG (rule (width 250) (clearance 200)))\n";  // as KiCad exports Default
    Board b = read_dsn(krtest::make_dsn(s));
    const int a = b.net_index("HV_A"), hb = b.net_index("HV_B"), sig = b.net_index("SIG");
    std::vector<RuleFloor> floors(4);
    floors[0] = {RuleFloor::Target::Class, "H*", 0, 2500};       // clearance floor on the class
    floors[1] = {RuleFloor::Target::Net, "HV_B", 300, 0};        // below the class width: no change
    floors[2] = {RuleFloor::Target::Net, "SIG", 800, 100};      // width up, clearance not lowered
    floors[3] = {RuleFloor::Target::Class, "nope", 1000, 1000};  // matches nothing
    auto warn = apply_rule_floors(b, floors);
    REQUIRE(warn.size() == 1);
    CHECK_THAT(warn[0], Catch::Matchers::ContainsSubstring("net class 'nope' matches no net"));
    CHECK(b.nets[a].clearance == 2500);
    CHECK(b.nets[a].width == 400);
    CHECK(b.nets[a].min_width == 0);
    CHECK(b.nets[hb].clearance == 2500);
    CHECK(b.nets[hb].width == 400);
    CHECK(b.nets[hb].min_width == 300);
    CHECK(b.nets[sig].width == 800);
    CHECK(b.nets[sig].min_width == 800);
    CHECK(b.nets[sig].clearance == 200);  // never lowered
    floors = {{RuleFloor::Target::Net, "gone", 0, 5}};
    CHECK_THAT(apply_rule_floors(b, floors).at(0), Catch::Matchers::ContainsSubstring("net 'gone' matches no net"));
    // A rule on KiCad's Default class reaches the nets the DSN puts in kicad_default.
    REQUIRE(b.nets[sig].class_name == "kicad_default");
    CHECK(apply_rule_floors(b, {{RuleFloor::Target::Class, "Default", 0, 2000}}).empty());
    CHECK(b.nets[sig].clearance == 2000);
    CHECK(b.nets[a].clearance == 2500);  // HV: not in Default, already above
}

TEST_CASE("DSN: graphic copper and solder-mask keepouts parse labels, clearance and allowed net", "[dsn][keepout]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 3000, 5000}, {"SMD1", "U2", 17000, 5000}};
    s.nets = {{"/pwr/GND", {"U1-1", "U2-1"}}};
    // UTF-8 hex of "/pwr/GND": 2f7077722f474e44
    s.extra_structure =
        "    (keepout \"kr_graphic|copper|RP1|B.Cu\" (polygon B.Cu 0 5000 4000 6000 4000 6000 6000 5000 6000 5000 4000))\n"
        "    (keepout \"kr_graphic|copper|board|F.Cu|net=2f7077722f474e44\" (polygon F.Cu 0 7000 4000 8000 4000 8000 6000 7000 6000 7000 4000))\n"
        "    (keepout \"kr_graphic|mask|RP1|B.Mask\" (polygon B.Cu 0 9000 4000 10000 4000 10000 6000 9000 6000 9000 4000) (rule (clearance 50) (clearance 120 (type via_via))))\n"
        "    (keepout \"kr_graphic|mask|U1|F.Mask|net=2f7077722f474e44\" (polygon F.Cu 0 11000 4000 12000 4000 12000 6000 11000 6000 11000 4000) (rule (clearance 0)))\n"
        "    (keepout \"kr_graphic|mask|board|F.Mask|net=zzzz\" (polygon signal 0 13000 4000 14000 4000 14000 6000 13000 6000 13000 4000))\n"
        "    (keepout \"kr_graphic|unknown|X|F.Cu\" (polygon F.Cu 0 15000 4000 16000 4000 16000 6000 15000 6000 15000 4000))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.keepouts.size() == 6);
    // 0: footprint copper graphic -> ordinary Keepout::Kind::All with descriptive label
    CHECK(b.keepouts[0].kind == Keepout::Kind::All);
    CHECK(b.keepouts[0].layer == 1);
    CHECK(b.keepouts[0].clearance < 0);
    CHECK(b.keepouts[0].allowed_net == -1);
    CHECK(b.keepouts[0].name == "footprint RP1 B.Cu copper graphic");
    // 1: board-level copper graphic
    CHECK(b.keepouts[1].kind == Keepout::Kind::All);
    CHECK(b.keepouts[1].name == "board F.Cu copper graphic");
    CHECK(b.keepouts[1].allowed_net == b.net_index("/pwr/GND"));
    // 2: multi-net mask graphic -> Keepout::Kind::Mask with 50 um mask clearance
    CHECK(b.keepouts[2].kind == Keepout::Kind::Mask);
    CHECK(b.keepouts[2].layer == 1);
    CHECK(b.keepouts[2].clearance == Approx(50.0));
    CHECK(b.keepouts[2].via_clearance == Approx(120.0));
    CHECK(b.keepouts[2].allowed_net == -1);
    CHECK(b.keepouts[2].name == "footprint RP1 B.Mask mask graphic");
    // 3: single-net mask graphic -> resolved to net 0 ("/pwr/GND")
    CHECK(b.keepouts[3].kind == Keepout::Kind::Mask);
    CHECK(b.keepouts[3].layer == 0);
    CHECK(b.keepouts[3].clearance == Approx(0.0));
    CHECK(b.keepouts[3].allowed_net == b.net_index("/pwr/GND"));
    CHECK(b.keepouts[3].name == "footprint U1 F.Mask mask graphic");
    // 4: invalid hex net falls back safely to -1, omitted rule defaults to 0, and Mask is never a board cutout
    CHECK(b.keepouts[4].kind == Keepout::Kind::Mask);
    CHECK(b.keepouts[4].clearance == Approx(0.0));
    CHECK(b.keepouts[4].allowed_net == -1);
    CHECK(b.cutouts.empty());
    // 5: unknown graphic kind stays ordinary Keepout::Kind::All
    CHECK(b.keepouts[5].kind == Keepout::Kind::All);
    CHECK(b.keepouts[5].name == "kr_graphic|unknown|X|F.Cu");
    for (const auto& k : b.keepouts) CHECK_FALSE(k.claimable);
}

TEST_CASE("DSN: a mask aperture that exposes no net is claimable, never one with a net or on copper", "[dsn][keepout]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 3000, 5000}, {"SMD1", "U2", 17000, 5000}};
    s.nets = {{"GND", {"U1-1", "U2-1"}}};
    // UTF-8 hex of "GND": 474e44
    s.extra_structure =
        "    (keepout \"kr_graphic|mask|LOGO1|B.Mask|claim\" (polygon B.Cu 0 9000 4000 10000 4000 10000 6000 9000 6000 9000 4000) (rule (clearance 0)))\n"
        "    (keepout \"kr_graphic|mask|U1|F.Mask|net=474e44|claim\" (polygon F.Cu 0 11000 4000 12000 4000 12000 6000 11000 6000 11000 4000))\n"
        "    (keepout \"kr_graphic|copper|LOGO2|F.Cu|claim\" (polygon F.Cu 0 13000 4000 14000 4000 14000 6000 13000 6000 13000 4000))\n"
        "    (keepout \"kr_graphic|mask|LOGO3|B.Mask|claimed\" (polygon B.Cu 0 15000 4000 16000 4000 16000 6000 15000 6000 15000 4000))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.keepouts.size() == 4);
    CHECK(b.keepouts[0].kind == Keepout::Kind::Mask);
    CHECK(b.keepouts[0].claimable);
    CHECK(b.keepouts[0].allowed_net == -1);
    CHECK(b.keepouts[0].name == "footprint LOGO1 B.Mask mask graphic");
    // A net already exposed owns the aperture: the flag is ignored.
    CHECK_FALSE(b.keepouts[1].claimable);
    CHECK(b.keepouts[1].allowed_net == b.net_index("GND"));
    // Copper graphics are never claimable; nor is an unknown suffix.
    CHECK(b.keepouts[2].kind == Keepout::Kind::All);
    CHECK_FALSE(b.keepouts[2].claimable);
    CHECK_FALSE(b.keepouts[3].claimable);
}

TEST_CASE("DSN: keepout (window ...) cutouts preserve shapes, layers, transforms and warnings", "[dsn][keepout]") {
    krtest::BoardSpec s;
    s.layers = 4;
    s.w = 30000;
    s.h = 20000;
    s.extra_structure =
        // Polygon keepout with two windows (polygon + circle) and optional window id.
        "    (keepout \"\" (polygon F.Cu 0  0 0  30000 0  30000 20000  0 20000  0 0)"
        " (window (polygon F.Cu 0  2000 2000  12000 2000  12000 18000  2000 18000  2000 2000))"
        " (window \"c1\" (circle F.Cu 6000 20000 10000)))\n"
        // via_keepout with rect window listed before outer, plus wire_keepout with path window.
        "    (via_keepout \"\" (window (rect signal 4000 4000 8000 8000)) (rect signal 1000 1000 11000 11000))\n"
        "    (wire_keepout \"\" (rect B.Cu 0 0 30000 20000) (window (path B.Cu 2000  5000 5000  15000 5000)))\n"
        // Multi-layer keepout block: F.Cu window must only cut F.Cu, not B.Cu.
        "    (keepout \"\" (rect F.Cu 0 0 5000 5000) (rect B.Cu 0 0 5000 5000)"
        " (window (rect F.Cu 1000 1000 4000 4000)))\n"
        // All-layer signal keepout with F.Cu-only window expands per layer; signal+signal stays layer -1 and is not a board cutout.
        "    (keepout \"\" (rect signal 0 0 4000 4000) (window (rect F.Cu 1000 1000 3000 3000)))\n"
        "    (keepout \"\" (rect signal 10000 0 14000 4000) (window (rect signal 11000 1000 13000 3000)))\n"
        // Solid signal keepout still counts as a board cutout.
        "    (keepout \"\" (rect signal 20000 0 22000 2000))\n"
        // A rule area with an inapplicable window still blocks copper, but is not a board cutout.
        "    (keepout \"\" (rect signal 23000 0 25000 2000) (window (rect power 23500 500 24500 1500)))\n"
        // Malformed windows emit warnings without crashing.
        "    (keepout \"\" (rect F.Cu 0 0 1000 1000)"
        " (window (polygon Bad.Cu 0  100 100  900 100  900 900))"
        " (window (qarc F.Cu 100 0 0 1 1 2 2)))\n";
    // Image keepout with window placed on back side with 90 deg rotation.
    s.extra_library =
        "    (image KOIMG (pin Round[A]Pad_1600_um 1 0 0)"
        " (keepout \"\" (rect F.Cu -2000 -1000 2000 1000) (window (rect F.Cu -1000 -500 1000 500))))\n";
    s.comps = {{"KOIMG", "K1", 15000, 10000, "back", 90}};
    s.nets = {{"N", {"K1-1"}}};

    const Board b = read_dsn(krtest::make_dsn(s));
    CHECK(has_warning(b, "keepout window on unknown layer 'Bad.Cu'"));
    CHECK(has_warning(b, "keepout window: unsupported shape 'qarc'"));

    // Only the solid signal keepout is a board cutout.
    REQUIRE(b.cutouts.size() == 1);
    CHECK(b.cutouts[0].holes.empty());
    CHECK_FALSE(point_in_shape({24000, 1000}, b.cutouts.front()));

    // First structure keepout: F.Cu polygon with 2 holes (polygon + circle).
    REQUIRE(b.keepouts.size() >= 10);
    CHECK(b.keepouts[9].layer == -1);
    CHECK(point_in_shape({24000, 1000}, b.keepouts[9].shape));
    const Keepout& k0 = b.keepouts[0];
    CHECK(k0.kind == Keepout::Kind::All);
    CHECK(k0.layer == 0);
    REQUIRE(k0.shape.holes.size() == 2);
    CHECK(k0.shape.holes[0].kind == Shape::Kind::Polygon);
    CHECK(k0.shape.holes[1].kind == Shape::Kind::Circle);
    CHECK(k0.shape.holes[1].r == Approx(3000.0));
    CHECK_FALSE(point_in_shape({7000, 10000}, k0.shape));
    CHECK_FALSE(point_in_shape({20000, 10000}, k0.shape));
    CHECK(point_in_shape({1000, 10000}, k0.shape));

    // Multi-layer block: F.Cu has 1 hole, B.Cu has 0.
    CHECK(b.keepouts[1].layer == 0);
    CHECK(b.keepouts[1].shape.holes.size() == 1);
    CHECK(b.keepouts[2].layer == 3);
    CHECK(b.keepouts[2].shape.holes.empty());

    // Signal outer + F.Cu-only window expanded to 4 layers: only layer 0 gets the hole.
    CHECK(b.keepouts[3].layer == 0);
    CHECK(b.keepouts[3].shape.holes.size() == 1);
    CHECK(b.keepouts[4].layer == 1);
    CHECK(b.keepouts[4].shape.holes.empty());
    CHECK(b.keepouts[5].layer == 2);
    CHECK(b.keepouts[5].shape.holes.empty());
    CHECK(b.keepouts[6].layer == 3);
    CHECK(b.keepouts[6].shape.holes.empty());

    // Signal outer + signal window stays layer -1 with 1 hole.
    CHECK(b.keepouts[7].layer == -1);
    CHECK(b.keepouts[7].shape.holes.size() == 1);

    // Via and wire keepouts keep their windows.
    bool saw_via = false, saw_wire = false;
    for (const auto& k : b.keepouts) {
        if (k.kind == Keepout::Kind::Via) {
            saw_via = true;
            CHECK(k.layer == -1);
            REQUIRE(k.shape.holes.size() == 1);
            CHECK_FALSE(point_in_shape({6000, 6000}, k.shape));
            CHECK(point_in_shape({2000, 2000}, k.shape));
        } else if (k.kind == Keepout::Kind::Wire) {
            saw_wire = true;
            CHECK(k.layer == 3);
            REQUIRE(k.shape.holes.size() == 1);
            CHECK(k.shape.holes[0].kind == Shape::Kind::Capsule);
            CHECK_FALSE(point_in_shape({10000, 5000}, k.shape));
            CHECK(point_in_shape({10000, 9000}, k.shape));
        }
    }
    CHECK(saw_via);
    CHECK(saw_wire);

    // Back-side rotated image keepout flips F.Cu (0) -> B.Cu (3) and transforms both outer and hole:
    // local [-2000,2000]x[-1000,1000] mirrored+rot90+offset(15000,10000) -> [14000,16000]x[8000,12000];
    // hole [-1000,1000]x[-500,500] -> [14500,15500]x[9000,11000].
    const Keepout& img_ko = b.keepouts.back();
    CHECK(img_ko.kind == Keepout::Kind::All);
    CHECK(img_ko.layer == 3);
    REQUIRE(img_ko.shape.holes.size() == 1);
    CHECK_FALSE(point_in_shape({15000, 10000}, img_ko.shape));
    CHECK(dist_point_shape({15000, 10000}, img_ko.shape) == Approx(500.0));
    CHECK(point_in_shape({15000, 11500}, img_ko.shape));
    CHECK_FALSE(point_in_shape({15000, 12500}, img_ko.shape));
}

TEST_CASE("DSN: keepout (window ...) reserved layer names match copper layer type", "[dsn][keepout]") {
    // Three-layer board: F.Cu (signal, 0), In1.Cu (power, 1), B.Cu (signal, 2).
    const char* dsn = R"((pcb mixed_layers
      (resolution um 10) (unit um)
      (structure
        (layer F.Cu (type signal))
        (layer In1.Cu (type power))
        (layer B.Cu (type signal))
        (boundary (rect pcb 0 0 20000 20000))
        (keepout "" (rect F.Cu 0 0 10000 10000) (window (rect power 2000 2000 8000 8000)))
        (keepout "" (rect In1.Cu 0 0 10000 10000) (window (rect signal 2000 2000 8000 8000)))
        (keepout "" (rect In1.Cu 0 0 10000 10000) (window (rect power 2000 2000 8000 8000)))
        (keepout "" (rect F.Cu 0 0 10000 10000) (window (rect signal 2000 2000 8000 8000)))
        (keepout "" (rect F.Cu 0 0 10000 10000) (window (rect pcb 2000 2000 8000 8000)))
        (keepout "" (rect pcb 0 0 10000 10000) (window (rect signal 2000 2000 8000 8000)))
        (keepout "" (rect signal 0 0 10000 10000) (window (rect signal 2000 2000 8000 8000)))
      )
    ))";
    const Board b = read_dsn(dsn);
    CHECK(b.warnings.empty());
    REQUIRE(b.keepouts.size() == 10);

    // 0: F.Cu (signal) + power window -> disjoint, F.Cu stays solid (0 holes).
    CHECK(b.keepouts[0].layer == 0);
    CHECK(b.keepouts[0].shape.holes.empty());
    CHECK(dist_point_shape({5000, 5000}, b.keepouts[0].shape) == 0.0);

    // 1: In1.Cu (power) + signal window -> disjoint, In1.Cu stays solid (0 holes).
    CHECK(b.keepouts[1].layer == 1);
    CHECK(b.keepouts[1].shape.holes.empty());
    CHECK(dist_point_shape({5000, 5000}, b.keepouts[1].shape) == 0.0);

    // 2: In1.Cu (power) + power window -> matches, 1 hole.
    CHECK(b.keepouts[2].layer == 1);
    CHECK(b.keepouts[2].shape.holes.size() == 1);
    CHECK(dist_point_shape({5000, 5000}, b.keepouts[2].shape) == Approx(3000.0));

    // 3: F.Cu (signal) + signal window -> matches, 1 hole.
    CHECK(b.keepouts[3].layer == 0);
    CHECK(b.keepouts[3].shape.holes.size() == 1);

    // 4: F.Cu (signal) + pcb window -> matches, 1 hole.
    CHECK(b.keepouts[4].layer == 0);
    CHECK(b.keepouts[4].shape.holes.size() == 1);

    // 5..7: pcb outer + signal window -> F.Cu (1 hole), In1.Cu (0 holes, solid), B.Cu (1 hole).
    CHECK(b.keepouts[5].layer == 0);
    CHECK(b.keepouts[5].shape.holes.size() == 1);
    CHECK(b.keepouts[6].layer == 1);
    CHECK(b.keepouts[6].shape.holes.empty());
    CHECK(b.keepouts[7].layer == 2);
    CHECK(b.keepouts[7].shape.holes.size() == 1);

    // 8..9: signal outer + signal window -> F.Cu (1 hole) and B.Cu (1 hole) only (no In1.Cu).
    CHECK(b.keepouts[8].layer == 0);
    CHECK(b.keepouts[8].shape.holes.size() == 1);
    CHECK(b.keepouts[9].layer == 2);
    CHECK(b.keepouts[9].shape.holes.size() == 1);
}

TEST_CASE("KiCad local pad floors follow placed shapes and physical layers", "[dsn][pad-floor]") {
    krtest::BoardSpec spec;
    spec.nets = {{"A", {}}, {"B", {}}};
    std::string dsn = krtest::make_dsn(spec);
    const auto insertion = dsn.find("(host_cad");
    auto read_with = [&](const std::string& constants) {
        auto amended = dsn;
        amended.insert(insertion, constants);
        return read_dsn(amended);
    };
    REQUIRE(read_with("(constant other data)").pad_clearances.empty());
    CHECK(read_with(R"DSN((constant HR_PAD_V1_large "(1200000 - (circle 0 100 0 0))"))DSN")
              .pad_clearances.at(0).floor == 1200000);
    Board b = read_with(R"DSN((constant HR_PAD_V1_right "(700 41 (polygon 1 0 5000 4000 6000 4000 6000 6000 5000 6000))")
                              (constant HR_PAD_V1_slot "(400 - (path hole 200 11500 5000 12500 5000))")
                              (constant HR_PAD_V1_left "(300 41 (circle 0 1000 16000 5000))"))DSN");
    REQUIRE(b.pad_clearances.size() == 3);
    CHECK(b.pad_clearances[0].uuid == "right");
    CHECK(b.pad_clearances[0].net == b.net_index("A"));
    CHECK(b.pad_clearances[1].net == -1);
    REQUIRE(b.pads.empty()); // the extra shapes never become terminals
    RouterOptions opt;
    opt.clearance_margin_um = 0;
    auto wire_ok = [&](int net, int layer, double x, double y) {
        RouteResult r;
        r.nets.resize(2);
        r.nets[net].wires.push_back({layer, 200, {{x,y}, {x,y+50}}});
        return verify_routes(b, r, opt).empty();
    };
    CHECK(wire_ok(1, 1, 6800, 4500));       // 700 copper-to-copper
    CHECK_FALSE(wire_ok(1, 1, 6799, 4500));
    CHECK(wire_ok(1, 0, 6100, 4500));       // other layer
    CHECK(wire_ok(0, 1, 6000, 4500));       // own net
    CHECK(wire_ok(1, 0, 16900, 5000));      // other physical pad has only 300
    CHECK_FALSE(wire_ok(1, 0, 16899, 5000));
    CHECK(wire_ok(1, 0, 12000, 5600));      // 400 from the slot on either layer
    CHECK_FALSE(wire_ok(0, 1, 12000, 5599));
    opt.hole_clearance_um = 500;
    CHECK_FALSE(wire_ok(1, 0, 12000, 5600));
    CHECK(wire_ok(1, 0, 12000, 5700));
    b.nets[0].clearance = 900;              // owner class still tightens
    CHECK_FALSE(wire_ok(1, 1, 6800, 4500));
    b.nets[0].clearance = 200;
    b.nets[1].clearance = 900;              // routing class still tightens
    CHECK_FALSE(wire_ok(1, 1, 6800, 4500));
    b.nets[1].clearance = 200;
    opt.min_clearance_um = 1000;
    CHECK_FALSE(wire_ok(1, 1, 7000, 4500));
    opt.min_clearance_um = 0;

    // A floor spanning a spatial-index bucket still participates in the exact query.
    b.pad_clearances[0].floor = 3400;
    CHECK_FALSE(wire_ok(1, 1, 9499, 4500));
    CHECK(wire_ok(1, 1, 9500, 4500));
    opt.clearance_margin_um = 10;
    CHECK_FALSE(wire_ok(1, 1, 9509, 4500));
    CHECK(wire_ok(1, 1, 9510, 4500));

    RouteResult via;
    via.nets.resize(2);
    via.nets[1].vias.push_back({0, {7000, 4500}});
    b.pad_clearances[0].floor = 700;
    opt.clearance_margin_um = 0;
    REQUIRE(verify_routes(b, via, opt).empty()); // copper gap 700, drill gap 850
    opt.hole_clearance_um = 851;
    CHECK_FALSE(verify_routes(b, via, opt).empty());
    opt.hole_clearance_um = 850;
    CHECK(verify_routes(b, via, opt).empty());
    // Explicitly exercise the drill comparator independently of full annular copper.
    b.vias[0].diameter = 100;
    b.vias[0].drill = 400;
    opt.hole_clearance_um = 250;
    via.nets[1].vias[0].pos.x = 6899;
    CHECK_FALSE(verify_routes(b, via, opt).empty());
    via.nets[1].vias[0].pos.x = 6900;
    CHECK(verify_routes(b, via, opt).empty());
    via.nets[1].vias[0].pos = {12000, 5799}; // hole-to-hole gap 499
    opt.hole_to_hole_um = 500;
    CHECK_FALSE(verify_routes(b, via, opt).empty());
    via.nets[1].vias[0].pos.y = 5800;
    CHECK(verify_routes(b, via, opt).empty());

    CHECK(read_with(R"DSN((constant HR_PAD_V1_exact "(2147483.647 - (circle 0 100 0 0))"))DSN")
              .pad_clearances.at(0).floor == kMaxLengthUm);
    {
        // Use millimetre coordinates as well as a millimetre clearance.
        const std::string mm_dsn = "(pcb x (parser (host_cad test)) (unit mm)"
                                   " (structure (layer F.Cu) (boundary (rect pcb 0 0 20 10))))";
        const auto mm_ins = mm_dsn.find("(host_cad");
        auto mm_ok = mm_dsn;
        mm_ok.insert(mm_ins, R"DSN((constant HR_PAD_V1_exactmm "(2147.483647 - (circle 0 0.1 0 0))"))DSN");
        CHECK(read_dsn(mm_ok).pad_clearances.at(0).floor == kMaxLengthUm);
        auto mm_bad = mm_dsn;
        mm_bad.insert(mm_ins, R"DSN((constant HR_PAD_V1_overmm "(2147.483648 - (circle 0 0.1 0 0))"))DSN");
        CHECK_THROWS_AS(read_dsn(mm_bad), ParseError);
    }
    for (const char* invalid : {"(0 - (circle 0 1 0 0))", "(-0.001 - (circle 0 1 0 0))", "(2147483.648 - (circle 0 1 0 0))",
                                "(2147484 - (circle 0 1 0 0))", "(1 a (circle 0 1 0 0))",
                                "(1 gg (circle 0 1 0 0))", "(1 43 (circle 0 1 0 0))",
                                "(1 - (circle 2 1 0 0))", "(1 - (circle 0.5 1 0 0))",
                                "(1 - (circle 0 0 0 0))", "(1 - (polygon 0 0 0 0 0 1))",
                                "(1 - (polygon 0 0 0 0 1 0 0 x))", "(1 - (rect 0 1 2 3 4))"}) {
        CAPTURE(invalid);
        CHECK_THROWS_AS(read_with(std::string("(constant HR_PAD_V1_x \"") + invalid + "\")"), ParseError);
    }
}

TEST_CASE("DSN: repeated pad tokens deduplicate per physical pad while shared printed numbers stay separate",
          "[dsn][pinref][item183]") {
    krtest::BoardSpec base;
    base.extra_library =
        "    (image SHIELD (pin Rect[T]Pad_800x1000_um SH 0 0)"
        " (pin Rect[T]Pad_800x1000_um SH 3000 0)"
        " (pin Rect[T]Pad_800x1000_um 1 0 3000)"
        " (pin Rect[T]Pad_800x1000_um 1@1 3000 3000))\n";
    base.comps = {{"SHIELD", "J1", 5000, 4000}, {"SMD1", "R1", 15000, 4000}, {"SMD1", "R2", 15000, 7000}};
    base.nets = {
        {"GND", {"J1-SH", "R1-1"}},
        {"SIG", {"J1-1", "J1-1@1", "R2-1"}},
    };
    const Board b_base = read_dsn(krtest::make_dsn(base));
    CHECK(b_base.warnings.empty());
    CHECK(b_base.pins_not_found.empty());
    CHECK(b_base.connections_not_attempted == 0);
    REQUIRE(b_base.nets.size() == 2);
    // Both distinct physical SH pads (at x=5000 and x=8000) join GND alongside R1-1.
    REQUIRE(b_base.nets[0].pads.size() == 3);
    CHECK(b_base.pads[b_base.nets[0].pads[0]].pin == "SH");
    CHECK(b_base.pads[b_base.nets[0].pads[1]].pin == "SH");
    CHECK(b_base.pads[b_base.nets[0].pads[0]].pos.x == Approx(5000));
    CHECK(b_base.pads[b_base.nets[0].pads[1]].pos.x == Approx(8000));
    // Both distinct physical 1 and 1@1 pads join SIG alongside R2-1.
    REQUIRE(b_base.nets[1].pads.size() == 3);
    CHECK(b_base.pads[b_base.nets[1].pads[0]].pos.x == Approx(5000));
    CHECK(b_base.pads[b_base.nets[1].pads[1]].pos.x == Approx(8000));

    // Repeat pad tokens in both nets with identical physical pads: net memberships must not change.
    krtest::BoardSpec rep = base;
    rep.nets = {
        {"GND", {"J1-SH", "J1-SH", "R1-1", "R1-1"}},
        {"SIG", {"J1-1", "J1-1", "J1-1@1", "J1-1@1", "R2-1", "R2-1"}},
    };
    const Board b_rep = read_dsn(krtest::make_dsn(rep));
    CHECK(b_rep.warnings.empty());
    CHECK(b_rep.pins_not_found.empty());
    CHECK(b_rep.connections_not_attempted == 0);
    REQUIRE(b_rep.nets.size() == 2);
    CHECK(b_rep.nets[0].pads == b_base.nets[0].pads);
    CHECK(b_rep.nets[1].pads == b_base.nets[1].pads);
}

TEST_CASE("Item 593: a track end in the Q12 notch must overlap copper", "[dsn][item593]") {
    // KiCad 10.0.9 exports the six-corner padstack. The bridge records the
    // placed union of the rectangular anchor and the 16-vertex primitive.
    const std::string dsn = R"dsn((pcb notch (resolution um 10) (unit um)
      (parser (constant HR_OUTLINE_V1_pad_0 "(513132 35 187870.501 -132566 (polygon 0 0
        187083.001 -131193.5 187083.001 -131703.5 187338.001 -131703.5 187338.001 -131193.5
        187743.001 -131193.5 187743.001 -131703.5 187998.001 -131703.5 187998.001 -131193.5
        188403.001 -131193.5 188403.001 -131703.5 188658.001 -131703.5 188658.001 -131193.5
        189065.501 -131193.5 189065.501 -131953.5 188988.001 -131953.5 188988.001 -133428.5
        186753.001 -133428.5 186753.001 -131953.5 186675.501 -131953.5 186675.501 -131193.5))"))
      (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))
        (boundary (rect pcb 183000 -136000 192000 -125000)) (rule (width 100) (clearance 100)))
      (placement (component Q (place Q12 187870.501 -133123 front 90))
                 (component R (place R1 187164.8 -128000 front 0)))
      (library (image Q (pin Cust 5 557 0)) (image R (pin Disc 1 0 0))
        (padstack Cust (shape (polygon F.Cu 0 -862.5 1117.5 612.5 1195 1372.5 1195
          1372.5 -1195 612.5 -1195 -862.5 -1117.5 -862.5 1117.5)))
        (padstack Disc (shape (circle F.Cu 500))))
      (network (net /Supply/12V_aux_fused (pins Q12-5 R1-1)))))dsn";
    Board b = read_dsn(dsn);
    REQUIRE(b.nets.size() == 1);
    REQUIRE(b.nets[0].pads.size() == 2);
    const Pad* pad = find_pad(b, "Q12", "5");
    REQUIRE(pad);
    REQUIRE(pad->copper.size() == 1);
    const auto& shape = pad->copper.front().shape;
    REQUIRE(shape.pts.size() == 20);
    const Vec2 end{187164.8, -131212.6};
    CHECK(in_pad_notch(end, shape));
    // The old land still protects foreign copper, but cannot connect this net.
    REQUIRE(b.pad_clearances.size() == 1);
    const auto& envelope = b.pad_clearances.front();
    REQUIRE(envelope.copper.size() == 1);
    CHECK(envelope.net == pad->net);
    CHECK(envelope.copper.front().layer == 0);
    CHECK(point_in_shape(end, envelope.copper.front().shape));
    REQUIRE(b.input->supplements.size() == 1);
    CHECK_THAT(b.input->supplements.front().scope, ContainsSubstring("HR_OUTLINE_V1"));
    CHECK_FALSE(in_pad_notch({187000, end.y}, shape));
    CHECK_FALSE(in_pad_notch({186720, -133000}, shape));  // outside even the sloping shoulder
    CHECK(dist_point_shape(end, shape) - 50 == Approx(31.799));

    RouterOptions opt;
    RouteResult r;
    r.nets.resize(1);
    auto& net = r.nets[0];
    net.connections = net.connections_routed = 1;
    net.wires.push_back({0, 100, {{end.x, -128000}, end}});
    CHECK_FALSE(krtest::copper_connected(b, r, 0));
    CHECK(krtest::dangling_track_ends(b, r, 0).size() == 1);
    const auto errors = verify_routes(b, r, opt);
    REQUIRE(errors.size() == 1);
    CHECK_THAT(errors.front().what, ContainsSubstring("track_dangling in notch of Q12-5"));
    CHECK(errors.front().where.x == end.x);
    CHECK(errors.front().where.y == end.y);

    SECTION("tangency fails but a cap overlapping a notch wall connects") {
        auto& points = net.wires.front().pts;
        std::reverse(points.begin(), points.end());
        points.front().x = 187133.001;
        CHECK_FALSE(verify_routes(b, r, opt).empty());
        points.front().x = 187132.001;
        CHECK(krtest::copper_connected(b, r, 0));
        CHECK(krtest::dangling_track_ends(b, r, 0).empty());
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("the neighboring segment cannot connect both ends of a short stub") {
        auto& pts = net.wires.front().pts;
        pts.insert(pts.begin() + 1, {end.x, end.y + 20});
        CHECK(krtest::dangling_track_ends(b, r, 0).size() == 1);
        CHECK(verify_routes(b, r, opt).size() == 1);
        std::reverse(pts.begin(), pts.end());
        CHECK(verify_routes(b, r, opt).size() == 1);
    }
    SECTION("a junction needs copper on the same layer") {
        net.wires.push_back({1, 100, {{187000, end.y}, {187360, end.y}}});
        CHECK_FALSE(verify_routes(b, r, opt).empty());
        net.wires.back().layer = 0;
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
        net.wires.pop_back();
        b.fixed_wires.push_back({0, 0, 100, {{187000, end.y}, end}});
        CHECK(verify_routes(b, r, opt).empty());
        r.fixed_wire_removed = {1};
        CHECK_FALSE(verify_routes(b, r, opt).empty());
        r.fixed_wire_removed.clear();
        b.fixed_wires.clear();
        net.arcs.push_back({0, 100, end, {187100, end.y - 20}, {187000, end.y}});
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("a via can supply the missing contact") {
        b.vias.emplace_back();
        b.vias.front().diameter = 300;
        b.vias.front().drill = 100;
        net.vias.push_back({0, end});
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
        net.vias.clear();
        b.fixed_vias.push_back({0, 0, end});
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("grid routing reaches actual copper") {
        const auto routed = route_board(b, opt);
        REQUIRE(routed.connections_routed == 1);
        CHECK(krtest::copper_connected(b, routed, 0));
        CHECK(krtest::dangling_track_ends(b, routed, 0).empty());
        CHECK(verify_routes(b, routed, opt).empty());
    }
    SECTION("invalid or unmatched outlines cannot silently restore the hull") {
        auto bad = [&](const std::string& from, const std::string& to) {
            std::string text = dsn;
            text.replace(text.find(from), from.size(), to);
            CHECK_THROWS_AS(read_dsn(text), ParseError);
        };
        bad("513132", "zz");
        bad("polygon 0 0", "polygon 0 1");
        bad("polygon 0 0", "polygon 2 0");
        bad("513132", "513133");
        bad("557 0)", "557 0) (pin Cust 5@1 557 0)");
        bad("187083.001 -131193.5", "(bad x) (bad y)");
    }
}

TEST_CASE("Item 235: unplated hole (np_thru_hole) clearance enforced from native board",
          "[dsn][obstacles][item235]") {
    // Plain DSN with no HR_PAD_V1 records and no keepout for an oval/round NPTH sitting directly
    // between two SMD pads of net SIG on y = 5000 um (KiCad y = -5.0 mm).
    krtest::BoardSpec spec;
    spec.w = 20000;
    spec.h = 10000;
    spec.width = 200;
    spec.clearance = 150;
    spec.comps = {{"SMD1", "R1", 4000, 5000}, {"SMD1", "R2", 16000, 5000}};
    spec.nets = {{"SIG", {"R1-1", "R2-1"}}};
    const std::string dsn = krtest::make_dsn(spec);

    // Native .kicad_pcb with a round np_thru_hole at (8, -5) drill 1.0 mm and an oval np_thru_hole
    // at (12, -5) drill 1.6x0.8 mm. (KiCad Y = -DSN Y.)
    const std::string pcb_text = R"KICAD((kicad_pcb (version 20260206) (generator pcbnew)
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "SIG")
  (gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:R" (layer "F.Cu") (at 4 -5)
    (property "Reference" "R1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG") (uuid "23500000-0000-4000-8000-000000000001"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 16 -5)
    (property "Reference" "R2" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG") (uuid "23500000-0000-4000-8000-000000000002"))
  )
  (footprint "Test:Holes" (layer "F.Cu") (at 10 -5)
    (property "Reference" "H1" (at 0 0 0) (layer "F.SilkS"))
    (pad "" np_thru_hole circle (at -2 0) (size 1.0 1.0) (drill 1.0) (layers "*.Cu" "*.Mask") (uuid "23500000-0000-4000-8000-000000000010"))
    (pad "" np_thru_hole oval (at 2 0) (size 1.6 0.8) (drill oval 1.6 0.8) (layers "*.Cu" "*.Mask") (uuid "23500000-0000-4000-8000-000000000011"))
  )
))KICAD";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    Board b = read_dsn(dsn);
    REQUIRE(b.pad_clearances.empty());

    RouterOptions opt;
    opt.hole_clearance_um = 400;
    opt.clearance_margin_um = 0;
    opt.threads = 1;
    detail::apply_native_pad_clearances(b, pcb, opt.hole_clearance_um, opt.min_clearance_um);
    REQUIRE(b.pad_clearances.size() == 2);
    for (const auto& pc : b.pad_clearances) {
        CHECK(pc.net == -1);
        CHECK(pc.copper.empty());
        REQUIRE(pc.holes.size() == 1);
        CHECK(pc.floor == Approx(400.0));
    }

    // Track passing 390 um from the round unplated hole rim (center 8000,5000, r=500; wire hw=100 -> y=5990)
    // must be rejected; 405 um (y=6005) must pass.
    auto check_track_y = [&](double y) {
        RouteResult r;
        r.nets.resize(b.nets.size());
        r.nets[0].wires.push_back({0, 200, {{7000, y}, {13000, y}}});
        return verify_routes(b, r, opt).empty();
    };
    CHECK_FALSE(check_track_y(5990));
    CHECK(check_track_y(6005));

    // Full route must detour around both unplated holes, verify cleanly, and connect SIG.
    const RouteResult routed = route_board(b, opt);
    REQUIRE(routed.connections_routed == 1);
    CHECK(verify_routes(b, routed, opt).empty());
    CHECK(krtest::copper_connected(b, routed, 0));
    for (const auto& w : routed.nets[0].wires) {
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const Shape seg = Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5);
            for (const auto& pc : b.pad_clearances) {
                for (const auto& hole : pc.holes) {
                    CHECK(dist_shape_shape(seg, hole) >= opt.hole_clearance_um - 1.0);
                }
            }
        }
    }
}

TEST_CASE("Item 235: footprint clearance override enforced from native board with pad precedence",
          "[dsn][obstacles][item235]") {
    // Plain DSN (without HR_PAD_V1) with JP1 pad at (10000, 5000) on net A and a foreign track net B
    // running from (4000, 5000) to (16000, 5000). Default clearance is 150 um; JP1 has a 500 um
    // footprint clearance override in the native .kicad_pcb.
    krtest::BoardSpec spec;
    spec.w = 20000;
    spec.h = 12000;
    spec.width = 200;
    spec.clearance = 150;
    spec.comps = {
        {"SMD1", "R1", 4000, 6000},
        {"SMD1", "R2", 16000, 6000},
        {"SMD1", "JP1", 10000, 6000},
        {"SMD1", "R3", 10000, 9500},
    };
    spec.nets = {
        {"A", {"JP1-1", "R3-1"}},
        {"B", {"R1-1", "R2-1"}},
    };
    const std::string dsn = krtest::make_dsn(spec);

    const std::string pcb_text = R"KICAD((kicad_pcb (version 20260206) (generator pcbnew)
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (2 "B.Cu" signal)
    (25 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "A")
  (net 2 "B")
  (gr_rect (start 0 -12) (end 20 0) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:JP" (layer "F.Cu") (at 10 -6)
    (clearance 0.5)
    (property "Reference" "JP1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000101"))
    (pad "2" smd rect (at 0 2) (size 0.8 0.8) (layers "F.Cu") (clearance 0.25) (uuid "23500000-0000-4000-8000-000000000102"))
    (pad "3" smd rect (at 0 4) (size 0.8 0.8) (layers "F.Cu") (clearance 0.7) (uuid "23500000-0000-4000-8000-000000000103"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 4 -6)
    (property "Reference" "R1" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000104"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 16 -6)
    (property "Reference" "R2" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "B") (uuid "23500000-0000-4000-8000-000000000105"))
  )
  (footprint "Test:R" (layer "F.Cu") (at 10 -9.5)
    (property "Reference" "R3" (at 0 0 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "A") (uuid "23500000-0000-4000-8000-000000000106"))
  )
))KICAD";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const KiCadFootprint* jp1 = pcb.find_footprint("JP1");
    REQUIRE(jp1 != nullptr);
    REQUIRE(jp1->clearance_um.has_value());
    CHECK(*jp1->clearance_um == Approx(500.0));
    REQUIRE(jp1->pads.size() == 3);
    CHECK_FALSE(jp1->pads[0].clearance_um.has_value());
    CHECK(jp1->pads[0].effective_clearance_um(*jp1).value_or(0.0) == Approx(500.0));  // inherits footprint
    CHECK(jp1->pads[1].effective_clearance_um(*jp1).value_or(0.0) == Approx(250.0));  // pad overrides lower
    CHECK(jp1->pads[2].effective_clearance_um(*jp1).value_or(0.0) == Approx(700.0));  // pad overrides higher

    Board b = read_dsn(dsn);
    RouterOptions opt;
    opt.clearance_margin_um = 0;
    opt.threads = 1;
    // Pre-seed a stale hole-only HR_PAD_V1 record for JP1-1 to verify deduplication & upgrade.
    b.pad_clearances.push_back({"23500000-0000-4000-8000-000000000101", -1, 250.0, {}, {}});
    detail::apply_native_pad_clearances(b, pcb, opt.hole_clearance_um, opt.min_clearance_um);
    REQUIRE(b.pad_clearances.size() == 3);
    CHECK(b.pad_clearances[0].uuid == "23500000-0000-4000-8000-000000000101");
    CHECK(b.pad_clearances[0].floor == Approx(500.0));
    CHECK(b.pad_clearances[0].net == b.net_index("A"));
    CHECK_FALSE(b.pad_clearances[0].copper.empty());

    // Foreign track on net B at y = 5150 (gap = 6000 - 400 - 5150 - 100 = 350 um < 500 um) must fail;
    // at y = 4990 (gap = 510 um >= 500 um) must pass.
    auto b_track_ok = [&](double y) {
        RouteResult r;
        r.nets.resize(b.nets.size());
        r.nets[static_cast<std::size_t>(b.net_index("B"))].wires.push_back({0, 200, {{8000, y}, {12000, y}}});
        return verify_routes(b, r, opt).empty();
    };
    CHECK_FALSE(b_track_ok(5150));
    CHECK(b_track_ok(4990));

    // Full route must keep every net-B segment on F.Cu at least 500 um from JP1-1 copper.
    const RouteResult routed = route_board(b, opt);
    REQUIRE(routed.connections_routed == 2);
    CHECK(verify_routes(b, routed, opt).empty());
    CHECK(krtest::copper_connected(b, routed, b.net_index("A")));
    CHECK(krtest::copper_connected(b, routed, b.net_index("B")));
    const Shape& jp1_pad = b.pad_clearances[0].copper.front().shape;
    for (const auto& w : routed.nets[static_cast<std::size_t>(b.net_index("B"))].wires) {
        if (w.layer != 0) continue;
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            CHECK(dist_shape_shape(Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), jp1_pad) >= 500.0 - 1.0);
        }
    }
}
