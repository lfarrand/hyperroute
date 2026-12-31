// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

#include "kr/unrouted_explain_gpu.hpp"

namespace {
using namespace kr::explain;

Pad grid(int id) {
    Pad p;
    p.id = id;
    const int w = 15 + id % 3, h = 17, layers = 4, plane = w * h;
    p.window = {w, h, layers};
    // A wall with one opening on the last layer, or no opening.
    auto clear = [&](int n) { return n % w != 7 || (id % 4 && n / plane == 3 && n % plane / w == 9); };
    for (int n = 0; n < plane * layers; ++n) {
        p.flags.push_back(n == 0 ? Pad::source : n == plane - 1 ? Pad::target : 0);
        for (int d : {-plane, -w, -1, 1, w, plane}) {
            const int m = n + d;
            if (m < 0 || m >= layers * plane || !clear(n) || !clear(m)) continue;
            if (std::abs(d) == 1 && n / w != m / w) continue;
            if (std::abs(d) == w && n / plane != m / plane) continue;
            p.neighbours.push_back(m);
        }
        p.offsets.push_back(static_cast<unsigned>(p.neighbours.size()));
    }
    if (id % 4) {
        p.occupied.resize(321);
        p.occupied[3] = p.occupied[257] = p.occupied[320] = 1;
        p.hits = {{257, 9}, {3, 7}, {3, 7}, {3, 9}, {320, 7}};
    }
    return p;
}

TEST_CASE("211 validates sparse steps and recovers from unavailable or failed dispatch") {
    auto p = grid(1);
    const auto reference = batch({p});
    CHECK(reference.fallback == Fallback::disabled);
    CHECK(reference.pads == std::vector<Verdict>{{true, 3, 3}});
    CHECK(reference.blockers == std::vector<Blocker>{{7, 1, 2}, {9, 1, 2}});
    auto fail = +[](const std::vector<kr::explain::detail::Job>&, const std::vector<unsigned>&, unsigned,
                    std::vector<unsigned>& out, bool poison) {
        std::fill(out.begin(), out.end(), ~0u);
        return poison ? Fallback::dispatch_failed : Fallback::unavailable;
    };
    CHECK(batch({p}, fail).fallback == Fallback::below_threshold);
    CHECK(batch({}, fail, 0).fallback == Fallback::below_threshold);
    for (bool poison : {false, true}) {
        const auto r = batch({p}, fail, 1, poison);
        CHECK(r.fallback == (poison ? Fallback::dispatch_failed : Fallback::unavailable));
        CHECK(r.pads == reference.pads);
        CHECK(r.blockers == reference.blockers);
    }
    // Exercise host decoding even in a build without ROCm.
    auto decode = +[](const std::vector<kr::explain::detail::Job>& jobs, const std::vector<unsigned>&,
                      unsigned scratch, std::vector<unsigned>& out, bool) {
        REQUIRE(jobs.size() == 1);
        REQUIRE(scratch == 2 * jobs[0].vertices);
        REQUIRE(jobs[0].hits == 4);
        REQUIRE(out.size() == 5);
        out = {1, 3, 3, 2, 2};
        return Fallback::none;
    };
    const auto decoded = batch({p}, decode, 1);
    CHECK(decoded.pads == reference.pads);
    CHECK(decoded.blockers == reference.blockers);
    CHECK_FALSE(batch({grid(0)}).pads.front().reachable);
    CHECK_THROWS_AS(batch({p, p}), std::invalid_argument);
    SECTION("offset") { p.offsets.clear(); }
    SECTION("neighbour") { p.neighbours.back() = static_cast<unsigned>(p.flags.size()); }
    SECTION("mask") { p.occupied.front() = 2; }
    SECTION("hit") { p.hits.front().vertex = 0; }
    CHECK_THROWS_AS(batch({p}), std::invalid_argument);
}

TEST_CASE("211 irregular grids include sealed windows, empty pads and through-layer detours") {
    for (int n : {1, 16, 128, 512}) {
        std::vector<Pad> pads;
        for (int i = n; i > 0; --i)
            pads.push_back(grid(i));
        const auto ref = batch(pads);
        CHECK(std::is_sorted(ref.blockers.begin(), ref.blockers.end()));
        for (int i = 0; i < n; ++i)
            CHECK(ref.pads[i].reachable == ((n - i) % 4 != 0));
#ifdef KR_EXPLAIN_PROBE
        for (int run = 0; run < 6; ++run) {
            auto live = batch(pads, hip_batch, 1, run == 5);
            REQUIRE(live.fallback == Fallback::none);
            REQUIRE(live.pads == ref.pads);
            REQUIRE(live.blockers == ref.blockers);
        }
        auto empty = batch({Pad{}}, hip_batch, 1, true);
        REQUIRE(empty.fallback == Fallback::none);
        CHECK(empty.pads == std::vector<Verdict>{{false, 0, 0}});
#endif
    }
}
} // namespace

#ifdef KR_EXPLAIN_PROBE
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <numeric>
#include <sstream>
#include <unordered_map>
#include <nlohmann/json.hpp>

#include "connections.hpp"
#include "fixtures.hpp"
#include "kr/input_sha256.hpp"
#include "kr/cli.hpp"
#include "kr/gpu_mis.hpp"
#include "scores.hpp"

namespace kr::explain::probe {
bool active = false;
thread_local Capture* current = nullptr;
thread_local std::vector<Capture>* worker = nullptr;
unsigned calls, searches;
std::size_t edges;

// Compact the accepted legal steps, independently of the chosen parents.
// In particular do not seed BFS with a "found" bit or use a reported count.
void reduce(const Board& board, std::vector<std::vector<Capture>>& captures,
            const std::vector<std::vector<UnroutedExplain>*>& reports) {
    std::vector<explain::Pad> pads;
    std::map<int, UnroutedExplain*> by_pad;
    for (std::size_t i = 0; i < captures.size(); ++i) {
        for (auto& c : captures[i]) {
            auto& p = c.pad;
            by_pad[p.id] = &reports.at(i)->at(c.index);
            std::unordered_map<int, unsigned> ids;
            auto index = [&](int node) {
                auto [it, added] = ids.try_emplace(node, static_cast<unsigned>(ids.size()));
                if (added) p.flags.push_back(0);
                return it->second;
            };
            for (auto s : c.sources)
                p.flags[index(s)] |= Pad::source;
            for (auto t : c.targets)
                p.flags[index(t)] |= Pad::target;
            for (auto& [u, v] : c.steps) {
                u = index(u);
                v = index(v);
            }
            p.offsets.resize(p.flags.size() + 1);
            for (auto [u, v] : c.steps)
                ++p.offsets[u + 1];
            std::partial_sum(p.offsets.begin(), p.offsets.end(), p.offsets.begin());
            auto next = p.offsets;
            p.neighbours.resize(c.steps.size());
            for (auto [u, v] : c.steps)
                p.neighbours[next[u]++] = v;
            edges += p.neighbours.size();
            pads.push_back(std::move(p));
        }
    }
    if (pads.empty()) return;
    ++calls;
    searches += static_cast<unsigned>(pads.size());
    const auto r = batch(pads, hip_batch, 1);
    REQUIRE(r.fallback == Fallback::none);
    // Repeat with a poisoned arena outside the timed protocol.
    if (!std::getenv("KR_SWEEP")) {
        const auto reused = batch(pads, hip_batch, 1, true);
        REQUIRE(reused.fallback == Fallback::none);
        REQUIRE(reused.pads == r.pads);
        REQUIRE(reused.blockers == r.blockers);
    }
    for (std::size_t i = 0; i < pads.size(); ++i) {
        auto& e = *by_pad.at(pads[i].id);
        REQUIRE(r.pads[i].reachable == (e.kind == "blocked by other nets"));
        e.conflict_cells = r.pads[i].conflicts;
    }
    for (auto b : r.blockers)
        by_pad.at(b.pad)->blockers.push_back({board.nets.at(b.net).name, static_cast<int>(b.cells), 0});
    for (auto [id, e] : by_pad)
        std::stable_sort(e->blockers.begin(), e->blockers.end(),
                         [](const auto& a, const auto& b) { return a.cells > b.cells; });
}
} // namespace kr::explain::probe

namespace {
using namespace kr;
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using Strings = std::vector<std::string>;

struct Sample {
    double ms;
    Strings bytes;
    json info;
};

// Warm up each variant once. Compare actual bytes before computing digests.
// Keep the complete sequence for independent range and spread calculations.
template <class Run> void sweep(std::string name, std::vector<int> modes, Run run) {
    const bool measure = std::getenv("KR_SWEEP");
    Strings reference;
    json log;
    log["case"] = name;
    for (int round = 0; round <= (measure ? 5 : 0); ++round) {
        if (round > 1) std::reverse(modes.begin(), modes.end());
        for (int threads : modes) {
            CAPTURE(name, round, threads);
            auto sample = run(threads);
            if (reference.empty()) reference = sample.bytes;
            REQUIRE(sample.bytes == reference);
            if (!threads) log["hip"] = sample.info;
            if (!round) continue;
            log["ms"][threads ? std::to_string(threads) + "t" : "hip"].push_back(sample.ms);
            if (!threads) {
                Strings hashes;
                for (const auto& s : sample.bytes)
                    hashes.push_back(input_sha256(s));
                log["sha256"].push_back(hashes);
            }
        }
    }
    if (measure) std::cout << "RESULT " << log.dump() << std::endl;
}

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

TEST_CASE("83 live conflict graph and fixed scores", "[mis]") {
    MisConflictGraph g;
    std::vector<CandidateMetrics> metrics;
    for (int i = 0; i < 8192; ++i) {
        const int net = i / 2;
        CandidateKey key{4095 - net, i % 2};
        g.keys.push_back(key);
        // Parallel corridors with a pair of alternatives per net. Include
        // tied scores, reverse input order and cross-chunk conflicts.
        if (i >= 2) g.edges.emplace_back(i, i - 2);
        if (i >= 64) g.edges.emplace_back(i, i - 64);
        metrics.push_back({key, 10000 + net % 13, net % 2, net % 3, net % 7, net % 5, 4, net % 11});
    }
    sweep("83", {1, 4, 16, 0}, [&](int threads) {
        MisOptions options;
        options.require_cpu_priority = true;
        options.threads = threads ? threads : 16;
        const auto start = Clock::now();
        const auto baseline = score_candidates_fixed_point(metrics);
        GpuBackendDispatchResult dispatch;
        if (!threads) dispatch = dispatch_gpu_mis_advisory(g, metrics, {}, options);
        const auto r = select_conflict_mis(g, baseline, dispatch.advisory, options);
        const double ms = elapsed(start);
        REQUIRE(r.report.independent_verified);
        REQUIRE(r.report.maximal_verified);
        REQUIRE_FALSE(r.selected_indices.empty());
        if (!threads) {
            INFO(dispatch.fallback_reason);
            REQUIRE(dispatch.device.arch.starts_with("gfx1100"));
            REQUIRE(dispatch.device.name.find("7900 XTX") != std::string::npos);
            REQUIRE(dispatch.hip_dispatched);
            REQUIRE(dispatch.advisory.fixed_scores == baseline);
            auto proposed = dispatch.advisory.proposed_mis;
            auto selected = r.selected_indices;
            std::sort(proposed.begin(), proposed.end());
            std::sort(selected.begin(), selected.end());
            REQUIRE(proposed == selected);
        }
        return Sample{ms,
                      {json(r.selected_indices).dump(), json(r.effective_scores).dump()},
                      {{"device", dispatch.device.name},
                       {"arch", dispatch.device.arch},
                       {"chunks", dispatch.hip_chunks_dispatched},
                       {"edges", g.edges.size()},
                       {"candidates", metrics.size()},
                       {"selected", r.selected_indices.size()}}};
    });
}

TEST_CASE("84 carrier escape scores and layer choices", "[carrier]") {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = cfg.bga_grid_y = cfg.bga_rows = cfg.bga_cols = 10;
    cfg.pitch_nm = 800000;
    cfg.copper_layers = 16;
    const auto carrier = make_synthetic_multibga_carrier(cfg);
    const auto lanes = gpu2::carrier_lanes(carrier);
    REQUIRE(carrier.board.nets.size() == 5000);
    RouterOptions rules;
    rules.edge_clearance_um = 500;
    rules.hole_clearance_um = rules.hole_to_hole_um = 250;
    BgaMacroReport report;
    gpu2::select_device(report);
    REQUIRE(report.selected_device->arch.starts_with("gfx1100"));
    sweep("84", {1, 4, 16, 0}, [&](int threads) {
        auto eo = gpu2::lane_options();
        LayerAssignOptions lo;
        eo.threads = lo.threads = threads ? threads : 16;
        gpu2::Dispatches escapes, layers;
        if (!threads) {
            eo.advisory_scorer = [&](const auto& b, auto& out) { gpu2::score(b, eo.weights, out, escapes); };
            lo.advisory_scorer = [&](const auto& b, auto& out) {
                gpu2::score(b, carrier.layer_problem.weights, out, layers);
            };
        }
        RouteResult route;
        const auto start = Clock::now();
        const auto e = solve_bga_escapes_cpu_authoritative(carrier.board, lanes, rules, eo, route);
        const auto a = solve_layer_assignment_cpu_authoritative(carrier.layer_problem, lo);
        const double ms = elapsed(start);
        REQUIRE(e.ok);
        REQUIRE(a.ok);
        REQUIRE(e.escaped_balls == 10000);
        REQUIRE(a.assigned_layer.size() == 5000);
        REQUIRE(e.advisory_anomalies_rejected == 0);
        REQUIRE(a.advisory_anomalies_rejected == 0);
        if (!threads) {
            REQUIRE(escapes.rows == static_cast<std::size_t>(e.candidates_generated));
            REQUIRE(escapes.chunks > 0);
            REQUIRE(layers.rows >= 80000);
            REQUIRE(layers.chunks == a.chunks.size());
        }
        gpu2::join_exits(carrier.board, e, route);
        REQUIRE(verify_routes(carrier.board, route, rules).empty());
        const auto copper = hash_route_result_sha256(route);
        REQUIRE(copper == "a036243cc49ef3a38f64cd58471e80011ee174c6f1ade8f792e39cc98d306de6");
        std::ostringstream chosen;
        for (const auto& c : e.chosen)
            chosen << c.pad_index << ' ' << c.escape_layer << ' ' << c.fixed_point_score << '\n';
        return Sample{ms,
                      {chosen.str(), json(a.assigned_layer).dump()},
                      {{"escape_rows", escapes.rows},
                       {"layer_rows", layers.rows},
                       {"escape_chunks", escapes.chunks},
                       {"layer_chunks", layers.chunks},
                       {"copper_sha256", copper},
                       {"assignment_sha256", a.result_sha256}}};
    });
}

std::string read(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
}

// Each isolated tile has a single track throat. Alternate front/back and
// prohibit vias, so moving to the other layer cannot bypass the throat.
std::string bottlenecks(int count) {
    krtest::BoardSpec s;
    s.width = 200;
    s.clearance = 150;
    s.with_via = false;
    const int tiles = (count + 1) / 2, cols = std::min(tiles, 16);
    s.w = 10000 * cols;
    s.h = 8000 * ((tiles + cols - 1) / cols);
    std::ostringstream walls;
    for (int t = 0; t < tiles; ++t) {
        int x = (t % cols) * 10000, y = (t / cols) * 8000;
        const bool back = t % 2;
        const auto wall = [&](int x0, int y0, int x1, int y1) {
            walls << " (keepout \"\" (polygon " << (back ? "B.Cu" : "F.Cu") << " 0 " << x + x0 << ' ' << y + y0 << ' '
                  << x + x1 << ' ' << y + y0 << ' ' << x + x1 << ' ' << y + y1 << ' ' << x + x0 << ' ' << y + y1
                  << "))\n";
        };
        wall(0, 0, 10000, 400);
        wall(0, 7600, 10000, 8000);
        wall(0, 0, 400, 8000);
        wall(9600, 0, 10000, 8000);
        wall(4400, 0, 5600, 3700);
        wall(4400, 4300, 5600, 8000);
        for (int i = 0; i < (count == 1 ? 2 : 3); ++i) {
            const auto id = std::to_string(t * 3 + i);
            for (const std::string side : {"L", "R"})
                s.comps.push_back({"SMD1", side + id, x + (side == "L" ? 2000.0 : 8000.0), y + 2200.0 + i * 1800,
                                   back ? "back" : "front"});
            s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
        }
    }
    // Keep a full 16-worker pool on the smallest timing board.
    if (count == 8) {
        for (int i = 0; i < 4; ++i) {
            auto id = std::to_string(i);
            const auto side = i % 2 ? "front" : "back";
            s.comps.push_back({"SMD1", "X" + id, i * 10000 + 2000.0, 2000, side});
            s.comps.push_back({"SMD1", "Y" + id, i * 10000 + 4000.0, 2000, side});
            s.nets.push_back({"D" + id, {"X" + id + "-1", "Y" + id + "-1"}});
        }
    }
    s.extra_structure = walls.str();
    return krtest::make_dsn(s);
}

struct Cli {
    std::string text, bytes;
    json report;
};

Cli cli(const std::string& file, Strings args) {
    std::ostringstream out, err;
    args.insert(args.end(), {"--input", file, "--output", "out/probe.ses", "--report", "out/probe.json"});
    const int rc = run_cli(args, out, err);
    INFO(err.str().substr(0, 500));
    REQUIRE((rc == 0 || rc == kExitPartial));
    const auto report = read("out/probe.json");
    return {err.str(), report, json::parse(report)};
}

TEST_CASE("211 Part 1 CLI reports versus one HIP grid", "[reports]") {
    // These digests predate this experiment. Check them independently of
    // the instrumented CPU baseline and time-varying phase counters.
    const auto archive = json::parse(read("bench/sweeps/2026-12-28_item211-parallel-explain/results.json"));
    const char* only = std::getenv("KR_BOARD");
    bool ran = false;
    for (std::string name :
         {"1", "16", "128", "512", "8", "64", "256", "1024", "StickHub", "rp2350_fpga_eensy_prePlane"}) {
        if (only && name != only && !(std::string(only) == "synthetic" && name.front() <= '9')) continue;
        ran = true;
        const bool real = name.front() > '9';
        const std::string file = "out/" + name + (real ? "/" + name : "") + ".dsn";
        if (!real) std::ofstream(file) << bottlenecks(std::stoi(name));
        const auto hash = input_sha256(read(file));
        sweep(name, {1, 16, 0}, [&](int threads) {
            Strings args{"--threads", std::to_string(threads ? threads : 16), "--explain-unrouted"};
            if (name == "StickHub")
                args.insert(args.end(), {"--edge-clearance-um", "0", "--min-clearance-um", "150",
                                         "--hole-clearance-um", "0", "--hole-to-hole-um", "250"});
            if (!real)
                args.insert(args.end(), {"--grid-um", "200", "--edge-clearance-um", "300", "--max-iterations", "2",
                                         "--repair-rounds", "0"});
            probe::calls = probe::searches = probe::edges = 0;
            probe::active = !threads;
            const auto c = cli(file, args);
            probe::active = false;
            int open = 0, blocked = 0, terminals = 0;
            std::map<std::string, int> blockers;
            for (const auto& n : c.report.at("unrouted_details")) {
                for (const auto& e : n.at("explain")) {
                    ++open;
                    for (const auto& b : e.at("blockers"))
                        if (b.at("cells") > 0) ++blockers[b.at("net").get<std::string>()];
                    if (e.at("kind") == "no terminal") ++terminals;
                    if (e.at("kind") == "blocked by other nets") ++blocked;
                }
            }
            CAPTURE(open, blocked, probe::searches);
            REQUIRE(open > 0);
            if (!real) {
                REQUIRE(open == std::stoi(name));
                REQUIRE(blocked == open);
                if (open > 1) REQUIRE(std::any_of(blockers.begin(), blockers.end(),
                                                  [](const auto& b) { return b.second > 1; }));
            }
            if (real || open >= 8) REQUIRE(c.report.at("workers") == (threads ? threads : 16));
            if (!threads) {
                REQUIRE(blocked > 0);
                REQUIRE(probe::calls == 1);
                REQUIRE(probe::searches == static_cast<unsigned>(open - terminals));
            }
            const auto first = c.bytes.find("\"unrouted_details\":");
            const auto last = c.bytes.find("\"connections_not_attempted\":", first);
            const auto text = c.text.find("unrouted connections, explained:");
            REQUIRE(last != std::string::npos);
            REQUIRE(first < last);
            REQUIRE(text != std::string::npos);
            if (real) {
                const auto& boards = archive.at("boards");
                const auto ref = std::find_if(boards.begin(), boards.end(), [&](const auto& b) {
                    return b.at("board") == name;
                });
                REQUIRE(ref != boards.end());
                REQUIRE(input_sha256(c.bytes.substr(first, last-first)) == ref->at("json_sha256").get<std::string>());
                REQUIRE(input_sha256(c.text.substr(text)) == ref->at("text_sha256").get<std::string>());
            }
            double ms = -1;
            for (const auto& p : c.report.at("phases"))
                if (p.at("phase") == "explain") ms = p.at("seconds").get<double>() * 1000;
            REQUIRE(ms > 0);
            return Sample{ms,
                          {c.bytes.substr(first, last - first), c.text.substr(text)},
                          {{"dsn", hash},
                           {"open", open},
                           {"blocked", blocked},
                           {"no_terminal", terminals},
                           {"workers", c.report.at("workers")},
                           {"steps", probe::edges},
                           {"searches", probe::searches},
                           {"dispatches", probe::calls}}};
        });
    }
    REQUIRE(ran);
}

// Smoke the real option parsing, threshold and router dispatch paths too.
TEST_CASE("83 and 84 command line flags submit work", "[flags]") {
    krtest::BoardSpec s;
    s.w = 204000;
    s.h = 68000;
    for (int i = 0; i < 2048; ++i) {
        auto id = std::to_string(i);
        const double x = 2000 + (i % 64) * 3100, y = 2000 + (i / 64) * 2000;
        s.comps.push_back({"SMD1", "L" + id, x, y});
        s.comps.push_back({"SMD1", "R" + id, x + 1600, y});
        s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
    }
    std::ofstream("out/cli.dsn") << krtest::make_dsn(s);
    const auto m = cli("out/cli.dsn",
                       {"--gpu-mis", "--wide-batch", "--threads", "16", "--grid-um", "200", "--max-iterations", "1"})
                       .report.at("gpu_mis");
    INFO(m.dump());
    REQUIRE(m.at("selected_device").at("arch").get<std::string>().starts_with("gfx1100"));
    REQUIRE(m.at("hip_dispatched") == true);
    REQUIRE(m.at("candidates_evaluated") >= 2048);
    REQUIRE(m.at("advisory_fallbacks") == 0);

    s = {};
    s.layers = 8;
    s.width = s.clearance = 100;
    s.h = 14000;
    s.extra_library = "(padstack Ball (shape (circle F.Cu 400)) (attach off)) (image BGA ";
    for (int i = 0; i < 16; ++i) {
        auto id = std::to_string(i + 1);
        s.extra_library +=
            "(pin Ball " + id + " " + std::to_string(i % 4 * 1200) + " " + std::to_string(i / 4 * 1200) + ") ";
        s.nets.push_back({"N" + id, {"U1-" + id, "U2-" + id}});
    }
    s.extra_library += ")\n";
    s.comps = {{"BGA", "U1", 3000, 5000}, {"BGA", "U2", 13000, 5000}};
    std::ofstream("out/cli.dsn") << krtest::make_dsn(s);
    const auto a = cli("out/cli.dsn", {"--gpu-escape-macros", "--escape-planner", "--threads", "16", "--grid-um",
                                       "100", "--max-iterations", "1"})
                       .report.at("gpu_escape_macros");
    INFO(a.dump());
    REQUIRE(a.at("selected_device").at("arch").get<std::string>().starts_with("gfx1100"));
    REQUIRE(a.at("error") == "");
    REQUIRE(a.at("escape_chunks") > 0);
    REQUIRE(a.at("layer_chunks") > 0);
    REQUIRE(a.at("rejected_scores") == 0);
    REQUIRE(a.at("fallback") == "");
    if (std::getenv("KR_SWEEP")) std::cout << "FLAGS " << json{{"83", m}, {"84", a}}.dump() << std::endl;
}
} // namespace
#endif
