// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 23: search identities, the change stamp, the table of searches seen, and the
// repeat counts in the report.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include <sstream>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "search_memo.hpp"

using namespace kr;
using namespace kr::detail;
using krtest::BoardSpec;
using krtest::make_dsn;
using krtest::NetDef;

TEST_CASE("search memo: our hash gives the same values on every platform", "[memo]") {
    // splitmix64's published finaliser; std::hash would differ between standard libraries.
    CHECK(mix64(0) == 0xe220a8397b1dcdafULL);
    CHECK(mix64(1) == 0x910a2dec89025cc1ULL);
    CHECK(mix64(0xdeadbeefULL) == 0x4adfb90f68c9eb9bULL);
    SeqHash a(7), b(7);
    a.add(1);
    a.add(2);
    b.add(2);
    b.add(1);
    CHECK(a.h != b.h);  // ordered
    CHECK(set_term(3, 1) + set_term(3, 2) == set_term(3, 2) + set_term(3, 1));  // a set's sum is not
    CHECK(set_term(3, 1) != set_term(4, 1));
    CHECK(float_bits(0.5f) == 0x3f000000u);
    CHECK(double_bits(1.0) == 0x3ff0000000000000ULL);
}

TEST_CASE("search memo: Fenwick box sums equal sums cell by cell", "[memo]") {
    const int w = 13, h = 9;
    Fenwick2D f;
    f.reset(w, h);
    CHECK(f.width() == w);
    CHECK(f.height() == h);
    std::vector<uint64_t> cells(static_cast<std::size_t>(w) * h, 0);
    std::mt19937_64 rng(42);
    for (int k = 0; k < 200; ++k) {
        const int x = static_cast<int>(rng() % w), y = static_cast<int>(rng() % h);
        const uint64_t v = rng();  // any value: the sums wrap
        f.add(x, y, v);
        cells[static_cast<std::size_t>(y) * w + x] += v;
    }
    for (int k = 0; k < 300; ++k) {
        int x0 = static_cast<int>(rng() % w), x1 = static_cast<int>(rng() % w);
        int y0 = static_cast<int>(rng() % h), y1 = static_cast<int>(rng() % h);
        if (x0 > x1) std::swap(x0, x1);
        if (y0 > y1) std::swap(y0, y1);
        uint64_t s = 0;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) s += cells[static_cast<std::size_t>(y) * w + x];
        CHECK(f.box(x0, y0, x1, y1) == s);
    }
}

TEST_CASE("search memo: the change stamp moves on a change in reach, and only then", "[memo]") {
    GridStamp g;
    g.reset(100, 50, 3);  // 7 x 4 coarse cells of 16
    CHECK(g.reach() == 3);
    const GridStamp::Value start = g.window(20, 20, 30, 30);
    CHECK(g.window(0, 0, 99, 49) == start);

    // A change far from the window leaves its stamp alone.
    g.note(90, 45, 9045, 0, 0, 1);
    CHECK(g.pending());
    g.flush();
    CHECK_FALSE(g.pending());
    CHECK(g.window(20, 20, 30, 30) == start);
    // ... but not the whole board's.
    CHECK_FALSE(g.window(0, 0, 99, 49) == start);

    // A change inside the window moves both stamps.
    g.note(25, 25, 2525, 0, 0, 1);
    g.flush();
    const GridStamp::Value one = g.window(20, 20, 30, 30);
    CHECK(one.events != start.events);
    CHECK(one.content != start.content);

    // Putting the value back restores the content stamp, not the event count.
    g.note(25, 25, 2525, 0, 1, 0);
    g.flush();
    const GridStamp::Value back = g.window(20, 20, 30, 30);
    CHECK(back.content == start.content);
    CHECK(back.events != start.events);
    CHECK(back.events != one.events);

    // A change in the window's reach (3 cells beyond it, in the next coarse cell) counts.
    const GridStamp::Value before = g.window(20, 20, 30, 30);
    g.note(33, 20, 2033, 1, 0, 5);
    g.flush();
    CHECK_FALSE(g.window(20, 20, 30, 30) == before);
    // A window wholly inside one coarse cell, far from it, does not see it.
    CHECK(g.window(50, 36, 60, 44) == g.window(50, 36, 60, 44));
    const GridStamp::Value far = g.window(68, 36, 75, 44);
    g.note(20, 20, 2020, 0, 0, 1);
    g.flush();
    CHECK(g.window(68, 36, 75, 44) == far);

    // A value that does not change is no change.
    const GridStamp::Value same = g.window(0, 0, 99, 49);
    g.note(10, 10, 1010, 2, 7, 7);
    CHECK_FALSE(g.pending());
    g.flush();
    CHECK(g.window(0, 0, 99, 49) == same);

    // Equal values in different maps or cells are different content.
    GridStamp a, b;
    a.reset(32, 32, 0);
    b.reset(32, 32, 0);
    a.note(1, 1, 33, 0, 0, 1);
    b.note(1, 1, 33, 1, 0, 1);
    a.flush();
    b.flush();
    CHECK(a.window(0, 0, 31, 31).events == b.window(0, 0, 31, 31).events);
    CHECK(a.window(0, 0, 31, 31).content != b.window(0, 0, 31, 31).content);

    // Windows clamp to the grid; an empty grid has a zero stamp.
    CHECK(g.window(-50, -50, 500, 500) == g.window(0, 0, 99, 49));
    GridStamp e;
    e.reset(0, 0, 0);
    CHECK(e.window(0, 0, 5, 5) == GridStamp::Value{});
    GridStamp neg;
    neg.reset(10, 10, -4);
    CHECK(neg.reach() == 0);
}

TEST_CASE("search memo: the table remembers, refreshes, and drops the oldest of a full set", "[memo]") {
    SearchTable t(1);  // 2 sets of 4
    CHECK(t.capacity() == 8);
    const SearchKey a{0, 1}, b{2, 1}, c{4, 1}, d{6, 1}, e{8, 1}, odd{1, 1};
    CHECK(t.find(a) == SearchTable::kUnseen);
    t.insert(a, false);
    CHECK(t.find(a) == SearchTable::kFailed);
    CHECK(t.find(SearchKey{0, 2}) == SearchTable::kUnseen);  // both halves compared
    t.insert(b, true);
    t.insert(c, true);
    t.insert(d, true);
    CHECK(t.drops() == 0);
    t.insert(a, true);  // refreshed: now the newest of its set, and found
    CHECK(t.find(a) == SearchTable::kFound);
    t.insert(e, false);  // the set is full: b, now the oldest, goes
    CHECK(t.drops() == 1);
    CHECK(t.find(b) == SearchTable::kUnseen);
    for (const SearchKey& k : {a, c, d, e}) CHECK(t.find(k) != SearchTable::kUnseen);
    t.insert(odd, false);  // the other set is untouched
    CHECK(t.drops() == 1);
    CHECK(t.find(odd) == SearchTable::kFailed);
    CHECK(t.inserts() == 7);
    t.reset(2);
    CHECK(t.capacity() == 16);
    CHECK(t.find(a) == SearchTable::kUnseen);
    CHECK(t.drops() == 0);
    CHECK(t.inserts() == 0);
    CHECK(SearchTable().capacity() == (std::size_t{1} << 15) * 4);
}

namespace {
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

// Several nets, one of whose pads is walled in on its layer: its searches fail, in more than
// one phase.
Board walled_board() {
    BoardSpec s;
    s.layers = 1;
    // TP1 is a round pad 1600 um across: E (4200..5800) sits in a ring of keepout 200 um thick,
    // 300 um clear of the pad all round.
    s.comps = {{"TP1", "A", 1500, 1500}, {"TP1", "B", 10000, 1500}, {"TP1", "C", 1500, 8500},
               {"TP1", "D", 10000, 8500}, {"TP1", "E", 5000, 5000}, {"TP1", "F", 15000, 5000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}, {"EF", {"E-1", "F-1"}}};
    s.extra_structure =
        "    (keepout \"\" (polygon signal 0  3700 3700 6300 3700 6300 3900 3700 3900))\n"
        "    (keepout \"\" (polygon signal 0  3700 6100 6300 6100 6300 6300 3700 6300))\n"
        "    (keepout \"\" (polygon signal 0  3700 3700 3900 3700 3900 6300 3700 6300))\n"
        "    (keepout \"\" (polygon signal 0  6100 3700 6300 3700 6300 6300 6100 6300))\n";
    return read_dsn(make_dsn(s));
}

std::string session(const Board& b, const RouteResult& r);

// Every routing result in these tests: clearance (the verifier) and copper that really joins
// every net reported complete (AGENTS.md: the verifier checks clearance only).
void check_routes(const Board& b, const RouteResult& r) {
    CHECK(verify_routes(b, r, opts()).empty());
    int complete = 0;
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].connections > 0 && r.nets[n].complete()) {
            INFO("net " << b.nets[n].name);
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
            ++complete;
        }
    CHECK(complete == r.nets_complete);
}

SearchRepeats total(const RouteResult& r) {
    SearchRepeats t;
    for (const auto& p : r.phases) t += p.repeats;
    return t;
}

void check_repeats(const RouteResult& r) {
    for (const auto& p : r.phases) {
        INFO(p.name);
        const SearchRepeats& q = p.repeats;
        const long long fine = p.expansions - p.coarse_expansions;
        CHECK(q.failed <= p.searches);
        CHECK(q.failed_expansions <= fine);
        CHECK(q.repeat_failed <= q.failed);
        CHECK(q.repeat_failed_expansions <= q.failed_expansions);
        CHECK(q.content_repeat_failed <= q.failed);
        // An exact repeat is a repeat by content too (the same values in reach).
        CHECK(q.repeat_failed <= q.content_repeat_failed);
        CHECK(q.repeat_found <= q.content_repeat_found);
        CHECK(q.repeat_found + q.repeat_failed <= p.searches);
        CHECK(q.corridor_failed + q.window_failed + q.fallback_failed <= q.failed);
        CHECK(q.corridor_failed_expansions + q.window_failed_expansions + q.fallback_failed_expansions <= q.failed_expansions);
        CHECK(q.interior_fallback_found <= q.interior_failed);
        CHECK(q.interior_fallback_expansions <= fine);
        // The hypothesis of plan item 23: a window search that failed without meeting its
        // edge leaves nothing for a larger window to find.
        CHECK(q.interior_fallback_found == 0);
    }
    CHECK(r.work.search_table_capacity > 0);
    // One insert per search that reached the A* loop; the searches count corridor attempts
    // that found no corridor too.
    long long searches = 0;
    for (const auto& p : r.phases) searches += p.searches;
    CHECK(r.work.search_table_inserts > 0);
    CHECK(r.work.search_table_inserts <= searches);
}
}  // namespace

TEST_CASE("search memo: the report counts failed and repeated searches", "[memo]") {
    Board b = walled_board();
    RouterOptions o = opts();
    o.skip_known_failures = false;  // every fallback runs, so the repeats are there to count
    RouteResult r = route_board(b, o);
    check_repeats(r);
    check_routes(b, r);
    const SearchRepeats t = total(r);
    CHECK(t.failed > 0);             // E is walled in
    CHECK(t.failed_expansions > 0);
    CHECK(t.repeat_failed > 0);      // a fallback over the same window as the search before it
    CHECK(t.content_repeat_failed >= t.repeat_failed);
    CHECK(t.interior_failed > 0);
    CHECK(t.skipped_same + t.skipped_interior == 0);
    CHECK(r.connections_routed == 2);
    // With the skip, those fallbacks do not run, and no other search is seen twice here.
    RouteResult s = route_board(b, opts());
    check_repeats(s);
    check_routes(b, s);
    CHECK(s.nets_complete == 2);  // AB and CD; EF cannot be
    const SearchRepeats u = total(s);
    CHECK(u.skipped_same + u.skipped_interior > 0);
    CHECK(u.failed + u.skipped_same + u.skipped_interior == t.failed);
    CHECK(s.expansions < r.expansions);
    CHECK(session(b, s) == session(b, r));
    CHECK(r.work.search_table_drops == 0);  // a small board fits the table
    CHECK(r.work.search_table_content_drops == 0);

    // SearchRepeats' arithmetic.
    SearchRepeats z;
    SearchRepeats v = t;
    v -= t;
    CHECK(v == z);
    v += t;
    CHECK(v == t);
    CHECK_FALSE(v == z);
}

TEST_CASE("search memo: repeat counts are the same for 1 and N threads", "[memo]") {
    // Batches of several nets run on several workers: what each saw goes into the table after
    // the batch, in batch order, so the counts cannot depend on which worker took which net.
    BoardSpec s;
    int k = 0;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            std::string a = "A" + std::to_string(k), c = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 4500, 1500.0 + row * 3000});
            s.comps.push_back({"TP1", c, 3500.0 + col * 4500, 2500.0 + row * 3000});
            s.nets.push_back({"N" + std::to_string(k), {a + "-1", c + "-1"}});
            ++k;
        }
    s.nets.push_back({"LONG", {"A0-1", "B11-1"}});
    Board b = read_dsn(make_dsn(s));
    // Clear import facts: keep the legacy overlapping-net fixture for memo repeat tests.
    b.input.reset();
    RouterOptions o = opts();
    for (Board* bb : {&b}) {
        o.threads = 1;
        RouteResult one = route_board(*bb, o);
        o.threads = 4;
        RouteResult four = route_board(*bb, o);
        check_repeats(one);
        check_routes(*bb, one);
        check_routes(*bb, four);
        REQUIRE(one.phases.size() == four.phases.size());
        for (std::size_t i = 0; i < one.phases.size(); ++i) {
            INFO(one.phases[i].name);
            CHECK(one.phases[i].repeats == four.phases[i].repeats);
        }
        CHECK(one.work.search_table_inserts == four.work.search_table_inserts);
        CHECK(one.work.search_table_drops == four.work.search_table_drops);
    }
    Board w = walled_board();
    o.threads = 1;
    RouteResult one = route_board(w, o);
    o.threads = 4;
    RouteResult four = route_board(w, o);
    check_routes(w, one);
    check_routes(w, four);
    for (std::size_t i = 0; i < one.phases.size() && i < four.phases.size(); ++i) CHECK(one.phases[i].repeats == four.phases[i].repeats);
}

namespace {
std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "memo", "memo.dsn");
    return os.str();
}

// A random board: two- and three-pin nets on a lattice, some keepout walls, and sometimes a
// pad walled in, so that connections fail in every phase.
Board random_board(unsigned seed) {
    std::mt19937 rng(seed);
    BoardSpec s;
    s.layers = 1 + static_cast<int>(rng() % 2);
    std::vector<std::pair<int, int>> spots;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 8; ++x) spots.push_back({1250 + x * 2500, 1250 + y * 2500});
    std::shuffle(spots.begin(), spots.end(), rng);
    std::size_t next = 0;
    const int nets = 5 + static_cast<int>(rng() % 5);
    for (int n = 0; n < nets && next + 3 <= spots.size(); ++n) {
        const int pins = 2 + static_cast<int>(rng() % 2);
        NetDef nd{"N" + std::to_string(n), {}};
        for (int k = 0; k < pins; ++k) {
            const std::string ref = "P" + std::to_string(n) + "_" + std::to_string(k);
            s.comps.push_back({"TP1", ref, static_cast<double>(spots[next].first), static_cast<double>(spots[next].second)});
            nd.pins.push_back(ref + "-1");
            ++next;
        }
        s.nets.push_back(nd);
    }
    std::ostringstream ks;
    const int walls = static_cast<int>(rng() % 4);
    for (int w = 0; w < walls; ++w) {
        // A vertical wall between lattice columns, from one edge part of the way across.
        const int x = 2500 * (1 + static_cast<int>(rng() % 7));
        const int len = 2500 + static_cast<int>(rng() % 6000);
        const bool top = rng() % 2;
        const int y0 = top ? -100 : 10100 - len, y1 = top ? len : 10100;
        ks << "    (keepout \"\" (polygon signal 0  " << x - 100 << " " << y0 << " " << x + 100 << " " << y0 << " " << x + 100 << " "
           << y1 << " " << x - 100 << " " << y1 << "))\n";
    }
    if (rng() % 2 && !s.comps.empty()) {
        // Wall in the first pad: a ring 200 um thick, 300 um clear of it.
        const double cx = s.comps[0].x, cy = s.comps[0].y;
        const double i = 1100, o = 1300;
        auto rect = [&](double x0, double y0, double x1, double y1) {
            ks << "    (keepout \"\" (polygon signal 0  " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " " << y1 << " "
               << x0 << " " << y1 << "))\n";
        };
        rect(cx - o, cy - o, cx + o, cy - i);
        rect(cx - o, cy + i, cx + o, cy + o);
        rect(cx - o, cy - o, cx - i, cy + o);
        rect(cx + i, cy - o, cx + o, cy + o);
    }
    s.extra_structure = ks.str();
    return read_dsn(make_dsn(s));
}
}  // namespace

TEST_CASE("search memo: skipping fallbacks known to fail changes no route", "[memo]") {
    // The on-and-off test of plan item 23: with budgets out of reach (small boards: the repair
    // budget is at least 40M expansions), the sessions are byte-identical with the skip on and
    // off, and the skip only removes work.
    long long same = 0, interior = 0;
    for (unsigned seed = 1; seed <= 16; ++seed) {
        INFO("seed " << seed);
        Board b = random_board(seed);
        RouterOptions o = opts();
        o.skip_known_failures = false;
        RouteResult off = route_board(b, o);
        o.skip_known_failures = true;
        RouteResult on = route_board(b, o);
        REQUIRE_FALSE(off.stopped_early);
        REQUIRE_FALSE(on.stopped_early);
        CHECK(session(b, on) == session(b, off));
        CHECK(on.connections_routed == off.connections_routed);
        CHECK(on.expansions <= off.expansions);
        check_routes(b, on);
        check_routes(b, off);
        const SearchRepeats t = total(on), u = total(off);
        CHECK(u.skipped_same == 0);
        CHECK(u.skipped_interior == 0);
        CHECK(u.interior_fallback_found == 0);  // the hypothesis, with every fallback run
        // Every skipped fallback is one the run without the skip ran and saw fail.
        CHECK(t.skipped_same + t.skipped_interior <= u.fallback_failed);
        CHECK(t.failed + t.skipped_same + t.skipped_interior == u.failed);
        check_repeats(on);
        check_repeats(off);
        same += t.skipped_same;
        interior += t.skipped_interior;
    }
    CHECK(same > 0);      // both rules were exercised
    CHECK(interior > 0);
}

TEST_CASE("search memo: the rule for a fallback known to fail", "[memo]") {
    const int a[4] = {10, 10, 20, 20};
    const int same[4] = {10, 10, 20, 20}, wider[4] = {0, 5, 30, 25}, part[4] = {12, 0, 40, 40};
    CHECK(known_failure(true, false, a, same) == KnownFailure::Same);
    CHECK(known_failure(true, true, a, same) == KnownFailure::Same);
    CHECK(known_failure(true, true, a, wider) == KnownFailure::Interior);
    CHECK(known_failure(true, false, a, wider) == KnownFailure::None);  // it met its edge
    CHECK(known_failure(true, true, a, part) == KnownFailure::None);    // does not contain a
    CHECK(known_failure(false, true, a, same) == KnownFailure::None);   // other sources
    CHECK(known_failure(false, true, a, wider) == KnownFailure::None);
    CHECK(contains_window(wider, a));
    CHECK(contains_window(a, a));
    CHECK_FALSE(contains_window(a, wider));
    CHECK_FALSE(contains_window(part, a));
}

namespace {
// A net whose search for its last pad runs backward, from the tree to the pad, and fails
// without leaving its window. Sixteen pads 3.25 mm apart on a square around the last pad, P,
// so Prim's order joins the square first (each next pad is nearer than P), and P lies inside the
// tree's box but over 80 grid cells from it: the search goes from the tree (route_connection's
// backward branch). P is walled in by a square ring, and the whole net by a larger one, so the
// search from the tree empties its open list inside the outer ring, well inside its window,
// which stops short of the board's edge.
Board backward_board() {
    BoardSpec s;
    s.layers = 1;
    s.w = 70000;
    s.h = 36000;
    const double cx = 35000, cy = 18000, half = 6500;
    std::vector<std::pair<double, double>> ring;
    for (int k = 0; k < 4; ++k) ring.push_back({cx - half + k * half / 2, cy - half});  // bottom, left to right
    for (int k = 0; k < 4; ++k) ring.push_back({cx + half, cy - half + k * half / 2});  // right, upwards
    for (int k = 0; k < 4; ++k) ring.push_back({cx + half - k * half / 2, cy + half});  // top, right to left
    for (int k = 0; k < 4; ++k) ring.push_back({cx - half, cy + half - k * half / 2});  // left, downwards
    NetDef nd{"SQ", {}};
    for (std::size_t k = 0; k < ring.size(); ++k) {
        const std::string ref = "S" + std::to_string(k);
        s.comps.push_back({"TP1", ref, ring[k].first, ring[k].second});
        nd.pins.push_back(ref + "-1");
    }
    s.comps.push_back({"TP1", "P", cx, cy});
    nd.pins.push_back("P-1");
    s.nets.push_back(nd);
    std::ostringstream ks;
    auto square = [&](double h, double t) {  // a ring of keepout, outer half-size h, thickness t
        auto rect = [&](double x0, double y0, double x1, double y1) {
            ks << "    (keepout \"\" (polygon signal 0  " << x0 << " " << y0 << " " << x1 << " " << y0 << " " << x1 << " " << y1 << " "
               << x0 << " " << y1 << "))\n";
        };
        rect(cx - h, cy - h, cx + h, cy - h + t);
        rect(cx - h, cy + h - t, cx + h, cy + h);
        rect(cx - h, cy - h, cx - h + t, cy + h);
        rect(cx + h - t, cy - h, cx + h, cy + h);
    };
    square(4500, 200);  // around P: 3.5 mm clear of it, 1.2 mm clear of the square's pads
    square(8500, 200);  // around the net
    s.extra_structure = ks.str();
    return read_dsn(make_dsn(s));
}
}  // namespace

TEST_CASE("search memo: a backward search's fallback known to fail is skipped", "[memo]") {
    Board b = backward_board();
    RouterOptions o = opts();
    o.grid_um = 50;
    o.skip_known_failures = false;
    RouteResult off = route_board(b, o);
    o.skip_known_failures = true;
    RouteResult on = route_board(b, o);
    const SearchRepeats t = total(on), u = total(off);
    CHECK(on.connections_routed == 15);  // the square, not P
    CHECK(t.skipped_backward > 0);
    CHECK(t.skipped_backward <= t.skipped_same + t.skipped_interior);
    CHECK(u.skipped_backward == 0);
    CHECK(u.interior_failed > 0);
    CHECK(u.interior_fallback_found == 0);
    CHECK(session(b, on) == session(b, off));
    CHECK(on.expansions < off.expansions);
    check_routes(b, on);
    check_routes(b, off);
    CHECK(on.nets_complete == 0);  // P cannot be reached, so the net is not complete...
    CHECK(on.nets[0].connections_routed == 15);  // ...but the square is joined
    check_repeats(on);
    check_repeats(off);
}

TEST_CASE("search memo: via-reduction budget ignores known-to-fail fallbacks", "[memo][via]") {
    // Regression test for PR #157 (macOS libc++ seed 11): without excluding known-to-fail fallback
    // expansions from budget accounting, --no-skip-known-failures spends budget on redundant
    // fallbacks inside via reduction (whole_0via), hits fast_a_limit / limit_exp earlier than the
    // default run, and runs fewer searches than with skip_known_failures enabled.
    BoardSpec s;
    s.layers = 2;
    s.comps = {
        {"TP1", "P0_0", 18750, 8750}, {"TP1", "P0_1", 3750, 6250},
        {"TP1", "P1_0", 13750, 8750}, {"TP1", "P1_1", 11250, 6250},
        {"TP1", "P2_0", 8750, 8750},  {"TP1", "P2_1", 6250, 6250},  {"TP1", "P2_2", 13750, 1250},
        {"TP1", "P3_0", 1250, 3750},  {"TP1", "P3_1", 18750, 3750}, {"TP1", "P3_2", 11250, 1250},
        {"TP1", "P4_0", 18750, 6250}, {"TP1", "P4_1", 3750, 3750},
        {"TP1", "P5_0", 11250, 3750}, {"TP1", "P5_1", 6250, 8750},  {"TP1", "P5_2", 13750, 3750},
        {"TP1", "P6_0", 8750, 6250},  {"TP1", "P6_1", 16250, 1250}, {"TP1", "P6_2", 6250, 1250},
        {"TP1", "P7_0", 18750, 1250}, {"TP1", "P7_1", 3750, 1250},
        {"TP1", "P8_0", 3750, 8750},  {"TP1", "P8_1", 16250, 3750}, {"TP1", "P8_2", 1250, 6250},
    };
    s.nets = {
        {"N0", {"P0_0-1", "P0_1-1"}},
        {"N1", {"P1_0-1", "P1_1-1"}},
        {"N2", {"P2_0-1", "P2_1-1", "P2_2-1"}},
        {"N3", {"P3_0-1", "P3_1-1", "P3_2-1"}},
        {"N4", {"P4_0-1", "P4_1-1"}},
        {"N5", {"P5_0-1", "P5_1-1", "P5_2-1"}},
        {"N6", {"P6_0-1", "P6_1-1", "P6_2-1"}},
        {"N7", {"P7_0-1", "P7_1-1"}},
        {"N8", {"P8_0-1", "P8_1-1", "P8_2-1"}},
    };
    s.extra_structure =
        "    (keepout \"\" (polygon signal 0  9900 -100 10100 -100 10100 4445 9900 4445))\n"
        "    (keepout \"\" (polygon signal 0  4900 7019 5100 7019 5100 10100 4900 10100))\n"
        "    (keepout \"\" (polygon signal 0  17400 -100 17600 -100 17600 7995 17400 7995))\n";
    Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.skip_known_failures = false;
    RouteResult off = route_board(b, o);
    o.skip_known_failures = true;
    RouteResult on = route_board(b, o);
    REQUIRE_FALSE(off.stopped_early);
    REQUIRE_FALSE(on.stopped_early);
    CHECK(session(b, on) == session(b, off));
    CHECK(on.connections_routed == off.connections_routed);
    CHECK(on.expansions < off.expansions);
    check_routes(b, on);
    check_routes(b, off);
    const SearchRepeats t = total(on), u = total(off);
    CHECK(u.skipped_same == 0);
    CHECK(u.skipped_interior == 0);
    CHECK(t.skipped_same + t.skipped_interior > 0);
    CHECK(t.skipped_same + t.skipped_interior <= u.fallback_failed);
    CHECK(t.failed + t.skipped_same + t.skipped_interior == u.failed);
    check_repeats(on);
    check_repeats(off);
}
