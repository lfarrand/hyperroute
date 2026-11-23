// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <stdexcept>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "route_checks.hpp"

using namespace kr;

TEST_CASE("ses_token quotes only when needed", "[ses]") {
    CHECK(ses_token("GND") == "GND");
    CHECK(ses_token("Via[0-1]_600:300_um") == "Via[0-1]_600:300_um");
    CHECK(ses_token("Net (A)") == "\"Net (A)\"");
    CHECK(ses_token("") == "\"\"");
    CHECK_THROWS_AS(ses_token("a\"b"), std::invalid_argument);
}

TEST_CASE("SES output is a well-formed session KiCad can import", "[ses]") {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 16000, 5000}};
    s.nets = {{"Net (A)", {"U1-1", "U2-1"}}, {"KEEP", {}}};
    s.extra_structure = "    (keepout \"\" (polygon F.Cu 0  9500 -100 10500 -100 10500 10100 9500 10100))\n";
    s.wiring = "    (wire (path B.Cu 300 1000 9000 3000 9000) (net KEEP))\n    (via \"Via[0-1]_600:300_um\" 1500 1500 (net KEEP))\n";
    Board b = read_dsn(krtest::make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    RouteResult r = route_board(b, o);
    REQUIRE(r.nets[0].complete());
    std::ostringstream os;
    write_ses(os, b, r, "board.ses", "board.dsn");
    SNode ses = parse_sexpr(os.str());
    CHECK(ses.head() == "session");
    CHECK(ses.atom_at(1) == "board.ses");
    CHECK(ses.find("base_design")->atom_at(1) == "board.dsn");
    const SNode* routes = ses.find("routes");
    REQUIRE(routes);
    CHECK(routes->find("resolution")->atom_at(1) == "um");
    const SNode* lib = routes->find("library_out");
    REQUIRE(lib);
    auto pads = lib->find_all("padstack");
    REQUIRE(pads.size() == 1);
    CHECK(pads[0]->atom_at(1) == "Via[0-1]_600:300_um");
    CHECK(pads[0]->find_all("shape").size() == 2);
    CHECK(pads[0]->find("shape")->find("circle")->number_at(2) == 6000);  // resolution units
    const SNode* net_out = routes->find("network_out");
    auto nets = net_out->find_all("net");
    REQUIRE(nets.size() == 2);
    CHECK(nets[0]->atom_at(1) == "Net (A)");
    auto wires = nets[0]->find_all("wire");
    CHECK(wires.size() == r.nets[0].wires.size());
    const SNode* path = wires.front()->find("path");
    CHECK(path->number_at(2) == 2500);  // 250 um * 10
    CHECK(nets[0]->find_all("via").size() == r.nets[0].vias.size());
    // existing wiring is carried through
    CHECK(nets[1]->atom_at(1) == "KEEP");
    CHECK(nets[1]->find("wire")->find("path")->atom_at(1) == "B.Cu");
    CHECK(nets[1]->find("via")->number_at(2) == 15000);
}

TEST_CASE("SES with nothing routed still parses", "[ses]") {
    Board b = read_dsn("(pcb x (structure (layer a)))");
    RouteResult r;
    std::ostringstream os;
    write_ses(os, b, r, "x.ses", "x.dsn");
    SNode ses = parse_sexpr(os.str());
    CHECK(ses.find("routes")->find("network_out")->size() == 1);
}

TEST_CASE("SES: a net of parts with quoted references round-trips", "[ses][pinref]") {
    // Plan item 37: parts TA-101 and "R 7", pins "A-1" and "B 2", written as KiCad writes them.
    // The session holds the nets and their copper; a part or a pin is never named in one, so
    // what must survive is the net, by its own name, with copper that joins the right pads.
    krtest::BoardSpec s;
    s.extra_library = "    (image ODD2 (pin Round[A]Pad_1600_um \"A-1\" -2540 0) (pin Round[A]Pad_1600_um \"B 2\" 2540 0))\n";
    s.comps = {{"THT2", "\"TA-101\"", 5000, 3000}, {"ODD2", "\"R 7\"", 15000, 7000}, {"ODD2", "P1", 15000, 3000}};
    s.nets = {{"Net-(BDM_PORT101-P22-Pad26)", {"\"TA-101\"-1", "\"R 7\"-\"A-1\""}}, {"/RCON-", {"\"TA-101\"-2", "P1-\"B 2\""}}};
    Board b = read_dsn(krtest::make_dsn(s));
    REQUIRE(b.pins_not_found.empty());
    RouterOptions o;
    o.edge_clearance_um = 300;
    RouteResult r = route_board(b, o);
    REQUIRE(r.connections == 2);
    REQUIRE(r.connections_routed == 2);
    std::ostringstream os;
    write_ses(os, b, r, "board.ses", "board.dsn");
    const std::string text = os.str();
    CHECK(text.find("TA-101") == std::string::npos);
    CHECK(text.find("R 7") == std::string::npos);
    SNode ses = parse_sexpr(text);
    auto nets = ses.find("routes")->find("network_out")->find_all("net");
    REQUIRE(nets.size() == 2);
    CHECK(nets[0]->atom_at(1) == "Net-(BDM_PORT101-P22-Pad26)");
    CHECK(nets[0]->items[1].quoted);
    CHECK(nets[0]->items[1].pin_dash == -1);  // a net name is no pin reference
    CHECK(nets[1]->atom_at(1) == "/RCON-");   // written bare: the writer quotes only what needs it
    CHECK_FALSE(nets[1]->items[1].quoted);
    // Each net's copper joins that net's own pads, the quoted part's among them.
    CHECK(krtest::copper_connected(b, r, 0));
    CHECK(krtest::copper_connected(b, r, 1));
    CHECK(nets[0]->find_all("wire").size() == r.nets[0].wires.size());
    CHECK(nets[1]->find_all("wire").size() == r.nets[1].wires.size());
    // The session's net names are the board's own.
    CHECK(b.net_index(nets[0]->atom_at(1)) == 0);
    CHECK(b.net_index(nets[1]->atom_at(1)) == 1);
}
