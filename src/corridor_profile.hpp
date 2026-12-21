// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Plan item 12 (RouterOptions::profile_corridors): 2D padded-corridor footprints and 8-worker
// disjoint-corridor expansion and span bounds for negotiation passes.
//
// Everything here is deterministic and independent of the worker thread count: each search's
// footprint is built from its coarse corridor, search window or expanded 2D cells dilated by the
// net's Euclidean clearance-and-margin disk, and the routing thread evaluates the pass's
// schedules after sorting searches by (pass_order, attempt_phase, seq).

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

#include "kr/router.hpp"

namespace kr::detail {

struct RowSpan {
    int y = 0;
    int x0 = 0;
    int x1 = -1;
    bool operator==(const RowSpan&) const = default;
};

struct Footprint2D {
    bool full_board = false;
    int bx0 = 0, by0 = 0, bx1 = -1, by1 = -1;  // empty when bx1 < bx0
    std::vector<RowSpan> spans;                // sorted by (y, x0), non-overlapping and non-adjacent
    std::vector<uint64_t> tile_bits;           // 8x8 fine-cell block bitmask when !full_board && bx1 >= bx0

    bool empty() const { return bx1 < bx0; }
};

struct CorridorSearchRec {
    int pass_order = 0;
    int attempt_phase = 0;  // 0 = batch / at-once attempt, 1 = solo reroute
    int seq = 0;            // sequential index within (pass_order, attempt_phase)
    int net = 0;
    long long expansions = 0;  // fine + coarse expansions of this search unit
    uint8_t kind = 0;          // 0 = explicit corridor, 1 = sub-board window, 2 = full-board / failed coarse
    bool strict_confined = false;
    bool domain_confined = false;
    bool expanded_confined = false;
    bool path_confined = false;
    Footprint2D strict_fp;
    Footprint2D domain_fp;
    Footprint2D expanded_fp;
    Footprint2D path_fp;
};

// Per-|dy| horizontal half-width of the Euclidean clearance disk of radius r_um on a g_um grid.
// Uses std::sqrt (IEEE exact-rounded) to match GridRouter::disk_offsets across platforms.
inline std::vector<int> disk_half_widths(double r_um, double g_um, int nx, int ny) {
    if (r_um <= 0.0 || g_um <= 0.0 || nx <= 0 || ny <= 0) return {0};
    const double cells = std::floor(r_um / g_um + 1e-9);
    const int rx = static_cast<int>(std::min(cells, static_cast<double>(nx - 1)));
    const int ry = static_cast<int>(std::min(cells, static_cast<double>(ny - 1)));
    std::vector<int> hw(static_cast<std::size_t>(ry) + 1, 0);
    for (int dy = 0; dy <= ry; ++dy) {
        int best = 0;
        for (int dx = 0; dx <= rx; ++dx) {
            const double d2 = static_cast<double>(dx) * static_cast<double>(dx) +
                              static_cast<double>(dy) * static_cast<double>(dy);
            if (std::sqrt(d2) * g_um <= r_um + 1e-9) best = dx;
        }
        hw[static_cast<std::size_t>(dy)] = best;
    }
    return hw;
}

inline void normalize_spans(int nx, int ny, std::vector<RowSpan>& spans) {
    std::size_t keep = 0;
    for (const auto& s : spans) {
        if (s.y < 0 || s.y >= ny) continue;
        const int x0 = std::max(0, s.x0);
        const int x1 = std::min(nx - 1, s.x1);
        if (x0 <= x1) spans[keep++] = {s.y, x0, x1};
    }
    spans.resize(keep);
    if (spans.empty()) return;
    std::sort(spans.begin(), spans.end(), [](const RowSpan& a, const RowSpan& b) {
        return a.y != b.y ? a.y < b.y : a.x0 < b.x0;
    });
    std::size_t out = 0;
    for (std::size_t i = 0; i < spans.size(); ++i) {
        if (out > 0 && spans[out - 1].y == spans[i].y && spans[out - 1].x1 + 1 >= spans[i].x0) {
            spans[out - 1].x1 = std::max(spans[out - 1].x1, spans[i].x1);
        } else {
            spans[out++] = spans[i];
        }
    }
    spans.resize(out);
}

inline void finalize_footprint(int nx, int ny, Footprint2D& fp) {
    if (fp.spans.empty()) {
        fp.full_board = false;
        fp.bx0 = fp.by0 = 0;
        fp.bx1 = fp.by1 = -1;
        fp.tile_bits.clear();
        return;
    }
    if (fp.spans.size() == static_cast<std::size_t>(ny)) {
        bool all = true;
        for (int y = 0; y < ny; ++y) {
            const RowSpan& s = fp.spans[static_cast<std::size_t>(y)];
            if (s.y != y || s.x0 != 0 || s.x1 != nx - 1) {
                all = false;
                break;
            }
        }
        if (all) {
            fp.full_board = true;
            fp.bx0 = 0;
            fp.by0 = 0;
            fp.bx1 = nx - 1;
            fp.by1 = ny - 1;
            fp.spans.clear();
            fp.tile_bits.clear();
            return;
        }
    }
    fp.full_board = false;
    fp.by0 = fp.spans.front().y;
    fp.by1 = fp.spans.back().y;
    fp.bx0 = nx;
    fp.bx1 = -1;
    for (const auto& s : fp.spans) {
        fp.bx0 = std::min(fp.bx0, s.x0);
        fp.bx1 = std::max(fp.bx1, s.x1);
    }
    const int blk_nx = (nx + 7) >> 3;
    const int blk_ny = (ny + 7) >> 3;
    const std::size_t nbits = static_cast<std::size_t>(blk_nx) * static_cast<std::size_t>(blk_ny);
    fp.tile_bits.assign((nbits + 63) >> 6, 0);
    for (const auto& s : fp.spans) {
        const std::size_t by = static_cast<std::size_t>(s.y >> 3) * static_cast<std::size_t>(blk_nx);
        const int bx0 = s.x0 >> 3;
        const int bx1 = s.x1 >> 3;
        for (int bx = bx0; bx <= bx1; ++bx) {
            const std::size_t bit = by + static_cast<std::size_t>(bx);
            fp.tile_bits[bit >> 6] |= uint64_t{1} << (bit & 63);
        }
    }
}

inline Footprint2D make_full_footprint(int nx, int ny) {
    Footprint2D fp;
    if (nx <= 0 || ny <= 0) return fp;
    fp.full_board = true;
    fp.bx0 = 0;
    fp.by0 = 0;
    fp.bx1 = nx - 1;
    fp.by1 = ny - 1;
    return fp;
}

inline Footprint2D make_box_footprint(int nx, int ny, int rx0, int ry0, int rx1, int ry1, const std::vector<int>& hw) {
    Footprint2D fp;
    if (nx <= 0 || ny <= 0) return fp;
    rx0 = std::max(0, rx0);
    ry0 = std::max(0, ry0);
    rx1 = std::min(nx - 1, rx1);
    ry1 = std::min(ny - 1, ry1);
    if (rx0 > rx1 || ry0 > ry1) return fp;
    const int r = hw.empty() ? 0 : static_cast<int>(hw.size()) - 1;
    const int h0 = hw.empty() ? 0 : hw[0];
    if (rx0 - h0 <= 0 && rx1 + h0 >= nx - 1 && ry0 <= 0 && ry1 >= ny - 1) return make_full_footprint(nx, ny);
    const int y0 = std::max(0, ry0 - r);
    const int y1 = std::min(ny - 1, ry1 + r);
    fp.spans.reserve(static_cast<std::size_t>(y1 - y0 + 1));
    for (int y = y0; y <= y1; ++y) {
        const int dy = y < ry0 ? ry0 - y : (y > ry1 ? y - ry1 : 0);
        const int dx = hw.empty() ? 0 : hw[static_cast<std::size_t>(dy)];
        fp.spans.push_back({y, std::max(0, rx0 - dx), std::min(nx - 1, rx1 + dx)});
    }
    finalize_footprint(nx, ny, fp);
    return fp;
}

inline Footprint2D make_padded_footprint(int nx, int ny, std::vector<RowSpan>& raw, const std::vector<int>& hw) {
    Footprint2D fp;
    if (nx <= 0 || ny <= 0) return fp;
    normalize_spans(nx, ny, raw);
    if (raw.empty()) return fp;
    const int r = hw.empty() ? 0 : static_cast<int>(hw.size()) - 1;
    if (r == 0 && (hw.empty() || hw[0] == 0)) {
        fp.spans = raw;
        finalize_footprint(nx, ny, fp);
        return fp;
    }
    fp.spans.reserve(raw.size() * static_cast<std::size_t>(2 * r + 1));
    for (const auto& s : raw) {
        const int dy0 = std::max(-r, -s.y);
        const int dy1 = std::min(r, (ny - 1) - s.y);
        for (int dy = dy0; dy <= dy1; ++dy) {
            const int dx = hw[static_cast<std::size_t>(dy < 0 ? -dy : dy)];
            fp.spans.push_back({s.y + dy, std::max(0, s.x0 - dx), std::min(nx - 1, s.x1 + dx)});
        }
    }
    normalize_spans(nx, ny, fp.spans);
    finalize_footprint(nx, ny, fp);
    return fp;
}

inline bool footprints_overlap(const Footprint2D& a, const Footprint2D& b, int blk_nx) {
    if (a.empty() || b.empty()) return false;
    if (a.full_board || b.full_board) return true;
    if (a.bx1 < b.bx0 || a.bx0 > b.bx1 || a.by1 < b.by0 || a.by0 > b.by1) return false;
    const int y_lo = std::max(a.by0, b.by0);
    const int y_hi = std::min(a.by1, b.by1);
    if (!a.tile_bits.empty() && a.tile_bits.size() == b.tile_bits.size() && blk_nx > 0) {
        const std::size_t w0 = (static_cast<std::size_t>(y_lo >> 3) * static_cast<std::size_t>(blk_nx)) >> 6;
        const std::size_t w1 = std::min(
            a.tile_bits.size(),
            (static_cast<std::size_t>((y_hi >> 3) + 1) * static_cast<std::size_t>(blk_nx) + 63) >> 6);
        bool any_tile = false;
        for (std::size_t w = w0; w < w1; ++w) {
            if (a.tile_bits[w] & b.tile_bits[w]) {
                any_tile = true;
                break;
            }
        }
        if (!any_tile) return false;
    }
    auto ia = std::lower_bound(a.spans.begin(), a.spans.end(), y_lo,
                               [](const RowSpan& s, int y) { return s.y < y; });
    auto ib = std::lower_bound(b.spans.begin(), b.spans.end(), y_lo,
                               [](const RowSpan& s, int y) { return s.y < y; });
    while (ia != a.spans.end() && ib != b.spans.end() && ia->y <= y_hi && ib->y <= y_hi) {
        if (ia->y < ib->y) {
            ++ia;
        } else if (ib->y < ia->y) {
            ++ib;
        } else {
            if (ia->x1 >= ib->x0 && ib->x1 >= ia->x0) return true;
            if (ia->x1 < ib->x1) ++ia;
            else ++ib;
        }
    }
    return false;
}

// Item 180. Save one bit per ordered pair i < j, or check each pair again on completion.
// The two schedules use the same cache. A zero size always selects the exact second method.
inline constexpr std::size_t kCorridorCacheBytes = 1024 * 1024;

inline std::size_t corridor_cache_bytes(std::size_t count, std::size_t budget) {
    if (count < 2 || count > std::numeric_limits<std::size_t>::max() / (count - 1)) return 0;
    const std::size_t pairs = count * (count - 1) / 2;
    const std::size_t bytes = (pairs + 7) / 8;
    return bytes <= std::min(budget, kCorridorCacheBytes) ? bytes : 0;
}

template <class GetFp, class GetConfined>
inline CorridorDomainProfile analyse_corridor_domain(int nx, int ny, const std::vector<CorridorSearchRec>& recs,
                                                     long long pass_expansions, long long max_search_exp,
                                                     long long max_net_exp, GetFp get_fp, GetConfined get_conf,
                                                     std::size_t cache_budget = kCorridorCacheBytes) {
    constexpr std::size_t kWorkers = 8;
    CorridorDomainProfile out;
    const int blk_nx = (nx + 7) >> 3;

    for (const auto& r : recs) {
        if (get_conf(r)) {
            ++out.confined_searches;
            out.confined_expansions += r.expansions;
        }
    }

    if (nx <= 0 || ny <= 0 || pass_expansions <= 0) return out;

    // 1. Exact single-fine-cell peak load L_max(p) via 2D row difference sweep.
    {
        long long full_load = 0;
        const std::size_t stride = static_cast<std::size_t>(nx) + 1;
        std::vector<long long> diff;
        for (const auto& r : recs) {
            if (r.expansions <= 0) continue;
            const Footprint2D& fp = get_fp(r);
            if (fp.empty()) continue;
            if (fp.full_board) {
                full_load += r.expansions;
            } else {
                if (diff.empty()) diff.resize(stride * static_cast<std::size_t>(ny));
                for (const auto& s : fp.spans) {
                    const std::size_t row = static_cast<std::size_t>(s.y) * stride;
                    diff[row + static_cast<std::size_t>(s.x0)] += r.expansions;
                    diff[row + static_cast<std::size_t>(s.x1 + 1)] -= r.expansions;
                }
            }
        }
        long long max_sub = 0;
        if (!diff.empty()) {
            for (int y = 0; y < ny; ++y) {
                const std::size_t row = static_cast<std::size_t>(y) * stride;
                long long cur = 0;
                for (int x = 0; x < nx; ++x) {
                    cur += diff[row + static_cast<std::size_t>(x)];
                    if (cur > max_sub) max_sub = cur;
                }
            }
        }
        out.max_cell_expansions = full_load + max_sub;
    }

    const long long worker_floor = pass_expansions / 8 + (pass_expansions % 8 != 0);
    out.oracle_search_span_8 = std::max(worker_floor, std::max(out.max_cell_expansions, max_search_exp));
    out.oracle_net_span_8 = std::max(worker_floor, std::max(out.max_cell_expansions, max_net_exp));

    // Positive-work searches in deterministic pass execution order.
    std::vector<std::size_t> pos;
    pos.reserve(recs.size());
    for (std::size_t i = 0; i < recs.size(); ++i)
        if (recs[i].expansions > 0) pos.push_back(i);
    const std::size_t P = pos.size();
    if (P == 0) return out;

    struct Active {
        long long finish = 0;
        std::size_t p_idx = 0;  // index into pos
    };
    auto clear_with_running = [&](std::size_t cand_p, const std::vector<Active>& running) -> bool {
        const Footprint2D& fc = get_fp(recs[pos[cand_p]]);
        for (const auto& a : running) {
            if (footprints_overlap(fc, get_fp(recs[pos[a.p_idx]]), blk_nx)) return false;
        }
        return true;
    };

    // 2. Unordered 8-worker LPT disjoint-corridor schedule.
    {
        std::vector<std::size_t> lpt(P);
        for (std::size_t i = 0; i < P; ++i) lpt[i] = i;
        std::sort(lpt.begin(), lpt.end(), [&](std::size_t a, std::size_t b) {
            const long long ea = recs[pos[a]].expansions;
            const long long eb = recs[pos[b]].expansions;
            return ea != eb ? ea > eb : a < b;
        });
        std::vector<uint8_t> taken(P, 0);
        std::vector<Active> running;
        running.reserve(kWorkers);
        long long now = 0;
        long long conc = 0;
        std::size_t done = 0;
        std::size_t first_untaken = 0;
        while (done < P) {
            while (running.size() < kWorkers) {
                bool found = false;
                for (std::size_t k = first_untaken; k < P; ++k) {
                    const std::size_t cand = lpt[k];
                    if (taken[cand]) continue;
                    if (!clear_with_running(cand, running)) continue;
                    taken[cand] = 1;
                    running.push_back({now + recs[pos[cand]].expansions, cand});
                    found = true;
                    break;
                }
                while (first_untaken < P && taken[lpt[first_untaken]]) ++first_untaken;
                if (!found) break;
            }
            long long next_t = running[0].finish;
            for (std::size_t r = 1; r < running.size(); ++r) next_t = std::min(next_t, running[r].finish);
            const long long dt = next_t - now;
            if (running.size() >= 2) conc += static_cast<long long>(running.size()) * dt;
            std::size_t keep = 0;
            for (const auto& a : running) {
                if (a.finish == next_t) ++done;
                else running[keep++] = a;
            }
            running.resize(keep);
            now = next_t;
        }
        out.unordered_span_8 = now;
        out.unordered_concurrent_expansions = conc;
    }

    // 3. Intra-net sequential, cross-net critical-path LPT 8-worker disjoint-corridor schedule.
    {
        struct NetChain {
            int pass_order = 0;
            std::vector<std::size_t> seq;  // indices into pos
            std::size_t cur = 0;
            long long rem_exp = 0;
            bool busy = false;
        };
        std::vector<NetChain> chains;
        for (std::size_t p = 0; p < P; ++p) {
            const int po = recs[pos[p]].pass_order;
            if (chains.empty() || chains.back().pass_order != po) chains.push_back({po, {}, 0, 0, false});
            chains.back().seq.push_back(p);
            chains.back().rem_exp += recs[pos[p]].expansions;
        }
        std::vector<std::size_t> p_to_chain(P, 0);
        for (std::size_t c = 0; c < chains.size(); ++c)
            for (std::size_t p : chains[c].seq) p_to_chain[p] = c;

        std::vector<std::size_t> order_c(chains.size());
        for (std::size_t c = 0; c < chains.size(); ++c) order_c[c] = c;

        std::vector<Active> running;
        running.reserve(kWorkers);
        long long now = 0;
        long long conc = 0;
        std::size_t done = 0;
        while (done < P) {
            std::sort(order_c.begin(), order_c.end(), [&](std::size_t a, std::size_t b) {
                if (chains[a].rem_exp != chains[b].rem_exp) return chains[a].rem_exp > chains[b].rem_exp;
                return chains[a].pass_order < chains[b].pass_order;
            });
            for (std::size_t idx_c : order_c) {
                if (running.size() >= kWorkers) break;
                NetChain& ch = chains[idx_c];
                if (ch.busy || ch.cur >= ch.seq.size()) continue;
                const std::size_t cand = ch.seq[ch.cur];
                if (!clear_with_running(cand, running)) continue;
                ch.busy = true;
                running.push_back({now + recs[pos[cand]].expansions, cand});
            }
            long long next_t = running[0].finish;
            for (std::size_t r = 1; r < running.size(); ++r) next_t = std::min(next_t, running[r].finish);
            const long long dt = next_t - now;
            if (running.size() >= 2) conc += static_cast<long long>(running.size()) * dt;
            std::size_t keep = 0;
            for (const auto& a : running) {
                if (a.finish == next_t) {
                    ++done;
                    NetChain& ch = chains[p_to_chain[a.p_idx]];
                    ch.rem_exp -= recs[pos[a.p_idx]].expansions;
                    ++ch.cur;
                    ch.busy = false;
                } else {
                    running[keep++] = a;
                }
            }
            running.resize(keep);
            now = next_t;
        }
        out.net_ordered_span_8 = now;
        out.net_ordered_concurrent_expansions = conc;
    }

    // 4. Fixed-commit-order dependency DAG on 8 workers, plus commit-order batching on 8 workers.
    {
        std::vector<uint8_t> cache(corridor_cache_bytes(P, cache_budget));
        std::vector<std::size_t> wait_bat(P, 0);
        auto depends = [&](std::size_t i, std::size_t j) {
            const auto& a = recs[pos[i]];
            const auto& b = recs[pos[j]];
            return a.pass_order == b.pass_order || footprints_overlap(get_fp(a), get_fp(b), blk_nx);
        };
        // Only use this index if the size check above permits the product.
        auto bit = [](std::size_t i, std::size_t j) { return j * (j - 1) / 2 + i; };
        for (std::size_t j = 0; j < P; ++j) {
            for (std::size_t i = 0; i < j; ++i) {
                if (!depends(i, j)) continue;
                ++wait_bat[j];
                if (!cache.empty()) {
                    const auto index = bit(i, j);
                    cache[index / 8] |= static_cast<uint8_t>(1u << (index % 8));
                }
            }
        }
        auto for_each_user = [&](std::size_t i, auto release) {
            for (std::size_t j = i + 1; j < P; ++j) {
                if (cache.empty()) {
                    if (depends(i, j)) release(j);
                } else {
                    const auto index = bit(i, j);
                    if (cache[index / 8] & (1u << (index % 8))) release(j);
                }
            }
        };
        auto wait_dag = wait_bat;
        std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<std::size_t>> ready;
        for (std::size_t i = 0; i < P; ++i)
            if (wait_dag[i] == 0) ready.push(i);
        std::vector<Active> running;
        running.reserve(kWorkers);
        long long now = 0;
        long long conc = 0;
        std::size_t done = 0;
        while (done < P) {
            while (!ready.empty() && running.size() < kWorkers) {
                const std::size_t p = ready.top();
                ready.pop();
                running.push_back({now + recs[pos[p]].expansions, p});
            }
            long long next_t = running[0].finish;
            for (std::size_t r = 1; r < running.size(); ++r) next_t = std::min(next_t, running[r].finish);
            const long long dt = next_t - now;
            if (running.size() >= 2) conc += static_cast<long long>(running.size()) * dt;
            std::size_t keep = 0;
            for (const auto& a : running) {
                if (a.finish == next_t) {
                    ++done;
                    for_each_user(a.p_idx, [&](std::size_t u) {
                        if (--wait_dag[u] == 0) ready.push(u);
                    });
                } else {
                    running[keep++] = a;
                }
            }
            running.resize(keep);
            now = next_t;
        }
        out.fixed_order_dag_span_8 = now;
        out.fixed_order_dag_concurrent_expansions = conc;

        // 5. Commit-order synchronized batches (up to 8 searches per batch, barrier between batches).
        // Ready tasks (all DAG predecessors completed in earlier batches) are pairwise disjoint!
        std::vector<uint8_t> done_bat(P, 0);
        long long bat_span = 0;
        long long bat_conc = 0;
        std::size_t bat_done = 0;
        std::vector<std::size_t> batch;
        batch.reserve(kWorkers);
        while (bat_done < P) {
            batch.clear();
            for (std::size_t i = 0; i < P && batch.size() < kWorkers; ++i) {
                if (!done_bat[i] && wait_bat[i] == 0) batch.push_back(i);
            }
            std::vector<long long> durs;
            durs.reserve(batch.size());
            for (std::size_t p : batch) durs.push_back(recs[pos[p]].expansions);
            std::sort(durs.begin(), durs.end());
            long long prev = 0;
            for (std::size_t k = 0; k < durs.size(); ++k) {
                const long long dt = durs[k] - prev;
                const std::size_t active = durs.size() - k;
                if (dt > 0 && active >= 2) bat_conc += static_cast<long long>(active) * dt;
                prev = durs[k];
            }
            bat_span += durs.empty() ? 0 : durs.back();
            for (std::size_t p : batch) {
                done_bat[p] = 1;
                ++bat_done;
                for_each_user(p, [&](std::size_t u) { --wait_bat[u]; });
            }
        }
        out.fixed_order_batch_span_8 = bat_span;
        out.fixed_order_batch_concurrent_expansions = bat_conc;
    }

    return out;
}

inline CorridorPassProfile analyse_corridor_pass(int nx, int ny, std::vector<CorridorSearchRec>& recs) {
    CorridorPassProfile out;
    out.active = true;
    std::sort(recs.begin(), recs.end(), [](const CorridorSearchRec& a, const CorridorSearchRec& b) {
        return std::tie(a.pass_order, a.attempt_phase, a.seq) < std::tie(b.pass_order, b.attempt_phase, b.seq);
    });
    out.searches = static_cast<long long>(recs.size());
    int cur_po = -1;
    long long cur_net_exp = 0;
    for (const auto& r : recs) {
        // Every load, duration and concurrent-work sum is bounded by this total.
        if (r.expansions < 0 || r.expansions > std::numeric_limits<long long>::max() - out.expansions)
            throw std::overflow_error("corridor profile expansion count out of range");
        out.expansions += r.expansions;
        if (r.expansions > out.max_search_expansions) out.max_search_expansions = r.expansions;
        if (r.kind == 0) {
            ++out.corridor_searches;
            out.corridor_expansions += r.expansions;
        } else if (r.kind == 1) {
            ++out.window_searches;
            out.window_expansions += r.expansions;
        } else {
            ++out.full_board_searches;
            out.full_board_expansions += r.expansions;
        }
        if (r.pass_order != cur_po) {
            cur_po = r.pass_order;
            cur_net_exp = r.expansions;
        } else {
            cur_net_exp += r.expansions;
        }
        if (cur_net_exp > out.max_net_expansions) out.max_net_expansions = cur_net_exp;
    }

    out.strict_corridor = analyse_corridor_domain(
        nx, ny, recs, out.expansions, out.max_search_expansions, out.max_net_expansions,
        [](const CorridorSearchRec& r) -> const Footprint2D& { return r.strict_fp; },
        [](const CorridorSearchRec& r) -> bool { return r.strict_confined; });
    out.confined_domain = analyse_corridor_domain(
        nx, ny, recs, out.expansions, out.max_search_expansions, out.max_net_expansions,
        [](const CorridorSearchRec& r) -> const Footprint2D& { return r.domain_fp; },
        [](const CorridorSearchRec& r) -> bool { return r.domain_confined; });
    out.expanded_footprint = analyse_corridor_domain(
        nx, ny, recs, out.expansions, out.max_search_expansions, out.max_net_expansions,
        [](const CorridorSearchRec& r) -> const Footprint2D& { return r.expanded_fp; },
        [](const CorridorSearchRec& r) -> bool { return r.expanded_confined; });
    out.path_footprint = analyse_corridor_domain(
        nx, ny, recs, out.expansions, out.max_search_expansions, out.max_net_expansions,
        [](const CorridorSearchRec& r) -> const Footprint2D& { return r.path_fp; },
        [](const CorridorSearchRec& r) -> bool { return r.path_confined; });

    return out;
}

}  // namespace kr::detail
