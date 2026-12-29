// SPDX-License-Identifier: AGPL-3.0-or-later
// Standalone Item 290 screen. Link with kr_core and include tests/ for the DSN fixture.
#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/native_board_model.hpp"
#include "kr/ses_writer.hpp"

namespace {
using namespace kr;

// A repeatable pair of crossing connections for rule decks that cannot be routed natively.
// Use real net names and the board's compiled rule engine, never substitute ignored predicates.
Board probe(const DruRuleEngine& engine) {
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1","A",2000,5000}, {"SMD1","B",18000,5000},
                  {"SMD1","C",10000,5000}, {"SMD1","D",10000,8500}};
    spec.nets = {{"first", {"A-1", "B-1"}}, {"second", {"C-1", "D-1"}}};
    auto board = read_dsn(krtest::make_dsn(spec));
    int first = -1, second = -1;
    for (int i = 0; i < engine.num_nets(); ++i) {
        if (engine.net_name(i).empty()) continue;
        if (first < 0) {
            first = i;
            continue;
        }
        if (second < 0) second = i;
        if (engine.pair_may_have_custom_clearance(first, i)) {
            second = i;
            break;
        }
    }
    if (second < 0) throw std::runtime_error("need two named nets");
    board.nets[0].name = engine.net_name(first);
    board.nets[1].name = engine.net_name(second);
    std::cout << "nets " << first << ' ' << second << std::endl;
    return board;
}

// Compare consecutive recorded tracks of different nets on each layer. This calls the
// resolver directly, even when PolicyContext would have rejected the pair by net mask.
void replay(const std::string& path) {
    const auto pcb = read_kicad_pcb_file(path);
    DruEngineConfig cfg;
    cfg.clearance_metrics = std::make_shared<DruClearanceMetrics>();
    const auto off = DruRuleEngine::compile_from_files(path, cfg);
    cfg.precompute_pair_clearance = true;
    cfg.clearance_metrics = std::make_shared<DruClearanceMetrics>();
    const auto on = DruRuleEngine::compile_from_files(path, cfg);
    std::vector<const KiCadSegment*> previous(static_cast<std::size_t>(on.num_layers()));
    std::size_t skipped = 0;
    for (const auto& s : pcb.segments) {
        const int layer = on.layer_index(s.layer);
        if (layer < 0 || s.net_name.empty()) {
            ++skipped;
            continue;
        }
        const auto* other = std::exchange(previous[static_cast<std::size_t>(layer)], &s);
        if (!other || other->net_name == s.net_name) {
            ++skipped;
            continue;
        }
        ClearanceQuery q;
        q.layer_idx = layer;
        q.net_a = on.net_index(s.net_name);
        q.net_b = on.net_index(other->net_name);
        q.segment_um = std::make_pair(s.start_um, s.end_um);
        q.segment_b_um = std::make_pair(other->start_um, other->end_um);
        const auto a = off.query_edge_clearance(q);
        const auto b = on.query_edge_clearance(q);
        if (a.effective_um != b.effective_um || a.min_um != b.min_um || a.opt_um != b.opt_um ||
            a.max_um != b.max_um || a.source_kind != b.source_kind || a.source_name != b.source_name ||
            a.rule_priority != b.rule_priority || a.conflict != b.conflict || a.conflict_reason != b.conflict_reason)
            throw std::runtime_error("clearance mismatch");
    }
    for (const auto* e : {&off, &on}) {
        const auto& m = *e->clearance_metrics();
        const auto info = e->clearance_table_info();
        std::cout << "replay " << (e == &on) << ' ' << pcb.segments.size() << ' ' << skipped << ' '
                  << m.queries << ' ' << m.table_lookups << ' ' << m.static_tests << ' ' << m.dynamic_tests << ' '
                  << m.area_tests << ' ' << m.query_ns << ' ' << info.static_rules << ' ' << info.dynamic_rules
                  << ' ' << info.area_rules << ' ' << e->errors().size() << ' ' << e->warnings().size() << '\n';
    }
}

void screen(const std::string& path, const std::string& mode) {
    const auto raw = load_companion_dru_text(path);
    std::cout << "rules " << parse_dru_rules(raw).size() << std::endl;
    NativeBoardModel model;
    if (mode != "probe") model = load_native_board_for_routing(path);
    std::string reference;
    long long expansions = -1;
    for (bool enabled : {false, true}) {
        DruEngineConfig cfg;
        cfg.precompute_pair_clearance = enabled;
        cfg.clearance_metrics = std::make_shared<DruClearanceMetrics>();
        const auto engine = DruRuleEngine::compile_from_files(path, cfg);
        const auto info = engine.clearance_table_info();
        std::cout << "compiled " << enabled << ' ' << info.static_rules << ' ' << info.dynamic_rules
                  << ' ' << info.area_rules << ' ' << info.cells << ' ' << info.precompute_tests
                  << ' ' << engine.errors().size() << ' ' << engine.warnings().size() << std::endl;
        if (!engine.ok()) std::cerr << "engine: " << engine.errors().front() << '\n';
        if (mode != "probe" && !engine.ok()) throw std::runtime_error("native rule compilation failed");
        if (!enabled && mode == "probe") model.board = probe(engine);
        auto options = mode == "probe" ? RouterOptions{} : model.options();
        options.dru_engine = &engine;
        if (mode == "probe") options.grid_um = 200;
        if (mode == "slice") {
            for (const auto& net : model.board.nets) {
                if (net.pads.size() == 2 && !net.name.empty()) options.reroute_nets.push_back(net.name);
                if (options.reroute_nets.size() == 2) break;
            }
            if (options.reroute_nets.empty()) throw std::runtime_error("no two-pad nets");
            options.only_nets = options.reroute_nets;
        }
        auto& m = *cfg.clearance_metrics;
        for (int threads : {1, 4, 16}) {
            options.threads = threads;
            m.queries = m.pair_checks = m.static_tests = m.dynamic_tests = m.area_tests = m.table_lookups = m.query_ns = 0;
            const auto start = std::chrono::steady_clock::now();
            const auto r = route_board(model.board, options);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            std::ostringstream ses;
            write_ses(ses, model.board, r, "edges.ses", "edges.dsn");
            if (expansions < 0) {
                reference = ses.str();
                expansions = r.expansions;
            }
            std::cout << "run " << enabled << ' ' << threads << ' ' << r.connections_routed << ' ' << r.connections
                      << ' ' << r.expansions << ' ' << input_sha256(ses.str()) << ' ' << m.pair_checks << ' '
                      << m.queries << ' ' << m.table_lookups << ' ' << m.static_tests << ' ' << m.dynamic_tests
                      << ' ' << m.area_tests << ' ' << m.query_ns << ' '
                      << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() << std::endl;
            if (ses.str() != reference || r.expansions != expansions)
                throw std::runtime_error("session or expansion mismatch");
        }
    }
}
}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("usage: screen BOARD.kicad_pcb native|slice|probe|replay");
        const std::string mode = argv[2];
        if (mode == "replay") {
            replay(argv[1]);
            return 0;
        }
        if (mode != "native" && mode != "slice" && mode != "probe") throw std::runtime_error("unknown mode");
        screen(argv[1], mode);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
