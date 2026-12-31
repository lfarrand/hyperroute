// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal_explain_unrouted.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "kr/unrouted_explain.hpp"
#include "scheduler.hpp"

namespace kr::metal_explain {
#if !defined(__APPLE__) || defined(KR_EXPLAIN_CPU_ONLY)
bool detail::dispatch(const Grid&, const std::vector<Search>&, const ExplainBatch&, std::size_t,
                      std::vector<Result>&) {
    return false;
}
#endif

namespace {
using detail::Result;

uint32_t volume(ExplainWindow w) {
    if (w.columns <= 0 || w.rows <= 0 || w.layers <= 0 ||
        uint64_t(w.columns) * w.rows > UINT32_MAX / uint32_t(w.layers))
        throw std::invalid_argument("invalid explanation grid dimensions");
    return uint32_t(w.columns) * w.rows * w.layers;
}

ExplainWindow validate(const Grid& grid, const Search& s) {
    const auto w = s.size;
    const uint32_t n = volume(w);
    if (s.net_id < 0 || s.x < 0 || s.y < 0 || s.layer < 0 ||
        s.x > grid.size.columns - w.columns || s.y > grid.size.rows - w.rows ||
        s.layer > grid.size.layers - w.layers)
        throw std::invalid_argument("invalid explanation request");
    for (const auto* pads : {&s.sources, &s.targets})
        for (auto i : *pads)
            if (i >= n) throw std::invalid_argument("terminal outside explanation window");
    // Quantisation affects scratch space only. Never make padding traversable.
    auto round_up = [](int v) { return v > INT32_MAX - 7 ? v : (v + 7) & ~7; };
    return {round_up(w.columns), round_up(w.rows), w.layers};
}

// Independent queue oracle. Mark on enqueue, including rejected neighbours,
// so a blocker bordering several reached cells contributes exactly once.
Result sequential(const Grid& grid, const Search& s) {
    Result r;
    if (s.sources.empty() || s.targets.empty()) return r;
    const uint32_t n = volume(s.size), width = s.size.columns, plane = width * s.size.rows;
    std::vector<uint8_t> seen(n);
    std::vector<uint32_t> queue;
    auto flood = [&](bool ignore_copper) {
        std::fill(seen.begin(), seen.end(), std::uint8_t{0});
        queue.clear();
        auto visit = [&](uint32_t i) {
            if (seen[i]) return;
            const auto j = detail::index(grid, s, i % width, i % plane / width, i / plane);
            const auto& cell = grid.cells[j];
            if (cell.net_id == empty || cell.net_id == s.net_id || (ignore_copper && cell.net_id != fixed)) {
                seen[i] = 1;
                queue.push_back(i);
                return;
            }
            seen[i] = 2;
            if (ignore_copper) return;
            ++r.count;
            auto key = [&](uint32_t k) {
                const auto& c = grid.cells[k];
                return std::tuple(c.net_id, c.obstacle_id, k);
            };
            if (r.blocker == detail::none || key(j) < key(r.blocker)) r.blocker = j;
            if (r.gap == detail::none || std::tie(cell.gap_nm, j) < std::tie(grid.cells[r.gap].gap_nm, r.gap))
                r.gap = j;
        };
        for (auto i : s.sources) visit(i);
        for (std::size_t head = 0; head < queue.size(); ++head) {
            const uint32_t i = queue[head];
            if (i % width) visit(i - 1);
            if (i % width + 1 < width) visit(i + 1);
            if (i % plane >= width) visit(i - width);
            if (i % plane < plane - width) visit(i + width);
            if (i >= plane) visit(i - plane);
            if (i < n - plane) visit(i + plane);
        }
        return std::any_of(s.targets.begin(), s.targets.end(), [&](auto i) { return seen[i] == 1; });
    };
    if (flood(false)) return {1, 1};
    r.ignoring_copper = flood(true);
    return r;
}

Witness witness(const Grid& grid, uint32_t i) {
    const auto& c = grid.cells.at(i);
    const uint32_t row = i / grid.size.columns;
    return {c.net_id, c.obstacle_id, i, c.gap_nm,
            grid.x_nm + int64_t(i % grid.size.columns) * grid.pitch_nm,
            grid.y_nm + int64_t(row % grid.size.rows) * grid.pitch_nm, int(row / grid.size.rows)};
}

std::string quote(const std::string& value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << '"';
    for (unsigned char c : value) {
        if (c < 32) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c);
        else {
            if (c == '"' || c == '\\') out << '\\';
            out << c;
        }
    }
    return out.str() + '"';
}

// Keep the CLI's pad/kind/stage, units and scope wording. Frontier counts are
// not path conflicts. Report them separately without inventing path metrics.
void append(Report& report, const Grid& grid, const Search& s, Result r) {
    const bool missing = s.sources.empty() || s.targets.empty();
    const Kind kind = missing ? Kind::NoTerminal : r.reached ? Kind::Reachable
                        : r.ignoring_copper ? Kind::OtherNets : Kind::Static;
    constexpr const char* labels[] = {"reachable", "blocked by other nets", "static", "no terminal"};
    const char* label = labels[static_cast<unsigned>(kind)];
    // A negotiation stage may contain an old, unproven full-board claim.
    const std::string stage = verify_explanation_text_wording(s.stage, false, false).empty()
                                  ? s.stage : "marked unreachable during negotiation";
    Explanation e{s.net_order_index, kind, 0, {}, {}};
    if (!missing && !r.reached) {
        e.frontier_cells = r.count;
        e.blocker = witness(grid, r.blocker);
        e.bottleneck = witness(grid, r.gap);
    }
    auto origin = witness(grid, detail::index(grid, s, 0, 0, 0));
    auto end = witness(grid, detail::index(grid, s, s.size.columns - 1, s.size.rows - 1, 0));
    const auto scope = make_scoped_no_core_explanation(missing ? "no_terminal_pad_access" : "window_reachability",
        {origin.x_nm / 1000., origin.y_nm / 1000., end.x_nm / 1000., end.y_nm / 1000., true});
    auto where = e.blocker.value_or(origin);
    if (!e.blocker && !s.sources.empty()) {
        const auto i = *std::min_element(s.sources.begin(), s.sources.end());
        const auto row = i / s.size.columns;
        where = witness(grid, detail::index(grid, s, i % s.size.columns, row % s.size.rows, row / s.size.rows));
    }
    std::ostringstream text, json;
    for (auto* out : {&text, &json}) {
        out->imbue(std::locale::classic());
        *out << std::fixed << std::setprecision(3);
    }
    text << "  " << s.net << " " << s.pad << " at (" << where.x_nm / 1e6 << ", " << where.y_nm / 1e6
         << ") mm: " << label;
    json << (report.results.empty() ? "" : ", ") << "{\"pad\": " << quote(s.pad) << ", \"kind\": " << quote(label)
         << ", \"stage\": " << quote(stage) << ", \"x_mm\": " << where.x_nm / 1e6 << ", \"y_mm\": " << where.y_nm / 1e6
         << ", \"net\": " << quote(s.net) << ", \"net_id\": " << s.net_id << ", \"net_order_index\": " << s.net_order_index
         << ", \"frontier_cells\": " << e.frontier_cells << ", \"blockers\": [";
    auto write = [&](const Witness& w) {
        json << "{\"net_id\": " << w.net_id << ", \"obstacle_id\": " << w.obstacle_id
             << ", \"cell_idx\": " << w.cell_idx << ", \"gap_nm\": " << w.gap_nm
             << ", \"x_nm\": " << w.x_nm << ", \"y_nm\": " << w.y_nm << ", \"layer\": " << w.layer << "}";
    };
    if (e.blocker) {
        const auto& b = *e.blocker;
        const auto& g = *e.bottleneck;
        text << "; blockers: " << b.net_id << " (obstacle " << b.obstacle_id << ", cell " << b.cell_idx
             << "); frontier: " << e.frontier_cells << "; gap: " << g.gap_nm << " nm at (" << g.x_nm
             << ", " << g.y_nm << ") nm, layer " << g.layer;
        write(b);
    }
    json << "], \"bottleneck\": ";
    if (e.bottleneck) write(*e.bottleneck);
    else json << "null";
    json << ", \"scoped_core\": " << scoped_core_to_json(scope) << "}";
    text << "; lost: " << stage << "; scope: " << scoped_core_to_text(scope) << "\n";
    report.results.push_back(e);
    report.text += text.str();
    report.json += json.str();
}
}  // namespace

Report explain(const Grid& grid, const std::vector<Search>& requests, Options opt) {
    if (volume(grid.size) != grid.cells.size() || grid.pitch_nm <= 0 ||
        grid.x_nm > INT64_MAX - int64_t(grid.size.columns - 1) * grid.pitch_nm ||
        grid.y_nm > INT64_MAX - int64_t(grid.size.rows - 1) * grid.pitch_nm ||
        std::any_of(grid.cells.begin(), grid.cells.end(), [](Cell c) { return c.net_id < empty; }))
        throw std::invalid_argument("invalid frozen explanation grid");
    std::vector<ExplainWindow> windows;
    for (const auto& s : requests) windows.push_back(validate(grid, s));
    const auto batches = group_explain_windows(windows);
    Report report;
    report.window_buckets = batches.size();
    std::vector<Result> results(requests.size());
    std::vector<std::size_t> order(requests.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        return requests[a].net_order_index < requests[b].net_order_index;
    });
    std::vector<std::size_t> cpu;
    if (opt.backend == Backend::Metal) {
        for (const auto& batch : batches) {
            const auto w = batch.window;
            if (uint64_t(w.columns) * w.rows <= opt.max_window_cells / uint32_t(w.layers) &&
                detail::dispatch(grid, requests, batch, opt.max_bucket_bytes, results)) {
                report.gpu_searches += batch.indices.size();
            } else {
                cpu.insert(cpu.end(), batch.indices.begin(), batch.indices.end());
            }
        }
        report.cpu_fallback_searches = cpu.size();
    }
    auto run = [&](std::size_t i) { results[i] = sequential(grid, requests[i]); };
    if (opt.backend == Backend::Sequential) {
        for (auto i : order) run(i);
    } else {
        const auto& jobs = opt.backend == Backend::Metal ? cpu : order;
        if (!jobs.empty()) {
            WorkerPool pool(std::min(opt.workers, jobs.size()));
            pool.run(jobs.size(), [&](std::size_t, std::size_t k) { run(jobs[k]); }, [] { return false; });
        }
    }
    report.text = "unrouted connections, explained:\n";
    report.json = "[";
    for (auto i : order) append(report, grid, requests[i], results[i]);
    report.json += "]";
    return report;
}
}  // namespace kr::metal_explain
