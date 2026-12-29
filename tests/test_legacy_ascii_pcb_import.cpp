// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/legacy_ascii_pcb_import.hpp"
#include <map>
#include <catch2/catch_test_macros.hpp>

namespace {
using namespace kr;
using std::string;
constexpr auto star = LegacyAsciiProfile::LegacySectionAsciiPcb;
constexpr auto cad = LegacyAsciiProfile::GenCad14Ascii;

// Two independently written representations. The bottom pin is at x=20,
// not x=24. A through via changes layer half way between the surface pads.
const string asc = R"(*PCB* GENERAL PARAMETERS
*UNITS* METRIC
MAXIMUMLAYER 4
ORIGIN 0 0
*REMARK* synthetic four-layer sample
*LINES*
Outline BOARD 0 0 1 0
CLOSED 5 0.05 0 0
0 0
30 0
30 -20
0 -20
0 0
Reserve KEEPOUT 2 -2 1 0
CLOSED 4 0 0 1
0 0
2 0
2 -2
0 -2
*VIA*
V 0.4 3
-2 0.8 R
-1 0.8 R
0 0.8 R
*PARTDECAL*
Land M 0 0 1 1 1 0 0
CLOSED 3 0.1 0 27
0 0
1 0
1 1
T 2 0 1 0 1
PAD 0 3
-2 1 RF 0 1.5 0 0 0 N
-1 0 R
0 0 R
Hole M 0 0 0 1 1 0 0
T 0 0 0 0 A
PAD A 3
-2 1.6 R 0.8 P
-1 1.6 R
0 1.6 R
*PARTTYPE*
Res Land TTL 0 0 0 0 Y
*PART*
R1 Res 8 -10 0 G N
R2 Land 22 -10 0 U M
J1 Hole 25 -10 90 0 0
*CONNECTION*
*SIGNAL* DATA
R1.1 R2.1 J1.A
10 -10 1 0.3 1536
15 -10 4 0.3 256 V
20 -10 4 0.3 1536
25 -10 4 0.3 768
*POUR*
Plane POUROUT 0 0 1 0 Plane DATA
POLY 4 0 0.2 2
8 -7
18 -7
18 -13
8 -13
*MISC*
TITLE demo
*END*
)";

const string gen = R"($HEADER
GENCAD 1.4
USER "unit tests"
UNITS MM
LAYERS 4
ORIGIN 0 0
INTERTRACK 0
$ENDHEADER
$BOARD
LINE 0 0 30 0
LINE 30 0 30 -20
LINE 30 -20 0 -20
LINE 0 -20 0 0
$ENDBOARD
$PADS
PAD Surface RECTANGULAR 0
RECTANGLE -0.75 -0.5 1.5 1
PAD V ROUND 0.4
CIRCLE 0 0 0.4
PAD H ROUND 0.8
CIRCLE 0 0 0.8
$ENDPADS
$PADSTACKS
PADSTACK S 0
PAD Surface TOP 0 0
PADSTACK Barrel 0.4
PAD V TOP 0 0
PAD V INNER-1 0 0
PAD V INNER-2 0 0
PAD V BOTTOM 0 0
PADSTACK T 0.8
PAD H TOP 0 0
PAD H INNER-1 0 0
PAD H INNER-2 0 0
PAD H BOTTOM 0 0
$ENDPADSTACKS
$ARTWORKS
$ENDARTWORKS
$SHAPES
SHAPE Land
INSERT SMD
LINE 0 0 1 0
PIN 1 S 2 0 TOP 0 0
SHAPE Hole
INSERT TH
PIN A T 0 0 TOP 0 0
$ENDSHAPES
$COMPONENTS
COMPONENT R1
DEVICE dev
PLACE 8 -10
LAYER TOP
ROTATION 0
SHAPE Land 0 0
TEXT 0 0 1 0 0 SILKSCREEN_TOP R1
COMPONENT R2
PLACE 18 -10
LAYER BOTTOM
ROTATION 0
SHAPE Land MIRRORX FLIP
COMPONENT J1
PLACE 25 -10
LAYER TOP
ROTATION 90
SHAPE Hole
$ENDCOMPONENTS
$DEVICES
DEVICE dev
PART resistor
PACKAGE Land
$ENDDEVICES
$SIGNALS
SIGNAL DATA
NODE R1 1
NODE R2 1
NODE J1 A
$ENDSIGNALS
$TRACKS
TRACK Trace 0.3
$ENDTRACKS
$ROUTES
ROUTE DATA
TRACK Trace
LAYER TOP
LINE 10 -10 15 -10
VIA Barrel 15 -10 ALL 0.4 V1
LAYER BOTTOM
LINE 15 -10 20 -10
LINE 20 -10 25 -10
$ENDROUTES
)";

string change(string text, const string& before, const string& after) {
    auto pos = text.find(before);
    REQUIRE(pos != string::npos);
    return text.replace(pos, before.size(), after);
}

KiCadPcb read(const string& bytes, LegacyAsciiProfile format) {
    auto r = LegacyAsciiPcbImporter::parse(bytes, format);
    INFO(r.report_json());
    REQUIRE(r.board);
    REQUIRE(r.connectivity_verified);
    return std::move(*r.board);
}
void blocked(const string& bytes, LegacyAsciiProfile format) {
    auto r = LegacyAsciiPcbImporter::parse(bytes, format);
    REQUIRE_FALSE(r.board);
    CHECK_FALSE(r.connectivity_verified);
    REQUIRE_FALSE(r.records.empty());
    CHECK(r.records.back().fidelity == ConversionFidelity::blocked_electrical_loss);
    CHECK(r.records.back().line >= 1);
    CHECK(r.report_json().find("blocked_electrical_loss") != string::npos);
}

TEST_CASE("Four-layer imports agree with independent pad and trace coordinates", "[legacy_ascii]") {
    auto a = read(asc, star);
    auto b = read(gen, cad);
    for (auto pcb : {&a, &b}) {
        CHECK(pcb->copper_layer_names() == std::vector<string>{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"});
        REQUIRE(pcb->footprints.size() == 3);
        REQUIRE(pcb->nets.size() == 1);
        REQUIRE(pcb->pads_on_net("DATA").size() == 3);
        for (auto [ref, x] : std::map<string, int>{{"R1", 10000}, {"R2", 20000}, {"J1", 25000}}) {
            auto pad = pcb->find_pad(ref, ref == "J1" ? "A" : "1");
            REQUIRE(pad);
            CHECK(pad->position_um.x == x);
            CHECK(pad->position_um.y == 10000);
            CHECK(pad->on_layer(ref == "R2" ? "B.Cu" : "F.Cu"));
            CHECK(pad->pad_shape == (ref == "J1" ? "circle" : "rect"));
            CHECK(pad->drill_um == (ref == "J1" ? 800 : 0));
        }
        REQUIRE(pcb->segments_on_net("DATA").size() == 3);
        for (int i = 0; i < 3; ++i) {
            auto& s = pcb->segments[i];
            CHECK(s.start_um.x == 10000 + 5000 * i);
            CHECK(s.end_um.x == 15000 + 5000 * i);
            CHECK(s.layer == (i ? "B.Cu" : "F.Cu"));
            CHECK(s.width_um == 300);
        }
        REQUIRE(pcb->vias_on_net("DATA").size() == 1);
        CHECK(pcb->vias[0].position_um.x == 15000);
        CHECK(pcb->vias[0].span_layers.size() == 4);
        CHECK(pcb->vias[0].drill_um == 400);
        CHECK(pcb->serialize() == read_kicad_pcb(pcb->serialize()).serialize());
    }
    CHECK(a.find_footprint("R1")->locked);
    REQUIRE(a.zones.size() == 2);
    CHECK(a.zones[0].is_keepout);
    CHECK(a.zones[0].outline_um.front().x == 2000);
    CHECK(a.zones[1].net_name == "DATA");
    CHECK(a.zones[1].on_layer("In1.Cu"));
}

TEST_CASE("Decimal conversions round once and report the source line", "[legacy_ascii]") {
    const string base = R"(*PCB*
*UNITS*
UNIT
*LINES*
Board BOARD 0 0 1 0
CLOSED 4 0 0 0
0 0
30 0
30 -30
0 -30
*PARTDECAL*
Dot I 0 0 0 1 1 0 0
T 0 0 0 0 1
PAD 0 1
-2 3 S
*PART*
X Dot DIST -6 0 0 0
*NET*
*SIGNAL* Test
X.1
*END*
)";
    for (auto [unit, dist] : std::map<string, string>{{"MIL", "10"},
                                                      {"MILS", "10"},
                                                      {"MM", ".254"},
                                                      {"UM", "254"},
                                                      {"BASIC", "381000"},
                                                      {"INCH", "0.0100000000000000000000"},
                                                      {"DECIMIL", "100"}}) {
        auto bytes = change(change(base, "UNIT\n", unit + "\n"), "DIST", dist);
        auto pcb = read(bytes, star);
        CHECK(pcb.find_pad("X", "1")->position_um.x == 254);
        CHECK(pcb.find_pad("X", "1")->pad_shape == "rect");
    }
    auto bytes = change(change(base, "UNIT\n", "MM\n"), "DIST", "-0.2540005");
    auto r = LegacyAsciiPcbImporter::parse(bytes, star);
    REQUIRE(r.board);
    CHECK(r.board->serialize().find("(at -0.254001 ") != string::npos);
    CHECK(r.report_json().find(R"("line":17,"category":"approximated_with_bounds")") != string::npos);
    CHECK(r.report_json() == LegacyAsciiPcbImporter::parse(bytes, star).report_json());
    auto with_header = change(change(bytes, "*UNITS*\nMM", "UNITS 1"), "*PCB*",
                              "!ASCII-V9.5-METRIC! DESIGN DATABASE ASCII FILE 1.0\n*PCB*");
    CHECK(read(with_header, star).serialize() == r.board->serialize());
    auto info = LegacyAsciiPcbImporter::parse(asc, star).report_json();
    CHECK(info.find("unsupported_non_electrical") != string::npos);
    CHECK(info.find("blocked_electrical_loss") == string::npos);
}

TEST_CASE("Shapes, arcs, reflected angles and sparse inner layers survive conversion", "[legacy_ascii]") {
    auto oval = read(change(asc, "RF 0 1.5 0 0", "OF 45 1.5 0"), star);
    CHECK(oval.find_pad("R2", "1")->pad_shape == "oval");
    CHECK(oval.find_pad("R2", "1")->rotation_deg == -45);
    auto rr = read(change(asc, "RF 0 1.5 0 0", "RF 0 1.5 0 0.25"), star);
    CHECK(rr.find_pad("R1", "1")->roundrect_rratio == 0.25);
    auto arc = read(change(gen, "LINE 0 0 30 0", "ARC 0 0 30 0 15 0"), cad);
    CHECK(arc.serialize().find("(mid 15 15)") != string::npos);
    auto mirrored = read(change(gen, "2 0 TOP 0 0", "2 1 TOP 30 0"), cad);
    CHECK(mirrored.find_pad("R2", "1")->position_um.y == 11000);
    CHECK(mirrored.find_pad("R1", "1")->position_um.y == 9000);
    CHECK(mirrored.find_pad("R2", "1")->rotation_deg == -30);
    auto sparse = change(change(change(gen, "LAYERS 4\n", ""), "INNER-2", "INNER-3"), "INNER-2", "INNER-3");
    sparse = change(sparse, "VIA Barrel", "TRACK TRACK800000\nVIA Barrel");
    sparse = change(sparse, "LAYER BOTTOM\nLINE", "TRACK Trace\nLAYER BOTTOM\nLINE");
    CHECK(read(sparse, cad).serialize() == read(gen, cad).serialize());
    auto shape = change(gen, "RECTANGULAR 0\nRECTANGLE -0.75 -0.5 1.5 1",
                        "ROUNDRECT 0\nROUNDRECT -0.75 -0.5 1.5 1 0.25");
    CHECK(read(shape, cad).find_pad("R2", "1")->roundrect_rratio == 0.25);
    auto route = change(asc, "10 -10 1 0.3", "*ROUTE*\n*SIGNAL* DATA 0 -2 ;\nR1.1 R2.1\n10 -10 1 0.3");
    CHECK(read(route, star).serialize() == read(asc, star).serialize());
}

TEST_CASE("Unsupported copper and broken relations return no routable board", "[legacy_ascii]") {
    for (auto [before, after] :
         std::vector<std::pair<string, string>>{{"*PCB*", "!bad!"},
                                                {"*END*", ""},
                                                {"*END*", "*END*\nMORE"},
                                                {"METRIC", "LIGHTYEAR"},
                                                {"*PART*", "*CUSTOM*"},
                                                {"R2 Land", "r1 Land"},
                                                {"Res Land", "Res absent"},
                                                {"R2.1", "Missing.1"},
                                                {"R2.1", "R2.9"},
                                                {"R2.1", "R1.1"},
                                                {"R2.1", "R2."},
                                                {"RF 0", "THERMAL 0"},
                                                {"-1 1.6 R", "-1 1.7 R"},
                                                {"-1 0 R", "-1 0 CUSTOM"},
                                                {"R 0.8 P", "R 0.8 N"},
                                                {"0.3 256 V", "0.3 256"},
                                                {"256 V", "256 Ghost"},
                                                {"POLY 4", "POLY 90000"},
                                                {"Plane DATA", "Plane missing"},
                                                {"TITLE", "PLANE"},
                                                {"*SIGNAL* DATA", "*SIGNAL*"},
                                                {"15 -10 4", "15 -10 9"},
                                                {"CLOSED 5", "CLOSED 2"},
                                                {"T 2 0", "T nan 0"},
                                                {"T 2 0", "T Inf 0"},
                                                {"T 2 0", "T 99999999999999999 0"},
                                                {"T 2 0", "T 1e10 0"},
                                                {"G N", "G X"},
                                                {"0 0 R", "0 0 X"},
                                                {"10 -10 1 0.3", "10 -10 1 -0.3"},
                                                {"0.3 1536\n15", "0.3 1536\n*END*\n15"}}) {
        CAPTURE(before, after);
        blocked(change(asc, before, after), star);
    }
    for (auto [before, after] :
         std::vector<std::pair<string, string>>{{"GENCAD 1.4", "GENCAD 2"},
                                                {"USER", "COPPER"},
                                                {"$HEADER", "$BOARD"},
                                                {"$ENDROUTES", ""},
                                                {"$ENDPADS", "$ENDSHAPES"},
                                                {"$SIGNALS", "$SIGNALS\nNODE X 1"},
                                                {"NODE R2 1", "NODE R2"},
                                                {"NODE R1 1", "NODE R1 1\nSIGNAL other\nNODE R1 1"},
                                                {"SIGNAL DATA", "SIGNAL DATA\nSIGNAL DATA"},
                                                {"NODE R1 1", "NODE R1 999"},
                                                {"LINE 0 0 30 0", "ARC 0 0 30 0 14 0"},
                                                {"LINE 0 0 30 0", "POLYGON"},
                                                {"30 -20 0", "30 -21 0"},
                                                {"CIRCLE 0 0", "CIRCLE 0.01 0"},
                                                {"RECTANGULAR", "THERMAL"},
                                                {"INNER-2", "INNER-1"},
                                                {"TOP 0 0\nPADSTACK Barrel", "BOTTOM 0 0\nPADSTACK Barrel"},
                                                {"PIN 1", "THERMAL 1"},
                                                {"PIN 1 S", "PIN 1 UNKNOWN"},
                                                {"DEVICE dev", "DEVICE missing"},
                                                {"PLACE 8", "PLACE 1 2\nPLACE 8"},
                                                {"MIRRORX", "MIRRORY"},
                                                {"ROUTE DATA", "ROUTE wrong"},
                                                {"TRACK Trace\n", "TRACK missing\n"},
                                                {"VIA Barrel", "VIA missing"},
                                                {"$ENDROUTES", "ARC 1 2 3\n$ENDROUTES"},
                                                {"$ENDARTWORKS", "CUSTOM\n$ENDARTWORKS"},
                                                {"USER \"unit tests\"", "USER \"unfinished"},
                                                {"USER \"unit tests\"", "USER \"bad\"tail"},
                                                {"$HEADER", "$HEADER\rgarbage"}}) {
        CAPTURE(before, after);
        blocked(change(gen, before, after), cad);
    }
    blocked(asc, cad);
    blocked(gen, star);
    blocked(string(4097, ' '), star);
    blocked(string(50001, '\n'), star);
    blocked(string(4 * 1024 * 1024 + 1, ' '), star);
    blocked(string(257, 'a'), star);
    blocked(string("A\0B", 3), star);
    blocked("", cad);
    auto many = asc;
    string copies;
    for (int i = 0; i < 5100; ++i)
        copies += "C" + std::to_string(i) + " Land 0 0 0 U N\n";
    blocked(change(many, "*CONNECTION*", copies + "*CONNECTION*"), star);
}
TEST_CASE("Unconnected pins remain present and distinct net names survive", "[legacy_ascii]") {
    auto extra = change(gen, "PIN 1 S 2 0 TOP 0 0", "PIN 1 S 2 0 TOP 0 0\nPIN 2 S 3 0 TOP 0 0");
    extra = change(extra, "$ENDSIGNALS", "SIGNAL \"Second net\"\nNODE R1 2\n$ENDSIGNALS");
    auto pcb = read(extra, cad);
    REQUIRE(pcb.nets.size() == 2);
    REQUIRE(pcb.find_pad("R2", "2"));
    CHECK(pcb.find_pad("R2", "2")->net_name.empty());
    CHECK(pcb.find_pad("R1", "2")->net_name == "Second net");
    CHECK(pcb.find_pad("R2", "1")->net_name == "DATA");
    auto turn = change(gen, "LINE 0 0 30 0", "ARC 0 0 1 -1 1 0\nLINE 1 -1 30 0");
    CHECK(read(turn, cad).serialize().find("(mid 0.292893 0.707107)") != string::npos);
    auto last = change(asc, "25 -10 4 0.3", "25 -10 65 0.3");
    last = change(last, "*UNITS* METRIC", "UNITS MM");
    last = change(last, "0 G N", "0 G N 0 -1 0 -1 0");
    CHECK(read(last, star).serialize() == read(asc, star).serialize());
    blocked(change(asc, "0.3 1536", "0.3 9898"), star);
    blocked(change(gen, "PAD Surface RECTANGULAR 0", "PAD Surface RECTANGULAR 0.0000001"), cad);
    blocked("!ASCII-Vbad-MILS! DESIGN DATABASE ASCII FILE 1.0\n" + asc, star);
}
} // namespace
