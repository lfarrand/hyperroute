// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/wire_antenna_mom.hpp"

#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("wire elements have deterministic dimensions and a single centre feed", "[wire_mom]") {
    WireAntennaModel m;
    const auto dipole = generate_nec2_deck(m);
    CHECK(dipole == generate_nec2_deck(m));
    CHECK_THAT(dipole, ContainsSubstring("GW 1 21 0 0 -0.25 0 0 0.25 "));
    CHECK_THAT(dipole, ContainsSubstring("GE 0\nFR 0 1 0 0 299.792458 0\nEX 0 1 11 0 1 0\nRP 0 19 36"));
    m.topology = WireTopology::yagi;
    m.directors = 2;
    m.load_ohm = 5;
    m.phi_count = 1;
    const auto array = generate_nec2_deck(m);
    CHECK_THAT(array, ContainsSubstring("GW 2 21 -0.2 -0.26 0 -0.2 0.26 0 "));
    CHECK_THAT(array, ContainsSubstring("GW 4 21 0.4 -0.225 0 0.4 0.225 0 "));
    CHECK_THAT(array, ContainsSubstring("LD 4 1 11 11 5 0"));
    CHECK_THAT(array, ContainsSubstring("RP 0 19 1 "));
    m.spacing_m = 2 * m.radius_m;
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    m.radius_m = 1e-6;
    m.spacing_m = 1e-5;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("join"));
    m.spacing_m = .2;
    m.director_m = .001;
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    m.director_m = .45;
    m.directors = 64;
    m.segments = 41;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("2048"));
}

TEST_CASE("whip return and soil singularity are explicit", "[wire_mom]") {
    WireAntennaModel m;
    m.topology = WireTopology::whip;
    m.segments = 10;
    m.ground = WireGround::perfect;
    const auto image = generate_nec2_deck(m);
    CHECK_THAT(image, ContainsSubstring("GW 1 10 0 0 0 0 0 0.25 "));
    CHECK_THAT(image, ContainsSubstring("GE 1\nGN 1\n"));
    CHECK_THAT(image, ContainsSubstring("EX 0 1 1 0 1 0\nRP 0 10 "));
    m.height_m = .01;
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    m.ground = WireGround::sommerfeld_norton;
    const auto soil = generate_nec2_deck(m);
    CHECK_THAT(soil, ContainsSubstring("GW 5 10 0 0 0.01 0 -0.25 0.01 "));
    CHECK_THAT(soil, ContainsSubstring("GN 2 0 0 0 13 0.005"));
    m.conductivity_s_m = -1;
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    m.conductivity_s_m = .01;
    m.height_m = 2 * m.radius_m;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("touch"));
    m.height_m = 1e10;
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    for (double z : {0., -1., m.radius_m}) {
        m.height_m = z;
        CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("height"));
    }
}

TEST_CASE("helix has continuous chords and one driven tag", "[wire_mom]") {
    WireAntennaModel m;
    m.topology = WireTopology::helix;
    CHECK_NOTHROW(generate_nec2_deck(m));
    m.turns = 3;
    m.segments = 63;
    const auto deck = generate_nec2_deck(m);
    CHECK_THAT(deck, ContainsSubstring("EX 0 32 1 0 1 0"));
    std::istringstream rows(deck.substr(deck.find("GW ")));
    std::string card, last;
    for (int i = 1; i <= m.segments; ++i) {
        std::string x, y, z, radius;
        int tag = 0, n = 0;
        REQUIRE(rows >> card >> tag >> n >> x >> y >> z);
        CHECK(card == "GW");
        CHECK(tag == i);
        CHECK(n == 1);
        if (i > 1) CHECK(last == x + " " + y + " " + z);
        REQUIRE(rows >> x >> y >> z >> radius);
        last = x + " " + y + " " + z;
    }
    m.extended_kernel = true;
    m.radius_m = .001;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("kernel"));
    m.radius_m = .00001;
    m.coil_radius_m = .2;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("bend"));
    m.coil_radius_m = .02;
    m.pitch_m = m.radius_m;
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    m.pitch_m = .05;
    m.turns = 10;
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
}

TEST_CASE("wire geometry guards apply at both kernel limits", "[wire_mom]") {
    WireAntennaModel m;
    m.segments = 1;
    m.length_m = .001;
    m.radius_m = .001 / 8;
    CHECK_NOTHROW(generate_nec2_deck(m));
    m.radius_m *= 1.01;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("kernel"));
    m.extended_kernel = true;
    m.radius_m = .001 / 2;
    CHECK_THAT(generate_nec2_deck(m), ContainsSubstring("EK\n"));
    m.radius_m *= 1.01;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("kernel"));
    m.radius_m = .00001;
    m.length_m = .1;
    CHECK_NOTHROW(generate_nec2_deck(m));
    for (double length : {.0009999, .100001, -1., std::numeric_limits<double>::infinity()}) {
        m.length_m = length;
        CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    }
    m.length_m = .05;
    m.radius_m = .008;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("2*pi"));
    for (double invalid : {0., -1., std::numeric_limits<double>::quiet_NaN()}) {
        m = {};
        m.radius_m = invalid;
        CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
        m = {};
        m.frequency_hz = invalid;
        CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
    }
    m = {};
    m.segments = 20;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("odd"));
    m = {};
    m.pcb_trace = true;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("FDTD/FEM"));
    m.pcb_trace = false;
    m.substrate_er = 4.3;
    CHECK_THROWS_WITH(generate_nec2_deck(m), ContainsSubstring("dielectric"));
    m = {};
    m.topology = static_cast<WireTopology>(99);
    CHECK_THROWS_AS(generate_nec2_deck(m), std::invalid_argument);
}

const std::string response = R"(FREQUENCY : 1.0000E+02 MHz
---- ANTENNA INPUT PARAMETERS ----
TAG SEG VOLTAGE CURRENT IMPEDANCE
1 1 1 0 .01 -.01 50 50 .01 -.01 .005
---- CURRENTS AND LOCATION ----
1 1 0 0 0 .03 .01 -.01 .01414 -45
---- POWER BUDGET ----
EFFICIENCY = 96.25 Percent
---- RADIATION PATTERNS ----
0 0 -999.99 -999.99 -999.99 0 0 0 0 0 0
90 0 1 0 2.15 .5 3 RIGHT 1 90 2 180
DATA CARD No: 4 EN
)";

TEST_CASE("wire response keeps complex fields, currents and mismatch", "[wire_mom]") {
    const auto r = parse_nec2_output(response);
    CHECK(r.frequency_hz == 1e8);
    CHECK(r.impedance_ohm == std::complex<double>(50, 50));
    CHECK(std::abs(r.s11 - std::complex<double>(.2, .4)) < 1e-12);
    CHECK(std::abs(r.vswr - 2.61803398875) < 1e-10);
    CHECK(r.efficiency_percent == 96.25);
    REQUIRE(r.currents_a.size() == 1);
    CHECK(r.currents_a.front() == std::complex<double>(.01, -.01));
    REQUIRE(r.pattern.size() == 2);
    CHECK(r.pattern[1].gain_dbi == 2.15);
    CHECK(std::abs(r.pattern[1].r_e_theta_v - std::complex<double>(0, 1)) < 1e-12);
    CHECK(std::abs(r.pattern[1].r_e_phi_v + 2.) < 1e-12);
    CHECK(parse_nec2_output(response, 75).s11 != r.s11);
}

TEST_CASE("bad or ambiguous wire responses cannot pass", "[wire_mom]") {
    CHECK_THROWS_AS(parse_nec2_output(response, 0), std::invalid_argument);
    CHECK_THROWS_AS(parse_nec2_output(response + response), std::invalid_argument);
    CHECK_THROWS_AS(parse_nec2_output(""), std::invalid_argument);
    for (const auto& [before, after] : std::initializer_list<std::pair<std::string, std::string>>{
             {"50 50", "-1 50"},
             {"96.25", "101"},
             {"96.25", "NaN"},
             {"MHz", "kHz"},
             {"1 1 0 0 0", "2 1 0 0 0"},
             {"2.15", "*****"},
             {"RIGHT", "BAD"},
             {"90 0 1", "190 0 1"},
             {"2 180", "2"},
             {"1 1 1 0", "1 1 1 0 .01 -.01 50 50\n1 1 1 0"}}) {
        auto bad = response;
        bad.replace(bad.find(before), before.size(), after);
        CAPTURE(before, after);
        CHECK_THROWS_AS(parse_nec2_output(bad), std::invalid_argument);
    }
}

}  // namespace
