// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal_explain_unrouted.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <iostream>
#include <stdexcept>

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr::metal_explain;
#if defined(__APPLE__) && !defined(KR_EXPLAIN_CPU_ONLY)
constexpr bool live = true;
#else
constexpr bool live = false;
#endif

Grid board(int w, int h, int layers = 1) {
    return {{w, h, layers}, -5000, 9000, 250, std::vector<Cell>(std::size_t(w) * h * layers)};
}

Search query(uint32_t order, int net, int w, int h, int layers = 1) {
    return {order, net, "N" + std::to_string(net), "J1-" + std::to_string(order), "negotiation",
            0, 0, 0, {w, h, layers}, {0}, {uint32_t(w * h * layers - 1)}};
}

void identical(const Report& actual, const Report& oracle) {
    REQUIRE(actual.results == oracle.results);
    REQUIRE(actual.text == oracle.text);
    REQUIRE(actual.json == oracle.json);
    REQUIRE(actual.window_buckets == oracle.window_buckets);
}

Report parity(const Grid& grid, const std::vector<Search>& jobs, std::size_t buckets, int repeats = 1) {
    const auto seq = explain(grid, jobs);
    REQUIRE(seq.window_buckets == buckets);
    REQUIRE(seq.results.size() == jobs.size());
    REQUIRE(seq.gpu_searches == 0);
    REQUIRE(seq.cpu_fallback_searches == 0);
    for (auto n : {1u, 4u, 16u}) {
        CAPTURE(n);
        identical(explain(grid, jobs, {Backend::Pool, n}), seq);
    }
    const auto text_hash = kr::input_sha256(seq.text), json_hash = kr::input_sha256(seq.json);
    for (int i = 0; i < repeats; ++i) {
        CAPTURE(i);
        const auto result = explain(grid, jobs, {Backend::Metal, 4});
        REQUIRE(result.gpu_searches == (live ? jobs.size() : 0));
        REQUIRE(result.cpu_fallback_searches == (live ? 0 : jobs.size()));
        identical(result, seq);
        REQUIRE(kr::input_sha256(result.text) == text_hash);
        REQUIRE(kr::input_sha256(result.json) == json_hash);
    }
    if (live && repeats > 1)
        std::cout << repeats << " Metal runs, " << jobs.size() << " searches, text SHA-256 " << text_hash
                  << ", JSON SHA-256 " << json_hash << '\n';
    return seq;
}

TEST_CASE("Shared blocker marks are private even for searches from opposite sides", "[metal_explain]") {
    auto g = board(7, 1);
    g.cells[3] = {0, 42, -25};
    auto left = query(2, 17, 7, 1), right = query(1, 31, 7, 1);
    std::swap(right.sources, right.targets);
    const auto result = parity(g, {left, query(3, 0, 7, 1), right}, 1);
    const Witness shared{0, 42, 3, -25, -4250, 9000, 0};
    for (unsigned i : {0, 1}) {
        const auto& e = result.results[i];
        CHECK(e.net_order_index == i + 1);
        CHECK(e.kind == Kind::OtherNets);
        CHECK(e.frontier_cells == 1);
        CHECK(e.blocker == shared);
        CHECK(e.bottleneck == shared);
    }
    CHECK(result.results[2].kind == Kind::Reachable);
    CHECK_FALSE(result.results[2].blocker);
    CHECK_FALSE(result.results[2].bottleneck);
    CHECK(result.text.starts_with("unrouted connections, explained:\n  N31 J1-1 at ("));
    CHECK(result.text.find("blocked by other nets; blockers: 0 (obstacle 42, cell 3)") != std::string::npos);
    CHECK(result.json.find("\"bare_board_proven\": true") == std::string::npos);
}

TEST_CASE("Canonical frontier and tightest gap have independent exact integer ties", "[metal_explain]") {
    auto g = board(12, 6, 3);
    auto s = query(9, 0, 5, 4, 2);
    s.x = 4;
    s.y = 1;
    s.layer = 1;
    s.sources = {0, 0, 20};
    s.targets = {4, 39, 39};
    // Wall at global x=6. Its far face and the isolated object beyond it are unseen.
    for (int z : {1, 2})
        for (int y = 1; y <= 4; ++y) g.cells[(z * 6 + y) * 12 + 6] = {7, 1, 70};
    g.cells[90] = {3, 90, 10};
    g.cells[102] = g.cells[114] = {3, 45, 20};
    g.cells[162] = g.cells[174] = {8, 0, -12};
    g.cells[92] = {1, 0, -1000};
    auto r = parity(g, {s}, 1).results.at(0);
    CHECK(r.frontier_cells == 8);
    CHECK(r.blocker == Witness{3, 45, 102, 20, -3500, 9500, 1});
    CHECK(r.bottleneck == Witness{8, 0, 162, -12, -3500, 9250, 2});
    g.cells[162] = {};
    CHECK(parity(g, {s}, 1).results[0].kind == Kind::Reachable);
}

TEST_CASE("Window buckets preserve pad order, clip padding and isolate layers", "[metal_explain]") {
    auto g = board(18, 10, 2);
    for (int y = 0; y < 8; ++y) g.cells[y * 18 + 3] = {fixed, 6, -8};
    auto a = query(7, 4, 15, 8), b = query(7, 4, 8, 8);
    a.pad = "A\"\\\t";
    b.pad = "B";
    b.stage = "no path during negotiation";
    auto c = query(2, 1, 7, 7);
    c.x = 5;
    auto d = query(1, 20, 7, 8, 2);
    d.targets = {6};  // only reachable by changing layer twice
    auto e = query(5, 2, 8, 9);
    const auto report = parity(g, {a, c, e, b, d}, 4);
    CHECK(report.results[0].net_order_index == 1);
    CHECK(report.results[1].net_order_index == 2);
    CHECK(report.results[2].net_order_index == 5);
    for (int i : {0, 1, 2}) CHECK(report.results[i].kind == Kind::Reachable);
    for (int i : {3, 4}) CHECK(report.results[i].kind == Kind::Static);
    CHECK(report.text.find("no path") == std::string::npos);
    CHECK(report.json.find("no path") == std::string::npos);
    CHECK(report.text.find("marked unreachable during negotiation") != std::string::npos);
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(report.json).parse(root, error));
    REQUIRE(root.arr_val.size() == 5);
    CHECK(root.arr_val[3].obj_val.at("pad").str_val == a.pad);
    CHECK(root.arr_val[4].obj_val.at("pad").str_val == b.pad);
    CHECK(root.arr_val[4].obj_val.at("frontier_cells").int_val == 8);
}

TEST_CASE("Empty searches, blocked terminals and extreme values", "[metal_explain]") {
    auto g = board(3, 3);
    const auto nil = parity(g, {}, 0);
    CHECK(nil.json == "[]");
    auto s = query(11, 0, 3, 3);
    auto t = s, u = s;
    t.sources.clear();
    u.targets.clear();
    g.cells[0] = {INT32_MAX, UINT32_MAX, INT32_MAX};
    auto r = parity(g, {t, u, s}, 1);
    CHECK(r.results[0].kind == Kind::NoTerminal);
    CHECK(r.results[1].kind == Kind::NoTerminal);
    CHECK(r.results[2].kind == Kind::OtherNets);
    CHECK(r.results[2].blocker == Witness{INT32_MAX, UINT32_MAX, 0, INT32_MAX, -5000, 9000, 0});
    CHECK(r.results[2].bottleneck == r.results[2].blocker);
    g.cells[0] = {};
    g.cells[4] = {fixed, 9, INT32_MIN};
    s.targets = {4};
    auto both = s;
    both.targets.push_back(0);
    r = parity(g, {s, both}, 1);
    CHECK(r.results[0].kind == Kind::Static);
    CHECK(r.results[0].frontier_cells == 1);  // touched from four directions
    CHECK(r.results[1].kind == Kind::Reachable);
    CHECK(r.results[1].frontier_cells == 0);
}

TEST_CASE("Controller-scale frozen grid gives identical reports on five dispatches", "[metal_explain]") {
    auto g = board(36, 24, 3);
    for (int z = 0; z < 3; ++z)
        for (int y = 0; y < 24; ++y)
            g.cells[(z * 24 + y) * 36 + 16] = {5, 113, int32_t(y - 12)};
    std::vector<Search> jobs;
    for (int i = 1098; i >= 0; --i) {
        const int w = 8 + i % 17, h = 7 + i % 9, layers = 2 + i % 2;
        auto s = query(i, i, w, h, layers);
        s.x = i % (37 - w);
        s.y = i % (25 - h);
        s.layer = (i / 3) % (4 - layers);
        jobs.push_back(s);
    }
    const auto r = parity(g, jobs, 12, 5);
    int blocked = 0;
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        const auto& s = jobs[jobs.size() - 1 - i];
        const bool wall = s.x <= 16 && s.x + s.size.columns > 16 && s.net_id != 5;
        REQUIRE(r.results[i].net_order_index == i);
        REQUIRE(r.results[i].kind == (wall ? Kind::OtherNets : Kind::Reachable));
        blocked += wall;
    }
    CHECK(blocked > 500);
    CHECK(blocked < 1099);
}

TEST_CASE("Interleaved owners, static obstacles and pad sets agree on irregular windows", "[metal_explain]") {
    auto g = board(25, 23, 4);
    uint32_t seed = 211;
    auto draw = [&] {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8;
    };
    for (auto& cell : g.cells) {
        const int owner = int(draw() % 10) - 5;
        cell = {std::max(owner, empty), draw() % 8, int(draw() % 501) - 250};
    }
    std::vector<Search> jobs;
    for (int i = 0; i < 256; ++i) {
        const int w = 9 + draw() % 8, h = 9 + draw() % 8;
        auto s = query(i / 2, i % 5, w, h, 3);
        s.x = draw() % (26 - w);
        s.y = draw() % (24 - h);
        s.layer = i % 2;
        s.sources.push_back(draw() % (w * h * 3));
        s.targets.push_back(draw() % (w * h * 3));
        jobs.push_back(s);
    }
    const auto r = parity(g, jobs, 1);
    for (auto kind : {Kind::Reachable, Kind::Static, Kind::OtherNets})
        CHECK(std::any_of(r.results.begin(), r.results.end(), [=](const auto& e) { return e.kind == kind; }));
}

TEST_CASE("Mixed fallback replays entire rejected buckets in the pool", "[metal_explain]") {
    auto g = board(65, 65);
    g.cells[1] = {fixed, 2, 100};
    const std::vector<Search> jobs{query(2, 1, 65, 65), query(7, 2, 8, 8), query(0, 3, 65, 65)};
    const auto seq = explain(g, jobs);
    REQUIRE(seq.window_buckets == 2);
    for (auto options : {Options{Backend::Metal, 4}, Options{Backend::Metal, 4, 10000, 2048}}) {
        auto mixed = explain(g, jobs, options);
        identical(mixed, seq);
        CHECK(mixed.gpu_searches == (live ? 1 : 0));
        CHECK(mixed.cpu_fallback_searches == (live ? 2 : 3));
    }
    auto all = explain(g, jobs, {Backend::Metal, 16, 10000, 0});
    identical(all, seq);
    CHECK(all.gpu_searches == 0);
    CHECK(all.cpu_fallback_searches == 3);
    // Threadgroup storage must still be enforced when the caller raises its cap.
    auto big = board(160, 160);
    const std::vector<Search> huge{query(0, 4, 160, 160)};
    auto oversized = explain(big, huge, {Backend::Metal, 4, 30000});
    identical(oversized, explain(big, huge));
    CHECK(oversized.cpu_fallback_searches == 1);
}

TEST_CASE("Frozen grid validation precedes any CPU or GPU work", "[metal_explain]") {
    auto g = board(3, 3);
    auto s = query(4, 2, 3, 3);
    auto run = [&] { return explain(g, {s}, {Backend::Metal, 4}); };
    s.sources = {9};
    CHECK_THROWS_AS(run(), std::invalid_argument);
    s.sources = {0};
    s.x = 1;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    s.x = 0;
    s.size.layers = 0;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    s.size = {INT32_MAX, INT32_MAX, 10};
    CHECK_THROWS_AS(run(), std::invalid_argument);
    s.size = g.size;
    g.x_nm = INT64_MAX;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    g.x_nm = 0;
    g.cells[1].net_id = -3;
    CHECK_THROWS_AS(run(), std::invalid_argument);
    g.cells.pop_back();
    CHECK_THROWS_AS(run(), std::invalid_argument);
}
}  // namespace
