// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Deterministic mutation fuzzing of the DSN reader (and a short route of whatever parses).
// Every mutant must either parse or throw a std::exception; nothing may crash or hang.
// fuzz/fuzz_dsn.cpp is the libFuzzer equivalent for longer runs.
#include <catch2/catch_test_macros.hpp>

#include <random>
#include <string>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"

using namespace kr;

namespace {
std::string seed_dsn() {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}, {"SMD2", "C1", 10000, 8000, "back", 90}};
    s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "C1-1"}}, {"C", {"C1-2", "R2-2"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  9000 1000 11000 1000 11000 2000 9000 2000))\n"
        "    (plane C (polygon B.Cu 0  100 100 19900 100 19900 9900 100 9900) (window (polygon B.Cu 0 1 1 2 1 2 2)))\n";
    s.classes = "    (class wide A (rule (width 400) (clearance 250)))\n";
    s.wiring = "    (wire (path F.Cu 250 2000 2000 3000 2000) (net B) (type protect))\n";
    return krtest::make_dsn(s);
}

std::string mutate(std::string t, std::mt19937& rng) {
    static const char* tokens[] = {"(", ")", "\"", "-1e308", "nan", "inf", "1e400", "0", "-0", "999999999999",
                                   "(pcb", "(structure", "(layer F.Cu", "(net", "(pins", "(place", "(image",
                                   "(padstack", "(shape", "(polygon", "(circle", "(rect", "(path", "(via", "(wire",
                                   "(class", "(rule", "(width", "(clearance", "(plane", "(window", "(keepout", " ", "\n"};
    const int ops = 1 + static_cast<int>(rng() % 4);
    for (int k = 0; k < ops && !t.empty(); ++k) {
        std::size_t at = rng() % t.size();
        switch (rng() % 6) {
            case 0: t.erase(at, 1 + rng() % 8); break;                                  // delete
            case 1: t.insert(at, tokens[rng() % (sizeof tokens / sizeof *tokens)]); break;  // insert token
            case 2: t[at] = static_cast<char>(rng() % 256); break;                       // random byte
            case 3: t.resize(at); break;                                                 // truncate
            case 4: {                                                                    // duplicate a span
                std::size_t len = std::min<std::size_t>(t.size() - at, 1 + rng() % 64);
                t.insert(at, t.substr(at, len));
                break;
            }
            default: {  // swap a number for an extreme one
                std::size_t d = t.find_first_of("0123456789", at);
                if (d != std::string::npos) t.replace(d, 1, tokens[3 + rng() % 7]);
            }
        }
    }
    return t;
}
}  // namespace

TEST_CASE("fuzz: mutated DSN parses or throws, and routing what parses is safe", "[fuzz]") {
    const std::string base = seed_dsn();
    REQUIRE_NOTHROW(read_dsn(base));
    std::mt19937 rng(12345);
    int parsed = 0, rejected = 0;
    for (int i = 0; i < 1500; ++i) {
        std::string m = mutate(base, rng);
        Board b;
        try {
            b = read_dsn(m);
        } catch (const std::exception&) {
            ++rejected;
            continue;
        }
        ++parsed;
        if (i % 10 != 0) continue;  // route a sample of the boards that parse
        RouterOptions o;
        o.max_iterations = 2;
        o.max_cells = 2e6;
        o.time_limit_s = 2;
        o.threads = 1;
        try {
            RouteResult r = route_board(b, o);
            CHECK(r.connections_routed <= r.connections);
            CHECK(verify_routes(b, r, o).size() < 1000000);  // runs without crashing
        } catch (const std::exception&) {
            // a board too odd to route is reported as an error, never a crash
        }
    }
    INFO("parsed " << parsed << ", rejected " << rejected);
    CHECK(parsed > 50);
    CHECK(rejected > 50);
}

TEST_CASE("fuzz: random bytes never crash the s-expression parser", "[fuzz]") {
    std::mt19937 rng(777);
    for (int i = 0; i < 3000; ++i) {
        std::string t(rng() % 200, '\0');
        for (auto& c : t) c = "()\" \nab1.-\\"[rng() % 12];
        try {
            (void)read_dsn(t);
        } catch (const std::exception&) {
        }
    }
    SUCCEED();
}

TEST_CASE("fuzz regression: a net with no terminals in a batch", "[fuzz]") {
    // Found by fuzz_dsn: a net whose pads are all off the board has an empty window, and
    // clipping a batch to it converted +-1e300 to int (undefined behaviour).
    krtest::BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 9000, 5000}, {"TP1", "X", 50000, 5000}, {"TP1", "Y", 60000, 5000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"OFF", {"X-1", "Y-1"}}};
    Board b = read_dsn(krtest::make_dsn(s));
    RouterOptions o;
    o.edge_clearance_um = 300;
    RouteResult r = route_board(b, o);
    CHECK(r.nets[0].complete());
    // Plan item 36: nothing of the net is on the board, so it has nothing to route or count.
    CHECK(r.nets[1].connections == 0);
    CHECK(r.nets[1].connections_off_board == 1);
    CHECK(r.nets[1].wires.empty());
    CHECK(r.off_board_pads.size() == 2);
    CHECK(r.connections == 1);
    CHECK(r.nets_to_route == 1);
}
