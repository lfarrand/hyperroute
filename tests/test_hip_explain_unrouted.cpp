// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/hip_explain_unrouted.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace kr::hip_explain;

Grid grid(int width, int height, int layers = 1) {
    return {{width, height, layers}, -1000001, 5000123, 250007,
            std::vector<Cell>(width * height * layers), {}};
}

void same(const Report& serial, const Report& other) {
    REQUIRE(other.window_buckets == serial.window_buckets);
    REQUIRE(other.explanations == serial.explanations);
    REQUIRE(other.json == serial.json);
    REQUIRE(other.text == serial.text);
}

void dispatch(const Report& report, std::size_t count, std::size_t oversized = 0) {
#ifdef KR_ENABLE_HIP_EXPLAIN_UNROUTED
    REQUIRE(report.gpu_searches == count - oversized);
    REQUIRE(report.cpu_fallback_searches == oversized);
#else
    (void)oversized;
    REQUIRE(report.gpu_searches == 0);
    REQUIRE(report.cpu_fallback_searches == count);
#endif
}

Report compare(const Grid& g, const std::vector<Search>& jobs, std::size_t oversized = 0) {
    const auto serial = explain(g, jobs, {Backend::Sequential});
    REQUIRE(serial.explanations.size() == jobs.size());
    REQUIRE(serial.gpu_searches == 0);
    REQUIRE(serial.cpu_fallback_searches == 0);
    for (auto threads : {4u, 16u}) {
        const auto pooled = explain(g, jobs, {Backend::Pool, threads});
        same(serial, pooled);
        REQUIRE(pooled.cpu_fallback_searches == 0);
    }
    const auto device = explain(g, jobs);
    dispatch(device, jobs.size(), oversized);
    same(serial, device);
    return serial;
}

TEST_CASE("HIP explanation isolates shared copper and pad marks by owner", "[hip_explain]") {
    auto g = grid(7, 1);
    g.net_names = {"Z", "A", "M"};
    g.cells[3] = {Object::Copper, 2, 41};
    const std::vector<Search> jobs = {
        {20, "A-1", {g.size, 0, 0, 0, 6, 0, 1}},
        {10, "Z-2", {g.size, 0, 0, 0, 0, 6, 0}},
        {10, "Z-1", {g.size, 0, 0, 0, 1, 5, 0}},
        {30, "M-1", {g.size, 0, 0, 0, 0, 6, 2}},
    };
    for (Object object : {Object::Copper, Object::Pad}) {
        g.cells[3].object = object;
        const auto r = compare(g, jobs);
        REQUIRE(r.window_buckets == 1);
        CHECK(r.explanations[0].pad == "Z-2");
        CHECK(r.explanations[1].pad == "Z-1");
        CHECK(r.explanations[2].pad == "A-1");
        const std::vector<Blocker> expected{{2, 41, 3, object, 1}};
        for (int i = 0; i < 3; ++i) {
            const auto& e = r.explanations[i];
            CHECK(e.status == (object == Object::Copper ? Status::BlockedByOtherNets : Status::Static));
            CHECK(e.blockers == expected);
            CHECK(e.x_nm == -249980);
            CHECK(e.y_nm == 5000123);
            CHECK(e.layer == 0);
        }
        CHECK(r.explanations[3].status == Status::Reachable);
        CHECK(r.explanations[3].blockers.empty());
        CHECK(r.text.find("; blockers: M (1)") != std::string::npos);
    }
}

TEST_CASE("HIP explanation breaks ties by net then object then board index", "[hip_explain]") {
    auto g = grid(7, 6, 2);
    // A four-cell wall in a shifted window, visited from the bottom up.
    g.cells[52] = {Object::Copper, 8, 2};
    g.cells[59] = {Object::Copper, 4, 7};
    g.cells[66] = {Object::Copper, 4, 7};
    g.cells[73] = {Object::Copper, 4, 9};
    const auto r = compare(g, {{42, "U-1", {{5, 4, 1}, 1, 1, 1, 15, 19, 0}}});
    const auto& e = r.explanations.front();
    const std::vector<Blocker> expected{{4, 7, 59, Object::Copper, 2}, {4, 9, 73, Object::Copper, 1},
                                        {8, 2, 52, Object::Copper, 1}};
    CHECK(e.blockers == expected);
    CHECK(e.x_nm == -249980);
    CHECK(e.y_nm == 5500137);
    CHECK(e.layer == 1);
}

TEST_CASE("HIP explanation uses all three dimensions and restores pad order across buckets", "[hip_explain]") {
    auto g = grid(6, 4, 2);
    for (int y = 0; y < 4; ++y) g.cells[6 * y + 2] = {Object::Keepout, -1, 80};
    g.cells[1] = {Object::Copper, 3, 12};
    const std::vector<Search> jobs = {
        {9, "via detour", {{6, 4, 2}, 0, 0, 0, 0, 5, 0}},
        {3, "static", {{6, 4, 1}, 0, 0, 0, 0, 5, 0}},
        {3, "offset", {{6, 4, 1}, 0, 0, 1, 0, 5, 0}},
        {4, "vertical", {{1, 4, 1}, 2, 0, 0, 0, 3, 0}},
        {2, "horizontal", {{4, 1, 1}, 0, 0, 0, 0, 3, 0}},
        {7, "target", {{2, 1, 1}, 0, 0, 0, 0, 1, 0}},
        {1, "source", {{2, 1, 1}, 0, 0, 0, 1, 0, 0}},
    };
    const auto r = compare(g, jobs);
    CHECK(r.window_buckets == 5);
    const auto& rows = r.explanations;
    CHECK(rows[0].status == Status::BlockedByOtherNets);
    CHECK(rows[1].status == Status::Static);
    REQUIRE(rows[2].blockers.size() == 1);
    CHECK(rows[2].blockers[0].cells == 4);
    CHECK(rows[2].blockers[0].object == Object::Keepout);
    CHECK(rows[3].pad == "offset");
    CHECK(rows[3].status == Status::Reachable);
    CHECK(rows[4].status == Status::Static);
    CHECK(rows[5].status == Status::BlockedByOtherNets);
    CHECK(rows[6].status == Status::Reachable);
}

TEST_CASE("HIP explanation preserves CLI escaping and exact integer diagnostics", "[hip_explain]") {
    auto g = grid(1, 1);
    g.net_names = {"A\"B"};
    const auto r = compare(g, {{5, "J\\1\t", {g.size}}});
    CHECK(r.json == R"([{"net": "A\"B", "net_order_index": 5, "pad": "J\\1\u0009", "kind": "reachable", "stage": "frozen window", )"
                    R"("x_mm": -1.000, "y_mm": 5.000, "x_nm": -1000001, "y_nm": 5000123, "layer": 0, "blockers": []}])");
    CHECK(r.text == "unrouted connections, explained:\n"
                    "  A\"B J\\1\t at (-1.000, 5.000) mm: reachable; lost: frozen window\n");
    const auto empty = compare(g, {});
    CHECK(empty.window_buckets == 0);
    CHECK(empty.json == "[]");
    CHECK(empty.text == "unrouted connections, explained:\n");
}

TEST_CASE("HIP explanation routes oversized buckets through the CPU pool", "[hip_explain]") {
    auto g = grid(65537, 1);
    g.cells[65535] = {Object::Hole, -1, 500};
    const std::vector<Search> jobs = {
        {1, "huge", {g.size, 0, 0, 0, 0, 65536, 0}},
        {0, "small", {{2, 1, 1}, 65535, 0, 0, 1, 0, 1}},
        {2, "reverse", {g.size, 0, 0, 0, 65536, 0, 2}},
    };
    const auto r = compare(g, jobs, 2);
    REQUIRE(r.window_buckets == 2);
    for (const auto& e : r.explanations) {
        REQUIRE(e.status == Status::Static);
        REQUIRE(e.blockers.size() == 1);
        REQUIRE(e.blockers.front().cell_idx == 65535);
    }
    const auto at_cap = explain(g, jobs, {Backend::Hip, 4, 2});
    dispatch(at_cap, jobs.size(), 2);
    same(r, at_cap);
    const auto all_cpu = explain(g, jobs, {Backend::Hip, 0, 1});
    dispatch(all_cpu, jobs.size(), jobs.size());
    same(r, all_cpu);
}

TEST_CASE("HIP explanation matches independent FIFO on irregular multi-layer obstacles", "[hip_explain]") {
    auto g = grid(19, 13, 4);
    std::uint32_t seed = 211;
    auto next = [&] { return seed = 1664525u * seed + 1013904223u; };
    for (int i = 0; i < static_cast<int>(g.cells.size()); ++i) {
        if (next() % 5 < 2) g.cells[i] = {static_cast<Object>(1 + next() % 7), int(next() % 5), i};
    }
    std::vector<Search> jobs;
    for (unsigned i = 0; i < 256; ++i) {
        Window w{{9, 7, 3}, int(next() % 11), int(next() % 7), int(next() % 2),
                 int(next() % 189), int(next() % 189), int(next() % 5)};
        jobs.push_back({i, std::to_string(i), w});
    }
    compare(g, jobs);
}

TEST_CASE("HIP explanation repeats 1099 frozen multi-layer searches byte for byte", "[hip_explain][controller]") {
    auto g = grid(35, 17, 3);
    for (int i = 17; i < static_cast<int>(g.cells.size()); i += 35)
        g.cells[i] = {Object::Copper, 10, i % 7};
    std::vector<Search> jobs;
    for (int i = 1098; i >= 0; --i) {
        const int from = (i % 51) * 35;
        const int to = ((i + 7) % 51) * 35 + (i % 3 == 0 ? 15 : 34);
        jobs.push_back({static_cast<std::size_t>(i), "J-" + std::to_string(i),
                        {g.size, 0, 0, 0, from, to, i % 11}});
    }
    const auto r = compare(g, jobs);
    REQUIRE(r.window_buckets == 1);
    for (std::size_t i = 0; i < jobs.size(); ++i) {
        REQUIRE(r.explanations[i].net_order_index == i);
        const bool open = i % 11 == 10 || i % 3 == 0;
        REQUIRE(r.explanations[i].status == (open ? Status::Reachable : Status::BlockedByOtherNets));
    }
    const auto digest = kr::input_sha256(r.json + "\n" + r.text);
    REQUIRE(digest == "7dacb45fff6aad28c1d9835ebe66b0fe4294a8ba51c302c70a1905b10539605c");
    for (int run = 0; run < 5; ++run) {
        const auto device = explain(g, jobs);
        dispatch(device, 1099);
        same(r, device);
        CHECK(kr::input_sha256(device.json + "\n" + device.text) == digest);
    }
}

TEST_CASE("HIP explanation rejects malformed inputs before dispatch", "[hip_explain]") {
    const auto valid = grid(2, 2);
    auto expect_bad = [](const Grid& g, Window w) {
        REQUIRE_THROWS_AS(explain(g, {{0, "J", w}}), std::invalid_argument);
    };
    const int max = std::numeric_limits<int>::max();
    for (Window w : std::vector<Window>{{{0, 1, 1}}, {{max, max, max}}, {{3, 2, 1}},
                                        {valid.size, -1}, {valid.size, 0, 0, 1},
                                        {valid.size, 0, 0, 0, -1}, {valid.size, 0, 0, 0, 0, 4}})
        expect_bad(valid, w);
    for (Cell c : {Cell{Object::Copper, -1, 1}, Cell{Object::Pad, 1, -1}, Cell{static_cast<Object>(40), 0, 0}}) {
        auto bad = valid;
        bad.cells[0] = c;
        expect_bad(bad, {valid.size});
    }
    auto g = valid;
    g.pitch_nm = std::numeric_limits<std::int64_t>::max();
    expect_bad(g, {g.size});
    g.pitch_nm = 0;
    expect_bad(g, {g.size});
    g.pitch_nm = 1;
    g.cells.pop_back();
    expect_bad(g, {g.size});
}

#ifdef KR_ENABLE_HIP_EXPLAIN_UNROUTED
// Run explicitly with HIP_VISIBLE_DEVICES=-1 to exercise runtime failure
// independently of the compile-time fallback and configured size cap.
TEST_CASE("HIP explanation falls back when no device is visible", "[.hip_unavailable]") {
    auto g = grid(4, 1);
    g.cells[1] = {Object::Copper, 5, 1};
    const std::vector<Search> jobs{{1, "J", {g.size, 0, 0, 0, 0, 3, 0}},
                                   {0, "K", {{2, 1, 1}, 2, 0, 0, 0, 1, 0}}};
    const auto r = explain(g, jobs);
    CHECK(r.gpu_searches == 0);
    CHECK(r.cpu_fallback_searches == jobs.size());
    same(explain(g, jobs, {Backend::Sequential}), r);
}
#endif

}  // namespace
