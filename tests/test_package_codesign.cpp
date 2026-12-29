// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/package_codesign.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kr::package;
using kr::PackageCodesignEngine;

Design module() {
    Design d;
    d.terminals = read_terminals(R"(assembly_mm_z_up
D.P pad positive DP F.P 0 0 0 GND SerDes tx
D.N pad negative DN F.N 0 0.2 0 GND SerDes tx
F.P finger positive DP A1 2 0 0 GND - -
F.N finger negative DN A2 2 0.2 0 GND - -
A1 pcb positive DP - 3 0 0 GND - -
A2 pcb negative DN - 3 0.2 0 GND - -
D.G pad ground GND G 0 -1 0 - - -
G pcb ground GND - 1 -1 0 - - -
D.V pad power VDD C1 0 1 0 GND - -
E.V pad power VDD C2 0 1.2 0 GND - -
C1 c4 power VDD R1 0 1 -0.1 GND - -
C2 c4 power VDD R2 0 1.2 -0.1 GND - -
R1 rdl power VDD T 1 1 -0.1 GND - -
R2 rdl power VDD T 1 1.2 -0.1 GND - -
T tsv power VDD B 2 1 -0.1 GND - -
B ball power VDD V 2 1 -0.3 GND - -
V pcb power VDD - 2 1 -0.4 GND - -
NC pad nc - - 0 2 0 - - -
)");
    d.expected = {{"D.P", {"F.P", "A1"}},
                  {"D.N", {"F.N", "A2"}},
                  {"D.G", {"G"}},
                  {"D.V", {"C1", "R1", "T", "B", "V"}},
                  {"E.V", {"C2", "R2", "T", "B", "V"}}};
    d.bonds = {{"D.P"}, {"D.N", Metal::copper, 5}};
    d.bumps = {{"C1", "array", 0.08, 0.05, 25}, {"C2", "array", 0.08, 0.05, 25}};
    d.traces = {{"R1", "L1", 0.015}, {"R2", "L1", 0.015}};
    return d;
}

Report check(const Design& d) {
    const auto r = PackageCodesignEngine::verify(d);
    INFO(r.json().substr(0, 350));
    REQUIRE(r.errors.empty());
    return r;
}

void refuses(const Design& d, const std::string& why) {
    const auto r = PackageCodesignEngine::verify(d);
    INFO(r.json().substr(0, 450));
    REQUIRE(std::find(r.errors.begin(), r.errors.end(), why) != r.errors.end());
}

TEST_CASE("Every approved die path reaches its assigned pin across a shared supply", "[package_codesign]") {
    auto d = module();
    const auto r = check(d);
    REQUIRE(r.paths.at("E.V") == std::vector<std::string>{"E.V", "C2", "R2", "T", "B", "V"});
    REQUIRE(r.limitations == std::vector<std::string>{"missing_foundry_rules", "missing_osat_rules"});
    REQUIRE(d.terminals[0].buffer == "tx");
    REQUIRE(read_terminals("assembly_mm_z_up\r\nA pad nc - - 0 0 0 - - -\r\n").size() == 1);
    REQUIRE_THROWS_AS(read_terminals("die_local"), std::invalid_argument);
    REQUIRE_THROWS_AS(read_terminals("assembly_mm_z_up\nmissing"), std::invalid_argument);
    REQUIRE_THROWS_AS(read_terminals("assembly_mm_z_up\na unknown nc - - 0 0 0 - - -"), std::invalid_argument);
    SECTION("revision exchanged the pair") {
        std::swap(d.terminals[2].next, d.terminals[3].next);
        refuses(d, "pin_swap F.P -> A1 got A2");
        refuses(d, "polarity_or_role F.N -> A2");
    }
    SECTION("broken internal link") {
        d.terminals[12].next.clear();
        refuses(d, "floating_supply R1 -> T");
    }
    SECTION("new pad omitted") {
        d.expected.erase("D.P");
        refuses(d, "unmapped D.P");
    }
    SECTION("signal opens at the die") {
        d.terminals[0].next = "missing";
        refuses(d, "open D.P -> F.P");
    }
    SECTION("net rename") {
        d.terminals[15].net = "VDDIO";
        refuses(d, "net_mismatch T -> B");
    }
    SECTION("bad return") {
        d.terminals[0].reference = "floating";
        refuses(d, "floating_reference D.P");
    }
    SECTION("duplicate physical and logical pins") {
        d.terminals[0].net = "DN";
        refuses(d, "duplicate_signal D.P");
        refuses(d, "net_role_conflict D.P");
        d.terminals.push_back(d.terminals.front());
        refuses(d, "duplicate_pin D.P");
    }
    SECTION("NC destination") {
        d.terminals[2].next = "NC";
        refuses(d, "connected_nc F.P -> A1");
        d.terminals.back().next = "A1";
        refuses(d, "connected_nc NC");
    }
    SECTION("shorted pads") {
        d.terminals[2].next = "A2";
        refuses(d, "short F.P -> A1");
    }
    SECTION("through endpoint") {
        d.terminals[4].next = "A1";
        refuses(d, "invalid_boundary F.P -> A1");
    }
    SECTION("no evidence") {
        d.expected.clear();
        refuses(d, "missing_internal_map");
    }
}

TEST_CASE("Parabolic loop sweep, clearance and partial inductances", "[package_codesign]") {
    auto d = module();
    const auto r = check(d);
    const auto& w = r.wires.front();
    REQUIRE(w.profile.size() == 4);
    REQUIRE(w.profile[2].z == 0.2);
    REQUIRE(r.wires.back().profile.size() == 5);
    REQUIRE(w.length_mm > 2);
    REQUIRE(w.inductance_nh / w.length_mm > 0.9);
    REQUIRE(w.inductance_nh / w.length_mm < 1.05);
    REQUIRE(std::abs(w.resistance_ohm - 2.44e-5 * w.length_mm / (std::numbers::pi * 0.0125 * 0.0125)) < 1e-12);
    REQUIRE(r.pairs.front().mutual_nh > 0);
    REQUIRE(r.pairs.front().mutual_nh < w.inductance_nh);
    REQUIRE(r.pairs.front().gap_mm > 0.17);
    d.bonds[1].metal = Metal::aluminum;
    REQUIRE(check(d).wires[1].resistance_ohm > r.wires[1].resistance_ohm);
    SECTION("parallel endpoints hide a sweeping collision") {
        d.bonds[0].sweep_mm = 0.2;
        refuses(d, "wire_clearance D.P D.N");
    }
    SECTION("projection alone is insufficient") {
        std::swap(d.terminals[2].position, d.terminals[3].position);
        refuses(d, "wire_clearance D.P D.N");
        d.bonds[1].peak_mm = 0.6;
        REQUIRE(check(d).pairs.front().gap_mm > 0.05);
    }
    SECTION("bonded chiplet length includes the loop") {
        d.terminals[4].kind = d.terminals[5].kind = Kind::receiver;
        d.bonds[1].peak_mm = 0.6;
        d.bundles["BoW"] = {{"D.P", "D.N"}, 0.1};
        refuses(d, "lane_skew BoW");
        d.bundles["BoW"].max_skew_mm = 1;
        const auto lengths = check(d);
        REQUIRE(std::abs(lengths.skew_mm.at("BoW") - (lengths.wires[1].length_mm - lengths.wires[0].length_mm))
                < 1e-12);
    }
    SECTION("wire range") {
        d.bonds[0].diameter_mm = 1e-200;
        refuses(d, "wire_range D.P");
    }
    SECTION("assembly limits") {
        d.rules.max_span_mm = 1.9;
        d.rules.min_bend_deg = 179;
        d.rules.mold_top_mm = 0.25;
        refuses(d, "span D.P");
        refuses(d, "bend D.N");
        refuses(d, "mold D.P");
    }
    SECTION("incomplete model") {
        d.bonds.clear();
        refuses(d, "missing_loop D.N");
    }
}

TEST_CASE("C4 density limits, temperature derating and pitch", "[package_codesign]") {
    auto d = module();
    const double at25 = check(d).max_current_a.at("C1");
    REQUIRE(std::abs(at25 - 0.08 * std::numbers::pi) < 1e-12);
    d.bumps[0].current_a = at25;
    check(d);
    d.bumps[0].temperature_c = 90;
    refuses(d, "electromigration C1");
    d.bumps[0].temperature_c = 25;
    d.rules.blech_a_mm = 1;
    refuses(d, "electromigration C1");
    d.rules.pitch_mm = 0.21;
    refuses(d, "pitch C2 C1");
    d.traces.clear();
    REQUIRE(PackageCodesignEngine::verify(d).limitations.back() == "missing_rdl_geometry R2");
    d.bumps.pop_back();
    refuses(d, "missing_bump C2");
}

TEST_CASE("Mirrored chiplet array preserves lane IDs and audits physical skew", "[package_codesign]") {
    auto d = module();
    d.bonds.clear();
    for (size_t i = 0; i < 2; ++i) {
        d.terminals[i].interface_name = "UCIe";
        d.terminals[i + 2].kind = Kind::microbump;
        d.terminals[i + 4].kind = Kind::receiver;
        d.terminals[i + 4].position.y = 0.2 - d.terminals[i + 4].position.y;
        d.bumps.push_back({d.terminals[i + 2].id, "chiplet", 0.05});
        d.traces.push_back({d.terminals[i + 2].id, "RDL2", 0.01});
    }
    d.bundles["die_link"] = {{"D.P", "D.N"}, 0.025};
    refuses(d, "spacing F.N F.P");
    d.traces.back().layer = "RDL3";
    REQUIRE(check(d).skew_mm.at("die_link") == 0);
    d.terminals[4].position.x += 0.2;
    refuses(d, "lane_skew die_link");
    d.traces.back().width_mm = 0.009;
    refuses(d, "width F.N");
}

TEST_CASE("Five analytical sections preserve passivity and delay over the band", "[package_codesign]") {
    auto d = module();
    d.channel = Channel{{"D.P"},
                        {{"ESD", {{0, 0, 0.3e-12}}, {}, {}},
                         {"bond", {{0.1, 2e-9, 0}}, {}, {}},
                         {"board", {{0, 0, 0, 52, 100e-12}}, {}, {}},
                         {"BGA", {{0.02, 0.5e-9, 0.1e-12}}, {}, {}},
                         {"receiver", {{0, 0, 0.2e-12}}, {}, {}}}};
    for (int i = 1; i <= 400; ++i) d.hz.push_back(i * 1e8);
    d.hz.insert(d.hz.begin(), 1e7);
    auto r = check(d);
    REQUIRE(r.provenance == "analytical_cascaded");
    REQUIRE(r.bins.size() == 401);
    for (const auto& bin : r.bins) {
        REQUIRE(std::norm(bin.s[0][0]) + std::norm(bin.s[1][0]) <= 1 + 1e-9);
    }
    REQUIRE(std::abs(r.bins.back().s[1][0]) < 0.5);
    REQUIRE(*r.bins[1].flight_s[0] > 1e-10);
    d.channel->stages = {{"line", {{0, 0, 0, 50, 1e-10}}, {}, {}}};
    r = check(d);
    REQUIRE(std::abs(*r.bins[2].flight_s[0] - 1e-10) < 1e-20);
    REQUIRE(std::abs(r.bins[2].s[0][0]) < 1e-12);
    d.channel->stages[0].lanes[0].r_ohm = -1;
    refuses(d, "invalid_section");
}

TEST_CASE("The same loop supplies channel RL and off-diagonal coupling", "[package_codesign]") {
    auto d = module();
    d.hz = {1e9};
    const Stage bond{"wire", {}, {}, {}, true};
    d.channel = Channel{{"D.P"}, {bond}};
    auto r = check(d);
    const auto& w = r.wires.front();
    const Complex z{w.resistance_ohm, 2 * std::numbers::pi * w.inductance_nh};
    const auto transmission = 100. / (100. + z);
    REQUIRE(std::abs(r.bins[0].s[1][0] - transmission) < 1e-12);
    REQUIRE(std::abs(*r.bins[0].insertion_loss_db[0] + 20 * std::log10(std::abs(transmission))) < 1e-12);
    REQUIRE(std::abs(*r.bins[0].return_loss_db[0] + 20 * std::log10(std::abs(1. - transmission))) < 1e-12);
    d.channel->pads.push_back("D.N");
    r = check(d);
    REQUIRE(std::abs(r.bins[0].s[3][0]) > 0.01);
    REQUIRE(std::abs(r.bins[0].s[3][0] - r.bins[0].s[2][1]) < 1e-12);
    d.channel->stages.front().lanes.push_back({});
    refuses(d, "ambiguous_bond_stage wire");
}

TEST_CASE("Measured coupling survives both interfaces, including reflections", "[package_codesign]") {
    auto d = module();
    d.hz = {1e7};
    const Stage coupled{"package",
                        {},
                        R"(! left P,N then right P,N
# Hz S RI R 50
10000000 0 0 0 0 .7 0 .1 0
0 0 0 0 .1 0 .7 0
.7 0 .1 0 0 0 0 0
.1 0 .7 0 0 0 0 0
)",
                        {"D.P", "D.N"}};
    auto rx = coupled;
    rx.id = "receive";
    d.channel = Channel{{"D.P", "D.N"}, {coupled, rx, {"die", {{}, {}}, {}, {}}}};
    auto r = check(d);
    REQUIRE(r.provenance == "touchstone_cascaded");
    REQUIRE(std::abs(r.bins[0].s[2][0] - 0.50) < 1e-12);
    REQUIRE(std::abs(r.bins[0].s[3][0] - 0.14) < 1e-12);
    REQUIRE(r.limitations[2].find("coupling") != std::string::npos);
    auto& first = d.channel->stages[0];
    std::swap(first.port_order[0], first.port_order[1]);
    refuses(d, "invalid_port_order package");
    d.channel = Channel{{"D.P"}, {{"bad", {}, "# Hz S RI R 50\n1e7 .6 0 .6 0 .6 0 .6 0", {"D.P"}}}};
    refuses(d, "nonpassive_channel");
    REQUIRE(PackageCodesignEngine::verify(d).bins.empty());
    auto& block = d.channel->stages[0];
    block.touchstone = "# Hz S RI R 50\n1e7 .2 0 .7 0 .4 0 .2 0";
    auto second = block;
    second.id = "next";
    d.channel->stages.push_back(second);
    r = check(d);
    REQUIRE(std::abs(r.bins[0].s[1][0] - .49 / .96) < 1e-12);
    REQUIRE(std::abs(r.bins[0].s[0][0] - (.2 + .4 * .2 * .7 / .96)) < 1e-12);
    for (auto& b : d.channel->stages) b.touchstone = "# Hz S RI R 50\n1e7 1 0 0 0 0 0 1 0";
    refuses(d, "singular_interface");
    d.channel->stages[0].touchstone = "# Hz S RI R 50\n1e7 0 0";
    refuses(d, "incomplete_touchstone");
}

TEST_CASE("An ideal series-resonant decap shorts the package supply", "[package_codesign]") {
    auto d = module();
    d.hz = {1. / (2 * std::numbers::pi)};
    d.pdn = Pdn{"D.V", {1}, {}, {}, {}, {{0, 1, 1}}, 1, 0.1};
    const auto r = check(d);
    REQUIRE(r.provenance == "analytical_cascaded");
    REQUIRE(r.bins[0].die_ohm == Complex{});
    d.pdn->parallel_bumps = 0;
    refuses(d, "invalid_pdn");
}

TEST_CASE("Die decoupling moves the package antiresonance, JSON is reproducible", "[package_codesign]") {
    auto d = module();
    d.pdn = Pdn{"D.V",
                {0.003, 3e-9},
                {0.001, 0.6e-9},
                {0.002, 0.4e-9},
                {{0.01, 0.2e-9, 1e-6}},
                {{0.005, 0.01e-9, 100e-9}},
                2,
                1e-9};
    for (int i = 10; i <= 600; ++i) d.hz.push_back(i * 1e6);
    const auto a = check(d);
    REQUIRE_FALSE(a.antiresonance_hz.empty());
    const auto peak = a.antiresonance_hz.back();
    REQUIRE(peak > 300e6);
    REQUIRE(peak < 400e6);
    d.pdn->die_f *= 4;
    const auto b = check(d);
    REQUIRE_FALSE(b.antiresonance_hz.empty());
    REQUIRE(b.antiresonance_hz.back() > peak * 0.45);
    REQUIRE(b.antiresonance_hz.back() < peak * 0.55);
    REQUIRE(std::abs(b.bins.back().die_ohm) > 0);
    d.hz.resize(2);
    d.channel = Channel{{"D.P"}, {{"board", {{0.2, 0, 0}}, {}, {}}}};
    auto r = check(d);
    REQUIRE(r.json() == check(d).json());
    r.limitations.push_back("quoted \"name\"\n\\");
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(r.json()).parse(parsed, error));
    REQUIRE(parsed.obj_val.at("limitations").arr_val.back().str_val == r.limitations.back());
    d.hz.push_back(d.hz.front());
    refuses(d, "invalid_grid");
    d.hz.clear();
    refuses(d, "missing_frequencies");
}
}  // namespace
