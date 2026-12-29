// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Cross-platform golden sessions. Routing must be identical on every operating system, compiler
// and standard library (AGENTS.md). Each case routes a synthetic board and compares a hash of the
// session text with a stored value; the three build-test jobs (Linux GCC, Windows MSVC, macOS
// Clang) run them, so a platform that routes differently fails.
//
// A change that moves these boards on purpose updates the stored hashes: the failure prints the
// new value. Change them only when the routing change is intended, in the same pull request.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/version.hpp"

using namespace kr;
using namespace krtest;

namespace kr::golden {

// 64-bit FNV-1a: small, and the same on every platform.
std::uint64_t fnv1a(const std::string& s) {
    std::uint64_t h = 0xcbf29ce484222325ULL;  // offset basis
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ULL;  // FNV prime
    }
    return h;
}

std::string hex(std::uint64_t v) {
    char buf[19];
    std::snprintf(buf, sizeof buf, "0x%016llx", static_cast<unsigned long long>(v));
    return buf;
}

// The session text with the version left out, so a version bump doesn't move the hashes.
std::string session_text(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "golden", "golden.dsn");
    std::string s = os.str();
    const std::string v = "(host_version \"" KR_VERSION "\")";
    const auto at = s.find(v);
    if (at != std::string::npos) s.replace(at, v.size(), "(host_version)");
    return s;
}

}  // namespace kr::golden

namespace {

using kr::golden::fnv1a;
using kr::golden::hex;

// Two-layer through-hole board: three rows of two-pin parts with nets that cross, so routing
// negotiates, uses vias and pull-tight bends tracks diagonally.
BoardSpec crossing_board() {
    BoardSpec s;
    s.w = 30000;
    s.h = 24000;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col)
            s.comps.push_back({"THT2", "R" + std::to_string(row * 4 + col + 1), 4000.0 + col * 7000, 4000.0 + row * 8000});
    // Each net joins a pin in the top row with one in the bottom row, crossing over.
    for (int k = 0; k < 4; ++k) {
        const std::string top = "R" + std::to_string(k + 1), bot = "R" + std::to_string(8 + 4 - k);
        const std::string mid = "R" + std::to_string(4 + ((k + 1) % 4) + 1);
        s.nets.push_back({"A" + std::to_string(k), {top + "-1", bot + "-2"}});
        s.nets.push_back({"B" + std::to_string(k), {top + "-2", mid + "-1", bot + "-1"}});
    }
    return s;
}

// Four-layer SMD board with a wide class: neck-down near pads, inner layers, vias.
BoardSpec smd_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 4;
    for (int k = 0; k < 6; ++k) {
        s.comps.push_back({"SMD2", "U" + std::to_string(k + 1), 3000.0 + k * 3600, 3000});
        s.comps.push_back({"SMD2", "V" + std::to_string(k + 1), 3000.0 + k * 3600, 13000});
    }
    for (int k = 0; k < 6; ++k) {
        s.nets.push_back({"S" + std::to_string(k), {"U" + std::to_string(k + 1) + "-1", "V" + std::to_string(6 - k) + "-2"}});
        s.nets.push_back({"T" + std::to_string(k), {"U" + std::to_string(k + 1) + "-2", "V" + std::to_string(k + 1) + "-1"}});
    }
    s.classes = "    (class pwr S0 S5 (rule (width 600) (clearance 250)))\n";
    return s;
}

// A stored hash can preserve a broken route. Check clearance and connectivity separately.
void check_copper(const Board& b, const RouteResult& r, const RouterOptions& o) {
    CHECK(verify_routes(b, r, o).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t i = 0; i < r.nets.size(); ++i)
        if (r.nets[i].complete()) {
            INFO("net " << b.nets[i].name);
            CHECK(krtest::copper_connected(b, r, static_cast<int>(i)));
        }
}

constexpr std::uint64_t kCrossingHash = 0x654bfb51ba711c29ULL;

struct Case {
    const char* name;
    BoardSpec spec;
    RouterOptions opt;
    std::uint64_t hash;
};

RouterOptions golden_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.threads = 2;  // output is the same for any count; two exercise the batches
    return o;
}

}  // namespace

TEST_CASE("golden: FNV-1a matches the published test vectors", "[golden]") {
    CHECK(fnv1a("") == 0xcbf29ce484222325ULL);
    CHECK(fnv1a("a") == 0xaf63dc4c8601ec8cULL);
    CHECK(fnv1a("foobar") == 0x85944171f73967e8ULL);
    CHECK(hex(0x1aULL) == "0x000000000000001a");
}

TEST_CASE("golden: sessions are identical on every platform", "[golden]") {
    RouterOptions rev = golden_opts();
    rev.grid_um = 50;
    rev.max_iterations = 2;
    rev.repair_rounds = 0;
    const Case cases[] = {
        {"crossing", crossing_board(), golden_opts(), kCrossingHash},
        {"smd-4-layer", smd_board(), golden_opts(), 0x26d319b74fa4269bULL},
        {"reverse-conflict", reverse_conflict_board(4000), rev, 0xd1f50581d2f7b657ULL},
    };
    for (const auto& c : cases) {
        Board b = read_dsn(make_dsn(c.spec));
        RouteResult r = route_board(b, c.opt);
        INFO(c.name);
        check_copper(b, r, c.opt);
        const std::string text = kr::golden::session_text(b, r);
        const std::uint64_t h = fnv1a(text);
        INFO(c.name << ": session hash " << hex(h) << " (stored " << hex(c.hash) << "), " << text.size() << " bytes, "
                    << r.connections_routed << "/" << r.connections << " routed");
        CHECK(h == c.hash);
    }
}

TEST_CASE("golden: search rules keep the crossing board session and work across thread counts", "[golden][search_contract]") {
    const Board b = read_dsn(make_dsn(crossing_board()));
    struct Expected {
        SearchContract rule;
        std::uint64_t hash;
        long long expansions;
        long long searches;
    };
    const Expected cases[] = {
        {SearchContract::Off, kCrossingHash, 700776, 89},
        {SearchContract::Index, 0x99773c42681b04a5ULL, 244794, 62},
        {SearchContract::Straight, 0xe59ed9d83da54697ULL, 244794, 62},
    };
    for (const auto& c : cases) {
        std::string first;
        long long nodes = 0;
        for (int threads : {1, 4, 16}) {
            CAPTURE(static_cast<int>(c.rule), threads);
            RouterOptions o = golden_opts();
            o.search_contract = c.rule;
            o.threads = threads;
            const RouteResult r = route_board(b, o);
            check_copper(b, r, o);
            const std::string text = kr::golden::session_text(b, r);
            const auto hash = fnv1a(text);
            INFO("session hash " << hex(hash));
            CHECK(hash == c.hash);
            CHECK(r.expansions == c.expansions);
            CHECK(r.searches == c.searches);
            if (threads == 1) {
                first = text;
                nodes = r.work.contract_nodes;
            } else {
                CHECK(text == first);
                CHECK(r.work.contract_nodes == nodes);
            }
        }
    }
}
