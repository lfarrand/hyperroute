// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal_scoped_kernels.hpp"
#include "kr/exact_geometry.hpp"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr::scoped {

std::string_view engine(Tier tier) {
    switch (tier) {
    case Tier::AppleMetal: return "metal";
    case Tier::NvidiaCuda: return "cuda";
    case Tier::AmdHipVulkan: return "hip";
    case Tier::IntelLevelZero: return "level-zero";
    default: return "cpu";
    }
}

Selection select(std::span<const Adapter> devices, std::string_view requested) {
    if (requested == "cpu") return {};
    const Adapter* best = nullptr;
    auto rank = [](const Adapter& d) { return std::tuple(!d.discrete, d.calibration_ns, d.tier); };
    for (const auto& d : devices) {
        if (!d.available || !d.verified || engine(d.tier) == "cpu") continue;
        if (!requested.empty() && requested != engine(d.tier)) continue;
        if (!best || rank(d) < rank(*best)) best = &d;
    }
    return {best ? best->tier : Tier::CpuAuthoritative, !best && !requested.empty()};
}

namespace {
using I = std::int64_t;
exact::Point point(Point p) { return {p.x, p.y}; }

void validate(const Batch& b) {
    for (auto n : {b.candidates.size(), b.queries.size(), b.copper.size(), b.stamps.size()})
        if (n > UINT32_MAX) throw std::length_error("scoped kernel index overflow");
    const auto g = b.grid;
    if (!g.width || !g.height) return;
    auto fits = [&](I first, I count) {
        return std::uint64_t(count - 1) * g.pitch <= std::uint64_t(INT32_MAX - first);
    };
    if (!g.pitch || !fits(g.first.x, g.width) || !fits(g.first.y, g.height) ||
        std::uint64_t(g.width) * g.height > UINT32_MAX)
        throw std::invalid_argument("invalid scoped raster grid");
}

bool overlaps(const Segment& a, const Segment& b) {
    if (a.net == b.net || !(a.layers & b.layers)) return false;
    const I gap = I(a.radius) + b.radius;
    auto axis = [gap](I p, I q, I r, I s) {
        return std::min(p, q) <= std::max(r, s) + gap && std::min(r, s) <= std::max(p, q) + gap;
    };
    return axis(a.a.x, a.b.x, b.a.x, b.b.x) && axis(a.a.y, a.b.y, b.a.y, b.b.y);
}

bool contact(const Segment& a, const Segment& b) {
    if (!overlaps(a, b)) return false;
    const auto p = point(a.a), q = point(a.b), r = point(b.a), s = point(b.b);
    const I gap = I(a.radius) + b.radius;
    // With disjoint segments a closest pair contains an endpoint.
    return exact::crossing(p, q, r, s) != exact::Crossing::Apart ||
           exact::contact(p, q, r, gap) != exact::Contact::Apart ||
           exact::contact(p, q, s, gap) != exact::Contact::Apart ||
           exact::contact(r, s, p, gap) != exact::Contact::Apart ||
           exact::contact(r, s, q, gap) != exact::Contact::Apart;
}

bool contains(const Stamp& s, exact::Point p) {
    if (s.shape == Shape::Zone)
        return p.x >= std::min(s.a.x, s.b.x) && p.x <= std::max(s.a.x, s.b.x) &&
               p.y >= std::min(s.a.y, s.b.y) && p.y <= std::max(s.a.y, s.b.y);
    return exact::contact(point(s.a), point(s.b), p, s.radius) != exact::Contact::Apart;
}

bool canonical(const Pairs& pairs) {
    return std::adjacent_find(pairs.begin(), pairs.end(), std::greater_equal<>()) == pairs.end();
}

std::size_t missing(const Pairs& expected, const Pairs& actual) {
    auto it = actual.begin();
    std::size_t count = 0;
    for (const Pair p : expected) {
        while (it != actual.end() && *it < p) ++it;
        count += it == actual.end() || *it != p;
    }
    return count;
}
}  // namespace

Answers reference(const Batch& b) {
    validate(b);
    Answers out;
    for (std::uint32_t i = 0; i < b.candidates.size(); ++i)
        for (auto j = i + 1; j < b.candidates.size(); ++j)
            if (overlaps(b.candidates[i], b.candidates[j])) out.edges.push_back({i, j});

    const auto g = b.grid;
    out.cells.resize(std::size_t(g.width) * g.height);
    for (std::size_t i = 0; i < out.cells.size(); ++i) {
        const exact::Point p{g.first.x + I(i % g.width) * g.pitch, g.first.y + I(i / g.width) * g.pitch};
        for (const auto& s : b.stamps)
            if (contains(s, p)) out.cells[i] |= s.layers;
    }
    for (std::uint32_t i = 0; i < b.queries.size(); ++i)
        for (std::uint32_t j = 0; j < b.copper.size(); ++j)
            if (contact(b.queries[i], b.copper[j])) out.contacts.push_back({i, j});
    return out;
}

bool Parity::passed() const {
    return canonical && !missed_edges && !extra_edges && !mismatched_cells && !missed_pairs;
}

Report finish(const Batch& b, Trial trial) {
    Report r;
    r.answers = reference(b);
    r.error = std::move(trial.error);
    auto& p = r.parity;
    if (trial.graph) {
        p.canonical = canonical(trial.edges);
        if (!p.canonical) std::sort(trial.edges.begin(), trial.edges.end());
        p.missed_edges = missing(r.answers.edges, trial.edges);
        p.extra_edges = trial.edges.size() - (r.answers.edges.size() - p.missed_edges);
        if (p.canonical && !p.missed_edges && !p.extra_edges) {
            r.graph = Tier::AppleMetal;
            r.answers.edges = std::move(trial.edges);
        }
    }
    if (trial.raster) {
        auto n = std::min(trial.cells.size(), r.answers.cells.size());
        p.mismatched_cells = std::max(trial.cells.size(), r.answers.cells.size()) - n;
        for (std::size_t i = 0; i < n; ++i) p.mismatched_cells += trial.cells[i] != r.answers.cells[i];
        if (!p.mismatched_cells) {
            r.raster = Tier::AppleMetal;
            r.answers.cells = std::move(trial.cells);
        }
    }
    if (trial.traversal) {
        r.candidates = std::move(trial.candidates);
        Pairs checked;
        bool valid = canonical(r.candidates);
        for (auto [u, v] : r.candidates) {
            if (u >= b.queries.size() || v >= b.copper.size()) valid = false;
            else if (contact(b.queries[u], b.copper[v])) checked.push_back({u, v});
        }
        p.canonical &= valid;
        if (!valid) std::sort(checked.begin(), checked.end());
        p.missed_pairs = missing(r.answers.contacts, checked);
        if (valid && !p.missed_pairs) {
            r.traversal = Tier::AppleMetal;
            r.answers.contacts = std::move(checked);
        }
    }
    return r;
}

#if !defined(__APPLE__) || !defined(KR_ENABLE_METAL)
Probe probe() { return {}; }
Trial detail::dispatch(const Batch&) { return {}; }
#endif

Report run(const Batch& b) {
    const char* choice = std::getenv("HR_GPU_ENGINE");
    return run(b, choice ? choice : "");
}

Report run(const Batch& b, std::string_view requested) {
    validate(b);
    if (!requested.empty() && requested != "metal") {
        Trial t;
        if (requested != "cpu") t.error = "unavailable scoped engine: " + std::string(requested);
        return finish(b, std::move(t));
    }
    auto r = finish(b, detail::dispatch(b));
    if (requested == "metal" && r.error.empty()) {
        const bool graph = b.candidates.size() > 1;
        const bool raster = b.grid.width && b.grid.height && !b.stamps.empty();
        const bool rays = !b.queries.empty() && !b.copper.empty();
        if (!probe().compute_ready || (graph && r.graph != Tier::AppleMetal) ||
            (raster && r.raster != Tier::AppleMetal) || (rays && r.traversal != Tier::AppleMetal))
            r.error = "requested Metal workload unavailable or failed verification";
    }
    return r;
}
}  // namespace kr::scoped
