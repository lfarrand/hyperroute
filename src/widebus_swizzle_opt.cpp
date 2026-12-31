// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/widebus_swizzle_opt.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>

namespace kr::widebus {
namespace {
// Keep a stable slot for an absent mask, including when a whole byte moves.
constexpr unsigned dqs_p = 8, dqs_n = 9, mask = 10, width = 11;
using Permutation = std::vector<unsigned>;

bool compatible(const Lane& a, const Lane& b) {
    return !a.ecc && !b.ecc && a.byte_group && a.byte_group == b.byte_group &&
           a.dm_dbi.empty() == b.dm_dbi.empty();
}
bool bits(const Lane& l, unsigned i, unsigned j) {
    return i == j || (l.bit_group[i] && l.bit_group[i] == l.bit_group[j]);
}
struct Layout {
    const Contract& contract;
    SwapContract pins;
    std::vector<std::string> pads;
    std::map<std::string, unsigned> index;

    explicit Layout(const Contract& c) : contract(c) {
        if (c.ref.empty() || c.lanes.empty() || c.lanes.size() > 9 || c.family < Memory::Ddr4 ||
            c.family > Memory::Hbm)
            throw std::invalid_argument("invalid memory contract");
        SwapContractGroup group;
        group.name = "bus";
        group.ref = c.ref;
        auto add = [&](const std::string& pad) {
            if (pad.empty() || !index.emplace(pad, static_cast<unsigned>(pads.size())).second)
                throw std::invalid_argument("missing or duplicate pad");
            pads.push_back(pad);
            group.units.push_back({pad, {{"pin", pad}}, true, {}});
        };
        for (const auto& l : c.lanes) {
            for (const auto& pad : l.dq) add(pad);
            add(l.dqs_p);
            add(l.dqs_n);
            if (l.dm_dbi.empty())
                pads.emplace_back();
            else
                add(l.dm_dbi);
        }
        pins.groups.push_back(std::move(group));
    }

    bool legal(const Permutation& p, unsigned base) const {
        const auto& a = contract.lanes[base / width];
        unsigned dest = p[base] / width * width;
        const auto& b = contract.lanes[dest / width];
        if (base != dest && !compatible(a, b)) return false;
        for (unsigned k = 0; k < width; ++k) {
            if (pads[base + k].empty()) continue;
            unsigned j = p[base + k];
            if (j / width != dest / width || (a.ecc && j != base + k)) return false;
            unsigned role = j % width;
            if (k < dqs_p) {
                if (role >= dqs_p || !bits(a, k, role) || !bits(b, k, role)) return false;
            } else if (k != role &&
                       (k == mask || role != dqs_p + dqs_n - k || a.polarity_locked || b.polarity_locked))
                return false;
        }
        return true;
    }
};
struct Geometry {
    std::vector<Vec2> local, remote;

    Geometry(const KiCadPcb& pcb, const Layout& l) {
        std::map<std::string, std::vector<Vec2>> other;
        std::map<std::string, const KiCadPad*> source;
        for (const auto& fp : pcb.footprints)
            for (const auto& pad : fp.pads) {
                if (fp.reference != l.contract.ref)
                    other[pad.net_name].push_back(pad.position_um);
                else if (!source.emplace(pad.pad_number, &pad).second && l.index.contains(pad.pad_number))
                    throw std::invalid_argument("ambiguous bus pad");
            }
        std::set<std::string> used;
        for (const auto& name : l.pads) {
            if (name.empty()) {
                local.push_back({});
                remote.push_back({});
                continue;
            }
            if (!source.contains(name)) throw std::invalid_argument("missing bus pad");
            const auto& pad = *source.at(name);
            if (pad.net_name.empty() || !used.insert(pad.net_name).second || other[pad.net_name].size() != 1)
                throw std::invalid_argument("expected point-to-point bus");
            local.push_back(pad.position_um);
            remote.push_back(other.at(pad.net_name).front());
            for (auto pt : {local.back(), remote.back()})
                if (!(std::abs(pt.x) <= 1e8 && std::abs(pt.y) <= 1e8))
                    throw std::invalid_argument("invalid coordinate");
        }
    }

    Score score(const Permutation& p, unsigned penalty) const {
        Score result{};
        for (unsigned i = 0; i < p.size(); ++i) {
            Vec2 a = local[p[i]], b = remote[i];
            result.length_nm += std::llround(1000 * norm(b - a));
            for (unsigned j = 0; j < i; ++j) {
                Vec2 c = local[p[j]], d = remote[j];
                if (cross(b - a, c - a) * cross(b - a, d - a) < 0 && cross(d - c, a - c) * cross(d - c, b - c) < 0)
                    ++result.crossings;
            }
        }
        result.cost_nm = result.length_nm + 1000LL * penalty * result.crossings;
        return result;
    }
};
} // namespace

SwapChangeRecord annotate(const KiCadPcb& pcb, const Contract& c, const std::vector<SwapMove>& moves) {
    Layout layout(c);
    auto record = verify_swap_permutation(pcb, layout.pins, moves);
    if (record.accepted) {
        Permutation p(layout.pads.size());
        std::iota(p.begin(), p.end(), 0);
        for (const auto& m : record.moves) p[layout.index.at(m.from.second)] = layout.index.at(m.to.second);
        for (unsigned i = 0; i < p.size(); i += width)
            if (!layout.legal(p, i)) {
                record = {};
                record.refusals.push_back({SwapRefusalCode::ChannelSplit, "bus", layout.pads[i],
                                           "Move violates byte, DQ, DQS polarity, mask or ECC coupling"});
                break;
            }
    }
    if (pcb.raw_text.empty()) throw std::invalid_argument("board text required for rollback");
    return build_swap_change_record(pcb, record, nullptr, false);
}

Result optimize(const KiCadPcb& pcb, const Contract& c, Options opts) {
    if (!opts.workers || opts.workers > 64) throw std::invalid_argument("invalid worker count");
    Layout layout(c);
    Geometry geometry(pcb, layout);
    Permutation best(layout.pads.size());
    std::iota(best.begin(), best.end(), 0);
    auto original = geometry.score(best, opts.crossing_penalty_um), score = original;
    unsigned evaluated = 0;
    while (evaluated < opts.trials) {
        std::vector<Permutation> candidates;
        auto offer = [&](Permutation p, unsigned a, unsigned b) {
            if (candidates.size() < opts.trials - evaluated && layout.legal(p, a) && layout.legal(p, b))
                candidates.push_back(std::move(p));
        };
        for (unsigned i = 0; i < best.size(); i += width) {
            if (c.lanes[i / width].ecc) continue;
            for (unsigned j = i + width; j < best.size(); j += width) {
                auto p = best;
                std::swap_ranges(p.begin() + i, p.begin() + i + width, p.begin() + j);
                offer(std::move(p), i, j);
            }
            for (unsigned k = 0; k <= dqs_p; ++k)
                for (unsigned j = k + 1; j < (k == dqs_p ? mask : dqs_p); ++j) {
                    auto p = best;
                    std::swap(p[i + k], p[i + j]);
                    offer(std::move(p), i, i);
                }
        }
        std::vector<Score> costs(candidates.size());
        const unsigned workers = static_cast<unsigned>(std::min<std::size_t>(opts.workers, candidates.size()));
        auto evaluate = [&](unsigned start) {
            for (unsigned j = start; j < candidates.size(); j += workers)
                costs[j] = geometry.score(candidates[j], opts.crossing_penalty_um);
        };
        std::vector<std::future<void>> jobs;
        for (unsigned i = 1; i < workers; ++i) jobs.push_back(std::async(std::launch::async, evaluate, i));
        evaluate(0);
        for (auto& job : jobs) job.get();
        evaluated += static_cast<unsigned>(costs.size());
        auto min = std::min_element(costs.begin(), costs.end());
        if (min == costs.end() || *min >= score) break;
        best = candidates[min - costs.begin()];
        score = *min;
    }
    std::vector<SwapMove> moves;
    for (unsigned i = 0; i < best.size(); ++i)
        if (best[i] != i && !layout.pads[i].empty())
            moves.push_back({{c.ref, layout.pads[i]}, {c.ref, layout.pads[best[i]]}});
    return {original, score, evaluated, annotate(pcb, c, moves)};
}
} // namespace kr::widebus
