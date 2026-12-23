// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Recording a wave of wide-batch negotiation and running its searches again (plan item 209).
// Part of GridRouter: see router_internal.hpp. The file format is in wave_replay.cpp.
#include "router_internal.hpp"
#include "kr/board_input.hpp"

#include <stdexcept>
#include <utility>

namespace kr {

namespace grid_router {

void check_wave_options(const RouterOptions& opt) {
    // With a search contract, NodeRec::g holds integer units and the expansions are a charge.
    // wave_result() reads a float cost and a count of cells.
    const char* what = !opt.wide_batch           ? "routing without wide batches"
                       : opt.search_contract != SearchContract::Off ? "a search contract"
                       : opt.parallel_astar      ? "the parallel A* search"
                       : opt.allow_partial_vias  ? "partial vias"
                       : opt.portfolio > 1       ? "a portfolio"
                       : !opt.gate_loops.empty() ? "gate loops"
                                                 : nullptr;
    if (what) throw std::invalid_argument(std::string("a wave cannot be recorded or replayed with ") + what);
}

uint64_t GridRouter::wave_fingerprint() const {
    // What a search reads and a record does not hold. A difference that escapes this hash still
    // shows as a difference in the results.
    detail::SeqHash h(0x7761766573746174ULL);
    const auto real = [&](double v) { h.add(detail::double_bits(v)); };
    const auto whole = [&](long long v) { h.add(static_cast<uint64_t>(v)); };
    for (int v : {nl_, nx_, ny_, cf_, cnx_, cny_}) whole(v);
    real(g_);
    for (uint32_t v : static_cell_) h.add(v);
    for (uint8_t v : no_via_) h.add(v);
    for (std::size_t v : boxed_via_cells_) h.add(v);
    for (const auto& step : dir_step_)
        for (float v : step) h.add(detail::float_bits(v));
    whole(static_cast<long long>(plans_.size()));
    for (const NetPlan& p : plans_) {
        whole(p.routable);
        for (double v : {p.w, p.c, p.stamp_r, p.via_stamp_r, p.via_dia, p.via_spacing, p.stamp_r_neck}) real(v);
        whole(p.via);
        whole(p.fanout);
        for (uint8_t v : p.neck_pad) h.add(v);
        whole(static_cast<long long>(p.terms.size()));
        for (const auto& t : p.terms) {
            whole(static_cast<long long>(t.size()));
            for (int n : t) whole(n);
        }
    }
    for (const auto& f : escape_fringe_)
        for (int n : f) whole(n);
    for (double v : {opt_.astar_weight, opt_.bend_cost, opt_.layer_direction_cost, opt_.hist_increment}) real(v);
    whole(opt_.heuristic_trigger);
    whole(opt_.heuristic_stage2_trigger);
    whole(opt_.heuristic_fail_test);
    return h.h;
}

uint64_t GridRouter::wave_grid_hash() const {
    detail::SeqHash h(0x7761766567726964ULL);
    for (std::size_t i = 0; i < count_.size(); ++i)
        h.add(static_cast<uint64_t>(count_[i]) | static_cast<uint64_t>(count_m_[i]) << 16 |
              detail::float_bits(hist_[i]) << 32);
    return h.h;
}

WaveRecord GridRouter::wave_state() const {
    WaveRecord rec;
    rec.pass = pass_index_;
    rec.layers = nl_;
    rec.nx = nx_;
    rec.ny = ny_;
    rec.nets = static_cast<int>(plans_.size());
    rec.corridor_cells = cnx_ * cny_;
    rec.fingerprint = wave_fingerprint();
    rec.grid_hash = wave_grid_hash();
    rec.pressure = pres_;
    rec.via_cost = via_cost_;
    rec.soft_margin = soft_margin_on_;
    rec.penalised = penalised_;
    rec.count.assign(count_.begin(), count_.end());
    rec.margin.assign(count_m_.begin(), count_m_.end());
    rec.history.assign(hist_.begin(), hist_.end());
    for (std::size_t n = 0; n < states_.size(); ++n) {
        if (states_[n].conns.empty()) continue;
        WaveRoute& route = rec.routes.emplace_back();
        route.net = static_cast<int>(n);
        route.stamped = net_stamped_[n] != 0;
        for (const Conn& c : states_[n].conns) route.connections.push_back({c.nodes, c.narrow});
    }
    return rec;
}

void GridRouter::log_wave_search(const Ctx& cx, int net, const std::vector<int>& sources, int rx0, int ry0, int rx1,
                                 int ry1) const {
    WaveLog& log = *cx.wave_log;
    if (cx.forbid_on || cx.ov || cx.exp_limit > 0 || cx.search_weight > 0.0 || cx.forbid_vias || cx.wide_route ||
        cx.no_heur || cx.heur_cap > 0 || cx.marks_net != net || !cx.quiet_via_obstacles.empty())
        log.unsupported = true;
    WaveSearch& s = log.searches.emplace_back();
    s.net = net;
    s.window = {rx0, ry0, rx1, ry1};
    s.no_track_layers = cx.no_track_layers;
    s.own_stamp = cx.own_stamp_on;
    s.corridor_on = cx.corr_on;
    if (cx.corr_on)
        for (std::size_t c = 0; c < cx.corr.size(); ++c)
            if (cx.corr[c] == cx.corr_gen) s.corridor.push_back(static_cast<int>(c));
    s.sources = sources;
    s.goals = cx.marked_goals;
    for (std::size_t c : cx.marked_own_sites) s.own_via_sites.push_back(static_cast<int>(c));
    // A heuristic that an earlier search of this net built, and that this one takes over.
    if (cx.hcache_valid && cx.hcache_key == make_hcache_key(cx, net, rx0, ry0, rx1, ry1, false))
        s.heuristic_sources = log.heuristic_sources;
}

WaveResult GridRouter::wave_result(const Ctx& cx, bool found, const std::vector<int>& path, long long expansions) {
    WaveResult r;
    r.found = found;
    r.expansions = expansions;
    if (found) {
        r.path = path;
        r.cost = cx.nodes.get_idx(static_cast<std::size_t>(path.back())).g;
    }
    return r;
}

void GridRouter::finish_wave_record(WaveRecord& rec, std::vector<WaveLog>& logs) {
    WaveCapture& cap = *opt_.wave_capture;
    rec.wave = cap.wave;
    if (out_of_time()) {
        cap.error = "the run was stopped in the wave to record";
        return;
    }
    for (WaveLog& log : logs) {
        if (log.unsupported) {
            cap.error = "the wave has a search with barred cells or special limits, which the format does not hold";
            return;
        }
        for (WaveSearch& s : log.searches) rec.searches.push_back(std::move(s));
    }
    if (cap.sink) cap.sink(rec);
    cap.recorded = true;
}

void GridRouter::load_wave_state(const WaveRecord& rec) {
    pass_index_ = rec.pass;
    hard_ = false;
    pres_ = rec.pressure;
    via_cost_ = rec.via_cost;
    soft_margin_on_ = rec.soft_margin;
    penalised_ = rec.penalised;
    for (std::size_t n = 0; n < states_.size(); ++n) {
        if (net_stamped_[n]) stamp_net(static_cast<int>(n), -1);
        states_[n].conns.clear();
    }
    for (const WaveRoute& route : rec.routes) {
        NetState& st = states_[static_cast<std::size_t>(route.net)];
        for (const WaveConnection& c : route.connections) st.conns.push_back({c.nodes, c.narrow});
        if (route.stamped) stamp_net(route.net, +1);
    }
    // The routes give the counts already. The maps of the record decide, so that a changed cell
    // reaches the searches.
    for (std::size_t i = 0; i < count_.size(); ++i) {
        const std::size_t c = i % layer_cells_;
        const int x = static_cast<int>(c % static_cast<std::size_t>(nx_)), y = static_cast<int>(c / static_cast<std::size_t>(nx_));
        if (count_[i] != rec.count[i]) add_count(i, c, x, y, rec.count[i] - count_[i]);
        if (count_m_[i] != rec.margin[i]) add_count_m(i, c, x, y, rec.margin[i] - count_m_[i]);
        set_history(i, rec.history[i]);
    }
    grid_stamp_.flush();
    ++map_epoch_;
}

WaveResult GridRouter::replay_search(Ctx& cx, const WaveSearch& s) {
    // As in a replica, no other device or thread may help: this is the CPU reference.
    cx.spec_record = true;
    mark_net_terms(cx, s.net);
    if (s.own_stamp) mark_own_stamp(cx, s.net, states_[static_cast<std::size_t>(s.net)]);
    clear_flag(cx, cx.marked_goals, kFlagGoal);
    for (int n : s.goals) set_flag(cx, cx.marked_goals, n, kFlagGoal);
    for (int c : s.own_via_sites) mark_own_site(cx, static_cast<std::size_t>(c));
    cx.no_track_layers = s.no_track_layers;
    cx.corr_on = s.corridor_on;
    if (s.corridor_on) {
        if (++cx.corr_gen == 0) {
            std::fill(cx.corr.begin(), cx.corr.end(), 0);
            cx.corr_gen = 1;
        }
        for (int c : s.corridor) cx.corr[static_cast<std::size_t>(c)] = cx.corr_gen;
    }
    const auto [x0, y0, x1, y1] = s.window;
    if (!s.heuristic_sources.empty()) activate_coarse_heuristic(cx, s.net, s.heuristic_sources, x0, y0, x1, y1, false);
    const long long e0 = cx.expansions;
    std::vector<int> path;
    const bool found = search_window(cx, s.net, s.sources, Box{}, x0, y0, x1, y1, path);
    WaveResult r = wave_result(cx, found, path, cx.expansions - e0);
    cx.corr_on = false;
    cx.no_track_layers = 0;
    clear_own_stamp(cx);
    return r;
}

WaveReplay GridRouter::replay_wave(const WaveRecord& rec, const WaveKernel& kernel) {
    RouteResult res;
    if (!prepare(res) || rec.fingerprint != wave_fingerprint())
        throw std::runtime_error("the wave was not recorded from this board with these options");
    if (rec.nets != static_cast<int>(plans_.size()) || rec.count.size() != count_.size() ||
        rec.margin.size() != count_.size() || rec.history.size() != count_.size() || rec.corridor_cells != cnx_ * cny_)
        throw std::runtime_error("the wave record does not fit its own board");
    load_wave_state(rec);
    std::vector<WaveResult> results;
    if (kernel.run) {
        results = kernel.run(rec, {{static_cell_.data(), static_cell_.size()}, {no_via_.data(), no_via_.size()}});
    } else {
        results.resize(rec.searches.size());
        pool_->run(
            results.size(), [&](std::size_t t, std::size_t k) { results[k] = replay_search(worker_ctx(t), rec.searches[k]); },
            [] { return false; });
    }
    WaveReplay out = compare_wave(rec, results, kernel.filter);
    out.grids_match = wave_grid_hash() == rec.grid_hash;
    return out;
}

}  // namespace grid_router

WaveReplay replay_wave(const Board& board, const RouterOptions& opt, const WaveRecord& record, const WaveKernel& kernel) {
    require_routing_input(board);
    grid_router::check_wave_options(opt);
    grid_router::GridRouter r(board, detail::with_margin(opt), opt);
    return r.replay_wave(record, kernel);
}

}  // namespace kr