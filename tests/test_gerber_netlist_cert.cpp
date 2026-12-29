// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gerber_netlist_cert.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace {
using V = kr::GerberNetlistCertificate::Verdict;
const std::string header = "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,0.000100*%\n%LPD*%D10*";
const std::string ends = "X0Y0D03*X1000Y0D03*";
const std::string track = "X0Y0D02*X1000Y0D01*";
const std::string pins = "pin 1 0 0 A 1 N\npin 1 1000 0 B 1 N\n";
const std::string split = "pin 1 0 0 A 1 N\npin 1 1000 0 B 1 M\n";
const std::string bridge = "%TO.P,J,1*%X0Y0D03*%TD*%%TO.P,J,2*%X1000Y0D03*%TD*%";
const std::string tie = "pin 1 0 0 J 1 N\npin 1 1000 0 J 2 M\ntie J 1 2\n";

auto check(const std::string& body, const std::string& net = pins) {
    return kr::certify_gerber_netlist("layer F\n" + net, {{"F", header + body + "M02*"}});
}
}  // namespace

TEST_CASE("Certify the same net twice with the same contact points", "[gerber-cert]") {
    auto a = check(ends + track);
    CHECK(a.verdict == V::Certified);
    CHECK(a.json == check(ends + track).json);
    CHECK(a.json.find("\"C\",[0,0]") != std::string::npos);
    CHECK(check(ends).verdict == V::Failed);
    CHECK(check(ends, split).verdict == V::Certified);
}

TEST_CASE("Keep one nm of air between two pads", "[gerber-cert]") {
    CHECK(check("X0Y0D03*X101Y0D03*", "pin 1 0 0 A 1 N\npin 1 101 0 B 1 M\n").verdict == V::Certified);
    auto diag = check("X0Y0D03*X72Y72D03*", "pin 1 0 0 A 1 N\npin 1 72 72 B 1 M\n");
    CHECK(diag.verdict == V::Certified);
    CHECK(diag.json.find("\"S\",[72,72]") != std::string::npos);
}

TEST_CASE("Find the exact contact for 5 nm and 10 nm shorts", "[gerber-cert]") {
    for (int x : {90, 95, 100}) {
        auto pos = std::to_string(x);
        auto r = check("X0Y0D03*X" + pos + "Y0D03*", "pin 1 0 0 A 1 N\npin 1 " + pos + " 0 B 1 M\n");
        CHECK(r.verdict == V::Failed);
        CHECK(r.json.find("\"short\"") != std::string::npos);
        CHECK(r.json.find("\"C\",[50,0]") != std::string::npos);
    }
}

TEST_CASE("Cut a track with a two nm clear stroke and put copper back", "[gerber-cert]") {
    auto body = track + "%ADD11C,0.000002*%%LPC*%D11*X500Y-60D02*Y60D01*";
    auto r = check(body);
    CHECK(r.verdict == V::Failed);
    CHECK(r.json.find("\"open\"") != std::string::npos);
    CHECK(r.json.find("[[0,0],[1000,0]]") != std::string::npos);
    CHECK(check(body + "%LPD*%D10*" + track).verdict == V::Certified);
}

TEST_CASE("Cut a round pad and a track with a convex region", "[gerber-cert]") {
    std::string cut = "%LPC*%G36*X0Y-100D02*X1Y-100D01*Y100D01*X0D01*Y-100D01*G37*";
    CHECK(check("X0Y0D03*" + cut, "pin 1 -10 0 A 1 N\npin 1 10 0 B 1 N\n").verdict == V::Failed);
    CHECK(check("X-10Y0D02*X20Y0D01*" + cut, "pin 1 -10 0 A 1 N\npin 1 10 0 B 1 M\n").verdict == V::Certified);
    CHECK(check(track + "%LPC*%G36*X490Y-90D02*X491Y-90D01*X511Y90D01*X510Y90D01*X490Y-90D01*G37*").verdict == V::Failed);
}

TEST_CASE("Invert the operations on a negative plane", "[gerber-cert]") {
    auto file = "%TF.FilePolarity,Negative*%" + header +
                "%ADD11R,0.000010X0.000400*%D11*X500Y0D03*";
    auto run = [&](std::string extra) {
        return kr::certify_gerber_netlist("outline -100 -100 1100 100\nlayer F\n" + pins,
                                            {{"F", file + extra + "M02*"}});
    };
    CHECK(run("").verdict == V::Failed);
    CHECK(run("%LPC*%D10*" + track).verdict == V::Certified);
    CHECK(kr::certify_gerber_netlist("layer F\n" + pins, {{"F", file + "M02*"}}).verdict == V::Inconclusive);
}

TEST_CASE("Only a plated wall connects layers", "[gerber-cert]") {
    const auto top = header + track + "M02*";
    for (std::string hole : {"X0.000500Y0.0", "X0.000500Y0.0G85X0.000600Y0.0"}) {
        std::string drill = "M48\nMETRIC,TZ\nT1C0.000020\n%\nG90\nT1\n" + hole + "\nM30\n";
        for (std::string type : {"pth", "npth"}) {
            auto r = kr::certify_gerber_netlist("layer F\nlayer B\n" + type +
                " D\npin 1 0 0 A 1 N\npin 2 1000 0 B 1 N\n", {{"F", top}, {"B", top}, {"D", drill}});
            INFO(r.json);
            CHECK(r.verdict == (type == "pth" ? V::Certified : V::Failed));
        }
    }
}

TEST_CASE("Keep the net tie on its own component", "[gerber-cert]") {
    auto local = bridge + "%TO.C,J*%" + track + "%TD*%";
    CHECK(check(local, tie).verdict == V::Certified);
    CHECK(check(bridge + "%TO.C,K*%" + track, tie).verdict == V::Failed);
    CHECK(check(local + "X500Y0D02*Y500D01*", tie + "pin 1 500 500 X 1 X\n").verdict == V::Failed);
    CHECK(check(local + track, tie).verdict == V::Failed);
    CHECK(check(local, "pin 1 0 0 J 1 N\npin 1 1000 0 J 2 M\n").verdict == V::Failed);
}

TEST_CASE("Detect a pin swap even on a single net", "[gerber-cert]") {
    auto r = check(bridge + track, "pin 1 0 0 J 2 N\npin 1 1000 0 J 1 N\n");
    CHECK(r.verdict == V::Failed);
    CHECK(r.json.find("\"pin_swap\"") != std::string::npos);
}

TEST_CASE("Do not certify an unsupported plot or a missing file", "[gerber-cert]") {
    for (std::string op : {"%AMROUND*1,1,1,0,0*%", "%ADD11M,1*%", "G02*", "D12*", "%SRX2*%",
                           "%ADD11C,0.000001*%", "X1Y2D01*", "X1Y2D03*M02*X3Y4D03*"}) {
        INFO(op);
        CHECK(check(op).verdict == V::Inconclusive);
    }
    CHECK(kr::certify_gerber_netlist("layer F\n" + pins, {}).verdict == V::Inconclusive);
    CHECK(check(track, pins + pins).verdict == V::Inconclusive);
    CHECK(check(track, pins + "tie J 1 2\n").verdict == V::Inconclusive);
}

TEST_CASE("Keep the bounds separate at a clear round edge", "[gerber-cert]") {
    auto r = check(track + "%LPC*%X500Y0D03*");
    CHECK(r.verdict == V::Inconclusive);
    CHECK(check("%ADD11O,0.001200X0.000100*%D11*X500Y0D03*").verdict == V::Certified);
}

TEST_CASE("Use wide products at the input limits and reject overflow", "[gerber-cert]") {
    CHECK(check("X-500000000Y0D02*X500000000Y0D01*").verdict == V::Certified);
    CHECK(check("X500000001Y0D03*").verdict == V::Inconclusive);
    CHECK(check("X-9223372036854775808Y0D03*").verdict == V::Inconclusive);
    CHECK(check("X9223372036854775808Y0D03*").verdict == V::Inconclusive);
    auto r = check("%ADD11C,500.0*%D11*X-200000000Y-200000000D03*X200000000Y200000000D03*",
                   "pin 1 -200000000 -200000000 A 1 N\npin 1 200000000 200000000 B 1 M\n");
    CHECK(r.verdict == V::Certified);
}

TEST_CASE("Check drill type and span before a barrel connects copper", "[gerber-cert]") {
    auto run = [](std::string drill) {
        return kr::certify_gerber_netlist("layer F\nlayer B\npth D\n" + pins,
            {{"F", header + track + "M02*"}, {"B", header + track + "M02*"}, {"D", drill}});
    };
    std::string body = "METRIC\nT01C0.000010\n%\nT01\nX0.0Y0.0\n";
    CHECK(run("M48\n; #@! TF.FileFunction,Plated,1,2,PTH\n" + body + "M30\n").verdict == V::Certified);
    CHECK(run("M48\n;TYPE=NON_PLATED\n" + body + "M30\n").verdict == V::Inconclusive);
    CHECK(run("M48\n; #@! TF.FileFunction,Plated,1,3,PTH\n" + body + "M30\n").verdict == V::Inconclusive);
    CHECK(run("M48\n" + body + "X0.0Y0.0\nM30\n").verdict == V::Inconclusive);
    CHECK(run("M48\n" + body).verdict == V::Inconclusive);
    CHECK(run("M48\n" + body + "X100Y100\nM30\n").verdict == V::Inconclusive);
}

TEST_CASE("Reject an uncertain contact and a cut through a tie", "[gerber-cert]") {
    CHECK(check("X0Y0D03*X60Y80D03*", "pin 1 0 0 A 1 N\npin 1 60 80 B 1 N\n").verdict == V::Certified);
    CHECK(check(bridge + "%TO.C,J*%" + track + "%TD*%%LPC*%X500Y0D03*", tie).verdict == V::Inconclusive);
    CHECK(check("G04 #@! TF.FilePolarity,Negative*" + track).verdict == V::Inconclusive);
    CHECK(check("%ADD11C,0.000010*%D11*X0Y0D03*%LPC*%X0Y0D03*").verdict != V::Certified);
    CHECK(check(track + "%LPC*%G36*X1Y1D02*X2Y1D01*X1Y2D01*X2Y2D01*X1Y1D01*G37*").verdict == V::Inconclusive);
    CHECK(check(track + "%LPC*%X500Y500D03*").verdict == V::Certified);
    CHECK(check(track + "%LPC*%X500Y-60D02*Y60D01*", split).verdict == V::Certified);
}

namespace {
const std::string trace = "%FSLAX46Y46*%%MOMM*%%ADD10C,0.4*%D10*X0Y0D02*X4000000Y0D01*M02*";
const std::string across = "pin 1 0 0 A 1 N\npin 2 4000000 0 B 1 N\n";
const std::string plated = "; #@! TA.AperFunction,Plated,PTH,ComponentDrill\n";
const std::string unplated = "; #@! TA.AperFunction,NonPlated,NPTH,ComponentDrill\n";
const std::string hit = "T1C0.2\n%\nT1\nX2.0Y0.0\nM30\n";

auto drill_case(const std::string& entry, const std::string& data, const std::string& net = across,
                const std::string& extra = "") {
    return kr::certify_gerber_netlist("layer F\nlayer B\n" + extra + entry + "\n" + net,
        {{"F", trace}, {"B", trace}, {"C", trace}, {"D", trace}, {"holes.drl", "M48\nMETRIC\n" + data}});
}
}  // namespace

TEST_CASE("595 Check the tool before a two-layer drill can connect the tracks", "[gerber-cert][item595]") {
    for (std::string kind : {"pth", "npth"}) {
        for (const auto& attr : {plated, unplated}) {
            auto r = drill_case(kind + " holes.drl", attr + hit);
            INFO(r.json);
            if ((kind == "pth") != (attr == plated)) {
                CHECK(r.verdict == V::Inconclusive);
                CHECK(r.json.find("holes.drl line 3 tool T1") != std::string::npos);
                CHECK(r.json.find("faults") == std::string::npos);
            } else if (kind == "pth") {
                CHECK(r.verdict == V::Certified);
                CHECK(r.json.find("\"tool\":1,\"line\":4,\"attribute\":3") != std::string::npos);
            } else {
                CHECK(r.verdict == V::Failed);
                CHECK(r.json.find("\"open\"") != std::string::npos);
            }
        }
    }
}

TEST_CASE("595 Keep a mixed tool table across selections and attribute resets", "[gerber-cert][item595]") {
    std::string table = ";#@! TF.FileFunction,MixedPlating,1,2\n" + plated + "T1C0.2\n;#@! TD.AperFunction\n";
    std::string body = "T2C0.2\n;#@! TD\n%\nT1\nX1.0Y0.0\nT2\nX2.0Y1.0\nT1\nX3.0Y0.0\nM30\n";
    auto mixed = drill_case("mixed holes.drl", table + unplated + body);
    INFO(mixed.json);
    CHECK(mixed.verdict == V::Certified);
    CHECK(mixed.json.find("\"plating\":\"npth\"") != std::string::npos);
    CHECK(drill_case("mixed holes.drl", table + body).verdict == V::Inconclusive);
    CHECK(drill_case("mixed holes.drl", plated + "T1C0.2\n" + body).verdict == V::Inconclusive);
    CHECK(drill_case("mixed holes.drl", table + unplated + ";#@! TD\n" + body).verdict == V::Inconclusive);
    CHECK(drill_case("pth holes.drl", table + unplated + body).verdict == V::Inconclusive);
    CHECK(drill_case("pth holes.drl", unplated + ";#@! TD.AperFunction\n" + hit).verdict == V::Certified);
    CHECK(drill_case("mixed holes.drl", table + unplated + "T2C0.2\n%\nT2\nX2.0Y0.0\nM30\n").verdict == V::Failed);
}

TEST_CASE("595 Limit barrels and cuts to the declared copper layers", "[gerber-cert][item595]") {
    const std::string extra = "layer C\nlayer D\n";
    const std::string blind = ";DRILL_SPAN=1-2\n;#@! TF.FileFunction,Plated,1,2,Blind\n"
                              ";#@! TA.AperFunction,Plated,Blind,ViaDrill\n";
    const std::string kicad_blind = ";#@! TF.FileFunction,Plated,1,2,Blind\n"
                                    ";#@! TA.AperFunction,Plated,Buried,ViaDrill\n";
    const std::string outside = "pin 1 0 0 A 1 N\npin 3 4000000 0 B 1 N\n";
    CHECK(drill_case("pth holes.drl", blind + hit, across, extra).verdict == V::Certified);
    CHECK(drill_case("pth holes.drl 1 2", kicad_blind + hit, across, extra).verdict == V::Certified);
    CHECK(drill_case("pth holes.drl 1 4", ";#@! TF.FileFunction,Plated,1,4,PTH\n"
                     ";#@! TA.AperFunction,Plated,Buried,ViaDrill\n" + hit, across, extra).verdict == V::Inconclusive);
    CHECK(drill_case("pth holes.drl 1 2", blind + hit, outside, extra).verdict == V::Failed);
    CHECK(drill_case("pth holes.drl 1 4", blind + hit, across, extra).verdict == V::Inconclusive);
    CHECK(drill_case("pth holes.drl 2 3", ";#@! TF.FileFunction,Plated,2,3,Buried\n" + hit,
                     "pin 2 0 0 A 1 N\npin 3 4000000 0 B 1 N\n", extra).verdict == V::Certified);
    const std::string slot = "T1C0.6\n%\nT1\nX2.0Y-1.0G85X2.0Y1.0\nM30\n";
    CHECK(drill_case("npth holes.drl 1 2", slot, "pin 3 0 0 A 1 N\npin 3 4000000 0 B 1 N\n",
                     extra).verdict == V::Certified);
    CHECK(drill_case("npth holes.drl 1 2", slot, "pin 1 0 0 A 1 N\npin 1 4000000 0 B 1 N\n",
                     extra).verdict == V::Failed);
    for (std::string span : {"1", "1 5", "2 1", "0 2", "1 1", "unknown 2"})
        CHECK(drill_case("pth holes.drl " + span, hit, across, extra).verdict == V::Inconclusive);
}

TEST_CASE("595 Reject ambiguous declarations and incomplete slots", "[gerber-cert][item595]") {
    for (std::string comment : {";#@! TF.FileFunction,Plated,1,2,NPTH", ";TYPE=UNKNOWN",
                                ";#@! TF.FileFunction,Plated,1,2,Blind", ";#@! TA.AperFunction,Unknown",
                                ";#@! TF.FileFunction,Plated,1,2\n;#@! TF.FileFunction,Plated,1,2",
                                ";TYPE =NPTH", ";DRILL_SPAN=1-3", ";DRILL_SPAN=1-?", ";#@! TF.FileFunction,Plated,1",
                                ";#@! TA.AperFunction,Plated, NPTH ", ";#@! TA.AperFunction,Plated,2,3", ";#@! TA.AperFunction,Plated,Blind"}) {
        INFO(comment);
        CHECK(drill_case("pth holes.drl", comment + "\n" + hit).verdict == V::Inconclusive);
    }
    const std::string table = ";TYPE=PLATED\nT1C0.2\n%\nT1\n";
    const std::string route = "G00X2.0Y0.0\nM15\nG01X2.5Y0.0\n";
    CHECK(drill_case("pth holes.drl", table + route + "M16\nM30\n").verdict == V::Certified);
    for (std::string op : {"X2.0Y0.0G85", "G00X2.0Y0.0", "G00X2.0Y0.0\nM15",
                           "G00X2.0Y0.0\nM15\nG01X2.5Y0.0", "G00X2.0Y0.0\nM15\nT2"}) {
        auto r = drill_case("pth holes.drl", table + op + "\nM30\n");
        CHECK(r.verdict == V::Inconclusive);
        CHECK(r.json.find("holes.drl line ") != std::string::npos);
        CHECK(r.json.find("tool T1") != std::string::npos);
    }
    CHECK(drill_case("pth holes.drl", unplated + plated + hit).verdict == V::Inconclusive);
    CHECK(drill_case("pth holes.drl", "T1C0.2\n" + unplated + "%\nT1\nX2.0Y0.0\nM30\n").verdict == V::Inconclusive);
    CHECK(drill_case("pth holes.drl", "T1C0.2\n" + hit).verdict == V::Inconclusive);
    CHECK(drill_case("pth holes.drl", table + "T2\nM30\n").verdict == V::Inconclusive);
    CHECK(kr::certify_gerber_netlist("layer F\n" + pins, {{"F", "%TF.FileFunction,Copper,L2,Bot*%" + trace}})
              .verdict == V::Inconclusive);
}
