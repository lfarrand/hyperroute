// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hip_explain_unrouted.hpp"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <locale>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "scheduler.hpp"

namespace kr::hip_explain {
namespace {

int volume(ExplainWindow w) {
    constexpr int max = std::numeric_limits<int>::max();
    if (w.columns <= 0 || w.rows <= 0 || w.layers <= 0 || w.columns > max / w.rows ||
        w.columns * w.rows > max / w.layers)
        throw std::invalid_argument("invalid explanation grid size");
    return w.columns * w.rows * w.layers;
}

void validate_grid(const Grid& g) {
    if (static_cast<std::size_t>(volume(g.size)) != g.cells.size() || g.pitch_nm <= 0)
        throw std::invalid_argument("invalid explanation grid");
    const auto fits = [&](std::int64_t base, int count) {
        const auto max = std::numeric_limits<std::int64_t>::max();
        return count == 1 || (g.pitch_nm <= max / (count - 1) && base <= max - g.pitch_nm * (count - 1));
    };
    if (!fits(g.x_nm, g.size.columns) || !fits(g.y_nm, g.size.rows))
        throw std::invalid_argument("explanation coordinate overflow");
    for (const Cell& c : g.cells) {
        if (c.object < Object::Empty || c.object > Object::LayerLimit || c.net_id < -1 ||
            (c.object != Object::Empty && c.obstacle_id < 0) || (c.object == Object::Copper && c.net_id < 0))
            throw std::invalid_argument("invalid explanation obstacle");
    }
}

void validate_window(const Grid& g, const Window& w) {
    const int n = volume(w.size);
    if (w.x < 0 || w.x > g.size.columns - w.size.columns || w.y < 0 || w.y > g.size.rows - w.size.rows ||
        w.layer < 0 || w.layer > g.size.layers - w.size.layers || w.net_id < 0 ||
        w.source < 0 || w.source >= n || w.target < 0 || w.target >= n)
        throw std::invalid_argument("invalid explanation window or pad");
}

int board_cell(const Grid& g, const Window& w, int i) {
    const int row = i / w.size.columns;
    return w.x + i % w.size.columns + g.size.columns *
        (w.y + row % w.size.rows + g.size.rows * (w.layer + row / w.size.rows));
}

// Independent FIFO oracle. A blocked cell is marked at its first encounter,
// so a contact from several reachable directions counts only once.
detail::Frontier flood(const Grid& g, const Window& w, bool bare) {
    detail::Frontier result;
    const int width = w.size.columns, plane = width * w.size.rows, n = volume(w.size);
    std::vector<unsigned char> seen(n);
    std::vector<int> queue;
    auto visit = [&](int i) {
        if (seen[i]) return;
        seen[i] = 1;
        const int id = board_cell(g, w, i);
        const Cell& c = g.cells[id];
        const bool copper = c.object == Object::Copper;
        if (c.object == Object::Empty || (copper && bare) ||
            ((copper || c.object == Object::Pad) && c.net_id == w.net_id)) {
            queue.push_back(i);
        } else if (bare || copper) {
            result.cells.push_back(id);
        }
    };
    visit(w.source);
    for (std::size_t head = 0; head < queue.size(); ++head) {
        const int i = queue[head];
        if (i == w.target) return {};
        if (i % width != 0) visit(i - 1);
        if (i % width + 1 < width) visit(i + 1);
        if (i % plane >= width) visit(i - width);
        if (i % plane < plane - width) visit(i + width);
        if (i >= plane) visit(i - plane);
        if (i < n - plane) visit(i + plane);
    }
    result.status = bare ? Status::Static : Status::BlockedByOtherNets;
    return result;
}

detail::Frontier oracle(const Grid& g, const Window& w) {
    auto frozen = flood(g, w, false);
    if (frozen.status == Status::Reachable) return frozen;
    auto bare = flood(g, w, true);
    if (bare.status == Status::Static) return bare;
    return frozen;
}

Explanation merge(const Grid& g, const Search& s, detail::Frontier& result) {
    const auto key = [&](int i) { return std::tuple{g.cells[i].net_id, g.cells[i].obstacle_id, i}; };
    auto& cells = result.cells;
    std::sort(cells.begin(), cells.end(), [&](int a, int b) { return key(a) < key(b); });
    int id = result.bottleneck;
    if (id < 0) id = cells.empty() ? board_cell(g, s.window, s.window.source) : cells.front();
    const int row = id / g.size.columns;
    Explanation e{s.net_order_index, s.window.net_id, s.pad, result.status,
                  g.x_nm + (id % g.size.columns) * g.pitch_nm,
                  g.y_nm + (row % g.size.rows) * g.pitch_nm, row / g.size.rows, {}};
    for (int i : cells) {
        const auto& c = g.cells[i];
        if (e.blockers.empty() || e.blockers.back().net_id != c.net_id ||
            e.blockers.back().obstacle_id != c.obstacle_id)
            e.blockers.push_back({c.net_id, c.obstacle_id, i, c.object, 0});
        ++e.blockers.back().cells;
    }
    return e;
}

// Use the CLI's escaping, units and explanation vocabulary. This window
// diagnostic has boundary contacts, not a routed path or a scoped UNSAT core.
std::string quote(const std::string& value) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << '"';
    for (unsigned char c : value) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c < 0x20) out << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c);
        else out << c;
    }
    out << '"';
    return out.str();
}

std::string mm(std::int64_t nm) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(3) << (static_cast<double>(nm) / 1000.0) / 1000.0;
    return out.str();
}

void format(const Grid& g, Report& report) {
    constexpr const char* objects[] = {"empty", "copper", "pad", "keepout", "hole",
                                       "board_edge", "via_rule", "layer_limit"};
    const auto name = [&](int id) {
        if (id < 0) return std::string{};
        if (static_cast<std::size_t>(id) < g.net_names.size()) return g.net_names[id];
        return std::to_string(id);
    };
    std::ostringstream json, text;
    json.imbue(std::locale::classic());
    text.imbue(std::locale::classic());
    json << "[";
    text << "unrouted connections, explained:\n";
    bool first = true;
    for (const auto& e : report.explanations) {
        const char* kind = e.status == Status::Reachable ? "reachable" :
                           e.status == Status::Static ? "static" : "blocked by other nets";
        const auto x = mm(e.x_nm), y = mm(e.y_nm);
        json << (first ? "" : ", ") << "{\"net\": " << quote(name(e.net_id))
             << ", \"net_order_index\": " << e.net_order_index << ", \"pad\": " << quote(e.pad)
             << ", \"kind\": " << quote(kind) << ", \"stage\": \"frozen window\""
             << ", \"x_mm\": " << x << ", \"y_mm\": " << y << ", \"x_nm\": " << e.x_nm
             << ", \"y_nm\": " << e.y_nm << ", \"layer\": " << e.layer << ", \"blockers\": [";
        first = false;
        text << "  " << name(e.net_id) << " " << e.pad << " at (" << x << ", " << y << ") mm: " << kind;
        if (!e.blockers.empty()) text << "; blockers:";
        for (std::size_t i = 0; i < e.blockers.size(); ++i) {
            const auto& b = e.blockers[i];
            const auto net = name(b.net_id);
            const auto object = objects[static_cast<int>(b.object)];
            json << (i ? ", " : "") << "{\"net\": " << quote(net) << ", \"cells\": " << b.cells
                 << ", \"net_id\": " << b.net_id << ", \"obstacle_id\": " << b.obstacle_id
                 << ", \"cell_idx\": " << b.cell_idx << ", \"object\": " << quote(object) << "}";
            text << " " << (net.empty() ? object : net) << " (" << b.cells << ")";
        }
        json << "]}";
        text << "; lost: frozen window\n";
    }
    json << "]";
    report.json = json.str();
    report.text = text.str();
}

}  // namespace

Report explain(const Grid& grid, const std::vector<Search>& searches, Options options) {
    validate_grid(grid);
    std::vector<ExplainWindow> windows;
    windows.reserve(searches.size());
    for (const auto& s : searches) {
        validate_window(grid, s.window);
        windows.push_back(s.window.size);
    }
    const auto batches = group_explain_windows(windows);
    Report report;
    report.window_buckets = batches.size();
    std::vector<detail::Frontier> results(searches.size());
    std::vector<std::size_t> cpu;
    if (options.backend == Backend::Hip) {
#ifdef KR_ENABLE_HIP_EXPLAIN_UNROUTED
        detail::DeviceGrid device;
#endif
        for (const auto& batch : batches) {
#ifdef KR_ENABLE_HIP_EXPLAIN_UNROUTED
            if (static_cast<std::size_t>(volume(batch.window)) <= options.max_gpu_cells &&
                device.run(grid, searches, batch, results)) {
                report.gpu_searches += batch.indices.size();
                continue;
            }
#endif
            cpu.insert(cpu.end(), batch.indices.begin(), batch.indices.end());
        }
        report.cpu_fallback_searches = cpu.size();
    } else {
        cpu.resize(searches.size());
        std::iota(cpu.begin(), cpu.end(), std::size_t{0});
    }
    auto run = [&](std::size_t, std::size_t k) {
        const auto i = cpu[k];
        results[i] = oracle(grid, searches[i].window);
    };
    if (options.backend == Backend::Sequential) {
        for (std::size_t i = 0; i < cpu.size(); ++i) run(0, i);
    } else if (!cpu.empty()) {
        WorkerPool pool(std::min(options.workers, cpu.size()));
        pool.run(cpu.size(), run, [] { return false; });
    }
    report.explanations.reserve(searches.size());
    for (std::size_t i = 0; i < searches.size(); ++i)
        report.explanations.push_back(merge(grid, searches[i], results[i]));
    std::stable_sort(report.explanations.begin(), report.explanations.end(), [](const auto& a, const auto& b) {
        return a.net_order_index < b.net_order_index;
    });
    format(grid, report);
    return report;
}

}  // namespace kr::hip_explain
