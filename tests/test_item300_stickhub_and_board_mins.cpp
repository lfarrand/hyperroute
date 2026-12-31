// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/item300_stickhub_placer_fix.hpp"

#include <catch2/catch_test_macros.hpp>
#include <limits>

using namespace kr;

TEST_CASE("A failed push consumes one trial even if no blocker moves", "[item300]") {
    for (int limit : {-1, 0, 1, 16, 32}) {
        PlacerRelocationBudget trials(limit);
        int attempts = 0;
        for (int blocker = 0; blocker < 85 && !trials.exhausted(); ++blocker) {
            for (int push = 0; push < 4 && trials.take(); ++push) ++attempts;
        }
        CHECK(attempts == std::max(0, limit));
        CHECK(trials.exhausted());
        CHECK_FALSE(trials.take());
        CHECK_FALSE(trials.take());
    }
    PlacerRelocationBudget large(std::numeric_limits<int>::max());
    CHECK(large.take());
    CHECK_FALSE(large.exhausted());
}

TEST_CASE("Only far edges can skip the courtyard distance test", "[item300]") {
    const Box box{100, -500, 300, -100};
    CHECK_FALSE(placer_edge_may_touch(box, {49, -200}, {-1, -100}, 50));
    CHECK_FALSE(placer_edge_may_touch(box, {352, -200}, {351, -100}, 50));
    CHECK_FALSE(placer_edge_may_touch(box, {200, -551}, {300, -552}, 50));
    CHECK_FALSE(placer_edge_may_touch(box, {150, -49}, {250, -47}, 50));
    CHECK(placer_edge_may_touch(box, {50, -200}, {50, -100}, 50));
    CHECK(placer_edge_may_touch(box, {100 - kZeroGap / 2, -200}, {0, -100}, 0));
    CHECK(placer_edge_may_touch(box, {-10, -800}, {510, 800}, 0));
    CHECK(placer_edge_may_touch(box, {110, -380}, {110, -380}, -1));
}

TEST_CASE("No segment within the required margin is pruned in either direction", "[item300]") {
    const Box box{-3, -2, 3, 2};
    for (int x = -8; x <= 8; ++x) {
        for (int y = -8; y <= 8; ++y) {
            const Vec2 a{double(x), double(y)};
            const Vec2 b{double(y - 1), double(2 - x)};
            for (double margin : {0.0, 0.1, 1.0, 3.0}) {
                if (placer_edge_may_touch(box, a, b, margin)) continue;
                REQUIRE_FALSE(placer_edge_may_touch(box, b, a, margin));
                for (int i = 0; i <= 32; ++i) {
                    const Vec2 p = a + (b - a) * (i / 32.0);
                    const Vec2 closest{std::clamp(p.x, box.x0, box.x1), std::clamp(p.y, box.y0, box.y1)};
                    REQUIRE(norm(p - closest) > margin);
                }
            }
        }
    }
}

TEST_CASE("Boundary pruning agrees with the full polyline including closing edge and holes", "[item300]") {
    const std::vector<Vec2> ring{{0, 0}, {7, 0}, {7, 4}, {4, 2}, {4, 2}, {0, 4}};
    CHECK_FALSE(placer_boundary_nearer({}, {}, 1));
    for (int x = -5; x <= 12; ++x) {
        for (int y = -5; y <= 9; ++y) {
            const Vec2 point{double(x), double(y)};
            const double d = dist_point_polyline_closed(point, ring);
            for (double limit : {0.0, 0.5, d - kZeroGap, d, d + kZeroGap}) {
                REQUIRE(placer_boundary_nearer(point, ring, limit) == (d < limit));
            }
        }
    }
}

TEST_CASE("Only explicit permission and same-side fixed overlap select packing", "[item300]") {
    const Box a{0, 0, 10, 10}, b{5, 5, 15, 15}, c{10, 5, 15, 15};
    CHECK_FALSE(placer_use_two_sided_pack(false, {a, b}, {}));
    CHECK_FALSE(placer_use_two_sided_pack(true, {a}, {b}));
    CHECK_FALSE(placer_use_two_sided_pack(true, {a, c}, {a, {0, 10, 10, 15}}));
    CHECK(placer_use_two_sided_pack(true, {a, b}, {}));
    CHECK(placer_use_two_sided_pack(true, {}, {a, b}));
}
