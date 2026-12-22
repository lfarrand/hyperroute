// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 28: the per-pass conflict record and the convergence experiments (--converge).
#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "convergence.hpp"
#include "route_checks.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "converge", "converge.dsn");
    return os.str();
}

// Random boards at three densities (seed % 3): ones that converge after a tail of a few nets,
// ones that take longer, and ones so crowded that negotiation stalls.
Board crowded_board(int seed) {
    std::mt19937 rng(static_cast<unsigned>(seed + 2800));
    const int level = seed % 3;
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 1 + (seed / 3) % 2;
    const int nnets = (level == 0 ? 9 : level == 1 ? 12 : 14) + static_cast<int>(rng() % (level == 2 ? 6 : 4));
    int k = 0;
    for (int n = 0; n < nnets; ++n) {
        const int np = 2 + static_cast<int>(rng() % (level == 2 ? 4 : 2));
        krtest::NetDef nd{"N" + std::to_string(n), {}};
        for (int p = 0; p < np; ++p) {
            const std::string ref = "P" + std::to_string(k++);
            const double x = 1500 + static_cast<double>(rng() % 34) * 500, y = 1500 + static_cast<double>(rng() % 22) * 500;
            s.comps.push_back({"SMD1", ref, x, y});
            nd.pins.push_back(ref + "-1");
        }
        s.nets.push_back(nd);
    }
    return read_dsn(make_dsn(s));
}

// What every router test owes (AGENTS.md): no clearance violation by the verifier, no net
// dropped by it, and the copper of every net reported complete really joins its pads.
void check_sound(const Board& b, const RouteResult& r) {
    CHECK(verify_routes(b, r, opts()).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].complete() && r.nets[n].connections > 0) CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
}

int passes(const RouteResult& r) {
    int n = 0;
    for (const auto& p : r.phases) n += p.name.rfind("negotiate ", 0) == 0 ? 1 : 0;
    return n;
}

bool has_note(const RouteResult& r, const std::string& part) {
    for (const auto& n : r.notes)
        if (n.find(part) != std::string::npos) return true;
    return false;
}

struct Candidate {
    const char* name;
    std::function<void(ConvergenceOptions&)> set;
};

const std::vector<Candidate>& candidates() {
    static const std::vector<Candidate> all = {
        {"order", [](ConvergenceOptions& c) { c.conflict_order = true; }},
        {"handoff=3", [](ConvergenceOptions& c) { c.endgame_handoff = 3; }},
        {"tail-partial=4", [](ConvergenceOptions& c) { c.tail_partial = 4; }},
        {"big-partial=3", [](ConvergenceOptions& c) { c.big_partial = 3; }},
        {"two-phase", [](ConvergenceOptions& c) { c.two_phase = true; }},
        {"spread", [](ConvergenceOptions& c) { c.history_spread = true; }},
        {"decay", [](ConvergenceOptions& c) { c.history_decay = true; }},
        {"soft-margin", [](ConvergenceOptions& c) { c.soft_margin = true; }},
    };
    return all;
}

// Seeds of boards that converge after a tail (3, 9, 10) and of boards that stall (5, 7).
const std::vector<int> kSeeds = {3, 9, 10, 5, 7};

}  // namespace

TEST_CASE("convergence: every experiment is off by default", "[router][convergence]") {
    const RouterOptions o;
    CHECK_FALSE(o.convergence.any());
    CHECK_FALSE(o.convergence.conflict_order);
    CHECK(o.convergence.endgame_handoff == 0);
    CHECK(o.convergence.tail_partial == 0);
    CHECK(o.convergence.big_partial == 0);
    CHECK_FALSE(o.convergence.two_phase);
    CHECK_FALSE(o.convergence.history_spread);
    CHECK_FALSE(o.convergence.history_decay);
    CHECK_FALSE(o.convergence.soft_margin);
    for (const auto& c : candidates()) {
        ConvergenceOptions cv;
        c.set(cv);
        INFO(c.name);
        CHECK(cv.any());
    }
}

TEST_CASE("convergence: each experiment gives sound routes, the same for any thread count, and changes something",
          "[router][convergence]") {
    std::vector<Board> boards;
    std::vector<std::string> plain;
    for (int seed : kSeeds) {
        boards.push_back(crowded_board(seed));
        RouterOptions d = opts();
        d.threads = 1;
        plain.push_back(session(boards.back(), route_board(boards.back(), d)));
    }
    for (const auto& c : candidates()) {
        int differs = 0;
        for (std::size_t at = 0; at < kSeeds.size(); ++at) {
            const int seed = kSeeds[at];
            const Board& b = boards[at];
            RouterOptions o = opts();
            c.set(o.convergence);
            o.threads = 1;
            const RouteResult one = route_board(b, o);
            const std::string want = session(b, one);
            INFO(c.name << " seed " << seed);
            check_sound(b, one);
            differs += want != plain[at] ? 1 : 0;
            {
                // More workers than cores, and the nets dealt to them in another order.
                o.threads = 8;
                o.pool_shuffle = 7ull;
                const RouteResult r = route_board(b, o);
                CHECK(session(b, r) == want);
                CHECK(r.expansions == one.expansions);
                CHECK(r.searches == one.searches);
                CHECK(r.connections_routed == one.connections_routed);
                CHECK(r.iterations == one.iterations);
            }
        }
        INFO(c.name);
        CHECK(differs > 0);  // the option does something on these boards
    }
}

TEST_CASE("convergence: handoff stops negotiating at the count and says so", "[router][convergence]") {
    int handed = 0;
    for (int seed : kSeeds) {
        const Board b = crowded_board(seed);
        RouterOptions d = opts();
        d.threads = 1;
        const RouteResult plain = route_board(b, d);
        // The count each pass of the plain run left, and the first pass at or under 3.
        std::vector<int> left;
        for (const auto& p : plain.phases)
            if (p.name.rfind("negotiate ", 0) == 0) left.push_back(p.conflict_nets);
        int first = -1;
        for (std::size_t i = 0; i < left.size() && first < 0; ++i)
            if (left[i] > 0 && left[i] <= 3) first = static_cast<int>(i);
        RouterOptions o = d;
        o.convergence.endgame_handoff = 3;
        const RouteResult r = route_board(b, o);
        INFO("seed " << seed);
        check_sound(b, r);
        if (first < 0) {
            // Never between 1 and 3 nets in conflict: the option has nothing to do.
            CHECK(session(b, r) == session(b, plain));
            CHECK_FALSE(has_note(r, "to the endgame"));
            continue;
        }
        ++handed;
        // The same passes up to the handoff, then none.
        CHECK(passes(r) == first + 1);
        CHECK(r.iterations == first + 1);
        CHECK(has_note(r, "negotiation handed " + std::to_string(left[static_cast<std::size_t>(first)]) +
                              " nets in conflict to the endgame after " + std::to_string(first + 1) + " passes"));
        int at = 0;
        for (const auto& p : r.phases)
            if (p.name.rfind("negotiate ", 0) == 0) {
                CHECK(p.conflict_nets == left[static_cast<std::size_t>(at)]);
                CHECK(p.expansions == plain.phases[static_cast<std::size_t>(&p - r.phases.data())].expansions);
                ++at;
            }
    }
    CHECK(handed > 0);
    // A count above anything the first pass can leave hands over at once.
    const Board b = crowded_board(4);
    RouterOptions d = opts();
    d.threads = 1;
    RouterOptions o = d;
    o.convergence.endgame_handoff = 1000;  // at once, after the first pass
    const RouteResult r = route_board(b, o);
    check_sound(b, r);
    CHECK(passes(r) == 1);
}

TEST_CASE("convergence: tail-partial and big-partial reroute less in the passes they touch", "[router][convergence]") {
    long long plain_tail = 0, partial_tail = 0, big_all = 0, plain_all = 0;
    for (int seed : kSeeds) {
        const Board b = crowded_board(seed);
        RouterOptions d = opts();
        d.threads = 1;
        d.profile_nets = true;
        const RouteResult plain = route_board(b, d);
        RouterOptions o = d;
        o.convergence.tail_partial = 4;
        const RouteResult r = route_board(b, o);
        check_sound(b, r);
        // Up to and including the first pass of at most 4 nets the two runs meet the same
        // board; in that pass the partial run does no more searches than the whole-net run.
        std::vector<const PhaseProfile*> a, c;
        for (const auto& p : plain.phases)
            if (p.name.rfind("negotiate ", 0) == 0) a.push_back(&p);
        for (const auto& p : r.phases)
            if (p.name.rfind("negotiate ", 0) == 0) c.push_back(&p);
        for (std::size_t i = 0; i < a.size() && i < c.size(); ++i) {
            INFO("seed " << seed << " pass " << i + 1);
            CHECK(a[i]->nets.size() == c[i]->nets.size());
            if (i > 0 && a[i]->nets.size() <= 4) {
                CHECK(c[i]->searches <= a[i]->searches);
                plain_tail += a[i]->searches;
                partial_tail += c[i]->searches;
                break;
            }
            CHECK(a[i]->expansions == c[i]->expansions);
            CHECK(a[i]->conflict_nets == c[i]->conflict_nets);
        }
        RouterOptions g = d;
        g.convergence.big_partial = 3;
        const RouteResult rb = route_board(b, g);
        check_sound(b, rb);
        // The first pass is untouched; the second does no more searches than the plain one.
        REQUIRE(passes(rb) >= 1);
        std::vector<const PhaseProfile*> e;
        for (const auto& p : rb.phases)
            if (p.name.rfind("negotiate ", 0) == 0) e.push_back(&p);
        CHECK(e[0]->expansions == a[0]->expansions);
        if (e.size() > 1 && a.size() > 1) {
            CHECK(e[1]->searches <= a[1]->searches);
            big_all += e[1]->searches;
            plain_all += a[1]->searches;
        }
    }
    CHECK(partial_tail < plain_tail);
    CHECK(big_all < plain_all);
}

TEST_CASE("convergence: the order experiment routes the nets in conflict longest first", "[router][convergence]") {
    int reordered = 0;
    for (int seed : kSeeds) {
        const Board b = crowded_board(seed);
        RouterOptions o = opts();
        o.threads = 1;
        o.profile_nets = true;
        o.convergence.conflict_order = true;
        const RouteResult r = route_board(b, o);
        check_sound(b, r);
        std::vector<int> streak(b.nets.size(), 0);
        const PhaseProfile* prev = nullptr;
        for (const auto& p : r.phases) {
            if (p.name.rfind("negotiate ", 0) != 0) continue;
            if (prev) {
                // This pass routes exactly the nets the last one left in conflict, the longest
                // streak first, and among equal streaks in the record's (the fixed) order.
                REQUIRE(p.nets.size() == prev->conflicts.size());
                std::vector<int> by_order(p.nets.size(), -1);
                for (const auto& t : p.nets) by_order[static_cast<std::size_t>(t.order)] = t.net;
                std::vector<int> place(b.nets.size(), -1);
                for (std::size_t k = 0; k < prev->conflicts.size(); ++k) place[static_cast<std::size_t>(prev->conflicts[k].net)] = static_cast<int>(k);
                bool by_size = true;
                for (std::size_t k = 0; k + 1 < by_order.size(); ++k) {
                    const std::size_t x = static_cast<std::size_t>(by_order[k]), y = static_cast<std::size_t>(by_order[k + 1]);
                    INFO("seed " << seed << " " << p.name << " place " << k);
                    REQUIRE(place[x] >= 0);
                    REQUIRE(place[y] >= 0);
                    CHECK(streak[x] >= streak[y]);
                    if (streak[x] == streak[y]) CHECK(place[x] < place[y]);
                    by_size = by_size && place[x] < place[y];
                }
                reordered += by_size ? 0 : 1;
            }
            std::vector<char> in(b.nets.size(), 0);
            for (const auto& c : p.conflicts) in[static_cast<std::size_t>(c.net)] = 1;
            for (std::size_t n = 0; n < streak.size(); ++n) streak[n] = in[n] ? streak[n] + 1 : 0;
            prev = &p;
        }
    }
    CHECK(reordered > 0);  // some pass really was put in another order than by size
}

TEST_CASE("convergence: the conflict record names the nets a pass left in conflict", "[router][convergence][profile]") {
    int entries = 0;
    for (int seed : {3, 4, 10}) {
        const Board b = crowded_board(seed);
        RouterOptions o = opts();
        o.threads = 1;
        const RouteResult off = route_board(b, o);
        for (const auto& p : off.phases) CHECK(p.conflicts.empty());  // only with profile_nets
        o.profile_nets = true;
        const RouteResult one = route_board(b, o);
        CHECK(session(b, one) == session(b, off));  // the record changes no route
        o.threads = 8;
        const RouteResult many = route_board(b, o);
        REQUIRE(many.phases.size() == one.phases.size());
        for (std::size_t i = 0; i < one.phases.size(); ++i) {
            const PhaseProfile& p = one.phases[i];
            INFO("seed " << seed << " " << p.name);
            if (p.name.rfind("negotiate ", 0) != 0) {
                CHECK(p.conflicts.empty());
                continue;
            }
            REQUIRE(static_cast<int>(p.conflicts.size()) == p.conflict_nets);
            REQUIRE(many.phases[i].conflicts.size() == p.conflicts.size());
            std::set<int> seen;
            for (std::size_t k = 0; k < p.conflicts.size(); ++k) {
                const NetConflict& c = p.conflicts[k];
                const NetConflict& m = many.phases[i].conflicts[k];
                ++entries;
                CHECK(c.net >= 0);
                CHECK(c.net < static_cast<int>(b.nets.size()));
                CHECK(c.vertices > 0);
                CHECK(c.box[0] <= c.box[2]);
                CHECK(c.box[1] <= c.box[3]);
                CHECK(c.box[0] >= 0);
                CHECK(c.box[2] < one.grid_nx);
                CHECK(c.box[3] < one.grid_ny);
                // At most as many distinct cells as the box has on every layer.
                CHECK(c.vertices <= (c.box[2] - c.box[0] + 1) * (c.box[3] - c.box[1] + 1) * 2);
                CHECK(c.cells_hash != 0);
                // The same for any thread count.
                CHECK(m.net == c.net);
                CHECK(m.vertices == c.vertices);
                CHECK(m.cells_hash == c.cells_hash);
                for (int j = 0; j < 4; ++j) CHECK(m.box[j] == c.box[j]);
                CHECK(seen.insert(c.net).second);  // each net once
            }
            // Whatever the next pass routes is what this one left in conflict.
            if (i + 1 < one.phases.size() && one.phases[i + 1].name.rfind("negotiate ", 0) == 0) {
                std::set<int> next, left;
                for (const auto& t : one.phases[i + 1].nets) next.insert(t.net);
                for (const auto& c : p.conflicts) left.insert(c.net);
                CHECK(next == left);
            }
        }
    }
    CHECK(entries > 0);
}

TEST_CASE("convergence: the history step, alone and with the experiments together", "[convergence]") {
    using kr::detail::history_step;
    // A plain run: hist_increment, whatever the pass and the conflict.
    CHECK(history_step(0.5, false, false, 1, 100) == 0.5f);
    CHECK(history_step(0.5, false, false, 30, 0) == 0.5f);
    // two_phase, once slow: doubled.
    CHECK(history_step(0.5, true, false, 7, 9) == 1.0f);
    // decay: 8 / (pass * sqrt(vertices)) of the step, at most 4 times it.
    CHECK(history_step(0.5, false, true, 2, 16) == 0.5f);
    CHECK(history_step(0.5, false, true, 4, 16) == 0.25f);
    CHECK(history_step(0.5, false, true, 1, 1) == 2.0f);    // capped at 4 * 0.5 (8 uncapped)
    CHECK(history_step(0.5, false, true, 8, 100) == 0.05f);
    CHECK(history_step(0.5, false, true, 3, 0) == 0.5f);    // no conflict left: nothing to scale by
    CHECK(history_step(0.5, false, true, 0, 4) == 0.5f);    // not a pass
    // Both (a review finding: decay overwrote two_phase's doubling): decay scales the doubled
    // step, so the two together are twice decay alone, cap included.
    CHECK(history_step(0.5, true, true, 4, 16) == 0.5f);
    CHECK(history_step(0.5, true, true, 2, 16) == 1.0f);
    CHECK(history_step(0.5, true, true, 1, 1) == 4.0f);
    for (int pass = 1; pass < 40; ++pass)
        for (long long v : {1ll, 2ll, 9ll, 50ll, 4000ll})
            CHECK(history_step(0.5, true, true, pass, v) == 2.0f * history_step(0.5, false, true, pass, v));
}

TEST_CASE("convergence: a via's occupancy on the margin map keeps its multiplicity", "[convergence]") {
    using kr::detail::disk_max_count;
    struct Span {
        int dy, dx0, dx1;
    };
    // A 6 x 5 grid of 3 layers, and a via disk of radius 1 (a plus sign).
    const int nx = 6, ny = 5, nl = 3;
    const std::size_t cells = static_cast<std::size_t>(nx) * ny;
    std::vector<uint16_t> count(cells * nl, 0), nz(cells, 0);
    const std::vector<Span> spans = {{-1, 0, 0}, {0, -1, 1}, {1, 0, 0}};
    const auto put = [&](int l, int x, int y, uint16_t v) {
        const std::size_t c = static_cast<std::size_t>(y) * nx + x;
        if (count[static_cast<std::size_t>(l) * cells + c] == 0 && v > 0) ++nz[c];
        count[static_cast<std::size_t>(l) * cells + c] = v;
    };
    const auto occ = [&](int x, int y) { return disk_max_count(count.data(), nz.data(), spans.data(), spans.size(), nl, nx, ny, cells, x, y); };
    CHECK(occ(2, 2) == 0);
    // Three nets' margins on one cell of the disk, on the middle layer (a review finding: the
    // via read "some net is here" and was priced once, where a track is priced three times).
    put(1, 3, 2, 3);
    CHECK(occ(2, 2) == 3);
    CHECK(occ(3, 2) == 3);  // at the centre
    CHECK(occ(3, 1) == 3);  // through the span below
    CHECK(occ(4, 3) == 0);  // a diagonal neighbour is outside the plus
    CHECK(occ(1, 2) == 0);
    // The most on any layer and any cell wins.
    put(0, 2, 1, 1);
    put(2, 2, 3, 5);
    CHECK(occ(2, 2) == 5);
    CHECK(occ(2, 0) == 1);
    // Clipped at every edge: no read outside the grid.
    put(0, 0, 0, 2);
    put(2, 5, 4, 4);
    CHECK(occ(0, 0) == 2);
    CHECK(occ(5, 4) == 4);
    CHECK(occ(5, 3) == 4);
    CHECK(occ(0, 4) == 0);
    // A site whose layer count says "nothing here" is not read at all.
    count[cells + 4] = 9;  // (4, 0) on layer 1, with nz left at 0
    CHECK(occ(4, 0) == 0);
}
