// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/unrouted_explain_gpu.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace kr::explain {
namespace {

unsigned checked(std::size_t n) {
    if (n > std::numeric_limits<unsigned>::max()) throw std::length_error("explain batch too large");
    return static_cast<unsigned>(n);
}

void validate(const Pad& p) {
    if (p.offsets.size() != p.flags.size() + 1 || p.offsets.front() != 0 || p.offsets.back() != p.neighbours.size() ||
        !std::is_sorted(p.offsets.begin(), p.offsets.end()) ||
        std::any_of(p.neighbours.begin(), p.neighbours.end(), [&](auto n) { return n >= p.flags.size(); }) ||
        std::any_of(p.occupied.begin(), p.occupied.end(), [](auto n) { return n > 1; }))
        throw std::invalid_argument("invalid explain window");
    for (auto [v, net] : p.hits)
        if (net < 0 || v >= p.occupied.size() || !p.occupied[v])
            throw std::invalid_argument("invalid blocker incidence");
}

Verdict cpu(const Pad& p) {
    std::vector<unsigned> queue;
    std::vector<bool> seen(p.flags.size());
    auto visit = [&](unsigned n) {
        if (!seen[n]) {
            seen[n] = true;
            queue.push_back(n);
        }
    };
    const auto vertices = checked(p.flags.size());
    for (unsigned i = 0; i < vertices; ++i)
        if (p.flags[i] & Pad::source) visit(i);
    bool reached = false;
    for (std::size_t i = 0; i < queue.size(); ++i) {
        const auto v = queue[i];
        if (p.flags[v] & Pad::target) {
            reached = true;
            break;
        }
        for (auto j = p.offsets[v]; j < p.offsets[v + 1]; ++j)
            visit(p.neighbours[j]);
    }
    return {reached, checked(std::count(p.occupied.begin(), p.occupied.end(), 1u)),
            checked(std::find(p.occupied.begin(), p.occupied.end(), 1u) - p.occupied.begin())};
}

} // namespace

Result batch(const std::vector<Pad>& pads, detail::Dispatch backend, std::size_t threshold, bool poison) {
    static_assert(sizeof(unsigned) == 4);
    Result result{};
    result.pads.resize(pads.size());
    std::set<int> ids;
    std::vector<ExplainWindow> windows;
    for (const auto& p : pads) {
        validate(p);
        if (!ids.insert(p.id).second) throw std::invalid_argument("duplicate pad");
        windows.push_back(p.window);
    }
    std::vector<detail::Job> jobs;
    std::vector<unsigned> input, output;
    std::vector<std::size_t> order;
    unsigned scratch = 0;
    if (!backend)
        result.fallback = Fallback::disabled;
    else if (pads.empty() || pads.size() < threshold)
        result.fallback = Fallback::below_threshold;
    else {
        // Group for locality but submit all dimensions in a single grid.
        for (const auto& group : group_explain_windows(windows)) {
            for (auto i : group.indices) {
                const auto& p = pads[i];
                std::set<Hit> unique(p.hits.begin(), p.hits.end());
                std::map<int, unsigned> slots;
                const unsigned start = checked(input.size());
                for (auto* a : {&p.offsets, &p.neighbours, &p.flags, &p.occupied})
                    input.insert(input.end(), a->begin(), a->end());
                for (auto hit : unique) {
                    auto [slot, added] = slots.try_emplace(hit.net, checked(slots.size()));
                    if (added) result.blockers.push_back({hit.net, p.id, 0});
                    input.push_back(slot->second);
                }
                checked(input.size());
                jobs.push_back({start, scratch, checked(output.size()), checked(p.flags.size()),
                                checked(p.neighbours.size()), checked(p.occupied.size()), checked(unique.size()),
                                checked(slots.size())});
                order.push_back(i);
                scratch = checked(scratch + 2 * p.flags.size());
                output.resize(checked(output.size() + 3 + slots.size()));
            }
        }
        result.fallback = backend(jobs, input, scratch, output, poison);
    }
    if (result.fallback == Fallback::none) {
        std::size_t b = 0;
        for (std::size_t j = 0; j < jobs.size(); ++j) {
            const auto* row = output.data() + jobs[j].output;
            result.pads[order[j]] = {row[0] != 0, row[1], row[2]};
            for (unsigned k = 0; k < jobs[j].nets; ++k)
                result.blockers[b++].cells = row[3 + k];
        }
    } else {
        // Discard even partially written device results on failure.
        result.blockers.clear();
        for (std::size_t i = 0; i < pads.size(); ++i) {
            const auto& p = pads[i];
            result.pads[i] = cpu(p);
            std::map<int, unsigned> counts;
            for (auto h : std::set<Hit>(p.hits.begin(), p.hits.end()))
                ++counts[h.net];
            for (auto [net, count] : counts)
                result.blockers.push_back({net, p.id, count});
        }
    }
    std::sort(result.blockers.begin(), result.blockers.end());
    return result;
}

} // namespace kr::explain
