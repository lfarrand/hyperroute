// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/sexpr.hpp"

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
