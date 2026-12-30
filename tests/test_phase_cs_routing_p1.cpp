// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/diff_pair_stagger_crossover.hpp"
#include "kr/input_sha256.hpp"
#include "kr/open_repair_diagnosis.hpp"
#include "kr/search_efficiency_guards.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <future>
#include <queue>
#include <stdexcept>
#include <tuple>

namespace {
using namespace kr;
using exact::Point;

template<class F>
void parallel_check(int workers, F run) {
    const auto expected = run();
    std::vector<std::future<decltype(run())>> jobs;
    for (int i = 0; i < workers; ++i) jobs.push_back(std::async(std::launch::async, run));
    for (auto& job : jobs) CHECK(job.get() == expected);
}

StaggeredCrossoverRequest corridor() {
    StaggeredCrossoverRequest r;
    r.enabled = true;
    r.net_p = "USB+";
    r.net_n = "USB-";
    r.permitted_spans = {{0,1}};
    r.layer_z_nm = {0,1'600'000};
    r.width_nm = 100'000;
    r.gap_nm = 200'000;
    r.via_diameter_nm = 240'000;
    r.drill_nm = 100'000;
    r.lead_nm = 400'000;
    r.guard_nm = 300'000;
    r.via_track_nm = r.via_via_nm = 100'000;
    r.hole_copper_nm = r.hole_hole_nm = 120'000;
    r.edge_clearance_nm = 30'000;
    r.via_cost_nm = 500'000;
    r.board_outline = {{-200000,-200000},{2300000,-200000},{2300000,500000},{-200000,500000}};
    return r;
}

double path_nm(const std::vector<Point>& points) {
    double sum = 0;
    for (std::size_t i = 1; i < points.size(); ++i) {
        const auto a = points[i-1], b = points[i];
        CHECK(b.x > a.x);
        sum += std::hypot(static_cast<double>(b.x - a.x),static_cast<double>(b.y - a.y));
    }
    return sum;
}

TEST_CASE("851 mirrored pads require a forward side exchange", "[cs][851]") {
    const auto r = corridor();
    const auto t = plan_staggered_crossover(r);
    REQUIRE(t);
    const Point p_pad{1700000,300000}, n_pad{1700000,0};
    // The two conventional paired-via modes share a station at mid-run.
    // Trace their exits to the corridor ends, keeping each logical net.
    auto control = [&](bool reverse, Point goal_p, Point goal_n) {
        const auto run = p_pad.x/2;
        const auto exit_x = run + (reverse ? -run : run);
        const Point p{exit_x,r.start_p.y}, n{exit_x,r.start_p.y+r.width_nm+r.gap_nm};
        return p == goal_p && n == goal_n;
    };
    CHECK(control(false,n_pad,p_pad)); // same-order control
    CHECK_FALSE(control(false,p_pad,n_pad));
    CHECK_FALSE(control(true,p_pad,n_pad));
    CHECK(t->direction == 0);
    CHECK(t->p.after.back() == p_pad);
    CHECK(t->n.after.back() == n_pad);
    CHECK(t->side_out == 0);
    CHECK(t->p.net == r.net_p);
    CHECK(t->n.net == r.net_n);
    CHECK(t->p.before.front() == r.start_p);
    CHECK(t->n.before.front() == Point{0,300000});
    CHECK(t->via_p == Point{400000,0});
    CHECK(t->via_n == Point{1300000,0});
    CHECK(t->via_count == 2);
    CHECK(t->from_layer == 0);
    CHECK(t->to_layer == 1);
    CHECK(t->skew_nm == 0);
    for (const auto& leg : {t->p,t->n}) {
        CHECK(leg.before.back() == leg.after.front());
        CHECK(std::abs(leg.length_nm - path_nm(leg.before) - path_nm(leg.after) - 1600000) < 1e-6);
        CHECK(leg.uncoupled_nm == leg.length_nm - 800000);
    }
    CHECK(t->cost_nm == t->p.length_nm + t->n.length_nm + 1000000);
    parallel_check(4,[&] { return plan_staggered_crossover(r); });
}

TEST_CASE("851 either order is atomic under stackup and obstacle rules", "[cs][851]") {
    auto r = corridor();
    r.enabled = false;
    CHECK_FALSE(plan_staggered_crossover(r));
    r.enabled = true;
    r.permitted_spans.clear();
    CHECK_FALSE(plan_staggered_crossover(r));
    r.permitted_spans = {{0,1}};
    r.layer_z_nm = {0};
    CHECK_FALSE(plan_staggered_crossover(r));
    r.layer_z_nm = {0,0};
    CHECK_FALSE(plan_staggered_crossover(r));
    r.layer_z_nm.clear();
    r.require_return = true;
    CHECK_FALSE(plan_staggered_crossover(r));
    r.return_supported = [](const auto& t) { return t.via_p.y < 0; };
    CHECK_FALSE(plan_staggered_crossover(r));
    r.return_supported = [](const auto& t) { return t.via_n.x > 0; };
    REQUIRE(plan_staggered_crossover(r));
    // A pad at the second barrel blocks only P-first. A drill at the
    // other possible second barrel leaves no complete transition.
    r.obstacles.push_back({1,1,{{1300000,-100000}},10000,10000,false});
    const auto alternate = plan_staggered_crossover(r);
    REQUIRE(alternate);
    CHECK(alternate->via_n.x < alternate->via_p.x);
    CHECK(alternate->p.after.back() == Point{1700000,300000});
    r.obstacles.push_back({0,1,{{1300000,400000}},10000,10000,true});
    CHECK_FALSE(plan_staggered_crossover(r));
    r.obstacles = {{0,0,{{850000,-100000},{850000,400000}},0,1,false}};
    CHECK_FALSE(plan_staggered_crossover(r));
    r.obstacles = {{0,1,{{-100000,-100000},{1800000,-100000},{1800000,400000},{-100000,400000}}}};
    CHECK_FALSE(plan_staggered_crossover(r));
    r.obstacles = {{0,1,{{400000,150000}},30000,0,false,true}};
    r.via_track_nm = 70000;
    r.via_via_nm = 0;
    CHECK_FALSE(plan_staggered_crossover(r)); // hole to copper needs 120 um, only 70 available
    r.hole_copper_nm = 70000;
    CHECK(plan_staggered_crossover(r)); // foreign copper is tangent
    r.via_via_nm = 1;
    CHECK_FALSE(plan_staggered_crossover(r));
    r.obstacles = {{2,2,{{850000,150000}}}};
    CHECK(plan_staggered_crossover(r));
    r.obstacles.front().outline.clear();
    CHECK_FALSE(plan_staggered_crossover(r));
    r.obstacles.clear();
    r.edge_clearance_nm = 80001;
    CHECK_FALSE(plan_staggered_crossover(r));
    r.edge_clearance_nm = 80000;
    CHECK(plan_staggered_crossover(r)); // exact tangency
}

TEST_CASE("851 both legs pay for flares and skew", "[cs][851]") {
    auto r = corridor();
    r.flare_p_nm = 40000;
    r.flare_n_nm = 20000;
    const auto t = plan_staggered_crossover(r);
    REQUIRE(t);
    CHECK(t->skew_nm > 16000);
    for (const auto& leg : {t->p,t->n})
        CHECK(std::abs(leg.length_nm - path_nm(leg.before) - path_nm(leg.after) - 1600000) < 1e-6);
    r.max_skew_nm = 16000;
    CHECK_FALSE(plan_staggered_crossover(r));
    r.max_skew_nm = 17000;
    r.max_uncoupled_nm = 100000;
    CHECK_FALSE(plan_staggered_crossover(r));
    r.max_uncoupled_nm.reset();
    r.via_via_nm = 2000000;
    CHECK_FALSE(plan_staggered_crossover(r));
    r = corridor();
    r.via_track_nm = 130001;
    CHECK_FALSE(plan_staggered_crossover(r));
    r = corridor();
    r.guard_nm = -1;
    CHECK_FALSE(plan_staggered_crossover(r));
    r = corridor();
    r.board_outline = {{-3000000,-3000000},{3000000,-3000000},{3000000,3000000},{-3000000,3000000}};
    r.side_in = 0;
    for (int d : {0,2,4,6}) {
        r.direction = d;
        REQUIRE(plan_staggered_crossover(r));
        CHECK(plan_staggered_crossover(r)->side_out == 1);
    }
}

RepairBoard chain_board() {
    // 0--1--2 is open. Net 10 owns 1 and needs 5 instead.
    // Net 20 owns 5 but can move to 8.
    return {{{0,0},{1,0},{2,0},{1,-1},{1,1},{5,0},{5,-1},{5,1},{6,0}},
            {{0,1},{1,2},{3,1},{1,4},{3,5},{5,4},{6,5},{5,7},{6,8},{8,7}},
            {{20,6,7,false,{6,5,7}},{30,0,2,false,{}},{10,3,4,false,{3,1,4}}}};
}

std::string digest(const RepairBoard& b) {
    std::string bytes;
    auto add = [&](auto v) { bytes += std::to_string(v) + ","; };
    for (auto s : b.sites) { add(s.x); add(s.y); add(s.fixed); }
    bytes += "|";
    for (auto [a,c] : b.links) { add(a); add(c); }
    for (const auto& n : b.nets) {
        bytes += "|";
        add(n.id); add(n.source); add(n.target); add(n.locked);
        for (int v : n.path) add(v);
    }
    return input_sha256(bytes);
}

TEST_CASE("852 counterfactual probes and complete ejection chain replay", "[cs][852]") {
    auto b = chain_board();
    const auto before = digest(b);
    const auto d = diagnose_opens(b).at(0);
    CHECK(d.verdict == DiagnosisVerdict::Witnessed);
    REQUIRE(d.probes.size() == 6);
    for (int i = 0; i < 6; ++i) {
        CHECK(static_cast<int>(d.probes[i].probe) == i);
        CHECK(d.probes[i].expansions > 0);
        CHECK(d.probes[i].closed == (i == 2 || i == 3 || i == 5));
    }
    CHECK(d.probes[2].removed == std::vector<int>{10});
    CHECK(d.probes[4].removed == std::vector<int>{20});
    CHECK(d.joint_trials > 0);
    // Without 8, restoring net 20 would require ejecting the restored
    // net 10 again. Protect it even with spare depth and a third movable net.
    auto loop = b;
    loop.sites[8].fixed = true;
    loop.sites.insert(loop.sites.end(), {{8,0},{9,0},{10,0}});
    loop.links.insert(loop.links.end(), {{9,10},{10,11}});
    loop.nets.push_back({40,9,11,false,{9,10,11}});
    const auto prevented = diagnose_opens(loop).at(0);
    CHECK(prevented.cycles_prevented >= 3);
    CHECK_FALSE(prevented.witness);
    CHECK(prevented.work < 1000);
    CHECK(d.chain_trials > 0);
    CHECK(d.cycles_prevented > 0);
    REQUIRE(d.witness);
    auto proof = *d.witness;
    CHECK(proof.witnessed_upper_bound);
    CHECK(proof.first_successful_depth == 2);
    CHECK(proof.restored == std::vector<int>{10,20});
    CHECK(replay_repair_witness(b,proof));
    REQUIRE(proof.replacements.size() == 3);
    CHECK(proof.replacements[0].path == std::vector<int>{0,1,2});
    CHECK(proof.replacements[1].path == std::vector<int>{3,5,4});
    CHECK(proof.replacements[2].path == std::vector<int>{6,8,7});
    proof.replacements[2].path = {6,5,7};
    CHECK_FALSE(replay_repair_witness(b,proof));
    proof.replacements[2].path = {6,7};
    CHECK_FALSE(replay_repair_witness(b,proof));
    proof.replacements[2].path = {6,8};
    CHECK_FALSE(replay_repair_witness(b,proof));
    proof.replacements[2].path.clear();
    CHECK_FALSE(replay_repair_witness(b,proof));
    proof.replacements.pop_back();
    CHECK_FALSE(replay_repair_witness(b,proof));
    proof = *d.witness;
    proof.replacements[1].source = 9;
    CHECK_FALSE(replay_repair_witness(b,proof));
    CHECK(digest(b) == before);
    std::reverse(b.links.begin(),b.links.end());
    std::reverse(b.nets.begin(),b.nets.end());
    const auto again = diagnose_opens(b).at(0);
    CHECK(again.work == d.work);
    CHECK(again.expansions == d.expansions);
    CHECK(again.witness == d.witness);
    CHECK(diagnose_opens(b,{1,1}).at(0).verdict == DiagnosisVerdict::NoWitnessWithinDepth);
}

TEST_CASE("852 bounded diagnostics distinguish enclosure, locks and exhaustion", "[cs][852]") {
    auto b = chain_board();
    b.nets[0].locked = b.nets[2].locked = true;
    auto d = diagnose_opens(b).at(0);
    CHECK(d.verdict == DiagnosisVerdict::NoWitnessWithinDepth);
    CHECK(d.probes[1].closed);
    CHECK(d.probes[1].removed == std::vector<int>{10,20});
    CHECK_FALSE(d.probes[3].closed);
    CHECK_FALSE(d.witness);
    b = chain_board();
    b.nets.erase(b.nets.begin());
    d = diagnose_opens(b).at(0);
    REQUIRE(d.witness);
    CHECK(d.witness->first_successful_depth == 1);
    CHECK(replay_repair_witness(b,*d.witness));
    const auto required = d.work;
    for (std::uint64_t budget = 0; budget < required; ++budget) {
        auto short_run = diagnose_opens(b,{1,3,budget}).at(0);
        CHECK(short_run.verdict == DiagnosisVerdict::InconclusiveBudgetExhausted);
        CHECK(short_run.work == budget);
        CHECK_FALSE(short_run.witness);
    }
    b.nets.pop_back();
    d = diagnose_opens(b,{1,0,4}).at(0);
    REQUIRE(d.witness);
    CHECK(d.probes.front().closed);
    CHECK(d.witness->first_successful_depth == 0);
    CHECK(replay_repair_witness(b,*d.witness));
    CHECK(diagnose_opens(b,{1,0,3}).at(0).verdict == DiagnosisVerdict::InconclusiveBudgetExhausted);
    b.sites[1].fixed = true;
    d = diagnose_opens(b).at(0);
    CHECK(d.verdict == DiagnosisVerdict::FixedEnclosure);
    CHECK_FALSE(d.probes.back().closed);
    b.nets.push_back({5,6,7,false,{}});
    const auto many = diagnose_opens(b);
    REQUIRE(many.size() == 2);
    CHECK(many[0].open_id == 5);
    CHECK(many[1].open_id == 30);
    CHECK_THROWS_AS(diagnose_opens(b,{-1,1}),std::invalid_argument);
    b.nets.push_back(b.nets.front());
    CHECK_THROWS_AS(diagnose_opens(b),std::invalid_argument);
    b.links.emplace_back(4,99);
    CHECK_THROWS_AS(diagnose_opens(b),std::invalid_argument);
    b = chain_board();
    b.sites[1].fixed = true;
    CHECK_THROWS_AS(diagnose_opens(b),std::invalid_argument);
}

TEST_CASE("852 joint reroute can place an incumbent before the open", "[cs][852]") {
    // Open's shortest path 0-5-1-2 consumes both alternatives for net 10.
    // In a joint lift net 10 chooses 1 first, forcing 0-5-6-7-2.
    RepairBoard b{{{0,0},{1,1},{2,0},{1,0},{2,2},{0,1},{0,2},{1,2}},
                  {{0,5},{5,1},{1,2},{3,5},{5,4},{3,1},{1,4},{5,6},{6,7},{7,2}},
                  {{10,3,4,false,{3,5,4}},{20,0,2,false,{}}}};
    const auto d = diagnose_opens(b).at(0);
    REQUIRE(d.witness);
    CHECK(d.joint_trials == 1);
    CHECK(replay_repair_witness(b,*d.witness));
    b.sites[6].fixed = true;
    const auto cycle = diagnose_opens(b).at(0);
    CHECK_FALSE(cycle.witness);
    CHECK(cycle.cycles_prevented == 1);
    CHECK(cycle.verdict == DiagnosisVerdict::NoWitnessWithinDepth);
}

// Uniform octile lattice with unit diagonal cost. Chebyshev is consistent.
// Measure the unguarded control, including its actual final expansion.
std::uint64_t strict_expansions(const SearchLattice& g, int source, int target,
                                SearchMemoryBudget* memory = nullptr, std::uint64_t control = 0) {
    using Entry = std::tuple<int,int,int>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<>> queue;
    std::vector<int> best(g.cells.size(),1000000000);
    best[source] = 0;
    queue.emplace(0,source,0);
    std::uint64_t expansions = 0;
    while (!queue.empty()) {
        auto [f,v,cost] = queue.top();
        queue.pop();
        if (best[v] != cost) continue;
        ++expansions;
        if (v == target) break;
        if (memory && check_two_sided_reachability(g,std::array{source},std::array{target},
                       *memory,expansions,100000,control) == Reachability::Disconnected) break;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int col = v % g.width + dx, row = v / g.width + dy;
                if (col < 0 || col >= g.width || row < 0 || row >= g.height) continue;
                const int next = row*g.width + col;
                if (g.cells[next].blocked || best[next] <= cost+1) continue;
                best[next] = cost+1;
                const int h = std::max(std::abs(col-target%g.width),std::abs(row-target/g.width));
                queue.emplace(cost+1+h,next,cost+1);
            }
        }
    }
    return expansions;
}

TEST_CASE("853 crowded target and strict expansion trigger", "[cs][853]") {
    SearchLattice g(400,350,1);
    const int goal = 200 + 175*g.width;
    for (int offset : {-401,-400,-399,-1,1,399,400,401}) g.cells[goal + offset].blocked = true;
    const std::array a{0}, b{goal};
    const auto pick = choose_search_direction(g,a,b,1);
    CHECK(pick.reverse);
    CHECK(pick.source_score == 0);
    CHECK(pick.target_score == 8);
    CHECK_FALSE(choose_search_direction(g,b,a,1).reverse);
    const auto control = strict_expansions(g,0,goal);
    CHECK(control == g.cells.size()-9);
    CHECK(strict_expansions(g,pick.reverse ? goal : 0,pick.reverse ? 0 : goal) == 1);
    SearchMemoryBudget mem(g.cells.size()*sizeof(GuardSearchState));
    REQUIRE(mem.allocate(g,{0,0,399,349},a,b));
    CHECK(strict_expansions(g,0,goal,&mem,control) == 100000);
    CHECK(mem.profile.expansions_saved == control - 100000);
    CHECK(mem.profile.reachability_aborts == 1);
    CHECK(mem.profile.bfs_expansions == 2);
    CHECK(check_two_sided_reachability(g,a,b,mem,100001) == Reachability::Skipped);
    CHECK(mem.profile.reachability_aborts == 1);
    g.cells[1].congestion = 8;
    CHECK(choose_search_direction(g,b,std::array{0,0},1).reverse);
    CHECK(choose_search_direction(g,b,std::array{0,1},1).target_score == 8);
    CHECK_THROWS_AS(choose_search_direction(g,a,b,-1),std::invalid_argument);
    CHECK_THROWS_AS(choose_search_direction(g,a,std::array{-1},1),std::invalid_argument);
    CHECK_THROWS_AS(SearchLattice(100000,100000,3),std::invalid_argument);
}

TEST_CASE("853 alternating frontiers follow a winding corridor and blind jump", "[cs][853]") {
    SearchLattice g(121,101,3);
    const int plane = g.width*g.height;
    for (auto& c : g.cells) c.blocked = true;
    for (int row = 0; row < g.height; row += 2) {
        for (int col = 0; col < g.width; ++col) g.cells[row*g.width + col].blocked = false;
        if (row+1 < g.height) g.cells[(row+1)*g.width + (row%4 ? 0 : g.width-1)].blocked = false;
    }
    g.cells[3*plane-1].blocked = false;
    g.add_link(plane-1,3*plane-1);
    const std::array a{0,1};
    const std::array b{3*plane-1};
    SearchMemoryBudget m(2'000'000);
    const SearchWindow bounds{0,0,120,100};
    REQUIRE(m.allocate(g,bounds,a,b));
    CHECK(check_two_sided_reachability(g,a,b,m,2,3) == Reachability::Skipped);
    CHECK(check_two_sided_reachability(g,a,b,m,3,3) == Reachability::Connected);
    CHECK(m.profile.bfs_expansions > 5000);
    CHECK(m.profile.reachability_aborts == 0);
    g.cells[51*g.width].blocked = true;
    REQUIRE(m.allocate(g,bounds,a,b));
    CHECK(check_two_sided_reachability(g,a,b,m,3,3) == Reachability::Disconnected);
    CHECK(m.profile.expansions_saved == 0);
    REQUIRE(m.allocate(g,bounds,a,a));
    CHECK(check_two_sided_reachability(g,a,a,m,3,3) == Reachability::Connected);
    SearchLattice line(2,1,1);
    line.cells[0].forbidden = 1;
    const std::array left{0}, right{1};
    REQUIRE(m.allocate(line,{0,0,1,0},left,right));
    CHECK(check_two_sided_reachability(line,left,right,m,1,1) == Reachability::Connected);
    line.cells[1].forbidden = 16;
    REQUIRE(m.allocate(line,{0,0,1,0},left,right));
    CHECK(check_two_sided_reachability(line,left,right,m,1,1) == Reachability::Disconnected);
}

TEST_CASE("853 exact capacity boundaries, clipped windows, stable profile", "[cs][853]") {
    SearchLattice g(10,10,1);
    const std::array a{44}, b{55};
    const SearchWindow window{0,0,9,9};
    constexpr auto bytes = sizeof(GuardSearchState);
    for (auto [slots,stage,used] : std::array<std::tuple<int,MemoryStage,int>,8>{{
            {800,MemoryStage::Full8Dir,800}, {799,MemoryStage::Compact4Dir,400},
            {400,MemoryStage::Compact4Dir,400}, {399,MemoryStage::Undirected,100},
            {100,MemoryStage::Undirected,100}, {99,MemoryStage::WindowBounded,64},
            {4,MemoryStage::WindowBounded,4}, {3,MemoryStage::RefusedOverBudget,0}}}) {
        SearchMemoryBudget m(slots*bytes);
        CHECK(m.allocate(g,window,a,b) == (used > 0));
        CHECK(m.profile.stage == stage);
        CHECK(m.profile.peak_bytes == used*bytes);
        CHECK(m.profile.peak_bytes <= m.max_search_bytes);
        if (!used) {
            CHECK_FALSE(m.states);
            CHECK(check_two_sided_reachability(g,a,b,m,1,1) == Reachability::Skipped);
        } else {
            CHECK(m.index(g,m.window.bottom*10 + m.window.right,7) == used-1);
            CHECK(m.index(g,44,0) == m.index(g,44,4) - (slots >= 800 ? 4 : 0));
            CHECK(check_two_sided_reachability(g,a,b,m,1,1) == Reachability::Connected);
        }
    }
    SearchMemoryBudget tiny(4*bytes);
    CHECK_FALSE(tiny.allocate(g,window,{},b));
    CHECK_FALSE(tiny.allocate(g,{0,0,4,4},a,b));
    REQUIRE(tiny.allocate(g,window,a,b));
    CHECK(tiny.window == SearchWindow{4,4,5,5});
    CHECK_THROWS_AS(tiny.index(g,0,0),std::out_of_range);
    for (auto& cell : g.cells) cell.blocked = true;
    g.cells[44].blocked = g.cells[55].blocked = false;
    g.cells[44].forbidden = g.cells[55].forbidden = 255;
    const auto run = [&] {
        SearchMemoryBudget m(4*bytes);
        if (!m.allocate(g,window,a,b)) throw std::runtime_error("budget regression");
        check_two_sided_reachability(g,a,b,m,1,1,7);
        return m.profile.json();
    };
    CHECK(run() == std::string("{\"stage\":\"WindowBounded\",\"peak_bytes\":") + std::to_string(4*bytes) +
                   ",\"reachability_aborts\":1,\"expansions_saved\":6,\"bfs_expansions\":1}");
    for (int workers : {1,4,16}) parallel_check(workers,run);
}

TEST_CASE("853 two-sided result matches a flood on every 3 by 4 obstacle mask", "[cs][853]") {
    SearchLattice g(4,3,1);
    const std::array a{0}, b{11};
    SearchMemoryBudget m(12*sizeof(GuardSearchState));
    for (unsigned mask = 0; mask < 1024; ++mask) {
        for (int i = 1; i <= 10; ++i) g.cells[i].blocked = (mask & (1u << (i-1))) != 0;
        std::array<bool,12> seen{};
        seen[0] = true;
        // Repeated relaxation with a Chebyshev metric, no direction tables or queues.
        for (int pass = 0; pass < 12; ++pass) {
            for (int v = 0; v < 12; ++v) {
                if (!seen[v]) continue;
                for (int u = 0; u < 12; ++u) {
                    if (!g.cells[u].blocked && std::abs(u/4-v/4) <= 1 && std::abs(u%4-v%4) <= 1)
                        seen[u] = true;
                }
            }
        }
        CAPTURE(mask);
        REQUIRE(m.allocate(g,{0,0,3,2},a,b));
        const auto verdict = check_two_sided_reachability(g,a,b,m,1,1);
        CHECK(verdict == (seen[11] ? Reachability::Connected : Reachability::Disconnected));
        CHECK(m.profile.reachability_aborts == (seen[11] ? 0u : 1u));
    }
}
}  // namespace
