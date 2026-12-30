// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/estimate.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

#include "router_internal.hpp"

namespace kr {

void grid_router::GridRouter::estimate_dimensions(RouteResult& res) {
    if (opt_.auto_planes || !opt_.plane_specs.empty() || opt_.power_stage_pours || !opt_.zone_families.empty())
        apply_power_planes(res);
    plan_nets();
    plan_existing(res);
    choose_grid_dimensions(res);
    if (!nx_ || !ny_ || !std::isfinite(g_)) return;

    // choose_grid adds two half-diagonals to each positive excess.
    // Even the smallest positive excess therefore reaches a neighbouring cell.
    bool track = false, neck = false, has_neck = false;
    bool wide = policy_.keep_away_hard_active || policy_.dru_active;
    double smallest = std::numeric_limits<double>::infinity(), largest = 0;
    for (const auto& p : plans_) {
        if (!p.routable) continue;
        ++res.nets_to_route;
        res.connections += p.fanout ? p.fanout_count : std::max(0, p.on_board - 1);
        const double extra = (p.w - w_def_) / 2 + (p.c - c_def_);
        track |= extra > 1e-9;
        neck |= p.c - c_def_ > 1e-9;
        has_neck |= p.has_neck;
        wide |= p.w != w_def_ || p.c != c_def_;
        largest = std::max(largest, extra);
        if (p.has_neck) largest = std::max(largest, p.c - c_def_);
        for (double x : {extra, p.c - c_def_})
            if (x > 1e-9) smallest = std::min(smallest, x);
    }

    // Mirror build_coarse and allocate, including the one-worker floor.
    const std::size_t sites = static_cast<std::size_t>(nx_) * ny_;
    const std::size_t cells = sites * nl_;
    detail::PagedScratchInput in;
    in.nx = nx_;
    in.ny = ny_;
    in.nl = nl_;
    const auto minimum = opt_.global_route && opt_.global_min_cells > 0 ? opt_.global_min_cells : kCorridorMinCells;
    if (sites >= minimum) {
        in.cf = std::max(3, static_cast<int>(std::lround(1000.0 / g_)));
        in.cnx = (nx_ - 1) / in.cf + 1;
        in.cny = (ny_ - 1) / in.cf + 1;
    }
    in.hsx = ((nx_ - 1) >> kHeurShift) + 1;
    in.hsy = ((ny_ - 1) >> kHeurShift) + 1;
    // The automatic option retains the 16-thread StudyPC reference on every host.
    in.want = opt_.threads ? opt_.threads : 16;
    in.want = std::min(in.want, std::max(1, res.nets_to_route));
    if (!opt_.first_pass_at_once && !opt_.wide_batch) in.want = std::min(in.want, std::max(1, opt_.batch_size));
    in.occ_tables = static_cast<int>(track) + static_cast<int>(neck);
    in.global_route = opt_.global_route;
    in.worker_heur = opt_.wide_batch || opt_.parallel_endgame || opt_.rnd_decompose || opt_.explain_unrouted;
    // Larger budgets cannot increase the pool past its 256-worker cap.
    in.max_scratch_mb = std::min(opt_.max_scratch_mb, static_cast<double>(cells) * 65536.0 / 1048576.0);
    in.force_paged = opt_.force_paged_scratch;
    in.node_sizeof = sizeof(NodeRec);
    if (opt_.allow_partial_vias && nl_ > 1 && !b_.vias.empty()) in.node_sizeof += sizeof(Ctx::PartialViaMeta);
    in.site_sizeof = sizeof(SiteRec);
    in.occ_sizeof = sizeof(Ctx::OccMemo);
    const auto plan = detail::plan_paged_scratch(in);
    res.workers = plan.workers;
    res.scratch_tiles.scratch_mode = plan.use_paged ? "paged" : "flat";

    // Keep the pre-route capacities in a single provisional phase. No cell is visited.
    auto& m = res.phases.emplace_back().memory;
    // static_cell, edge_slot, count/count_m, stamp_mark, hist and optional near_gap.
    const auto node = sizeof(uint32_t) + sizeof(int32_t) + 2 * sizeof(uint16_t) + sizeof(uint8_t) +
                      sizeof(float) + (smallest < largest - 1e-9 ? sizeof(float) : 0);
    // no_via, site_occ, site_m_nz, three block counts and cfree.
    const auto blocks = static_cast<std::size_t>((nx_ + 7) / 8) * ((ny_ + 7) / 8);
    m.grid_bytes = node * cells + (sizeof(uint8_t) + 2 * sizeof(uint16_t)) * sites +
                   (2 * sizeof(uint16_t) + sizeof(uint32_t)) * blocks +
                   sizeof(uint32_t) * nl_ * in.cnx * in.cny;
    if (track || has_neck) m.grid_bytes += class_words(cells) * sizeof(ClassSlots);
    // allocate_exact_index doubles the block side until at most a million buckets remain.
    int side = 8;
    while (side < 1024 && static_cast<std::size_t>((nx_ + side - 1) / side) * ((ny_ + side - 1) / side) * nl_ > 1000000)
        side *= 2;
    const auto bx = (nx_ + side - 1) / side;
    const auto by = (ny_ + side - 1) / side;
    const auto buckets = static_cast<std::size_t>(bx) * by;
    const auto words = static_cast<std::size_t>((bx + 63) / 64) * by;
    const auto track_bucket = sizeof(exact_simd::ExactDefBucket) + (wide ? sizeof(exact_simd::ExactWideBucket) : 0);
    m.grid_bytes += buckets * (nl_ * track_bucket + sizeof(exact_simd::ExactViaBucket)) +
                    words * sizeof(uint64_t) * (1 + nl_ * (wide ? 2 : 1));
    const std::size_t workers = plan.workers;
    // The planner budgets a warm slab for the fine backward heuristic. Flat
    // contexts instead use a complete array of 64-byte lines, eight cells each.
    const std::size_t fine = ((static_cast<std::size_t>(nx_) + 7) / 8) * 64 * ny_ * nl_;
    const std::size_t squares = static_cast<std::size_t>(in.hsx) * in.hsy * nl_;
    const std::size_t corners = static_cast<std::size_t>(in.hsx + 1) * (in.hsy + 1) * nl_;
    const auto heuristic = plan.use_paged ? plan.heur_bytes_per_ctx : fine + 32 * squares + 8 * corners;
    m.heuristic_bytes = (in.worker_heur ? workers : 1) * heuristic;
    const auto slabs = plan.per_ctx_estimate_bytes - plan.worker_fixed_bytes;
    const auto flat = cells * in.node_sizeof + sites * in.site_sizeof;
    m.scratch_bytes = workers * (plan.coarse_bytes_per_ctx + (plan.use_paged ? slabs + plan.dir_bytes_per_ctx : flat));
}

namespace {

// Generated by tools/fit_estimate.py. The bounds are offsets in log space.
struct Model {
    double intercept, connections, cells, low, high;
};

constexpr Model time_fit{-3.9165046474, 1.5480942629, 0.5011988708, -1.421, 2.336};

// Two search memo tables. Each set holds four entries (128-bit key, sequence,
// state and padding). The other 13 MiB is the measured process and board cost
// on the small inputs. See the item 292 record for the dynamic terms.
constexpr double mib = 1048576.0;
constexpr double memo_mib = 2.0 * 65536 * detail::SearchTable::kWays * 32 / mib;

}  // namespace

EstimateRange EstimateStorage::peak_mib(std::int64_t count, int layers, double pitch, double time_limit_s) const {
    if (count < 1 || layers < 1 || workers < 1 || nets < 0 || !std::isfinite(pitch) || pitch <= 0 ||
        !std::isfinite(time_limit_s) || time_limit_s < 0)
        throw std::invalid_argument("invalid memory probe");
    const auto cells = static_cast<double>(count);
    const double sites = cells / layers;
    const auto pool = static_cast<double>(workers);
    const double density = 1000.0 * static_cast<double>(pads) / sites;
    const double jobs = nets / pool;
    const double base = memo_mib + static_cast<double>(grid_bytes) / mib;
    const double scratch = static_cast<double>(scratch_bytes) / mib;
    const double tables = static_cast<double>(heuristic_bytes) / mib;
    double point = base + 13.0;
    if (paged) {
        // Slabs are committed on first touch. Sparse boards do not fill all pools.
        const double fill = std::min(1.0, 2.8 * std::pow(density, 1.25));
        // During a search the working set can grow beyond the retained slabs.
        // Express this transient storage and the queues as a fraction of a full
        // NodeRec/SiteRec grid per worker. The fraction grows with nets per worker.
        const double full = (16.0 * cells + 8.0 * sites) * pool / mib;
        double extra = 0.5 + 0.125 * std::min(4.0, std::log2(std::max(1.0, jobs / 32.0)));
        // A short deadline curtails the searches that fill new tiles. On the
        // bounded runs the fitted additional footprint is 64 tiles of 32 x 32
        // sites per worker per second of budget. Keep the warm pool intact.
        if (time_limit_s > 0) extra = std::min(extra, 65536.0 * time_limit_s / sites);
        point += fill * (scratch + tables + extra * full);
    } else {
        // A worker only allocates its context when it takes a net. Model the
        // active count from the net count and search area. Clamp to the pool.
        const double scale = std::clamp(100.0 / pitch, 0.0, 2.0);
        const double load = nets * std::min(1.0, sites / 65536.0) * std::pow(std::min(1.0, scale), 2.5);
        const double active = std::clamp(std::round(load), 1.0, pool);
        point += (scratch + 0.65 * tables) * active / pool;
        // Additional bytes per active worker and node. These are empirical
        // costs for lazy tables, repair and retained search queues.
        const double fine = std::max(0.0, scale - 1.0);
        const double extra = 8.5 * std::max(0, layers - 4) + 35.0 * fine * fine +
                             4.5 * std::clamp(jobs - 4.0, 0.0, 12.0) * 2.0 / layers +
                             4.0 * std::min(density, 5.0) * std::min(1.0, jobs / 3.0);
        point += extra * active * cells / mib;
    }
    // Show the fixed storage and the effect of an eight-direction edge
    // cache at every cell plus a flood generation array on each worker.
    return {base, point, point + (8.0 * sizeof(int32_t) + sizeof(uint32_t) * pool) * cells / mib};
}

namespace {

EstimateRange predict(const Model& model, double connections, double cells) {
    const double center = model.intercept + model.connections * connections + model.cells * cells;
    return {std::exp(center + model.low), std::exp(center), std::exp(center + model.high)};
}

double clean(double value) {
    // At six decimal places, a tiny negative number would otherwise print as -0.000000.
    if (!std::isfinite(value)) throw std::invalid_argument("non-finite estimate");
    return std::abs(value) < 0.0000005 ? 0.0 : value;
}

void write_range(std::ostream& out, const EstimateRange& range, bool json) {
    if (json)
        out << "{\"low\":" << clean(range.low) << ",\"point\":" << clean(range.point)
            << ",\"high\":" << clean(range.high) << '}';
    else
        out << clean(range.point) << " [" << clean(range.low) << " .. " << clean(range.high) << ']';
}

}  // namespace

RouteResourceEstimate estimate_route_resources(const Board& board, const RouterOptions& options) {
    const auto layers = board.layers.size();
    // Even an infinitely coarse pitch must fit the five border cells on each axis.
    if (layers == 0 || !std::isfinite(options.grid_um) || options.grid_um < 0 ||
        !std::isfinite(options.max_cells) || options.max_cells < 36.0 * static_cast<double>(layers) ||
        options.max_cells > std::numeric_limits<int>::max() || options.threads < 0 ||
        !std::isfinite(options.max_scratch_mb) || options.max_scratch_mb < 0 ||
        !std::isfinite(options.min_clearance_um) || options.min_clearance_um < 0)
        throw std::invalid_argument("invalid layer count, grid, clearance, thread count, scratch budget or cell limit");

    grid_router::GridRouter router(board, detail::with_margin(options), options);
    RouteResult grid;
    router.estimate_dimensions(grid);
    if (!std::isfinite(grid.grid_um)) throw std::invalid_argument("grid pitch overflow");
    if (grid.grid_nx == 0 || grid.grid_ny == 0)
        throw std::invalid_argument("estimate needs a board outline or pad copper");
    const int nl = static_cast<int>(layers);
    const auto cells = static_cast<std::int64_t>(grid.grid_nx) * grid.grid_ny * nl;
    const auto connections = grid.connections;
    const double x = std::log1p(static_cast<double>(connections) / 16.0);
    const double z = std::log1p(static_cast<double>(cells) / 100000.0);
    const bool outside = cells < 80802 || cells > 16274180 || nl < 2 || nl > 10 || connections > 1458 ||
                         (options.threads != 0 && options.threads != 16) || options.large_pages ||
                         options.grid_um != 0 || options.time_limit_s != 0 || options.portfolio != 1 ||
                         options.speculate != 1 || !options.escape_planner || options.max_scratch_mb != 2048;
    const auto& m = grid.phases.back().memory;
    const EstimateStorage storage{grid.workers, grid.nets_to_route, board.pads.size(),
                                  grid.scratch_tiles.scratch_mode == "paged", m.grid_bytes,
                                  m.scratch_bytes, m.heuristic_bytes};
    return {grid.grid_nx, grid.grid_ny, nl, cells, connections, grid.grid_um,
            storage.peak_mib(cells, nl, grid.grid_um, options.time_limit_s), predict(time_fit, x, z),
            outside, outside || connections == 0, storage};
}

std::string estimate_json(const RouteResourceEstimate& e) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6) << std::boolalpha
        << "{\"cols\":" << e.cols << ",\"rows\":" << e.rows << ",\"layers\":" << e.layers
        << ",\"cells\":" << e.cells << ",\"connections\":" << e.connections
        << ",\"grid_um\":" << clean(e.grid_um) << ",\"peak_mib\":";
    write_range(out, e.peak_mib, true);
    out << ",\"seconds\":";
    write_range(out, e.seconds, true);
    out << ",\"machine\":\"StudyPC\",\"out_of_domain\":" << e.out_of_domain
        << ",\"low_confidence\":" << e.low_confidence << ",\"records\":[\"" << e.demos << "\",\"" << e.krt << "\"]}";
    return out.str();
}

std::string estimate_text(const RouteResourceEstimate& e) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6)
        << "Grid " << e.cols << " x " << e.rows << " x " << e.layers << " layers, " << e.cells
        << " cells at " << clean(e.grid_um) << " um, " << e.connections << " connections\nPeak memory (MiB) ";
    write_range(out, e.peak_mib, false);
    out << "\nReference PC time (s) ";
    write_range(out, e.seconds, false);
    out << "\nBased on reference PC measurements of KiCad demos and the routing corpus";
    if (e.low_confidence) out << ", low confidence";
    if (e.out_of_domain) out << ", outside fitted domain";
    return out.str() + '\n';
}

}  // namespace kr
