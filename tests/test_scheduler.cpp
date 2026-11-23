// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// The worker pool (src/scheduler.hpp, plan item 27 step 1) and the router on top of it.
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"
#include "scheduler.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {
const auto never = [] { return false; };

RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "pool", "pool.dsn");
    return os.str();
}

// Twelve independent short nets and one long one: batches of several nets form.
Board grid_board() {
    BoardSpec s;
    int k = 0;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            std::string a = "A" + std::to_string(k), b = "B" + std::to_string(k);
            s.comps.push_back({"TP1", a, 1500.0 + col * 4500, 1500.0 + row * 3000});
            s.comps.push_back({"TP1", b, 3500.0 + col * 4500, 2500.0 + row * 3000});
            s.nets.push_back({"N" + std::to_string(k), {a + "-1", b + "-1"}});
            ++k;
        }
    s.nets.push_back({"LONG", {"A0-1", "B11-1"}});
    return read_dsn(make_dsn(s));
}

// Dense random boards: nets cross, so negotiation, the endgame and repair all run.
Board dense_board(int seed) {
    std::mt19937 rng(static_cast<unsigned>(seed + 700));
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 1 + seed % 2;
    const int nnets = 10 + static_cast<int>(rng() % 6);
    int k = 0;
    for (int n = 0; n < nnets; ++n) {
        const int np = 2 + static_cast<int>(rng() % 2);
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
    int complete = 0;
    for (std::size_t n = 0; n < r.nets.size(); ++n)
        if (r.nets[n].complete() && r.nets[n].connections > 0) {
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
            ++complete;
        }
    CHECK(complete > 0);
}

struct PoolTotals {
    long long tasks = 0, stolen = 0, batched = 0;
    std::size_t workers_used = 0;
    double busy = 0;
};

PoolTotals pool_totals(const RouteResult& r) {
    PoolTotals t;
    for (const auto& p : r.phases) {
        t.tasks += p.pool_tasks;
        t.stolen += p.pool_stolen;
        t.batched += p.batched_nets;
        t.workers_used = std::max(t.workers_used, p.worker_busy_seconds.size());
        for (double s : p.worker_busy_seconds) t.busy += s;
    }
    return t;
}
}  // namespace

TEST_CASE("pool: every task runs exactly once, for any count and any number of workers", "[pool]") {
    for (std::size_t workers : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{8}}) {
        WorkerPool pool(workers);
        CHECK(pool.workers() == workers);
        CHECK(pool.threads_started() == 0);  // none until a run needs one
        long long total = 0;
        for (std::size_t count : {std::size_t{0}, std::size_t{1}, std::size_t{2}, std::size_t{7}, std::size_t{64}, std::size_t{1000}}) {
            for (auto deal : {WorkerPool::Deal::Spread, WorkerPool::Deal::FirstWorker}) {
                for (std::uint64_t shuffle : {std::uint64_t{0}, std::uint64_t{12345}}) {
                    std::vector<std::atomic<int>> ran(count);
                    std::atomic<bool> bad_worker{false};
                    pool.run(
                        count,
                        [&](std::size_t w, std::size_t k) {
                            if (w >= workers || k >= count) bad_worker = true;
                            ran[k].fetch_add(1);
                        },
                        never, deal, shuffle);
                    INFO("workers " << workers << " count " << count);
                    CHECK_FALSE(bad_worker.load());
                    bool once = true;
                    for (auto& n : ran) once = once && n.load() == 1;
                    CHECK(once);
                    total += static_cast<long long>(count);
                    CHECK(pool.tasks_run() == total);
                }
            }
        }
        // A thread is started for a worker the first time a run is big enough to use it, and never again.
        CHECK(pool.threads_started() == workers - 1);
        long long by_worker = 0;
        for (std::size_t w = 0; w < workers; ++w) {
            by_worker += pool.tasks_run(w);
            CHECK(pool.busy_seconds(w) >= 0.0);
        }
        CHECK(by_worker == total);
        CHECK(pool.tasks_stolen() <= total);
        if (workers == 1) CHECK(pool.tasks_stolen() == 0);
    }
    WorkerPool none(0);  // no such thing as no workers: the caller is one
    CHECK(none.workers() == 1);
}

TEST_CASE("pool: threads are started only for the workers a run can use", "[pool]") {
    WorkerPool pool(8);
    std::atomic<int> n{0};
    auto count_it = [&](std::size_t, std::size_t) { n.fetch_add(1); };
    pool.run(1, count_it, never);
    CHECK(pool.threads_started() == 0);  // one task: the caller runs it
    pool.run(2, count_it, never);
    CHECK(pool.threads_started() == 1);
    pool.run(3, count_it, never);
    CHECK(pool.threads_started() == 2);
    pool.run(2, count_it, never);
    CHECK(pool.threads_started() == 2);  // the same two again, not new ones
    pool.run(100, count_it, never);
    CHECK(pool.threads_started() == 7);
    CHECK(n.load() == 108);
}

TEST_CASE("pool: a worker alone runs its tasks in the order dealt; a shuffle changes the order and nothing else", "[pool]") {
    WorkerPool pool(1);
    std::vector<std::size_t> order;
    auto note = [&](std::size_t w, std::size_t k) {
        CHECK(w == 0);
        order.push_back(k);
    };
    std::vector<std::size_t> rising(20);
    std::iota(rising.begin(), rising.end(), std::size_t{0});
    pool.run(20, note, never);
    CHECK(order == rising);
    order.clear();
    pool.run(20, note, never, WorkerPool::Deal::FirstWorker);
    CHECK(order == rising);
    std::vector<std::size_t> first;
    for (std::uint64_t seed : {std::uint64_t{7}, std::uint64_t{7}, std::uint64_t{8}}) {
        order.clear();
        pool.run(20, note, never, WorkerPool::Deal::Spread, seed);
        CHECK(order != rising);
        std::vector<std::size_t> sorted = order;
        std::sort(sorted.begin(), sorted.end());
        CHECK(sorted == rising);  // a permutation
        if (first.empty())
            first = order;
        else if (seed == 7)
            CHECK(order == first);  // the same seed, the same order
        else
            CHECK(order != first);
    }
}

TEST_CASE("pool: a worker given all the tasks has some stolen", "[pool]") {
    WorkerPool pool(4);
    std::mutex m;
    std::condition_variable cv;
    bool other_ran = false;
    std::atomic<int> ran{0};
    // Worker 0 holds every task. Its first one waits until another worker has run one, which
    // that worker can only have stolen: no clock is waited for.
    pool.run(
        64,
        [&](std::size_t w, std::size_t) {
            ran.fetch_add(1);
            std::unique_lock<std::mutex> lock(m);
            if (w != 0) {
                other_ran = true;
                cv.notify_all();
            } else {
                cv.wait(lock, [&] { return other_ran; });
            }
        },
        never, WorkerPool::Deal::FirstWorker);
    CHECK(ran.load() == 64);
    CHECK(pool.tasks_stolen() >= 1);
    long long by_others = 0;
    for (std::size_t w = 1; w < pool.workers(); ++w) by_others += pool.tasks_run(w);
    CHECK(by_others == pool.tasks_stolen());  // the others had nothing of their own
    CHECK(pool.tasks_run(0) + by_others == 64);
}

TEST_CASE("pool: tasks dealt to four workers run on four threads at once", "[pool]") {
    WorkerPool pool(4);
    std::mutex m;
    std::condition_variable cv;
    std::set<std::size_t> inside;
    bool all_four = false;
    // Each of the first tasks waits until four different workers are inside a task at once.
    pool.run(
        8,
        [&](std::size_t w, std::size_t) {
            std::unique_lock<std::mutex> lock(m);
            inside.insert(w);
            if (inside.size() == 4) {
                all_four = true;
                cv.notify_all();
            }
            cv.wait(lock, [&] { return all_four; });
        },
        never);
    CHECK(inside.size() == 4);
    CHECK(pool.tasks_run() == 8);
}

TEST_CASE("pool: an exception in a task reaches the caller and stops the rest", "[pool]") {
    {
        WorkerPool pool(1);
        std::vector<std::size_t> ran;
        CHECK_THROWS_AS(pool.run(
                            10,
                            [&](std::size_t, std::size_t k) {
                                ran.push_back(k);
                                if (k == 3) throw std::runtime_error("task 3");
                            },
                            never),
                        std::runtime_error);
        CHECK(ran == std::vector<std::size_t>{0, 1, 2, 3});  // nothing after the one that threw
        // The pool is whole again: the next run has only its own tasks.
        ran.clear();
        pool.run(5, [&](std::size_t, std::size_t k) { ran.push_back(k); }, never);
        CHECK(ran == std::vector<std::size_t>{0, 1, 2, 3, 4});
    }
    for (int round = 0; round < 20; ++round) {
        WorkerPool pool(4);
        std::atomic<int> ran{0};
        bool caught = false;
        try {
            pool.run(
                400,
                [&](std::size_t, std::size_t k) {
                    ran.fetch_add(1);
                    if (k % 7 == 3) throw std::runtime_error("task " + std::to_string(k));
                },
                never);
        } catch (const std::runtime_error& e) {
            caught = true;
            CHECK(std::string(e.what()).rfind("task ", 0) == 0);  // one of them, whole
        }
        CHECK(caught);
        // Every worker stops at its next task: at most one more each after the first throw,
        // and the first throw is within the first seven tasks any worker meets.
        CHECK(ran.load() < 400);
        std::atomic<int> again{0};
        pool.run(50, [&](std::size_t, std::size_t) { again.fetch_add(1); }, never);
        CHECK(again.load() == 50);
    }
    // Something that is not a std::exception comes through as it is.
    WorkerPool pool(2);
    CHECK_THROWS_AS(pool.run(4, [&](std::size_t, std::size_t) { throw 42; }, never), int);
    // And so does one thrown by the stop test itself.
    CHECK_THROWS_AS(pool.run(4, [&](std::size_t, std::size_t) {}, []() -> bool { throw std::logic_error("stop"); }),
                    std::logic_error);
}

TEST_CASE("pool: a stop is seen before the next task, and the rest are dropped", "[pool]") {
    {
        WorkerPool pool(1);
        int ran = 0;
        pool.run(10, [&](std::size_t, std::size_t) { ++ran; }, [&] { return ran >= 4; });
        CHECK(ran == 4);
        CHECK(pool.tasks_run() == 4);  // a task that was not started is not counted
        int none = 0;
        pool.run(10, [&](std::size_t, std::size_t) { ++none; }, [] { return true; });
        CHECK(none == 0);
        // Nothing of a stopped run is left for the next.
        int next = 0;
        pool.run(3, [&](std::size_t, std::size_t) { ++next; }, never);
        CHECK(next == 3);
    }
    WorkerPool pool(4);
    std::atomic<int> ran{0};
    pool.run(1000, [&](std::size_t, std::size_t) { ran.fetch_add(1); }, [&] { return ran.load() >= 100; });
    CHECK(ran.load() >= 100);
    CHECK(ran.load() < 100 + 4);  // each worker can have passed the test once before the count got there
    std::atomic<int> next{0};
    pool.run(40, [&](std::size_t, std::size_t) { next.fetch_add(1); }, never);
    CHECK(next.load() == 40);
}

TEST_CASE("pool: many short runs one after another lose and repeat nothing", "[pool]") {
    // run_batch's use: thousands of runs of two or three tasks, with the caller busy in between.
    WorkerPool pool(3);
    long long sum = 0, want = 0;
    std::mutex m;
    for (int run = 0; run < 3000; ++run) {
        const std::size_t count = 1 + static_cast<std::size_t>(run % 4);
        pool.run(
            count,
            [&](std::size_t, std::size_t k) {
                std::lock_guard<std::mutex> lock(m);
                sum += static_cast<long long>(k) + 1;
            },
            never);
        want += static_cast<long long>(count * (count + 1) / 2);
    }
    CHECK(sum == want);
    CHECK(pool.threads_started() == 2);
}

TEST_CASE("router: the same session at 1 and N threads, and whoever routes which net", "[router][pool]") {
    // Step 1 of plan item 27 may not move a route. Dense boards and the grid of independent
    // nets, at 1, 2 and 8 threads, and with every batch dealt to the routing thread in a
    // shuffled order so that the other workers route only what they steal.
    std::vector<Board> boards;
    boards.push_back(grid_board());
    for (int seed = 0; seed < 4; ++seed) boards.push_back(dense_board(seed));
    long long stolen = 0;
    std::size_t most_workers = 0;
    for (std::size_t i = 0; i < boards.size(); ++i) {
        const Board& b = boards[i];
        RouterOptions o = opts();
        o.threads = 1;
        const RouteResult one = route_board(b, o);
        const std::string want = session(b, one);
        check_sound(b, one);  // and so is every run below, whose session is this one's
        const PoolTotals t1 = pool_totals(one);
        CHECK(t1.stolen == 0);
        CHECK(t1.workers_used <= 1);
        CHECK(t1.tasks == t1.batched);  // every net of every batch went through the pool
        for (int threads : {2, 8}) {
            for (unsigned long long shuffle : {0ull, 1ull, 99ull}) {
                o.threads = threads;
                o.pool_shuffle = shuffle;
                const RouteResult r = route_board(b, o);
                INFO("board " << i << " threads " << threads << " shuffle " << shuffle);
                CHECK(session(b, r) == want);
                CHECK(r.expansions == one.expansions);
                CHECK(r.searches == one.searches);
                CHECK(r.connections_routed == one.connections_routed);
                const PoolTotals t = pool_totals(r);
                CHECK(t.tasks == t1.tasks);  // the count of nets routed does not depend on the threads
                CHECK(t.stolen <= t.tasks);
                CHECK(t.workers_used <= static_cast<std::size_t>(threads));
                CHECK(t.busy > 0.0);
                stolen += t.stolen;
                most_workers = std::max(most_workers, t.workers_used);
            }
        }
    }
    CHECK(stolen > 0);        // the shuffled runs did hand nets to other workers
    CHECK(most_workers > 1);  // and more than one worker routed
}

TEST_CASE("router: a net that fails in its clip is rerouted alone, whichever worker had it", "[router][pool]") {
    // As "a batched net that must leave its window is rerouted alone" (test_router.cpp): AB is
    // walled off inside its window, so its worker gives it up and the routing thread routes it
    // alone after the batch.
    BoardSpec s;
    s.w = 60000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 2000}, {"TP1", "B", 15000, 2000}, {"TP1", "C", 40000, 2000}, {"TP1", "D", 50000, 2000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 16000 9500 16000))\n";
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.threads = 1;
    const RouteResult one = route_board(b, o);
    const std::string want = session(b, one);
    CHECK(one.connections_routed == 2);
    check_sound(b, one);
    for (unsigned long long shuffle : {0ull, 1ull, 2ull, 3ull, 4ull, 5ull}) {
        o.threads = 2;
        o.pool_shuffle = shuffle;
        const RouteResult r = route_board(b, o);
        INFO("shuffle " << shuffle);
        CHECK(session(b, r) == want);
        int solo = 0;
        long long tasks = 0;
        for (const auto& p : r.phases) {
            solo += p.solo_reroutes;
            tasks += p.pool_tasks;
        }
        CHECK(solo >= 1);
        CHECK(tasks >= 2);
    }
}

TEST_CASE("router: a cancel during a batch is seen by the pool's workers", "[router][pool]") {
    const Board b = grid_board();
    RouterOptions o = opts();
    o.threads = 4;
    o.cancel_poll_ms = 0;  // every poll asks: nothing here waits for the clock
    std::atomic<int> polls{0};
    o.cancel = [&] { return polls.fetch_add(1) >= 3; };  // polled from the workers too
    const RouteResult r = route_board(b, o);
    CHECK(r.stopped_early);
    CHECK(polls.load() > 3);  // it went on being asked, and went on being told
    // And nothing is left of that run in a later one.
    RouterOptions plain = opts();
    plain.threads = 4;
    const RouteResult full = route_board(b, plain);
    CHECK_FALSE(full.stopped_early);
    CHECK(full.connections_routed > r.connections_routed);
    check_sound(b, full);
    CHECK(verify_routes(b, r, opts()).empty());  // what a cancelled run keeps is clean too
    plain.threads = 1;
    CHECK(route_board(b, plain).connections_routed == full.connections_routed);
}

TEST_CASE("router: the report's pool figures add up", "[router][pool][profile]") {
    const Board b = grid_board();
    RouterOptions o = opts();
    o.threads = 4;
    const RouteResult r = route_board(b, o);
    bool saw_negotiation = false;
    for (const auto& p : r.phases) {
        INFO(p.name);
        CHECK(p.pool_stolen >= 0);
        CHECK(p.pool_stolen <= p.pool_tasks);
        CHECK(p.worker_busy_seconds.size() <= 4);
        for (double s : p.worker_busy_seconds) CHECK(s >= 0.0);
        if (p.name.rfind("negotiate ", 0) == 0) {
            saw_negotiation = true;
            CHECK(p.pool_tasks == p.batched_nets);
        } else {
            // Only negotiation routes in batches; every other phase is the routing thread's.
            CHECK(p.pool_tasks == 0);
            CHECK(p.worker_busy_seconds.empty());
        }
    }
    CHECK(saw_negotiation);
}

TEST_CASE("router: profile_nets lists every net of every pass, the same for any thread count", "[router][pool][profile]") {
    // Plan item 27, step 2: the measurement tools/ready_set.py reads.
    std::vector<Board> boards;
    boards.push_back(grid_board());
    for (int seed = 0; seed < 4; ++seed) boards.push_back(dense_board(seed));
    bool shared_a_batch = false, saw_route = false, saw_old_route = false;
    for (std::size_t i = 0; i < boards.size(); ++i) {
        const Board& b = boards[i];
        INFO("board " << i);
        RouterOptions o = opts();
        o.threads = 1;
        const RouteResult plain = route_board(b, o);
        for (const auto& p : plain.phases) CHECK(p.nets.empty());  // off unless asked for
        o.profile_nets = true;
        const RouteResult one = route_board(b, o);
        CHECK(session(b, one) == session(b, plain));  // it changes no route
        CHECK(one.expansions == plain.expansions);
        o.threads = 4;
        const RouteResult four = route_board(b, o);
        REQUIRE(four.phases.size() == one.phases.size());
        for (std::size_t pi = 0; pi < one.phases.size(); ++pi) {
            const PhaseProfile& p = one.phases[pi];
            const PhaseProfile& q = four.phases[pi];
            INFO(p.name);
            if (p.name.rfind("negotiate ", 0) != 0) {
                CHECK(p.nets.empty());
                continue;
            }
            REQUIRE(static_cast<int>(p.nets.size()) == p.batched_nets);
            REQUIRE(q.nets.size() == p.nets.size());
            long long work = 0;
            int solo = 0;
            std::set<int> orders, nets;
            for (std::size_t k = 0; k < p.nets.size(); ++k) {
                const NetTask& t = p.nets[k];
                const NetTask& u = q.nets[k];
                // The same at four threads, field for field.
                CHECK(t.order == u.order);
                CHECK(t.net == u.net);
                CHECK(t.batch == u.batch);
                CHECK(t.expansions == u.expansions);
                CHECK(t.solo_expansions == u.solo_expansions);
                CHECK(t.solo == u.solo);
                CHECK(t.inside == u.inside);
                CHECK(t.complete == u.complete);
                for (int c = 0; c < 4; ++c) CHECK(t.window[c] == u.window[c]);
                for (int c = 0; c < 4; ++c) {
                    CHECK(t.read[c] == u.read[c]);
                    CHECK(t.route_old[c] == u.route_old[c]);
                    CHECK(t.route_new[c] == u.route_new[c]);
                }
                // What it read and what its route holds are boxes inside the grid, and a net
                // that was routed has a route that lies in what its searches could read.
                for (const int* bx : {t.read, t.route_old, t.route_new}) {
                    if (bx[2] < bx[0]) continue;  // empty: nothing searched, or no route
                    CHECK(bx[0] >= 0);
                    CHECK(bx[1] >= 0);
                    CHECK(bx[2] < one.grid_nx);
                    CHECK(bx[3] < one.grid_ny);
                    CHECK(bx[1] <= bx[3]);
                }
                if (pi > 0 && p.name == "negotiate 1") CHECK(t.route_old[2] < t.route_old[0]);  // no route before the first pass
                if (t.complete && t.expansions > 0) {
                    CHECK(t.route_new[2] >= t.route_new[0]);
                    saw_route = true;
                }
                work += t.expansions + t.solo_expansions;
                solo += t.solo ? 1 : 0;
                orders.insert(t.order);
                nets.insert(t.net);
                CHECK(t.net >= 0);
                CHECK(t.net < static_cast<int>(b.nets.size()));
                CHECK(t.window[0] <= t.window[2]);
                CHECK(t.window[1] <= t.window[3]);
                CHECK(t.expansions >= 0);
                if (!t.solo) CHECK(t.solo_expansions == 0);
                if (t.solo) CHECK_FALSE(t.inside);
                if (k > 0) {
                    CHECK(t.batch >= p.nets[k - 1].batch);       // batch after batch
                    CHECK(t.batch <= p.nets[k - 1].batch + 1);   // and none left out
                    if (t.batch == p.nets[k - 1].batch) {
                        CHECK(t.order > p.nets[k - 1].order);    // in the pass's order inside a batch
                        shared_a_batch = true;
                    }
                }
                // Nets of one batch have windows that do not overlap: the router's own rule.
                for (std::size_t j = 0; j < k; ++j) {
                    const NetTask& e = p.nets[j];
                    if (e.batch != t.batch) continue;
                    const bool apart = t.window[2] < e.window[0] || t.window[0] > e.window[2] || t.window[3] < e.window[1] ||
                                       t.window[1] > e.window[3];
                    CHECK(apart);
                }
            }
            CHECK(orders.size() == p.nets.size());  // each place in the order once
            CHECK(nets.size() == p.nets.size());    // each net once a pass
            CHECK(*orders.begin() == 0);
            CHECK(*orders.rbegin() == static_cast<int>(p.nets.size()) - 1);
            CHECK(p.nets.back().batch == p.batches - 1);
            CHECK(solo == p.solo_reroutes);
            CHECK(work == p.expansions);  // a pass's expansions are its nets' and nothing else's
            if (p.name != "negotiate 1")
                for (const NetTask& t : p.nets) saw_old_route = saw_old_route || t.route_old[2] >= t.route_old[0];
        }
    }
    CHECK(shared_a_batch);
    CHECK(saw_route);
    CHECK(saw_old_route);  // a net rerouted in a later pass says where it was
}

TEST_CASE("router: profile_nets marks the net that left its window", "[router][pool][profile]") {
    BoardSpec s;
    s.w = 60000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 2000}, {"TP1", "B", 15000, 2000}, {"TP1", "C", 40000, 2000}, {"TP1", "D", 50000, 2000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 16000 9500 16000))\n";
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = opts();
    o.threads = 2;
    o.profile_nets = true;
    const RouteResult r = route_board(b, o);
    const PhaseProfile* p1 = nullptr;
    for (const auto& p : r.phases)
        if (p.name == "negotiate 1") p1 = &p;
    REQUIRE(p1);
    REQUIRE(p1->nets.size() == 2);
    int solo = 0;
    for (const NetTask& t : p1->nets) {
        INFO(b.nets[static_cast<std::size_t>(t.net)].name);
        CHECK(t.batch == 0);
        CHECK(t.complete);
        if (t.solo) {
            ++solo;
            CHECK(b.nets[static_cast<std::size_t>(t.net)].name == "AB");  // the walled-off one
            CHECK_FALSE(t.inside);
            CHECK(t.solo_expansions > 0);
        } else {
            CHECK(t.inside);
            CHECK(t.solo_expansions == 0);
        }
    }
    CHECK(solo == 1);
    // Routed alone in a batch of its own, the same net is found to leave its window: the
    // measurement the dependence rule needs for nets that were never clipped.
    o.batch_size = 1;
    const RouteResult seq = route_board(b, o);
    int outside = 0;
    for (const auto& p : seq.phases)
        for (const NetTask& t : p.nets) {
            CHECK_FALSE(t.solo);
            if (!t.inside) {
                ++outside;
                CHECK(b.nets[static_cast<std::size_t>(t.net)].name == "AB");
            }
        }
    CHECK(outside >= 1);
}

TEST_CASE("router: snapshot groups give one result for any thread count and whoever routes which net", "[router][pool][snapshot]") {
    // Plan item 12's experiment (RouterOptions::snapshot_batch): nets taken several at a time
    // whatever their windows and routed side by side, unclipped, against the maps as they
    // stood. The routes may differ from the default's; they may not differ with the threads.
    std::vector<Board> boards;
    boards.push_back(grid_board());
    for (int seed = 0; seed < 2; ++seed) boards.push_back(dense_board(seed));
    int differs_from_default = 0;
    long long stolen = 0;
    for (std::size_t i = 0; i < boards.size(); ++i) {
        const Board& b = boards[i];
        RouterOptions d = opts();
        d.threads = 1;
        const RouteResult plain = route_board(b, d);
        const std::string plain_session = session(b, plain);
        for (int group : {4, 32}) {
            for (int halve : {0, 2}) {
                RouterOptions o = opts();
                o.snapshot_batch = group;
                o.snapshot_halve_every = halve;
                o.threads = 1;
                const RouteResult one = route_board(b, o);
                const std::string want = session(b, one);
                differs_from_default += want != plain_session ? 1 : 0;
                // Whatever the groups did, what is written is sound: no clearance violation,
                // and every net called complete is joined copper. The runs below write the
                // same session, so this holds for them.
                check_sound(b, one);
                for (int threads : {2, 8}) {
                    for (unsigned long long shuffle : {0ull, 5ull}) {
                        o.threads = threads;
                        o.pool_shuffle = shuffle;
                        const RouteResult r = route_board(b, o);
                        INFO("board " << i << " group " << group << " halve " << halve << " threads " << threads
                                      << " shuffle " << shuffle);
                        CHECK(session(b, r) == want);
                        CHECK(r.expansions == one.expansions);
                        CHECK(r.searches == one.searches);
                        CHECK(r.connections_routed == one.connections_routed);
                        REQUIRE(r.phases.size() == one.phases.size());
                        for (std::size_t p = 0; p < r.phases.size(); ++p) {
                            CHECK(r.phases[p].conflict_nets == one.phases[p].conflict_nets);
                            CHECK(r.phases[p].batches == one.phases[p].batches);
                            CHECK(r.phases[p].solo_reroutes == 0);  // nothing is clipped, so nothing fails in a clip
                            stolen += r.phases[p].pool_stolen;
                        }
                    }
                }
            }
        }
    }
    CHECK(differs_from_default > 0);  // the option does something
    CHECK(stolen > 0);
}

TEST_CASE("router: a snapshot group holds the next nets in order, and halves as asked", "[router][pool][snapshot]") {
    const Board b = dense_board(3);
    RouterOptions o = opts();
    o.threads = 1;
    o.profile_nets = true;
    o.max_iterations = 6;
    // Groups of one are the sequential run: the same routes as batches of one.
    RouterOptions seq = o;
    seq.batch_size = 1;
    o.snapshot_batch = 1;
    CHECK(session(b, route_board(b, o)) == session(b, route_board(b, seq)));
    for (int halve : {0, 1, 2}) {
        o.snapshot_batch = 4;
        o.snapshot_halve_every = halve;
        const RouteResult r = route_board(b, o);
        check_sound(b, r);
        int pass = 0;
        for (const auto& p : r.phases) {
            if (p.name.rfind("negotiate ", 0) != 0) {
                CHECK(p.conflict_nets == -1);  // only a negotiation pass counts them
                continue;
            }
            INFO(p.name << " halve " << halve);
            const int want_group = halve == 0 ? 4 : std::max(1, 4 >> (pass / halve));
            CHECK(p.conflict_nets >= 0);
            CHECK(p.conflict_nets <= static_cast<int>(p.nets.size()) + r.nets_to_route);
            // Every group but the last is full, and the nets are in the pass's order throughout.
            std::vector<int> size(static_cast<std::size_t>(p.batches), 0);
            for (std::size_t k = 0; k < p.nets.size(); ++k) {
                CHECK(p.nets[k].order == static_cast<int>(k));
                CHECK(p.nets[k].batch == static_cast<int>(k) / want_group);
                ++size[static_cast<std::size_t>(p.nets[k].batch)];
            }
            for (std::size_t g = 0; g + 1 < size.size(); ++g) CHECK(size[g] == want_group);
            ++pass;
        }
        CHECK(pass >= 2);
    }
    // Off by default, and the default's batches are still of disjoint windows.
    RouterOptions d = opts();
    CHECK(d.snapshot_batch == 0);
    CHECK(d.snapshot_halve_every == 0);
}

TEST_CASE("router: snapshot groups that keep contending nets apart", "[router][pool][snapshot]") {
    // RouterOptions::snapshot_apart: two nets share a group only if the boxes of the routes
    // they hold do not overlap. One result for any thread count; groups between the default's
    // (disjoint windows) and the plain snapshot's (whatever comes next) in size.
    long long stolen = 0;
    int smaller_than_plain = 0, larger_than_default = 0;
    for (int seed = 0; seed < 3; ++seed) {
        const Board b = dense_board(seed);
        RouterOptions d = opts();
        d.threads = 1;
        d.profile_nets = true;
        const RouteResult plain_default = route_board(b, d);
        RouterOptions s = d;
        s.snapshot_batch = 32;
        const RouteResult plain_snapshot = route_board(b, s);
        for (int apart : {0, 6}) {
            RouterOptions o = s;
            o.snapshot_apart = apart;
            const RouteResult one = route_board(b, o);
            const std::string want = session(b, one);
            INFO("seed " << seed << " apart " << apart);
            check_sound(b, one);
            for (int threads : {2, 8}) {
                for (unsigned long long shuffle : {0ull, 3ull}) {
                    o.threads = threads;
                    o.pool_shuffle = shuffle;
                    const RouteResult r = route_board(b, o);
                    CHECK(session(b, r) == want);
                    CHECK(r.expansions == one.expansions);
                    for (const auto& p : r.phases) stolen += p.pool_stolen;
                }
            }
            // The first pass, where no net has a route yet: nets are kept apart by their pads'
            // boxes, so its groups are no bigger than the plain snapshot's and, the pads' boxes
            // being inside the windows, no smaller than the default's batches.
            const PhaseProfile* a = nullptr;
            const PhaseProfile* ps = nullptr;
            const PhaseProfile* pd = nullptr;
            for (const auto& p : one.phases)
                if (p.name == "negotiate 1") a = &p;
            for (const auto& p : plain_snapshot.phases)
                if (p.name == "negotiate 1") ps = &p;
            for (const auto& p : plain_default.phases)
                if (p.name == "negotiate 1") pd = &p;
            REQUIRE(a);
            REQUIRE(ps);
            REQUIRE(pd);
            CHECK(a->batches >= ps->batches);
            CHECK(a->batches <= pd->batches);
            smaller_than_plain += a->batches > ps->batches ? 1 : 0;
            larger_than_default += a->batches < pd->batches ? 1 : 0;
            // Inside a group no two nets' new routes... may still cross: that is what the next
            // pass settles. But every net was routed unclipped, so none was rerouted alone.
            for (const auto& p : one.phases) CHECK(p.solo_reroutes == 0);
        }
    }
    CHECK(stolen > 0);
    CHECK(smaller_than_plain > 0);
    CHECK(larger_than_default > 0);
    CHECK(opts().snapshot_apart == -1);  // off by default
}


namespace {
// The board of "a net that fails in its clip is rerouted alone": AB is walled off inside its
// window, so it is given up there and routed again alone, in the first pass.
Board walled_board() {
    BoardSpec s;
    s.w = 60000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 2000}, {"TP1", "B", 15000, 2000}, {"TP1", "C", 40000, 2000}, {"TP1", "D", 50000, 2000}};
    s.nets = {{"AB", {"A-1", "B-1"}}, {"CD", {"C-1", "D-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  9500 -100 10500 -100 10500 16000 9500 16000))\n";
    return read_dsn(make_dsn(s));
}

// A net of the second batch that is given up in its window after one of its connections has
// been routed there. ABE is walled off from E inside its window, A to B is not; M, the
// shortest net, is routed in the batch before, beside A and B, so the map under ABE's
// searches is not what it was at the start of the pass. CD shares ABE's batch (its window
// overlaps M2's, of the first batch), which is what clips ABE to its window.
Board deferred_board() {
    BoardSpec s;
    s.w = 60000;
    s.h = 20000;
    s.comps = {{"TP1", "A", 5000, 2000},  {"TP1", "B", 8000, 2000},   {"TP1", "E", 15000, 2000},  {"TP1", "C", 40000, 2000},
               {"TP1", "D", 50000, 2000}, {"TP1", "M1", 5500, 4500},  {"TP1", "M2", 7500, 4500},  {"TP1", "M3", 44000, 4500},
               {"TP1", "M4", 46000, 4500}};
    s.nets = {{"ABE", {"A-1", "B-1", "E-1"}}, {"CD", {"C-1", "D-1"}}, {"M", {"M1-1", "M2-1"}}, {"M2", {"M3-1", "M4-1"}}};
    s.extra_structure = "    (keepout \"\" (polygon signal 0  11500 -100 12500 -100 12500 16000 11500 16000))\n";
    return read_dsn(make_dsn(s));
}

// Everything in two runs' reports that does not depend on the clock or on who routed what.
void check_same_work(const RouteResult& a, const RouteResult& b) {
    CHECK(a.expansions == b.expansions);
    CHECK(a.searches == b.searches);
    CHECK(a.connections_routed == b.connections_routed);
    CHECK(a.iterations == b.iterations);
    // The table of search identities holds the same ones, added in the same order.
    CHECK(a.work.search_table_inserts == b.work.search_table_inserts);
    CHECK(a.work.search_table_drops == b.work.search_table_drops);
    CHECK(a.work.search_table_content_drops == b.work.search_table_content_drops);
    REQUIRE(a.phases.size() == b.phases.size());
    for (std::size_t i = 0; i < a.phases.size(); ++i) {
        const PhaseProfile& p = a.phases[i];
        const PhaseProfile& q = b.phases[i];
        INFO("phase " << p.name);
        CHECK(p.name == q.name);
        CHECK(p.expansions == q.expansions);
        CHECK(p.searches == q.searches);
        CHECK(p.coarse_expansions == q.coarse_expansions);
        CHECK(p.batches == q.batches);
        CHECK(p.batched_nets == q.batched_nets);
        CHECK(p.solo_reroutes == q.solo_reroutes);
        CHECK(p.parallel_expansions == q.parallel_expansions);
        CHECK(p.repeats == q.repeats);
        CHECK(p.conflict_nets == q.conflict_nets);
        REQUIRE(p.nets.size() == q.nets.size());
        for (std::size_t k = 0; k < p.nets.size(); ++k) {
            const NetTask& x = p.nets[k];
            const NetTask& y = q.nets[k];
            INFO("net task " << k);
            CHECK(x.order == y.order);
            CHECK(x.net == y.net);
            CHECK(x.batch == y.batch);
            CHECK(x.expansions == y.expansions);
            CHECK(x.solo_expansions == y.solo_expansions);
            CHECK(x.solo == y.solo);
            CHECK(x.inside == y.inside);
            CHECK(x.complete == y.complete);
            for (int c = 0; c < 4; ++c) {
                CHECK(x.window[c] == y.window[c]);
                CHECK(x.read[c] == y.read[c]);
                CHECK(x.route_old[c] == y.route_old[c]);
                CHECK(x.route_new[c] == y.route_new[c]);
            }
        }
    }
}

int at_once_nets(const RouteResult& r, const std::string& phase = std::string()) {
    int n = 0;
    for (const auto& p : r.phases)
        if (phase.empty() || p.name == phase) n += p.at_once_nets;
    return n;
}
}  // namespace

TEST_CASE("router: the first pass at once routes exactly what its batches route", "[router][pool][at-once]") {
    // Plan item 12, RouterOptions::first_pass_at_once. In the first pass sharing is free, so
    // routing all its nets in one run of the pool must give the session, the expansions and
    // every count of the report that the batches give: at 1, 2 and 8 threads, and with every
    // net dealt to the routing thread in a shuffled order so the others route what they steal.
    std::vector<Board> boards;
    boards.push_back(grid_board());
    for (int seed = 0; seed < 3; ++seed) boards.push_back(dense_board(seed));
    boards.push_back(walled_board());
    boards.push_back(deferred_board());
    long long stolen = 0;
    std::size_t most_workers = 0;
    int solo = 0, several = 0;
    for (std::size_t i = 0; i < boards.size(); ++i) {
        const Board& b = boards[i];
        RouterOptions base = opts();
        base.threads = 1;
        base.profile_nets = true;
        const RouteResult plain = route_board(b, base);
        const std::string want = session(b, plain);
        check_sound(b, plain);
        CHECK(at_once_nets(plain) == 0);  // off by default
        const std::pair<int, unsigned long long> runs[] = {{1, 0ull}, {2, 1ull}, {8, 0ull}, {8, 99ull}};
        {
            for (const auto& [threads, shuffle] : runs) {
                RouterOptions o = base;
                o.first_pass_at_once = true;
                o.threads = threads;
                o.pool_shuffle = shuffle;
                const RouteResult r = route_board(b, o);
                INFO("board " << i << " threads " << threads << " shuffle " << shuffle);
                CHECK(session(b, r) == want);
                check_same_work(plain, r);
                // Every net of the first pass, and of no other phase.
                CHECK(at_once_nets(r, "negotiate 1") == r.nets_to_route);
                CHECK(at_once_nets(r) == r.nets_to_route);
                const PoolTotals t = pool_totals(r);
                CHECK(t.tasks == t.batched);  // each net is still one task of the pool
                stolen += t.stolen;
                most_workers = std::max(most_workers, t.workers_used);
            }
        }
        for (const auto& p : plain.phases)
            if (p.name == "negotiate 1") {
                solo += p.solo_reroutes;
                several += p.batches < p.batched_nets ? 1 : 0;
            }
    }
    CHECK(stolen > 0);
    CHECK(most_workers > 1);
    CHECK(solo >= 1);     // a net that left its window in the first pass was among them
    CHECK(several >= 1);  // and so were batches of several nets, whose nets are clipped
}

TEST_CASE("router: the first pass at once counts a rerouted net's repeated searches as its batches do", "[router][pool][at-once]") {
    // Review of pull request 75. A search is "seen before" when the same search was asked
    // with the same maps under it. ABE is in the second batch, and M, of the first, lies under
    // its searches. With batches, ABE's search from A to B reads M's copper both in its window
    // and when ABE is routed again alone: a repeat. Routed at once, the first of the two runs
    // before M is stamped. The identities are therefore made after the pass's run, batch by
    // batch, from the maps the batches would have read, and the counts are the batches' own.
    const Board b = deferred_board();
    RouterOptions base = opts();
    base.threads = 1;
    base.profile_nets = true;
    const RouteResult plain = route_board(b, base);
    check_sound(b, plain);
    const PhaseProfile* first = nullptr;
    for (const auto& p : plain.phases)
        if (p.name == "negotiate 1") first = &p;
    REQUIRE(first);
    // The board is the case: a net of a later batch, of several connections, routed again
    // alone, with a search of its first routing found again in the second.
    CHECK(first->batches == 2);
    CHECK(first->solo_reroutes == 1);
    int solo_batch = -1, solo_net = -1;
    for (const auto& t : first->nets)
        if (t.solo) solo_batch = t.batch, solo_net = t.net;
    CHECK(solo_batch == 1);
    REQUIRE(solo_net >= 0);
    CHECK(plain.nets[static_cast<std::size_t>(solo_net)].connections == 2);
    CHECK(first->repeats.repeat_found >= 1);
    CHECK(first->repeats.content_repeat_found >= 1);
    CHECK(first->repeats.repeat_found_expansions > 0);
    for (const auto& [threads, shuffle] : {std::pair<int, unsigned long long>{1, 0ull}, {2, 5ull}, {8, 0ull}}) {
        RouterOptions o = base;
        o.first_pass_at_once = true;
        o.threads = threads;
        o.pool_shuffle = shuffle;
        const RouteResult r = route_board(b, o);
        INFO("threads " << threads << " shuffle " << shuffle);
        CHECK(session(b, r) == session(b, plain));
        check_same_work(plain, r);
        for (const auto& p : r.phases)
            if (p.name == "negotiate 1") CHECK(p.repeats == first->repeats);
    }
}

TEST_CASE("router: the first pass at once without the per-net profile, and with other options", "[router][pool][at-once]") {
    const Board b = dense_board(1);
    RouterOptions base = opts();
    base.threads = 2;
    // Without profile_nets (the ordinary run).
    {
        const RouteResult plain = route_board(b, base);
        RouterOptions o = base;
        o.first_pass_at_once = true;
        const RouteResult r = route_board(b, o);
        CHECK(session(b, r) == session(b, plain));
        check_same_work(plain, r);
        CHECK(at_once_nets(r) == r.nets_to_route);
        for (const auto& p : r.phases) CHECK(p.nets.empty());
    }
    // One net at a time (batch_size 1): every net is alone in its batch and so unclipped, at
    // once as well.
    {
        RouterOptions seq = base;
        seq.batch_size = 1;
        const RouteResult plain = route_board(b, seq);
        seq.first_pass_at_once = true;
        const RouteResult r = route_board(b, seq);
        CHECK(session(b, r) == session(b, plain));
        check_same_work(plain, r);
        CHECK(at_once_nets(r) == r.nets_to_route);
    }
    // Connection-level negotiation and the escape planner do not touch the first pass's rule.
    for (int which = 0; which < 2; ++which) {
        RouterOptions v = base;
        (which == 0 ? v.partial_negotiation : v.escape_planner) = true;
        const RouteResult plain = route_board(b, v);
        v.first_pass_at_once = true;
        const RouteResult r = route_board(b, v);
        INFO("variant " << which);
        CHECK(session(b, r) == session(b, plain));
        check_same_work(plain, r);
        CHECK(at_once_nets(r) == r.nets_to_route);
    }
    // The experiment's groups form their passes themselves: the option then does nothing.
    {
        RouterOptions snap = base;
        snap.snapshot_batch = 4;
        const RouteResult plain = route_board(b, snap);
        snap.first_pass_at_once = true;
        const RouteResult r = route_board(b, snap);
        CHECK(session(b, r) == session(b, plain));
        check_same_work(plain, r);
        CHECK(at_once_nets(r) == 0);
    }
    // Nor with the global router's corridors (plan item 11): the two have not been checked
    // together, so the pass is left to its batches.
    {
        RouterOptions g = base;
        g.global_route = true;
        g.global_min_cells = 1;
        const RouteResult plain = route_board(b, g);
        g.first_pass_at_once = true;
        const RouteResult r = route_board(b, g);
        CHECK(session(b, r) == session(b, plain));
        check_same_work(plain, r);
        CHECK(at_once_nets(r) == 0);
    }
    CHECK_FALSE(opts().first_pass_at_once);  // off by default
}

TEST_CASE("router: a cancel during the first pass at once", "[router][pool][at-once]") {
    // The pool asks before every net; once the answer is yes the rest are dropped, and a batch
    // none of whose nets was started is left out as the ordinary pass would not have formed it.
    const Board b = grid_board();
    for (int threads : {1, 4}) {
        RouterOptions o = opts();
        o.threads = threads;
        o.first_pass_at_once = true;
        o.profile_nets = true;
        o.cancel_poll_ms = 0;
        std::atomic<int> polls{0};
        o.cancel = [&] { return polls.fetch_add(1) >= 3; };
        const RouteResult r = route_board(b, o);
        INFO("threads " << threads);
        CHECK(r.stopped_early);
        CHECK(verify_routes(b, r, opts()).empty());
        RouterOptions full = opts();
        full.threads = threads;
        full.first_pass_at_once = true;
        const RouteResult all = route_board(b, full);
        CHECK_FALSE(all.stopped_early);
        CHECK(all.connections_routed > r.connections_routed);
        for (const auto& p : r.phases)
            if (p.name == "negotiate 1") {
                CHECK(p.batched_nets < all.nets_to_route);  // batches that were never started are not counted
                CHECK(static_cast<int>(p.nets.size()) == p.batched_nets);
            }
    }
}

TEST_CASE("router: a cancel that leaves a batch of the first pass at once partly routed", "[router][pool][at-once]") {
    // Review of pull request 75. The pool deals the pass's nets across its workers, and here
    // in a shuffled order, so the nets a cancel leaves out are not the last ones: a batch can
    // have some of its nets routed and some not. Only the routed ones are counted and
    // reported. One thread and a cancel that answers yes from its k-th asking on make the run
    // the same every time.
    const Board b = grid_board();
    RouterOptions full = opts();
    full.threads = 1;
    full.first_pass_at_once = true;
    full.profile_nets = true;
    full.pool_shuffle = 7;
    const RouteResult all = route_board(b, full);
    std::vector<int> batch_size;  // of the whole pass
    for (const auto& p : all.phases)
        if (p.name == "negotiate 1")
            for (const auto& t : p.nets) {
                if (static_cast<std::size_t>(t.batch) >= batch_size.size()) batch_size.resize(static_cast<std::size_t>(t.batch) + 1, 0);
                ++batch_size[static_cast<std::size_t>(t.batch)];
            }
    REQUIRE(batch_size.size() >= 2);
    int partly = 0, cut = 0;
    for (int threads : {1, 4})
        for (int k = 1; k <= 40; ++k) {
            RouterOptions o = full;
            o.threads = threads;
            o.cancel_poll_ms = 0;
            std::atomic<int> polls{0};
            o.cancel = [&] { return polls.fetch_add(1) >= k; };
            const RouteResult r = route_board(b, o);
            INFO("threads " << threads << " cancel at asking " << k);
            CHECK(r.stopped_early);
            CHECK(verify_routes(b, r, opts()).empty());
            for (const auto& p : r.phases) {
                if (p.name != "negotiate 1") continue;
                // The nets the pool started, and nothing else, whatever the thread count.
                const int ran = static_cast<int>(p.pool_tasks);
                CHECK(p.at_once_nets == ran);
                CHECK(p.batched_nets == ran);
                CHECK(static_cast<int>(p.nets.size()) == ran);
                if (threads != 1 || ran == 0 || ran == all.nets_to_route) continue;
                ++cut;
                std::vector<int> got(batch_size.size(), 0);
                for (const auto& t : p.nets) ++got[static_cast<std::size_t>(t.batch)];
                int batches = 0;
                for (std::size_t g = 0; g < got.size(); ++g) {
                    batches += got[g] > 0 ? 1 : 0;
                    partly += got[g] > 0 && got[g] < batch_size[g] ? 1 : 0;
                }
                CHECK(p.batches == batches);
            }
        }
    CHECK(cut > 0);     // the cancel fell inside the pass's run
    CHECK(partly > 0);  // and left a batch with only some of its nets routed
}

TEST_CASE("router: the scratch budget caps the workers and the result says how many there were", "[router][pool][at-once]") {
    // Plan item 12: RouterOptions::max_scratch_mb, not the thread count, limits the workers on
    // a large grid. RouteResult::workers reports the pool's size; no route depends on it.
    const Board b = grid_board();
    RouterOptions o = opts();
    o.threads = 8;
    o.first_pass_at_once = true;
    const RouteResult wide = route_board(b, o);
    CHECK(wide.workers == 8);  // 13 nets, batch size 32, room for all
    // Without the option no more workers than a batch holds nets. With it the first pass is
    // not held to its batches, so the batch size does not cap them (review of pull request
    // 75): batches of one, which leave every net unclipped, still have all 8 at work.
    o.batch_size = 3;
    CHECK(route_board(b, o).workers == 8);
    o.batch_size = 1;
    {
        const RouteResult one_at_once = route_board(b, o);
        CHECK(one_at_once.workers == 8);
        // The pass's nets went to the pool as tasks. (How many workers took one is a matter of
        // timing: on a small board one worker can finish them all before another wakes, and
        // the per-worker busy list then has one entry, as it did on Windows in CI.)
        long long tasks = 0;
        for (const auto& p : one_at_once.phases)
            if (p.name == "negotiate 1") tasks = static_cast<long long>(p.pool_tasks);
        CHECK(tasks > 1);
        RouterOptions seq = o;
        seq.first_pass_at_once = false;
        const RouteResult one = route_board(b, seq);
        CHECK(one.workers == 1);
        CHECK(session(b, one_at_once) == session(b, one));
        CHECK(one_at_once.expansions == one.expansions);
        seq.batch_size = 3;
        CHECK(route_board(b, seq).workers == 3);
    }
    o.batch_size = 32;
    o.threads = 1;
    CHECK(route_board(b, o).workers == 1);
    o.threads = 8;
    o.max_scratch_mb = 0.001;  // room for one context only
    const RouteResult tight = route_board(b, o);
    CHECK(tight.workers == 1);
    CHECK(session(b, tight) == session(b, wide));
    CHECK(tight.expansions == wide.expansions);
    // Between the two: the budget less the routing thread's reserve, over one context's size.
    int last = 1;
    bool grew = false;
    for (double mb : {2.0, 4.0, 8.0, 16.0, 64.0}) {
        o.max_scratch_mb = mb;
        const int w = route_board(b, o).workers;
        CHECK(w >= last);
        CHECK(w <= 8);
        grew = grew || (w > 1 && w < 8);
        last = w;
    }
    CHECK(last == 8);
    CHECK(grew);
}

namespace {
// Synthetic bus-like board (plan item 12): parallel bus wires that reverse pin order across a
// narrow 2-layer channel, forcing dense copper conflicts and vias during negotiation.
Board bus_board(int width = 8) {
    BoardSpec s;
    s.w = 24000;
    s.h = std::max(12000.0, 3000.0 + (width - 1) * 1100.0);
    s.layers = 2;
    for (int i = 0; i < width; ++i) {
        const std::string a = "L" + std::to_string(i);
        const std::string b = "R" + std::to_string(i);
        const double yl = 1500.0 + i * 1100.0;
        const double yr = 1500.0 + (width - 1 - i) * 1100.0;
        s.comps.push_back({"SMD1", a, 2500.0, yl});
        s.comps.push_back({"SMD1", b, 21500.0, yr});
        s.nets.push_back({"BUS" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    // Two vertical straps crossing every bus lane to create multi-way conflicts.
    s.comps.push_back({"SMD1", "T0", 10000.0, 1200.0});
    s.comps.push_back({"SMD1", "B0", 10000.0, s.h - 1200.0});
    s.comps.push_back({"SMD1", "T1", 14000.0, 1200.0});
    s.comps.push_back({"SMD1", "B1", 14000.0, s.h - 1200.0});
    s.nets.push_back({"CLK0", {"T0-1", "B0-1"}});
    s.nets.push_back({"CLK1", {"T1-1", "B1-1"}});
    return read_dsn(make_dsn(s));
}
}  // namespace

TEST_CASE("router: conflict-graph K-coloring is deterministic, sound and separates conflicts",
          "[router][pool][conflict-color]") {
    const Board bus = bus_board(8);
    const Board dense = dense_board(1);  // 2 layers with vias

    // Off by default: omitted conflict_color == -1 gives byte-identical session and work as
    // explicit -1 and leaves all conflict_graph counts at 0 with fallback == false.
    CHECK(opts().conflict_color == -1);
    {
        RouterOptions def_o = opts();
        def_o.profile_nets = true;
        const RouteResult def = route_board(bus, def_o);
        RouterOptions exp_o = def_o;
        exp_o.conflict_color = -1;
        const RouteResult exp_off = route_board(bus, exp_o);
        CHECK(session(bus, def) == session(bus, exp_off));
        check_same_work(def, exp_off);
        for (const auto& p : def.phases) {
            CHECK(p.conflict_graph_edges == 0);
            CHECK(p.conflict_graph_cut == 0);
            CHECK(p.conflict_graph_colors == 0);
            CHECK_FALSE(p.conflict_graph_fallback);
        }
    }

    // Modes 0 (exact DSATUR), 1 (full-pass control), 2, 3, 4 (bounded min-conflict K-coloring).
    for (int mode : {0, 1, 2, 3, 4}) {
        RouterOptions base = opts();
        base.conflict_color = mode;
        base.threads = 1;
        base.profile_nets = true;
        const RouteResult r1 = route_board(bus, base);
        INFO("bus mode=" << mode);
        check_sound(bus, r1);
        const std::string ses1 = session(bus, r1);

        long long max_edges = 0, max_cut = 0;
        int max_colors = 0;
        bool saw_pass1 = false;
        for (const auto& p : r1.phases) {
            if (p.name.rfind("negotiate ", 0) != 0) {
                CHECK(p.conflict_graph_edges == 0);
                CHECK(p.conflict_graph_cut == 0);
                CHECK(p.conflict_graph_colors == 0);
                continue;
            }
            CHECK(p.solo_reroutes == 0);
            CHECK(p.at_once_nets == 0);
            CHECK(p.conflict_graph_colors == p.batches);
            CHECK(p.conflict_graph_cut >= 0);
            CHECK(p.conflict_graph_cut <= p.conflict_graph_edges);
            if (p.name == "negotiate 1") {
                saw_pass1 = true;
                CHECK(p.batches == 1);
                CHECK(p.conflict_graph_colors == 1);
                CHECK(p.conflict_graph_edges == 0);
                CHECK(p.conflict_graph_cut == 0);
            } else {
                if (mode == 0) CHECK(p.conflict_graph_cut == p.conflict_graph_edges);
                if (mode == 1) {
                    CHECK(p.conflict_graph_colors == 1);
                    CHECK(p.conflict_graph_cut == 0);
                }
                if (mode >= 2) CHECK(p.conflict_graph_colors <= mode);
            }
            max_edges = std::max(max_edges, p.conflict_graph_edges);
            max_cut = std::max(max_cut, p.conflict_graph_cut);
            max_colors = std::max(max_colors, p.conflict_graph_colors);
            // --profile-nets records every net routed in the pass and sums to the pass's expansions.
            CHECK(static_cast<int>(p.nets.size()) == p.batched_nets);
            long long sum_exp = 0;
            for (const auto& t : p.nets) sum_exp += t.expansions;
            CHECK(sum_exp == p.expansions);
        }
        CHECK(saw_pass1);
        CHECK(max_edges > 0);
        if (mode == 0 || mode >= 2) CHECK(max_cut > 0);
        CHECK(max_colors >= 1);

        // Byte-identical session and identical work counts across threads and pool shuffles.
        for (int threads : {2, 8}) {
            for (unsigned long long sh : {0ull, 7ull, 99ull}) {
                RouterOptions o = base;
                o.threads = threads;
                o.pool_shuffle = sh;
                const RouteResult rn = route_board(bus, o);
                INFO("mode=" << mode << " threads=" << threads << " shuffle=" << sh);
                CHECK(session(bus, rn) == ses1);
                CHECK(rn.expansions == r1.expansions);
                CHECK(rn.searches == r1.searches);
                CHECK(rn.connections_routed == r1.connections_routed);
                REQUIRE(rn.phases.size() == r1.phases.size());
                for (std::size_t i = 0; i < r1.phases.size(); ++i) {
                    CHECK(rn.phases[i].conflict_nets == r1.phases[i].conflict_nets);
                    CHECK(rn.phases[i].conflict_graph_edges == r1.phases[i].conflict_graph_edges);
                    CHECK(rn.phases[i].conflict_graph_cut == r1.phases[i].conflict_graph_cut);
                    CHECK(rn.phases[i].conflict_graph_colors == r1.phases[i].conflict_graph_colors);
                }
            }
        }
    }

    // Exercise vias, partial_negotiation, big_partial, and first_pass_at_once precedence on dense_board.
    for (int mode : {0, 2}) {
        RouterOptions o1 = opts();
        o1.conflict_color = mode;
        o1.first_pass_at_once = true;  // conflict_color takes over pass 1; at_once_nets stays 0
        o1.partial_negotiation = (mode == 0);
        o1.convergence.big_partial = (mode == 2) ? 2 : 0;
        o1.threads = 1;
        const RouteResult r1 = route_board(dense, o1);
        check_sound(dense, r1);
        for (const auto& p : r1.phases) CHECK(p.at_once_nets == 0);

        RouterOptions o4 = o1;
        o4.threads = 4;
        o4.pool_shuffle = 13;
        const RouteResult r4 = route_board(dense, o4);
        CHECK(session(dense, r4) == session(dense, r1));
        CHECK(r4.expansions == r1.expansions);
    }

    // Deterministic cancellation during pass 2:
    // (a) Abort during graph construction (after = 1): zero pool tasks, zero batches, untouched
    //     pass-1 copper preserved, clean occupancy/conflict self-check.
    // (b) Strict partial multi-net color-0 batch cancellation for BOTH threads = 1 and
    //     threads = 4: find the exact single-threaded poll count where color 0 starts its first
    //     task (binary search over pass-2 polls), then verify 0 < pool_tasks < color0_size and
    //     batches == 1 with only started tasks counted in batched_nets / --profile-nets and
    //     unstarted nets restamped cleanly.
    {
        const Board bus10 = bus_board(10);
        RouterOptions ref_opt = opts();
        ref_opt.conflict_color = 2;
        ref_opt.threads = 1;
        ref_opt.profile_nets = true;
        ref_opt.pool_shuffle = 7;

        int total_p2_polls = 0;
        {
            RouterOptions count_opt = ref_opt;
            count_opt.cancel_poll_ms = 0;
            std::atomic<bool> in_p2{false};
            count_opt.progress = [&](const Progress& pr) {
                if (pr.phase == "negotiate" && pr.pass == 1) in_p2.store(true, std::memory_order_relaxed);
                else if (pr.phase == "negotiate" && pr.pass == 2) in_p2.store(false, std::memory_order_relaxed);
            };
            count_opt.cancel = [&]() {
                if (in_p2.load(std::memory_order_relaxed)) ++total_p2_polls;
                return false;
            };
            const RouteResult ref = route_board(bus10, count_opt);
            int pass2_planned = 0, pass2_c0 = 0;
            for (const auto& p : ref.phases) {
                if (p.name != "negotiate 2") continue;
                pass2_planned = p.batched_nets;
                for (const auto& t : p.nets)
                    if (t.batch == 0) ++pass2_c0;
            }
            REQUIRE(pass2_c0 >= 3);
            REQUIRE(pass2_planned > pass2_c0);
            REQUIRE(total_p2_polls >= 4);

            auto run_cancel = [&](int threads, int after, bool self_check) {
                RouterOptions oc = ref_opt;
                oc.threads = threads;
                oc.self_check = self_check;
                oc.cancel_poll_ms = 0;
                std::atomic<bool> armed{false};
                std::atomic<int> polls{0};
                oc.progress = [&](const Progress& pr) {
                    if (pr.phase == "negotiate" && pr.pass == 1) armed.store(true, std::memory_order_relaxed);
                };
                oc.cancel = [&]() {
                    if (!armed.load(std::memory_order_relaxed)) return false;
                    return polls.fetch_add(1, std::memory_order_relaxed) >= after;
                };
                return route_board(bus10, oc);
            };

            auto pass2_tasks = [](const RouteResult& r) {
                for (const auto& p : r.phases)
                    if (p.name == "negotiate 2") return static_cast<int>(p.pool_tasks);
                return 0;
            };

            // (a) Explicit cancellation during pass-2 graph construction (after = 1):
            for (int threads : {1, 4}) {
                const RouteResult rc = run_cancel(threads, 1, threads == 1);
                INFO("graph-build cancel threads=" << threads);
                CHECK(rc.stopped_early);
                CHECK(verify_routes(bus10, rc, opts()).empty());
                if (threads == 1) {
                    CHECK(rc.work.self_check.occupancy == 0);
                    CHECK(rc.work.self_check.conflict_counts == 0);
                }
                bool saw_p1 = false, saw_p2 = false;
                for (const auto& p : rc.phases) {
                    if (p.name == "negotiate 1") {
                        saw_p1 = true;
                        CHECK(p.batched_nets == rc.nets_to_route);
                    } else if (p.name == "negotiate 2") {
                        saw_p2 = true;
                        CHECK(p.pool_tasks == 0);
                        CHECK(p.batches == 0);
                        CHECK(p.batched_nets == 0);
                        CHECK(p.nets.empty());
                        CHECK(p.conflict_graph_edges == 0);
                        CHECK(p.conflict_graph_colors == 0);
                        CHECK_FALSE(p.conflict_graph_fallback);
                    }
                }
                CHECK(saw_p1);
                CHECK(saw_p2);
            }

            // (b) Binary search on threads = 1 to locate exact poll threshold where color 0 starts
            // its first worker task (single-threaded build+color precedes WorkerPool::run, so this
            // poll threshold is identical before dispatch across thread counts).
            int lo = 1, hi = total_p2_polls + 1;
            while (lo < hi) {
                const int mid = lo + (hi - lo) / 2;
                if (pass2_tasks(run_cancel(1, mid, false)) >= 1) hi = mid;
                else lo = mid + 1;
            }
            const int after_first = lo;
            REQUIRE(after_first > 1);
            REQUIRE(after_first <= total_p2_polls);

            for (int threads : {1, 4}) {
                int partial_color0_hits = 0;
                for (int delta : {0, 1, 2}) {
                    const int after = after_first + delta;
                    const RouteResult rc = run_cancel(threads, after, threads == 1);
                    INFO("partial-batch cancel threads=" << threads << " after=" << after);
                    CHECK(rc.stopped_early);
                    CHECK(verify_routes(bus10, rc, opts()).empty());
                    if (threads == 1) {
                        CHECK(rc.work.self_check.occupancy == 0);
                        CHECK(rc.work.self_check.conflict_counts == 0);
                    }
                    int kept_complete = 0;
                    for (std::size_t ni = 0; ni < rc.nets.size(); ++ni)
                        if (rc.nets[ni].complete() && rc.nets[ni].connections > 0) {
                            CHECK(krtest::copper_connected(bus10, rc, static_cast<int>(ni)));
                            ++kept_complete;
                        }
                    CHECK(kept_complete > 0);
                    for (const auto& p : rc.phases) {
                        if (p.name != "negotiate 2") continue;
                        const int ran = static_cast<int>(p.pool_tasks);
                        CHECK(p.batched_nets == ran);
                        CHECK(static_cast<int>(p.nets.size()) == ran);
                        long long sum_exp = 0;
                        for (const auto& t : p.nets) sum_exp += t.expansions;
                        CHECK(sum_exp == p.expansions);
                        if (ran > 0 && ran < pass2_c0) {
                            CHECK(p.batches == 1);
                            for (const auto& t : p.nets) CHECK(t.batch == 0);
                            ++partial_color0_hits;
                        }
                    }
                }
                INFO("threads=" << threads);
                CHECK(partial_color0_hits > 0);
            }
        }
    }
}

TEST_CASE("router: conflict-graph K-coloring handles nonempty free pass and zero-edge passes cleanly",
          "[router][pool][conflict-color]") {
    // Regression test for review finding on 3c583a0: nonempty first pass (pres_ == 0, zero edges)
    // must size/guard the conflict graph safely at K = 0, 1, 3 under sanitizers and keep maps
    // consistent (self_check = true).
    const Board g = grid_board();  // 13 nets, nonempty pass 1 with few/no conflicts
    for (int mode : {0, 1, 3}) {
        RouterOptions o1 = opts();
        o1.conflict_color = mode;
        o1.threads = 1;
        o1.self_check = true;
        const RouteResult r1 = route_board(g, o1);
        INFO("grid_board mode=" << mode);
        check_sound(g, r1);
        CHECK(r1.work.self_check.occupancy == 0);
        CHECK(r1.work.self_check.conflict_counts == 0);
        bool saw_pass1 = false;
        for (const auto& p : r1.phases) {
            if (p.name != "negotiate 1") continue;
            saw_pass1 = true;
            CHECK(p.batched_nets == r1.nets_to_route);
            CHECK(p.batches == 1);
            CHECK(p.conflict_graph_edges == 0);
            CHECK(p.conflict_graph_cut == 0);
            CHECK(p.conflict_graph_colors == 1);
        }
        CHECK(saw_pass1);

        RouterOptions o4 = o1;
        o4.threads = 4;
        o4.pool_shuffle = 11;
        o4.self_check = false;
        const RouteResult r4 = route_board(g, o4);
        CHECK(session(g, r4) == session(g, r1));
        CHECK(r4.expansions == r1.expansions);
    }
}

TEST_CASE("router: build_conflict_graph exact weights, long steps, layers, legal parallels and cancel",
          "[router][pool][conflict-color]") {
    // Direct unit tests of build_conflict_graph (review findings 1, 2, 6 on 3c583a0).
    const Board b = bus_board(6);
    RouterOptions o = opts();
    o.grid_um = 100.0;

    // 1. Long horizontal + diagonal segment matches authoritative unit-step footprint exactly.
    {
        const std::vector<std::array<int, 3>> sparse = {{0, 30, 30}, {0, 36, 30}, {0, 41, 35}};
        std::vector<std::array<int, 3>> unit;
        for (int x = 30; x <= 36; ++x) unit.push_back({0, x, 30});
        for (int d = 1; d <= 5; ++d) unit.push_back({0, 36 + d, 30 + d});
        std::vector<std::array<int, 3>> probe_line;
        for (int x = 31; x <= 42; ++x) probe_line.push_back({0, x, 32});
        const auto p_sparse = kr::grid_router::probe_conflict_graph(b, o, {sparse, probe_line});
        const auto p_unit = kr::grid_router::probe_conflict_graph(b, o, {unit, probe_line});
        CHECK_FALSE(p_sparse.aborted);
        CHECK(p_sparse.scratch_clean);
        CHECK(p_sparse.maps_unchanged);
        CHECK(p_sparse.edges == 1);
        CHECK(p_sparse.weighted_edges == p_unit.weighted_edges);
    }

    // The diagonal's entire bounding rectangle is visited, including points outside the stamp.
    // A stop inside that rectangle must unwind before moving on to the second net.
    {
        const std::vector<std::vector<std::array<int, 3>>> paths{
            {{0, 15, 15}, {0, 105, 105}}, {{1, 25, 25}}};
        const auto entire = kr::grid_router::probe_conflict_graph(b, o, paths);
        CHECK(entire.work_used >= 91 * 91);
        const auto stopped = kr::grid_router::probe_conflict_graph(b, o, paths, 2);
        CHECK(stopped.aborted);
        CHECK(stopped.work_used == 4096);
        CHECK(stopped.scratch_clean);
        CHECK(stopped.maps_unchanged);
    }

    // Six equal disks produce 414 cell/net records. The eighth cancellation poll falls
    // inside the deterministic sort, after six net-entry polls and the pre-sort poll.
    {
        const std::vector<std::vector<std::array<int, 3>>> disks(6, {{0, 40, 40}});
        const auto full = kr::grid_router::probe_conflict_graph(b, o, disks);
        REQUIRE(full.weighted_edges.size() == 15);
        for (const auto& edge : full.weighted_edges) CHECK(std::get<2>(edge) == 69);
        CHECK(full.work_used >= 414 * 9 + 69 * 15);  // nine merge passes and every overlapping pair
        const auto sorted = kr::grid_router::probe_conflict_graph(b, o, disks, 8);
        CHECK(sorted.aborted);
        CHECK(sorted.work_used == 4096);
        CHECK(sorted.weighted_edges.empty());
        CHECK(sorted.maps_unchanged);
        CHECK(sorted.scratch_clean);
    }

    // 2. Triple occupancy, multiple shared cells, duplicate visits within one net, layer
    // separation, and a via bridging layers.
    {
        // Net 0: layer 0 horizontal with duplicate backtrack (must not double-count shared cells).
        std::vector<std::array<int, 3>> n0 = {{0, 50, 40}, {0, 51, 40}, {0, 52, 40}, {0, 51, 40}, {0, 52, 40}};
        // Net 1: identical cells on layer 0 (overlaps Net 0 on every exact stamped cell).
        std::vector<std::array<int, 3>> n1 = {{0, 50, 40}, {0, 51, 40}, {0, 52, 40}};
        // Net 2: layer 0 crossing + via to layer 1 at (51, 40) -> triple occupancy on layer 0
        // and touches layer 1.
        std::vector<std::array<int, 3>> n2 = {{0, 51, 39}, {0, 51, 40}, {1, 51, 40}, {1, 51, 41}};
        // Net 3: layer 1 ONLY at (51, 41) -> shares with Net 2's layer-1 segment/via, NOT with
        // layer-0-only Net 0 or Net 1 (layer separation).
        std::vector<std::array<int, 3>> n3 = {{1, 51, 41}, {1, 52, 41}};
        const auto p = kr::grid_router::probe_conflict_graph(b, o, {n0, n1, n2, n3});
        const auto p_no_dup = kr::grid_router::probe_conflict_graph(b, o, {n1, n1, n2, n3});
        CHECK_FALSE(p.aborted);
        CHECK(p.scratch_clean);
        CHECK(p.maps_unchanged);
        // Expected edges: (0,1), (0,2), (1,2), (2,3) — NO (0,3) or (1,3)!
        CHECK(p.edges == 4);
        CHECK(p.weighted_edges == p_no_dup.weighted_edges);  // duplicate visits inside n0 deduplicated
        REQUIRE(p.weighted_edges.size() == 4);
        CHECK(std::get<0>(p.weighted_edges[0]) == 0);
        CHECK(std::get<1>(p.weighted_edges[0]) == 1);
        CHECK(std::get<2>(p.weighted_edges[0]) > 0);
        CHECK(std::get<0>(p.weighted_edges[1]) == 0);
        CHECK(std::get<1>(p.weighted_edges[1]) == 2);
        CHECK(std::get<2>(p.weighted_edges[1]) == std::get<2>(p.weighted_edges[2]));  // sym: n0 == n1 footprint
        CHECK(std::get<0>(p.weighted_edges[3]) == 2);
        CHECK(std::get<1>(p.weighted_edges[3]) == 3);
        CHECK(std::get<2>(p.weighted_edges[3]) > 0);

        // Cancel during build_conflict_graph (immediate and mid-scan): clean scratch, untouched maps.
        for (int after : {1, 2}) {
            const auto pc = kr::grid_router::probe_conflict_graph(b, o, {n0, n1, n2, n3}, after);
            CHECK(pc.aborted);
            CHECK_FALSE(pc.budget_exceeded);
            CHECK(pc.edges == 0);
            CHECK(pc.weighted_edges.empty());
            CHECK(pc.scratch_clean);
            CHECK(pc.maps_unchanged);
        }

        // Exact budget boundary tests (exact - 1, exact, exact + 1, and mid-footprint = 5)
        // against the independent 4-edge oracle: exceeding budget NEVER returns a partial graph.
        const long long exact_work = p.work_used;
        REQUIRE(exact_work > 10);
        for (long long b_small : {5LL, exact_work - 1}) {
            RouterOptions ob = o;
            ob.conflict_graph_budget = b_small;
            const auto pb = kr::grid_router::probe_conflict_graph(b, ob, {n0, n1, n2, n3});
            INFO("budget=" << b_small << " exact=" << exact_work);
            CHECK(pb.budget_exceeded);
            CHECK_FALSE(pb.aborted);
            CHECK(pb.edges == 0);
            CHECK(pb.weighted_edges.empty());
            CHECK(pb.scratch_clean);
            CHECK(pb.maps_unchanged);
        }
        for (long long b_ok : {exact_work, exact_work + 1}) {
            RouterOptions ob = o;
            ob.conflict_graph_budget = b_ok;
            const auto pb = kr::grid_router::probe_conflict_graph(b, ob, {n0, n1, n2, n3});
            INFO("budget=" << b_ok << " exact=" << exact_work);
            CHECK_FALSE(pb.budget_exceeded);
            CHECK_FALSE(pb.aborted);
            CHECK(pb.edges == 4);
            CHECK(pb.weighted_edges == p.weighted_edges);
            CHECK(pb.scratch_clean);
            CHECK(pb.maps_unchanged);
        }
    }

    // 3. Legal parallel default-width lines separated by (stamp_r, 2*stamp_r) produce an
    // exclusion-stamp overlap edge with ZERO router conflicts, while wider separation produces
    // zero edge and crossing produces both overlap edge and router conflicts. Also verify the
    // exact numeric overlap weights against an independent integer-lattice disk oracle.
    {
        // Empty input guard: probe_conflict_graph handles empty net_paths cleanly without indexing.
        const auto empty_p = kr::grid_router::probe_conflict_graph(b, o, {});
        CHECK(empty_p.edges == 0);
        CHECK_FALSE(empty_p.aborted);
        CHECK_FALSE(empty_p.budget_exceeded);

        const auto probe0 = kr::grid_router::probe_conflict_graph(b, o, {{{0, 40, 40}}, {{0, 40, 40}}});
        const double sr = probe0.stamp_r_um / probe0.grid_um;
        REQUIRE(sr > 2.0);
        const int dy_overlap = static_cast<int>(std::floor(sr)) + 1;     // strictly in (sr, 2*sr)
        const int dy_far = static_cast<int>(std::ceil(2.0 * sr)) + 2;    // strictly > 2*sr
        REQUIRE(dy_overlap > sr);
        REQUIRE(dy_overlap < 2.0 * sr);

        // Independent lattice-disk enumeration for two identical single-vertex nets and two
        // single-vertex nets offset by dy_overlap (detects any uniform miscounting).
        const int r_ceil = static_cast<int>(std::ceil(sr)) + 1;
        long long exact_disk = 0;
        long long exact_pair_ov = 0;
        for (int dy = -r_ceil; dy <= r_ceil + dy_overlap; ++dy) {
            for (int dx = -r_ceil; dx <= r_ceil; ++dx) {
                const bool in_a = std::hypot(static_cast<double>(dx), static_cast<double>(dy)) <= sr + 1e-9;
                const bool in_b = std::hypot(static_cast<double>(dx), static_cast<double>(dy - dy_overlap)) <= sr + 1e-9;
                if (in_a) ++exact_disk;
                if (in_a && in_b) ++exact_pair_ov;
            }
        }
        REQUIRE(probe0.weighted_edges.size() == 1);
        CHECK(std::get<2>(probe0.weighted_edges[0]) == exact_disk);

        const auto probe_off = kr::grid_router::probe_conflict_graph(b, o, {{{0, 40, 40}}, {{0, 40, 40 + dy_overlap}}});
        REQUIRE(probe_off.weighted_edges.size() == 1);
        CHECK(std::get<2>(probe_off.weighted_edges[0]) == exact_pair_ov);
        CHECK(exact_pair_ov > 0);
        CHECK(exact_pair_ov < exact_disk);

        std::vector<std::array<int, 3>> line0, line1_legal_ov, line2_far, line3_cross;
        for (int x = 60; x <= 75; ++x) {
            line0.push_back({0, x, 40});
            line1_legal_ov.push_back({0, x, 40 + dy_overlap});
            line2_far.push_back({0, x, 40 + dy_overlap + dy_far});
        }
        for (int y = 34; y <= 46; ++y) line3_cross.push_back({0, 68, y});

        // Legal parallels + far line (all 3 have 0 router conflicts).
        const auto p_par = kr::grid_router::probe_conflict_graph(b, o, {line0, line1_legal_ov, line2_far});
        REQUIRE(p_par.net_conflicts.size() == 3);
        CHECK(p_par.net_conflicts[0] == 0);
        CHECK(p_par.net_conflicts[1] == 0);
        CHECK(p_par.net_conflicts[2] == 0);
        CHECK(p_par.edges == 1);  // only (0, 1) overlap; far net 2 has no edge
        REQUIRE(p_par.weighted_edges.size() == 1);
        CHECK(std::get<0>(p_par.weighted_edges[0]) == 0);
        CHECK(std::get<1>(p_par.weighted_edges[0]) == 1);
        CHECK(std::get<2>(p_par.weighted_edges[0]) > 0);

        // Crossing line produces actual router conflicts AND overlap edge.
        const auto p_cross = kr::grid_router::probe_conflict_graph(b, o, {line0, line3_cross});
        CHECK(p_cross.net_conflicts[0] > 0);
        CHECK(p_cross.net_conflicts[1] > 0);
        CHECK(p_cross.edges == 1);
        CHECK(std::get<2>(p_cross.weighted_edges[0]) > 0);
    }

    // 4. Single long footprint (> 4096 cell visits) polls cancellation mid-net and restores
    // stamp_mark_ / stamp_touched_ cleanly via MarkGuard.
    {
        std::vector<std::array<int, 3>> long_path;
        for (int row = 0; row < 4; ++row) {
            const int y = 25 + row * 12;
            if (row % 2 == 0) {
                for (int x = 25; x <= 205; ++x) long_path.push_back({0, x, y});
            } else {
                for (int x = 205; x >= 25; --x) long_path.push_back({0, x, y});
            }
        }
        const std::vector<std::array<int, 3>> tiny = {{0, 25, 25}};
        const auto p_full = kr::grid_router::probe_conflict_graph(b, o, {long_path, tiny});
        REQUIRE(p_full.work_used > 4096);
        // Poll 1 is at u = 0 entry; poll 2 fires INSIDE u = 0's footprint walk at chunk 4096.
        const auto p_mid = kr::grid_router::probe_conflict_graph(b, o, {long_path, tiny}, 2);
        CHECK(p_mid.aborted);
        CHECK_FALSE(p_mid.budget_exceeded);
        CHECK(p_mid.edges == 0);
        CHECK(p_mid.scratch_clean);
        CHECK(p_mid.maps_unchanged);
    }
}

namespace kr::grid_router {
struct ConflictScheduleTest {
    enum class FirstPassLimit { DuringPreparation, LastDispatchStep, Exact };

    static void work_estimate_zero(const Board& board, RouterOptions options) {
        options.threads = 1;
        {
            GridRouter router(board, detail::with_margin(options), options);
            RouteResult result;
            REQUIRE(router.prepare(result));
            router.negotiate(result);
            CHECK(router.prev_net_exp_.empty());
            CHECK(router.batch_started_.empty());
        }

        options.conflict_color = 2;
        GridRouter router(board, detail::with_margin(options), options);
        RouteResult result;
        REQUIRE(router.prepare(result));
        REQUIRE(router.plans_.size() == 1);
        auto& plan = router.plans_.front();
        REQUIRE(plan.routable);
        REQUIRE(plan.terms.size() == 2);
        REQUIRE_FALSE(plan.terms[0].empty());
        REQUIRE_FALSE(plan.terms[1].empty());

        // Before the first measurement, the estimate uses the clamped span times the pad count.
        router.prev_net_exp_.assign(1, -1);
        const double hpwl = plan.hpwl;
        plan.hpwl = 1e30;
        CHECK(router.net_work_estimate(0) == 2'000'000'000'000LL);
        plan.hpwl = hpwl;

        router.pres_ = 0.0f;
        router.pass_index_ = 0;
        router.route_pass_colored({0}, false);
        REQUIRE(router.phase_open_.batched_nets == 1);
        REQUIRE(router.batch_expansions_.at(0) > 0);
        CHECK(router.net_work_estimate(0) == router.batch_expansions_[0]);

        // A started reroute with no reachable destination spends zero expansions.
        // The measured zero must replace the positive first pass in the next dispatch estimate.
        router.states_[0].unreachable.assign(plan.terms.size(), 1);
        router.pres_ = 0.5f;
        router.pass_index_ = 1;
        router.phase_open_ = {};
        router.route_pass_colored({0}, false);
        REQUIRE(router.phase_open_.batched_nets == 1);
        REQUIRE(router.batch_expansions_.at(0) == 0);
        CHECK(router.prev_net_exp_[0] == 0);
        CHECK(router.net_work_estimate(0) == 0);
    }

    static void first_pass_budget(const Board& board, RouterOptions options, FirstPassLimit limit) {
        options.conflict_color = 2;
        options.threads = 1;
        GridRouter router(board, detail::with_margin(options), options);
        RouteResult result;
        REQUIRE(router.prepare(result));
        std::vector<int> todo;
        for (std::size_t i = 0; i < router.plans_.size(); ++i)
            if (router.plans_[i].routable) todo.push_back(static_cast<int>(i));
        REQUIRE(todo.size() >= 2);
        router.pres_ = 0.0f;
        router.prev_net_exp_.assign(router.plans_.size(), -1);
        long long preparation = 0, cut = 0;
        int colors = 0;
        GridRouter::ConflictGraphStatus status{};
        REQUIRE(router.color_conflict_graph(todo, {}, preparation, cut, colors, status).size() == 1);
        // Dispatch emits N indices plus N records in every merge pass, even when pressure is zero.
        long long exact = preparation + static_cast<long long>(todo.size());
        for (std::size_t width = 1; width < todo.size(); width *= 2)
            exact += static_cast<long long>(todo.size());
        const bool fallback = limit != FirstPassLimit::Exact;
        router.opt_.conflict_graph_budget = limit == FirstPassLimit::DuringPreparation ? preparation - 1
                                                                                       : exact - (fallback ? 1 : 0);
        const auto before = router.pool_->tasks_run();
        router.route_pass(todo, false);
        CHECK(router.phase_open_.conflict_graph_fallback == fallback);
        CHECK(router.phase_open_.conflict_graph_colors == (fallback ? 0 : 1));
        CHECK(router.phase_open_.batched_nets == static_cast<int>(todo.size()));
        CHECK(router.pool_->tasks_run() - before == static_cast<long long>(todo.size()));
    }

    static void saturation_budget(const Board& board, RouterOptions options) {
        constexpr int n = 96;
        // In a clique, vertex k gives each remaining neighbour a new color after scanning
        // its k existing colors. These membership checks alone sum to n choose 3.
        constexpr long long comparisons = n * (n - 1) * (n - 2) / 6;
        options.conflict_color = 0;
        options.conflict_graph_budget = comparisons;
        options.cancel_poll_ms = 0;
        GridRouter router(board, detail::with_margin(options), options);
        RouteResult result;
        REQUIRE(router.prepare(result));
        router.pres_ = 0.5f;
        GridRouter::ConflictGraph graph;
        graph.adj.resize(n);
        for (int u = 0; u < n; ++u)
            for (int v = u + 1; v < n; ++v) {
                graph.adj[u].emplace_back(v, 1);
                graph.adj[v].emplace_back(u, 1);
                ++graph.edges;
            }
        // Equal work and geometry for each graph vertex.
        std::vector<int> todo(n, 0);
        long long work = 0, cut = 0;
        int colors = 0;
        GridRouter::ConflictGraphStatus status{};
        CHECK(router.color_conflict_graph(todo, graph, work, cut, colors, status).empty());
        CHECK(status == GridRouter::ConflictGraphStatus::BudgetExceeded);
        CHECK(work == comparisons);
        CHECK(cut == 0);
        CHECK(colors == 0);

        router.opt_.conflict_graph_budget = comparisons * 3;
        work = 0;
        CHECK(router.color_conflict_graph(todo, graph, work, cut, colors, status).size() == n);
        CHECK(work > comparisons);
        CHECK(cut == graph.edges);
        CHECK(colors == n);
        // Cancel mid-coloring after the initial linear adjacency scan.
        int polls = 0;
        router.opt_.cancel = [&] { return ++polls == 8; };
        work = 0;
        CHECK(router.color_conflict_graph(todo, graph, work, cut, colors, status).empty());
        CHECK(status == GridRouter::ConflictGraphStatus::Aborted);
        CHECK(work == 8 * 4096);
        CHECK(cut == 0);
        CHECK(colors == 0);
    }

    static void cancel_fallback(const Board& board, RouterOptions options, int allowed) {
        options.conflict_color = 2;
        options.conflict_graph_budget = 20'000'000;
        options.grid_um = 100.0;
        options.profile_nets = true;
        options.self_check = true;
        options.cancel_poll_ms = 0;
        GridRouter router(board, detail::with_margin(options), options);
        RouteResult result;
        REQUIRE(router.prepare(result));
        std::vector<int> todo;
        for (std::size_t i = 0; i < router.plans_.size(); ++i)
            if (router.plans_[i].routable && board.nets[i].name != "LONG") todo.push_back(static_cast<int>(i));
        router.prev_net_exp_.assign(router.plans_.size(), -1);
        router.pres_ = 0.0f;
        router.route_pass_colored(todo, false);
        REQUIRE(std::any_of(router.count_.begin(), router.count_.end(), [](auto n) { return n > 0; }));

        router.phase_open_ = {};
        router.pres_ = 0.5f;
        router.pass_index_ = 1;
        router.opt_.conflict_graph_budget = 1;
        router.batch_read_.clear();
        std::fill(router.prev_net_exp_.begin(), router.prev_net_exp_.end(), -1);
        std::atomic<int> polls{0};
        router.opt_.cancel = [&] {
            // run_batch initializes the read boxes after the entire batch's copper was removed.
            return router.phase_open_.conflict_graph_fallback && !router.batch_read_.empty()
                   && polls.fetch_add(1) >= allowed;
        };
        const auto before = router.pool_->tasks_run();
        router.route_pass_colored(todo, false);
        const auto starts = router.pool_->tasks_run() - before;
        REQUIRE(router.phase_open_.conflict_graph_fallback);
        REQUIRE(router.stopped_early_.load());
        REQUIRE(router.batch_read_.size() > 1);
        if (options.threads == 1) CHECK(starts == allowed);
        CHECK(starts < static_cast<long long>(todo.size()));
        CHECK(router.phase_open_.batches == (starts > 0 ? 1 : 0));
        CHECK(router.phase_open_.batched_nets == starts);
        CHECK(static_cast<long long>(router.phase_open_.nets.size()) == starts);
        CHECK(std::count_if(router.prev_net_exp_.begin(), router.prev_net_exp_.end(),
                            [](long long cost) { return cost >= 0; }) == starts);
        for (const auto& task : router.phase_open_.nets)
            CHECK(router.prev_net_exp_[task.net] == task.expansions + task.solo_expansions);
        router.check_maps();  // independently reconstruct exact and margin stamps for all surviving copper
        CHECK(router.self_.occupancy == 0);
        CHECK(router.self_.site_maps == 0);
    }
};
}  // namespace kr::grid_router

TEST_CASE("router: a measured zero replaces a positive conflict-color work estimate", "[router][pool][conflict-color]") {
    BoardSpec spec;
    spec.comps = {{"SMD1", "A", 2500, 2500}, {"SMD1", "B", 12500, 6500}};
    spec.nets = {{"LINK", {"A-1", "B-1"}}};
    const Board board = read_dsn(make_dsn(spec));
    kr::grid_router::ConflictScheduleTest::work_estimate_zero(board, opts());
}

TEST_CASE("router: free first pass shares its preparation and dispatch work budget", "[router][pool][conflict-color]") {
    const auto board = grid_board();
    using Probe = kr::grid_router::ConflictScheduleTest;
    using Limit = Probe::FirstPassLimit;
    for (auto limit : {Limit::DuringPreparation, Limit::LastDispatchStep, Limit::Exact})
        Probe::first_pass_budget(board, opts(), limit);
}

TEST_CASE("router: DSATUR charges saturation membership scans and polls during coloring",
          "[router][pool][conflict-color]") {
    kr::grid_router::ConflictScheduleTest::saturation_budget(grid_board(), opts());
}

TEST_CASE("router: cancelled conflict fallback accounts for starts and restores all stamps",
          "[router][pool][conflict-color]") {
    const Board board = grid_board();
    for (int threads : {1, 4})
        for (int allowed : {0, 1}) {
            RouterOptions options = opts();
            options.threads = threads;
            kr::grid_router::ConflictScheduleTest::cancel_fallback(board, options, allowed);
        }
}

TEST_CASE("router: conflict-graph budget fallback and sparse large todo bounds",
          "[router][pool][conflict-color]") {
    // 1. End-to-end budget exhaustion: explicit conflict_graph_fallback=true, deterministic
    // conservative disjoint-window fallback across threads, zero partial graph reported.
    {
        const Board bus = bus_board(8);
        RouterOptions o1 = opts();
        o1.conflict_color = 0;
        o1.conflict_graph_budget = 10;
        o1.threads = 1;
        o1.self_check = true;
        const RouteResult r1 = route_board(bus, o1);
        check_sound(bus, r1);
        CHECK(r1.work.self_check.occupancy == 0);
        CHECK(r1.work.self_check.conflict_counts == 0);
        int fallback_passes = 0;
        for (const auto& p : r1.phases) {
            if (!p.conflict_graph_fallback) continue;
            ++fallback_passes;
            CHECK(p.conflict_graph_edges == 0);
            CHECK(p.conflict_graph_cut == 0);
            CHECK(p.conflict_graph_colors == 0);
            CHECK(p.batches > 0);
        }
        CHECK(fallback_passes >= 1);

        RouterOptions o4 = o1;
        o4.threads = 4;
        o4.pool_shuffle = 17;
        o4.self_check = false;
        const RouteResult r4 = route_board(bus, o4);
        CHECK(session(bus, r4) == session(bus, r1));
        CHECK(r4.expansions == r1.expansions);
    }

    // 2. Sparse large todo (25 disjoint 1-layer crossing pairs = 50 nets, max_deg = 1):
    // K = 0 (DSATUR) and K = 100000 (capped to max_deg + 1 = 2) both stay well inside a tight
    // work budget without falling back and color cleanly into 2 colors.
    {
        BoardSpec s;
        s.w = 56000;
        s.h = 34000;
        s.layers = 1;
        s.with_via = false;
        int id = 0;
        for (int gy = 0; gy < 5; ++gy) {
            for (int gx = 0; gx < 5; ++gx) {
                const double cx = 5500.0 + gx * 11000.0;
                const double cy = 4500.0 + gy * 6200.0;
                const std::string p = "P" + std::to_string(id++);
                s.comps.push_back({"SMD1", p + "A", cx - 2200.0, cy});
                s.comps.push_back({"SMD1", p + "B", cx + 2200.0, cy});
                s.comps.push_back({"SMD1", p + "C", cx, cy - 1800.0});
                s.comps.push_back({"SMD1", p + "D", cx, cy + 1800.0});
                s.nets.push_back({p + "H", {p + "A-1", p + "B-1"}});
                s.nets.push_back({p + "V", {p + "C-1", p + "D-1"}});
            }
        }
        const Board sparse = read_dsn(make_dsn(s));
        for (int mode : {0, 100000}) {
            RouterOptions o1 = opts();
            o1.grid_um = 200.0;
            o1.conflict_color = mode;
            o1.conflict_graph_budget = 500'000;  // would blow up if K = 100000 scanned K entries per net
            o1.max_iterations = 4;
            o1.threads = 1;
            const RouteResult r1 = route_board(sparse, o1);
            INFO("sparse mode=" << mode);
            check_sound(sparse, r1);
            bool saw_p2 = false;
            for (const auto& p : r1.phases) {
                CHECK_FALSE(p.conflict_graph_fallback);
                if (p.name == "negotiate 2") {
                    saw_p2 = true;
                    CHECK(p.conflict_graph_edges >= 20);
                    CHECK(p.conflict_graph_colors == 2);
                    CHECK(p.conflict_graph_cut == p.conflict_graph_edges);
                }
            }
            CHECK(saw_p2);

            RouterOptions o4 = o1;
            o4.threads = 4;
            o4.pool_shuffle = 23;
            const RouteResult r4 = route_board(sparse, o4);
            CHECK(session(sparse, r4) == session(sparse, r1));
            CHECK(r4.expansions == r1.expansions);
        }
    }
}
