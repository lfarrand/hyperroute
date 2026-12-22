// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The pure parts of the reverse-conflict re-search (src/reverse_bar.hpp): barring, the mark
// generations and the bounded round loop. The end-to-end case is in test_router.cpp.
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <set>
#include <vector>

#include "reverse_bar.hpp"

using kr::detail::bar_near_hits;
using kr::detail::ForbidRun;
using kr::detail::kForbidRounds;
using kr::detail::may_mark_unreachable;
using kr::detail::next_generation;
using kr::detail::ReverseHit;
using kr::detail::run_forbid_rounds;

namespace {
constexpr int kNx = 20, kNy = 10, kLayers = 2;
int node(int l, int x, int y) { return l * kNx * kNy + y * kNx + x; }

struct Path {
    std::vector<int> nodes;
};

// A straight path on layer 0 along y = 5, x = 2 .. 12.
std::vector<Path> straight() {
    Path p;
    for (int x = 2; x <= 12; ++x) p.nodes.push_back(node(0, x, 5));
    return {p};
}

std::vector<uint32_t> fresh_marks(uint32_t& gen) {
    std::vector<uint32_t> marks;
    next_generation(marks, gen, static_cast<std::size_t>(kLayers) * kNx * kNy);
    return marks;
}
}  // namespace

TEST_CASE("reverse bar: nothing to bar without hits", "[reverse_bar]") {
    uint32_t gen = 0;
    auto marks = fresh_marks(gen);
    CHECK(bar_near_hits(kNx, kNy, straight(), {}, {}, marks, gen) == 0);
    for (auto m : marks) CHECK(m == 0);
}

TEST_CASE("reverse bar: cells within reach of a hit on the same layer are barred", "[reverse_bar]") {
    uint32_t gen = 0;
    auto marks = fresh_marks(gen);
    // A hit two rows above x = 7 with reach 2: x = 5 .. 9 on the path are within Chebyshev 2.
    const std::vector<ReverseHit> hits{{node(0, 7, 3), 2, false}};
    CHECK(bar_near_hits(kNx, kNy, straight(), {}, hits, marks, gen) == 5);
    for (int x = 2; x <= 12; ++x) {
        INFO("x = " << x);
        CHECK((marks[static_cast<std::size_t>(node(0, x, 5))] == gen) == (x >= 5 && x <= 9));
    }
    SECTION("a second call in the same generation bars nothing new") {
        CHECK(bar_near_hits(kNx, kNy, straight(), {}, hits, marks, gen) == 0);
    }
    SECTION("reach one short of the distance bars nothing") {
        uint32_t g2 = 0;
        auto m2 = fresh_marks(g2);
        CHECK(bar_near_hits(kNx, kNy, straight(), {}, {{node(0, 7, 3), 1, false}}, m2, g2) == 0);
    }
}

TEST_CASE("reverse bar: the net's own terminals stay open", "[reverse_bar]") {
    uint32_t gen = 0;
    auto marks = fresh_marks(gen);
    // The hit covers the whole path; the two end cells are the net's pad terminals.
    const std::vector<ReverseHit> hits{{node(0, 7, 5), 10, false}};
    const std::set<int> terms{node(0, 2, 5), node(0, 12, 5)};
    CHECK(bar_near_hits(kNx, kNy, straight(), terms, hits, marks, gen) == 9);
    CHECK(marks[static_cast<std::size_t>(node(0, 2, 5))] != gen);
    CHECK(marks[static_cast<std::size_t>(node(0, 12, 5))] != gen);
    CHECK(marks[static_cast<std::size_t>(node(0, 3, 5))] == gen);
}

TEST_CASE("reverse bar: another layer counts only through a via", "[reverse_bar]") {
    const std::vector<ReverseHit> on_l1{{node(1, 7, 5), 1, false}};
    SECTION("a track hit on another layer bars nothing on a track-only path") {
        uint32_t gen = 0;
        auto marks = fresh_marks(gen);
        CHECK(bar_near_hits(kNx, kNy, straight(), {}, on_l1, marks, gen) == 0);
    }
    SECTION("the hit is a via of the other net: its copper is on every layer") {
        uint32_t gen = 0;
        auto marks = fresh_marks(gen);
        const std::vector<ReverseHit> via_hit{{node(1, 7, 5), 1, true}};
        CHECK(bar_near_hits(kNx, kNy, straight(), {}, via_hit, marks, gen) == 3);  // x = 6, 7, 8
    }
    SECTION("the path's own via vertices reach the other layer") {
        uint32_t gen = 0;
        auto marks = fresh_marks(gen);
        // Layer 0 from x = 2 to 7, a via at x = 7, then layer 1 to x = 12.
        Path p;
        for (int x = 2; x <= 7; ++x) p.nodes.push_back(node(0, x, 5));
        for (int x = 7; x <= 12; ++x) p.nodes.push_back(node(1, x, 5));
        const std::vector<ReverseHit> on_l0{{node(0, 9, 5), 2, false}};
        // On layer 0 nothing of the path is within 2 of x = 9 except x = 7 (the via, and on
        // layer 0 anyway); the layer-1 via vertex (1,7,5) counts through the via, and the
        // layer-1 track cells (x = 8 .. 11) do not.
        CHECK(bar_near_hits(kNx, kNy, std::vector<Path>{p}, {}, on_l0, marks, gen) == 2);
        CHECK(marks[static_cast<std::size_t>(node(0, 7, 5))] == gen);
        CHECK(marks[static_cast<std::size_t>(node(1, 7, 5))] == gen);
        CHECK(marks[static_cast<std::size_t>(node(1, 9, 5))] != gen);
    }
}

TEST_CASE("reverse bar: generations", "[reverse_bar]") {
    std::vector<uint32_t> marks;
    uint32_t gen = 0;
    SECTION("allocated on first use, then reused") {
        next_generation(marks, gen, 8);
        CHECK(marks.size() == 8);
        CHECK(gen == 1);
        marks[3] = gen;
        next_generation(marks, gen, 8);
        CHECK(gen == 2);
        CHECK(marks[3] == 1);  // stale, not equal to the new generation
    }
    SECTION("wrapping to zero clears every mark and restarts at 1") {
        next_generation(marks, gen, 8);
        gen = std::numeric_limits<uint32_t>::max();
        marks[2] = 1;      // would read as barred in generation 1 if left
        marks[5] = gen;    // barred in the last generation before the wrap
        next_generation(marks, gen, 8);
        CHECK(gen == 1);
        for (auto m : marks) CHECK(m == 0);
    }
}

TEST_CASE("reverse bar: the round loop", "[reverse_bar]") {
    int searches = 0, bars = 0, resets = 0;
    auto count_search = [&](bool gained) {
        return [&, gained] {
            ++searches;
            return gained;
        };
    };
    SECTION("a search that gains nothing is not checked") {
        const ForbidRun r = run_forbid_rounds(kForbidRounds, count_search(false), [&] { return ++bars, 1; }, [&] { ++resets; });
        CHECK(r.searches == 1);
        CHECK(r.barred_rounds == 0);
        CHECK_FALSE(r.exhausted);
        CHECK(bars == 0);
        CHECK(resets == 0);
    }
    SECTION("nothing barred: the first path stands") {
        const ForbidRun r = run_forbid_rounds(kForbidRounds, count_search(true), [&] { return ++bars, 0; }, [&] { ++resets; });
        CHECK(r.searches == 1);
        CHECK(bars == 1);
        CHECK(resets == 0);
        CHECK_FALSE(r.exhausted);
    }
    SECTION("barred twice, then clean") {
        const ForbidRun r =
            run_forbid_rounds(kForbidRounds, count_search(true), [&] { return ++bars <= 2 ? 3 : 0; }, [&] { ++resets; });
        CHECK(r.searches == 3);
        CHECK(r.barred_rounds == 2);
        CHECK(resets == 2);
        CHECK_FALSE(r.exhausted);
    }
    SECTION("six rounds exhausted: the last path is left for the caller to reject") {
        const ForbidRun r = run_forbid_rounds(kForbidRounds, count_search(true), [&] { return ++bars, 1; }, [&] { ++resets; });
        CHECK(r.searches == kForbidRounds + 1);
        CHECK(r.barred_rounds == kForbidRounds);
        CHECK(resets == kForbidRounds);  // the last result is not reset: the caller judges it
        CHECK(r.exhausted);
    }
    SECTION("a re-search that gains nothing ends the series without exhausting it") {
        int n = 0;
        const ForbidRun r = run_forbid_rounds(
            kForbidRounds, [&] { return ++n == 1; }, [&] { return ++bars, 1; }, [&] { ++resets; });
        CHECK(r.searches == 2);
        CHECK(r.barred_rounds == 1);
        CHECK_FALSE(r.exhausted);
    }
}

TEST_CASE("reverse bar: a pad cut off by a temporary bar is not cached as boxed in", "[reverse_bar]") {
    // Review finding on #12: a barred re-search of a multi-pad net could fail to reach one pad
    // only because of the bar, mark it unreachable, and keep that flag once the rest of the
    // result was accepted; later passes skipped the pad and the report said "boxed in".
    CHECK_FALSE(may_mark_unreachable(true, false, false));  // no-sharing searches never mark
    CHECK_FALSE(may_mark_unreachable(true, true, true));
    CHECK(may_mark_unreachable(false, false, false));       // sharing search, no barring
    CHECK(may_mark_unreachable(false, true, false));        // barring on, nothing barred yet
    CHECK_FALSE(may_mark_unreachable(false, true, true));   // cells barred in this series
    CHECK(may_mark_unreachable(false, false, true));        // a stale flag after the series ended
}
